// app.c - FruitChess: chess on Lichess from the phone. lichess.c talks to Lichess on its own threads; this file is
// the phone's side: every tenth of a second it takes a copy of what Lichess said (li_get), works out the position
// with chess.c, and puts the page on screen. On the Board page the D-pad, Cross, Circle and Triangle are read from
// the controller and the board is a picture drawn here (draw.c) and sent as the page's live picture.
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "phone.h"
#include "app_gen.h"
#include "bc7.h"
#include "chess.h"
#include "draw.h"
#include "lichess.h"
#include "signin.h"

enum { P_PLAY, P_PRACTICE, P_SETTINGS, P_BOARD, P_MENU, P_ABOUT, N_PAGES };   // (layout.py; the first three are the tabs)
static const struct { const char *name; int limit, inc, days; } TIMES[] = {
    {"5 min", 300, 0, 0}, {"5 min + 3 s", 300, 3, 0}, {"10 min", 600, 0, 0}, {"10 min + 5 s", 600, 5, 0},
    {"15 min + 10 s", 900, 10, 0}, {"30 min", 1800, 0, 0}, {"1 day a move", 0, 0, 1}, {"3 days a move", 0, 0, 3}};
#define N_TIMES ((int)(sizeof TIMES / sizeof TIMES[0]))
#define N_CLOCKS 6   // the first six are on the clock: what the computer plays
static const char *const COLORS[] = {"Random", "White", "Black"}, *const COLOR_KEYS[] = {"random", "white", "black"};

static int page, tab;                          // the page on screen; the tab last on screen, where Circle on the board goes
static li_snap S;
static char opponent[LI_NAME]; static int time_i, color_i, level, ptime_i, pcolor_i;   // (p: Practice's own)
static int pick;                               // which ongoing game "Continue" shows
static char pick_id[16];                       // ... and the one it is to show once Lichess lists it: the game just opened
static int note_seen, started_seen, fail_seen;
static char note_text[160]; static double note_until;
static char known_in[4][16]; static int n_known_in;   // challenges already announced

// ---- the game on the board
static char base_id[16]; static int base_gen = -1;
static ch_pos base, view; static int plies; static ch_move last_mv; static int has_last;
static ch_move view_last; static int view_has_last;
static int pending, pending_plies; static char pending_uci[6]; static double pending_at;
static int cursor = -1, sel = -1, promo, promo_from, promo_to, promo_pick, flip; static uint64_t targets;
static int gone_seen, claim_seen; static double gone_at;
static double resign_armed;                    // until when a second press resigns
static int was_my_turn, was_open;

static void say(const char *text, double now) { snprintf(note_text, sizeof note_text, "%s", text); note_until = now + 8; }

// ---- what is on screen: a text or an int goes to the phone only when it changed
static char shown_text[PHONE_TEXTS][512]; static int shown_int[PHONE_INTS], int_set[PHONE_INTS];
static void T(int i, const char *fmt, ...) {
    char s[512]; va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof s, fmt, ap); va_end(ap);
    if (!s[0]) { s[0] = ' '; s[1] = 0; }
    if (strcmp(s, shown_text[i])) { snprintf(shown_text[i], sizeof shown_text[i], "%s", s); phone_text(i, s); }
}
static void I(int i, int v) { if (!int_set[i] || shown_int[i] != v) { int_set[i] = 1; shown_int[i] = v; phone_int(i, v); } }
// Someone else's words (a name, Lichess's error) for a label: "~" starts a code in the game's text
static const char *clean(const char *s) {
    static char b[4][200]; static int k; char *o = b[k++ & 3]; size_t n = 0;
    for (; *s && n + 1 < sizeof b[0]; s++) o[n++] = *s == '~' ? '-' : (unsigned char)*s < 32 ? ' ' : *s;
    o[n] = 0; return o;
}

