#!/usr/bin/env python3
"""FDK test tool — generates src/indic_tables.h from the Unicode data.

The Indic shaper (src/shaper_indic.c) classifies every character of the
Brahmic scripts by the Indic Syllabic Category (what it is in a syllable:
consonant, vowel sign, virama, ...) and the Indic Positional Category
(where its glyph goes relative to the base consonant), as the OpenType
devanagari-indic spec describes. This script reads the two UCD property
files and derives the table the shaper walks: the category codes and
the visual positions in the order the shaper sorts them, with the
per-script positions of the matras the spec gives (they differ between
Devanagari and Telugu, for instance) and the handful of characters the
spec classifies against the Unicode property (Ra, the dotted circle, the
Gurmukhi addak).

Regenerate with: python3 tests/gen_indic.py   (writes src/indic_tables.h)
Data: tests/ucd/IndicSyllabicCategory.txt, IndicPositionalCategory.txt,
Blocks.txt (https://www.unicode.org/Public/17.0.0/ucd/).
"""
import os

UCD = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ucd")
HDR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   "src", "indic_tables.h")

# The blocks and lone characters with Brahmic data (the rest of the
# files is Myanmar, Khmer and the symbols shared with them).
ALLOWED_SINGLES = [0x00A0, 0x25CC]
ALLOWED_BLOCKS = [
    'Basic Latin', 'Latin-1 Supplement', 'Devanagari', 'Bengali', 'Gurmukhi',
    'Gujarati', 'Oriya', 'Tamil', 'Telugu', 'Kannada', 'Malayalam', 'Myanmar',
    'Khmer', 'Vedic Extensions', 'General Punctuation',
    'Superscripts and Subscripts', 'Devanagari Extended', 'Myanmar Extended-B',
    'Myanmar Extended-A', 'Myanmar Extended-C',
]

# The syllabic categories (the Indic ones, then those of the Khmer and
# the Myanmar grammars), as the shaper's enum ICAT_*.
CATEGORIES = [
    'X', 'C', 'V', 'N', 'H', 'ZWNJ', 'ZWJ', 'M', 'SM', 'A', 'VD',
    'PLACEHOLDER', 'DOTTEDCIRCLE', 'RS', 'MPst', 'Repha', 'Ra', 'CM', 'Symbol',
    'CS', 'SMPst',
    'VAbv', 'VBlw', 'VPre', 'VPst', 'Robatic', 'Xgroup', 'Ygroup',
    'IV', 'As', 'DB', 'GB', 'MH', 'MR', 'MW', 'MY', 'PT', 'VS', 'ML',
]

CATEGORY_MAP = {
    'Other': 'X', 'Avagraha': 'Symbol', 'Bindu': 'SM',
    'Brahmi_Joining_Number': 'PLACEHOLDER', 'Cantillation_Mark': 'A',
    'Consonant': 'C', 'Consonant_Dead': 'C', 'Consonant_Final': 'CM',
    'Consonant_Head_Letter': 'C', 'Consonant_Initial_Postfixed': 'C',
    'Consonant_Killer': 'M', 'Consonant_Medial': 'CM',
    'Consonant_Placeholder': 'PLACEHOLDER', 'Consonant_Preceding_Repha': 'Repha',
    'Consonant_Prefixed': 'X', 'Consonant_Subjoined': 'CM',
    'Consonant_Succeeding_Repha': 'CM', 'Consonant_With_Stacker': 'CS',
    'Gemination_Mark': 'SM', 'Invisible_Stacker': 'H', 'Joiner': 'ZWJ',
    'Modifying_Letter': 'X', 'Non_Joiner': 'ZWNJ', 'Nukta': 'N',
    'Number': 'PLACEHOLDER', 'Number_Joiner': 'PLACEHOLDER',
    'Pure_Killer': 'M', 'Register_Shifter': 'RS', 'Syllable_Modifier': 'SM',
    'Tone_Letter': 'X', 'Tone_Mark': 'N', 'Virama': 'H', 'Visarga': 'SM',
    'Vowel': 'V', 'Vowel_Dependent': 'M', 'Vowel_Independent': 'V',
}

