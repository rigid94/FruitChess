// test_app.c - the whole app on the PC: app.c with the phone stub as the phone and the fake Lichess as Lichess.
// Signing in through the page, a challenge sent and taken, moves made with the controller, a promotion, the game
// menu, a challenge received, toasts while the phone is away, and signing out.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "phone.h"
#include "app_gen.h"
#include "bc7.h"
#include "fake_lichess.h"
#include "lichess.h"
#include "phone_stub.h"
#include "t.h"

static void run(int ms) { for (int i = 0; i < ms / 5; i++) { app_tick(phone_now()); stub_pump(); usleep(5000); } }
#define UNTIL(c) do { for (int i_ = 0; i_ < 1200 && !(c); i_++) { app_tick(phone_now()); stub_pump(); usleep(5000); } CHECK(c); } while (0)
static void tap(uint16_t b) { stub_pad(b); run(40); stub_pad(0); run(40); }
static void taps(uint16_t b, int n) { while (n-- > 0) tap(b); }
static int has(int text, const char *part) { return strstr(stub_text(text), part) != NULL; }
static int ends(const char *s, const char *tail) { size_t a = strlen(s), b = strlen(tail); return a >= b && !strcmp(s + a - b, tail); }
// the color of the board picture at a pixel, as the game's decoder would show it
static void pixel(int x, int y, int rgb[3]) {
    static uint8_t out[BC7_SIDE * BC7_SIDE * 3]; bc7_unpack(stub_picture(), out);
    for (int i = 0; i < 3; i++) rgb[i] = out[(y * BC7_SIDE + x) * 3 + i];
}
static int cursor_at(int col, int row) { int c[3]; pixel(col * 32 + 1, row * 32 + 16, c); return c[0] < 90 && c[1] > 150 && c[2] > 190; }
static int post(int port, const char *path, const char *body) {   // a browser's POST to the sign-in page
    int fd = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
    char req[1000], resp[4000]; int n = snprintf(req, sizeof req, "POST %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Length: %zu\r\n\r\n%s", path, port, strlen(body), body);
    send(fd, req, (size_t)n, MSG_NOSIGNAL);
    size_t have = 0; ssize_t k; while (have + 1 < sizeof resp && (k = recv(fd, resp + have, sizeof resp - 1 - have, 0)) > 0) have += (size_t)k;
    resp[have] = 0; close(fd);
    int status = 0; sscanf(resp, "HTTP/1.1 %d", &status); return status;
}