// ---- the token: one line in the app's folder
static pthread_mutex_t tmu = PTHREAD_MUTEX_INITIALIZER;
static char new_token[600]; static int has_new_token;   // under tmu: the sign-in page handed one over
static char token[600];                                 // the one in use
static void token_path(char *p, size_t n) { snprintf(p, n, "%s/token.txt", phone_dir()); }
static int token_save(const char *t) {
    char p[300]; token_path(p, sizeof p);
    FILE *f = fopen(p, "w"); if (!f) return -1;
    chmod(p, 0600);
    int ok = fprintf(f, "%s\n", t) > 0; ok = !fclose(f) && ok;
    return ok ? 0 : -1;
}
static int token_load(char *out, size_t n) {
    char p[300]; token_path(p, sizeof p); out[0] = 0;
    FILE *f = fopen(p, "r"); if (!f) return -1;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    out[strcspn(out, " \r\n\t")] = 0;
    return li_token_ok(out) ? 0 : -1;
}
static int on_token(void *ctx, const char *t) {   // (the sign-in page's thread)
    (void)ctx;
    if (token_save(t)) phone_log("sign-in: the token could not be saved (it works until the app restarts)");
    pthread_mutex_lock(&tmu); snprintf(new_token, sizeof new_token, "%s", t); has_new_token = 1; pthread_mutex_unlock(&tmu);
    return 0;
}
static void on_status(void *ctx, char *out, size_t n) {   // (the sign-in page's thread)
    (void)ctx; li_snap *s = malloc(sizeof *s); if (!s) return;
    li_get(s);
    if (s->state == LI_ONLINE) snprintf(out, n, "Signed in as %s. You can close this page.", s->me);
    else if (s->state == LI_BAD_TOKEN) snprintf(out, n, "Lichess didn't accept that sign-in.");
    else if (s->state == LI_SIGNED_OUT) snprintf(out, n, "Not signed in.");
    else snprintf(out, n, "Connecting to Lichess...");
    free(s);
}
static int signin_port, signin_up;
static void signin_page(int on) {
    static const signin_cb cb = {on_token, on_status};
    if (on && !signin_up) { signin_up = !signin_start(&cb, NULL, &signin_port); phone_log("sign-in page %s", signin_up ? "up" : "could not start"); }
    else if (!on && signin_up) { signin_stop(); signin_up = 0; phone_log("sign-in page down"); }
}
static void *revoke_thread(void *arg) { li_revoke(arg); memset(arg, 0, strlen(arg)); free(arg); return NULL; }
static void sign_out(double now) {
    char p[300]; token_path(p, sizeof p); remove(p);
    char *t = token[0] ? strdup(token) : NULL;   // tell Lichess the token is done with, without making the phone wait
    if (t) { pthread_t th; if (pthread_create(&th, NULL, revoke_thread, t)) free(t); else pthread_detach(th); }
    memset(token, 0, sizeof token); li_stop();
    say("Signed out.", now);
}

