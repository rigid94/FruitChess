// fake_lichess.c - see fake_lichess.h. A thread per connection; everything it knows is under one lock, and every
// change wakes the streams so they send what is new. Streams are chunked, their lines cut across chunks on purpose.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "bearssl.h"
#include "chess.h"
#include "fake_lichess.h"

typedef struct { int used, me_white, ai, ver, gone, claim, gone_ver, wdraw, bdraw; char id[16], opp[40], moves[4000], status[24], winner[8]; long wtime, btime; } game;
typedef struct { int used; char id[16], from[40], speed[20], variant[24]; int rating; } chal;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int g_ls = -1, g_stop, g_kick, g_revoked, g_fail_next, g_withdrawn, g_ids;
static game games[8]; static chal chals[4];
static char *events[256]; static int n_events;                 // lines for the event stream, in order
static char *seen[512]; static int n_seen;                     // "METHOD /path" of every request
static int out_open, out_answer; static char out_id[16], out_user[40], out_last[400];   // the player's challenge (answer: 1 accept, 2 decline)
static char g_pkce[80];

static void wake(void) { pthread_cond_broadcast(&cv); }
static void wait_a_bit(int ms) {   // (m held)
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_nsec += (long)ms * 1000000; t.tv_sec += t.tv_nsec / 1000000000; t.tv_nsec %= 1000000000;
    pthread_cond_timedwait(&cv, &m, &t);
}
static void event(const char *fmt, ...) {   // (m held)
    char line[1200]; va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
    if (n_events < 256) events[n_events++] = strdup(line);
    wake();
}
static game *find(const char *id) { for (int i = 0; i < 8; i++) if (games[i].used && !strcmp(games[i].id, id)) return &games[i]; return NULL; }
static void game_start_line(char *out, size_t n, const game *g) {
    ch_pos p; ch_start(&p); ch_play(&p, g->moves, NULL);
    snprintf(out, n, "{\"type\":\"gameStart\",\"game\":{\"gameId\":\"%s\",\"fullId\":\"%sabcd\",\"color\":\"%s\",\"fen\":\"x\",\"hasMoved\":false,\"isMyTurn\":%s,"
             "\"lastMove\":\"\",\"opponent\":{\"id\":\"%s\",\"username\":\"%s\",\"rating\":1600},\"perf\":\"rapid\",\"rated\":false,\"secondsLeft\":600,\"source\":\"friend\","
             "\"status\":{\"id\":20,\"name\":\"started\"},\"speed\":\"rapid\",\"variant\":{\"key\":\"standard\",\"name\":\"Standard\"},\"compat\":{\"bot\":false,\"board\":true},\"id\":\"%s\"}}",
             g->id, g->id, g->me_white ? "white" : "black", p.white == g->me_white ? "true" : "false", g->opp, g->opp, g->id);
}
static game *new_game(const char *id, int me_white, const char *opp, const char *moves, int ai) {   // (m held)
    for (int i = 0; i < 8; i++) if (!games[i].used) {
        game *g = &games[i]; memset(g, 0, sizeof *g); g->used = 1; g->me_white = me_white; g->ai = ai; g->ver = 1;
        snprintf(g->id, sizeof g->id, "%s", id); snprintf(g->opp, sizeof g->opp, "%s", opp); snprintf(g->moves, sizeof g->moves, "%s", moves);
        snprintf(g->status, sizeof g->status, "started"); g->wtime = g->btime = 600000;
        char line[1200]; game_start_line(line, sizeof line, g); event("%s", line);
        return g;
    }
    return NULL;
}
static void chal_line(char *out, size_t n, const char *type, const chal *c) {
    snprintf(out, n, "{\"type\":\"%s\",\"challenge\":{\"id\":\"%s\",\"url\":\"https://lichess.org/%s\",\"status\":\"created\",\"challenger\":{\"id\":\"%s\",\"name\":\"%s\",\"rating\":%d,\"title\":null},"
             "\"destUser\":{\"id\":\"" FAKE_ME "\",\"name\":\"Kiwi\",\"rating\":1500},\"variant\":{\"key\":\"%s\",\"name\":\"x\",\"short\":\"x\"},\"rated\":false,\"speed\":\"%s\","
             "\"timeControl\":{\"type\":\"clock\",\"limit\":600,\"increment\":0,\"show\":\"10+0\"},\"color\":\"random\",\"finalColor\":\"white\",\"perf\":{\"icon\":\"x\",\"name\":\"Rapid\"}},"
             "\"compat\":{\"bot\":false,\"board\":true}}", type, c->id, c->id, c->from, c->from, c->rating, c->variant, c->speed);
}
static void state_line(char *out, size_t n, const game *g) {
    snprintf(out, n, "{\"type\":\"gameState\",\"moves\":\"%s\",\"wtime\":%ld,\"btime\":%ld,\"winc\":0,\"binc\":0,\"status\":\"%s\"%s%s%s%s%s}", g->moves, g->wtime, g->btime, g->status,
             g->winner[0] ? ",\"winner\":\"" : "", g->winner, g->winner[0] ? "\"" : "", g->wdraw ? ",\"wdraw\":true" : "", g->bdraw ? ",\"bdraw\":true" : "");
}
// a move for one side: 0 played; -1 not that side's turn or not legal
static int move(game *g, const char *uci, int white) {   // (m held)
    ch_pos p; ch_start(&p); ch_play(&p, g->moves, NULL); ch_move mv;
    if (strcmp(g->status, "started") || p.white != white || !ch_parse(&p, uci, &mv)) return -1;
    size_t l = strlen(g->moves); snprintf(g->moves + l, sizeof g->moves - l, "%s%s", l ? " " : "", uci);
    ch_make(&p, mv); *(white ? &g->wtime : &g->btime) -= 1000; g->wdraw = g->bdraw = 0;
    int st = ch_state(&p);
    if (st == CH_MATE) { snprintf(g->status, sizeof g->status, "mate"); snprintf(g->winner, sizeof g->winner, "%s", white ? "white" : "black"); }
    else if (st == CH_STALEMATE) snprintf(g->status, sizeof g->status, "stalemate");
    if (st != CH_GOING) event("{\"type\":\"gameFinish\",\"game\":{\"gameId\":\"%s\",\"color\":\"%s\",\"opponent\":{\"id\":\"%s\",\"username\":\"%s\"}}}", g->id, g->me_white ? "white" : "black", g->opp, g->opp);
    g->ver++; wake(); return 0;
}
static void finish(game *g, const char *status, const char *winner) {   // (m held)
    if (strcmp(g->status, "started")) return;
    snprintf(g->status, sizeof g->status, "%s", status); snprintf(g->winner, sizeof g->winner, "%s", winner); g->ver++;
    event("{\"type\":\"gameFinish\",\"game\":{\"gameId\":\"%s\",\"color\":\"%s\",\"opponent\":{\"id\":\"%s\",\"username\":\"%s\"}}}", g->id, g->me_white ? "white" : "black", g->opp, g->opp);
}

