#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds the 3DS icon and HOME Menu banner from one voxel kingfisher.

    python3 tools/mkbird.py              writes assets/icon-3ds.png and assets/banner-3ds.bnr
    python3 tools/mkbird.py call.wav     also changes the sound: 16 bits, below 3 seconds

The banner is a real 3D model, lettering included, which uses the fonts of the
program. The model's structure is taken over from the banner that is already
there, which bannertool once made. So is the sound, unless a new one is given.
Needs Pillow.
"""
import math
import struct
import sys
import wave
from pathlib import Path
from PIL import Image, ImageDraw

ASSETS = Path(__file__).resolve().parent.parent / "assets"

COLORS = {
    "blue": 0x1F7FC4, "deep": 0x155A9C, "cyan": 0x4CC9EE, "orange": 0xF58A33, "amber": 0xFFB45C,
    "white": 0xFFF6E8, "black": 0x23222E, "bill": 0x34323F, "red": 0xE2513A,
    "slab": 0x2B292D, "title": 0xFFE0CC, "accent": 0xFFA07A,
    "wood": 0x9A6238, "bark": 0x7A4A2B, "leaf": 0x74B84A,
}
# Direction of each face, how light it is
FACES = [((1, 0, 0), 0.80), ((-1, 0, 0), 0.62), ((0, 1, 0), 1.12), ((0, -1, 0), 0.50), ((0, 0, 1), 0.97), ((0, 0, -1), 0.60)]
YAW, PITCH = 38, 20         # how the bird is turned, in degrees


def bird():
    """The voxels: {(x, y, z): color}. x is where the bill points, y is up."""
    v = {}

    def blob(cx, cy, rx, ry, rz, lean, paint):
        for x in range(-12, 13):
            for y in range(-4, 24):
                for z in range(-8, 9):
                    dx = x - cx - lean * (y - cy)
                    if (dx / rx) ** 2 + ((y - cy) / ry) ** 2 + (z / rz) ** 2 <= 1:
                        v[x, y, z] = paint(x, y, z)

    def body(x, y, z):
        if x + abs(z) * 0.55 >= 1.2 or y <= 1:
            return "orange"
        if x <= -2 and abs(z) <= 1:
            return "cyan"
        return "blue"

    def head(x, y, z):
        if y <= 10 and x >= 2:
            return "white"
        if y >= 13 or x <= -1 and y >= 12:
            return "cyan" if (x + 2 * y + z) % 4 == 0 and y >= 14 else "blue"
        if x <= -1:
            return "white" if abs(z) >= 2 else "blue"
        return "orange" if abs(z) >= 2 else "blue"

    blob(0, 5, 4.4, 5.4, 4.3, 0.12, body)
    blob(1.4, 12.4, 4.4, 4.0, 4.3, 0, head)
    # Wings lie on the sides, darker towards the tips
    for y in range(1, 9):
        for x in range(-5 + (y > 6), 2 - (8 - y) // 3):
            for z in (-5, 5):
                v[x, y, z] = "deep" if y <= 2 or x == -5 else "cyan" if (x + y) % 4 == 0 and y >= 4 else "blue"
    for i, y in enumerate(range(1, -4, -1)):        # tail
        for x in range(-5 - i // 2, -2 - i // 2):
            for z in (-1, 0, 1):
                v[x, y, z] = "deep" if x < -4 - i // 2 else "blue"
    for x in range(5, 14):                          # bill
        for y in (11, 12):
            for z in (-1, 0, 1):
                if (x <= 6 or z == 0) and (y == 12 or x <= 11):
                    v[x, y, z] = "bill" if y == 12 else "black"
    for x, y in ((4, 13), (4, 12), (3, 12)):        # eye; the far one would only stick out
        v[x, y, 4] = "black"
    v[3, 13, 4] = "white"
    for z in (-1, 1):                               # feet
        for x in (0, 1, 2):
            v[x, -1, 2 * z] = "red"
    for x in range(-9, 12):                         # perch
        for y in (-2, -3, -4):
            for z in (-1, 0, 1):
                if (x, y, z) not in v:
                    v[x, y, z] = "bark" if (x * 5 + z * 3 + y) % 7 == 0 or y == -4 else "wood"
    for x, y, z in ((9, -1, 0), (9, 0, 0), (10, 0, 0), (10, 1, 0), (11, 1, 0), (10, 0, 1)):
        v[x, y, z] = "leaf"
    return v


def turn(p):
    x, y, z = p
    a, b = math.radians(YAW), math.radians(PITCH)
    x, z = x * math.cos(a) + z * -math.sin(a), x * math.sin(a) + z * math.cos(a)
    return x, y * math.cos(b) - z * math.sin(b), y * math.sin(b) + z * math.cos(b)


def shade(name, light):
    c = COLORS[name]
    return tuple(min(255, round((c >> s & 255) * light)) for s in (16, 8, 0))


def quads():
    """Visible faces, far ones first: they draw right even without a depth test."""
    v = bird()
    seen = [(n, i) for i, (n, _) in enumerate(FACES) if turn(n)[2] > 0.02]
    step = [1 if turn(a)[2] > 0 else -1 for a in ((1, 0, 0), (0, 1, 0), (0, 0, 1))]
    out = []
    for p in sorted(v, key=lambda p: tuple(s * c for s, c in zip(step, p))):
        for n, face in seen:
            if tuple(a + b for a, b in zip(p, n)) in v:
                continue
            axis = next(i for i in range(3) if n[i])
            u, w = (axis + 1) % 3, (axis + 2) % 3
            corners = []
            for du, dw in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                c = list(p)
                c[axis] += n[axis] / 2
                c[u] += du / 2
                c[w] += dw / 2
                corners.append(turn(c))
            out.append((corners if n[axis] > 0 else corners[::-1], v[p], face))
    return out


def draw_flat(size, scale, cx, cy, back, over=8):
    """The icon: straight from the front, smoothed."""
    big = back.resize((size * over, size * over), Image.BICUBIC)
    d = ImageDraw.Draw(big)
    pts = [([((cx + x * scale) * over, (cy - y * scale) * over) for x, y, _ in q], c, f) for q, c, f in quads()]
    for q, _, _ in pts:                             # outline
        d.polygon(q, fill=(24, 34, 58), outline=(24, 34, 58), width=over * 3 // 2)
    for q, c, f in pts:
        d.polygon(q, fill=shade(c, FACES[f][1]))
    return big.resize((size, size), Image.BOX)


def icon():
    back = Image.new("RGB", (48, 48))
    for y in range(48):
        t = y / 47
        back.paste(tuple(round(a + (b - a) * t) for a, b in zip((150, 214, 240), (226, 244, 226))), (0, y, 48, y + 1))
    return draw_flat(48, 1.92, 20.5, 32.5, back)


# ---------------------------------------------------------------- banner

W, H = 256, 128                 # of the texture, which only holds the colors; 4 bits per channel
SCALE = 0.49                    # model units per voxel of the bird
AT = (-8.6, -4.0, 4.4)          # where the perch sits; far enough forward to clear the slab
DOT = 0.225                     # model units per pixel of the lettering
TEXT = [("Kingfisher", "font6x12", True, "title"), ("IRC client", "font5x8", False, "accent")]
TEXT_AT = (-3.3, 2.7)           # top left corner of the slab
# Offsets into the model bannertool makes
TEXTURE, INDICES, VERTICES = 0x1580, 0xE14, 0xE4C


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def lz11_unpack(b):
    size, i, out = u32(b, 0) >> 8, 4, bytearray()
    while len(out) < size:
        flags, i = b[i], i + 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if not flags >> bit & 1:
                out.append(b[i])
                i += 1
                continue
            top = b[i] >> 4
            if top == 0:
                n, i = ((b[i] & 15) << 4 | b[i + 1] >> 4) + 0x11, i + 1
            elif top == 1:
                n, i = ((b[i] & 15) << 12 | b[i + 1] << 4 | b[i + 2] >> 4) + 0x111, i + 2
            else:
                n = top + 1
            back = ((b[i] & 15) << 8 | b[i + 1]) + 1
            i += 2
            for _ in range(n):
                out.append(out[-back])
    return bytes(out)


def lz11_pack(b):
    out, i, seen = bytearray(struct.pack("<I", len(b) << 8 | 0x11)), 0, {}
    while i < len(b):
        flags, chunk = 0, bytearray()
        for bit in range(7, -1, -1):
            if i >= len(b):
                break
            best, at = 0, 0
            for j in reversed(seen.get(b[i:i + 3], [])[-24:]):
                if i - j > 4096 or i - j < 2:
                    continue
                n = 3
                while n < 0x110 and i + n < len(b) and b[j + n] == b[i + n]:
                    n += 1
                if n > best:
                    best, at = n, i - j - 1
            if best >= 3:
                flags |= 1 << bit
                if best <= 16:
                    chunk += bytes(((best - 1) << 4 | at >> 8, at & 255))
                else:
                    n = best - 0x11
                    chunk += bytes((n >> 4, (n & 15) << 4 | at >> 8, at & 255))
            else:
                best = 1
                chunk.append(b[i])
            for j in range(i, i + best):
                seen.setdefault(b[j:j + 3], []).append(j)
            i += best
        out.append(flags)
        out += chunk
    return bytes(out)


def texture(im):
    """RGBA4 in 8x8 tiles, whose pixels are in Z order."""
    px, out = im.load(), bytearray()
    for ty in range(0, H, 8):
        for tx in range(0, W, 8):
            for i in range(64):
                x = i & 1 | i >> 1 & 2 | i >> 2 & 4
                y = i >> 1 & 1 | i >> 2 & 2 | i >> 3 & 4
                r, g, b, a = (min(15, (c + 8) // 17) for c in px[tx + x, ty + y])
                out += struct.pack("<H", r << 12 | g << 8 | b << 4 | a)
    return bytes(out)


def letters(text, font, bold):
    """Rows of pixels, without the empty ones above and below."""
    b = (ASSETS / f"{font}.bin").read_bytes()
    w, h, count = struct.unpack_from("<BBH", b)
    cps = struct.unpack_from(f"<{count}H", b, 4)
    step = w + bold
    rows = [[0] * (step * len(text)) for _ in range(h)]
    for i, ch in enumerate(text):
        glyph = 4 + count * 2 + cps.index(ord(ch)) * h
        for y in range(h):
            for x in range(w):
                if b[glyph + y] >> (7 - x) & 1:
                    rows[y][i * step + x] = 1
                    if bold:
                        rows[y][i * step + x + 1] = 1
    while not any(rows[0]):
        rows.pop(0)
    while not any(rows[-1]):
        rows.pop()
    last = max(x for row in rows for x, on in enumerate(row) if on)
    return [row[:last + 1] for row in rows]


def box(x0, y0, x1, y1, z0, z1, color):
    """A block seen from the front: its sides, then its face."""
    return [
        ([(x0, y0, z1), (x0, y0, z0), (x1, y0, z0), (x1, y0, z1)], color, 3),
        ([(x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0)], color, 2),
        ([(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)], color, 1),
        ([(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)], color, 0),
        ([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], color, 4),
    ]


def sign():
    """The name on its slab, back to front."""
    lines = [(letters(t, f, b), c) for t, f, b, c in TEXT]
    pad = 3
    wide = max(len(r) for rows, _ in lines for r in rows) + 2 * pad
    high = sum(len(rows) for rows, _ in lines) + pad * (len(lines) + 1)
    left, top = TEXT_AT
    out = box(left, top - high * DOT, left + wide * DOT, top, -1, 0, "slab")
    raised, y = [], pad
    for rows, color in lines:
        for row in rows:
            x = 0
            while x < len(row):
                n = 0
                while x + n < len(row) and row[x + n]:
                    n += 1
                if n:
                    raised.append(box(left + (pad + x) * DOT, top - (y + 1) * DOT,
                                      left + (pad + x + n) * DOT, top - y * DOT, 0, DOT, color))
                x += n or 1
            y += 1
        y += pad
    return out + [q for b in raised for q in b[:4]] + [b[4] for b in raised]


def cwav(path):
    """The sound format of the HOME Menu. It plays nothing unless there are two channels."""
    with wave.open(path) as w:
        inputs, rate, count = w.getnchannels(), w.getframerate(), w.getnframes() & ~15
        assert inputs in (1, 2) and w.getsampwidth() == 2 and count < 3 * rate
        samples = struct.unpack(f"<{count * inputs}h", w.readframes(count))
    sides = [struct.pack(f"<{count}h", *samples[c % inputs::inputs]) for c in range(2)]
    data = b"".join(sides)
    out = struct.pack("<4s2H3I", b"CWAV", 0xFEFF, 0x40, 0x02010000, 0xC0 + len(data), 2)
    out += struct.pack("<6I", 0x7000, 0x40, 0x60, 0x7001, 0xA0, 0x20 + len(data)).ljust(0x2C, b"\0")
    out += struct.pack("<4sI2B2x4I", b"INFO", 0x60, 1, 0, rate, 0, count, 0)
    out += struct.pack("<5I", 2, 0x7100, 0x14, 0x7100, 0x28)
    for c in range(2):
        out += struct.pack("<5I", 0x1F00, 0x18 + c * len(sides[0]), 0, 0xFFFFFFFF, 0)
    out = out.ljust(0xA0, b"\0") + struct.pack("<4sI24x", b"DATA", 0x20 + len(data))
    return out + data


def banner(old, sound):
    model = bytearray(lz11_unpack(old[u32(old, 8):]))
    del model[TEXTURE + W * H * 2:]

    verts, index, slots = [], [], {}

    def quad(corners, uv):
        n = len(verts)
        verts.extend((*c, *t) for c, t in zip(corners, uv))
        index.extend((n, n + 1, n + 2, n, n + 2, n + 3))

    def colored(corners, color, face):
        slot = slots.setdefault((color, face), len(slots))
        quad(corners, [((slot * 4 + 2) / W, 1 - 4 / H)] * 4)

    for q in sign():
        colored(*q)
    for corners, color, face in quads():
        corners = [tuple(a + c * SCALE for a, c in zip(AT, p)) for p in corners]
        assert min(c[2] for c in corners) > DOT
        colored(corners, color, face)
    assert len(slots) * 4 <= W and len(verts) < 65536

    im = Image.new("RGBA", (W, H))
    d = ImageDraw.Draw(im)
    for (color, face), i in slots.items():
        d.rectangle((i * 4, 0, i * 4 + 3, 7), fill=shade(color, FACES[face][1]) + (255,))
    model[TEXTURE:TEXTURE + W * H * 2] = texture(im)

    # The new geometry goes behind the texture
    vb = b"".join(struct.pack("<5f", *v) for v in verts)
    ib = struct.pack(f"<{len(index)}H", *index)
    ib += bytes(-len(ib) % 16)
    struct.pack_into("<I", model, 0xE08, 0x1403)                            # 16 bit indices
    struct.pack_into("<II", model, INDICES - 4, len(index) * 2, len(model) - INDICES)
    model += ib
    struct.pack_into("<II", model, VERTICES - 4, len(vb), len(model) - VERTICES)
    model += vb + bytes(-len(vb) % 128)
    lo, hi = ([f(v[i] for v in verts) for i in range(3)] for f in (min, max))
    struct.pack_into("<3f", model, 0xD98, *((a + b) / 2 for a, b in zip(lo, hi)))     # bounding box
    struct.pack_into("<3f", model, 0xDC8, *(b - a for a, b in zip(lo, hi)))
    struct.pack_into("<I", model, 0x0C, len(model))
    struct.pack_into("<I", model, 0x14FC, len(model) - 0x14F8)

    out = bytearray(old[:0x88]) + lz11_pack(bytes(model))
    out += bytes(-len(out) % 16)
    struct.pack_into("<I", out, 0x84, len(out))
    return bytes(out) + sound


if __name__ == "__main__":
    icon().save(ASSETS / "icon-3ds.png")
    path = ASSETS / "banner-3ds.bnr"
    old = path.read_bytes()
    path.write_bytes(banner(old, cwav(sys.argv[1]) if len(sys.argv) > 1 else old[u32(old, 0x84):]))
