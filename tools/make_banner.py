#!/usr/bin/env python3
"""
Generates Portal 3DS's authentic 3D animated 3DS HOME Menu banner (dist/engine/banner.cgfx)
and crisp 48x48 icon (dist/engine/icon.png) using pure Python (no Pillow required).

- Starts from dist/tools/bannertool.exe's embedded Nintendo-SDK-originated CGFX template
  so SHDR, MTOB, CMDL, SOBJ, TXOB and PICA200 states are 100% 3DS HOME Menu authentic.
- Replaces the 256x128 RGBA4444 Morton-tiled atlas with:
    * Top-left  (0..127,   0..127): Weighted Companion Cube face (bevels + pink heart)
    * Top-mid   (128..191, 0..63):  Glowing Blue Portal Ring (alpha-blended)
    * Top-right (192..255, 0..63):  Glowing Orange Portal Ring (alpha-blended)
    * Bot-right (128..255, 64..127): Sleek Aperture "PORTAL 3DS" title plaque
- Replaces SOBJ geometry with a real stereoscopic 3D scene (100% uint8 indices, <= 200 verts):
    * 6-face 3D Weighted Companion Cube tilted in 3/4 view at center
    * Floating 3D Blue Portal ring on the left (+Z depth pop)
    * Floating 3D Orange Portal ring on the right (-Z depth recession)
    * Floating 3D "PORTAL 3DS" title plaque below (+Z depth pop)
- Appends a seamless looping CANM v0x05000000 SkeletalAnimation (DATA slot [9])
  targeting bone "banner" with 180-frame smooth sinusoidal 3D sway, nod, tilt & float bob.
- Self-validates every offset and runs bannertool.exe makebanner to verify the final .bnr!
"""

import math
import os
import struct
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BANNERTOOL = os.path.join(ROOT, "dist", "tools", "bannertool.exe")
OUT_CGFX = os.path.join(ROOT, "dist", "engine", "banner.cgfx")
OUT_WAV = os.path.join(ROOT, "dist", "engine", "banner.wav")
OUT_ICON = os.path.join(ROOT, "dist", "engine", "icon.png")

TEMPLATE_OFF = 1370112
TEMPLATE_LEN = 71040

# 5x7 crisp bitmap font for "PORTAL 3DS" plaque
FONT_5X7 = {
    "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    "O": ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
    "R": ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    "T": ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
    "A": ["01110", "10001", "10001", "11111", "10001", "10001", "10001"],
    "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
    "3": ["11110", "00001", "00001", "01110", "00001", "00001", "11110"],
    "D": ["11110", "10001", "10001", "10001", "10001", "10001", "11110"],
    "S": ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
    " ": ["00000", "00000", "00000", "00000", "00000", "00000", "00000"],
}


def clamp(v, lo=0.0, hi=255.0):
    return lo if v < lo else (hi if v > hi else v)


def lerp(a, b, t):
    return a + (b - a) * t


def blend_px(dst, src):
    sr, sg, sb, sa = src
    if sa <= 0.0:
        return dst
    a = sa / 255.0
    dr, dg, db, da = dst
    da_n = da / 255.0
    out_a = a + da_n * (1.0 - a)
    if out_a <= 1e-6:
        return (0.0, 0.0, 0.0, 0.0)
    return (
        (sr * a + dr * da_n * (1.0 - a)) / out_a,
        (sg * a + dg * da_n * (1.0 - a)) / out_a,
        (sb * a + db * da_n * (1.0 - a)) / out_a,
        out_a * 255.0,
    )


def render_companion_cube_tile(buf, w, x0, y0, size):
    """Draw a high-contrast metallic Aperture Weighted Companion Cube face."""
    cx = size * 0.5
    cy = size * 0.5
    for py in range(size):
        for px in range(size):
            u = (px + 0.5) - cx
            v = (py + 0.5) - cy
            au = abs(u)
            av = abs(v)
            edge = max(au, av) / (size * 0.5)
            # Base brushed light titanium panel
            grain = 4.0 * math.sin((py * 0.9) + 0.25 * math.sin(px * 0.15))
            r, g, b = 178.0 + grain, 184.0 + grain, 192.0 + grain

            # Subtle diagonal shading across the face
            diag = (u + v) / size
            r -= diag * 18.0
            g -= diag * 18.0
            b -= diag * 16.0

            # Outer recessed dark charcoal seam
            if edge > 0.90:
                r, g, b = 52.0, 56.0, 62.0
            elif edge > 0.83:
                # Inner bevel highlight
                t = (0.90 - edge) / 0.07
                bevel = 22.0 if (u + v) < 0 else -20.0
                r = lerp(80.0, r + bevel, t)
                g = lerp(84.0, g + bevel, t)
                b = lerp(90.0, b + bevel, t)

            # Pink accent stripe crossing behind center circle
            if (au < 7.0 or av < 7.0) and edge < 0.84:
                r, g, b = 228.0, 118.0, 168.0
            elif (au < 10.0 or av < 10.0) and edge < 0.84:
                r, g, b = 68.0, 72.0, 80.0

            # Heavy corner bumpers (4 square-chamfered gray pads)
            if (au + av) > size * 0.69 and edge < 0.96:
                r, g, b = 198.0, 203.0, 210.0
                if (au + av) < size * 0.72:
                    r, g, b = 74.0, 78.0, 86.0
                elif (u < 0 and v < 0) or (u > 0 and v < 0):
                    r += 14.0; g += 14.0; b += 14.0

            # Central Aperture circle & glowing pink heart
            dist = math.sqrt(u * u + v * v)
            if dist < size * 0.255:
                if dist > size * 0.22:
                    r, g, b = 62.0, 66.0, 72.0
                else:
                    r, g, b = 240.0, 242.0, 246.0
                    # Heart implicit curve (scaled cleanly inside circle)
                    hx = u / (size * 0.145)
                    hy = -(v - size * 0.015) / (size * 0.145)
                    # Classic heart equation: (x^2 + y^2 - 1)^3 - x^2 * y^3 <= 0
                    val = (hx * hx + hy * hy - 1.0) ** 3 - (hx * hx) * (hy ** 3)
                    if val <= 0.0:
                        glow = clamp(1.0 - max(0.0, (hx * hx + (hy - 0.15) ** 2) * 0.35), 0.3, 1.0)
                        r = lerp(218.0, 255.0, glow)
                        g = lerp(68.0, 145.0, glow)
                        b = lerp(138.0, 198.0, glow)
                    elif val < 0.22:
                        t = 1.0 - val / 0.22
                        r = lerp(r, 255.0, t * 0.55)
                        g = lerp(g, 130.0, t * 0.55)
                        b = lerp(b, 190.0, t * 0.55)

            # Soft dark edge vignette so cube edges pop in 3D
            vig = 1.0 - 0.18 * (edge ** 3)
            buf[(y0 + py) * w + (x0 + px)] = (clamp(r * vig), clamp(g * vig), clamp(b * vig), 255.0)


