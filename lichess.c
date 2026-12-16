// lichess.c - see lichess.h. Four kinds of thread, each with its own connection:
//   events     /api/stream/event: games starting and ending, challenges coming and going (one, for as long as signed in)
//   game       /api/board/game/stream/<id>: the game on the board (one at a time)
//   challenge  POST /api/challenge/<user>, kept open so a real-time challenge stays up until it is answered
//   actions    the player's moves and answers, one request after another on a kept-alive connection
// A sign-in is an "epoch": signing out or in again raises it, and threads of an older epoch stop at their next look.
// The token is never logged.
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "json.h"
#include "lichess.h"
#include "net.h"

static char g_host[128] = "lichess.org"; static int g_port = 443, g_tls = 1;
static void nolog(const char *fmt, ...) { (void)fmt; }
static void (*LOG)(const char *fmt, ...) = nolog;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static li_snap S;                       // under mu
static char g_me_id[LI_NAME];           // under mu: the account's id (lower case)
static char g_out_id[16], g_expect[16]; // under mu: the sent challenge's id; the game the player is waiting for
static atomic_int g_epoch, g_game_epoch, g_chal_epoch;
static char g_token[600];               // under mu

void li_endpoint(const char *host, int port, int tls) { snprintf(g_host, sizeof g_host, "%s", host); g_port = port; g_tls = tls; }
void li_logger(void (*log)(const char *fmt, ...)) { LOG = log ? log : nolog; }
double li_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
void li_get(li_snap *out) { pthread_mutex_lock(&mu); *out = S; pthread_mutex_unlock(&mu); }
int li_token_ok(const char *t) {
    size_t n = strlen(t); if (n < 8 || n > 512) return 0;
    for (; *t; t++) if (!((*t >= 'A' && *t <= 'Z') || (*t >= 'a' && *t <= 'z') || (*t >= '0' && *t <= '9') || *t == '_')) return 0;
    return 1;
}

static void note(const char *fmt, ...) {   // (takes mu)
    char line[160]; va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
    pthread_mutex_lock(&mu); snprintf(S.note, sizeof S.note, "%s", line); S.note_gen++; pthread_mutex_unlock(&mu);
    LOG("note: %s", line);
}
static void nap(int ep, atomic_int *which, int ms) { for (; ms > 0 && atomic_load(which) == ep; ms -= 100) usleep(100000); }
static void headers(char *out, size_t n, const char *token, int form) {
    snprintf(out, n, "Authorization: Bearer %s\r\nUser-Agent: " LI_AGENT "\r\n%s", token, form ? "Content-Type: application/x-www-form-urlencoded\r\n" : "");
}
static void escape(char *out, size_t cap, const char *in) {   // into a URL or a form
    size_t n = 0;
    for (; *in && n + 4 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') out[n++] = (char)c;
        else n += (size_t)snprintf(out + n, cap - n, "%%%02X", c);
    }
    out[n] = 0;
}
// Lichess's errors are {"error":"..."}: the text, or "" when the body isn't that
static void error_text(const char *body, size_t n, char *out, size_t cap) {
    js j; js_init(&j, body, n); char k[24]; out[0] = 0;
    if (js_obj(&j)) while (js_key(&j, k, sizeof k)) { if (!strcmp(k, "error") && js_type(&j) == '"') js_str(&j, out, cap); else js_skip(&j); }
    if (j.err) out[0] = 0;
}
static pthread_t spawn(void *(*fn)(void *), void *arg) {
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1 << 20); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &at, fn, arg)) { free(arg); LOG("a thread could not be started"); }
    pthread_attr_destroy(&at);
    return t;
}

// ---- the event stream
typedef struct { char id[16], user[LI_NAME], color[8]; int my_turn, no_board; } ev_game;
typedef struct { char id[16], status[16], from_id[LI_NAME], from[LI_NAME], to[LI_NAME], variant[24], speed[20], time[24], reason[100]; int rating, rated; } ev_chal;