// ---- the position
static const char *them(void) { return clean(S.game.my_white ? S.game.black : S.game.white); }
static int my_turn(void) { return S.game.open == LI_GAME_LIVE && !pending && view.white == S.game.my_white && ch_state(&view) == CH_GOING; }
static int flipped(void) { return (!S.game.my_white) ^ flip; }
static void sync_game(double now) {
    const li_game *g = &S.game;
    if (strcmp(g->id, base_id)) {
        snprintf(base_id, sizeof base_id, "%s", g->id); base_gen = -1; plies = 0;
        pending = 0; sel = -1; targets = 0; promo = 0; flip = 0; cursor = -1; gone_seen = claim_seen = 0; resign_armed = 0; was_my_turn = 0; was_open = 0;
    }
    if (g->gen != base_gen) {
        int old = plies; base_gen = g->gen;
        ch_start(&base); plies = g->id[0] ? ch_play(&base, g->moves, &last_mv) : 0; has_last = plies > 0;
        if (plies != old) { sel = -1; targets = 0; promo = 0; }
        if (pending && plies >= pending_plies) pending = 0;
        if (g->gone != gone_seen || g->claim_in != claim_seen) { gone_seen = g->gone; claim_seen = g->claim_in; gone_at = now; }
    }
    if (S.move_failed != fail_seen) { fail_seen = S.move_failed; pending = 0; sel = -1; targets = 0; promo = 0; }
    if (pending && now - pending_at > 20) { pending = 0; say("Lichess didn't confirm the move. Play it again.", now); }
    view = base; view_last = last_mv; view_has_last = has_last;
    if (pending) {
        ch_move m;
        if (ch_parse(&view, pending_uci, &m)) { ch_make(&view, m); view_last = m; view_has_last = 1; } else pending = 0;
    }
    if (cursor < 0 && g->open >= LI_GAME_LIVE) cursor = g->my_white ? 12 : 52;   // e2, or e7 from Black's side
}
static void play(int from, int to, char pr, double now) {
    ch_move m = {(uint8_t)from, (uint8_t)to, pr};
    ch_text(m, pending_uci); pending = 1; pending_plies = plies + 1; pending_at = now;
    sel = -1; targets = 0; promo = 0;
    li_move(pending_uci);
    ch_make(&view, m); view_last = m; view_has_last = 1;
}
static void cross(double now) {
    if (promo) { play(promo_from, promo_to, "qrbn"[promo_pick], now); return; }
    if (!my_turn() || cursor < 0) return;
    char c = view.sq[cursor]; int mine = c && ch_is_white(c) == S.game.my_white;
    ch_move mv[CH_MAX_MOVES];
    if (sel >= 0 && (targets >> cursor & 1)) {
        int n = ch_legal_from(&view, sel, mv), ways = 0;
        for (int i = 0; i < n; i++) if (mv[i].to == cursor) ways++;
        if (ways > 1) { promo = 1; promo_from = sel; promo_to = cursor; promo_pick = 0; }   // a pawn reaching the end: which piece?
        else play(sel, cursor, 0, now);
    } else if (mine && cursor != sel) {
        int n = ch_legal_from(&view, cursor, mv); targets = 0;
        for (int i = 0; i < n; i++) targets |= 1ull << mv[i].to;
        sel = n ? cursor : -1;
    } else { sel = -1; targets = 0; }
}
static void step(int dx, int dy) {
    if (promo) { promo_pick += dx; if (promo_pick < 0) promo_pick = 0; if (promo_pick > 3) promo_pick = 3; return; }
    if (cursor < 0) { cursor = S.game.my_white ? 12 : 52; return; }
    int col, row; board_place(cursor, flipped(), &col, &row);
    col += dx; row += dy;
    if (col < 0) col = 0; if (col > 7) col = 7; if (row < 0) row = 0; if (row > 7) row = 7;
    cursor = board_square(col, row, flipped());
}
// The controller, on the Board page. A press made before the page opened (the Cross that opened it) doesn't count:
// nothing is read until every button was let go once.
static int pad_armed; static uint16_t rep_btn; static double rep_at;
static int pad(double now) {
    uint16_t held, pressed;
    if (!phone_pad_state(&held, &pressed)) return 0;
    if (!pad_armed) { if (!held) pad_armed = 1; return 0; }
    const uint16_t DIRS = PHONE_PAD_UP | PHONE_PAD_DOWN | PHONE_PAD_LEFT | PHONE_PAD_RIGHT;
    uint16_t go = pressed & DIRS;
    if (go) { rep_btn = go; rep_at = now + 0.35; }
    else if (rep_btn && (held & rep_btn) == rep_btn) { if (now >= rep_at) { go = rep_btn; rep_at = now + 0.11; } }   // held: keep going
    else rep_btn = 0;
    if (go & PHONE_PAD_UP) step(0, -1);
    if (go & PHONE_PAD_DOWN) step(0, 1);
    if (go & PHONE_PAD_LEFT) step(-1, 0);
    if (go & PHONE_PAD_RIGHT) step(1, 0);
    if (pressed & PHONE_PAD_CROSS) cross(now);
    if (pressed & PHONE_PAD_CIRCLE) {
        if (promo) promo = 0; else if (sel >= 0) { sel = -1; targets = 0; } else phone_page(tab);
    }
    if (pressed & PHONE_PAD_TRIANGLE) phone_page(P_MENU);
    return go || (pressed & (PHONE_PAD_CROSS | PHONE_PAD_CIRCLE)) != 0;
}

