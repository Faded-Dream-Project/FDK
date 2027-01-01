#!/usr/bin/env python3
"""FDK test tool — generates src/arabic_joining.inc from the Unicode
character database's ArabicShaping.txt: the joining types of the cursive
scripts (Arabic, Syriac, NKo, Mongolian, Mandaic, Adlam, ...), the
property the contextual forms of the letters are computed from.

Every range of code points the file lists is emitted, the U
(non-joining) ones too: the file's U overrides the rule for the
characters it does not list (a non-spacing or enclosing mark or a
format character is transparent, everything else non-joining), as in
HarfBuzz's table. The Syriac letters of the joining groups ALAPH and
DALATH RISH get codes of their own ('A' and 'a'), as their forms follow
a rule of their own.

Usage: python3 tests/gen_arabic_joining.py [ArabicShaping.txt]
       (writes src/arabic_joining.inc)
"""
import os
import sys

SRC = "src/arabic_joining.inc"
UCD = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ucd", "ArabicShaping.txt")

TYPE = {"R": "R", "L": "L", "D": "D", "C": "C", "T": "T", "U": "U"}
GROUP = {"ALAPH": "A", "DALATH RISH": "a"}


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else UCD
    version = ""
    types = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("# ArabicShaping-"):
                version = line.split("-")[1].split(".txt")[0]
            if not line.strip() or line.startswith("#"):
                continue
            fields = [x.strip() for x in line.split(";")]
            # "first..last; NAME..; U; No_Joining_Group" or "first; last; NAME; U; ..."
            if ".." in fields[0]:
                first, last = fields[0].split("..")
            elif len(fields) > 1 and len(fields[1]) in (4, 5) and all(c in "0123456789ABCDEF" for c in fields[1]):
                first, last = fields[0], fields[1]
            else:
                first = last = fields[0]
            t = GROUP.get(fields[3]) if len(fields) > 3 else None
            if not t:
                t = TYPE[fields[2]]
            for cp in range(int(first, 16), int(last, 16) + 1):
                types[cp] = t
    ranges = []
    for cp in sorted(types):
        if ranges and ranges[-1][1] == cp - 1 and ranges[-1][2] == types[cp]:
            ranges[-1][1] = cp
        else:
            ranges.append([cp, cp, types[cp]])
    out = []
    out.append("/* arabic_joining.inc — the Unicode joining types of the cursive")
    out.append(" * scripts (ArabicShaping.txt): every range of code points the file")
    out.append(" * lists, U (non-joining) included, as it overrides the default below. R right-")
    out.append(" * joining, L left-joining, D dual-joining, C join-causing, T")
    out.append(" * transparent (the marks and ZWJ); A and a are the Syriac letters")
    out.append(" * of the joining groups ALAPH and DALATH RISH, right-joining letters")
    out.append(" * whose neighbours' forms follow a rule of their own. Generated from")
    out.append(" * the Unicode Character Data %s by tests/gen_arabic_joining.py; the" % version)
    out.append(" * order is the file's. */")
    out.append("static const struct { uint32_t first, last; char type; } joining_ranges[] = {")
    for first, last, t in ranges:
        out.append("    { 0x%04X, 0x%04X, '%s' }," % (first, last, t))
    out.append("};")
    out.append("")
    out.append("char fdk__joining_type(uint32_t cp)")
    out.append("{")
    out.append("    size_t lo = 0, hi = sizeof joining_ranges / sizeof joining_ranges[0];")
    out.append("    while (lo < hi) {")
    out.append("        size_t mid = (lo + hi) / 2;")
    out.append("        if (cp < joining_ranges[mid].first)")
    out.append("            hi = mid;")
    out.append("        else if (cp > joining_ranges[mid].last)")
    out.append("            lo = mid + 1;")
    out.append("        else")
    out.append("            return joining_ranges[mid].type;")
    out.append("    }")
    out.append("    /* a character the file does not list is transparent when it is a")
    out.append("     * non-spacing or enclosing mark or a format character, and")
    out.append("     * non-joining otherwise (the Hangul fillers, though ignorable,")
    out.append("     * are letters) */")
    out.append("    int gc = fdk__mark_category(cp);")
    out.append("    if (gc == 1 || gc == 3)")
    out.append("        return 'T';")
    out.append("    if (cp != 0x115F && cp != 0x1160 && fdk__is_ignorable(cp))")
    out.append("        return 'T';")
    out.append("    return 'U';")
    out.append("}")
    with open(SRC, "w") as f:
        f.write("\n".join(out) + "\n")
    print("%s: %d ranges from ArabicShaping %s" % (SRC, len(ranges), version))


if __name__ == "__main__":
    main()
