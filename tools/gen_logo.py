#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the OpenRRC "Orbital Link" logo files in docs/logo from their geometry.

The symbol is a ring (two concentric circles) with two parallel-sided cuts: each cut has two straight faces w apart, so the gap has
the same width at the inner and outer edge. Angles run clockwise from three o'clock (SVG y points down). The segment between the
cuts at 272 and 348 degrees is Industrial Orange; the rest of the ring takes the foreground colour. The name is Inter SemiBold
(SIL Open Font License 1.1) as outlines, read from docs/logo/wordmark-outlines.json: "Open" in the foreground colour and, in the
two-tone treatment, "RRC" in the accent.

    python3 -I tools/gen_logo.py           writes docs/logo/*.svg and docs/logo/favicon.ico
    python3 -I tools/gen_logo.py --check   exits 1 unless the files on disk are what this script writes

The output depends only on this script and the JSON file (no time stamps; the PNG inside the ICO is written here, not by a
library), so the files are reproducible.
"""
import json
import math
import os
import re
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOGO = os.path.join(ROOT, "docs", "logo")

ACCENT = "#C65322"       # Industrial Orange: the logo accent in both themes
FG_LIGHT = "#202020"     # ring and name on light grounds
FG_DARK = "#F7F8F8"      # ring and name on dark grounds
SURFACE_DARK = "#18191B"

CUTS = (272.0, 348.0)

# Geometry per drawing: centre, outer and inner radius, cut width (all in the drawing's own units).
MASTER = dict(cx=32, cy=32, R=28, r=21, w=4.5)                         # symbol, 64 x 64
LOCK = dict(cx=27, cy=32, R=23, r=23 * 21 / 28, w=4.5 * 23 / 28)       # primary lockup, 238 x 64
SMALL = dict(cx=13, cy=13, R=10, r=7.2, w=1.8)                         # 110 x 26 lockup, drawn for that size
FAVICON = dict(cx=8, cy=8, R=6.6, r=4.1, w=1.6)                        # 16 x 16, on a dark rounded tile

LOCK_W, LOCK_TX, LOCK_BASE = 238, 62, 45.69
SMALL_W, SMALL_H, SMALL_TX, SMALL_BASE = 110, 26, 28.5, 19


def num(v, places):
    s = ("%.*f" % (places, v)).rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


def cut_segment(g, a, b, places=4):
    """Path of the ring segment from the cut centred on angle a clockwise to the cut centred on angle b."""
    cx, cy, R, r, h = g["cx"], g["cy"], g["R"], g["r"], g["w"] / 2

    def point(rho, th, side):
        u = (math.cos(math.radians(th)), math.sin(math.radians(th)))
        n = (-u[1], u[0])
        t = math.sqrt(rho * rho - h * h)
        return (cx + side * h * n[0] + t * u[0], cy + side * h * n[1] + t * u[1])

    def span(p, q):
        ang = lambda z: math.degrees(math.atan2(z[1] - cy, z[0] - cx))
        return (ang(q) - ang(p)) % 360

    o0, o1, i1, i0 = point(R, a, 1), point(R, b, -1), point(r, b, -1), point(r, a, 1)
    f = lambda v: num(v, places)
    large_o = 1 if span(o0, o1) > 180 else 0
    large_i = 1 if span(i0, i1) > 180 else 0
    return ("M%s %sA%s %s 0 %d 1 %s %sL%s %sA%s %s 0 %d 0 %s %sZ"
            % (f(o0[0]), f(o0[1]), f(R), f(R), large_o, f(o1[0]), f(o1[1]), f(i1[0]), f(i1[1]),
               f(r), f(r), large_i, f(i0[0]), f(i0[1])))


def ring_paths(g, places=4):
    return cut_segment(g, CUTS[1], CUTS[0] + 360, places), cut_segment(g, CUTS[0], CUTS[1], places)


def shift_path(d, dx, dy, places):
    """Absolute outline path moved by (dx, dy), numbers rounded. The outlines use only M, L, H, V, Q and Z, all absolute."""
    out, cmd, idx = [], "", 0
    for tok in re.findall(r"[MLHVQZ]|-?\d*\.?\d+", d):
        if tok.isalpha():
            cmd, idx = tok, 0
            out.append(tok)
            continue
        v = float(tok)
        if cmd == "H":
            v += dx
        elif cmd == "V":
            v += dy
        else:
            v += dx if idx % 2 == 0 else dy
        idx += 1
        out.append(num(v, places))
    text = ""
    for tok in out:
        if tok.isalpha():
            text += tok
        elif text and not text[-1].isalpha():
            text += ("" if tok.startswith("-") else " ") + tok
        else:
            text += tok
    return text


def svg(view_w, view_h, body, label, style=""):
    """label None: no title (the web UI names the image with its alt text)."""
    named = ' role="img" aria-label="%s"><title>%s</title>' % (label, label) if label else ">"
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %s %s" width="%s" height="%s"%s%s%s</svg>\n'
            % (num(view_w, 2), num(view_h, 2), num(view_w, 2), num(view_h, 2), named, style, body))


def lockup(font, fg, accent, two_tone):
    ring, seg = ring_paths(LOCK)
    body = '<path fill="%s" d="%s"/><path fill="%s" d="%s"/>' % (fg, ring, accent, seg)
    opn = shift_path(font["open"], LOCK_TX, LOCK_BASE, 2)
    rrc = shift_path(font["rrc"], LOCK_TX, LOCK_BASE, 2)
    if two_tone:
        body += '<path fill="%s" d="%s"/><path fill="%s" d="%s"/>' % (fg, opn, accent, rrc)
    else:
        body += '<path fill="%s" d="%s"/>' % (fg, opn + rrc)
    return svg(LOCK_W, 64, body, "OpenRRC")


def symbol(fg, accent):
    ring, seg = ring_paths(MASTER)
    return svg(64, 64, '<path fill="%s" d="%s"/><path fill="%s" d="%s"/>' % (fg, ring, accent, seg), "OpenRRC")


def web_lockup(font):
    """The 110 x 26 two-tone lockup the web UI serves as /openrrc.svg. The neutral paths follow the browser's colour scheme; the
    orange is the same in both. Coordinates are rounded to 0.1 unit (0.1 px at the drawn size): small, and gzip packs it well."""
    ring, seg = ring_paths(SMALL, 2)
    opn = shift_path(font["open"], SMALL_TX, SMALL_BASE, 1)
    rrc = shift_path(font["rrc"], SMALL_TX, SMALL_BASE, 1)
    style = "<style>.i{fill:%s}@media(prefers-color-scheme:dark){.i{fill:%s}}</style>" % (FG_LIGHT.lower(), FG_DARK.lower())
    body = ('<path class="i" d="%s%s"/><path fill="%s" d="%s%s"/>' % (ring, opn, ACCENT.lower(), seg, rrc))
    return svg(SMALL_W, SMALL_H, body, None, style=style)


# ---- favicon --------------------------------------------------------------------------------------------------------------------

def rgb(hex_colour):
    return tuple(int(hex_colour[i:i + 2], 16) for i in (1, 3, 5))


def favicon_region(x, y):
    """0 outside the tile, 1 tile, 2 ring, 3 orange segment, at a point of the 16 x 16 canvas."""
    tile_r = 3.0
    qx, qy = min(max(x, tile_r), 16 - tile_r), min(max(y, tile_r), 16 - tile_r)
    if (x - qx) ** 2 + (y - qy) ** 2 > tile_r * tile_r:
        return 0
    g = FAVICON
    dx, dy = x - g["cx"], y - g["cy"]
    rho = math.hypot(dx, dy)
    if not g["r"] <= rho <= g["R"]:
        return 1
    for a in CUTS:
        u = (math.cos(math.radians(a)), math.sin(math.radians(a)))
        if dx * u[0] + dy * u[1] > 0 and abs(-dx * u[1] + dy * u[0]) < g["w"] / 2:
            return 1
    th = math.degrees(math.atan2(dy, dx)) % 360
    return 3 if CUTS[0] < th < CUTS[1] else 2


def favicon_pixels(samples=12, steps=6):
    """RGBA pixels. Each pixel mixes the exact region colours by their coverage, rounded to 1/steps: the palette stays short and
    every flat area keeps its exact colour."""
    colours = {1: rgb(SURFACE_DARK), 2: rgb(FG_DARK), 3: rgb(ACCENT)}
    pixels = []
    for py in range(16):
        for px in range(16):
            count = [0, 0, 0, 0]
            for sy in range(samples):
                for sx in range(samples):
                    count[favicon_region(px + (sx + 0.5) / samples, py + (sy + 0.5) / samples)] += 1
            share = [round(c * steps / samples ** 2) for c in count]
            covered = sum(share[1:])
            if covered == 0:
                pixels.append((0, 0, 0, 0))
                continue
            mix = tuple(round(sum(colours[k][i] * share[k] for k in (1, 2, 3)) / covered) for i in range(3))
            pixels.append(mix + (round(255 * covered / steps),))
    return pixels


def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def favicon_ico():
    pixels = favicon_pixels()
    palette = sorted(set(pixels), key=lambda p: (p[3] == 255, p))   # entries with alpha first: tRNS stays short
    if len(palette) > 256:
        raise SystemExit("gen_logo: favicon needs %d colours" % len(palette))
    depth = 4 if len(palette) <= 16 else 8
    index = {p: i for i, p in enumerate(palette)}
    raw = b""
    for y in range(16):
        row = [index[p] for p in pixels[y * 16:(y + 1) * 16]]
        if depth == 4:
            raw += b"\x00" + bytes((row[i] << 4) | row[i + 1] for i in range(0, 16, 2))
        else:
            raw += b"\x00" + bytes(row)
    alpha = bytes(p[3] for p in palette)
    alpha = alpha[:max((i + 1 for i, a in enumerate(alpha) if a != 255), default=0)]
    png = (b"\x89PNG\r\n\x1a\n"
           + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, depth, 3, 0, 0, 0))
           + png_chunk(b"PLTE", b"".join(bytes(p[:3]) for p in palette))
           + (png_chunk(b"tRNS", alpha) if alpha else b"")
           + png_chunk(b"IDAT", zlib.compress(raw, 9))
           + png_chunk(b"IEND", b""))
    # ICONDIR (1 image) and one ICONDIRENTRY: 16 x 16, no palette count, 1 plane, 32 bpp, PNG size and offset.
    return struct.pack("<HHH", 0, 1, 1) + struct.pack("<BBBBHHII", 16, 16, 0, 0, 1, 32, len(png), 22) + png


# ---- output ---------------------------------------------------------------------------------------------------------------------

def build():
    with open(os.path.join(LOGO, "wordmark-outlines.json"), encoding="utf-8") as f:
        font = json.load(f)
    main = font["main"]
    files = {
        "openrrc-logo-light.svg": lockup(main, FG_LIGHT, ACCENT, True),
        "openrrc-logo-dark.svg": lockup(main, FG_DARK, ACCENT, True),
        "openrrc-logo-mono.svg": lockup(main, FG_LIGHT, FG_LIGHT, False),
        "openrrc-logo-mono-dark.svg": lockup(main, FG_DARK, FG_DARK, False),
        "openrrc-symbol-light.svg": symbol(FG_LIGHT, ACCENT),
        "openrrc-symbol-dark.svg": symbol(FG_DARK, ACCENT),
        "openrrc-logo-web.svg": web_lockup(font["small"]),
    }
    out = {name: text.encode("ascii") for name, text in files.items()}
    out["favicon.ico"] = favicon_ico()
    return out


def main():
    files = build()
    if "--check" in sys.argv[1:]:
        bad = []
        for name, data in files.items():
            path = os.path.join(LOGO, name)
            try:
                with open(path, "rb") as f:
                    same = f.read() == data
            except OSError:
                same = False
            if not same:
                bad.append(name)
        for name in bad:
            print("gen_logo: docs/logo/%s is not what tools/gen_logo.py writes" % name, file=sys.stderr)
        return 1 if bad else 0
    for name, data in files.items():
        with open(os.path.join(LOGO, name), "wb") as f:
            f.write(data)
        print("docs/logo/%s: %d bytes" % (name, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