// ---- the board's picture: drawn again when what it shows changed, sent when drawn and when the page comes back
typedef struct { ch_pos pos; uint64_t targets; int flipped, cursor, sel, from, to, check, promo, promo_white, promo_pick; } look_t;
static uint8_t rgba[BOARD_SIDE * BOARD_SIDE * 4], frame[BC7_BYTES];
static look_t drawn; static int have_frame, unsent, was_visible; static double sent_at;
static void picture(double now, int force) {
    look_t k; memset(&k, 0, sizeof k);
    k.pos = view; k.targets = sel >= 0 ? targets : 0; k.flipped = flipped(); k.cursor = S.game.open == LI_GAME_LIVE || S.game.open == LI_GAME_OVER ? cursor : -1; k.sel = sel;
    k.from = view_has_last ? view_last.from : -1; k.to = view_has_last ? view_last.to : -1; k.check = -1;
    if (ch_in_check(&view, view.white)) for (int i = 0; i < 64; i++) if (view.sq[i] == (view.white ? 'K' : 'k')) k.check = i;
    k.promo = promo; k.promo_white = S.game.my_white; k.promo_pick = promo_pick;
    int visible = phone_live_picture_visible(), changed = !have_frame || memcmp(&k, &drawn, sizeof k);
    if (changed) {
        board_view v = {&k.pos, k.flipped, k.cursor, k.sel, k.targets, k.from, k.to, k.check, k.promo, k.promo_white, k.promo_pick};
        board_draw(&v, rgba); bc7_pack(rgba, BOARD_SIDE * 4, frame); drawn = k; have_frame = 1; unsent = 1;
    }
    // sent when it is new, when the page comes back (the host put the still back meanwhile), and now and then in
    // case one was lost. A host without the live page shows it as an ordinary picture: not more than twice a second.
    if (force || (visible && !was_visible) || (visible && now - sent_at > 2)) unsent = 1;
    if (unsent && (visible || !phone_live_picture_supported()) && now - sent_at >= (visible ? 0.034 : 0.5)) { phone_picture(0, frame, BC7_BYTES); sent_at = now; unsent = 0; }
    was_visible = visible;
}

