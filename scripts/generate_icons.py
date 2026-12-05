"""Generates anti-aliased multi-resolution PNG and ICO assets from geometric primitives."""

import math
import os
import struct
import zlib


def clamp01(v: float) -> float:
    return 0.0 if v < 0.0 else (1.0 if v > 1.0 else v)


def blend(bg: tuple[float, float, float, float], fg: tuple[float, float, float, float]) -> tuple[float, float, float, float]:
    fa = fg[3]
    if fa <= 0.0:
        return bg
    if fa >= 1.0:
        return fg
    ba = bg[3]
    out_a = fa + ba * (1.0 - fa)
    if out_a <= 1e-6:
        return (0.0, 0.0, 0.0, 0.0)
    r = (fg[0] * fa + bg[0] * ba * (1.0 - fa)) / out_a
    g = (fg[1] * fa + bg[1] * ba * (1.0 - fa)) / out_a
    b = (fg[2] * fa + bg[2] * ba * (1.0 - fa)) / out_a
    return (r, g, b, out_a)


def dist_segment(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    vx, vy = bx - ax, by - ay
    wx, wy = px - ax, py - ay
    len_sq = vx * vx + vy * vy
    t = 0.0 if len_sq < 1e-9 else clamp01((wx * vx + wy * vy) / len_sq)
    dx, dy = px - (ax + t * vx), py - (ay + t * vy)
    return math.hypot(dx, dy)


def dist_rounded_rect(px: float, py: float, cx: float, cy: float, hw: float, hh: float, r: float) -> float:
    qx = abs(px - cx) - (hw - r)
    qy = abs(py - cy) - (hh - r)
    outside = math.hypot(max(qx, 0.0), max(qy, 0.0))
    inside = min(max(qx, qy), 0.0)
    return outside + inside - r


def dist_arc(px: float, py: float, cx: float, cy: float, radius: float, a0: float, a1: float) -> float:
    """Distance to circular arc from angle a0 to a1 in radians (standard atan2 space)."""
    dx, dy = px - cx, py - cy
    ang = math.atan2(dy, dx)
    # Normalize angle relative to midpoint of [a0, a1]
    mid = 0.5 * (a0 + a1)
    half = 0.5 * abs(a1 - a0)
    diff = math.atan2(math.sin(ang - mid), math.cos(ang - mid))
    if abs(diff) <= half:
        return abs(math.hypot(dx, dy) - radius)
    x0, y0 = cx + radius * math.cos(a0), cy + radius * math.sin(a0)
    x1, y1 = cx + radius * math.cos(a1), cy + radius * math.sin(a1)
    return min(math.hypot(px - x0, py - y0), math.hypot(px - x1, py - y1))


def point_in_triangle(px: float, py: float, p0: tuple[float, float], p1: tuple[float, float], p2: tuple[float, float]) -> float:
    edges = [(p0, p1), (p1, p2), (p2, p0)]
    min_d = 1e9
    signs = []
    for (ax, ay), (bx, by) in edges:
        min_d = min(min_d, dist_segment(px, py, ax, ay, bx, by))
        signs.append((bx - ax) * (py - ay) - (by - ay) * (px - ax))
    inside = all(s >= 0 for s in signs) or all(s <= 0 for s in signs)
    return -min_d if inside else min_d


def render_rgba(size: int, variant: str = "normal") -> bytes:
    """Render icon in normalized 0..256 coordinate space using 2x2 supersampling."""
    coral = (0xE0 / 255.0, 0x43 / 255.0, 0x2D / 255.0, 1.0)
    slate = (0x26 / 255.0, 0x35 / 255.0, 0x44 / 255.0, 1.0)
    border_col = (0x18 / 255.0, 0x22 / 255.0, 0x2C / 255.0, 1.0)
    white = (0xF4 / 255.0, 0xF7 / 255.0, 0xFA / 255.0, 1.0)

    if variant == "warning":
        accent = (0xF5 / 255.0, 0xA6 / 255.0, 0x23 / 255.0, 1.0)
        badge_dot = accent
    elif variant == "paused":
        coral = (0x6B / 255.0, 0x77 / 255.0, 0x85 / 255.0, 1.0)
        accent = (0x9B / 255.0, 0xA8 / 255.0, 0xB4 / 255.0, 1.0)
        badge_dot = (0x9B / 255.0, 0xA8 / 255.0, 0xB4 / 255.0, 1.0)
    else:
        accent = (0x38 / 255.0, 0xD3 / 255.0, 0x99 / 255.0, 1.0)
        badge_dot = None

    aa_px = 256.0 / max(size, 1) * 1.1
    out = bytearray(size * size * 4)

    for py_i in range(size):
        for px_i in range(size):
            r_acc = g_acc = b_acc = a_acc = 0.0
            for sy in (0.25, 0.75):
                for sx in (0.25, 0.75):
                    x = (px_i + sx) * (256.0 / size)
                    y = (py_i + sy) * (256.0 / size)

                    col = (0.0, 0.0, 0.0, 0.0)
                    d_circle = math.hypot(x - 128.0, y - 128.0) - 118.0
                    bg_alpha = clamp01(0.5 - d_circle / aa_px)
                    if bg_alpha > 0.0:
                        base = coral if y < 128.0 else slate
                        if abs(y - 128.0) < 3.0:
                            base = blend(base, (0.09, 0.13, 0.17, 0.55))
                        ring_d = abs(math.hypot(x - 128.0, y - 128.0) - 115.0) - 3.0
                        ring_a = clamp01(0.5 - ring_d / aa_px)
                        base = blend(base, (border_col[0], border_col[1], border_col[2], ring_a))
                        col = (base[0], base[1], base[2], bg_alpha)

                    # Headphone band: top semicircle center (128, 132), radius 64, thickness 20
                    d_band = dist_arc(x, y, 128.0, 132.0, 64.0, math.pi, 2.0 * math.pi) - 10.5
                    band_a = clamp01(0.5 - d_band / aa_px)
                    if band_a > 0.0:
                        col = blend(col, (white[0], white[1], white[2], band_a))

                    # Left and right earcups
                    d_left = dist_rounded_rect(x, y, 62.0, 153.0, 16.0, 29.0, 13.0)
                    d_right = dist_rounded_rect(x, y, 194.0, 153.0, 16.0, 29.0, 13.0)
                    cup_a = clamp01(0.5 - min(d_left, d_right) / aa_px)
                    if cup_a > 0.0:
                        col = blend(col, (white[0], white[1], white[2], cup_a))

                    # Top accent sync arc + arrow head
                    d_arc1 = dist_arc(x, y, 128.0, 160.0, 28.0, math.radians(-165), math.radians(-42)) - 7.0
                    d_tri1 = point_in_triangle(x, y, (158.0, 124.0), (156.0, 148.0), (136.0, 140.0))
                    a1 = clamp01(0.5 - min(d_arc1, d_tri1) / aa_px)
                    if a1 > 0.0:
                        col = blend(col, (accent[0], accent[1], accent[2], a1))

                    # Bottom white sync arc + arrow head
                    d_arc2 = dist_arc(x, y, 128.0, 160.0, 28.0, math.radians(15), math.radians(138)) - 7.0
                    d_tri2 = point_in_triangle(x, y, (98.0, 196.0), (100.0, 172.0), (120.0, 180.0))
                    a2 = clamp01(0.5 - min(d_arc2, d_tri2) / aa_px)
                    if a2 > 0.0:
                        col = blend(col, (white[0], white[1], white[2], a2))

                    # Status dot for warning/paused tray icon variants
                    if badge_dot is not None:
                        d_dot = math.hypot(x - 208.0, y - 208.0) - 34.0
                        dot_border = clamp01(0.5 - (d_dot - 6.0) / aa_px)
                        if dot_border > 0.0:
                            col = blend(col, (border_col[0], border_col[1], border_col[2], dot_border))
                        dot_a = clamp01(0.5 - d_dot / aa_px)
                        if dot_a > 0.0:
                            col = blend(col, (badge_dot[0], badge_dot[1], badge_dot[2], dot_a))

                    r_acc += col[0] * col[3]
                    g_acc += col[1] * col[3]
                    b_acc += col[2] * col[3]
                    a_acc += col[3]

            r_avg = r_acc / 4.0
            g_avg = g_acc / 4.0
            b_avg = b_acc / 4.0
            a_avg = a_acc / 4.0
            if a_avg > 1e-6:
                r_out = int(round(clamp01(r_avg / a_avg) * 255.0))
                g_out = int(round(clamp01(g_avg / a_avg) * 255.0))
                b_out = int(round(clamp01(b_avg / a_avg) * 255.0))
            else:
                r_out = g_out = b_out = 0
            a_out = int(round(clamp01(a_avg) * 255.0))
            idx = (py_i * size + px_i) * 4
            out[idx] = r_out
            out[idx + 1] = g_out
            out[idx + 2] = b_out
            out[idx + 3] = a_out

    return bytes(out)


def encode_png(size: int, rgba: bytes) -> bytes:
    raw = bytearray()
    stride = size * 4
    for y in range(size):
        raw.append(0)
        raw.extend(rgba[y * stride : (y + 1) * stride])

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def encode_ico(entries: list[tuple[int, bytes]]) -> bytes:
    """Writes PNG-compressed multi-resolution ICO file (Windows Vista+ native format)."""
    header = struct.pack("<HHH", 0, 1, len(entries))
    offset = 6 + 16 * len(entries)
    dir_bytes = bytearray()
    payloads = bytearray()
    for sz, png_data in entries:
        dim = 0 if sz >= 256 else sz
        dir_bytes.extend(struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(png_data), offset))
        payloads.extend(png_data)
        offset += len(png_data)
    return header + bytes(dir_bytes) + bytes(payloads)


def main() -> None:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    media = os.path.join(root, "media")
    os.makedirs(media, exist_ok=True)

    sizes = [16, 24, 32, 48, 256]
    for variant, filename in [
        ("normal", "icon.ico"),
        ("warning", "icon_warning.ico"),
        ("paused", "icon_paused.ico"),
    ]:
        ico_entries = []
        for sz in sizes:
            rgba = render_rgba(sz, variant=variant)
            png = encode_png(sz, rgba)
            ico_entries.append((sz, png))
            if variant == "normal" and sz == 256:
                with open(os.path.join(media, "icon.png"), "wb") as f:
                    f.write(png)
        with open(os.path.join(media, filename), "wb") as f:
            f.write(encode_ico(ico_entries))
    print("Generated PNG and multi-resolution ICO icons in media/")


if __name__ == "__main__":
    main()