def render_portal_ring(buf, w, x0, y0, size, is_orange):
    """Draw a glowing translucent blue or orange oval Portal ring with bright white-hot core."""
    cx = size * 0.5
    cy = size * 0.5
    # Colors
    if is_orange:
        edge_rgb = (255.0, 96.0, 12.0)
        mid_rgb = (255.0, 168.0, 32.0)
        core_rgb = (255.0, 246.0, 210.0)
        inner_rgb = (60.0, 24.0, 6.0)
    else:
        edge_rgb = (0.0, 132.0, 255.0)
        mid_rgb = (36.0, 206.0, 255.0)
        core_rgb = (225.0, 248.0, 255.0)
        inner_rgb = (8.0, 36.0, 72.0)

    for py in range(size):
        for px in range(size):
            nx = ((px + 0.5) - cx) / (size * 0.30)
            ny = ((py + 0.5) - cy) / (size * 0.43)
            r = math.sqrt(nx * nx + ny * ny)
            ang = math.atan2(ny, nx)
            # Subtle organic plasma shimmer around the ring
            wob = 0.045 * math.sin(ang * 5.0) + 0.03 * math.cos(ang * 9.0 + 0.7)
            d = r - (1.0 + wob)

            if d < -0.22:
                # Semi-translucent glowing portal swirl interior
                swirl = 0.5 + 0.5 * math.sin(r * 10.0 - ang * 3.0)
                col = (
                    lerp(inner_rgb[0], mid_rgb[0], 0.25 + 0.35 * swirl),
                    lerp(inner_rgb[1], mid_rgb[1], 0.25 + 0.35 * swirl),
                    lerp(inner_rgb[2], mid_rgb[2], 0.25 + 0.35 * swirl),
                )
                alpha = clamp(lerp(90.0, 205.0, (r / 0.85) ** 1.5))
            else:
                # Glowing plasma ring
                dist = abs(d)
                if dist < 0.09:
                    t = dist / 0.09
                    col = tuple(lerp(core_rgb[i], mid_rgb[i], t) for i in range(3))
                    alpha = 255.0
                elif dist < 0.28:
                    t = (dist - 0.09) / 0.19
                    col = tuple(lerp(mid_rgb[i], edge_rgb[i], t) for i in range(3))
                    alpha = lerp(255.0, 145.0, t)
                elif dist < 0.55:
                    t = (dist - 0.28) / 0.27
                    col = edge_rgb
                    alpha = lerp(145.0, 0.0, t * t)
                else:
                    col = (0.0, 0.0, 0.0)
                    alpha = 0.0

            buf[(y0 + py) * w + (x0 + px)] = (clamp(col[0]), clamp(col[1]), clamp(col[2]), clamp(alpha))


