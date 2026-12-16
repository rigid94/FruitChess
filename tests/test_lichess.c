// test_lichess.c - lichess.c against the fake Lichess: signing in, challenges both ways, a game's moves, the ways a
// game ends, and a dropped connection.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "fake_lichess.h"
#include "lichess.h"
#include "t.h"

static li_snap S;
#define UNTIL(c) do { for (int i_ = 0; i_ < 400; i_++) { li_get(&S); if (c) break; usleep(20000); } CHECK(c); } while (0)
static void logline(const char *fmt, ...) { if (getenv("STUB_LOG")) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); } }

int main(void) {
    int port = fake_start(); li_endpoint("127.0.0.1", port, 0); li_logger(logline);
    CHECK(li_token_ok(FAKE_TOKEN)); CHECK(!li_token_ok("lip_bad token")); CHECK(!li_token_ok("")); CHECK(!li_token_ok("a.b/c"));

    li_start("lip_NotTheRightToken");
    UNTIL(S.state == LI_BAD_TOKEN);
    fake_game("game0001", 1, "mango", "e2e4 e7e5");
    li_start(FAKE_TOKEN);
    UNTIL(S.state == LI_ONLINE); CHECK_STR(S.me, "Kiwi");
    UNTIL(S.n_games == 1); CHECK_STR(S.games[0].id, "game0001"); CHECK_STR(S.games[0].opponent, "mango"); CHECK_INT(S.games[0].white, 1); CHECK_INT(S.games[0].my_turn, 1);

    // ---- a game already going: open it, play, get told off for a bad move
    li_open("game0001");
    UNTIL(S.game.open == LI_GAME_LIVE); CHECK_STR(S.game.moves, "e2e4 e7e5"); CHECK_INT(S.game.my_white, 1);
    CHECK_STR(S.game.white, "Kiwi"); CHECK_STR(S.game.black, "mango"); CHECK_INT(S.game.black_rating, 1600); CHECK_INT(S.game.clock, 1); CHECK_INT(S.game.wtime, 600000);
    li_move("g1f3");
    UNTIL(!strcmp(S.game.moves, "e2e4 e7e5 g1f3")); CHECK_STR(fake_moves("game0001"), "e2e4 e7e5 g1f3"); CHECK_INT(S.game.wtime, 599000);
    int failed = S.move_failed, notes = S.note_gen;
    li_move("f3f4");                                          // not a knight's move
    UNTIL(S.move_failed == failed + 1); CHECK(S.note_gen > notes); CHECK(strstr(S.note, "cannot move there") != NULL);
    CHECK_STR(fake_moves("game0001"), "e2e4 e7e5 g1f3");
    CHECK_INT(fake_opp_move("game0001", "b8c6"), 0);
    UNTIL(!strcmp(S.game.moves, "e2e4 e7e5 g1f3 b8c6"));
    // the connection drops: both streams come back and the game goes on
    int gen = S.game.gen;
    fake_kick(); usleep(300000);
    CHECK_INT(fake_opp_move("game0001", "a7a6"), -1);         // (not their turn)
    li_move("f1c4");
    UNTIL(!strcmp(S.game.moves, "e2e4 e7e5 g1f3 b8c6 f1c4")); CHECK(S.game.gen > gen);
    UNTIL(S.state == LI_ONLINE && S.n_games == 1);
    // the opponent offers a draw; it is taken
    fake_opp_draw("game0001", 1);
    UNTIL(S.game.bdraw == 1);
    li_game_do("draw/yes");
    UNTIL(S.game.open == LI_GAME_OVER); CHECK_STR(S.game.status, "draw"); CHECK_STR(S.game.winner, "");
    UNTIL(S.n_games == 0);
    li_close_game(); li_get(&S); CHECK_INT(S.game.open, LI_GAME_NONE);

    // ---- someone challenges the player
    fake_incoming("chalBULL", "Speedy", 2000, "bullet", "standard");     // not playable through the Board API: not shown
    fake_incoming("chal960x", "Fischer", 2000, "rapid", "chess960");     // not the standard rules: not shown
    fake_incoming("chalMNG1", "Mango", 1612, "rapid", "standard");
    UNTIL(S.n_in == 1); CHECK_STR(S.in[0].id, "chalMNG1"); CHECK_STR(S.in[0].from, "Mango"); CHECK_INT(S.in[0].rating, 1612); CHECK_STR(S.in[0].time, "10+0");
    fake_incoming_cancel("chalMNG1");
    UNTIL(S.n_in == 0);
    fake_incoming("chalMNG2", "Mango", 1612, "rapid", "standard");
    UNTIL(S.n_in == 1);
    int started = S.started_gen;
    li_accept("chalMNG2");
    UNTIL(S.started_gen == started + 1); CHECK_STR(S.started, "chalMNG2"); CHECK_INT(S.n_in, 0);
    li_open(S.started);
    UNTIL(S.game.open == LI_GAME_LIVE); CHECK_INT(S.game.my_white, 0); CHECK_STR(S.game.white, "Mango"); CHECK_STR(S.game.moves, "");
    // fool's mate, from Black's side
    CHECK_INT(fake_opp_move("chalMNG2", "f2f3"), 0); UNTIL(!strcmp(S.game.moves, "f2f3"));
    li_move("e7e5"); UNTIL(!strcmp(S.game.moves, "f2f3 e7e5"));
    CHECK_INT(fake_opp_move("chalMNG2", "g2g4"), 0); UNTIL(!strcmp(S.game.moves, "f2f3 e7e5 g2g4"));
    li_move("d8h4");
    UNTIL(S.game.open == LI_GAME_OVER); CHECK_STR(S.game.status, "mate"); CHECK_STR(S.game.winner, "black"); CHECK_STR(S.game.moves, "f2f3 e7e5 g2g4 d8h4");
    fake_incoming("chalDECL", "Stranger", 0, "rapid", "standard");
    UNTIL(S.n_in == 1);
    li_decline("chalDECL"); li_get(&S); CHECK_INT(S.n_in, 0);
    UNTIL(fake_requests("POST /api/challenge/chalDECL/decline") == 1);

    // ---- the player challenges someone
    started = S.started_gen;
    li_challenge_send("Mango", 600, 5, 0, "white");
    UNTIL(S.out == LI_OUT_WAITING); CHECK_STR(S.out_to, "Mango"); CHECK_INT(fake_challenge_open(), 1);
    CHECK_STR(fake_last_challenge(), "Mango rated=false&clock.limit=600&clock.increment=5&color=white&variant=standard&keepAliveStream=true");
    usleep(400000); li_get(&S); CHECK_INT(S.out, LI_OUT_WAITING);        // (it stays up)
    fake_answer(1);
    UNTIL(S.started_gen == started + 1); CHECK(!strncmp(S.started, "chal", 4)); UNTIL(S.out == LI_OUT_ACCEPTED);
    li_open(S.started); UNTIL(S.game.open == LI_GAME_LIVE); CHECK_INT(S.game.my_white, 1);
    // the opponent leaves: the win can be claimed
    fake_gone(S.game.id, 1, 0);
    UNTIL(S.game.gone == 1);
    li_game_do("claim-victory");
    UNTIL(S.game.open == LI_GAME_OVER); CHECK_STR(S.game.status, "timeout"); CHECK_STR(S.game.winner, "white");
    // declined
    notes = S.note_gen;
    li_challenge_send("Mango", 300, 0, 0, "random");
    UNTIL(S.out == LI_OUT_WAITING);
    fake_answer(0);
    UNTIL(S.out == LI_OUT_DECLINED); CHECK(S.note_gen > notes); CHECK(strstr(S.note, "declined") != NULL);
    // withdrawn by the player
    int gone = fake_withdrawn();
    li_challenge_send("Mango", 300, 0, 0, "random");
    UNTIL(S.out == LI_OUT_WAITING);
    li_challenge_cancel(); li_get(&S); CHECK_INT(S.out, LI_OUT_NONE);
    for (int i = 0; i < 200 && fake_withdrawn() == gone; i++) usleep(20000);
    CHECK_INT(fake_withdrawn(), gone + 1); CHECK_INT(fake_challenge_open(), 0);
    // a correspondence challenge isn't held open
    li_challenge_send("Mango", 0, 0, 3, "black");
    UNTIL(S.out == LI_OUT_WAITING);
    CHECK_STR(fake_last_challenge(), "Mango rated=false&days=3&color=black&variant=standard");
    started = S.started_gen; li_challenge_cancel();
    // nobody by that name
    notes = S.note_gen;
    li_challenge_send("nobody", 600, 0, 0, "random");
    UNTIL(S.out == LI_OUT_FAILED); CHECK(S.note_gen > notes); CHECK_STR(S.note, "Lichess has no player called nobody.");

    // ---- the computer
    started = S.started_gen;
    li_play_ai(3, 600, 0, "black");
    UNTIL(S.started_gen == started + 1); CHECK(!strncmp(S.started, "aigm", 4));
    li_open(S.started);
    UNTIL(S.game.open == LI_GAME_LIVE); CHECK_INT(S.game.my_white, 0); CHECK_STR(S.game.white, "Stockfish level 3"); CHECK_STR(S.game.black, "Kiwi");
    li_game_do("abort");
    UNTIL(S.game.open == LI_GAME_OVER); CHECK_STR(S.game.status, "aborted");
    li_play_ai(1, 600, 0, "white"); UNTIL(S.started_gen == started + 2);
    li_open(S.started); UNTIL(S.game.open == LI_GAME_LIVE); CHECK_INT(S.game.my_white, 1);
    li_move("e2e4"); UNTIL(!strcmp(S.game.moves, "e2e4"));
    CHECK_INT(fake_opp_move(S.game.id, "e7e5"), 0); UNTIL(!strcmp(S.game.moves, "e2e4 e7e5"));
    li_game_do("resign");
    UNTIL(S.game.open == LI_GAME_OVER); CHECK_STR(S.game.status, "resign"); CHECK_STR(S.game.winner, "black");
    // a game that isn't there
    notes = S.note_gen;
    li_open("nosuchgm");
    UNTIL(S.game.open == LI_GAME_FAILED); CHECK(S.note_gen > notes);
    // Lichess asks for a pause
    notes = S.note_gen; fake_fail_next(429);
    li_decline("whatever1");
    UNTIL(S.note_gen > notes); CHECK(strstr(S.note, "pause") != NULL);

    // ---- signing out
    char token[] = FAKE_TOKEN;
    li_stop(); li_get(&S); CHECK_INT(S.state, LI_SIGNED_OUT); CHECK_STR(S.me, ""); CHECK_INT(S.n_games, 0);
    CHECK_INT(li_revoke(token), 0); CHECK_INT(fake_revoked(), 1);
    li_start(FAKE_TOKEN);
    UNTIL(S.state == LI_BAD_TOKEN);                           // the token is dead now
    li_stop();
    fake_stop();
    T_END();
}
