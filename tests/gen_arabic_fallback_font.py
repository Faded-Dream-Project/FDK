#!/usr/bin/env python3
"""Generate FDK's Arabic fallback test font (a small TrueType file).

A font with no GSUB features for the Arabic script and the presentation
forms in its cmap: the letters alef, beh and lam with the glyphs of
their isolated, final, initial and medial forms, the lam-alef ligatures
and shadda with fatha, which the shaper falls back on (HarfBuzz's
Arabic fallback). The glyph order is the one tests/use_regression.c
lists.

Usage: python3 tests/gen_arabic_fallback_font.py OUT.ttf
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_indic_font as base
from gen_indic_font import assemble
from gen_use_font import box

# name: (advance, contours)
GLYPHS = {
    ".notdef": box(600), "space": (300, []),
    "alef": box(600), "beh": box(600), "lam": box(600),
    "shadda": (0, [[(250, 800), (350, 800), (350, 900), (250, 900)]]),
    "fatha": (0, [[(250, 850), (350, 850), (350, 950), (250, 950)]]),
    "alef_isol": box(600), "alef_fina": box(600),
    "beh_isol": box(600), "beh_fina": box(600), "beh_init": box(600), "beh_medi": box(600),
    "lam_isol": box(600), "lam_fina": box(600), "lam_init": box(600), "lam_medi": box(600),
    "lam_alef_isol": box(900), "lam_alef_fina": box(900), "shadda_fatha": (0, [[(200, 800), (400, 800), (400, 950), (200, 950)]]),
}
ORDER = list(GLYPHS)
base.GID = {name: k for k, name in enumerate(ORDER)}

# the letter forms follow the generated table (so that a change to it
# shows in this font too)
import re
inc = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src",
                        "arabic_fallback.inc")).read()
rows = re.findall(r"\{(0x[0-9A-F]+), (0x[0-9A-F]+), (0x[0-9A-F]+), (0x[0-9A-F]+)\}, /\* U\+([0-9A-F]+)",
                  inc)
forms = {int(cp, 16): [int(a, 16), int(b, 16), int(c, 16), int(d, 16)] for a, b, c, d, cp in rows}
CMAP = {0x20: "space", 0x0651: "shadda", 0x064E: "fatha",
        0xFEFB: "lam_alef_isol", 0xFEFC: "lam_alef_fina", 0xFC60: "shadda_fatha"}
for letter, name in ((0x0627, "alef"), (0x0628, "beh"), (0x0644, "lam")):
    CMAP[letter] = name
    for form, kind in zip(forms[letter], ("init", "medi", "fina", "isol")):
        if form:
            CMAP[form] = "%s_%s" % (name, kind)


def build():
    glyphs = [(name,) + GLYPHS[name] for name in ORDER]
    return assemble(glyphs, CMAP, {})


def main():
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    return 0


if __name__ == "__main__":
    sys.exit(main())