def render_title_plaque(buf, w, x0, y0, pw, ph):
    """Draw a sleek dark-glass Aperture plaque with crisp 'PORTAL 3DS' lettering and portal bars."""
    for py in range(ph):
        for px in range(pw):
            nx = (px + 0.5) / pw
            ny = (py + 0.5) / ph
            # Rounded glass badge corners
            dx = max(0.0, abs(nx - 0.5) - 0.44)
            dy = max(0.0, abs(ny - 0.5) - 0.34)
            corner = math.sqrt(dx * dx + (dy * 0.5) ** 2)
            if corner > 0.08:
                buf[(y0 + py) * w + (x0 + px)] = (0.0, 0.0, 0.0, 0.0)
                continue

            # Dark sleek gradient background
            r = lerp(24.0, 12.0, ny)
            g = lerp(30.0, 16.0, ny)
            b = lerp(38.0, 22.0, ny)
            a = 235.0
            if corner > 0.062:
                # Crisp metallic/glowing rim (blue left -> orange right)
                r = lerp(28.0, 255.0, nx)
                g = lerp(188.0, 138.0, nx)
                b = lerp(255.0, 24.0, nx)
                a = 255.0
            elif ny < 0.14:
                # Blue/orange top accent bar
                if nx < 0.48:
                    r, g, b = 32.0, 192.0, 255.0
                elif nx > 0.52:
                    r, g, b = 255.0, 136.0, 24.0
                else:
                    r = lerp(32.0, 255.0, (nx - 0.48) / 0.04)
                    g = lerp(192.0, 136.0, (nx - 0.48) / 0.04)
                    b = lerp(255.0, 24.0, (nx - 0.48) / 0.04)
                a = 255.0
            elif ny > 0.88:
                r = lerp(28.0, 255.0, nx)
                g = lerp(170.0, 128.0, nx)
                b = lerp(255.0, 20.0, nx)
                a = 220.0
            buf[(y0 + py) * w + (x0 + px)] = (r, g, b, a)

    # Render bold crisp "PORTAL 3DS" text centered inside plaque
    text = "PORTAL 3DS"
    scale = 2
    char_w = 5 * scale
    gap = 2
    total_w = len(text) * char_w + (len(text) - 1) * gap
    tx0 = x0 + (pw - total_w) // 2
    ty0 = y0 + (ph - 7 * scale) // 2 + 2

    for ci, ch in enumerate(text):
        glyph = FONT_5X7[ch]
        cx0 = tx0 + ci * (char_w + gap)
        # Subtle color theme: PORTAL = crisp white (with subtle blue tint on O), 3DS = vivid orange/cyan highlight
        if ci < 6:
            fg = (242.0, 248.0, 255.0, 255.0)
            if ch == "O":
                fg = (64.0, 212.0, 255.0, 255.0)
        else:
            fg = (255.0, 160.0, 40.0, 255.0)
        # Drop shadow
        for gy in range(7):
            for gx in range(5):
                if glyph[gy][gx] == "1":
                    for sy in range(scale):
                        for sx in range(scale):
                            px = cx0 + gx * scale + sx + 1
                            py = ty0 + gy * scale + sy + 1
                            if x0 <= px < x0 + pw and y0 <= py < y0 + ph:
                                buf[py * w + px] = blend_px(buf[py * w + px], (0.0, 0.0, 0.0, 175.0))
        # Foreground glyph
        for gy in range(7):
            for gx in range(5):
                if glyph[gy][gx] == "1":
                    for sy in range(scale):
                        for sx in range(scale):
                            px = cx0 + gx * scale + sx
                            py = ty0 + gy * scale + sy
                            if x0 <= px < x0 + pw and y0 <= py < y0 + ph:
                                buf[py * w + px] = blend_px(buf[py * w + px], fg)


def build_atlas():
    w, h = 256, 128
    buf = [(0.0, 0.0, 0.0, 0.0)] * (w * h)
    render_companion_cube_tile(buf, w, 0, 0, 128)
    render_portal_ring(buf, w, 128, 0, 64, False)
    render_portal_ring(buf, w, 192, 0, 64, True)
    render_title_plaque(buf, w, 128, 64, 128, 64)
    return w, h, buf


def morton_encode_rgba4444(w, h, buf):
    """Encode top-down RGBA buffer into 3DS PICA200 8x8 Morton-tiled RGBA4444 bytes."""
    # Confirmed against bannertool.exe makebanner:
    # u16 = (r>>4)<<12 | (g>>4)<<8 | (b>>4)<<4 | (a>>4), tile row 0 = image top row (y=0).
    out = bytearray(w * h * 2)
    tiles_x = w // 8
    tiles_y = h // 8
    pos = 0
    for ty in range(tiles_y):
        for tx in range(tiles_x):
            for i in range(64):
                lx = ((i >> 0) & 1) | (((i >> 2) & 1) << 1) | (((i >> 4) & 1) << 2)
                ly = ((i >> 1) & 1) | (((i >> 3) & 1) << 1) | (((i >> 5) & 1) << 2)
                x = tx * 8 + lx
                y = ty * 8 + ly
                r, g, b, a = buf[y * w + x]
                ri = min(15, max(0, int(round(r / 17.0))))
                gi = min(15, max(0, int(round(g / 17.0))))
                bi = min(15, max(0, int(round(b / 17.0))))
                ai = min(15, max(0, int(round(a / 17.0))))
                val = (ri << 12) | (gi << 8) | (bi << 4) | ai
                struct.pack_into("<H", out, pos, val)
                pos += 2
    return bytes(out)


