"""Turns the TTFs in tools/fonts/ into smooth fonts for the board, in firmware/include/fontdata.h.

TFT_eSPI's smooth fonts are a .vlw file: every glyph pre-drawn as a little greyscale bitmap,
where each byte says how much of that pixel the letter covers (0 none, 255 all of it). The
board blends the text colour into the background by that much, which is what makes the edges
soft. Nothing is drawn from curves on the board, so the size is fixed here, one font per size.

The .vlw bytes go into the header as one array per font, so they live in flash next to the
program and load with tft.loadFont(FONT_TITLE). Run from the repo root after changing a font,
a size or a character set:

    pip install freetype-py fonttools
    python tools/make_fonts.py
"""

import struct
from pathlib import Path

import freetype
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
FONT_DIR = ROOT / "tools" / "fonts"
OUT = ROOT / "firmware" / "include" / "fontdata.h"

# everything clean_for_screen on the server can send: printable ASCII. The space isn't drawn,
# the library moves the cursor itself
ASCII = "".join(chr(c) for c in range(0x21, 0x7F))
# the big number font only ever shows times and scores
NUMBERS = "0123456789:-."

# name in C, file, size in pixels (the em, like a CSS font-size), characters, equal-width digits
FONTS = [
    ("FONT_NUMBERS", "SpaceGrotesk-Medium.ttf", 36, NUMBERS, True),
    ("FONT_TITLE", "Inter-SemiBold.ttf", 17, ASCII, False),
    ("FONT_LABEL", "Inter-Medium.ttf", 12, ASCII, True),
    ("FONT_HEADLINE", "Inter-SemiBold.ttf", 36, ASCII, False),
    ("FONT_HEADLINE_MID", "Inter-SemiBold.ttf", 28, ASCII, False),
    ("FONT_HEADLINE_SMALL", "Inter-SemiBold.ttf", 20, ASCII, False),
]

PER_LINE = 20
VLW_VERSION = 11  # what Processing writes, the library reads it and ignores it


def tabular_glyphs(path: Path) -> dict:
    """Character to the name of its equal-width version, from the font's 'tnum' feature.

    Normal digits are different widths (a 1 is narrow), so a ticking 12:34 would shift
    sideways every second. Fonts usually ship a second set where every digit is as wide as
    the rest, but only switch to it when a program asks. FreeType doesn't, so look them up."""
    font = TTFont(path)
    cmap = font.getBestCmap()
    swaps = {}
    for record in font["GSUB"].table.FeatureList.FeatureRecord:
        if record.FeatureTag != "tnum":
            continue
        for index in record.Feature.LookupListIndex:
            for table in font["GSUB"].table.LookupList.Lookup[index].SubTable:
                table = getattr(table, "ExtSubTable", table)  # some lookups are wrapped
                swaps.update(getattr(table, "mapping", {}))
    out = {}
    for c in "0123456789:":
        if ord(c) in cmap and cmap[ord(c)] in swaps:
            out[c] = font.getGlyphID(swaps[cmap[ord(c)]])
    return out


def render(path: Path, size: int, chars: str, tabular: bool):
    face = freetype.Face(str(path))
    face.set_pixel_sizes(0, size)
    swaps = tabular_glyphs(path) if tabular else {}

    # light hinting: snaps edges to whole pixels up and down, so lines stay crisp, but leaves
    # the widths alone so the spacing between letters still looks right
    flags = freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_LIGHT

    glyphs = []
    for c in chars:
        if c in swaps:
            face.load_glyph(swaps[c], flags)
        else:
            if face.get_char_index(c) == 0:
                raise SystemExit(f"{path.name} has no '{c}'")
            face.load_char(c, flags)
        g = face.glyph
        bitmap = g.bitmap
        if bitmap.pixel_mode != freetype.FT_PIXEL_MODE_GRAY:
            raise SystemExit(f"{path.name} '{c}' didn't render in greyscale")
        # the rows can be padded, so copy them out one at a time
        pixels = bytearray()
        for row in range(bitmap.rows):
            start = row * bitmap.pitch
            pixels += bytes(bitmap.buffer[start:start + bitmap.width])
        glyphs.append({
            "code": ord(c),
            "width": bitmap.width,
            "height": bitmap.rows,
            "advance": (g.advance.x + 32) >> 6,  # 26.6 fixed point to whole pixels, rounded
            "top": g.bitmap_top,  # baseline up to the top of the bitmap
            "left": g.bitmap_left,  # cursor across to the left edge of the bitmap
            "pixels": bytes(pixels),
        })
        if bitmap.width > 255 or bitmap.rows > 255 or glyphs[-1]["advance"] > 255:
            raise SystemExit(f"{path.name} '{c}' is too big, the format stores sizes in a byte")
    return face, glyphs


def to_vlw(face, size: int, glyphs) -> bytes:
    # the tallest and deepest glyph in the set, so nothing pokes outside the line the library
    # thinks the text takes up. Except Inter's |, which stands 3 px above even the brackets:
    # counting it would push every line down for a character that almost never shows up
    ascent = max(g["top"] for g in glyphs if g["code"] != ord("|"))
    descent = max(max(g["height"] - g["top"], 0) for g in glyphs)

    # everything is a big-endian 32-bit number, the order Processing wrote them in
    out = bytearray(struct.pack(">6I", len(glyphs), VLW_VERSION, size, 0, ascent, descent))
    for g in glyphs:
        out += struct.pack(">IIIIiiI", g["code"], g["height"], g["width"], g["advance"], g["top"],
                           g["left"], 0)
    for g in glyphs:
        out += g["pixels"]

    # the names and an "anti-aliased" flag at the end. The library doesn't read them, but a
    # real .vlw has them, so the file also opens in other tools
    family = face.family_name.decode()
    postscript = face.postscript_name.decode()
    for name in (family, postscript):
        encoded = name.encode("ascii", "replace")
        out += bytes([len(encoded)]) + encoded + b"\0"
    out += b"\x01"
    return bytes(out)


def to_array(name: str, data: bytes, note: str) -> str:
    rows = []
    for i in range(0, len(data), PER_LINE):
        rows.append("    " + ", ".join(f"0x{b:02X}" for b in data[i:i + PER_LINE]) + ",")
    return f"// {note}, {len(data)} bytes\nstatic const uint8_t {name}[] PROGMEM = {{\n" + "\n".join(rows) + "\n};\n"


def main():
    parts = []
    for name, file, size, chars, tabular in FONTS:
        path = FONT_DIR / file
        face, glyphs = render(path, size, chars, tabular)
        data = to_vlw(face, size, glyphs)
        note = f"{path.stem} {size} px, {len(glyphs)} characters" + (", equal-width digits" if tabular else "")
        parts.append(to_array(name, data, note))
        print(f"{name}: {note}, {len(data)} bytes")

    header = (
        "#pragma once\n"
        "// Written by tools/make_fonts.py from the fonts in tools/fonts/, don't edit by hand.\n"
        "// Inter and Space Grotesk are under the SIL Open Font License, see tools/fonts/.\n"
        "// Only fonts.cpp includes this, so each font is in the program once\n"
        "#include <Arduino.h>\n\n"
        + "\n".join(parts)
    )
    OUT.write_text(header)
    print(f"wrote {OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