// ---- what the test does
void fake_game(const char *id, int me_white, const char *opp, const char *moves) { pthread_mutex_lock(&m); new_game(id, me_white, opp, moves, 0); pthread_mutex_unlock(&m); }
void fake_incoming(const char *id, const char *from, int rating, const char *speed, const char *variant) {
    pthread_mutex_lock(&m);
    for (int i = 0; i < 4; i++) if (!chals[i].used) {
        chal *c = &chals[i]; c->used = 1; c->rating = rating; snprintf(c->id, sizeof c->id, "%s", id); snprintf(c->from, sizeof c->from, "%s", from);
        snprintf(c->speed, sizeof c->speed, "%s", speed); snprintf(c->variant, sizeof c->variant, "%s", variant);
        char line[1200]; chal_line(line, sizeof line, "challenge", c); event("%s", line); break;
    }
    pthread_mutex_unlock(&m);
}
void fake_incoming_cancel(const char *id) {
    pthread_mutex_lock(&m);
    for (int i = 0; i < 4; i++) if (chals[i].used && !strcmp(chals[i].id, id)) { char line[1200]; chal_line(line, sizeof line, "challengeCanceled", &chals[i]); event("%s", line); chals[i].used = 0; }
    pthread_mutex_unlock(&m);
}
void fake_answer(int accept) { pthread_mutex_lock(&m); if (out_open) out_answer = accept ? 1 : 2; wake(); pthread_mutex_unlock(&m); }
int fake_challenge_open(void) { pthread_mutex_lock(&m); int o = out_open; pthread_mutex_unlock(&m); return o; }
int fake_withdrawn(void) { pthread_mutex_lock(&m); int o = g_withdrawn; pthread_mutex_unlock(&m); return o; }
const char *fake_last_challenge(void) { return out_last; }
int fake_opp_move(const char *id, const char *uci) { pthread_mutex_lock(&m); game *g = find(id); int r = g ? move(g, uci, !g->me_white) : -1; pthread_mutex_unlock(&m); return r; }
void fake_end(const char *id, const char *status, const char *winner) { pthread_mutex_lock(&m); game *g = find(id); if (g) finish(g, status, winner); pthread_mutex_unlock(&m); }
void fake_gone(const char *id, int gone, int secs) { pthread_mutex_lock(&m); game *g = find(id); if (g) { g->gone = gone; g->claim = secs; g->gone_ver++; wake(); } pthread_mutex_unlock(&m); }
void fake_opp_draw(const char *id, int on) { pthread_mutex_lock(&m); game *g = find(id); if (g) { *(g->me_white ? &g->bdraw : &g->wdraw) = on; g->ver++; wake(); } pthread_mutex_unlock(&m); }
const char *fake_moves(const char *id) { static char b[4000]; pthread_mutex_lock(&m); game *g = find(id); snprintf(b, sizeof b, "%s", g ? g->moves : ""); pthread_mutex_unlock(&m); return b; }
const char *fake_status(const char *id) { static char b[24]; pthread_mutex_lock(&m); game *g = find(id); snprintf(b, sizeof b, "%s", g ? g->status : ""); pthread_mutex_unlock(&m); return b; }
int fake_requests(const char *prefix) { int n = 0; pthread_mutex_lock(&m); for (int i = 0; i < n_seen; i++) n += !strncmp(seen[i], prefix, strlen(prefix)); pthread_mutex_unlock(&m); return n; }
void fake_kick(void) { pthread_mutex_lock(&m); g_kick++; wake(); pthread_mutex_unlock(&m); }
void fake_expect_pkce(const char *c) { pthread_mutex_lock(&m); snprintf(g_pkce, sizeof g_pkce, "%s", c); pthread_mutex_unlock(&m); }
int fake_revoked(void) { pthread_mutex_lock(&m); int r = g_revoked; pthread_mutex_unlock(&m); return r; }
void fake_fail_next(int status) { pthread_mutex_lock(&m); g_fail_next = status; pthread_mutex_unlock(&m); }