def write_icon_png(path):
    """Render a crisp 48x48 interlocking Blue & Orange Portal icon on dark Aperture slate."""
    size = 48
    raw = bytearray()
    for y in range(size):
        raw.append(0)  # filter=None
        ny = (y + 0.5) / size * 2.0 - 1.0
        for x in range(size):
            nx = (x + 0.5) / size * 2.0 - 1.0
            # Soft rounded dark slate background
            r_bg = lerp(34.0, 14.0, (y + 0.5) / size)
            g_bg = lerp(40.0, 18.0, (y + 0.5) / size)
            b_bg = lerp(48.0, 24.0, (y + 0.5) / size)
            # Subtle Aperture grid border
            if max(abs(nx), abs(ny)) > 0.92:
                r_bg *= 0.65; g_bg *= 0.65; b_bg *= 0.65
            px = (r_bg, g_bg, b_bg, 255.0)

            # Blue portal oval (left)
            bx = (nx + 0.36) / 0.40
            by = (ny + 0.02) / 0.72
            bd = abs(math.sqrt(bx * bx + by * by) - 0.88)
            if bd < 0.34:
                t = bd / 0.34
                col = (lerp(220.0, 0.0, t), lerp(248.0, 132.0, t), 255.0, lerp(255.0, 0.0, t * t))
                px = blend_px(px, col)

            # Orange portal oval (right)
            ox = (nx - 0.36) / 0.40
            oy = (ny - 0.02) / 0.72
            od = abs(math.sqrt(ox * ox + oy * oy) - 0.88)
            if od < 0.34:
                t = od / 0.34
                col = (255.0, lerp(240.0, 96.0, t), lerp(180.0, 8.0, t), lerp(255.0, 0.0, t * t))
                px = blend_px(px, col)

            # Subtle diagonal glass sheen near top
            if ny < -0.25 and abs(nx + ny * 0.6) < 0.95:
                px = blend_px(px, (255.0, 255.0, 255.0, clamp((-ny - 0.25) * 32.0)))

            raw.extend((int(clamp(px[0])), int(clamp(px[1])), int(clamp(px[2])), 255))

    def chunk(t, d):
        c = t + d
        return struct.pack(">I", len(d)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def rot_xyz(p, rx_deg, ry_deg, rz_deg):
    x, y, z = p
    rx, ry, rz = math.radians(rx_deg), math.radians(ry_deg), math.radians(rz_deg)
    # X
    c, s = math.cos(rx), math.sin(rx)
    y, z = y * c - z * s, y * s + z * c
    # Y
    c, s = math.cos(ry), math.sin(ry)
    x, z = x * c + z * s, -x * s + z * c
    # Z
    c, s = math.cos(rz), math.sin(rz)
    x, y = x * c - y * s, x * s + y * c
    return (x, y, z)


def build_3d_portal_scene():
    """
    Build stereoscopic 3D Portal banner geometry (<= 200 vertices, uint8 indices):
      1. 6-face 3D Weighted Companion Cube centered at (0, 1.0, 0.2), tilted (18, 32, 0)
      2. Floating 3D Blue Portal Ring at (-8.5, 1.1, +2.8), angled slightly right (+Y depth pop)
      3. Floating 3D Orange Portal Ring at (+8.5, 1.1, -2.0), angled slightly left (depth recession)
      4. Floating 3D 'PORTAL 3DS' Title Plaque at (0, -4.6, +3.6) (pops forward in 3D!)
    UV convention verified from bannertool:
      PNG row y=0 is UV v=1.0, PNG row y=128 is UV v=0.0.
    """
    verts = []   # (x, y, z, u, v)
    indices = []

    def add_quad(p0, p1, p2, p3, u0, v0, u1, v1):
        # p0=BL, p1=BR, p2=TL, p3=TR -> outward CCW triangles (0,1,2), (1,3,2)
        base = len(verts)
        verts.append((p0[0], p0[1], p0[2], u0, v0))
        verts.append((p1[0], p1[1], p1[2], u1, v0))
        verts.append((p2[0], p2[1], p2[2], u0, v1))
        verts.append((p3[0], p3[1], p3[2], u1, v1))
        indices.extend([base, base + 1, base + 2, base + 1, base + 3, base + 2])

    # UV sub-rects (with 0.5px inset to avoid bleeding across atlas quadrants!)
    eps_u, eps_v = 1.0 / 256.0, 1.0 / 128.0
    # Companion cube: PNG x=0..128, y=0..128 -> u=0..0.5, v=0..1
    cc_u0, cc_u1 = 0.0 + eps_u, 0.5 - eps_u
    cc_v0, cc_v1 = 0.0 + eps_v, 1.0 - eps_v
    # Blue portal: PNG x=128..192, y=0..64 -> u=0.5..0.75, v=0.5..1.0
    bp_u0, bp_u1 = 0.5 + eps_u, 0.75 - eps_u
    bp_v0, bp_v1 = 0.5 + eps_v, 1.0 - eps_v
    # Orange portal: PNG x=192..256, y=0..64 -> u=0.75..1.0, v=0.5..1.0
    op_u0, op_u1 = 0.75 + eps_u, 1.0 - eps_u
    op_v0, op_v1 = 0.5 + eps_v, 1.0 - eps_v
    # Title plaque: PNG x=128..256, y=64..128 -> u=0.5..1.0, v=0.0..0.5
    tp_u0, tp_u1 = 0.5 + eps_u, 1.0 - eps_u
    tp_v0, tp_v1 = 0.0 + eps_v, 0.5 - eps_v

    # 1. Draw back-to-front ordering friendly: Orange portal (-Z), Cube (0), Blue portal (+Z), Plaque (+Z)
    def add_oriented_quad(center, half_w, half_h, rx, ry, rz, u0, v0, u1, v1):
        corners = [
            (-half_w, -half_h, 0.0),
            ( half_w, -half_h, 0.0),
            (-half_w,  half_h, 0.0),
            ( half_w,  half_h, 0.0),
        ]
        world = []
        for c in corners:
            r = rot_xyz(c, rx, ry, rz)
            world.append((r[0] + center[0], r[1] + center[1], r[2] + center[2]))
        add_quad(world[0], world[1], world[2], world[3], u0, v0, u1, v1)

    # 1a. Orange Portal Ring (right, recessed in 3D depth)
    add_oriented_quad((8.3, 1.1, -2.0), 4.8, 4.8, 4.0, -28.0, 4.0, op_u0, op_v0, op_u1, op_v1)

    # 1b. 3D Weighted Companion Cube (6 faces, outward CCW)
    s = 3.1
    cube_center = (0.0, 1.0, 0.2)
    cube_rot = (18.0, 32.0, -4.0)
    faces = [
        # (BL, BR, TL, TR)
        ((-s, -s,  s), ( s, -s,  s), (-s,  s,  s), ( s,  s,  s)),  # +Z front
        (( s, -s, -s), (-s, -s, -s), ( s,  s, -s), (-s,  s, -s)),  # -Z back
        (( s, -s,  s), ( s, -s, -s), ( s,  s,  s), ( s,  s, -s)),  # +X right
        ((-s, -s, -s), (-s, -s,  s), (-s,  s, -s), (-s,  s,  s)),  # -X left
        ((-s,  s,  s), ( s,  s,  s), (-s,  s, -s), ( s,  s, -s)),  # +Y top
        ((-s, -s, -s), ( s, -s, -s), (-s, -s,  s), ( s, -s,  s)),  # -Y bottom
    ]
    for f in faces:
        wf = []
        for c in f:
            r = rot_xyz(c, *cube_rot)
            wf.append((r[0] + cube_center[0], r[1] + cube_center[1], r[2] + cube_center[2]))
        add_quad(wf[0], wf[1], wf[2], wf[3], cc_u0, cc_v0, cc_u1, cc_v1)

    # 1c. Blue Portal Ring (left, popped forward in 3D depth)
    add_oriented_quad((-8.3, 1.1, 2.6), 4.8, 4.8, -4.0, 28.0, -4.0, bp_u0, bp_v0, bp_u1, bp_v1)

    # 1d. 'PORTAL 3DS' Title Plaque (centered below, closest to viewer for crisp 3D depth!)
    add_oriented_quad((0.0, -4.8, 3.6), 7.6, 2.4, -8.0, 0.0, 0.0, tp_u0, tp_v0, tp_u1, tp_v1)

    assert len(verts) <= 255, f"Vertex count {len(verts)} exceeds uint8 index range!"
    return verts, indices


def build_patricia_dict(entry_name, entry_data_abs, str_abs_map):
    """Build a valid 1-entry CGFX DICT at runtime using caller-supplied patcher."""
    pass


def build_canm_appendix(base_off):
    """
    Build a DATA-block appendix starting at byte offset `base_off` (4-byte aligned):
      - DICT (1 entry: "COMMON" -> CANM)
      - CANM v0x05000000 (SkeletalAnimation, LoopMode=1, FramesCount=180.0f)
      - Elements DICT (1 entry: "banner" -> GfxAnimationElement)
      - GfxAnimationElement (rev<=0x05000000: Flags, Name, Name2, Dummy, PrimType=5, 10 slots at +0x14!)
      - 4 StepLinear64 GfxFloatKeyFrameGroups (RotX, RotY, RotZ, TransY) with 17 dense sinusoidal keyframes
      - String table ("COMMON", "SkeletalAnimation", "banner")
    Returns (dict_abs_off, bytes_blob).
    """
    # Use a bytearray with cursor and deferred rel-pointer patches!
    buf = bytearray()
    patches = []  # (field_off_in_buf, target_off_in_buf)

    def align4():
        while len(buf) & 3:
            buf.append(0)

    def here():
        return len(buf)

    def emit(fmt, *vals):
        buf.extend(struct.pack(fmt, *vals))

    def emit_ptr(target_placeholder=0):
        pos = here()
        emit("<I", target_placeholder)
        return pos

    def patch_rel(field_pos, target_pos):
        struct.pack_into("<I", buf, field_pos, (target_pos - field_pos) & 0xFFFFFFFF)

    def ref_bit_for_single(name):
        # Match NintendoWare / bannertool DICT convention for 1-entry dictionary: refBit = 0x00000000
        return 0

    # --- 1. Top-level SkelAnims DICT (1 entry: "COMMON") ---
    dict_top_off = here()
    emit("<4sII", b"DICT", 0x2C, 1)
    # Root node (16B)
    emit("<iHHII", -1, 1, 0, 0, 0)
    # Entry 1 node (16B): refBit=0, l=1, r=0, namePtr, dataPtr
    emit("<iHH", ref_bit_for_single("COMMON"), 1, 0)
    top_name_ptr = emit_ptr()
    top_data_ptr = emit_ptr()

    # --- 2. CANM block (GfxAnimation v0x05000000) ---
    canm_off = here()
    emit("<4sI", b"CANM", 0x05000000)
    canm_name_ptr = emit_ptr()      # "COMMON"
    canm_group_ptr = emit_ptr()     # "SkeletalAnimation"
    emit("<If", 1, 180.0)           # LoopMode=1 (Loop), FramesCount=180.0f
    emit("<I", 1)                   # Elements.Count = 1
    canm_elems_dict_ptr = emit_ptr()
    emit("<II", 0, 0)               # MetaData = null (count=0, ptr=0)

    # --- 3. Elements DICT (1 entry: "banner") ---
    elems_dict_off = here()
    emit("<4sII", b"DICT", 0x2C, 1)
    emit("<iHHII", -1, 1, 0, 0, 0)
    emit("<iHH", ref_bit_for_single("banner"), 1, 0)
    elem_dict_name_ptr = emit_ptr()
    elem_dict_data_ptr = emit_ptr()

    # --- 4. GfxAnimationElement (rev <= 0x05000000, Transform = 5) ---
    # Flags: ScaleX/Y/Z (bits 16,17,18), RotW (bit 22), TransX/Z (bits 23,25) are Inexistent.
    # Animated (curves present, NOT constant, NOT inexistent): RotX(3), RotY(4), RotZ(5), TransY(8).
    inexist_mask = (1 << 16) | (1 << 17) | (1 << 18) | (1 << 22) | (1 << 23) | (1 << 25)
    elem_off = here()
    emit("<I", inexist_mask)        # +0x00 Flags (Position - 0x0c - 8 == +0x00!)
    elem_name_ptr = emit_ptr()      # +0x04 Name -> "banner"
    elem_name2_ptr = emit_ptr()     # +0x08 Name2 -> "banner" (rev <= 0x05000000)
    emit("<I", 0)                   # +0x0C Dummy (rev <= 0x05000000)
    emit("<I", 5)                   # +0x10 PrimitiveType = Transform (5)
    # +0x14 .. +0x3B: 10 slots (ScaleX,Y,Z, RotX,Y,Z,W, TransX,Y,Z)
    slot_ptrs = {}
    for slot in range(10):
        slot_ptrs[slot] = emit_ptr(0)

    # --- 5. KeyFrameGroups (StepLinear64 = Quantization 6, IsLinear=true -> FormatFlags = 0xC4) ---
    def emit_kf_group(fn_val):
        align4()
        g_off = here()
        n_keys = 17
        end_frame = 180.0
        # GfxFloatKeyFrameGroup header
        emit("<ffBBHI", 0.0, end_frame, 1, 1, 0, 4)  # PreRepeat=1(Repeat), PostRepeat=1(Repeat), CurveFlags=4(IsQuantizedCurve)
        emit("<II", 1, 4)                            # CurveCount=1, CurveRelPtr=4 (immediately follows!)
        # GfxFloatCurve (StepLinear64: NO ValueScale/Offset/FrameScale floats!)
        fmt_flags = (6 << 5) | 4  # StepLinear64 (6), IsLinear=true (4)
        emit("<ffIIf", 0.0, end_frame, fmt_flags, n_keys, 1.0 / end_frame)
        for k in range(n_keys):
            frame = end_frame * (k / (n_keys - 1))
            val = fn_val(frame / end_frame)
            emit("<ff", frame, val)
        return g_off

    # Smooth looping 3D choreography (f(0) == f(1) on every axis for seamless looping!)
    rotx_off = emit_kf_group(lambda t: 0.11 * math.sin(2.0 * math.pi * t * 2.0))         # gentle pitch nod
    roty_off = emit_kf_group(lambda t: 0.42 * math.sin(2.0 * math.pi * t))               # heroic 3D yaw swing
    rotz_off = emit_kf_group(lambda t: 0.055 * math.sin(2.0 * math.pi * t + 0.6))        # subtle playful tilt
    trny_off = emit_kf_group(lambda t: 0.55 * math.sin(2.0 * math.pi * t * 2.0))         # smooth floating bob

    # --- 6. String table ---
    s_common = here(); buf.extend(b"COMMON\x00")
    s_skel = here();   buf.extend(b"SkeletalAnimation\x00")
    s_banner = here(); buf.extend(b"banner\x00")
    align4()

    # Patch all internal self-relative pointers!
    patch_rel(top_name_ptr, s_common)
    patch_rel(top_data_ptr, canm_off)
    patch_rel(canm_name_ptr, s_common)
    patch_rel(canm_group_ptr, s_skel)
    patch_rel(canm_elems_dict_ptr, elems_dict_off)
    patch_rel(elem_dict_name_ptr, s_banner)
    patch_rel(elem_dict_data_ptr, elem_off)
    patch_rel(elem_name_ptr, s_banner)
    patch_rel(elem_name2_ptr, s_banner)
    patch_rel(slot_ptrs[3], rotx_off)  # RotationX
    patch_rel(slot_ptrs[4], roty_off)  # RotationY
    patch_rel(slot_ptrs[5], rotz_off)  # RotationZ
    patch_rel(slot_ptrs[8], trny_off)  # TranslationY

    return base_off + dict_top_off, bytes(buf)


def build_cgfx():
    with open(BANNERTOOL, "rb") as f:
        f.seek(TEMPLATE_OFF)
        tpl = bytearray(f.read(TEMPLATE_LEN))

    assert tpl[:4] == b"CGFX", "Unexpected template magic!"
    orig_data_off = 0x14
    orig_data_size = struct.unpack_from("<I", tpl, 0x18)[0]
    orig_imag_off = orig_data_off + orig_data_size
    assert orig_imag_off == 0x14F8, f"Unexpected IMAG off {hex(orig_imag_off)}"

    # Keep DATA block from template (0x00..0x14F8) and append CANM + pad so IMAG stays 16B aligned
    # and the texture inside IMAG stays 128B aligned from offset 0 of the CGFX file!
    head_and_data = bytearray(tpl[:orig_imag_off])

    canm_dict_abs, canm_blob = build_canm_appendix(len(head_and_data))
    head_and_data.extend(canm_blob)

    # Pad DATA block so new_imag_off + 0x08 (indices) is 8B aligned and new_imag_off + tex_rel is 128B aligned
    while (len(head_and_data) - 0x14) % 16 != 0:
        head_and_data.append(0)
    new_imag_off = len(head_and_data)
    new_data_size = new_imag_off - 0x14

    # Wire DATA slot [9] (SkelAnims) at 0x64
    struct.pack_into("<I", head_and_data, 0x64, 1)
    struct.pack_into("<I", head_and_data, 0x68, canm_dict_abs - 0x68)

    # Build atlas + 3D geometry
    aw, ah, abuf = build_atlas()
    tex_bytes = morton_encode_rgba4444(aw, ah, abuf)
    assert len(tex_bytes) == 65536
    verts, indices = build_3d_portal_scene()
    idx_bytes = bytes(indices)
    vtx_bytes = b"".join(struct.pack("<5f", *v) for v in verts)

    # Lay out new IMAG block cleanly:
    #   +0x00: 'IMAG' (4B) + size (4B)
    #   +0x08: index buffer (4-byte aligned)
    #   +... : vertex buffer (4-byte aligned)
    #   +... : padding so absolute offset in CGFX is 128-byte aligned
    #   +... : 65536B RGBA4444 Morton texture
    imag = bytearray(b"IMAG\x00\x00\x00\x00")
    idx_in_imag = len(imag)
    imag.extend(idx_bytes)
    while len(imag) & 3:
        imag.append(0)
    vtx_in_imag = len(imag)
    imag.extend(vtx_bytes)
    while (new_imag_off + len(imag)) & 0x7F:
        imag.append(0)
    tex_in_imag = len(imag)
    imag.extend(tex_bytes)
    struct.pack_into("<I", imag, 4, len(imag))

    idx_abs = new_imag_off + idx_in_imag
    vtx_abs = new_imag_off + vtx_in_imag
    tex_abs = new_imag_off + tex_in_imag
    assert (tex_abs & 0x7F) == 0, f"Texture offset {hex(tex_abs)} not 128-byte aligned!"

    # Update DATA block size + SOBJ buffers + SOBJ OBB + TXOB texture offset
    struct.pack_into("<I", head_and_data, 0x18, new_data_size)

    # SOBJ OBB: center (0, 0, 0.5), identity 3x3, size (28, 16, 14)
    struct.pack_into("<15f", head_and_data, 0x0D94,
                     0.0, 0.0, 0.5,
                     1.0, 0.0, 0.0,
                     0.0, 1.0, 0.0,
                     0.0, 0.0, 1.0,
                     28.0, 16.0, 14.0)

    # SOBJ Index Stream
    struct.pack_into("<I", head_and_data, 0x0E08, 0x1401)          # uint8 indices
    struct.pack_into("<I", head_and_data, 0x0E10, len(idx_bytes))
    struct.pack_into("<I", head_and_data, 0x0E14, idx_abs - 0x0E14)

    # SOBJ Vertex Stream (stride=20: float3 pos + float2 uv)
    struct.pack_into("<I", head_and_data, 0x0E48, len(vtx_bytes))
    struct.pack_into("<I", head_and_data, 0x0E4C, vtx_abs - 0x0E4C)

    # TXOB Texture offset
    struct.pack_into("<I", head_and_data, 0x1050, len(tex_bytes))
    struct.pack_into("<I", head_and_data, 0x1054, tex_abs - 0x1054)

    cgfx = bytes(head_and_data) + bytes(imag)
    # Update total CGFX file size header at 0x0C
    cgfx_ba = bytearray(cgfx)
    struct.pack_into("<I", cgfx_ba, 0x0C, len(cgfx_ba))
    return bytes(cgfx_ba), len(verts), len(indices) // 3, new_imag_off, idx_abs, vtx_abs, tex_abs


def verify_cgfx(cgfx):
    magic, bom, hlen, rev, fsize, nblk = struct.unpack_from("<4sHHIiI", cgfx, 0)
    assert magic == b"CGFX" and bom == 0xFEFF and fsize == len(cgfx) and nblk == 2
    dmagic, dsize = struct.unpack_from("<4sI", cgfx, hlen)
    assert dmagic == b"DATA"
    im_off = hlen + dsize
    im_magic, im_size = struct.unpack_from("<4sI", cgfx, im_off)
    assert im_magic == b"IMAG" and im_off + im_size == len(cgfx)

    # Verify DATA slots 0, 1, 9
    for slot, expect_magic in [(0, b"DICT"), (1, b"DICT"), (9, b"DICT")]:
        off = 0x1C + slot * 8
        cnt, rel = struct.unpack_from("<II", cgfx, off)
        assert cnt == 1, f"slot[{slot}] count={cnt}"
        abs_d = off + 4 + rel
        assert cgfx[abs_d:abs_d + 4] == expect_magic, f"slot[{slot}] bad magic @ {hex(abs_d)}"
        if slot == 9:
            # Walk DICT -> CANM -> Elements DICT -> Element -> KeyFrameGroups
            dt_rel = struct.unpack_from("<I", cgfx, abs_d + 12 + 16 + 12)[0]
            canm = abs_d + 12 + 16 + 12 + dt_rel
            assert cgfx[canm:canm + 4] == b"CANM"
            loop_mode, frames = struct.unpack_from("<If", cgfx, canm + 0x10)
            assert loop_mode == 1 and abs(frames - 180.0) < 0.01
            el_cnt, el_rel = struct.unpack_from("<II", cgfx, canm + 0x18)
            assert el_cnt == 1
            el_dict = canm + 0x1C + el_rel
            assert cgfx[el_dict:el_dict + 4] == b"DICT"
            nm_rel = struct.unpack_from("<I", cgfx, el_dict + 12 + 16 + 8)[0]
            nm_abs = el_dict + 12 + 16 + 8 + nm_rel
            nm = cgfx[nm_abs:cgfx.find(b"\0", nm_abs)].decode()
            assert nm == "banner", f"Unexpected animated target name: {nm}"
            ed_rel = struct.unpack_from("<I", cgfx, el_dict + 12 + 16 + 12)[0]
            elem = el_dict + 12 + 16 + 12 + ed_rel
            flags = struct.unpack_from("<I", cgfx, elem)[0]
            prim = struct.unpack_from("<I", cgfx, elem + 0x10)[0]
            assert prim == 5, f"Unexpected PrimitiveType {prim}"
            for slot_i in (3, 4, 5, 8):
                assert (flags & (1 << (16 + slot_i))) == 0, f"slot {slot_i} marked inexistent!"
                s_ptr = struct.unpack_from("<I", cgfx, elem + 0x14 + slot_i * 4)[0]
                grp = elem + 0x14 + slot_i * 4 + s_ptr
                sf, ef = struct.unpack_from("<ff", cgfx, grp)
                n_keys = struct.unpack_from("<I", cgfx, grp + 0x24)[0]
                assert sf == 0.0 and ef == 180.0 and n_keys == 17

    # Verify TXOB alignment & SOBJ bounds
    tx_rel = struct.unpack_from("<I", cgfx, 0x1054)[0]
    tx_abs = 0x1054 + tx_rel
    assert (tx_abs & 0x7F) == 0 and tx_abs + 65536 <= len(cgfx)
    idx_sz = struct.unpack_from("<I", cgfx, 0x0E10)[0]
    idx_abs = 0x0E14 + struct.unpack_from("<I", cgfx, 0x0E14)[0]
    vtx_sz = struct.unpack_from("<I", cgfx, 0x0E48)[0]
    vtx_abs = 0x0E4C + struct.unpack_from("<I", cgfx, 0x0E4C)[0]
    assert idx_abs >= im_off and idx_abs + idx_sz <= len(cgfx)
    assert vtx_abs >= im_off and vtx_abs + vtx_sz <= len(cgfx)
    assert vtx_sz % 20 == 0
    max_idx = max(cgfx[idx_abs:idx_abs + idx_sz])
    assert max_idx < (vtx_sz // 20)


def main():
    cgfx, n_verts, n_tris, im_off, idx_abs, vtx_abs, tex_abs = build_cgfx()
    verify_cgfx(cgfx)

    os.makedirs(os.path.dirname(OUT_CGFX), exist_ok=True)
    with open(OUT_CGFX, "wb") as f:
        f.write(cgfx)
    write_icon_png(OUT_ICON)

    print(f"Wrote {OUT_CGFX}: {len(cgfx)} bytes ({n_verts} verts, {n_tris} tris)")
    print(f"  IMAG={hex(im_off)} idx={hex(idx_abs)} vtx={hex(vtx_abs)} tex={hex(tex_abs)} (aligned={tex_abs % 128 == 0})")
    print(f"Wrote {OUT_ICON}: {os.path.getsize(OUT_ICON)} bytes")

    if os.path.exists(BANNERTOOL) and os.path.exists(OUT_WAV):
        tmp_bnr = os.path.join(ROOT, "tools", "_verify_banner.bnr")
        res = subprocess.run([BANNERTOOL, "makebanner", "-ci", OUT_CGFX, "-a", OUT_WAV, "-o", tmp_bnr],
                             capture_output=True, text=True)
        print("bannertool rc:", res.returncode, res.stdout.strip(), res.stderr.strip())
        if res.returncode != 0:
            sys.exit(res.returncode)
        bnr_sz = os.path.getsize(tmp_bnr)
        os.remove(tmp_bnr)
        print(f"Verified banner.bnr size: {bnr_sz} bytes ({bnr_sz / 1024:.1f} KB)")
        assert bnr_sz < 262144, f"banner.bnr too large: {bnr_sz}"


if __name__ == "__main__":
    main()
