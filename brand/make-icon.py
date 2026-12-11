#!/usr/bin/python3
# The Optic Bench mark, in the family of the Zero IMX one: "BENCH" cut out of a white rounded
# block, "OPTIC" above it, on transparent.
# make-icon.py OUT.png SIZE
import sys
from PIL import Image, ImageDraw
G = {"O": ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
     "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
     "T": ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
     "I": ["01110", "00100", "00100", "00100", "00100", "00100", "01110"],
     "C": ["01110", "10001", "10000", "10000", "10000", "10001", "01110"],
     # BENCH is five letters where IMX is three: its letters are four dots wide, so the strokes stay heavy
     "b": ["1110", "1001", "1001", "1110", "1001", "1001", "1110"],
     "e": ["1111", "1000", "1000", "1110", "1000", "1000", "1111"],
     "n": ["1001", "1101", "1101", "1011", "1011", "1001", "1001"],
     "c": ["0111", "1000", "1000", "1000", "1000", "1000", "0111"],
     "h": ["1001", "1001", "1001", "1111", "1001", "1001", "1001"]}
def text(d, s, x, y, pw, ph, fill, gap=1):
    for ch in s:
        for r, row in enumerate(G[ch]):
            for c, bit in enumerate(row):
                if bit == "1": d.rectangle([x + c * pw, y + r * ph, x + (c + 1) * pw - 1, y + (r + 1) * ph - 1], fill=fill)
        x += (len(G[ch][0]) + gap) * pw
def width(s, pw, gap=1): return sum((len(G[c][0]) + gap) * pw for c in s) - gap * pw
out, size = sys.argv[1], int(sys.argv[2])
K = 8                                    # oversample, then shrink: clean edges at any size
im = Image.new("RGBA", (100 * K, 100 * K), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
W = (255, 255, 255, 255)
# OPTIC: the five letters spread over the block's whole width, as ZERO is on the Zero IMX mark
left, right = 6 * K, 94 * K
zw, zp = 22, 2 * K
step = (right - left - 5 * 5 * zw) // 4
for i, ch in enumerate("OPTIC"):
    text(d, ch, left + i * (5 * zw + step), 14 * K, zw, zp, W, 0)
d.rounded_rectangle([left, 36 * K, right, 86 * K], radius=12 * K, fill=W)
pw, ph = 27, 36; iw = width("bench", pw, 1)
text(d, "bench", (100 * K - iw) // 2, 36 * K + (50 * K - 7 * ph) // 2, pw, ph, (0, 0, 0, 0), 1)
im.resize((size, size), Image.LANCZOS).save(out)