POSITION_MAP = {
    'Not_Applicable': 'END', 'Left': 'PRE_C', 'Top': 'ABOVE_C',
    'Bottom': 'BELOW_C', 'Right': 'POST_C',
    # a split matra takes the position of its last part
    'Bottom_And_Right': 'POST_C', 'Left_And_Right': 'POST_C',
    'Top_And_Bottom': 'BELOW_C', 'Top_And_Bottom_And_Left': 'BELOW_C',
    'Top_And_Bottom_And_Right': 'POST_C', 'Top_And_Left': 'ABOVE_C',
    'Top_And_Left_And_Right': 'POST_C', 'Top_And_Right': 'POST_C',
    'Overstruck': 'AFTER_MAIN', 'Visual_order_left': 'PRE_M',
}

# Characters the spec (or the shaping experience recorded beside each)
# classifies otherwise than the Unicode property does.
CATEGORY_OVERRIDES = {
    0xFE00: 'VS', 0xFE01: 'VS', 0xFE02: 'VS', 0xFE03: 'VS', 0xFE04: 'VS',
    0xFE05: 'VS', 0xFE06: 'VS', 0xFE07: 'VS', 0xFE08: 'VS', 0xFE09: 'VS',
    0xFE0A: 'VS', 0xFE0B: 'VS', 0xFE0C: 'VS', 0xFE0D: 'VS', 0xFE0E: 'VS',
    0xFE0F: 'VS',
    # the Myanmar spec lists them; they are not Myanmar-specific
    0x2015: 'PLACEHOLDER', 0x2022: 'PLACEHOLDER', 0x25FB: 'PLACEHOLDER',
    0x25FC: 'PLACEHOLDER', 0x25FD: 'PLACEHOLDER', 0x25FE: 'PLACEHOLDER',
    # the reph-forming consonant of each script
    0x0930: 'Ra', 0x09B0: 'Ra', 0x09F0: 'Ra', 0x0A30: 'Ra', 0x0AB0: 'Ra',
    0x0B30: 'Ra', 0x0BB0: 'Ra', 0x0C30: 'Ra', 0x0CB0: 'Ra', 0x0D30: 'Ra',
    # act like the bindus
    0x0953: 'SM', 0x0954: 'SM',
    # Gurmukhi II may follow a bindi
    0x0A40: 'MPst',
    # act like consonants
    0x0A72: 'C', 0x0A73: 'C', 0x1CF5: 'C', 0x1CF6: 'C',
    # Vedic tone marks: regular tone marks for the grammar
    0x1CE2: 'A', 0x1CE3: 'A', 0x1CE4: 'A', 0x1CE5: 'A', 0x1CE6: 'A',
    0x1CE7: 'A', 0x1CE8: 'A', 0x1CED: 'A',
    # take marks in standalone clusters, like the avagraha
    0xA8F2: 'Symbol', 0xA8F3: 'Symbol', 0xA8F4: 'Symbol', 0xA8F5: 'Symbol',
    0xA8F6: 'Symbol', 0xA8F7: 'Symbol', 0x1CE9: 'Symbol', 0x1CEA: 'Symbol',
    0x1CEB: 'Symbol', 0x1CEC: 'Symbol', 0x1CEE: 'Symbol', 0x1CEF: 'Symbol',
    0x1CF0: 'Symbol', 0x1CF1: 'Symbol',
    0x0A51: 'M',   # Gurmukhi addak: a matra-like consonant modifier
    # Grantha marks that Tamil text also uses
    0x11301: 'SM', 0x11302: 'SM', 0x11303: 'SM', 0x1133B: 'N', 0x1133C: 'N',
    0x0AFB: 'N', 0x0B55: 'N',
    0x09FC: 'PLACEHOLDER', 0x0C80: 'PLACEHOLDER', 0x0D04: 'PLACEHOLDER',
    0x25CC: 'DOTTEDCIRCLE',
    # Khmer
    0x179A: 'Ra', 0x17CC: 'Robatic', 0x17C9: 'Robatic', 0x17CA: 'Robatic',
    0x17C6: 'Xgroup', 0x17CB: 'Xgroup', 0x17CD: 'Xgroup', 0x17CE: 'Xgroup',
    0x17CF: 'Xgroup', 0x17D0: 'Xgroup', 0x17D1: 'Xgroup',
    0x17C7: 'Ygroup', 0x17C8: 'Ygroup', 0x17DD: 'Ygroup', 0x17D3: 'Ygroup',
    0x17D9: 'PLACEHOLDER',
    # Myanmar
    0x104E: 'C', 0x1004: 'Ra', 0x101B: 'Ra', 0x105A: 'Ra', 0x1032: 'A',
    0x1036: 'A', 0x103A: 'As', 0x103E: 'MH', 0x1060: 'ML', 0x103C: 'MR',
    0x103D: 'MW', 0x1082: 'MW', 0x103B: 'MY', 0x105E: 'MY', 0x105F: 'MY',
    0x1063: 'PT', 0x1064: 'PT', 0x1069: 'PT', 0x106A: 'PT', 0x106B: 'PT',
    0x106C: 'PT', 0x106D: 'PT', 0xAA7B: 'PT',
    0x1038: 'SM', 0x1087: 'SM', 0x1088: 'SM', 0x1089: 'SM', 0x108A: 'SM',
    0x108B: 'SM', 0x108C: 'SM', 0x108D: 'SM', 0x108F: 'SM', 0x109A: 'SM',
    0x109B: 'SM', 0x109C: 'SM',
    0x104A: 'PLACEHOLDER',
}
POSITION_OVERRIDES = {0x0A51: 'BELOW_C', 0x0B01: 'BEFORE_SUB'}


