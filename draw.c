// draw.c - see draw.h. Squares, the marks on them (last move, the picked piece, where it may go, check), the pieces
// from their masks (pieces.h), the cursor's frame on top, and the promotion chooser over everything.
#include <string.h>
#include "draw.h"
#include "pieces.h"

#define Q 32   // a square's side
typedef struct { uint8_t r, g, b; } rgb;
static const rgb LIGHT = {240, 217, 181}, DARK = {181, 136, 99}, LAST = {206, 210, 107}, PICKED = {106, 168, 92},
                 CHECK = {226, 62, 52}, DOT = {28, 96, 44}, CURSOR = {0, 214, 255}, CURSOR_EDGE = {8, 24, 40},
                 W_FILL = {250, 250, 245}, W_LINE = {30, 30, 30}, B_FILL = {45, 45, 48}, B_LINE = {15, 15, 15}, B_INNER = {215, 215, 215},
                 PANEL = {36, 38, 44};

static void mix(uint8_t *px, rgb c, int a) {   // a: 0..255
    px[0] = (uint8_t)((px[0] * (255 - a) + c.r * a + 127) / 255);
    px[1] = (uint8_t)((px[1] * (255 - a) + c.g * a + 127) / 255);
    px[2] = (uint8_t)((px[2] * (255 - a) + c.b * a + 127) / 255);
}
static uint8_t *at(uint8_t *rgba, int x, int y) { return rgba + (y * BOARD_SIDE + x) * 4; }

int board_square(int col, int row, int flipped) { return flipped ? row * 8 + (7 - col) : (7 - row) * 8 + col; }
void board_place(int sq, int flipped, int *col, int *row) {
    int f = sq & 7, r = sq >> 3;
    *col = flipped ? 7 - f : f; *row = flipped ? r : 7 - r;
}

static void fill(uint8_t *rgba, int x0, int y0, int w, int h, rgb c, int a) {
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) mix(at(rgba, x, y), c, a);
}
static void piece(uint8_t *rgba, int x0, int y0, char c) {
    static const char ORDER[] = "pnbrqk";
    const char *o = strchr(ORDER, c | 0x20); if (!c || !o) return;
    int white = ch_is_white(c); const uint8_t (*m)[PIECE_SIDE * PIECE_SIDE] = PIECE_MASK[o - ORDER];
    for (int y = 0; y < Q; y++) for (int x = 0; x < Q; x++) {
        uint8_t *px = at(rgba, x0 + x, y0 + y); int i = y * PIECE_SIDE + x;
        if (m[1][i]) mix(px, white ? W_LINE : B_LINE, m[1][i]);
        if (m[0][i]) mix(px, white ? W_FILL : B_FILL, m[0][i]);
        if (m[2][i]) mix(px, white ? W_LINE : B_INNER, m[2][i]);
    }
}
// A filled circle or a ring, edges smoothed over one pixel. r0 = 0: a disc. Distances in 1/16 pixel.
static void ring(uint8_t *rgba, int x0, int y0, int r0, int r1, rgb c, int alpha) {
    for (int y = 0; y < Q; y++) for (int x = 0; x < Q; x++) {
        int dx = (2 * x + 1 - Q) * 8, dy = (2 * y + 1 - Q) * 8, d2 = dx * dx + dy * dy, d = 0;
        while ((d + 1) * (d + 1) <= d2) d++;                 // the distance from the square's middle
        int in = d - r0 * 16, out = r1 * 16 - d, a = 255;
        if (r0 && in < 16) a = in <= 0 ? 0 : a * in / 16;
        if (out < 16) a = out <= 0 ? 0 : a * out / 16;
        if (a) mix(at(rgba, x0 + x, y0 + y), c, a * alpha / 255);
    }
}
static void frame(uint8_t *rgba, int x0, int y0, int side) {   // the cursor: a bright frame with a dark line inside it
    for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) {
        int e = x < y ? x : y; if (side - 1 - x < e) e = side - 1 - x; if (side - 1 - y < e) e = side - 1 - y;
        if (e < 3) mix(at(rgba, x0 + x, y0 + y), CURSOR, 255); else if (e == 3) mix(at(rgba, x0 + x, y0 + y), CURSOR_EDGE, 150);
    }
}

void board_draw(const board_view *v, uint8_t *rgba) {
    const ch_pos *p = v->pos;
    for (int sq = 0; sq < 64; sq++) {
        int col, row; board_place(sq, v->flipped, &col, &row);
        int x0 = col * Q, y0 = row * Q, light = ((sq & 7) + (sq >> 3)) & 1;
        fill(rgba, x0, y0, Q, Q, light ? LIGHT : DARK, 255);
        for (int y = y0; y < y0 + Q; y++) for (int x = x0; x < x0 + Q; x++) at(rgba, x, y)[3] = 255;
        if (sq == v->last_from || sq == v->last_to) fill(rgba, x0, y0, Q, Q, LAST, 150);
        if (sq == v->selected) fill(rgba, x0, y0, Q, Q, PICKED, 190);
        if (sq == v->check) ring(rgba, x0, y0, 0, 17, CHECK, 215);
        piece(rgba, x0, y0, p->sq[sq]);
        if (v->targets >> sq & 1) { if (p->sq[sq]) ring(rgba, x0, y0, 12, 15, DOT, 200); else ring(rgba, x0, y0, 0, 5, DOT, 170); }
    }
    if (v->cursor >= 0 && v->cursor < 64 && !v->promo) { int col, row; board_place(v->cursor, v->flipped, &col, &row); frame(rgba, col * Q, row * Q, Q); }
    if (v->promo) {   // the four pieces a pawn can become, in a row over a dimmed board
        static const char WHAT[] = "qrbn";
        fill(rgba, 0, 0, BOARD_SIDE, BOARD_SIDE, PANEL, 150);
        int x0 = (BOARD_SIDE - 4 * 44) / 2, y0 = (BOARD_SIDE - 44) / 2;
        fill(rgba, x0 - 6, y0 - 6, 4 * 44 + 12, 44 + 12, PANEL, 255);
        for (int i = 0; i < 4; i++) {
            fill(rgba, x0 + i * 44 + 2, y0 + 2, 40, 40, (i & 1) ? DARK : LIGHT, 255);
            piece(rgba, x0 + i * 44 + 6, y0 + 6, (char)(v->promo_white ? WHAT[i] - 32 : WHAT[i]));
            if (i == v->promo_pick) frame(rgba, x0 + i * 44 + 2, y0 + 2, 40);
        }
    }
}
