#!/usr/bin/env python3
"""Makes what gfx/solid.fx needs: the nick for the solid letters and the print of the cloth."""
import os
from PIL import Image
GFX = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "gfx")
G = {"T": ["#####", "#####", ".##..", ".##..", ".##..", ".##..", ".##..", ".##..", ".##.."], "U": ["##.##"] * 7 + ["#####", ".###."],
     "X": ["##.##", "##.##", "##.##", ".###.", "..#..", ".###.", "##.##", "##.##", "##.##"], "I": ["##"] * 9,
     "N": ["#...#", "##..#", "##..#", "###.#", "#####", "#.###", "#..##", "#..##", "#...#"],
     "E": ["#####", "#####", "##...", "##...", "####.", "##...", "##...", "#####", "#####"],
     "4": ["##..##", "##..##", "##..##", "##..##", "######", "######", "....##", "....##", "....##"],
     "0": [".####.", "######"] + ["##..##"] * 5 + ["######", ".####."], "C": [".#####", "######"] + ["##...."] * 5 + ["######", ".#####"],
     "3": ["#####.", "######", "....##", ".#####", ".#####", "....##", "....##", "######", "#####."]}
def cells(word, gap):
    x, s = 0, set()
    for c in word:
        s |= {(x + i, y) for y, r in enumerate(G[c]) for i, ch in enumerate(r) if ch == "#"}
        x += len(G[c][0]) + gap
    return s, x - gap
s, wide = cells("TUXINET", 1)
s = {(x + (44 - wide) // 2, y + 1) for x, y in s}
im = Image.new("L", (44, 9))
for x, y in s: im.putpixel((x, y - 1), 255)
im.save(f"{GFX}/solid_nick.png")
s, wide = cells("40C3", 3)
im = Image.new("L", (44, 11))
for x, y in s: im.putpixel((x + (44 - wide) // 2, y + 1), 255)
im.save(f"{GFX}/solid_40c3.png")