def read_ucd(name):
    """[(first, last, field1)] of a UCD file: comments stripped,
    ranges 'A..B; value' expanded"""
    out = []
    with open(os.path.join(UCD, name), encoding="utf-8") as f:
        for line in f:
            line = line.split("#")[0].strip()
            if not line:
                continue
            fields = [x.strip() for x in line.split(";")]
            uu = fields[0].split("..")
            out.append((int(uu[0], 16), int(uu[-1], 16), fields[1]))
    return out


def matra_position(u, pos, block):
    """where a matra of position `pos` goes in a script (the spec's
    table: the position after which it is placed)"""
    if pos == 'PRE_C':
        return 'PRE_M'
    if pos == 'POST_C':
        if block == 'Devanagari':
            return 'AFTER_SUB'
        if block in ('Telugu',):
            return 'BEFORE_SUB' if u <= 0x0C42 else 'AFTER_SUB'
        if block in ('Kannada',):
            return 'BEFORE_SUB' if u < 0x0CC3 or u > 0x0CD6 else 'AFTER_SUB'
        if block in ('Bengali', 'Gurmukhi', 'Gujarati', 'Oriya', 'Tamil', 'Malayalam'):
            return 'AFTER_POST'
        return 'AFTER_SUB'
    if pos == 'ABOVE_C':
        if block == 'Devanagari':
            return 'AFTER_SUB'
        if block == 'Gurmukhi':
            return 'AFTER_POST'
        if block == 'Gujarati':
            return 'AFTER_SUB'
        if block == 'Oriya':
            return 'AFTER_MAIN'
        if block == 'Tamil':
            return 'AFTER_SUB'
        if block in ('Telugu', 'Kannada'):
            return 'BEFORE_SUB'
        return 'AFTER_SUB'
    if pos == 'BELOW_C':
        if block == 'Devanagari':
            return 'AFTER_SUB'
        if block == 'Bengali':
            return 'AFTER_SUB'
        if block == 'Gurmukhi':
            return 'AFTER_POST'
        if block == 'Gujarati':
            return 'AFTER_POST'
        if block == 'Oriya':
            return 'AFTER_SUB'
        if block == 'Tamil':
            return 'AFTER_POST'
        if block in ('Telugu', 'Kannada'):
            return 'BEFORE_SUB'
        if block == 'Malayalam':
            return 'AFTER_POST'
        return 'AFTER_SUB'
    raise ValueError(pos)


def position_to_category(pos):
    return {'PRE_C': 'VPre', 'ABOVE_C': 'VAbv', 'BELOW_C': 'VBlw',
            'POST_C': 'VPst'}[pos]


