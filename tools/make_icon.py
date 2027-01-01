# -*- coding: utf-8 -*-
"""Generate resources/macabea.ico (multi-size, PNG-compressed entries) and
resources/macabea.png. Pure Python, no third-party packages.

The mark: a five-pointed star (A Hora da Estrela) above two lines of text and
an insertion caret (the typist / the editor).
"""
import math
import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUTDIR = os.path.join(ROOT, "resources")
os.makedirs(OUTDIR, exist_ok=True)

BASE = 512


def lerp(a, b, t):
    return a + (b - a) * t


def smooth(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


def sd_round_rect(px, py, cx, cy, hw, hh, r):
    qx = abs(px - cx) - (hw - r)
    qy = abs(py - cy) - (hh - r)
    ax = max(qx, 0.0)
    ay = max(qy, 0.0)
    return math.hypot(ax, ay) + min(max(qx, qy), 0.0) - r


def sd_round_box(px, py, x, y, w, h, r):
    return sd_round_rect(px, py, x + w / 2.0, y + h / 2.0, w / 2.0, h / 2.0,
                         min(r, w / 2.0, h / 2.0))


# ---- star ---------------------------------------------------------------
STAR_CX, STAR_CY = 256.0, 202.0
STAR_OUTER, STAR_INNER = 142.0, 60.0


def star_points(cx, cy, ro, ri, rot=-math.pi / 2.0):
    pts = []
    for i in range(10):
        r = ro if i % 2 == 0 else ri
        a = rot + i * math.pi / 5.0
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


STAR = star_points(STAR_CX, STAR_CY, STAR_OUTER, STAR_INNER)
STAR_SHADOW = star_points(STAR_CX, STAR_CY + 13.0, STAR_OUTER, STAR_INNER)


def in_poly(px, py, poly):
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if ((yi > py) != (yj > py)) and \
           (px < (xj - xi) * (py - yi) / (yj - yi) + xi):
            inside = not inside
        j = i
    return inside


def poly_mask(px, py, poly, blur=1.2):
    # 5-tap cross for an anti-aliased edge.
    pts = [(0.0, 0.0), (blur, 0.0), (-blur, 0.0), (0.0, blur), (0.0, -blur)]
    cnt = 0
    for ox, oy in pts:
        if in_poly(px + ox, py + oy, poly):
            cnt += 1
    return cnt / 5.0


def blend(dst, rgb, a):
    if a <= 0.0:
        return dst
    a = min(1.0, a)
    return (lerp(dst[0], rgb[0], a), lerp(dst[1], rgb[1], a), lerp(dst[2], rgb[2], a))


def sample(px, py):
    """Return (R, G, B, A) in 0..255 at supersampled position."""
    d = sd_round_rect(px, py, 256.0, 256.0, 238.0, 238.0, 94.0)
    bg_alpha = 1.0 - smooth(-1.0, 1.0, d)
    if bg_alpha <= 0.0:
        return (0, 0, 0, 0)

    tx, ty = px / BASE, py / BASE
    # Deep indigo to plum gradient.
    c1 = (0x18, 0x25, 0x5E)
    c2 = (0x6C, 0x2C, 0x60)
    g = max(0.0, min(1.0, ty * 0.72 + tx * 0.28))
    col = (lerp(c1[0], c2[0], g), lerp(c1[1], c2[1], g), lerp(c1[2], c2[2], g))
    # Soft highlight top-left.
    hl = max(0.0, 1.0 - math.hypot(tx - 0.26, ty - 0.15) / 0.58)
    col = blend(col, (255.0, 255.0, 255.0), hl * hl * 0.15)
    # Warm glow behind the star.
    glow = max(0.0, 1.0 - math.hypot(px - STAR_CX, py - (STAR_CY + 8.0)) / 205.0)
    col = blend(col, (255.0, 210.0, 128.0), glow * glow * 0.20)

    # Star drop shadow.
    sm = poly_mask(px, py, STAR_SHADOW, 2.0)
    if sm > 0.0:
        col = blend(col, (10.0, 12.0, 32.0), sm * 0.34)
    # Star, white at the top shading to warm gold at the bottom.
    st = poly_mask(px, py, STAR)
    if st > 0.0:
        ty_star = max(0.0, min(1.0, (py - (STAR_CY - STAR_OUTER)) / (2.0 * STAR_OUTER)))
        star_col = (lerp(255.0, 255.0, ty_star), lerp(254.0, 231.0, ty_star), lerp(250.0, 165.0, ty_star))
        # faint inner highlight
        star_col = blend(star_col, (255.0, 255.0, 255.0),
                         max(0.0, 1.0 - math.hypot(px - (STAR_CX - 22.0), py - (STAR_CY - 38.0)) / 100.0) * 0.28)
        col = blend(col, star_col, st)

    # Text lines (document body) and a gold insertion caret.
    d1 = sd_round_box(px, py, 148.0, 374.0, 216.0, 21.0, 10.5)
    m1 = 1.0 - smooth(-0.7, 0.7, d1)
    if m1 > 0.0:
        col = blend(col, (247.0, 248.0, 255.0), m1 * 0.90)
    d2 = sd_round_box(px, py, 148.0, 412.0, 148.0, 21.0, 10.5)
    m2 = 1.0 - smooth(-0.7, 0.7, d2)
    if m2 > 0.0:
        col = blend(col, (247.0, 248.0, 255.0), m2 * 0.90)
    dc = sd_round_box(px, py, 316.0, 400.0, 15.0, 43.0, 5.0)
    mc = 1.0 - smooth(-0.7, 0.7, dc)
    if mc > 0.0:
        col = blend(col, (255.0, 200.0, 86.0), mc)

    return (int(round(col[0])), int(round(col[1])), int(round(col[2])),
            int(round(bg_alpha * 255.0)))


def downsample(rgba, src, dst):
    out = [0.0] * (dst * dst * 4)
    scale = src / dst
    for y in range(dst):
        y0 = int(y * scale)
        y1 = int((y + 1) * scale)
        for x in range(dst):
            x0 = int(x * scale)
            x1 = int((x + 1) * scale)
            ar = ag = ab = aa = 0.0
            n = 0
            for yy in range(y0, y1):
                base = yy * src
                for xx in range(x0, x1):
                    i = (base + xx) * 4
                    a = rgba[i + 3] / 255.0
                    ar += rgba[i] * a
                    ag += rgba[i + 1] * a
                    ab += rgba[i + 2] * a
                    aa += a
                    n += 1
            if n == 0:
                n = 1
            a = aa / n
            idx = (y * dst + x) * 4
            if a > 0.0001:
                out[idx] = ar / n / a
                out[idx + 1] = ag / n / a
                out[idx + 2] = ab / n / a
            out[idx + 3] = a * 255.0
    return out


def png_bytes(w, h, rgba_float):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            i = (y * w + x) * 4
            raw.extend((
                max(0, min(255, int(round(rgba_float[i])))),
                max(0, min(255, int(round(rgba_float[i + 1])))),
                max(0, min(255, int(round(rgba_float[i + 2])))),
                max(0, min(255, int(round(rgba_float[i + 3])))),
            ))

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        c += struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        return c

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def render_base():
    buf = [0] * (BASE * BASE * 4)
    for y in range(BASE):
        for x in range(BASE):
            r, g, b, a = sample(x + 0.5, y + 0.5)
            i = (y * BASE + x) * 4
            buf[i] = r
            buf[i + 1] = g
            buf[i + 2] = b
            buf[i + 3] = a
    return buf


def main():
    base = render_base()
    sizes = [16, 24, 32, 48, 64, 128, 256]
    entries = []
    png256 = None
    for s in sizes:
        img = [float(v) for v in base] if s == BASE else downsample(base, BASE, s)
        data = png_bytes(s, s, img)
        entries.append((s, data))
        if s == 256:
            png256 = data
    ico = struct.pack("<HHH", 0, 1, len(entries))
    offset = 6 + 16 * len(entries)
    data = bytearray()
    for s, png in entries:
        w = 0 if s >= 256 else s
        h = 0 if s >= 256 else s
        ico += struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(png), offset + len(data))
        data += png
    out_ico = os.path.join(OUTDIR, "macabea.ico")
    with open(out_ico, "wb") as fh:
        fh.write(ico + bytes(data))
    out_png = os.path.join(OUTDIR, "macabea.png")
    with open(out_png, "wb") as fh:
        fh.write(png256)
    print("wrote", out_ico, len(ico) + len(data), "bytes")
    print("wrote", out_png, len(png256), "bytes")


if __name__ == "__main__":
    main()