// ---- the pages
static void clock_text(char *out, size_t n, long ms) {
    if (ms < 0) ms = 0;
    long s = (ms + 999) / 1000;
    if (s >= 3600) snprintf(out, n, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60); else snprintf(out, n, "%ld:%02ld", s / 60, s % 60);
}
static void result_text(char *out, size_t n) {
    const li_game *g = &S.game; const char *st = g->status;
    int won = g->winner[0] && (!strcmp(g->winner, "white")) == !!g->my_white;
    const char *how = !strcmp(st, "mate") ? "Checkmate." : !strcmp(st, "resign") ? (won ? "They resigned." : "You resigned.")
        : !strcmp(st, "outoftime") ? "Time ran out." : !strcmp(st, "timeout") ? (won ? "They left the game." : "You left the game.")
        : !strcmp(st, "stalemate") ? "Stalemate: a draw." : !strcmp(st, "draw") ? "Draw." : !strcmp(st, "aborted") ? "The game was called off."
        : !strcmp(st, "noStart") ? "The game never started." : "The game is over.";
    snprintf(out, n, "%s%s", how, g->winner[0] ? (won ? " You won." : " You lost.") : !strcmp(st, "outoftime") ? " A draw." : "");
}
static int claim_left(double now) { int s = S.game.claim_in - (int)(now - gone_at); return s < 0 ? 0 : s; }
static void game_status(char *out, size_t n, double now) {
    const li_game *g = &S.game; int their_draw = g->my_white ? g->bdraw : g->wdraw;
    if (g->open == LI_GAME_NONE) snprintf(out, n, "No game on the board. Circle: back.");
    else if (g->open == LI_GAME_LOADING) snprintf(out, n, "Opening the game...");
    else if (g->open == LI_GAME_FAILED) snprintf(out, n, "The game couldn't be opened. Circle: back.");
    else if (g->open == LI_GAME_OVER) result_text(out, n);
    else {
        int k = promo ? snprintf(out, n, "Promote to: Left and Right choose, Cross takes it.")
            : pending ? snprintf(out, n, "Sending your move...")
            : my_turn() ? snprintf(out, n, "%s", ch_in_check(&view, view.white) ? "Check. Your move." : "Your move.")
            : snprintf(out, n, "%s to move.", them());
        if (k > 0 && (size_t)k < n) {
            if (their_draw) snprintf(out + k, n - (size_t)k, " %s offers a draw (Triangle).", them());
            else if (g->gone) snprintf(out + k, n - (size_t)k, claim_left(now) ? " %s left: claim the win in %d s." : " %s left: claim the win (Triangle).", them(), claim_left(now));
        }
    }
    if (now < note_until) { size_t k = strlen(out); snprintf(out + k, n - k, "~n~%s", clean(note_text)); }
}
static void player_line(int text_i, int clock_i, int white, double now) {
    const li_game *g = &S.game; int rating = white ? g->white_rating : g->black_rating; char c[24] = " ";
    if (g->open < LI_GAME_LIVE) { T(text_i, " "); T(clock_i, " "); return; }
    if (rating) T(text_i, "%s  %d", clean(white ? g->white : g->black), rating); else T(text_i, "%s", clean(white ? g->white : g->black));
    if (g->clock) {
        long ms = white ? g->wtime : g->btime;
        if (g->open == LI_GAME_LIVE && plies >= 2 && base.white == white) ms -= (long)((li_now() - g->at) * 1000);   // the side to move's runs
        clock_text(c, sizeof c, ms);
    } else if (g->days) snprintf(c, sizeof c, "%d day%s", g->days, g->days == 1 ? "" : "s");
    T(clock_i, "%s", c);
}
static void paint_board(double now) {
    char st[400]; game_status(st, sizeof st, now); T(0, "%s", st);
    int bottom_white = !flipped();
    player_line(1, 4, !bottom_white, now); player_line(2, 5, bottom_white, now);
}
static void paint_menu(double now) {
    const li_game *g = &S.game; char st[400]; game_status(st, sizeof st, now); T(0, "%s", st);
    int live = g->open == LI_GAME_LIVE, mine = g->my_white ? g->wdraw : g->bdraw, theirs = g->my_white ? g->bdraw : g->wdraw;
    T(5, "%s", !live ? " " : theirs ? "Accept their offer" : mine ? "Offered" : "Offer one");
    T(6, "%s", !live ? " " : plies < 2 ? "Call the game off" : now < resign_armed ? "Press again to resign" : " ");
    int claim = live && g->gone && !claim_left(now);
    if (live && g->gone && !claim) T(7, "in %d s", claim_left(now)); else T(7, " ");
    I(0, live); I(1, claim);
}
// the first lines of Play and Practice: the connection, then the last note; and the games to go on with
static void paint_common(double now) {
    char st[400];
    switch (S.state) {
    case LI_SIGNED_OUT: snprintf(st, sizeof st, "Not signed in. Sign in on the Settings tab."); break;
    case LI_CONNECTING: snprintf(st, sizeof st, "Connecting to Lichess..."); break;
    case LI_BAD_TOKEN: snprintf(st, sizeof st, "Lichess didn't accept the sign-in. Sign in again on the Settings tab."); break;
    case LI_OFFLINE: snprintf(st, sizeof st, "Lichess can't be reached. Trying again."); break;
    default: snprintf(st, sizeof st, "Signed in as %s.", clean(S.me));
    }
    if (S.state == LI_ONLINE && S.game.open == LI_GAME_OVER) { size_t k = strlen(st); snprintf(st + k, sizeof st - k, " Last game: "); k = strlen(st); result_text(st + k, sizeof st - k); }
    if (now < note_until) { size_t k = strlen(st); snprintf(st + k, sizeof st - k, "~n~%s", clean(note_text)); }
    T(0, "%s", st);
    if (pick >= S.n_games) pick = 0;
    if (S.n_games) {
        const li_ongoing *o = &S.games[pick]; int open = !strcmp(o->id, S.game.id);
        T(7, "%s%s", clean(o->opponent), open && my_turn() ? ", your move" : open && S.game.open == LI_GAME_LIVE ? ", their move" : "");
    } else T(7, "%s", S.game.open == LI_GAME_OVER ? "Last game" : "None");
    I(1, S.n_games > 0 || S.game.open == LI_GAME_OVER); I(2, S.n_games > 1);
}
static void paint_practice(double now) {
    paint_common(now);
    T(2, "%s", TIMES[ptime_i].name); T(4, "%s", COLORS[pcolor_i]); T(8, "%d of 8", level);
}
static void paint_play(double now) {
    paint_common(now);
    T(1, "%s", opponent[0] ? clean(opponent) : "Choose"); T(2, "%s", TIMES[time_i].name); T(4, "%s", COLORS[color_i]);
    T(5, "%s", S.out == LI_OUT_SENDING ? "Sending..." : S.out == LI_OUT_WAITING ? "Waiting. Press to cancel" : " ");
    if (S.n_in) {
        const li_challenge *c = &S.in[0];
        if (c->rating) T(6, "%s (%d), %s", clean(c->from), c->rating, clean(c->time)); else T(6, "%s, %s", clean(c->from), clean(c->time));
    } else T(6, "None");
    I(0, S.n_in > 0);
}
static void paint_settings(double now) {
    char ip[48], where[400], st[500];
    if (!signin_up) snprintf(where, sizeof where, "The sign-in page couldn't start. Go to another tab and come back.");
    else if (signin_local_ip(ip, sizeof ip)) snprintf(where, sizeof where, "The console has no network address, so the sign-in page can't be reached.");
    else snprintf(where, sizeof where, "On a phone or PC on the same network, open~n~http://%s:%d~n~and press Sign in with Lichess.", ip, signin_port);
    if (S.state == LI_ONLINE) snprintf(st, sizeof st, "Signed in as %s.~n~To use another account: %s", clean(S.me), where);
    else if (S.state == LI_CONNECTING || S.state == LI_OFFLINE) snprintf(st, sizeof st, "%s~n~%s", S.state == LI_OFFLINE ? "Lichess can't be reached. Trying again." : "Connecting to Lichess...", where);
    else snprintf(st, sizeof st, "%s%s", S.state == LI_BAD_TOKEN ? "Lichess didn't accept the sign-in.~n~" : "", where);
    if (now < note_until) { size_t k = strlen(st); snprintf(st + k, sizeof st - k, "~n~%s", clean(note_text)); }
    T(0, "%s", st); I(0, S.state != LI_SIGNED_OUT);
}
static void paint(double now) {
    switch (page) {
    case P_PLAY: paint_play(now); break;
    case P_PRACTICE: paint_practice(now); break;
    case P_SETTINGS: paint_settings(now); break;
    case P_BOARD: paint_board(now); break;
    case P_MENU: paint_menu(now); break;
    default: break;   // About has nothing of ours on it
    }
}

