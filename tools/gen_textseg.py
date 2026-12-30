#!/usr/bin/env python3
"""Generate src/textseg_tables.inc from the Unicode character database.

The tables feed the text segmentation of src/textseg.c: the line
breaking classes (UAX #14), the grapheme cluster and word break
classes (UAX #29), the scripts (UAX #24), and the few binary
properties the rules need (Extended_Pictographic, East Asian width,
initial and final punctuation, spacing marks, Indic conjunct break).

    python3 tools/gen_textseg.py <ucd directory>

The directory holds the files of one Unicode version (16.0.0 when this
was written) from https://www.unicode.org/Public/<version>/ucd/:
LineBreak.txt, auxiliary/GraphemeBreakProperty.txt,
auxiliary/WordBreakProperty.txt, emoji/emoji-data.txt,
DerivedCoreProperties.txt, Scripts.txt, EastAsianWidth.txt,
extracted/DerivedGeneralCategory.txt and PropertyValueAliases.txt.
The file is written next to this script's ../src; the version is
recorded in it. Run the conformance client afterwards
(tests/clients/textseg_conformance.c) against the *Test.txt files.
"""
import os
import sys

CLASSES_LB = [
    "XX", "AI", "AK", "AL", "AP", "AS", "B2", "BA", "BB", "BK", "CB", "CJ", "CL",
    "CM", "CP", "CR", "EB", "EM", "EX", "GL", "H2", "H3", "HL", "HY", "ID", "IN",
    "IS", "JL", "JT", "JV", "LF", "NL", "NS", "NU", "OP", "PO", "PR", "QU", "RI",
    "SA", "SG", "SP", "SY", "VF", "VI", "WJ", "ZW", "ZWJ",
]
CLASSES_GCB = [
    "Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator",
    "Prepend", "SpacingMark", "L", "V", "T", "LV", "LVT", "ExtPict",
]
CLASSES_WB = [
    "Other", "CR", "LF", "Newline", "Extend", "ZWJ", "Regional_Indicator",
    "ALetter", "Numeric", "Katakana", "Hebrew_Letter", "Single_Quote",
    "Double_Quote", "MidNumLet", "MidLetter", "MidNum", "ExtendNumLet",
    "WSegSpace", "Format",
]
FLAGS = {"Extended_Pictographic": 1, "WIDE": 2, "PI": 4, "PF": 8, "MARK": 16, "UNASSIGNED": 32}
INCB = {"Extend": 1, "Linker": 2, "Consonant": 4}


def parse(path, wanted=None, field=1):
    """{value: [(lo, hi), ...]} from a ';'-separated UCD file."""
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = [p.strip() for p in line.split(";")]
            value = parts[field]
            if wanted is not None and value not in wanted:
                continue
            rng = parts[0].split("..")
            lo = int(rng[0], 16)
            hi = int(rng[1], 16) if len(rng) > 1 else lo
            out.setdefault(value, []).append((lo, hi))
    return out


def ranges_to_map(ranges):
    m = {}
    for lo, hi in ranges:
        for cp in range(lo, hi + 1):
            m[cp] = True
    return m


def class_table(pairs, classes):
    """ranges with the class index, neighbours with the same class merged"""
    rows = []
    for value, ranges in pairs:
        if value not in classes:
            sys.exit(f"unknown class {value}")
        for lo, hi in ranges:
            rows.append((lo, hi, classes.index(value)))
    return merge(rows)


def merge(rows):
    rows.sort()
    out = []
    for lo, hi, v in rows:
        if out and out[-1][2] == v and out[-1][1] + 1 == lo:
            out[-1] = (out[-1][0], hi, v)
        else:
            out.append((lo, hi, v))
    return out


def flags_table(d, aliases):
    """one range table with OR-ed flag bits"""
    eaw = parse(os.path.join(d, "EastAsianWidth.txt"), {"W", "F", "H"})
    wide = ranges_to_map(eaw.get("W", []) + eaw.get("F", []) + eaw.get("H", []))
    gc_all = parse(os.path.join(d, "extracted", "DerivedGeneralCategory.txt"))
    gc = {k: v for k, v in gc_all.items() if k in ("Pi", "Pf", "Mn", "Mc")}
    pict = ranges_to_map(parse(os.path.join(d, "emoji", "emoji-data.txt"), {"Extended_Pictographic"}).get("Extended_Pictographic", []))
    bits = {}
    for cp in wide:
        bits[cp] = bits.get(cp, 0) | FLAGS["WIDE"]
    for cp in ranges_to_map(gc.get("Pi", [])):
        bits[cp] = bits.get(cp, 0) | FLAGS["PI"]
    for cp in ranges_to_map(gc.get("Pf", [])):
        bits[cp] = bits.get(cp, 0) | FLAGS["PF"]
    for cp in ranges_to_map(gc.get("Mn", []) + gc.get("Mc", [])):
        bits[cp] = bits.get(cp, 0) | FLAGS["MARK"]
    for cp in pict:
        bits[cp] = bits.get(cp, 0) | FLAGS["Extended_Pictographic"]
    for cp in ranges_to_map(gc_all.get("Cn", [])):
        bits[cp] = bits.get(cp, 0) | FLAGS["UNASSIGNED"]
    rows = merge([(cp, cp, v) for cp, v in bits.items()])
    return rows


