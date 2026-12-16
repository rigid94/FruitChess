// test_chess.c - the rules: move counts of well-known test positions ("perft": every sequence of legal moves to a
// depth, counted; one wrong rule shows up as a wrong count), then castling, en passant, promotion, mate and stalemate.
#include "chess.h"
#include "t.h"

static long perft(const ch_pos *p, int depth) {
    ch_move mv[CH_MAX_MOVES]; int n = ch_legal(p, mv);
    if (depth == 1) return n;
    long sum = 0;
    for (int i = 0; i < n; i++) { ch_pos q = *p; ch_make(&q, mv[i]); sum += perft(&q, depth - 1); }
    return sum;
}
static long perft_fen(const char *fen, int depth) { ch_pos p; if (ch_fen(&p, fen)) return -1; return perft(&p, depth); }

int main(void) {
    ch_pos p;
    // the published counts (chessprogramming.org "Perft Results")
    CHECK_INT(perft_fen("startpos", 1), 20);
    CHECK_INT(perft_fen("startpos", 2), 400);
    CHECK_INT(perft_fen("startpos", 3), 8902);
    CHECK_INT(perft_fen("startpos", 4), 197281);
    const char *kiwi = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";
    CHECK_INT(perft_fen(kiwi, 1), 48); CHECK_INT(perft_fen(kiwi, 2), 2039); CHECK_INT(perft_fen(kiwi, 3), 97862);
    const char *p3 = "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1";
    CHECK_INT(perft_fen(p3, 1), 14); CHECK_INT(perft_fen(p3, 2), 191); CHECK_INT(perft_fen(p3, 3), 2812); CHECK_INT(perft_fen(p3, 4), 43238);
    const char *p4 = "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1";
    CHECK_INT(perft_fen(p4, 1), 6); CHECK_INT(perft_fen(p4, 2), 264); CHECK_INT(perft_fen(p4, 3), 9467);
    const char *p5 = "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8";
    CHECK_INT(perft_fen(p5, 1), 44); CHECK_INT(perft_fen(p5, 2), 1486); CHECK_INT(perft_fen(p5, 3), 62379);
    const char *p6 = "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10";
    CHECK_INT(perft_fen(p6, 1), 46); CHECK_INT(perft_fen(p6, 2), 2079); CHECK_INT(perft_fen(p6, 3), 89890);

    // a game as Lichess sends it: the moves so far, in one line
    ch_move last; ch_start(&p);
    CHECK_INT(ch_play(&p, "e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 e1g1", &last), 7);   // (the last: White castles)
    CHECK(p.sq[6] == 'K' && p.sq[5] == 'R' && !p.sq[7] && !p.sq[4]);
    CHECK(!(p.castle & (CH_WK | CH_WQ)) && (p.castle & CH_BK));
    CHECK(!p.white && last.from == 4 && last.to == 6);
    // castling written the Chess960 way (king onto its rook) is the same move
    ch_start(&p); CHECK_INT(ch_play(&p, "e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 e1h1", NULL), 7); CHECK(p.sq[6] == 'K' && p.sq[5] == 'R');
    // a move that isn't legal stops the list there
    ch_start(&p); CHECK_INT(ch_play(&p, "e2e4 e7e5 e4e5", NULL), 2);
    ch_start(&p); CHECK_INT(ch_play(&p, "e2e4 nonsense", NULL), 1);
    // en passant: the pawn that passed is taken off
    ch_start(&p); CHECK_INT(ch_play(&p, "e2e4 a7a6 e4e5 d7d5 e5d6", NULL), 5);
    CHECK(p.sq[43] == 'P' && !p.sq[35] && !p.sq[36]);
    // and only on the very next move
    ch_start(&p); CHECK_INT(ch_play(&p, "e2e4 a7a6 e4e5 d7d5 a2a3 a6a5 e5d6", NULL), 6);
    // promotion: the letter says to what; without one the move isn't complete
    CHECK_INT(ch_fen(&p, "8/P6k/8/8/8/8/8/K7 w - - 0 1"), 0);
    ch_move m; CHECK(!ch_parse(&p, "a7a8", &m)); CHECK(ch_parse(&p, "a7a8n", &m)); ch_make(&p, m); CHECK(p.sq[56] == 'N');
    char t[6]; ch_text(m, t); CHECK_STR(t, "a7a8n");
    // the moves of one piece
    ch_start(&p); ch_move mv[CH_MAX_MOVES];
    CHECK_INT(ch_legal_from(&p, 6, mv), 2);    // the g1 knight
    CHECK_INT(ch_legal_from(&p, 12, mv), 2);   // the e2 pawn
    CHECK_INT(ch_legal_from(&p, 4, mv), 0);    // the king
    CHECK_INT(ch_legal_from(&p, 52, mv), 0);   // a black pawn: not Black's move
    // a pinned piece may not leave its line
    CHECK_INT(ch_fen(&p, "4r1k1/8/8/8/8/8/4N3/4K3 w - - 0 1"), 0); CHECK_INT(ch_legal_from(&p, 12, mv), 0);
    // mate and stalemate
    ch_start(&p); ch_play(&p, "f2f3 e7e5 g2g4 d8h4", NULL); CHECK_INT(ch_state(&p), CH_MATE); CHECK(ch_in_check(&p, 1));
    CHECK_INT(ch_fen(&p, "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"), 0); CHECK_INT(ch_state(&p), CH_STALEMATE); CHECK(!ch_in_check(&p, 0));
    ch_start(&p); CHECK_INT(ch_state(&p), CH_GOING);
    // no castling out of, through or into check
    CHECK_INT(ch_fen(&p, "4k3/8/8/8/8/8/5r2/R3K2R w KQ - 0 1"), 0); CHECK(!ch_parse(&p, "e1g1", &m)); CHECK(ch_parse(&p, "e1c1", &m));
    CHECK_INT(ch_fen(&p, "4k3/8/8/8/8/8/4r3/R3K2R w KQ - 0 1"), 0); CHECK(!ch_parse(&p, "e1g1", &m)); CHECK(!ch_parse(&p, "e1c1", &m));
    // bad positions are refused
    CHECK_INT(ch_fen(&p, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP w KQkq - 0 1"), -1);
    CHECK_INT(ch_fen(&p, "9/8/8/8/8/8/8/8 w - - 0 1"), -1);
    T_END();
}
