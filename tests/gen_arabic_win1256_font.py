#!/usr/bin/env python3
"""Generate a font laid out like the Windows-1256 Arabic fonts of Windows
(Traditional Arabic, Simplified Arabic and their kin) for
tests/win1256_regression.c: no GSUB, GPOS or GDEF, the glyphs numbered
after the code page (alef 199, lam 225, alef maksura 236, yeh 237, sukun
250, the other letters and the marks at the glyph numbers HarfBuzz's
Windows-1256 table names) and the positional forms and ligatures at the
glyph numbers of that table (src/arabic_win1256.inc). Every glyph is a
box whose size and advance vary with its number, so a wrong glyph shows
in the advances too.

A second output makes a font that misses one of the five detection
glyphs (sukun at 251): it is not taken for a Windows-1256 font.

Usage: python3 tests/gen_arabic_win1256_font.py OUT.ttf [OUT_UNDETECTED.ttf]
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_vargpos_font import box_glyph, sfnt  # noqa: E402

N_GLYPHS = 512
UPEM = 1000

# the characters and the glyphs the font's cmap gives them: the letters
# of the tables (the dual-joining ones and the right-joining alefs), the
# right-joining letters without a table entry, the vowel marks and shadda
# the glyphs are assigned by the forms the table gives them: glyphs with
# initial, medial and final forms to the letters that have all three,
# glyphs with initial and medial forms only (their final form is the
# glyph itself) to letters whose isolated and final shapes coincide,
# the four alefs (the lam-alef ligatures' components) to the glyphs
# HarfBuzz's detection and ligature table name, and the right-joining
# letters without forms to glyphs the table does not touch
CMAP = {
    0x20: 1,
    0x0622: 194, 0x0623: 195, 0x0625: 197, 0x0627: 199,
    0x0626: 198, 0x0628: 200, 0x062A: 202, 0x062B: 203,
    0x062C: 201, 0x062D: 204, 0x062E: 205, 0x0637: 206,
    0x062F: 207, 0x0631: 209, 0x0633: 211, 0x0634: 212, 0x0635: 213, 0x0636: 214,
    0x0639: 218, 0x063A: 219, 0x0641: 221, 0x0642: 222, 0x0643: 223,
    0x0644: 225, 0x0645: 227, 0x0646: 228, 0x0647: 229,
    0x0648: 231, 0x0629: 232, 0x0624: 233,
    0x0649: 236, 0x064A: 237,
    0x064E: 243, 0x064F: 245, 0x0650: 246, 0x0651: 248, 0x0652: 250,
}


def cmap():
    segs = sorted(CMAP.items())
    # one segment per character (idDelta carries the glyph)
    n = len(segs)
    sr = 2
    while sr * 2 <= n * 2:
        sr *= 2
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(sr)
           + be16(sr.bit_length() - 2) + be16(2 * n - sr))
    sub += b"".join(be16(e) for e, _ in segs)
    sub += be16(0)
    sub += b"".join(be16(s) for s, _ in segs)
    sub += b"".join(be16((g - s) & 0xFFFF) for s, g in segs)
    sub += b"".join(be16(0) for _ in segs)
    return be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def advance(gid):
    return 300 if gid == 1 else 400 + (gid % 7) * 50


def build(sukun=250):
    CMAP[0x0652] = sukun
    glyphs = [b""]  # .notdef
    glyphs.append(b"")  # the space
    for gid in range(2, N_GLYPHS):
        w = 100 + gid % 400
        h = 100 + (gid * 3) % 600
        glyphs.append(box_glyph((0, 0, w, h)))
    glyf = b"".join(glyphs)
    loca = []
    at = 0
    for g in glyphs:
        loca.append(at)
        at += len(g)
    loca.append(at)
    assert all(len(g) % 2 == 0 for g in glyphs)
    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0x000B) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 0, 0, 500, 700)
            + be16(0) + be16(8) + be16(2) + be16(0) + be16(0))
    hhea = (be32(0x00010000) + struct.pack(">hhh", 800, -200, 0) + be16(600)
            + struct.pack(">hhh", 0, 0, 500) + struct.pack(">hhh", 1, 0, 0)
            + b"\0" * 8 + be16(0) + be16(N_GLYPHS))
    hmtx = b"".join(be16(advance(g)) + struct.pack(">h", 0) for g in range(N_GLYPHS))
    maxp = be32(0x00010000) + be16(N_GLYPHS) + b"\0" * 26
    tables = {
        b"cmap": cmap(), b"glyf": glyf, b"head": head, b"hhea": hhea, b"hmtx": hmtx,
        b"loca": b"".join(be16(o // 2) for o in loca), b"maxp": maxp,
    }
    return sfnt(tables)


def main():
    if len(sys.argv) not in (2, 3):
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    if len(sys.argv) == 3:
        with open(sys.argv[2], "wb") as f:
            f.write(build(251))
    return 0


if __name__ == "__main__":
    sys.exit(main())