def emit(name, rows, f, value_width):
    f.write(f"static const fdk_seg_range{value_width} {name}[] = {{\n")
    line = "   "
    for lo, hi, v in rows:
        piece = f" {{{lo:#x},{hi:#x},{v}}},"
        if len(line) + len(piece) > 100:
            f.write(line + "\n")
            line = "   "
        line += piece
    if line.strip():
        f.write(line + "\n")
    f.write("};\n")
    f.write(f"#define {name.upper().replace('FDK_', 'FDK_', 1)}_N (sizeof {name} / sizeof {name}[0])\n\n")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    d = sys.argv[1]
    version = "0"
    with open(os.path.join(d, "LineBreak.txt"), encoding="utf-8") as f:
        for line in f:
            if line.startswith("# LineBreak-"):
                version = line.split("-")[1].split(".txt")[0].strip()
    vmajor, vminor = version.split(".")[:2]
    vnum = f"0x{int(vmajor):02x}{int(vminor):02x}"

    lb = class_table(parse(os.path.join(d, "LineBreak.txt")).items(), CLASSES_LB)
    gcb = class_table(parse(os.path.join(d, "auxiliary", "GraphemeBreakProperty.txt")).items(), CLASSES_GCB)
    wb = class_table(parse(os.path.join(d, "auxiliary", "WordBreakProperty.txt")).items(), CLASSES_WB)

    # scripts: index into the four-letter code table
    scripts = parse(os.path.join(d, "Scripts.txt"))
    alias = {}
    with open(os.path.join(d, "PropertyValueAliases.txt"), encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            parts = [p.strip() for p in line.split(";")]
            if len(parts) >= 3 and parts[0] == "sc":
                alias[parts[2]] = parts[1]
    names = sorted(scripts, key=lambda s: (s not in ("Common", "Inherited"), s))
    codes = [alias[n] for n in names]
    srows = merge([(lo, hi, names.index(n)) for n, ranges in scripts.items() for lo, hi in ranges])

    # the InCB value is the third field: "094D          ; InCB ; Linker"
    incb = {}
    with open(os.path.join(d, "DerivedCoreProperties.txt"), encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            parts = [p.strip() for p in line.split(";")]
            if len(parts) >= 3 and parts[1] == "InCB" and parts[2] in INCB:
                rng = parts[0].split("..")
                lo = int(rng[0], 16)
                hi = int(rng[1], 16) if len(rng) > 1 else lo
                incb.setdefault(parts[2], []).append((lo, hi))
    incb_rows = merge([(lo, hi, INCB[v]) for v, ranges in incb.items() for lo, hi in ranges])

    flags = flags_table(d, alias)

    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "textseg_tables.inc")
    with open(out, "w", encoding="utf-8") as f:
        f.write(f"""/* generated by tools/gen_textseg.py from the Unicode {version} character
 * database — do not edit by hand; regenerate with
 *     python3 tools/gen_textseg.py <directory of the UCD files>
 * The tables are sorted, disjoint ranges; a lookup is a binary search
 * (fdk__seg_lookup). A code point in no range of a table has the
 * class 0 (XX for line breaks, Other for the cluster breaks,
 * Common for scripts, no flag).
 */
#ifndef FDK_TEXTSEG_TABLES_INC
#define FDK_TEXTSEG_TABLES_INC
#include <stdint.h>

typedef struct {{ uint32_t lo, hi; uint8_t v; }} fdk_seg_range8;
typedef struct {{ uint32_t lo, hi; uint16_t v; }} fdk_seg_range16;

#define FDK_TEXTSEG_UNICODE_VERSION {vnum}

""")
        f.write("/* Line_Break classes (UAX #14) */\n")
        for i, c in enumerate(CLASSES_LB):
            f.write(f"#define FDK_LB_{c} {i}\n")
        f.write("\n")
        emit("fdk_lb_ranges", lb, f, 8)
        f.write("/* Grapheme_Cluster_Break classes (UAX #29) */\n")
        for i, c in enumerate(CLASSES_GCB):
            f.write(f"#define FDK_GCB_{c.upper()} {i}\n")
        f.write("\n")
        emit("fdk_gcb_ranges", gcb, f, 8)
        f.write("/* Word_Break classes (UAX #29) */\n")
        for i, c in enumerate(CLASSES_WB):
            f.write(f"#define FDK_WB_{c.upper()} {i}\n")
        f.write("\n")
        emit("fdk_wb_ranges", wb, f, 8)
        f.write("/* Scripts (UAX #24): ISO 15924 codes, the range value indexes them */\n")
        f.write(f"static const char fdk_script_codes[][%d] = {{" % 5)
        line = " "
        for c in codes:
            piece = f' "{c}",'
            if len(line) + len(piece) > 100:
                f.write(line + "\n ")
                line = " "
            line += piece
        f.write(line + " };\n")
        f.write(f"#define FDK_SCRIPT_COUNT {len(codes)}\n")
        f.write(f"#define FDK_SCRIPT_COMMON {names.index('Common')}\n")
        f.write(f"#define FDK_SCRIPT_INHERITED {names.index('Inherited')}\n\n")
        emit("fdk_script_ranges", srows, f, 16)
        f.write("/* Indic conjunct break (UAX #29 GB9c): 1 Extend, 2 Linker, 4 Consonant */\n")
        emit("fdk_incb_ranges", incb_rows, f, 8)
        f.write("/* flags: 1 Extended_Pictographic, 2 East Asian width F/W/H, 4 Pi, 8 Pf,\n"
                " * 16 a spacing or combining mark (Mn, Mc), 32 unassigned (Cn) */\n")
        emit("fdk_textseg_flag_ranges", flags, f, 8)
        f.write("#endif\n")
    print(f"{out}: {len(lb)} line-break, {len(gcb)} grapheme, {len(wb)} word, "
          f"{len(srows)} script, {len(incb_rows)} conjunct, {len(flags)} flag ranges; "
          f"{len(codes)} scripts; Unicode {version}")


if __name__ == "__main__":
    main()