// ---- HTTP
static int send_all(int fd, const char *b, size_t n) { while (n) { ssize_t k = send(fd, b, n, MSG_NOSIGNAL); if (k <= 0) return -1; b += k; n -= (size_t)k; } return 0; }
static int answer(int fd, int status, const char *body) {
    char head[300]; int n = snprintf(head, sizeof head, "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n", status, strlen(body));
    return send_all(fd, head, (size_t)n) || send_all(fd, body, strlen(body));
}
static int stream_head(int fd) { const char *h = "HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\nTransfer-Encoding: chunked\r\n\r\n"; return send_all(fd, h, strlen(h)); }
static int chunk(int fd, const char *b, size_t n) { char h[16]; int k = snprintf(h, sizeof h, "%zx\r\n", n); return send_all(fd, h, (size_t)k) || send_all(fd, b, n) || send_all(fd, "\r\n", 2); }
static int line_out(int fd, const char *line) {   // one line, cut in two chunks somewhere in the middle
    size_t n = strlen(line), cut = n > 3 ? n / 3 : 0;
    if (cut && chunk(fd, line, cut)) return -1;
    return chunk(fd, line + cut, n - cut) || chunk(fd, "\n", 1);
}
static int gone_away(int fd) { char c; return recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) == 0; }   // the client closed it
static void b64url(const uint8_t *in, size_t n, char *out) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"; size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18]; out[o++] = T[v >> 12 & 63]; if (i + 1 < n) out[o++] = T[v >> 6 & 63]; if (i + 2 < n) out[o++] = T[v & 63];
    }
    out[o] = 0;
}
static void form(const char *body, const char *name, char *out, size_t n) {   // name=value, decoded
    size_t nl = strlen(name); out[0] = 0;
    for (const char *p = body; p && *p; ) {
        const char *e = strchr(p, '&'); size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l > nl && !strncmp(p, name, nl) && p[nl] == '=') {
            size_t o = 0;
            for (size_t i = nl + 1; i < l && o + 1 < n; i++) {
                if (p[i] == '%' && i + 2 < l + 0) { char h[3] = {p[i + 1], p[i + 2], 0}; out[o++] = (char)strtol(h, NULL, 16); i += 2; } else out[o++] = p[i] == '+' ? ' ' : p[i];
            }
            out[o] = 0; return;
        }
        p = e ? e + 1 : NULL;
    }
}

