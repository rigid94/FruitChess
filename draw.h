// draw.h - the board as a picture: 256 x 256 pixels, 32 to a square, ready for bc7_pack().
#pragma once
#include <stdint.h>
#include "chess.h"

#define BOARD_SIDE 256
typedef struct {
    const ch_pos *pos;
    int flipped;              // 1: Black's side at the bottom
    int cursor;               // the square the D-pad is on, -1: none
    int selected;             // the square of the piece picked up, -1: none
    uint64_t targets;         // where the picked piece may go (bit = square)
    int last_from, last_to;   // the move just played, -1: none
    int check;                // the square of a king in check, -1: none
    int promo;                // 1: the "promote to" chooser is up
    int promo_white;          // ... with pieces of this color
    int promo_pick;           // ... and this one under the cursor: 0 queen, 1 rook, 2 bishop, 3 knight
} board_view;
// rgba: BOARD_SIDE * BOARD_SIDE * 4 bytes
void board_draw(const board_view *v, uint8_t *rgba);
// The square at a place on the screen (col 0 = left, row 0 = top) and back, for the cursor's moves
int board_square(int col, int row, int flipped);
void board_place(int sq, int flipped, int *col, int *row);
