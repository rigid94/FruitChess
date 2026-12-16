#!/usr/bin/env python3
"""make_icon.py [icon.png] - the app's home-screen icon: a white knight on a green tile, drawn here (our own shape,
the same one the board uses)."""
import os, sys
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'icon.png')
sys.path.insert(0, HERE)
import make_pieces
S = 256
im = Image.new('RGBA', (S, S), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
d.rounded_rectangle((0, 0, S - 1, S - 1), radius=56, fill=(98, 153, 36, 255))
for r in range(2):
    for c in range(2):
        if (r + c) % 2: d.rectangle((c * S // 2, r * S // 2, (c + 1) * S // 2 - 1, (r + 1) * S // 2 - 1), fill=(84, 134, 28, 255))
tile = im.copy(); m = Image.new('L', (S, S), 0); ImageDraw.Draw(m).rounded_rectangle((0, 0, S - 1, S - 1), radius=56, fill=255); im = Image.composite(tile, Image.new('RGBA', (S, S), (0, 0, 0, 0)), m)
K = 208; off = (S - K) // 2
body, line, inner = make_pieces.masks(make_pieces.PIECES[1][1], K)   # the knight
im.paste(Image.new('RGBA', (K, K), (250, 248, 240, 255)), (off, off), body)
im.paste(Image.new('RGBA', (K, K), (28, 26, 22, 255)), (off, off), line)
im.paste(Image.new('RGBA', (K, K), (28, 26, 22, 255)), (off, off), inner)
im.save(out); print('wrote', out)