int main(void) {
    stub_init(); int port = fake_start(); li_endpoint("127.0.0.1", port, 0);
    char path[300], line[700]; snprintf(path, sizeof path, "%s/token.txt", stub_dir());

    // ---- first start: nobody signed in
    app_init(); run(100);
    CHECK(has(0, "Not signed in")); CHECK(has(0, "Settings tab")); CHECK_STR(stub_text(1), "Choose"); CHECK_STR(stub_text(2), "10 min"); CHECK_STR(stub_text(4), "Random");
    CHECK_INT(stub_int(0), 0); CHECK_INT(stub_int(1), 0);
    stub_press(EV_FC_CHALLENGE); CHECK(has(0, "Sign in first"));
    stub_press(EV_FC_COMPUTER); CHECK_INT(fake_requests("POST /api/challenge/ai"), 0);

    // ---- the Settings tab: the sign-in page's address is shown, the page takes the sign-in
    stub_go(2); CHECK_INT(stub_page(), 2); run(100);
    CHECK(has(0, "http://") && has(0, "Sign in with Lichess")); CHECK_INT(stub_int(0), 0);
    const char *colon = strrchr(stub_text(0), ':'); int page_port = 0;
    { const char *h = strstr(stub_text(0), "http://"); if (h && (colon = strchr(h + 7, ':'))) page_port = atoi(colon + 1); }
    CHECK(page_port >= 8721 && page_port < 8726);
    CHECK_INT(post(page_port, "/token", "token=" FAKE_TOKEN), 200);
    UNTIL(has(0, "Signed in as Kiwi")); CHECK_INT(stub_int(0), 1);
    FILE *f = fopen(path, "r"); CHECK(f != NULL);
    if (f) { struct stat st; line[0] = 0; if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); CHECK_STR(line, FAKE_TOKEN "\n"); CHECK(!stat(path, &st) && (st.st_mode & 077) == 0); }
    CHECK(strstr(stub_log(), FAKE_TOKEN) == NULL);            // the token is never logged
    stub_go(0); run(700);
    CHECK_INT(post(page_port, "/token", "token=" FAKE_TOKEN), -1);   // the page is only up while Settings is on screen
    CHECK(has(0, "Signed in as Kiwi."));
    // the app restarts: the saved sign-in is used
    app_stop(); run(100); CHECK(has(0, "Not signed in"));
    app_init();
    UNTIL(has(0, "Signed in as Kiwi."));

    // ---- choosing the opponent and the game
    stub_press(EV_FC_CHALLENGE); CHECK(has(0, "Choose an opponent first"));
    stub_press(EV_FC_OPPONENT); CHECK(stub_keyboard(line, sizeof line)); CHECK(strstr(line, "Lichess username") != NULL);
    stub_type("x"); CHECK_STR(stub_text(1), "Choose"); CHECK(has(0, "2 to 30"));
    stub_press(EV_FC_OPPONENT); stub_type(" @Mango "); CHECK_STR(stub_text(1), "Mango");
    stub_press(EV_FC_TIME); CHECK_STR(stub_text(2), "10 min + 5 s");
    stub_press(PHONE_EV_LEFT | EV_FC_TIME); stub_press(PHONE_EV_LEFT | EV_FC_TIME); CHECK_STR(stub_text(2), "5 min + 3 s");
    stub_press(EV_FC_TIME); CHECK_STR(stub_text(2), "10 min");
    stub_press(PHONE_EV_LEFT | EV_FC_COLOR); CHECK_STR(stub_text(4), "Black"); stub_press(EV_FC_COLOR); stub_press(EV_FC_COLOR); CHECK_STR(stub_text(4), "White");
    // Practice has its own time and color; its times are all on the clock
    stub_go(1); run(50); CHECK(has(0, "Signed in as Kiwi.")); CHECK_STR(stub_text(8), "3 of 8"); CHECK_STR(stub_text(2), "10 min"); CHECK_STR(stub_text(4), "Random");
    stub_press(PHONE_EV_LEFT | EV_FC_LEVEL); CHECK_STR(stub_text(8), "2 of 8");
    for (int i = 0; i < 4; i++) stub_press(EV_FC_PTIME);
    CHECK_STR(stub_text(2), "5 min"); stub_press(PHONE_EV_LEFT | EV_FC_PTIME); CHECK_STR(stub_text(2), "30 min"); stub_press(EV_FC_PCOLOR); CHECK_STR(stub_text(4), "White");
    stub_go(0); run(50); CHECK_STR(stub_text(2), "10 min"); CHECK_STR(stub_text(4), "White"); CHECK_STR(stub_text(1), "Mango");   // Play kept its own

    // ---- a challenge sent, withdrawn, sent again and taken
    stub_press(EV_FC_CHALLENGE);
    UNTIL(has(5, "Waiting")); CHECK_STR(fake_last_challenge(), "Mango rated=false&clock.limit=600&clock.increment=0&color=white&variant=standard&keepAliveStream=true");
    int gone = fake_withdrawn();
    stub_press(EV_FC_CHALLENGE); UNTIL(fake_withdrawn() == gone + 1); CHECK_STR(stub_text(5), " ");
    stub_press(EV_FC_CHALLENGE); UNTIL(has(5, "Waiting"));
    CHECK_INT(stub_page(), 0);
    fake_answer(1);
    UNTIL(stub_page() == 3);                                  // the game starts: the board comes up by itself
    UNTIL(has(0, "Your move."));
    CHECK_STR(stub_text(2), "Kiwi  1500"); CHECK_STR(stub_text(1), "Mango  1600"); CHECK_STR(stub_text(5), "10:00"); CHECK_STR(stub_text(4), "10:00");
    UNTIL(stub_pictures() > 0);
    char id[16]; { li_snap *s = malloc(sizeof *s); li_get(s); snprintf(id, sizeof id, "%s", s->game.id); free(s); }
    CHECK(!strncmp(id, "chal", 4));

    // ---- moves with the controller. White at the bottom: e2 is column 4, row 6.
    run(200); CHECK(cursor_at(4, 6));
    { int c[3]; pixel(4 * 32 + 16, 6 * 32 + 22, c); CHECK(c[0] > 200 && c[1] > 200 && c[2] > 190); }   // a white pawn's body there
    stub_pad(PHONE_PAD_CROSS); run(100); CHECK_STR(fake_moves(id), ""); stub_pad(0); run(50);          // (a first press right as the page opens still counts once released)
    tap(PHONE_PAD_UP); tap(PHONE_PAD_UP); run(100); CHECK(cursor_at(4, 4));
    tap(PHONE_PAD_CROSS);
    UNTIL(!strcmp(fake_moves(id), "e2e4")); UNTIL(has(0, "Mango to move."));
    tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS); run(200); CHECK_STR(fake_moves(id), "e2e4");   // not the player's turn: nothing is sent
    CHECK_INT(fake_opp_move(id, "e7e5"), 0);
    UNTIL(has(0, "Your move.")); CHECK_STR(stub_text(4), "9:59");
    // Cross on an empty square, then on one of theirs: nothing picked up, nothing sent
    tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_UP); tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS); run(100);
    CHECK_STR(fake_moves(id), "e2e4 e7e5");
    // holding a direction keeps going, and stops at the edge: to the h file, then h2-h3
    stub_pad(PHONE_PAD_RIGHT); run(1200); stub_pad(0); run(50);
    stub_pad(PHONE_PAD_DOWN); run(1500); stub_pad(0); run(100); CHECK(cursor_at(7, 7));
    tap(PHONE_PAD_UP); CHECK(cursor_at(7, 6));
    tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS);
    UNTIL(!strcmp(fake_moves(id), "e2e4 e7e5 h2h3"));
    // Circle puts a picked-up piece down; with nothing in hand it goes back to the first page
    CHECK_INT(fake_opp_move(id, "b8c6"), 0); UNTIL(has(0, "Your move."));
    tap(PHONE_PAD_DOWN); tap(PHONE_PAD_DOWN); tap(PHONE_PAD_CROSS); tap(PHONE_PAD_CIRCLE); CHECK_INT(stub_page(), 3);   // the h1 rook, picked up and put back
    tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS); run(100); CHECK_STR(fake_moves(id), "e2e4 e7e5 h2h3 b8c6");   // (nothing was in hand any more)
    tap(PHONE_PAD_CIRCLE); CHECK_INT(stub_page(), 0);
    CHECK_STR(stub_text(7), "Mango, your move"); CHECK_INT(stub_int(1), 1); CHECK_INT(stub_int(2), 0);

    // ---- the phone is put away: a toast says when it is the player's move
    stub_press(EV_FC_CONTINUE); CHECK_INT(stub_page(), 3); run(100);
    tap(PHONE_PAD_UP); tap(PHONE_PAD_UP);                     // (the cursor was left on h3; g1-f3 instead)
    stub_show(0); int toasts = stub_toasts();
    CHECK_INT(fake_opp_move(id, "g8f6"), -1);                 // (it is White's move)
    stub_show(1); run(100);
    taps(PHONE_PAD_DOWN, 8); taps(PHONE_PAD_LEFT, 1); run(50); CHECK(cursor_at(6, 7));
    tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_UP); tap(PHONE_PAD_LEFT); tap(PHONE_PAD_CROSS);
    UNTIL(ends(fake_moves(id), " g1f3"));
    stub_show(0); run(100);
    CHECK_INT(fake_opp_move(id, "g8f6"), 0);
    UNTIL(stub_toasts() == toasts + 1); CHECK_STR(stub_toast_body(-1), "Your move against Mango.");
    stub_show(1); UNTIL(has(0, "Your move."));

    // ---- the menu: a draw offered to the player, then resigning takes two presses
    fake_opp_draw(id, 1); UNTIL(has(0, "Mango offers a draw"));
    tap(PHONE_PAD_TRIANGLE); CHECK_INT(stub_page(), 4); run(100);
    CHECK_STR(stub_text(5), "Accept their offer"); CHECK_INT(stub_int(0), 1); CHECK_INT(stub_int(1), 0); CHECK_STR(stub_text(6), " ");
    stub_press(EV_FC_FLIP); CHECK_INT(stub_page(), 3); run(200);
    CHECK_STR(stub_text(1), "Kiwi  1500"); CHECK_STR(stub_text(2), "Mango  1600");   // the board turned: the player is at the top now
    stub_go(4); stub_press(EV_FC_FLIP); run(100); CHECK_STR(stub_text(2), "Kiwi  1500");
    stub_go(4); stub_press(EV_FC_RESIGN); CHECK_STR(stub_text(6), "Press again to resign"); CHECK_STR(fake_status(id), "started");
    stub_press(EV_FC_RESIGN); CHECK_INT(stub_page(), 3);
    UNTIL(!strcmp(fake_status(id), "resign")); UNTIL(has(0, "You resigned. You lost."));
    stub_go(4); run(100); CHECK_INT(stub_int(0), 0);          // nothing left to do in the menu
    stub_press(EV_FC_BACK); CHECK_INT(stub_page(), 3); run(50);
    tap(PHONE_PAD_CIRCLE); CHECK_INT(stub_page(), 0); run(200);
    CHECK_STR(stub_text(7), "None"); CHECK_INT(stub_int(1), 0);   // the finished game was put away

    // ---- a challenge comes in (the player on the first page: no toast, the rows light up)
    toasts = stub_toasts();
    fake_incoming("chalIN01", "Mango", 1612, "rapid", "standard");
    UNTIL(stub_int(0) == 1); CHECK_STR(stub_text(6), "Mango (1612), 10+0"); CHECK_INT(stub_toasts(), toasts);
    stub_press(EV_FC_ACCEPT);
    UNTIL(stub_page() == 3); UNTIL(has(0, "Mango to move."));
    CHECK_STR(stub_text(2), "Kiwi  1500"); CHECK_STR(stub_text(1), "Mango  1600");   // Black this time, still at the bottom
    CHECK_INT(fake_opp_move("chalIN01", "e2e4"), 0); UNTIL(has(0, "Your move."));
    run(200); CHECK(cursor_at(3, 6));                         // e7, seen from Black's side
    tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS);
    UNTIL(!strcmp(fake_moves("chalIN01"), "e2e4 e7e5"));
    // one that arrives while the board is up is announced
    fake_incoming("chalIN02", "Stranger", 0, "rapid", "standard");
    UNTIL(stub_toasts() == toasts + 1); CHECK_STR(stub_toast_body(-1), "Stranger challenges you: 10+0");
    tap(PHONE_PAD_CIRCLE); CHECK_INT(stub_page(), 0); run(100);
    CHECK_STR(stub_text(6), "Stranger, 10+0");
    stub_press(EV_FC_DECLINE); UNTIL(fake_requests("POST /api/challenge/chalIN02/decline") == 1); UNTIL(stub_int(0) == 0);

    // ---- a second game going: "Show another game" picks it; a pawn reaches the last rank
    fake_game("promo001", 1, "mango", "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 b8c6");
    UNTIL(stub_int(2) == 1);
    stub_press(EV_FC_NEXT); CHECK_STR(stub_text(7), "mango");
    stub_press(EV_FC_CONTINUE); CHECK_INT(stub_page(), 3);
    UNTIL(has(0, "Your move.")); run(200); CHECK(cursor_at(4, 6));
    taps(PHONE_PAD_LEFT, 3); taps(PHONE_PAD_UP, 5); run(50); CHECK(cursor_at(1, 1));   // b7
    tap(PHONE_PAD_CROSS); tap(PHONE_PAD_UP); tap(PHONE_PAD_CROSS);
    UNTIL(has(0, "Promote to")); CHECK_STR(fake_moves("promo001"), "a2a4 b7b5 a4b5 a7a6 b5a6 c8b7 a6b7 b8c6");
    tap(PHONE_PAD_CIRCLE); UNTIL(has(0, "Your move.")); CHECK_INT(stub_page(), 3);     // changed their mind
    tap(PHONE_PAD_CROSS); UNTIL(has(0, "Promote to"));       // (the pawn is still in hand)
    taps(PHONE_PAD_RIGHT, 5); taps(PHONE_PAD_LEFT, 2);        // queen, rook, bishop, knight: to the knight's end and back to the rook
    tap(PHONE_PAD_CROSS);
    UNTIL(ends(fake_moves("promo001"), " b7b8r"));
    // the opponent leaves: the menu offers the win
    fake_gone("promo001", 1, 0); UNTIL(has(0, "claim the win"));
    stub_go(4); run(100); CHECK_INT(stub_int(1), 1);
    stub_press(EV_FC_CLAIM);
    UNTIL(!strcmp(fake_status("promo001"), "timeout")); UNTIL(has(0, "They left the game. You won.")); run(50);
    tap(PHONE_PAD_CIRCLE); CHECK_INT(stub_page(), 0);

    // ---- the computer
    stub_go(1); stub_press(EV_FC_COMPUTER);
    UNTIL(stub_page() == 3); UNTIL(has(0, "Your move.")); CHECK_STR(stub_text(1), "Stockfish level 2"); CHECK_INT(fake_requests("POST /api/challenge/ai"), 1);
    stub_go(4); run(100); CHECK_STR(stub_text(6), "Call the game off");
    stub_press(EV_FC_RESIGN); UNTIL(has(0, "The game was called off.")); run(50);
    tap(PHONE_PAD_CIRCLE); CHECK_INT(stub_page(), 1);   // back to the tab it was started from

    // About: nothing of ours is painted there, and the app goes on behind it
    stub_go(5); run(100); CHECK_INT(stub_page(), 5); stub_go(1); run(50); CHECK(has(0, "Signed in as Kiwi."));

    // ---- signing out: Lichess is told, the saved token goes
    stub_go(2); run(100); CHECK(has(0, "Signed in as Kiwi."));
    stub_press(EV_FC_SIGNOUT);
    UNTIL(fake_revoked() == 1); CHECK(access(path, F_OK) != 0);
    UNTIL(!has(0, "Signed in as")); CHECK_INT(stub_int(0), 0);
    stub_go(0); run(100); CHECK(has(0, "Not signed in")); CHECK_INT(stub_int(0), 0);
    CHECK(strstr(stub_log(), FAKE_TOKEN) == NULL);
    app_stop(); fake_stop();
    T_END();
}
