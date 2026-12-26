#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 KnobCore contributors
# SPDX-License-Identifier: Apache-2.0
"""App-Symbol aus einem SVG in ein Bild für LVGL umrechnen (C-Datei, RGB565A8, 140 × 140, rund).

  python3 knobcore/tools/icon.py symbol.svg app_icon_name ziel.c

Zeichnet das SVG viermal so groß (macOS: qlmanage), mittelt herunter, rundet mit Fehlerverteilung auf 565-Farben
(sonst Stufen im Verlauf) und rechnet den runden Rand selbst: Außerhalb des Kreises ist das Bild durchsichtig.
"""
import math, os, struct, subprocess, sys, tempfile, zlib

N, F = 140, 4


def read_png(path):
    d = open(path, "rb").read()
    pos, idat = 8, b""
    while pos < len(d):
        n, kind = struct.unpack(">I4s", d[pos:pos + 8])
        body = d[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    if ctype not in (2, 6) or depth not in (8, 16):
        sys.exit(f"PNG-Format nicht unterstützt (Typ {ctype}, {depth} Bit)")
    b = depth // 8
    bpp = (4 if ctype == 6 else 3) * b
    raw, st, prev, rows = zlib.decompress(idat), w * bpp, bytearray(w * bpp), []
    for y in range(h):
        f, line = raw[y * (st + 1)], bytearray(raw[y * (st + 1) + 1:(y + 1) * (st + 1)])
        for i in range(st):
            a = line[i - bpp] if i >= bpp else 0
            u, c = prev[i], prev[i - bpp] if i >= bpp else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + u) & 255
            elif f == 3: line[i] = (line[i] + (a + u) // 2) & 255
            elif f == 4:
                p = a + u - c
                q = min((abs(p - a), 0, a), (abs(p - u), 1, u), (abs(p - c), 2, c))[2]
                line[i] = (line[i] + q) & 255
        rows.append([(line[x * bpp], line[x * bpp + b], line[x * bpp + 2 * b]) for x in range(w)])
        prev = line
    return rows


def main():
    svg, name, out = sys.argv[1:4]
    with tempfile.TemporaryDirectory() as t:
        subprocess.run(["qlmanage", "-t", "-s", str(N * F), "-o", t, svg], check=True, capture_output=True)
        px = read_png(os.path.join(t, os.path.basename(svg) + ".png"))
    if len(px) != N * F or len(px[0]) != N * F:
        sys.exit("Das SVG muss quadratisch sein")
    r, col, alpha = N / 2, [], []
    err = [[[0.0] * 3 for _ in range(N + 2)] for _ in range(N + 1)]
    for y in range(N):
        for x in range(N):
            s, k = [0, 0, 0], 0
            for j in range(F):
                for i in range(F):
                    dx, dy = x + (i + .5) / F - r, y + (j + .5) / F - r
                    if dx * dx + dy * dy <= (r - .4) ** 2: # der Rand des SVG mischt schon mit dem Untergrund
                        q = px[y * F + j][x * F + i]
                        s = [s[n] + q[n] for n in range(3)]
                        k += 1
            v = [0, 0, 0]
            for n, step in enumerate((31, 63, 31)):
                want = (s[n] / k if k else 0) * step / 255 + (err[y][x + 1][n] if k else 0)
                v[n] = max(0, min(step, int(want + .5)))
                e = max(-1, min(1, want - v[n]))
                for ox, oy, w in ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1)):
                    err[y + oy][x + 1 + ox][n] += e * w / 16
            col += struct.pack("<H", v[0] << 11 | v[1] << 5 | v[2])
            alpha.append(round(k * 255 / (F * F)))
    data = bytes(col) + bytes(alpha)
    with open(out, "w") as f:
        f.write(f"/* SPDX-FileCopyrightText: 2026 SoKnob contributors\n * SPDX-License-Identifier: Apache-2.0\n */\n"
                f"/** App-Symbol, erzeugt mit knobcore/tools/icon.py (KnobCore) aus {os.path.basename(svg)}; nicht von Hand ändern. */\n"
                f'#include "lvgl.h"\n\nstatic const uint8_t DATA[] = {{\n')
        for i in range(0, len(data), 32):
            f.write("    " + ",".join(map(str, data[i:i + 32])) + ",\n")
        f.write(f"}};\n\nconst lv_image_dsc_t {name} = {{\n    .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8, .w = {N}, .h = {N}, .stride = {2 * N}}},\n"
                f"    .data_size = sizeof DATA,\n    .data = DATA,\n}};\n")


main()
