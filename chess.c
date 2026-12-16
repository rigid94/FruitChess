// chess.c - see chess.h. A plain 64-square board: moves are generated for the side to move and those that leave its
// own king attacked are dropped. Fast enough by a wide margin for one position a move.
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "chess.h"

#define F(s) ((s) & 7)
#define R(s) ((s) >> 3)
static int on(int f, int r) { return f >= 0 && f < 8 && r >= 0 && r < 8; }
static int mine(char c, int white) { return white ? ch_is_white(c) : ch_is_black(c); }

void ch_start(ch_pos *p) { ch_fen(p, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"); }

int ch_fen(ch_pos *p, const char *s) {
    memset(p, 0, sizeof *p); p->ep = -1; p->fullmove = 1;
    if (!s || !strcmp(s, "startpos")) { ch_start(p); return 0; }
    int f = 0, r = 7;
    for (; *s && *s != ' '; s++) {
        if (*s == '/') { if (f != 8 || --r < 0) return -1; f = 0; }
        else if (*s >= '1' && *s <= '8') { f += *s - '0'; if (f > 8) return -1; }
        else if (strchr("PNBRQKpnbrqk", *s)) { if (f > 7) return -1; p->sq[r * 8 + f++] = *s; }
        else return -1;
    }
    if (r != 0 || f != 8) return -1;
    while (*s == ' ') s++;
    if (*s != 'w' && *s != 'b') return -1;
    p->white = *s++ == 'w';
    while (*s == ' ') s++;
    for (; *s && *s != ' '; s++) {
        if (*s == 'K') p->castle |= CH_WK; else if (*s == 'Q') p->castle |= CH_WQ;
        else if (*s == 'k') p->castle |= CH_BK; else if (*s == 'q') p->castle |= CH_BQ;
    }
    while (*s == ' ') s++;
    if (s[0] >= 'a' && s[0] <= 'h' && s[1] >= '1' && s[1] <= '8') { p->ep = (s[1] - '1') * 8 + (s[0] - 'a'); s += 2; }
    else if (*s == '-') s++;
    while (*s == ' ') s++;
    if (isdigit((unsigned char)*s)) { p->halfmove = atoi(s); while (isdigit((unsigned char)*s)) s++; }
    while (*s == ' ') s++;
    if (isdigit((unsigned char)*s)) p->fullmove = atoi(s);
    // castling rights only where the king and rook still stand
    if (p->sq[4] != 'K') p->castle &= ~(CH_WK | CH_WQ);
    if (p->sq[7] != 'R') p->castle &= ~CH_WK;
    if (p->sq[0] != 'R') p->castle &= ~CH_WQ;
    if (p->sq[60] != 'k') p->castle &= ~(CH_BK | CH_BQ);
    if (p->sq[63] != 'r') p->castle &= ~CH_BK;
    if (p->sq[56] != 'r') p->castle &= ~CH_BQ;
    return 0;
}

static const int KN[8][2] = {{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}};
static const int KG[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};   // rook lines at even, bishop at odd

// Is square s attacked by a piece of that color?
static int attacked(const ch_pos *p, int s, int by_white) {
    int f = F(s), r = R(s);
    char pawn = by_white ? 'P' : 'p', knight = by_white ? 'N' : 'n', bishop = by_white ? 'B' : 'b',
         rook = by_white ? 'R' : 'r', queen = by_white ? 'Q' : 'q', king = by_white ? 'K' : 'k';
    int pr = r + (by_white ? -1 : 1);   // the rank an attacking pawn stands on
    if (on(f - 1, pr) && p->sq[pr * 8 + f - 1] == pawn) return 1;
    if (on(f + 1, pr) && p->sq[pr * 8 + f + 1] == pawn) return 1;
    for (int i = 0; i < 8; i++) {
        int nf = f + KN[i][0], nr = r + KN[i][1];
        if (on(nf, nr) && p->sq[nr * 8 + nf] == knight) return 1;
        nf = f + KG[i][0]; nr = r + KG[i][1];
        if (on(nf, nr) && p->sq[nr * 8 + nf] == king) return 1;
        for (; on(nf, nr); nf += KG[i][0], nr += KG[i][1]) {
            char c = p->sq[nr * 8 + nf];
            if (!c) continue;
            if (c == queen || c == (i & 1 ? bishop : rook)) return 1;
            break;
        }
    }
    return 0;
}
static int king_sq(const ch_pos *p, int white) {
    char k = white ? 'K' : 'k';
    for (int s = 0; s < 64; s++) if (p->sq[s] == k) return s;
    return -1;
}
int ch_in_check(const ch_pos *p, int white) { int k = king_sq(p, white); return k >= 0 && attacked(p, k, !white); }

static int add(ch_move *out, int n, int from, int to, char promo) { out[n].from = (uint8_t)from; out[n].to = (uint8_t)to; out[n].promo = promo; return n + 1; }
static int add_pawn(ch_move *out, int n, int from, int to) {
    if (R(to) == 0 || R(to) == 7) { n = add(out, n, from, to, 'q'); n = add(out, n, from, to, 'r'); n = add(out, n, from, to, 'b'); return add(out, n, from, to, 'n'); }
    return add(out, n, from, to, 0);
}
// The moves of the piece on s that the pieces' movement allows (the king may still be left attacked)
static int pseudo(const ch_pos *p, int s, ch_move *out, int n) {
    char c = p->sq[s]; int w = p->white, f = F(s), r = R(s);
    if (!c || !mine(c, w)) return n;
    switch (tolower((unsigned char)c)) {
    case 'p': {
        int d = w ? 1 : -1, r1 = r + d;
        if (on(f, r1) && !p->sq[r1 * 8 + f]) {
            n = add_pawn(out, n, s, r1 * 8 + f);
            if (r == (w ? 1 : 6) && !p->sq[(r1 + d) * 8 + f]) n = add(out, n, s, (r1 + d) * 8 + f, 0);
        }
        for (int df = -1; df <= 1; df += 2) {
            if (!on(f + df, r1)) continue;
            int t = r1 * 8 + f + df;
            if ((p->sq[t] && mine(p->sq[t], !w)) || t == p->ep) n = add_pawn(out, n, s, t);
        }
        break; }
    case 'n':
        for (int i = 0; i < 8; i++) {
            int nf = f + KN[i][0], nr = r + KN[i][1];
            if (on(nf, nr) && !mine(p->sq[nr * 8 + nf], w)) n = add(out, n, s, nr * 8 + nf, 0);
        }
        break;
    case 'k':
        for (int i = 0; i < 8; i++) {
            int nf = f + KG[i][0], nr = r + KG[i][1];
            if (on(nf, nr) && !mine(p->sq[nr * 8 + nf], w)) n = add(out, n, s, nr * 8 + nf, 0);
        }
        // castling: the squares between empty, the king not in check and not passing through or landing on an attacked square
        if (s == (w ? 4 : 60) && !attacked(p, s, !w)) {
            if (p->castle & (w ? CH_WK : CH_BK) && !p->sq[s + 1] && !p->sq[s + 2] && !attacked(p, s + 1, !w) && !attacked(p, s + 2, !w)) n = add(out, n, s, s + 2, 0);
            if (p->castle & (w ? CH_WQ : CH_BQ) && !p->sq[s - 1] && !p->sq[s - 2] && !p->sq[s - 3] && !attacked(p, s - 1, !w) && !attacked(p, s - 2, !w)) n = add(out, n, s, s - 2, 0);
        }
        break;
    default:   // bishop, rook, queen: along their lines until something is in the way
        for (int i = 0; i < 8; i++) {
            if (tolower((unsigned char)c) == 'b' && !(i & 1)) continue;
            if (tolower((unsigned char)c) == 'r' && (i & 1)) continue;
            for (int nf = f + KG[i][0], nr = r + KG[i][1]; on(nf, nr); nf += KG[i][0], nr += KG[i][1]) {
                char t = p->sq[nr * 8 + nf];
                if (t && mine(t, w)) break;
                n = add(out, n, s, nr * 8 + nf, 0);
                if (t) break;
            }
        }
    }
    return n;
}

void ch_make(ch_pos *p, ch_move m) {
    char c = p->sq[m.from], low = (char)tolower((unsigned char)c); int w = ch_is_white(c), capture = p->sq[m.to] != 0;
    p->sq[m.from] = 0;
    if (low == 'p' && m.to == p->ep) { p->sq[m.to + (w ? -8 : 8)] = 0; capture = 1; }   // en passant: the pawn beside
    p->ep = -1;
    if (low == 'p' && abs((int)m.to - (int)m.from) == 16) p->ep = (m.from + m.to) / 2;
    if (low == 'p' && (R(m.to) == 0 || R(m.to) == 7)) { char pr = m.promo ? m.promo : 'q'; c = (char)(w ? toupper((unsigned char)pr) : tolower((unsigned char)pr)); }
    if (low == 'k' && abs((int)m.to - (int)m.from) == 2) {   // castling: the rook jumps over
        if (m.to > m.from) { p->sq[m.to - 1] = p->sq[m.to + 1]; p->sq[m.to + 1] = 0; }
        else { p->sq[m.to + 1] = p->sq[m.to - 2]; p->sq[m.to - 2] = 0; }
    }
    p->sq[m.to] = c;
    if (low == 'k') p->castle &= w ? ~(CH_WK | CH_WQ) : ~(CH_BK | CH_BQ);
    if (m.from == 7 || m.to == 7) p->castle &= ~CH_WK;
    if (m.from == 0 || m.to == 0) p->castle &= ~CH_WQ;
    if (m.from == 63 || m.to == 63) p->castle &= ~CH_BK;
    if (m.from == 56 || m.to == 56) p->castle &= ~CH_BQ;
    p->halfmove = low == 'p' || capture ? 0 : p->halfmove + 1;
    if (!p->white) p->fullmove++;
    p->white = !p->white;
}

static int filter(const ch_pos *p, ch_move *out, int n) {   // keep the moves that don't leave the mover's king attacked
    int k = 0;
    for (int i = 0; i < n; i++) {
        ch_pos q = *p; ch_make(&q, out[i]);
        if (!ch_in_check(&q, p->white)) out[k++] = out[i];
    }
    return k;
}
int ch_legal(const ch_pos *p, ch_move *out) {
    int n = 0;
    for (int s = 0; s < 64; s++) n = pseudo(p, s, out, n);
    return filter(p, out, n);
}
int ch_legal_from(const ch_pos *p, int from, ch_move *out) {
    if (from < 0 || from > 63) return 0;
    return filter(p, out, pseudo(p, from, out, 0));
}
int ch_state(const ch_pos *p) {
    ch_move mv[CH_MAX_MOVES];
    if (ch_legal(p, mv)) return CH_GOING;
    return ch_in_check(p, p->white) ? CH_MATE : CH_STALEMATE;
}

void ch_text(ch_move m, char out[6]) {
    out[0] = (char)('a' + F(m.from)); out[1] = (char)('1' + R(m.from)); out[2] = (char)('a' + F(m.to)); out[3] = (char)('1' + R(m.to));
    out[4] = m.promo; out[5] = 0;
}
int ch_parse(const ch_pos *p, const char *s, ch_move *m) {
    if (!s || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8' || s[2] < 'a' || s[2] > 'h' || s[3] < '1' || s[3] > '8') return 0;
    int from = (s[1] - '1') * 8 + (s[0] - 'a'), to = (s[3] - '1') * 8 + (s[2] - 'a');
    char promo = (char)tolower((unsigned char)s[4]);
    if (promo && promo != ' ' && !strchr("qrbn", promo)) return 0;
    if (promo == ' ') promo = 0;
    // the king onto its own rook: castling as Chess960 writes it
    char c = p->sq[from], t = p->sq[to];
    if (c && t && tolower((unsigned char)c) == 'k' && tolower((unsigned char)t) == 'r' && mine(c, p->white) && mine(t, p->white))
        to = to > from ? from + 2 : from - 2;
    ch_move mv[32]; int n = ch_legal_from(p, from, mv);
    for (int i = 0; i < n; i++) if (mv[i].to == to && mv[i].promo == promo) { *m = mv[i]; return 1; }
    return 0;
}
int ch_play(ch_pos *p, const char *moves, ch_move *last) {
    int n = 0;
    for (const char *s = moves; s && *s; ) {
        while (*s == ' ') s++;
        if (!*s) break;
        char one[8] = {0}; int k = 0;
        while (*s && *s != ' ' && k < 6) one[k++] = *s++;
        while (*s && *s != ' ') s++;
        ch_move m;
        if (!ch_parse(p, one, &m)) break;
        ch_make(p, m); if (last) *last = m; n++;
    }
    return n;
}