static void read_user(js *j, char *id, size_t idn, char *name, size_t namen, int *rating) {
    char k[24];
    if (js_obj(j)) while (js_key(j, k, sizeof k)) {
        if (!strcmp(k, "id") && id) js_str(j, id, idn);
        else if ((!strcmp(k, "name") || !strcmp(k, "username")) && name) js_str(j, name, namen);
        else if (!strcmp(k, "rating") && rating) *rating = (int)js_int(j);
        else js_skip(j);
    }
}
static void read_ev_game(js *j, ev_game *g) {
    char k[24];
    if (js_obj(j)) while (js_key(j, k, sizeof k)) {
        if (!strcmp(k, "gameId")) js_str(j, g->id, sizeof g->id);
        else if (!strcmp(k, "color")) js_str(j, g->color, sizeof g->color);
        else if (!strcmp(k, "isMyTurn")) g->my_turn = js_bool(j);
        else if (!strcmp(k, "opponent")) read_user(j, NULL, 0, g->user, sizeof g->user, NULL);
        else if (!strcmp(k, "compat")) { char k2[24]; if (js_obj(j)) while (js_key(j, k2, sizeof k2)) { if (!strcmp(k2, "board")) g->no_board = !js_bool(j); else js_skip(j); } }
        else js_skip(j);
    }
}
static void read_ev_chal(js *j, ev_chal *c) {
    char k[24], k2[24], type[20] = "", show[20] = ""; int days = 0;
    if (js_obj(j)) while (js_key(j, k, sizeof k)) {
        if (!strcmp(k, "id")) js_str(j, c->id, sizeof c->id);
        else if (!strcmp(k, "status")) js_str(j, c->status, sizeof c->status);
        else if (!strcmp(k, "challenger")) read_user(j, c->from_id, sizeof c->from_id, c->from, sizeof c->from, &c->rating);
        else if (!strcmp(k, "destUser")) read_user(j, NULL, 0, c->to, sizeof c->to, NULL);
        else if (!strcmp(k, "rated")) c->rated = js_bool(j);
        else if (!strcmp(k, "speed")) js_str(j, c->speed, sizeof c->speed);
        else if (!strcmp(k, "declineReason")) js_str(j, c->reason, sizeof c->reason);
        else if (!strcmp(k, "variant")) { if (js_obj(j)) while (js_key(j, k2, sizeof k2)) { if (!strcmp(k2, "key")) js_str(j, c->variant, sizeof c->variant); else js_skip(j); } }
        else if (!strcmp(k, "timeControl")) {
            if (js_obj(j)) while (js_key(j, k2, sizeof k2)) {
                if (!strcmp(k2, "type")) js_str(j, type, sizeof type); else if (!strcmp(k2, "show")) js_str(j, show, sizeof show);
                else if (!strcmp(k2, "daysPerTurn")) days = (int)js_int(j); else js_skip(j);
            }
        }
        else js_skip(j);
    }
    if (show[0]) snprintf(c->time, sizeof c->time, "%s", show);
    else if (days) snprintf(c->time, sizeof c->time, "%d day%s a move", days, days == 1 ? "" : "s");
    else snprintf(c->time, sizeof c->time, "%s", !strcmp(type, "unlimited") ? "no clock" : type);
}
static void drop_in(const char *id) {   // (mu held)
    for (int i = 0; i < S.n_in; i++) if (!strcmp(S.in[i].id, id)) { memmove(&S.in[i], &S.in[i + 1], (size_t)(S.n_in - i - 1) * sizeof S.in[0]); S.n_in--; return; }
}
static void drop_game(const char *id) {   // (mu held)
    for (int i = 0; i < S.n_games; i++) if (!strcmp(S.games[i].id, id)) { memmove(&S.games[i], &S.games[i + 1], (size_t)(S.n_games - i - 1) * sizeof S.games[0]); S.n_games--; return; }
}
static void on_event(const char *line, size_t n) {
    js j; js_init(&j, line, n); char k[24], k2[24], type[24] = ""; ev_game g; ev_chal c; int board = 1;
    memset(&g, 0, sizeof g); memset(&c, 0, sizeof c);
    if (!js_obj(&j)) return;
    while (js_key(&j, k, sizeof k)) {
        if (!strcmp(k, "type")) js_str(&j, type, sizeof type);
        else if (!strcmp(k, "game")) read_ev_game(&j, &g);
        else if (!strcmp(k, "challenge")) read_ev_chal(&j, &c);
        else if (!strcmp(k, "compat")) { if (js_obj(&j)) while (js_key(&j, k2, sizeof k2)) { if (!strcmp(k2, "board")) board = js_bool(&j); else js_skip(&j); } }
        else js_skip(&j);
    }
    if (j.err) { LOG("events: a line that isn't JSON (%u bytes)", (unsigned)n); return; }
    pthread_mutex_lock(&mu);
    if (!strcmp(type, "gameStart") && g.id[0] && g.no_board) LOG("events: game %s can't be played through the Board API (too fast, or started elsewhere that way)", g.id);
    else if (!strcmp(type, "gameStart") && g.id[0]) {
        drop_game(g.id);
        if (S.n_games < 8) { li_ongoing *o = &S.games[S.n_games++]; memset(o, 0, sizeof *o); snprintf(o->id, sizeof o->id, "%s", g.id); snprintf(o->opponent, sizeof o->opponent, "%s", g.user[0] ? g.user : "?"); o->white = !strcmp(g.color, "white"); o->my_turn = g.my_turn; }
        drop_in(g.id);
        // the game the player is waiting for: by its id (a challenge's game has the challenge's id), or, when the
        // challenge's id never came, a game against the player just challenged
        int waiting = S.out == LI_OUT_SENDING || S.out == LI_OUT_WAITING;
        int theirs = !strcmp(g.id, g_out_id) || (waiting && !g_out_id[0] && !strcasecmp(g.user, S.out_to));
        if (!strcmp(g.id, g_expect) || theirs) { snprintf(S.started, sizeof S.started, "%s", g.id); S.started_gen++; g_expect[0] = 0; }
        if (theirs) { S.out = LI_OUT_ACCEPTED; g_out_id[0] = 0; }
        LOG("events: game %s started (%s)", g.id, g.color);
    } else if (!strcmp(type, "gameFinish") && g.id[0]) { drop_game(g.id); LOG("events: game %s finished", g.id); }
    else if (!strcmp(type, "challenge") && c.id[0]) {
        int mine = !strcasecmp(c.from_id, g_me_id);
        if (mine) {
            if ((S.out == LI_OUT_SENDING || S.out == LI_OUT_WAITING) && !g_out_id[0] && !strcasecmp(c.to, S.out_to)) { snprintf(g_out_id, sizeof g_out_id, "%s", c.id); snprintf(g_expect, sizeof g_expect, "%s", c.id); }
            LOG("events: my challenge %s is up", c.id);
        }
        else if (strcmp(c.variant, "standard") || !board || !strcmp(c.speed, "bullet") || !strcmp(c.speed, "ultraBullet"))
            LOG("events: challenge %s is not one this app can play (%s, %s)", c.id, c.variant, c.speed);
        else {
            drop_in(c.id);
            if (S.n_in == 4) drop_in(S.in[0].id);
            li_challenge *x = &S.in[S.n_in++]; memset(x, 0, sizeof *x);
            snprintf(x->id, sizeof x->id, "%s", c.id); snprintf(x->from, sizeof x->from, "%s", c.from[0] ? c.from : "Someone"); snprintf(x->time, sizeof x->time, "%s", c.time); x->rating = c.rating; x->rated = c.rated;
            LOG("events: a challenge came (%s, %s)", c.id, c.time);
        }
    } else if (!strcmp(type, "challengeCanceled")) { drop_in(c.id); LOG("events: challenge %s was withdrawn", c.id); }
    else if (!strcmp(type, "challengeDeclined")) {
        drop_in(c.id);
        if (c.id[0] && !strcmp(c.id, g_out_id)) {
            S.out = LI_OUT_DECLINED; g_out_id[0] = 0; g_expect[0] = 0;
            snprintf(S.note, sizeof S.note, "%.40s declined%s%.90s", c.to[0] ? c.to : "They", c.reason[0] ? ": " : ".", c.reason); S.note_gen++;
        }
        LOG("events: challenge %s was declined", c.id);
    }
    pthread_mutex_unlock(&mu);
}

