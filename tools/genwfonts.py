#!/usr/bin/env python3
"""Writer font family: Inter Regular/Bold/Italic/BoldItalic at 8 sizes -> src/wfonts.bin (binary, included with .incbin).
Layout per font (all 4-byte aligned): u8 height, u8 ascent, u16 0, u32 bits_len, 95 x glyph_t(12 bytes), bits.
Order: style-major (0 regular, 1 bold, 2 italic, 3 bold+italic), then size index. Inter is SIL OFL licensed."""
import struct
from PIL import Image, ImageDraw, ImageFont
D = "/usr/share/fonts/opentype/inter/"
FILES = ["Inter-Regular.otf", "Inter-Bold.otf", "Inter-Italic.otf", "Inter-BoldItalic.otf"]
SIZES = [12, 13, 15, 16, 19, 24, 32, 48]        # px  (= 9, 10, 11, 12, 14, 18, 24, 36 pt at 96 dpi)
out = bytearray(b"WFNT" + struct.pack("<HH", len(FILES), len(SIZES)))
for fn in FILES:
    for px in SIZES:
        f = ImageFont.truetype(D + fn, px)
        asc, desc = f.getmetrics()
        bits, glyphs = bytearray(), []
        for code in range(32, 127):
            ch = chr(code)
            adv = int(round(f.getlength(ch)))
            x0, y0, x1, y1 = f.getbbox(ch, anchor="ls")
            w, h = max(0, x1 - x0), max(0, y1 - y0)
            off = len(bits)
            if ch != " " and w and h:
                im = Image.new("L", (w, h), 0)
                ImageDraw.Draw(im).text((-x0, -y0), ch, font=f, fill=255, anchor="ls")
                bits += im.tobytes()
            else:
                w = h = 0
            glyphs.append((w, h, x0, asc + y0, min(adv, 255), off))
        out += struct.pack("<BBHI", asc + desc, asc, 0, len(bits))
        for g in glyphs:
            out += struct.pack("<BBbbBxxxI", *g)        # w h xoff yoff adv pad(3) off  == glyph_t (12 bytes)
        out += bits
        while len(out) % 4: out += b"\0"
open("src/wfonts.bin", "wb").write(out)
print("wrote src/wfonts.bin", len(out))
