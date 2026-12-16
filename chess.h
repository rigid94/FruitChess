// chess.h - the rules of chess: a position, its legal moves, and moves in the notation Lichess uses (UCI: "e2e4",
// "e7e8q"). No engine, no evaluation: the app only needs to know what may be played and when a game is over.
#pragma once
#include <stdint.h>

// Squares are 0..63: a1 = 0, b1 = 1, ... h1 = 7, a2 = 8, ... h8 = 63 (file = sq & 7, rank = sq >> 3).
// Pieces are letters: 'P' 'N' 'B' 'R' 'Q' 'K' white, 'p' 'n' 'b' 'r' 'q' 'k' black, 0 empty.
typedef struct {
    char sq[64];
    int white;       // 1: White moves next
    int castle;      // CH_WK | CH_WQ | CH_BK | CH_BQ still allowed
    int ep;          // the square a pawn may capture onto en passant, -1: none
    int halfmove;    // moves since a capture or pawn move (the 50-move rule counts 100)
    int fullmove;
} ch_pos;
enum { CH_WK = 1, CH_WQ = 2, CH_BK = 4, CH_BQ = 8 };
typedef struct { uint8_t from, to; char promo; } ch_move;   // promo: 'q' 'r' 'b' 'n', or 0
#define CH_MAX_MOVES 256

void ch_start(ch_pos *p);                                   // the starting position
int ch_fen(ch_pos *p, const char *fen);                     // 0: read; -1: not a position
int ch_legal(const ch_pos *p, ch_move *out);                // the legal moves (out: CH_MAX_MOVES), how many
int ch_legal_from(const ch_pos *p, int from, ch_move *out); // only those of the piece on `from`
int ch_in_check(const ch_pos *p, int white);                // 1: that side's king is attacked
void ch_make(ch_pos *p, ch_move m);                         // play m (it must be one of ch_legal's)
// A move as text. Castling is the king's own two-square move ("e1g1"); king-onto-rook ("e1h1", as Chess960 writes
// it) is read as the same move. 1: it is legal in p, *m is filled. 0: not.
int ch_parse(const ch_pos *p, const char *uci, ch_move *m);
void ch_text(ch_move m, char out[6]);
// Play a list of moves separated by spaces from the position in p. Returns how many were played; it stops at the
// first that isn't legal (*last: the last one played, if any).
int ch_play(ch_pos *p, const char *moves, ch_move *last);
enum { CH_GOING, CH_MATE, CH_STALEMATE };
int ch_state(const ch_pos *p);                              // for the side to move
static inline int ch_is_white(char c) { return c >= 'A' && c <= 'Z'; }
static inline int ch_is_black(char c) { return c >= 'a' && c <= 'z'; }