struct targ { int ep; char token[600], id[16], path[200], body[200], user[LI_NAME]; int keep; };

static void set_state(int ep, int st) { pthread_mutex_lock(&mu); if (atomic_load(&g_epoch) == ep) S.state = st; pthread_mutex_unlock(&mu); }
static void *event_thread(void *arg) {
    struct targ *a = arg; int ep = a->ep, wait_ms = 1000; char hdr[800]; headers(hdr, sizeof hdr, a->token, 0);
    while (atomic_load(&g_epoch) == ep) {
        // who is this? (also tells a bad token from a bad network)
        http_client *h = http_new(g_host, g_port, g_tls); http_resp r; int e = h ? http_request(h, "GET", "/api/account", hdr, NULL, 0, &r, 256 * 1024) : NET_ENOMEM;
        if (e != NET_OK) {
            LOG("account: %s", h ? http_why(h) : "out of memory"); http_free(h);
            set_state(ep, LI_OFFLINE); note("Can't reach Lichess (%s). Trying again.", net_strerror(e));
            nap(ep, &g_epoch, wait_ms); if (wait_ms < 30000) wait_ms *= 2;
            continue;
        }
        int status = r.status; char id[LI_NAME] = "", name[LI_NAME] = "";
        if (status == 200) { js j; js_init(&j, r.body, r.len); read_user(&j, id, sizeof id, name, sizeof name, NULL); }
        http_resp_free(&r); http_free(h);
        if (status == 401 || status == 403) { LOG("account: Lichess answered %d: the token isn't accepted", status); set_state(ep, LI_BAD_TOKEN); break; }
        if (status != 200 || !id[0]) {
            LOG("account: Lichess answered %d", status); set_state(ep, LI_OFFLINE);
            note(status == 429 ? "Lichess asks for a pause. Trying again in a minute." : "Lichess answered %d. Trying again.", status);
            nap(ep, &g_epoch, status == 429 ? 60000 : wait_ms); if (wait_ms < 30000) wait_ms *= 2;
            continue;
        }
        pthread_mutex_lock(&mu);
        if (atomic_load(&g_epoch) == ep) { snprintf(S.me, sizeof S.me, "%s", name[0] ? name : id); snprintf(g_me_id, sizeof g_me_id, "%s", id); }
        pthread_mutex_unlock(&mu);

        char why[200]; int err;
        nstream *s = ns_open(g_host, g_port, g_tls, "GET", "/api/stream/event", hdr, NULL, 15000, &status, &err, why, sizeof why);
        if (!s || status != 200) {
            LOG("events: %s%d", s ? "Lichess answered " : why, s ? status : 0); ns_close(s);
            set_state(ep, LI_OFFLINE);
            nap(ep, &g_epoch, status == 429 ? 60000 : wait_ms); if (wait_ms < 30000) wait_ms *= 2;
            continue;
        }
        pthread_mutex_lock(&mu);
        if (atomic_load(&g_epoch) == ep) { S.state = LI_ONLINE; S.n_games = 0; S.n_in = 0; }   // (the stream opens with everything current)
        pthread_mutex_unlock(&mu);
        LOG("events: listening"); wait_ms = 1000;
        int quiet = 0;
        while (atomic_load(&g_epoch) == ep) {
            char *line; int n = ns_line(s, &line, 1000);
            if (n == NET_TIMEOUT) { if (++quiet > 30) { LOG("events: nothing for 30 s, connecting again"); break; } continue; }
            if (n < 0) { LOG("events: the stream ended (%s)", n == NET_CLOSED ? "closed" : ns_why(s)); break; }
            quiet = 0;
            if (n > 0) on_event(line, (size_t)n);
        }
        ns_close(s);
        if (atomic_load(&g_epoch) == ep) { set_state(ep, LI_CONNECTING); nap(ep, &g_epoch, wait_ms); }
    }
    memset(a->token, 0, sizeof a->token); free(a);
    return NULL;
}