// ---- what changed at Lichess since the last look
static void refresh(double now) {
    li_get(&S);
    if (S.note_gen != note_seen) { note_seen = S.note_gen; say(S.note, now); }
    if (S.started_gen != started_seen) {   // a game the player asked for (a challenge taken, the computer) has begun
        started_seen = S.started_gen; li_open(S.started); snprintf(pick_id, sizeof pick_id, "%s", S.started); li_get(&S);
        if (phone_shown() != 0) phone_page(P_BOARD); else phone_toast("FruitChess", "Your game has started.");
    }
    if (S.state == LI_ONLINE && S.game.open == LI_GAME_NONE && S.n_games > 0 && page != P_BOARD) { li_open(S.games[0].id); li_get(&S); }   // follow a game: its moves bring "your move"
    sync_game(now);
    if (pick_id[0]) for (int i = 0; i < S.n_games; i++) if (!strcmp(S.games[i].id, pick_id)) { pick = i; pick_id[0] = 0; break; }
    // a challenge not seen before
    for (int i = 0; i < S.n_in; i++) {
        int known = 0; for (int k = 0; k < n_known_in; k++) known |= !strcmp(known_in[k], S.in[i].id);
        if (!known && (phone_shown() == 0 || page != P_PLAY)) { char b[160]; snprintf(b, sizeof b, "%s challenges you: %s", clean(S.in[i].from), clean(S.in[i].time)); phone_toast("FruitChess", b); }
    }
    n_known_in = S.n_in; for (int i = 0; i < S.n_in; i++) snprintf(known_in[i], sizeof known_in[i], "%s", S.in[i].id);
    // the turn came, or the game ended, while the board wasn't up
    int turn = my_turn(), away = phone_shown() == 0 || (page != P_BOARD && page != P_MENU);
    if (turn && !was_my_turn && away && plies > 0) { char b[160]; snprintf(b, sizeof b, "Your move against %s.", them()); phone_toast("FruitChess", b); }
    if (S.game.open == LI_GAME_OVER && was_open == LI_GAME_LIVE && away) { char b[160]; result_text(b, sizeof b); phone_toast("FruitChess", b); }
    was_my_turn = turn; was_open = S.game.open;
    paint(now);
}

