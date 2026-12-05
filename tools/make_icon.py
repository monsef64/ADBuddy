#!/usr/bin/env python3
"""Generates assets/adbuddy.png (256px) and assets/adbuddy.ico from vector shapes."""
from PIL import Image, ImageDraw
import os

def draw(size):
    S = 4  # supersampling
    W = size * S
    img = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    r = int(W * 0.22)
    # background: rounded square with vertical gradient
    grad = Image.new("RGBA", (W, W))
    gd = ImageDraw.Draw(grad)
    top, bot = (34, 40, 52), (16, 18, 24)
    for y in range(W):
        t = y / (W - 1)
        gd.line([(0, y), (W, y)], fill=tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3)) + (255,))
    mask = Image.new("L", (W, W), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, W - 1, W - 1], radius=r, fill=255)
    img.paste(grad, (0, 0), mask)
    d.rounded_rectangle([W * 0.012, W * 0.012, W * 0.988, W * 0.988], radius=r, outline=(61, 220, 132, 90), width=max(1, int(W * 0.012)))

    green = (61, 220, 132, 255)
    # android head (half disc)
    cx, cy = W * 0.5, W * 0.56
    hr = W * 0.30
    d.pieslice([cx - hr, cy - hr, cx + hr, cy + hr], 180, 360, fill=green)
    # antennas
    lw = int(W * 0.035)
    d.line([(cx - hr * 0.55, cy - hr * 0.80), (cx - hr * 0.85, cy - hr * 1.22)], fill=green, width=lw)
    d.line([(cx + hr * 0.55, cy - hr * 0.80), (cx + hr * 0.85, cy - hr * 1.22)], fill=green, width=lw)
    for sx in (-1, 1):
        ex, ey = cx + sx * hr * 0.85, cy - hr * 1.22
        d.ellipse([ex - lw * 0.5, ey - lw * 0.5, ex + lw * 0.5, ey + lw * 0.5], fill=green)
    # eyes
    er = W * 0.032
    for sx in (-1, 1):
        ex, ey = cx + sx * hr * 0.42, cy - hr * 0.45
        d.ellipse([ex - er, ey - er, ex + er, ey + er], fill=(16, 18, 24, 255))
    # transfer arrows below the head
    ay = W * 0.70
    aw = W * 0.10
    th = int(W * 0.04)
    # up arrow (left)
    lx = cx - W * 0.13
    d.line([(lx, ay + W * 0.14), (lx, ay)], fill=(230, 233, 239, 255), width=th)
    d.polygon([(lx - aw * 0.75, ay + aw * 0.55), (lx, ay - aw * 0.25), (lx + aw * 0.75, ay + aw * 0.55)], fill=(230, 233, 239, 255))
    # down arrow (right)
    rx = cx + W * 0.13
    d.line([(rx, ay), (rx, ay + W * 0.14)], fill=(230, 233, 239, 255), width=th)
    d.polygon([(rx - aw * 0.75, ay + W * 0.14 - aw * 0.55), (rx, ay + W * 0.14 + aw * 0.25), (rx + aw * 0.75, ay + W * 0.14 - aw * 0.55)], fill=(230, 233, 239, 255))
    return img.resize((size, size), Image.LANCZOS)

here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets")
big = draw(256)
big.save(os.path.join(here, "adbuddy.png"))
draw(64).save(os.path.join(here, "adbuddy-64.png"))
big.save(os.path.join(here, "adbuddy.ico"), sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print("icons written")
