#!/usr/bin/env python3
"""Packs a font into assets/*.bin (DS) or source/ctr/fonts/*.bin (3DS).

DS:   mkfont.py 6x12.pcf.gz font6x12.bin
      1 bit per pixel, one byte per row, most significant bit on the left.
3DS:  mkfont.py --smooth 8x13.pcf.gz font8x13.bin
      mkfont.py --smooth WxH EM Iosevka.ttf wide10x13.bin
      4 bits of coverage per pixel, first pixel in the low half of a byte.
      WxH is the cell in 800x240 mode, where pixels are twice as tall as
      wide; EM is the font size in rows.

Layout: u8 width, u8 height, u16 count, u16 codepoints[count] (sorted), glyphs.
The results are checked in; this is only needed to change fonts.
"""
import struct, sys
import freetype

args = sys.argv[1:]
smooth = args[0] == "--smooth"
if smooth:
    args = args[1:]

def wanted(cp):
    # No room for scripts that need shaping, or for private use
    return not (cp < 32 or cp > 0xFFFD or 0x0590 <= cp < 0x1E00 and not 0x10A0 <= cp < 0x1100
                or 0xE000 <= cp < 0xF900 or 0xFB1D <= cp < 0xFE20)

glyphs = {}
if len(args) == 4:                          # outline font for wide mode
    w, h = map(int, args[0].split("x"))
    em, src, dst = float(args[1]), args[2], args[3]
    face = freetype.Face(src)
    # Twice the horizontal resolution, then squeezed or stretched into the cell
    face.set_char_size(int(em * 64), int(em * 64), 144, 72)
    face.load_char("0", freetype.FT_LOAD_NO_HINTING)
    fit = w / (face.glyph.linearHoriAdvance / 65536)
    face.set_transform(freetype.Matrix(int(fit * 65536), 0, 0, 65536), freetype.Vector(0, 0))
    asc = round((h + face.size.ascender / 64 * 0.79 - em * 0.21) / 2 + em * 0.04)
    for cp, gi in face.get_chars():
        # Everything the DS knows plus box drawing and arrows; the rest is rare
        if not wanted(cp) or 0x2800 <= cp < 0x2900 or 0x1E00 > cp >= 0x10A0 or cp >= 0x2C00 and cp != 0xFFFD:
            continue
        face.load_glyph(gi, freetype.FT_LOAD_TARGET_LIGHT | freetype.FT_LOAD_FORCE_AUTOHINT)
        face.glyph.render(freetype.FT_RENDER_MODE_NORMAL)
        b, g = face.glyph.bitmap, face.glyph
        px = [[0] * w for _ in range(h)]
        for y in range(b.rows):
            for x in range(b.width):
                ty, tx = asc - g.bitmap_top + y, g.bitmap_left + x
                if 0 <= ty < h and 0 <= tx < w:
                    # Lift the mid tones: thin strokes fade on these panels
                    px[ty][tx] = round((b.buffer[y * b.pitch + x] / 255) ** 0.8 * 15)
        glyphs[cp] = px
else:
    src, dst = args
    face = freetype.Face(src)
    size = face.available_sizes[0]
    face.set_pixel_sizes(size.width, size.height)
    h, asc, w = size.height, face.size.ascender >> 6, face.size.max_advance >> 6
    for cp, gi in face.get_chars():
        if not wanted(cp):
            continue
        face.load_glyph(gi, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_MONO)
        b, g = face.glyph.bitmap, face.glyph
        px = [[0] * w for _ in range(h)]
        for y in range(b.rows):
            for x in range(b.width):
                ty, tx = asc - g.bitmap_top + y, g.bitmap_left + x
                if 0 <= ty < h and 0 <= tx < w and b.buffer[y * b.pitch + x // 8] >> (7 - x % 8) & 1:
                    px[ty][tx] = 15
        glyphs[cp] = px

def pack(px):
    out = bytearray()
    for row in px:
        if smooth:
            row = row + [0] * (len(row) % 2)
            out += bytes(row[i] | row[i + 1] << 4 for i in range(0, len(row), 2))
        else:
            out.append(sum(0x80 >> i for i, v in enumerate(row) if v))
    return bytes(out)

cps = sorted(glyphs)
with open(dst, "wb") as f:
    f.write(struct.pack("<BBH", w, h, len(cps)))
    f.write(struct.pack(f"<{len(cps)}H", *cps))
    for cp in cps:
        f.write(pack(glyphs[cp]))
print(dst, f"{w}x{h}", len(cps), "glyphs")
