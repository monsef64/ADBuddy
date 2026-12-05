#!/usr/bin/env python3
"""Sanity-check a screenshot taken by `adbuddy --screenshot` on a real display.

Usage: check_screenshot.py FILE.png WIDTH HEIGHT light|dark

Fails unless the image has the expected size, the background matches the
theme (light or dark), and enough distinct colours are present to show that
the UI (text, icons, panels) was actually drawn. Standard library only.
"""
import struct
import sys
import zlib


def read_png(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit(f"{path}: not a PNG")
    pos, idat, hdr = 8, b"", None
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            hdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    w, h, depth, ctype = hdr[0], hdr[1], hdr[2], hdr[3]
    if depth != 8 or ctype not in (2, 6):
        raise SystemExit(f"{path}: unsupported PNG (depth {depth}, colour type {ctype})")
    bpp = 4 if ctype == 6 else 3
    raw, stride = zlib.decompress(idat), w * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(h):
        f, line = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return w, h, bpp, rows


def main():
    path, ew, eh, theme = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
    w, h, bpp, rows = read_png(path)
    if (w, h) != (ew, eh):
        raise SystemExit(f"{path}: size {w}x{h}, expected {ew}x{eh}")
    colours, lum = set(), []
    for y in range(0, h, 2):
        row = rows[y]
        for x in range(0, w, 2):
            r, g, b = row[x * bpp], row[x * bpp + 1], row[x * bpp + 2]
            colours.add((r, g, b))
            lum.append(0.299 * r + 0.587 * g + 0.114 * b)
    lum.sort()
    median = lum[len(lum) // 2]
    print(f"{path}: {w}x{h}, {len(colours)} colours, median luminance {median:.0f}")
    if len(colours) < 50:
        raise SystemExit(f"{path}: only {len(colours)} colours - the UI was not drawn")
    if theme == "light" and median < 160:
        raise SystemExit(f"{path}: expected a light background")
    if theme == "dark" and median > 100:
        raise SystemExit(f"{path}: expected a dark background")


if __name__ == "__main__":
    main()