// ---- the game on the board
typedef struct {
    char type[20], status[24], winner[8], wid[LI_NAME], bid[LI_NAME], wname[LI_NAME], bname[LI_NAME], variant[24];
    char moves[LI_MOVES];
    long wtime, btime; int wr, br, wai, bai, has_state, has_clock, days, wdraw, bdraw, gone, claim;
} gline;
static void read_player(js *j, char *id, char *name, int *rating, int *ai) {
    char k[24];
    if (js_obj(j)) while (js_key(j, k, sizeof k)) {
        if (!strcmp(k, "id")) js_str(j, id, LI_NAME); else if (!strcmp(k, "name")) js_str(j, name, LI_NAME);
        else if (!strcmp(k, "rating")) *rating = (int)js_int(j); else if (!strcmp(k, "aiLevel")) *ai = (int)js_int(j);
        else js_skip(j);
    }
}
static int state_key(js *j, const char *k, gline *g) {   // a member of a game state: 1 if it was one (and is read)
    if (!strcmp(k, "moves")) { js_str(j, g->moves, sizeof g->moves); g->has_state = 1; }
    else if (!strcmp(k, "wtime")) g->wtime = (long)js_int(j); else if (!strcmp(k, "btime")) g->btime = (long)js_int(j);
    else if (!strcmp(k, "status")) js_str(j, g->status, sizeof g->status); else if (!strcmp(k, "winner")) js_str(j, g->winner, sizeof g->winner);
    else if (!strcmp(k, "wdraw")) g->wdraw = js_bool(j); else if (!strcmp(k, "bdraw")) g->bdraw = js_bool(j);
    else return 0;
    return 1;
}
static void on_game_line(const char *id, const char *line, size_t n) {
    gline *g = calloc(1, sizeof *g); if (!g) return;
    js j; js_init(&j, line, n); char k[24], k2[24];
    if (js_obj(&j)) while (js_key(&j, k, sizeof k)) {
        if (!strcmp(k, "type")) js_str(&j, g->type, sizeof g->type);
        else if (!strcmp(k, "white")) read_player(&j, g->wid, g->wname, &g->wr, &g->wai);
        else if (!strcmp(k, "black")) read_player(&j, g->bid, g->bname, &g->br, &g->bai);
        else if (!strcmp(k, "clock")) { g->has_clock = js_type(&j) == '{'; js_skip(&j); }
        else if (!strcmp(k, "daysPerTurn")) g->days = (int)js_int(&j);
        else if (!strcmp(k, "variant")) { if (js_obj(&j)) while (js_key(&j, k2, sizeof k2)) { if (!strcmp(k2, "key")) js_str(&j, g->variant, sizeof g->variant); else js_skip(&j); } }
        else if (!strcmp(k, "state")) { if (js_obj(&j)) while (js_key(&j, k2, sizeof k2)) if (!state_key(&j, k2, g)) js_skip(&j); }
        else if (!strcmp(k, "gone")) g->gone = js_bool(&j);
        else if (!strcmp(k, "claimWinInSeconds")) g->claim = (int)js_int(&j);
        else if (!state_key(&j, k, g)) js_skip(&j);
    }
    if (j.err) { LOG("game: a line that isn't JSON (%u bytes)", (unsigned)n); free(g); return; }
    pthread_mutex_lock(&mu);
    li_game *G = &S.game;
    if (strcmp(G->id, id)) { pthread_mutex_unlock(&mu); free(g); return; }   // (the player moved on to another game)
    if (!strcmp(g->type, "gameFull")) {
        if (g->wai) snprintf(G->white, sizeof G->white, "Stockfish level %d", g->wai); else snprintf(G->white, sizeof G->white, "%s", g->wname[0] ? g->wname : "White");
        if (g->bai) snprintf(G->black, sizeof G->black, "Stockfish level %d", g->bai); else snprintf(G->black, sizeof G->black, "%s", g->bname[0] ? g->bname : "Black");
        G->white_rating = g->wr; G->black_rating = g->br; G->clock = g->has_clock; G->days = g->days;
        if (g->wid[0] && !strcasecmp(g->wid, g_me_id)) G->my_white = 1;
        else if (g->bid[0] && !strcasecmp(g->bid, g_me_id)) G->my_white = 0;
        else for (int i = 0; i < S.n_games; i++) if (!strcmp(S.games[i].id, id)) G->my_white = S.games[i].white;
        if (g->variant[0] && strcmp(g->variant, "standard")) { snprintf(S.note, sizeof S.note, "This game is %s chess: the phone only knows the standard rules.", g->variant); S.note_gen++; }
    }
    if (!strcmp(g->type, "opponentGone")) { G->gone = g->gone; G->claim_in = g->claim; G->gen++; }
    else if (g->has_state) {
        snprintf(G->moves, sizeof G->moves, "%s", g->moves); G->wtime = g->wtime; G->btime = g->btime;
        snprintf(G->status, sizeof G->status, "%s", g->status); snprintf(G->winner, sizeof G->winner, "%s", g->winner);
        G->wdraw = g->wdraw; G->bdraw = g->bdraw; G->at = li_now(); G->gen++;
        int going = !strcmp(g->status, "started") || !strcmp(g->status, "created");
        G->open = going ? LI_GAME_LIVE : LI_GAME_OVER;
        if (!going) { G->gone = 0; drop_game(id); }
    }
    pthread_mutex_unlock(&mu);
    free(g);
}
static int game_over(void) { pthread_mutex_lock(&mu); int o = S.game.open == LI_GAME_OVER; pthread_mutex_unlock(&mu); return o; }
static void *game_thread(void *arg) {
    struct targ *a = arg; int ep = a->ep, wait_ms = 500, loaded = 0; char hdr[800], path[80]; headers(hdr, sizeof hdr, a->token, 0);
    snprintf(path, sizeof path, "/api/board/game/stream/%s", a->id);
    while (atomic_load(&g_game_epoch) == ep) {
        char why[200]; int err, status;
        nstream *s = ns_open(g_host, g_port, g_tls, "GET", path, hdr, NULL, 15000, &status, &err, why, sizeof why);
        if (!s || status != 200) {
            LOG("game %s: %s%d", a->id, s ? "Lichess answered " : why, s ? status : 0); ns_close(s);
            if (s && (status == 404 || status == 401 || status == 403 || status == 400)) {
                pthread_mutex_lock(&mu); if (atomic_load(&g_game_epoch) == ep && !strcmp(S.game.id, a->id)) S.game.open = LI_GAME_FAILED; pthread_mutex_unlock(&mu);
                note(status == 404 ? "Lichess doesn't have that game." : "Lichess won't show that game here (%d).", status);
                break;
            }
            if (!loaded) note("Can't reach the game yet. Trying again.");
            nap(ep, &g_game_epoch, s && status == 429 ? 60000 : wait_ms); if (wait_ms < 8000) wait_ms *= 2;
            continue;
        }
        wait_ms = 500; int quiet = 0;
        while (atomic_load(&g_game_epoch) == ep) {
            char *line; int n = ns_line(s, &line, 1000);
            if (n == NET_TIMEOUT) { if (++quiet > 90) { LOG("game %s: nothing for 90 s, connecting again", a->id); break; } continue; }
            if (n < 0) { LOG("game %s: the stream ended (%s)", a->id, n == NET_CLOSED ? "closed" : ns_why(s)); break; }
            quiet = 0;
            if (n > 0) { on_game_line(a->id, line, (size_t)n); loaded = 1; }
        }
        ns_close(s);
        if (game_over()) break;   // (Lichess closes the stream when the game ends)
        nap(ep, &g_game_epoch, wait_ms);
    }
    memset(a->token, 0, sizeof a->token); free(a);
    return NULL;
}
static void token_copy(char *out, size_t n) { pthread_mutex_lock(&mu); snprintf(out, n, "%s", g_token); pthread_mutex_unlock(&mu); }
void li_open(const char *id) {
    struct targ *a = calloc(1, sizeof *a); if (!a) return;
    pthread_mutex_lock(&mu);
    int same = !strcmp(S.game.id, id) && (S.game.open == LI_GAME_LIVE || S.game.open == LI_GAME_LOADING);
    if (!same) {
        memset(&S.game, 0, sizeof S.game); snprintf(S.game.id, sizeof S.game.id, "%.15s", id); S.game.open = LI_GAME_LOADING; S.game.my_white = 1; S.game.gen = 1;
        for (int i = 0; i < S.n_games; i++) if (!strcmp(S.games[i].id, id)) S.game.my_white = S.games[i].white;
        a->ep = atomic_fetch_add(&g_game_epoch, 1) + 1; snprintf(a->id, sizeof a->id, "%.15s", id); snprintf(a->token, sizeof a->token, "%s", g_token);
    }
    pthread_mutex_unlock(&mu);
    if (same) { free(a); return; }
    LOG("game %s: opening", a->id);
    spawn(game_thread, a);
}
void li_close_game(void) { atomic_fetch_add(&g_game_epoch, 1); pthread_mutex_lock(&mu); memset(&S.game, 0, sizeof S.game); pthread_mutex_unlock(&mu); }

