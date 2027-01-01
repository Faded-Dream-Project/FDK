#!/usr/bin/env python3
"""Generate FDK's complex-script test font (a small, valid TrueType file).

The shapers beyond the Indic one are tested against expectations that need
no reference (tests/use_regression.c); CI machines have no fonts for
these scripts, so the test generates this one.

Glyphs are boxes (font units, y-up, 1000 to the em), laid out in
groups by what they test:

  Hangul: the leading, vowel and final jamo (U+1100, U+1161, U+11A8 and
  the extended final U+D7CB), the syllables they compose to (U+AC00,
  U+AC01), the forms the ljmo, vjmo and tjmo features substitute the
  jamo with, the tone marks (U+302E with a width, U+302F without one);

  the Arabic-joining scripts of the USE shaper: the Sogdian letters
  aleph and beth and their isolated, final and initial forms (the
  script's isol, fina and init features), the combining dot below
  between them;

  Mongolian: the letter a, the free variation selector and the vowel
  separator, the ligatures rlig forms of a + selector;

  Khudawadi: the letter a, the vowel sign i that may not follow it;

  Sundanese: the letter nga and the consonant sign pamingkal, a mark
  by GDEF with a width of its own;

  Hebrew: alef, qamats, sheva and meteg, whose order the shaper changes;
  alef, shin, dagesh and the shin dot with the presentation forms they
  compose to (alef with dagesh, shin with dagesh and with its dot), the
  font having no mark positioning for the script;

  Arabic: beh and its forms, fatha (a mark the GPOS table attaches to
  beh), the combining grapheme joiner between two letters;

  Syriac: gamal, alaph and dalath rish, with the forms of the fin2,
  fin3 and med2 features; the abbreviation mark, whose 'stch' lookup
  multiplies it into the stretch tiles (the fixed ones 200 units wide,
  the repeating ones 90) that the shaper spreads over the word after.

Usage: python3 tests/gen_use_font.py OUT.ttf
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_indic_font as base
from gen_indic_font import (assemble, gdef, layout_table, ligature_sub, lookup, mark_base,
                            multiple_sub, single_sub)


def box(adv, top=700, bottom=0):
    return (adv, [[(50, bottom), (550, bottom), (550, top), (50, top)]])


# name: (advance, contours)
GLYPHS = {
    ".notdef": box(600),
    "space": (300, []),
    "dottedcircle": box(600),
    # Hangul
    "L": box(600), "V": box(500), "T": box(300), "Tx": box(300),
    "L_ljmo": box(600), "V_vjmo": box(500), "T_tjmo": box(300), "Tx_tjmo": box(300),
    "S": box(1100), "ST": box(1100),
    "tone_wide": box(200), "tone_zero": (0, [[(100, 800), (300, 800), (200, 900)]]),
    # Sogdian
    "sg_aleph": box(600), "sg_beth": box(600), "sg_dot": (0, [[(250, -100), (350, -100), (350, 0), (250, 0)]]),
    "sg_aleph_init": box(600), "sg_aleph_fina": box(600), "sg_aleph_isol": box(600),
    "sg_beth_init": box(600), "sg_beth_fina": box(600), "sg_beth_isol": box(600),
    # Mongolian
    "mo_a": box(600), "fvs1": (0, []), "mvs": (0, []), "mo_a_fvs": box(600), "mo_a_mvs": box(600),
    # Khudawadi
    "kh_a": box(600), "kh_i": box(300),
    # Sundanese
    "su_nga": box(600), "su_pamingkal": box(271),
    # Hebrew
    "h_alef": box(600), "h_qamats": (0, [[(200, 750), (400, 750), (400, 850), (200, 850)]]),
    "h_sheva": (0, [[(200, 850), (400, 850), (400, 950), (200, 950)]]),
    "h_meteg": (0, [[(600, 750), (700, 750), (700, 950), (600, 950)]]),
    # Arabic
    "beh": box(600), "beh_init": box(600), "beh_fina": box(600), "beh_isol": box(600),
    "fatha": (0, [[(200, 800), (400, 800), (400, 900), (200, 900)]]),
    "cgj": (0, []),
    # Syriac
    "sy_gamal": box(600), "sy_alaph": box(600), "sy_dalath": box(600),
    "sy_gamal_init": box(600), "sy_gamal_medi": box(600), "sy_gamal_fina": box(600),
    "sy_gamal_isol": box(600),
    "sy_alaph_fina": box(600), "sy_alaph_fin2": box(600), "sy_alaph_fin3": box(600),
    "sy_alaph_med2": box(600), "sy_alaph_isol": box(600),
    "sy_dalath_fina": box(600), "sy_dalath_isol": box(600),
    "sy_stch": box(500),
    "tile_f": box(200, 100, -100), "tile_r": box(90, 100, -100),
    # Hebrew presentation forms
    "h_shin": box(600), "h_dagesh": (0, [[(250, 400), (350, 400), (350, 500), (250, 500)]]),
    "h_shin_dot": (0, [[(250, 800), (350, 800), (350, 900), (250, 900)]]),
    "h_alef_dagesh": box(600), "h_shin_dagesh": box(600), "h_shin_dagesh_dot": box(600),
}

ORDER = list(GLYPHS)
GID = {name: k for k, name in enumerate(ORDER)}
# the table helpers of the Indic generator name glyphs through its map
base.GID = GID

CMAP = {
    0x20: "space", 0x25CC: "dottedcircle",
    0x1100: "L", 0x1161: "V", 0x11A8: "T", 0xD7CB: "Tx", 0xAC00: "S", 0xAC01: "ST",
    0x302E: "tone_wide", 0x302F: "tone_zero",
    0x10F30: "sg_aleph", 0x10F31: "sg_beth", 0x10F46: "sg_dot",
    0x1820: "mo_a", 0x180B: "fvs1", 0x180E: "mvs",
    0x112B0: "kh_a", 0x112E0: "kh_i",
    0x1B8D: "su_nga", 0x1BA1: "su_pamingkal",
    0x05D0: "h_alef", 0x05B8: "h_qamats", 0x05B0: "h_sheva", 0x05BD: "h_meteg",
    0x05E9: "h_shin", 0x05BC: "h_dagesh", 0x05C1: "h_shin_dot",
    0xFB30: "h_alef_dagesh", 0xFB49: "h_shin_dagesh", 0xFB2C: "h_shin_dagesh_dot",
    0x0628: "beh", 0x064E: "fatha", 0x034F: "cgj",
    0x0712: "sy_gamal", 0x0710: "sy_alaph", 0x0715: "sy_dalath",
    0x070F: "sy_stch",
}


def forms(letters, feature_forms):
    """One single-substitution lookup per form, each substituting every
    letter that has a glyph of that form."""
    lookups = []
    for form in feature_forms:
        pairs = [(n, "%s_%s" % (n, form)) for n in letters if "%s_%s" % (n, form) in GLYPHS]
        lookups.append(lookup(1, [single_sub(pairs)]))
    return lookups


def build():
    lookups = []
    scripts = {}
    features = {}

    def add(script, feature, lk):
        if feature not in features:
            features[feature] = []
        for k in lk:
            if k not in features[feature]:
                features[feature].append(k)
        scripts.setdefault(script, [])
        if feature not in scripts[script]:
            scripts[script].append(feature)

    # Hangul: the jamo of the syllables that stay jamo
    for name, pairs in ((b"ljmo", [("L", "L_ljmo")]), (b"vjmo", [("V", "V_vjmo")]),
                        (b"tjmo", [("T", "T_tjmo"), ("Tx", "Tx_tjmo")])):
        lookups.append(lookup(1, [single_sub(pairs)]))
        add(b"hang", name, [len(lookups) - 1])
    # Sogdian: the joining forms through the topographical features
    for k, name in enumerate((b"isol", b"fina", b"init", b"medi")):
        lk = forms(["sg_aleph", "sg_beth"], (name.decode(),))
        for l in lk:
            lookups.append(l)
            add(b"sogd", name, [len(lookups) - 1])
    # Mongolian: the selector ligatures
    lookups.append(lookup(4, [ligature_sub("mo_a", [(["mo_a", "fvs1"], "mo_a_fvs"),
                                                     (["mo_a", "mvs"], "mo_a_mvs")])]))
    add(b"mong", b"rlig", [len(lookups) - 1])
    # Arabic and Syriac: the joining forms
    for script, letters, names in ((b"arab", ["beh"], (b"isol", b"fina", b"init", b"medi")),
                                   (b"syrc", ["sy_gamal", "sy_alaph", "sy_dalath"],
                                    (b"isol", b"fina", b"init", b"medi", b"fin2", b"fin3", b"med2"))):
        for name in names:
            lk = forms(letters, (name.decode(),))
            for l in lk:
                lookups.append(l)
                add(script, name, [len(lookups) - 1])
    # Syriac: the stretch feature multiplies the abbreviation mark into
    # five tiles, the odd ones repeating
    lookups.append(lookup(2, [multiple_sub([("sy_stch", ["tile_f", "tile_r", "tile_f", "tile_r",
                                                     "tile_f"])])]))
    add(b"syrc", b"stch", [len(lookups) - 1])
    gsub = layout_table(scripts, features, lookups)

    gpos = layout_table({b"arab": [b"mark"]}, {b"mark": [0]}, [
        # fatha attaches to beh at (300, 700) from beh's origin and
        # (200, 800) from its own, so it sits 100 units to the right
        lookup(4, [mark_base({"fatha": (0, 200, 800)}, {"beh": [(300, 700)], "beh_fina": [(300, 700)],
                                                 "beh_init": [(300, 700)], "beh_isol": [(300, 700)]})]),
    ])

    gdef_table = gdef([GID[n] for n in ("sg_dot", "fatha", "h_qamats", "h_sheva", "h_meteg",
                                        "su_pamingkal")],
                      [GID[n] for n in ORDER if n not in ("sg_dot", "fatha", "h_qamats", "h_sheva",
                                                          "h_meteg", "su_pamingkal")],
                      [], [])
    glyphs = [(name,) + GLYPHS[name] for name in ORDER]
    return assemble(glyphs, CMAP, {b"GDEF": gdef_table, b"GSUB": gsub, b"GPOS": gpos})


def main():
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    return 0


if __name__ == "__main__":
    sys.exit(main())