def main():
    syllabic = {}
    for start, end, cat in read_ucd("IndicSyllabicCategory.txt"):
        for u in range(start, end + 1):
            syllabic[u] = cat
    positional = {}
    for start, end, pos in read_ucd("IndicPositionalCategory.txt"):
        for u in range(start, end + 1):
            positional[u] = pos
    blocks = {}
    for start, end, name in read_ucd("Blocks.txt"):
        for u in range(start, end + 1):
            blocks[u] = name

    data = {}
    for u, cat in syllabic.items():
        block = blocks.get(u, 'No_Block')
        if u not in ALLOWED_SINGLES and block not in ALLOWED_BLOCKS:
            continue
        cat = CATEGORY_MAP.get(cat, 'X')
        pos = POSITION_MAP.get(positional.get(u, 'Not_Applicable'), 'END')
        if cat == 'SM' and u not in positional:
            cat = 'SMPst'
        data[u] = [cat, pos, block]

    defaults = ['X', 'END', 'No_Block']
    for u, cat in CATEGORY_OVERRIDES.items():
        entry = data.get(u, list(defaults))
        entry[0] = cat
        entry[2] = blocks.get(u, 'No_Block')
        data[u] = entry

    # only these carry a position of their own; consonants and the
    # matras get theirs below
    positioned = ('CM', 'SM', 'RS', 'H', 'M', 'MPst')
    consonants = ('C', 'CS', 'Ra', 'CM', 'V', 'PLACEHOLDER', 'DOTTEDCIRCLE')
    matras = ('M', 'MPst')
    smvd = ('SM', 'SMPst', 'VD', 'A', 'Symbol')
    for u, entry in data.items():
        cat, pos, block = entry
        if cat not in positioned:
            entry[1] = 'END'
        if cat in consonants:
            entry[1] = 'BASE_C'
        elif cat in matras:
            if block.startswith('Khmer') or block.startswith('Myanmar'):
                entry[0] = position_to_category(pos)
            else:
                entry[1] = matra_position(u, pos, block)
        elif cat in smvd:
            entry[1] = 'SMVD'
        if u in POSITION_OVERRIDES:
            entry[1] = POSITION_OVERRIDES[u]

    # ranges of equal (category, position)
    ranges = []
    for u in sorted(data):
        cat, pos, _ = data[u]
        if ranges and ranges[-1][1] + 1 == u and ranges[-1][2] == cat and ranges[-1][3] == pos:
            ranges[-1][1] = u
        else:
            ranges.append([u, u, cat, pos])

    positions = ['START', 'RA_TO_BECOME_REPH', 'PRE_M', 'PRE_C', 'BASE_C', 'AFTER_MAIN',
                 'ABOVE_C', 'BEFORE_SUB', 'BELOW_C', 'AFTER_SUB', 'BEFORE_POST', 'POST_C',
                 'AFTER_POST', 'SMVD', 'END']
    with open(os.path.join(UCD, "IndicSyllabicCategory.txt"), encoding="utf-8") as f:
        version = f.readline().strip("# \n").split("-")[-1]
    lines = [
        f"/* generated by tests/gen_indic.py from the Unicode {version} data",
        " * (IndicSyllabicCategory, IndicPositionalCategory, Blocks) —",
        " * do not edit by hand; regenerate with: python3 tests/gen_indic.py",
        " */",
        "#ifndef FDK_INDIC_TABLES_H",
        "#define FDK_INDIC_TABLES_H",
        "#include <stdint.h>",
        "",
        "/* the syllabic category of a character */",
    ]
    for i, cat in enumerate(CATEGORIES):
        lines.append(f"#define ICAT_{cat} {i}")
    lines += ["", "/* the visual position in a syllable, in sorting order */"]
    for i, pos in enumerate(positions):
        lines.append(f"#define IPOS_{pos} {i}")
    lines += [
        "",
        f"/* {len(ranges)} ranges of equal category and position; a character",
        " * outside them is ICAT_X at IPOS_END */",
        "static const struct { uint32_t first, last; uint8_t cat, pos; } indic_ranges[] = {",
    ]
    row = []
    for start, end, cat, pos in ranges:
        row.append(f"{{0x{start:05X}, 0x{end:05X}, ICAT_{cat}, IPOS_{pos}}}")
        if len(row) == 3:
            lines.append("    " + ", ".join(row) + ",")
            row = []
    if row:
        lines.append("    " + ", ".join(row) + ",")
    lines += [
        "};",
        "#define FDK_INDIC_RANGES_N (int)(sizeof(indic_ranges) / sizeof((indic_ranges)[0]))",
        "",
        "#endif",
        "",
    ]
    with open(HDR, "w") as f:
        f.write("\n".join(lines))
    print(f"gen_indic: wrote src/indic_tables.h: {len(ranges)} ranges over "
          f"{len(data)} characters, {len(CATEGORIES)} categories")


if __name__ == "__main__":
    main()
