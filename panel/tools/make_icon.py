#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the Settings row icon: a small screen with a pointer, glossy.
usage: make_icon.py <folder>  (writes icon.png and icon@2x.png; needs Pillow)"""
import sys

from PIL import Image, ImageChops, ImageDraw

S = 58 * 8  # drawn large, then reduced


def gradient(top, bottom):
    column = Image.new("RGBA", (1, S))
    for y in range(S):
        t = y / (S - 1)
        column.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,))
    return column.resize((S, S))


def rounded(box, radius, fill=255):
    mask = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(mask)
    x0, y0, x1, y1 = box
    d.rectangle((x0 + radius, y0, x1 - radius, y1), fill=fill)
    d.rectangle((x0, y0 + radius, x1, y1 - radius), fill=fill)
    for x in (x0, x1 - 2 * radius):
        for y in (y0, y1 - 2 * radius):
            d.ellipse((x, y, x + 2 * radius, y + 2 * radius), fill=fill)
    return mask


def draw():
    u = S / 58.0
    px = lambda *v: tuple(round(x * u) for x in v)
    icon = gradient((86, 150, 228), (22, 62, 140))
    d = ImageDraw.Draw(icon)
    # the screen, its stand and base
    d.rectangle(px(8, 11, 50, 42), fill=(236, 240, 246, 255))
    screen = gradient((40, 52, 72), (14, 20, 32))
    icon.paste(screen, (0, 0), rounded(px(11, 14, 47, 39), round(u)))
    d.polygon([px(25, 42), px(33, 42), px(35, 48), px(23, 48)], fill=(206, 212, 222, 255))
    d.rectangle(px(17, 47, 41, 50), fill=(236, 240, 246, 255))
    # the pointer
    arrow = [(24, 18), (24, 39), (29, 34.5), (32.5, 42), (37, 40), (33.5, 33), (40, 32.5)]
    d.polygon([px(*p) for p in arrow], fill=(255, 255, 255, 255))
    d.line([px(*p) for p in arrow + arrow[:2]], fill=(10, 14, 24, 255), width=round(1.6 * u))
    # gloss: the lighter upper half with a curved lower edge
    gloss = Image.new("L", (S, S), 0)
    ImageDraw.Draw(gloss).ellipse(px(-22, -38, 80, 28), fill=70)
    icon = Image.composite(Image.new("RGBA", (S, S), (255, 255, 255, 255)), icon, gloss)
    icon.putalpha(ImageChops.multiply(rounded((0, 0, S - 1, S - 1), round(10 * u)),
                                      Image.new("L", (S, S), 255)))
    return icon


if __name__ == "__main__":
    big = draw()
    for name, size in (("icon.png", 29), ("icon@2x.png", 58)):
        big.resize((size, size), Image.LANCZOS).save(f"{sys.argv[1]}/{name}")