static void events_stream(int fd) {
    if (stream_head(fd)) return;
    pthread_mutex_lock(&m);
    int at = n_events, kick = g_kick; char line[1200];
    // it opens with everything current
    for (int i = 0; i < 4; i++) if (chals[i].used) { chal_line(line, sizeof line, "challenge", &chals[i]); if (line_out(fd, line)) goto out; }
    for (int i = 0; i < 8; i++) if (games[i].used && !strcmp(games[i].status, "started")) { game_start_line(line, sizeof line, &games[i]); if (line_out(fd, line)) goto out; }
    while (!g_stop && kick == g_kick && !g_revoked) {
        while (at < n_events) if (line_out(fd, events[at++])) goto out;
        wait_a_bit(150);
        if (at == n_events && (chunk(fd, "\n", 1) || gone_away(fd))) break;   // the keep-alive
    }
out:
    pthread_mutex_unlock(&m);
}
static void game_stream(int fd, const char *id) {
    pthread_mutex_lock(&m);
    game *g = find(id);
    if (!g) { pthread_mutex_unlock(&m); answer(fd, 404, "{\"error\":\"Not found.\"}"); return; }
    char line[6000], st[4600]; int ver = g->ver, gone_ver = g->gone_ver, kick = g_kick; state_line(st, sizeof st, g);
    char me[120], opp[160];
    snprintf(me, sizeof me, "{\"id\":\"" FAKE_ME "\",\"name\":\"Kiwi\",\"title\":null,\"rating\":1500,\"provisional\":true}");
    if (g->ai) snprintf(opp, sizeof opp, "{\"aiLevel\":%d}", g->ai); else snprintf(opp, sizeof opp, "{\"id\":\"%s\",\"name\":\"%s\",\"title\":null,\"rating\":1600}", g->opp, g->opp);
    snprintf(line, sizeof line, "{\"id\":\"%s\",\"variant\":{\"key\":\"standard\",\"name\":\"Standard\",\"short\":\"Std\"},\"speed\":\"rapid\",\"perf\":{\"name\":\"Rapid\"},\"rated\":false,\"createdAt\":1,"
             "\"white\":%s,\"black\":%s,\"initialFen\":\"startpos\",\"clock\":{\"initial\":600000,\"increment\":0},\"type\":\"gameFull\",\"state\":%s}", g->id, g->me_white ? me : opp, g->me_white ? opp : me, st);
    if (stream_head(fd) || line_out(fd, line)) goto out;
    while (!g_stop && kick == g_kick) {
        if (g->ver != ver) { ver = g->ver; state_line(st, sizeof st, g); if (line_out(fd, st)) goto out; }
        if (g->gone_ver != gone_ver) {
            gone_ver = g->gone_ver; snprintf(line, sizeof line, "{\"type\":\"opponentGone\",\"gone\":%s,\"claimWinInSeconds\":%d}", g->gone ? "true" : "false", g->claim);
            if (line_out(fd, line)) goto out;
        }
        if (strcmp(g->status, "started")) { send_all(fd, "0\r\n\r\n", 5); break; }   // over: the stream ends
        wait_a_bit(150);
        if (g->ver == ver && g->gone_ver == gone_ver && (chunk(fd, "\n", 1) || gone_away(fd))) break;
    }
out:
    pthread_mutex_unlock(&m);
}
static void challenge(int fd, const char *user, const char *body) {
    char keep[8], id[16], line[900]; form(body, "keepAliveStream", keep, sizeof keep);
    pthread_mutex_lock(&m);
    snprintf(out_last, sizeof out_last, "%s %s", user, body);
    if (!strcasecmp(user, "nobody")) { pthread_mutex_unlock(&m); answer(fd, 404, "{\"error\":\"No such user: nobody\"}"); return; }
    snprintf(id, sizeof id, "chal%04d", ++g_ids); snprintf(out_id, sizeof out_id, "%s", id); snprintf(out_user, sizeof out_user, "%s", user); out_open = 1; out_answer = 0;
    snprintf(line, sizeof line, "{\"id\":\"%s\",\"url\":\"https://lichess.org/%s\",\"status\":\"created\",\"challenger\":{\"id\":\"" FAKE_ME "\",\"name\":\"Kiwi\",\"rating\":1500},"
             "\"destUser\":{\"id\":\"%s\",\"name\":\"%s\",\"rating\":1600},\"variant\":{\"key\":\"standard\"},\"rated\":false,\"speed\":\"rapid\",\"color\":\"random\"}", id, id, user, user);
    event("{\"type\":\"challenge\",\"challenge\":%s,\"compat\":{\"bot\":false,\"board\":true}}", line);   // (the challenger hears of it too)
    int kick = g_kick;
    if (strcmp(keep, "true")) { pthread_mutex_unlock(&m); answer(fd, 200, line); return; }   // not kept: it stays up for the test to answer
    if (stream_head(fd) || line_out(fd, line)) { out_open = 0; g_withdrawn++; pthread_mutex_unlock(&m); return; }
    while (!g_stop) {
        if (out_answer || !out_open) break;
        if (kick != g_kick || gone_away(fd)) { out_open = 0; g_withdrawn++; break; }   // the connection went: the challenge with it
        wait_a_bit(100);
    }
    if (out_answer == 1) { out_open = 0; new_game(id, 1, user, "", 0); line_out(fd, "{\"done\":\"accepted\"}"); send_all(fd, "0\r\n\r\n", 5); }
    else if (out_answer == 2) {
        out_open = 0; line_out(fd, "{\"done\":\"declined\"}"); send_all(fd, "0\r\n\r\n", 5);
        event("{\"type\":\"challengeDeclined\",\"challenge\":{\"id\":\"%s\",\"status\":\"declined\",\"challenger\":{\"id\":\"" FAKE_ME "\",\"name\":\"Kiwi\"},\"destUser\":{\"id\":\"%s\",\"name\":\"%s\"},\"declineReason\":\"I'm not accepting challenges at the moment.\",\"declineReasonKey\":\"generic\"}}", id, user, user);
    } else if (!out_open && !out_answer && !g_stop) { line_out(fd, "{\"done\":\"canceled\"}"); send_all(fd, "0\r\n\r\n", 5); }
    out_answer = 0;
    pthread_mutex_unlock(&m);
}

