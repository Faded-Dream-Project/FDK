#!/usr/bin/env python3
"""Generate FDK's deterministic test font (a minimal, valid TrueType file).

The self-test needs pixel-exact text rendering regardless of which fonts
are installed on the machine, so it generates this tiny font: units_per_em
is 100, so at pixel_height=100 the scale is exactly 1.0 and every glyph
edge lands on a pixel boundary.

Glyphs (font units, y-up):
  gid 1 'A'  rectangle  (10,10)-(60,10)-(60,70)-(10,70)   advance 65
  gid 2 'B'  triangle   (10,10)-(60,10)-(35,70)           advance 65
  gid 3 'C'  donut: outer (10,10)-(70,70), hole (30,30)-(50,50)
             (opposite winding, nonzero rule)            advance 85
kern: 'A'|'C' = -15.

Usage: python3 tests/gen_test_font.py OUT.ttf
"""
import struct
import sys

UPEM = 100
GLYPHS = {
    # gid: list of contours (each a list of (x, y) on-curve points)
    1: [[(10, 10), (60, 10), (60, 70), (10, 70)]],
    2: [[(10, 10), (60, 10), (35, 70)]],
    3: [[(10, 10), (10, 70), (70, 70), (70, 10)],
        [(30, 30), (50, 30), (50, 50), (30, 50)]],  # hole, reversed winding
}
ADVANCES = {0: 60, 1: 65, 2: 65, 3: 85}


def be16(v):
    return struct.pack(">H", v)


def i16(v):
    return struct.pack(">h", v)


def glyf_entry(contours):
    """Encode a simple glyph: all points on-curve, i16 deltas."""
    ncont = len(contours)
    pts = [p for c in contours for p in c]
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    out = i16(ncont)
    out += i16(min(xs)) + i16(min(ys)) + i16(max(xs)) + i16(max(ys))
    end = 0
    for c in contours:
        end += len(c)
        out += be16(end - 1)
    out += be16(0)  # instructionLength
    out += b"\x01" * len(pts)  # flags: ON_CURVE, i16 deltas
    px = 0
    for p in pts:
        out += i16(p[0] - px)
        px = p[0]
    py = 0
    for p in pts:
        out += i16(p[1] - py)
        py = p[1]
    if len(out) % 2:
        out += b"\0"
    return out


def build():
    glyphs = [b"" for _ in range(4)]
    for gid, cont in GLYPHS.items():
        glyphs[gid] = glyf_entry(cont)
    offsets = [0]
    for g in glyphs:
        offsets.append(offsets[-1] + len(g))
    glyf = b"".join(glyphs)
    # short loca: values are offsets/2
    loca = b"".join(be16(o // 2) for o in offsets)
    num_glyphs = len(glyphs)

    hmtx = b"".join(be16(ADVANCES[i]) + i16(10) for i in range(num_glyphs))

    head = struct.pack(
        ">IIIIHHqqhhhhHHhhh",
        0x00010000,  # version
        0x00010000,  # fontRevision
        0,           # checkSumAdjustment
        0x5F0F3CF5,  # magicNumber
        0x0003,      # flags
        UPEM,        # unitsPerEm
        0, 0,        # created, modified
        10, 10, 70, 70,  # xMin yMin xMax yMax
        0,           # macStyle
        8,           # lowestRecPPEM
        2,           # fontDirectionHint
        0,           # indexToLocFormat (short)
        0,           # glyphDataFormat
    )
    hhea = struct.pack(
        ">IhhhHhhhhhhhhhhhH",
        0x00010000,  # version
        80, -20, 0,  # ascender, descender, lineGap
        85,          # advanceWidthMax
        10, -45, 60,  # minLSB, minRSB, xMaxExtent
        1, 0, 0,      # caret slope rise/run, caret offset
        0, 0, 0, 0,   # reserved
        0,            # metricDataFormat
        num_glyphs,   # numberOfHMetrics
    )
    maxp = struct.pack(">IH", 0x00010000, num_glyphs)

    # cmap: one format-4 subtable mapping 'A'..'C' -> gid 1..3
    seg_count = 2
    fmt4 = be16(4) + be16(32) + be16(0) + be16(seg_count * 2)
    fmt4 += be16(4) + be16(1) + be16(0)  # searchRange, entrySelector, rangeShift
    fmt4 += be16(0x0043) + be16(0xFFFF)  # endCode
    fmt4 += be16(0)                      # reservedPad
    fmt4 += be16(0x0041) + be16(0xFFFF)  # startCode
    fmt4 += i16(1 - 0x41) + i16(1)       # idDelta
    fmt4 += be16(0) + be16(0)            # idRangeOffset
    cmap = be16(0) + be16(1) + be16(3) + be16(1) + struct.pack(">I", 4 * 2 + 4) + fmt4
    # header: version, numTables, [platform 3, encoding 1, offset]

    # kern: format 0, one pair A|C = -15
    pair = be16(1) + be16(3) + i16(-15)
    sub = be16(0) + be16(14 + len(pair)) + be16(0x0001) + be16(1)
    sub += be16(2) + be16(0) + be16(0) + pair
    kern = be16(0) + be16(1) + sub

    # name: Mac records for family/subfamily
    fam = sys.argv[2] if len(sys.argv) > 2 else "FDK Test"
    sty = sys.argv[3] if len(sys.argv) > 3 else "Regular"
    strings = [(1, fam), (2, sty)]
    count = len(strings)
    storage = b""
    records = b""
    for name_id, s in strings:
        raw = s.encode()
        off = len(storage)
        storage += raw
        records += be16(1) + be16(0) + be16(0) + be16(name_id)
        records += be16(len(raw)) + be16(off)
    name = be16(0) + be16(count) + be16(6 + count * 12) + records + storage

    tables = {
        b"cmap": cmap,
        b"glyf": glyf,
        b"head": head,
        b"hhea": hhea,
        b"hmtx": hmtx,
        b"kern": kern,
        b"loca": loca,
        b"maxp": maxp,
        b"name": name,
    }
    tags = sorted(tables.keys())
    n = len(tags)
    search_range = 16
    while search_range * 2 <= n * 16:
        search_range *= 2
    header = struct.pack(">IHHHH", 0x00010000, n, search_range,
                         search_range.bit_length() - 1, n * 16 - search_range)
    offset = 12 + 16 * n
    directory = b""
    body = b""
    for tag in tags:
        data = tables[tag]
        directory += tag + struct.pack(">III", 0, offset, len(data))
        pad = (-len(data)) % 4
        body += data + b"\0" * pad
        offset += len(data) + pad
    return header + directory + body


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "fdk-test.ttf"
    data = build()
    with open(out, "wb") as f:
        f.write(data)
    print(f"generated {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
