#!/usr/bin/env python3
"""FDK test tool — generates src/script_ranges.inc from the Unicode
character database's Scripts.txt and PropertyValueAliases.txt: the
ranges of code points of every script with its ISO 15924 code, by which
the text's script is found (the first character that belongs to a
script, as HarfBuzz guesses it; the Common and Inherited characters
belong to none). Scripts that share a code point range are merged into
one entry per script.

Usage: python3 tests/gen_scripts.py  (writes src/script_ranges.inc)
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = "src/script_ranges.inc"


def main():
    iso = {}
    with open(os.path.join(HERE, "ucd", "PropertyValueAliases.txt"), encoding="utf-8") as f:
        for line in f:
            if line.startswith("sc ;"):
                fields = [x.strip() for x in line.split(";")]
                iso[fields[2]] = fields[1]
    ranges = []
    version = ""
    with open(os.path.join(HERE, "ucd", "Scripts.txt"), encoding="utf-8") as f:
        for line in f:
            if line.startswith("# Scripts-"):
                version = line.split("-")[1].split(".txt")[0].strip()
            line = line.split("#")[0].strip()
            if not line:
                continue
            r, name = [x.strip() for x in line.split(";")]
            if name in ("Common", "Inherited", "Unknown", "Zzzz"):
                continue
            if ".." in r:
                a, b = r.split("..")
            else:
                a = b = r
            ranges.append((int(a, 16), int(b, 16), iso[name]))
    # merge neighbours of one script
    merged = []
    for a, b, code in sorted(ranges):
        if merged and merged[-1][2] == code and merged[-1][1] + 1 >= a:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b, code])
    out = []
    out.append("/* script_ranges.inc — the script of a code point: every range of")
    out.append(" * code points of a script other than Common and Inherited, with the")
    out.append(" * script's ISO 15924 code, by which the shaper of a text is chosen")
    out.append(" * (the first character that belongs to a script). Generated from the")
    out.append(" * Unicode Character Data %s (Scripts.txt, PropertyValueAliases.txt) by" % version)
    out.append(" * tests/gen_scripts.py; the order is by code point. */")
    out.append("static const struct { uint32_t first, last, iso; } script_ranges[] = {")
    col = 0
    line = "   "
    for a, b, code in merged:
        item = " { 0x%05X, 0x%05X, ISO('%s', '%s', '%s', '%s') }," % (
            a, b, code[0], code[1], code[2], code[3])
        if col == 2:
            out.append(line)
            line = "   "
            col = 0
        line += item
        col += 1
    if col:
        out.append(line)
    out.append("};")
    with open(SRC, "w") as f:
        f.write("\n".join(out) + "\n")
    print("%s: %d ranges, %d scripts, Unicode %s" % (SRC, len(merged), len(set(r[2] for r in merged)), version))


if __name__ == "__main__":
    main()
