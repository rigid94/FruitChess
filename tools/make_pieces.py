#!/usr/bin/env python3
"""Draws the six chess pieces (our own shapes, nothing copied) and writes pieces.h: for each piece three 32 x 32
masks: its body, the outline around the body, and the lines drawn inside it. draw.c colors them: a white piece is a
light body with dark lines, a black piece a dark body with light inner lines.
    python3 tools/make_pieces.py pieces.h [preview.png]
Needs Pillow."""
import sys
from PIL import Image, ImageDraw, ImageFilter

S = 32            # a piece's side in the board picture
K = 16            # drawn this many times larger, then scaled down
U = S * K / 100   # the shapes below are on a 100 x 100 grid

def P(pts): return [(x * U, y * U) for x, y in pts]
def B(x0, y0, x1, y1): return (x0 * U, y0 * U, x1 * U, y1 * U)

def base(d, top=74):
    """What every piece stands on: a waist and a wide foot."""
    d.polygon(P([(30, top), (70, top), (76, 82), (24, 82)]), fill=255)
    d.rounded_rectangle(B(20, 80, 80, 90), radius=3 * U, fill=255)

def pawn(d, i):
    d.ellipse(B(36, 16, 64, 44), fill=255)
    d.polygon(P([(42, 40), (58, 40), (66, 74), (34, 74)]), fill=255)
    d.rounded_rectangle(B(34, 42, 66, 50), radius=3 * U, fill=255)
    base(d)

def rook(d, i):
    for x in (24, 43, 62): d.rectangle(B(x, 14, x + 14, 30), fill=255)
    d.rectangle(B(24, 24, 76, 38), fill=255)
    d.polygon(P([(32, 38), (68, 38), (70, 74), (30, 74)]), fill=255)
    base(d)
    i.line(P([(31, 40), (69, 40)]), fill=255, width=int(2.6 * U))

def knight(d, i):
    # a horse's head looking left: nose, forehead, ear, then the neck down the back
    d.polygon(P([(34, 74), (36, 60), (46, 46), (34, 50), (24, 54), (18, 46), (26, 34), (36, 22), (40, 10), (48, 18),
                 (60, 22), (72, 36), (76, 56), (74, 74)]), fill=255)
    base(d)
    i.ellipse(B(34, 27, 41, 34), fill=255)                                           # the eye
    i.line(P([(58, 28), (66, 42), (68, 58)]), fill=255, width=int(2.4 * U))         # the mane
    i.line(P([(21, 45), (25, 47)]), fill=255, width=int(2.2 * U))                   # the nostril

def bishop(d, i):
    d.ellipse(B(44, 8, 56, 20), fill=255)
    d.polygon(P([(50, 16), (64, 36), (66, 50), (60, 62), (40, 62), (34, 50), (36, 36)]), fill=255)
    d.ellipse(B(34, 28, 66, 64), fill=255)
    d.rounded_rectangle(B(32, 60, 68, 68), radius=3 * U, fill=255)
    d.polygon(P([(40, 66), (60, 66), (66, 74), (34, 74)]), fill=255)
    base(d)
    i.line(P([(50, 28), (58, 44)]), fill=255, width=int(3 * U))                     # the cut in the mitre

def queen(d, i):
    tips = [(18, 30), (34, 22), (50, 18), (66, 22), (82, 30)]
    d.polygon(P([(18, 32), (30, 54), (34, 24), (42, 52), (50, 20), (58, 52), (66, 24), (70, 54), (82, 32), (72, 66), (28, 66)]), fill=255)
    for x, y in tips: d.ellipse(B(x - 6, y - 6, x + 6, y + 6), fill=255)
    d.polygon(P([(28, 64), (72, 64), (70, 76), (30, 76)]), fill=255)
    base(d, 74)
    i.line(P([(30, 66), (70, 66)]), fill=255, width=int(2.6 * U))

def king(d, i):
    d.rectangle(B(46, 4, 54, 30), fill=255); d.rectangle(B(38, 10, 62, 18), fill=255)   # the cross
    d.pieslice(B(22, 28, 54, 76), 180, 360, fill=255); d.pieslice(B(46, 28, 78, 76), 180, 360, fill=255)
    d.polygon(P([(22, 50), (78, 50), (70, 68), (30, 68)]), fill=255)
    d.ellipse(B(40, 26, 60, 60), fill=255)
    d.polygon(P([(30, 66), (70, 66), (70, 76), (30, 76)]), fill=255)
    base(d, 74)
    i.line(P([(31, 68), (69, 68)]), fill=255, width=int(2.6 * U))
    i.line(P([(50, 34), (50, 62)]), fill=255, width=int(2.2 * U))

PIECES = [('P', pawn), ('N', knight), ('B', bishop), ('R', rook), ('Q', queen), ('K', king)]

def masks(fn, side=S):
    """A piece's three layers (body, outline, inner lines) at side x side pixels."""
    body = Image.new('L', (S * K, S * K), 0); inner = Image.new('L', (S * K, S * K), 0)
    fn(ImageDraw.Draw(body), ImageDraw.Draw(inner))
    grown = body.filter(ImageFilter.MaxFilter(2 * int(1.1 * K) + 1))                 # the body, 1.1 pixels wider all round
    line = Image.composite(Image.new('L', body.size, 0), grown, body)                # ... minus the body: the outline
    inner = Image.composite(inner, Image.new('L', body.size, 0), body)               # inner lines only inside the body
    small = lambda im: im.resize((side, side), Image.LANCZOS)
    return small(body), small(line), small(inner)

def main():
    out = sys.argv[1]
    lines = ['// pieces.h - the chess pieces as masks (made by tools/make_pieces.py: do not edit).',
             '// PIECE_MASK[piece][layer][y * 32 + x]: piece 0..5 = P N B R Q K; layer 0 the body, 1 its outline, 2 the lines inside.',
             '#pragma once', '#include <stdint.h>', '#define PIECE_SIDE %d' % S,
             'static const uint8_t PIECE_MASK[6][3][PIECE_SIDE * PIECE_SIDE] = {']
    sheet = Image.new('RGB', (S * 6 * 4, S * 2 * 4), (181, 136, 99))
    for n, (name, fn) in enumerate(PIECES):
        ms = masks(fn)
        lines.append('  { // %s' % name)
        for m in ms:
            data = list(m.getdata())
            lines.append('    {' + ','.join(str(v) for v in data) + '},')
        lines.append('  },')
        for row, (fill, edge, detail) in enumerate((((250, 250, 245), (30, 30, 30), (30, 30, 30)), ((45, 45, 48), (15, 15, 15), (215, 215, 215)))):
            sq = Image.new('RGB', (S, S), (240, 217, 181) if (n + row) % 2 == 0 else (181, 136, 99))
            sq.paste(Image.new('RGB', (S, S), edge), (0, 0), ms[1]); sq.paste(Image.new('RGB', (S, S), fill), (0, 0), ms[0])
            sq.paste(Image.new('RGB', (S, S), detail), (0, 0), ms[2])
            sheet.paste(sq.resize((S * 4, S * 4), Image.NEAREST), (n * S * 4, row * S * 4))
    lines.append('};')
    open(out, 'w', newline='\n').write('\n'.join(lines) + '\n')
    print('wrote', out)
    if len(sys.argv) > 2: sheet.save(sys.argv[2]); print('wrote', sys.argv[2])

if __name__ == '__main__': main()
