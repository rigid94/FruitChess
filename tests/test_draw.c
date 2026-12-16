// test_draw.c - the board picture: the right things in the right squares, both ways up, and what the phone's
// texture format (BC7) keeps of it. Writes build/host/board_*.ppm to look at.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "bc7.h"
#include "chess.h"
#include "draw.h"
#include "t.h"

static uint8_t rgba[BOARD_SIDE * BOARD_SIDE * 4], packed[BC7_BYTES], back[BOARD_SIDE * BOARD_SIDE * 3];
static const uint8_t *px(int x, int y) { return rgba + (y * BOARD_SIDE + x) * 4; }
static int dark(const uint8_t *p) { return p[0] + p[1] + p[2] < 240; }
static int lightish(const uint8_t *p) { return p[0] + p[1] + p[2] > 600; }
static void save(const char *name, const uint8_t *rgb, int step) {
    char path[200]; snprintf(path, sizeof path, "build/host/%s.ppm", name);
    FILE *f = fopen(path, "wb"); if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", BOARD_SIDE, BOARD_SIDE);
    for (int i = 0; i < BOARD_SIDE * BOARD_SIDE; i++) fwrite(rgb + i * step, 1, 3, f);
    fclose(f);
}

int main(void) {
    ch_pos p; ch_start(&p);
    board_view v = {.pos = &p, .cursor = -1, .selected = -1, .last_from = -1, .last_to = -1, .check = -1};
    board_draw(&v, rgba); save("board_start", rgba, 4);
    // White at the bottom: a1 (bottom left) is a dark square, h1 a light one; the middle of the board is empty
    CHECK(px(2, 254)[0] == 181); CHECK(px(253, 254)[0] == 240);
    CHECK(px(16 + 32 * 4, 16 + 32 * 4)[0] == 240 || px(16 + 32 * 4, 16 + 32 * 4)[0] == 181);
    // a white piece at the bottom (e1), a black one at the top (e8)
    CHECK(lightish(px(4 * 32 + 16, 7 * 32 + 26))); CHECK(dark(px(4 * 32 + 16, 26)));
    for (int i = 0; i < BOARD_SIDE * BOARD_SIDE; i++) if (rgba[i * 4 + 3] != 255) { CHECK(!"every pixel is opaque"); break; }
    // squares and screen places, both ways up
    CHECK_INT(board_square(0, 7, 0), 0); CHECK_INT(board_square(7, 0, 0), 63); CHECK_INT(board_square(0, 7, 1), 63); CHECK_INT(board_square(7, 0, 1), 0);
    for (int sq = 0; sq < 64; sq++) for (int fl = 0; fl < 2; fl++) { int c, r; board_place(sq, fl, &c, &r); CHECK_INT(board_square(c, r, fl), sq); }
    // Black at the bottom: the black king's square (e8) is now in the bottom row
    v.flipped = 1; board_draw(&v, rgba);
    CHECK(dark(px(3 * 32 + 16, 7 * 32 + 26))); CHECK(lightish(px(3 * 32 + 16, 26)));
    // a game under way with everything marked: last move, a picked knight and its squares, the cursor
    v.flipped = 0; ch_start(&p); ch_move last; ch_play(&p, "e2e4 e7e5 g1f3 b8c6", &last);
    ch_move mv[32]; int n = ch_legal_from(&p, 21, mv);
    v.last_from = last.from; v.last_to = last.to; v.selected = 21; v.cursor = 28;
    for (int i = 0; i < n; i++) v.targets |= 1ull << mv[i].to;
    board_draw(&v, rgba); save("board_marks", rgba, 4);
    CHECK(px(4 * 32 + 1, 4 * 32 + 1)[2] == 255 && px(4 * 32 + 1, 4 * 32 + 1)[0] == 0);   // the cursor's frame on e4
    CHECK(px(5 * 32 + 2, 5 * 32 + 2)[1] > px(5 * 32 + 2, 5 * 32 + 2)[0]);              // f3 is tinted green
    // what BC7 keeps: the picture the phone shows must stay close to this one
    bc7_pack(rgba, BOARD_SIDE * 4, packed); bc7_unpack(packed, back); save("board_marks_bc7", back, 3);
    double se = 0; for (int i = 0; i < BOARD_SIDE * BOARD_SIDE; i++) for (int c = 0; c < 3; c++) { double d = rgba[i * 4 + c] - back[i * 3 + c]; se += d * d; }
    double psnr = 10 * log10(255.0 * 255.0 / (se / (BOARD_SIDE * BOARD_SIDE * 3)));
    printf("BC7 keeps the board at %.1f dB\n", psnr); CHECK(psnr > 32);
    // check, and the promotion chooser
    ch_fen(&p, "4k3/P7/8/8/8/8/8/4K2r w - - 0 1"); v = (board_view){.pos = &p, .cursor = 48, .selected = 48, .last_from = -1, .last_to = -1, .check = 4, .promo = 1, .promo_white = 1, .promo_pick = 1};
    board_draw(&v, rgba); save("board_promo", rgba, 4);
    CHECK(px(128 - 88 + 44 + 3, 128 - 22 + 3)[2] == 255);    // the frame is on the second choice
    v.promo = 0; board_draw(&v, rgba); save("board_check", rgba, 4);
    CHECK(px(4 * 32 + 3, 7 * 32 + 16)[0] > 200 && px(4 * 32 + 3, 7 * 32 + 16)[1] < 120);   // red under the king
    T_END();
}