static int online(double now) {
    if (S.state == LI_ONLINE) return 1;
    say(S.state == LI_SIGNED_OUT || S.state == LI_BAD_TOKEN ? "Sign in first, on the Settings tab." : "Not connected to Lichess yet.", now);
    return 0;
}
static int name_ok(const char *s) {
    size_t n = strlen(s); if (n < 2 || n > 30) return 0;
    for (; *s; s++) if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_' || *s == '-')) return 0;
    return 1;
}
static int turn(int v, int n, int left) { return (v + (left ? n - 1 : 1)) % n; }

static double g_now, t_ui; static int ui_dirty;
void app_init(void) {
    li_logger(phone_log);
    phone_pref_text("opponent", opponent, sizeof opponent, ""); if (!name_ok(opponent)) opponent[0] = 0;
    time_i = phone_pref_int("time", 2); if (time_i < 0 || time_i >= N_TIMES) time_i = 2;
    color_i = phone_pref_int("color", 0); if (color_i < 0 || color_i > 2) color_i = 0;
    ptime_i = phone_pref_int("ptime", time_i); if (ptime_i < 0 || ptime_i >= N_CLOCKS) ptime_i = 2;   // (first time: as on Play)
    pcolor_i = phone_pref_int("pcolor", color_i); if (pcolor_i < 0 || pcolor_i > 2) pcolor_i = 0;
    level = phone_pref_int("level", 3); if (level < 1 || level > 8) level = 3;
    li_get(&S); note_seen = S.note_gen; started_seen = S.started_gen; fail_seen = S.move_failed;
    ch_start(&base); view = base;
    if (!token_load(token, sizeof token)) { phone_log("signing in with the saved token"); li_start(token); }
    else phone_log("no saved sign-in");
    g_now = phone_now(); li_get(&S); paint(g_now);
}
void app_stop(void) { signin_page(0); li_stop(); }

void app_tick(double now) {
    g_now = now;
    pthread_mutex_lock(&tmu);
    int fresh = has_new_token; if (fresh) { snprintf(token, sizeof token, "%s", new_token); memset(new_token, 0, sizeof new_token); has_new_token = 0; }
    pthread_mutex_unlock(&tmu);
    if (fresh) { phone_log("signing in with a new token"); li_start(token); ui_dirty = 1; }
    if (page == P_BOARD && pad(now)) ui_dirty = 1;
    if (ui_dirty || now - t_ui >= 0.1) { ui_dirty = 0; t_ui = now; refresh(now); }
    if (page == P_BOARD) picture(now, 0);
}