// one request: 1 keep the connection, 0 close it
static int handle(int fd, const char *method, char *path, const char *auth, const char *body) {
    char what[300]; snprintf(what, sizeof what, "%s %s", method, path);
    pthread_mutex_lock(&m);
    if (n_seen < 512) seen[n_seen++] = strdup(what);
    int fail = g_fail_next, revoked = g_revoked; g_fail_next = 0;
    pthread_mutex_unlock(&m);
    if (!strcmp(what, "POST /api/token")) {
        char code[100], ver[200], redirect[200], client[60], grant[60], want[64]; uint8_t hash[32];
        form(body, "code", code, sizeof code); form(body, "code_verifier", ver, sizeof ver); form(body, "redirect_uri", redirect, sizeof redirect);
        form(body, "client_id", client, sizeof client); form(body, "grant_type", grant, sizeof grant);
        br_sha256_context c; br_sha256_init(&c); br_sha256_update(&c, ver, strlen(ver)); br_sha256_out(&c, hash); b64url(hash, 32, want);
        pthread_mutex_lock(&m); int ok = !strcmp(want, g_pkce); pthread_mutex_unlock(&m);
        if (strcmp(grant, "authorization_code") || strcmp(code, "goodcode") || !client[0] || strncmp(redirect, "http://", 7)) return !answer(fd, 400, "{\"error\":\"invalid_grant\",\"error_description\":\"bad code\"}");
        if (strlen(ver) < 43 || !ok) return !answer(fd, 400, "{\"error\":\"invalid_grant\",\"error_description\":\"hash of code_verifier does not match code_challenge\"}");
        return !answer(fd, 200, "{\"token_type\":\"Bearer\",\"access_token\":\"" FAKE_TOKEN "\",\"expires_in\":31536000}");
    }
    if (strcmp(auth, "Bearer " FAKE_TOKEN) || revoked) return !answer(fd, 401, "{\"error\":\"No such token\"}");
    if (!strcmp(what, "GET /api/stream/event")) { events_stream(fd); return 0; }
    if (!strncmp(what, "GET /api/board/game/stream/", 27)) { game_stream(fd, what + 27); return 0; }
    if (!strncmp(what, "POST /api/challenge/", 20) && !strchr(what + 20, '/') && strcmp(what + 20, "ai")) { challenge(fd, what + 20, body); return 0; }
    if (fail) return !answer(fd, fail, fail == 429 ? "{\"error\":\"Too many requests. Try again later.\"}" : "{\"error\":\"Something broke.\"}");
    if (!strcmp(what, "GET /api/account")) return !answer(fd, 200, "{\"id\":\"" FAKE_ME "\",\"username\":\"Kiwi\",\"perfs\":{\"rapid\":{\"games\":3,\"rating\":1500}},\"createdAt\":1,\"count\":{\"all\":3}}");
    if (!strcmp(what, "DELETE /api/token")) { pthread_mutex_lock(&m); g_revoked = 1; wake(); pthread_mutex_unlock(&m); return !answer(fd, 204, ""); }
    char id[40] = "", act[60] = "", arg[60] = ""; int r = 400; const char *err = "{\"error\":\"Bad request\"}";
    pthread_mutex_lock(&m);
    if (!strcmp(what, "POST /api/challenge/ai")) {
        char lv[8], color[12], body_out[200], gid[16]; form(body, "level", lv, sizeof lv); form(body, "color", color, sizeof color);
        snprintf(gid, sizeof gid, "aigm%04d", ++g_ids);
        game *g = new_game(gid, strcmp(color, "black") != 0, "ai", "", atoi(lv) ? atoi(lv) : 1);
        pthread_mutex_unlock(&m);
        snprintf(body_out, sizeof body_out, "{\"id\":\"%s\",\"fullId\":\"%sabcd\",\"variant\":{\"key\":\"standard\"},\"speed\":\"rapid\",\"player\":\"white\"}", gid, gid);
        return g ? !answer(fd, 201, body_out) : !answer(fd, 400, err);
    }
    if (sscanf(path, "/api/challenge/%39[^/]/%59s", id, act) == 2) {
        chal *c = NULL; for (int i = 0; i < 4; i++) if (chals[i].used && !strcmp(chals[i].id, id)) c = &chals[i];
        if (!strcmp(act, "cancel") && !strcmp(id, out_id)) { if (out_open) { out_open = 0; g_withdrawn++; wake(); } r = 200; }
        else if (!c) { r = 404; err = "{\"error\":\"Not found.\"}"; }
        else if (!strcmp(act, "accept")) { c->used = 0; new_game(id, 0, c->from, "", 0); r = 200; }
        else if (!strcmp(act, "decline")) { c->used = 0; r = 200; }
    } else if (sscanf(path, "/api/board/game/%39[^/]/%59[^/]/%59s", id, act, arg) >= 2) {
        game *g = find(id);
        if (!g) { r = 404; err = "{\"error\":\"Not found.\"}"; }
        else if (!strcmp(act, "move")) { if (!move(g, arg, g->me_white)) r = 200; else err = "{\"error\":\"Piece on e2 cannot move there\"}"; }
        else if (!strcmp(act, "resign")) { finish(g, "resign", g->me_white ? "black" : "white"); r = 200; }
        else if (!strcmp(act, "abort")) { finish(g, "aborted", ""); r = 200; }
        else if (!strcmp(act, "claim-victory")) { if (g->gone) { finish(g, "timeout", g->me_white ? "white" : "black"); r = 200; } }
        else if (!strcmp(act, "draw") && !strcmp(arg, "yes")) {
            if (g->me_white ? g->bdraw : g->wdraw) finish(g, "draw", ""); else { *(g->me_white ? &g->wdraw : &g->bdraw) = 1; g->ver++; wake(); }
            r = 200;
        }
        else if (!strcmp(act, "draw") && !strcmp(arg, "no")) { g->wdraw = g->bdraw = 0; g->ver++; wake(); r = 200; }
    } else { r = 404; err = "{\"error\":\"Not found.\"}"; }
    pthread_mutex_unlock(&m);
    return !answer(fd, r, r == 200 ? "{\"ok\":true}" : err);
}
static void *conn(void *arg) {
    int fd = (int)(long)arg; char *req = malloc(16384);
    for (;;) {
        size_t have = 0, head_n = 0, body_n = 0; char *end = NULL;
        for (;;) {
            if (have >= 16383) goto out;
            ssize_t k = recv(fd, req + have, 16383 - have, 0); if (k <= 0) goto out;
            have += (size_t)k; req[have] = 0;
            if (!end && (end = strstr(req, "\r\n\r\n"))) { head_n = (size_t)(end - req) + 4; char *cl = strcasestr(req, "\r\nContent-Length:"); if (cl && cl < end) body_n = (size_t)atol(cl + 17); }
            if (end && have >= head_n + body_n) break;
        }
        char method[8] = "", path[400] = "", auth[700] = "";
        sscanf(req, "%7s %399s", method, path);
        char *a = strcasestr(req, "\r\nAuthorization:"); if (a && a < end) { a += 16; while (*a == ' ') a++; size_t l = strcspn(a, "\r\n"); snprintf(auth, sizeof auth, "%.*s", (int)l, a); }
        if (!strcasestr(req, "\r\nUser-Agent: FruitChess/")) { answer(fd, 400, "{\"error\":\"no user agent\"}"); break; }
        if (!handle(fd, method, path, auth, req + head_n)) break;
    }
out:
    free(req); shutdown(fd, SHUT_RDWR); close(fd); return NULL;
}
static void *listener(void *arg) {
    (void)arg;
    for (;;) {
        int fd = accept(g_ls, NULL, NULL); if (fd < 0) break;
        pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &at, conn, (void *)(long)fd)) close(fd);
        pthread_attr_destroy(&at);
    }
    return NULL;
}
int fake_start(void) {
    g_ls = socket(AF_INET, SOCK_STREAM, 0); int one = 1; setsockopt(g_ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t al = sizeof a;
    if (bind(g_ls, (struct sockaddr *)&a, sizeof a) || listen(g_ls, 16) || getsockname(g_ls, (struct sockaddr *)&a, &al)) { perror("fake lichess"); exit(2); }
    pthread_t t; pthread_create(&t, NULL, listener, NULL); pthread_detach(t);
    return ntohs(a.sin_port);
}
void fake_stop(void) { pthread_mutex_lock(&m); g_stop = 1; wake(); pthread_mutex_unlock(&m); shutdown(g_ls, SHUT_RDWR); close(g_ls); usleep(300000); }