// ---- actions: one request after another
enum { A_PLAIN, A_MOVE, A_AI, A_ACCEPT };
struct action { int kind, ep; char method[8], path[160], body[160], id[16]; };
#define QN 16
static struct action q[QN]; static int qh, qn; static pthread_cond_t qcv = PTHREAD_COND_INITIALIZER; static int q_running;
static void *action_thread(void *arg) {
    (void)arg; http_client *h = NULL; int h_ep = -1;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (!qn) {
            struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 20;
            if (pthread_cond_timedwait(&qcv, &mu, &t) && !qn && h) { pthread_mutex_unlock(&mu); http_free(h); h = NULL; pthread_mutex_lock(&mu); }   // idle: let the connection go
        }
        struct action a = q[qh]; qh = (qh + 1) % QN; qn--;
        char token[600]; snprintf(token, sizeof token, "%s", g_token);
        pthread_mutex_unlock(&mu);
        if (a.ep != atomic_load(&g_epoch)) continue;   // asked before a sign-out
        if (h && h_ep != a.ep) { http_free(h); h = NULL; }
        if (!h) { h = http_new(g_host, g_port, g_tls); h_ep = a.ep; }
        char hdr[800]; headers(hdr, sizeof hdr, token, a.body[0] != 0); memset(token, 0, sizeof token);
        http_resp r; int e = h ? http_request(h, a.method, a.path, hdr, a.body, strlen(a.body), &r, 256 * 1024) : NET_ENOMEM;
        memset(hdr, 0, sizeof hdr);
        if (e != NET_OK) {
            LOG("%s %s: %s", a.method, a.path, h ? http_why(h) : "out of memory");
            pthread_mutex_lock(&mu); if (a.kind == A_MOVE) S.move_failed++; if (a.kind == A_AI || a.kind == A_ACCEPT) g_expect[0] = 0; pthread_mutex_unlock(&mu);
            note(a.kind == A_MOVE ? "The move didn't reach Lichess (%s)." : "Lichess couldn't be reached (%s).", net_strerror(e));
            continue;
        }
        LOG("%s %s: %d", a.method, a.path, r.status);
        if (r.status >= 200 && r.status < 300) {
            if (a.kind == A_AI) {   // the answer names the game
                js j; js_init(&j, r.body, r.len); char k[24], id[16] = "";
                if (js_obj(&j)) while (js_key(&j, k, sizeof k)) { if (!strcmp(k, "id")) js_str(&j, id, sizeof id); else js_skip(&j); }
                if (id[0]) { pthread_mutex_lock(&mu); snprintf(S.started, sizeof S.started, "%s", id); S.started_gen++; g_expect[0] = 0; pthread_mutex_unlock(&mu); }
            }
        } else {
            char why[120]; error_text(r.body, r.len, why, sizeof why);
            pthread_mutex_lock(&mu); if (a.kind == A_MOVE) S.move_failed++; if (a.kind == A_AI || a.kind == A_ACCEPT) g_expect[0] = 0; if (a.kind == A_ACCEPT) drop_in(a.id); pthread_mutex_unlock(&mu);
            if (r.status == 401) note("Lichess no longer accepts this sign-in. Sign in again in Settings.");
            else if (r.status == 429) note("Lichess asks for a pause. Wait a minute, then try again.");
            else note("Lichess: %s", why[0] ? why : a.kind == A_MOVE ? "that move wasn't accepted." : "that didn't work.");
        }
        http_resp_free(&r);
    }
    return NULL;
}
static void act(int kind, const char *id, const char *method, const char *body, const char *path_fmt, ...) {
    struct action a; memset(&a, 0, sizeof a); a.kind = kind; a.ep = atomic_load(&g_epoch);
    snprintf(a.method, sizeof a.method, "%s", method); snprintf(a.body, sizeof a.body, "%s", body ? body : ""); snprintf(a.id, sizeof a.id, "%.15s", id ? id : "");
    va_list ap; va_start(ap, path_fmt); vsnprintf(a.path, sizeof a.path, path_fmt, ap); va_end(ap);
    pthread_mutex_lock(&mu);
    if (!q_running) { q_running = 1; pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1 << 20); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED); if (pthread_create(&t, &at, action_thread, NULL)) q_running = 0; pthread_attr_destroy(&at); }
    if (qn < QN) { q[(qh + qn) % QN] = a; qn++; pthread_cond_signal(&qcv); }
    pthread_mutex_unlock(&mu);
}
static int safe_id(const char *s) { size_t n = strlen(s); if (!n || n > 15) return 0; for (; *s; s++) if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9'))) return 0; return 1; }
void li_move(const char *uci) {
    char id[16]; pthread_mutex_lock(&mu); snprintf(id, sizeof id, "%s", S.game.id); pthread_mutex_unlock(&mu);
    if (safe_id(id) && safe_id(uci)) act(A_MOVE, id, "POST", NULL, "/api/board/game/%s/move/%s", id, uci);
}
void li_game_do(const char *what) {
    char id[16]; pthread_mutex_lock(&mu); snprintf(id, sizeof id, "%s", S.game.id); pthread_mutex_unlock(&mu);
    if (safe_id(id)) act(A_PLAIN, id, "POST", NULL, "/api/board/game/%s/%s", id, what);
}
void li_accept(const char *id) {
    if (!safe_id(id)) return;
    pthread_mutex_lock(&mu); snprintf(g_expect, sizeof g_expect, "%s", id); pthread_mutex_unlock(&mu);
    act(A_ACCEPT, id, "POST", NULL, "/api/challenge/%s/accept", id);
}
void li_decline(const char *id) {
    if (!safe_id(id)) return;
    pthread_mutex_lock(&mu); drop_in(id); pthread_mutex_unlock(&mu);
    act(A_PLAIN, id, "POST", NULL, "/api/challenge/%s/decline", id);
}
static void clock_form(char *out, size_t n, int limit_s, int inc_s, int days, const char *color) {
    int k = days > 0 ? snprintf(out, n, "days=%d", days) : snprintf(out, n, "clock.limit=%d&clock.increment=%d", limit_s, inc_s);
    snprintf(out + k, n - (size_t)k, "&color=%s&variant=standard", !strcmp(color, "white") || !strcmp(color, "black") ? color : "random");
}
void li_play_ai(int level, int limit_s, int inc_s, const char *color) {
    char body[160], form[120]; clock_form(form, sizeof form, limit_s, inc_s, 0, color);
    snprintf(body, sizeof body, "level=%d&%s", level < 1 ? 1 : level > 8 ? 8 : level, form);
    act(A_AI, NULL, "POST", body, "/api/challenge/ai");
}

// ---- the challenge the player sends
static void *challenge_thread(void *arg) {
    struct targ *a = arg; int ep = a->ep; char hdr[800], why[200]; headers(hdr, sizeof hdr, a->token, 1); int err, status, done = 0;
    nstream *s = ns_open(g_host, g_port, g_tls, "POST", a->path, hdr, a->body, 15000, &status, &err, why, sizeof why);
    memset(hdr, 0, sizeof hdr);
    if (!s) {
        LOG("challenge: %s", why);
        pthread_mutex_lock(&mu); if (atomic_load(&g_chal_epoch) == ep) S.out = LI_OUT_FAILED; pthread_mutex_unlock(&mu);
        note("The challenge didn't reach Lichess (%s).", net_strerror(err));
        free(a); return NULL;
    }
    LOG("challenge: Lichess answered %d", status);
    while (atomic_load(&g_chal_epoch) == ep && !done) {
        char *line; int n = ns_line(s, &line, 500);
        if (n == NET_TIMEOUT || n == 0) continue;
        if (n < 0) break;
        if (status != 200) {
            char text[120]; error_text(line, (size_t)n, text, sizeof text);
            pthread_mutex_lock(&mu); if (atomic_load(&g_chal_epoch) == ep) S.out = LI_OUT_FAILED; pthread_mutex_unlock(&mu);
            note(status == 404 ? "Lichess has no player called %.40s." : status == 429 ? "Lichess asks for a pause. Wait a minute, then try again." : "Lichess: %.120s", status == 404 ? a->user : text[0] ? text : "the challenge wasn't accepted.");
            done = 1; break;
        }
        // the first line is the challenge (its id at the top, or inside "challenge"); the last says how it ended
        js j; js_init(&j, line, (size_t)n); char k[24], k2[24], id[16] = "", fin[16] = "";
        if (js_obj(&j)) while (js_key(&j, k, sizeof k)) {
            if (!strcmp(k, "id") && js_type(&j) == '"') js_str(&j, id, sizeof id); else if (!strcmp(k, "done")) js_str(&j, fin, sizeof fin);
            else if (!strcmp(k, "challenge") && js_type(&j) == '{') { js_obj(&j); while (js_key(&j, k2, sizeof k2)) { if (!strcmp(k2, "id") && js_type(&j) == '"') js_str(&j, id, sizeof id); else js_skip(&j); } }
            else js_skip(&j);
        }
        pthread_mutex_lock(&mu);
        if (atomic_load(&g_chal_epoch) == ep) {
            if (!fin[0] && S.out == LI_OUT_SENDING) {
                S.out = LI_OUT_WAITING;
                if (id[0]) { snprintf(g_out_id, sizeof g_out_id, "%s", id); snprintf(g_expect, sizeof g_expect, "%s", id); }
                LOG("challenge %s: waiting for an answer", id[0] ? id : "(no id yet)");
            }
            else if (!strcmp(fin, "accepted")) { if (S.out != LI_OUT_ACCEPTED) S.out = LI_OUT_ACCEPTED; done = 1; }
            else if (!strcmp(fin, "declined")) { if (S.out == LI_OUT_WAITING) { S.out = LI_OUT_DECLINED; snprintf(S.note, sizeof S.note, "%.40s declined.", a->user); S.note_gen++; } g_out_id[0] = 0; done = 1; }
            else if (fin[0]) { S.out = LI_OUT_NONE; g_out_id[0] = 0; done = 1; }
        }
        pthread_mutex_unlock(&mu);
        if (!a->keep) done = 1;   // a correspondence challenge stays up by itself: the event stream brings its answer
    }
    ns_close(s);
    pthread_mutex_lock(&mu);
    if (atomic_load(&g_chal_epoch) == ep && !done && (S.out == LI_OUT_SENDING || S.out == LI_OUT_WAITING)) {   // the connection went before an answer came
        S.out = LI_OUT_FAILED; g_out_id[0] = 0; snprintf(S.note, sizeof S.note, "The challenge was dropped. Send it again."); S.note_gen++;
    }
    pthread_mutex_unlock(&mu);
    memset(a->token, 0, sizeof a->token); free(a);
    return NULL;
}
void li_challenge_send(const char *user, int limit_s, int inc_s, int days, const char *color) {
    struct targ *a = calloc(1, sizeof *a); if (!a) return;
    char who[LI_NAME * 3], form[120]; escape(who, sizeof who, user); clock_form(form, sizeof form, limit_s, inc_s, days, color);
    snprintf(a->path, sizeof a->path, "/api/challenge/%s", who); a->keep = days <= 0;
    snprintf(a->body, sizeof a->body, "rated=false&%s%s", form, a->keep ? "&keepAliveStream=true" : "");
    snprintf(a->user, sizeof a->user, "%s", user);
    pthread_mutex_lock(&mu);
    a->ep = atomic_fetch_add(&g_chal_epoch, 1) + 1; snprintf(a->token, sizeof a->token, "%s", g_token);
    S.out = LI_OUT_SENDING; snprintf(S.out_to, sizeof S.out_to, "%s", user); g_out_id[0] = 0;
    pthread_mutex_unlock(&mu);
    spawn(challenge_thread, a);
}
void li_challenge_cancel(void) {
    char id[16];
    atomic_fetch_add(&g_chal_epoch, 1);   // its thread closes the connection: Lichess takes a real-time challenge down with it
    pthread_mutex_lock(&mu); snprintf(id, sizeof id, "%s", g_out_id); g_out_id[0] = 0; g_expect[0] = 0; S.out = LI_OUT_NONE; pthread_mutex_unlock(&mu);
    if (safe_id(id)) act(A_PLAIN, id, "POST", NULL, "/api/challenge/%s/cancel", id);
}

// ---- signing in and out
void li_start(const char *token) {
    li_stop();
    if (!token || !li_token_ok(token)) return;
    struct targ *a = calloc(1, sizeof *a); if (!a) return;
    pthread_mutex_lock(&mu);
    snprintf(g_token, sizeof g_token, "%s", token); snprintf(a->token, sizeof a->token, "%s", token);
    a->ep = atomic_load(&g_epoch); S.state = LI_CONNECTING;
    pthread_mutex_unlock(&mu);
    spawn(event_thread, a);
}
void li_stop(void) {
    atomic_fetch_add(&g_epoch, 1); atomic_fetch_add(&g_game_epoch, 1); atomic_fetch_add(&g_chal_epoch, 1);
    pthread_mutex_lock(&mu);
    int note_gen = S.note_gen, started_gen = S.started_gen, move_failed = S.move_failed;
    memset(&S, 0, sizeof S); S.note_gen = note_gen; S.started_gen = started_gen; S.move_failed = move_failed;   // (counters only ever go up)
    memset(g_token, 0, sizeof g_token); g_me_id[0] = g_out_id[0] = g_expect[0] = 0; qn = 0;
    pthread_mutex_unlock(&mu);
}
int li_exchange(const char *code, const char *verifier, const char *redirect, const char *client, char *token, size_t n, char *why, size_t why_n) {
    char body[2200], c[700], v[300], r[400], cl[100]; escape(c, sizeof c, code); escape(v, sizeof v, verifier); escape(r, sizeof r, redirect); escape(cl, sizeof cl, client);
    snprintf(body, sizeof body, "grant_type=authorization_code&code=%s&code_verifier=%s&redirect_uri=%s&client_id=%s", c, v, r, cl);
    token[0] = 0; if (why_n) why[0] = 0;
    http_client *h = http_new(g_host, g_port, g_tls); http_resp resp;
    int e = h ? http_request(h, "POST", "/api/token", "User-Agent: " LI_AGENT "\r\nContent-Type: application/x-www-form-urlencoded\r\n", body, strlen(body), &resp, 64 * 1024) : NET_ENOMEM;
    memset(body, 0, sizeof body);
    if (e != NET_OK) { snprintf(why, why_n, "Lichess couldn't be reached (%s).", net_strerror(e)); LOG("token: %s", h ? http_why(h) : "out of memory"); http_free(h); return -1; }
    js j; js_init(&j, resp.body, resp.len); char k[24], err[120] = "", desc[160] = "";
    if (js_obj(&j)) while (js_key(&j, k, sizeof k)) {
        if (!strcmp(k, "access_token")) js_str(&j, token, n); else if (!strcmp(k, "error")) js_str(&j, err, sizeof err);
        else if (!strcmp(k, "error_description")) js_str(&j, desc, sizeof desc); else js_skip(&j);
    }
    LOG("token: Lichess answered %d", resp.status);
    int ok = resp.status == 200 && li_token_ok(token);
    if (!ok) { token[0] = 0; snprintf(why, why_n, "Lichess didn't give a sign-in (%d%s%.100s).", resp.status, desc[0] || err[0] ? ": " : "", desc[0] ? desc : err); }
    memset(resp.body, 0, resp.len); http_resp_free(&resp); http_free(h);
    return ok ? 0 : -1;
}
int li_revoke(const char *token) {
    if (!li_token_ok(token)) return -1;
    char hdr[800]; headers(hdr, sizeof hdr, token, 0);
    http_client *h = http_new(g_host, g_port, g_tls); http_resp r; int e = h ? http_request(h, "DELETE", "/api/token", hdr, NULL, 0, &r, 64 * 1024) : NET_ENOMEM;
    memset(hdr, 0, sizeof hdr);
    int ok = e == NET_OK && r.status >= 200 && r.status < 300;
    LOG("sign-out: %s%d", e == NET_OK ? "Lichess answered " : "not reached ", e == NET_OK ? r.status : e);
    if (e == NET_OK) http_resp_free(&r);
    http_free(h);
    return ok ? 0 : -1;
}