void app_event(int ev) {
    double now = g_now = phone_now(); int left = PHONE_EV_IS_LEFT(ev); if (left) ev &= ~PHONE_EV_LEFT;
    if (ev >= PHONE_EV_PAGE(0) && ev < PHONE_EV_PAGE(N_PAGES)) {
        int to = ev - PHONE_EV_PAGE(0), from = page; page = to;
        if (to <= P_SETTINGS) tab = to;
        signin_page(to == P_SETTINGS);
        if (to == P_BOARD) { pad_armed = 0; rep_btn = 0; unsent = 1; was_visible = 0; }
        if (to <= P_SETTINGS && (from == P_BOARD || from == P_MENU) && S.game.open >= LI_GAME_OVER) li_close_game();   // a finished game is put away
        if (to != P_MENU) resign_armed = 0;
    }
    else if (ev == PHONE_EV_SHOWN) { signin_page(page == P_SETTINGS); unsent = 1; }
    else if (ev == PHONE_EV_HIDDEN) signin_page(0);
    else if (ev == EV_FC_OPPONENT) phone_text_input("Opponent's Lichess username", opponent, 30);
    else if (ev == PHONE_EV_TEXT) {
        char name[200];
        if (phone_text_input_result(name, sizeof name) == PHONE_TEXT_OK) {
            char *s = name; while (*s == ' ' || *s == '@') s++;
            s[strcspn(s, " ")] = 0;
            if (name_ok(s)) { snprintf(opponent, sizeof opponent, "%s", s); phone_pref_set_text("opponent", opponent); phone_pref_save(); }
            else if (s[0]) say("A Lichess username is 2 to 30 letters, digits, - or _.", now);
        }
    }
    else if (ev == EV_FC_TIME) { time_i = turn(time_i, N_TIMES, left); phone_pref_set_int("time", time_i); }
    else if (ev == EV_FC_COLOR) { color_i = turn(color_i, 3, left); phone_pref_set_int("color", color_i); }
    else if (ev == EV_FC_PTIME) { ptime_i = turn(ptime_i, N_CLOCKS, left); phone_pref_set_int("ptime", ptime_i); }
    else if (ev == EV_FC_PCOLOR) { pcolor_i = turn(pcolor_i, 3, left); phone_pref_set_int("pcolor", pcolor_i); }
    else if (ev == EV_FC_LEVEL) { level = 1 + turn(level - 1, 8, left); phone_pref_set_int("level", level); }
    else if (ev == EV_FC_CHALLENGE) {
        if (S.out == LI_OUT_SENDING || S.out == LI_OUT_WAITING) { li_challenge_cancel(); say("Challenge withdrawn.", now); }
        else if (!online(now)) ;
        else if (!opponent[0]) say("Choose an opponent first: their Lichess username.", now);
        else { phone_pref_save(); li_challenge_send(opponent, TIMES[time_i].limit, TIMES[time_i].inc, TIMES[time_i].days, COLOR_KEYS[color_i]);
               say(TIMES[time_i].days ? "Challenge sent. The game starts when they accept." : "Challenge sent. Stay in the app until they accept: it is withdrawn when you leave.", now); }
    }
    else if (ev == EV_FC_ACCEPT) { if (S.n_in && online(now)) li_accept(S.in[0].id); }
    else if (ev == EV_FC_DECLINE) { if (S.n_in && online(now)) li_decline(S.in[0].id); }
    else if (ev == EV_FC_CONTINUE) {
        if (S.n_games) { li_open(S.games[pick < S.n_games ? pick : 0].id); phone_page(P_BOARD); }
        else if (S.game.open != LI_GAME_NONE) phone_page(P_BOARD);
    }
    else if (ev == EV_FC_NEXT) { if (S.n_games) pick = (pick + 1) % S.n_games; }
    else if (ev == EV_FC_COMPUTER) {
        if (online(now)) {
            phone_pref_save(); li_play_ai(level, TIMES[ptime_i].limit, TIMES[ptime_i].inc, COLOR_KEYS[pcolor_i]); say("Asking Lichess for a game against the computer...", now);
        }
    }
    else if (ev == EV_FC_SIGNOUT) sign_out(now);
    else if (ev == EV_FC_BACK) phone_page(P_BOARD);
    else if (ev == EV_FC_FLIP) { flip = !flip; phone_page(P_BOARD); }
    else if (ev == EV_FC_DRAW) { if (S.game.open == LI_GAME_LIVE) { int theirs = S.game.my_white ? S.game.bdraw : S.game.wdraw; li_game_do("draw/yes"); say(theirs ? "Draw accepted." : "Draw offered.", now); phone_page(P_BOARD); } }
    else if (ev == EV_FC_RESIGN) {
        if (S.game.open != LI_GAME_LIVE) ;
        else if (plies < 2) { li_game_do("abort"); phone_page(P_BOARD); }
        else if (now < resign_armed) { resign_armed = 0; li_game_do("resign"); phone_page(P_BOARD); }
        else resign_armed = now + 5;
    }
    else if (ev == EV_FC_CLAIM) { if (S.game.open == LI_GAME_LIVE && S.game.gone) { li_game_do("claim-victory"); phone_page(P_BOARD); } }
    // (EV_FC_BOARD, Cross on the board, comes through the controller with the D-pad: pad())
    refresh(now);
}
