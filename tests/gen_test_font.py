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
  gid 4  fallback square for every other mapped codepoint (the picker's
             latin probe must accept this font)           advance 60
cmap covers 0x21-0x3A, 'A'-'C', 0x44-0x7A. kern: 'A'|'C' = -15.
OS/2 carries weight/fsSelection derived from the style name, hhea has a
line gap so line-height math is observable.

Usage: python3 tests/gen_test_font.py OUT.ttf [family] [style] [--ui]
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
    4: [[(20, 10), (50, 10), (50, 40), (20, 40)]],
    5: [],  # space: empty outline, advance only
}
ADVANCES = {0: 60, 1: 65, 2: 65, 3: 85, 4: 60, 5: 60}

# sorted, non-overlapping segments; a "delta" segment maps cp to
# gid_start + (cp - start) (contiguous gids), an "array" segment maps
# every cp in the range to one gid through a glyphIdArray
# (idRangeOffset) — the path real fonts use for many-to-one mappings
CMAP_SEGMENTS = [
    (0x20, 0x20, "delta", 5),  # space (empty glyph, advance only)
    (0x21, 0x3A, "array", 4),  # ! # ... digits : (the picker probe chars)
    (0x41, 0x43, "delta", 1),  # A B C
    (0x44, 0x7A, "array", 4),  # D-z (F, K, a, z, ... as the square glyph)
]

# every codepoint the default-font probe asks for
PROBE = "FDKaz09 :!"


def be16(v):
    return struct.pack(">H", v)


def i16(v):
    return struct.pack(">h", v)


def be32(v):
    return struct.pack(">I", v)


def glyf_entry(contours):
    """Encode a simple glyph: all points on-curve, i16 deltas."""
    ncont = len(contours)
    if ncont == 0:  # e.g. the space glyph: no outline, no bbox
        return i16(0) + i16(0) * 4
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


def build_os2(style):
    bold = "bold" in style.lower()
    italic = "italic" in style.lower() or "oblique" in style.lower()
    weight = 700 if bold else 400
    fs_sel = (0x01 if italic else 0) | (0x20 if bold else 0)
    if not fs_sel:
        fs_sel = 0x40  # REGULAR
    os2 = be16(1)              # version 1
    os2 += i16(500)            # xAvgCharWidth
    os2 += be16(weight)        # usWeightClass
    os2 += be16(5)             # usWidthClass (normal)
    os2 += be16(0)             # fsType
    os2 += b"\x00" * 20        # sub/superscript, strikeout
    os2 += i16(0)              # sFamilyClass
    os2 += b"\x02" + b"\x00" * 9   # panose: familyType 2 = text
    os2 += be32(0) * 4         # ulUnicodeRange1-4
    os2 += b"FDKT"             # achVendID
    os2 += be16(fs_sel)        # fsSelection
    os2 += be16(0x21)          # usFirstCharIndex
    os2 += be16(0x7A)          # usLastCharIndex
    os2 += i16(80)             # sTypoAscender
    os2 += i16(-20)            # sTypoDescender
    os2 += i16(20)             # sTypoLineGap
    os2 += be16(80)            # usWinAscent
    os2 += be16(20)            # usWinDescent
    assert len(os2) == 78
    return os2


# the Thai fixture (--thai): the script's characters on the test font's
# glyphs — the consonants and the above-base marks on glyph 1, sara u
# and sara uu (U+0E38, U+0E39: spacing marks the legacy-Thai fallback
# shifts after a non-consonant) on glyph 2, the other marks on glyph 4.
# No GSUB, no PUA glyphs: the shaper takes its legacy-Thai path and
# must leave the characters on these glyphs (tests/thai_regression.c)
THAI_SEGMENTS = [
    (0x0E01, 0x0E37, "array", 1),
    (0x0E38, 0x0E39, "array", 2),
    (0x0E3A, 0x0E4E, "array", 4),
]


def build(fam="FDK Test", sty="Regular", ui=False, cff=False, thai=False):
    # Keep the pixel-reference font unchanged. UI probes need taller
    # line metrics and ink for their Hebrew, Arabic and Cyrillic rows.

    glyphs = [b"" for _ in range(6)]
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
        *((93, -24, 0) if ui else (80, -20, 20)),  # ascent, descent, gap
        85,          # advanceWidthMax
        10, -45, 60,  # minLSB, minRSB, xMaxExtent
        1, 0, 0,      # caret slope rise/run, caret offset
        0, 0, 0, 0,   # reserved
        0,            # metricDataFormat
        num_glyphs,   # numberOfHMetrics
    )
    maxp = struct.pack(">IH", 0x00010000, num_glyphs)

    # cmap: format 4 with delta and glyphIdArray (idRangeOffset) segments
    segs = CMAP_SEGMENTS
    if ui:
        segs = segs + [(0x400, 0x52F, "array", 4),
                       (0x590, 0x5FF, "array", 3),  # full-height Hebrew outlines
                       (0x600, 0x6FF, "array", 4),
                       (0x6F22, 0x6F22, "array", 4),
                       (0xFE70, 0xFEFF, "array", 4)]
    if thai:
        segs = segs + THAI_SEGMENTS
    seg_count = len(segs) + 1  # + 0xFFFF sentinel segment
    sr = 2
    while sr * 2 <= seg_count * 2:
        sr *= 2
    end_codes = b"".join(be16(e) for _, e, _, _ in segs) + be16(0xFFFF)
    start_codes = b"".join(be16(s) for s, _, _, _ in segs) + be16(0xFFFF)
    def build(delta_values, range_values):
        f = be16(4) + be16(0) + be16(0) + be16(seg_count * 2)
        f += be16(sr) + be16(sr.bit_length() - 1)
        f += be16(seg_count * 2 - sr)
        f += end_codes + be16(0) + start_codes
        f += delta_values + range_values
        return f

    # delta segments: gid = cp + delta; array segments: gid = array[k]
    delta_vals = b""
    for s, e, kind, gid in segs:
        delta_vals += i16(gid - s) if kind == "delta" else i16(0)
    delta_vals += be16(1)  # sentinel: 0xFFFF + 1 -> .notdef

    # glyphIdArray chunks, appended after the idRangeOffset array
    chunks = []
    for i, (s, e, kind, gid) in enumerate(segs):
        if kind == "array":
            chunks.append((i, s, e, be16(gid) * (e - s + 1)))
    fmt4 = build(delta_vals, b"")  # length probe: arrays first
    arrays_off = 16 + 8 * seg_count  # glyphIdArray starts right after
    range_vals = b""
    pos = arrays_off
    chunk_pos = {}
    for i, s, e, data in chunks:
        chunk_pos[i] = pos
        pos += len(data)
    for i, (s, e, kind, gid) in enumerate(segs):
        if kind == "array":
            # byte offset from &idRangeOffset[i] to this chunk
            range_vals += be16(chunk_pos[i] - (16 + 6 * seg_count + 2 * i))
        else:
            range_vals += be16(0)
    range_vals += be16(0)  # sentinel
    fmt4 = build(delta_vals, range_vals)
    for i, s, e, data in chunks:
        fmt4 += data
    fmt4 = fmt4[:2] + be16(len(fmt4)) + fmt4[4:]  # real length
    cmap = be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + fmt4

    # kern: format 0, one pair A|C = -15
    pair = be16(1) + be16(3) + i16(-15)
    sub = be16(0) + be16(14 + len(pair)) + be16(0x0001) + be16(1)
    sub += be16(2) + be16(0) + be16(0) + pair
    kern = be16(0) + be16(1) + sub

    # name: Mac records for family/subfamily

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

    os2 = build_os2(sty)

    tables = {
        b"OS/2": os2,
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
    if cff:
        # Minimal Type 2 fixture. The caller pushes the sides and a
        # biased global subroutine index. The subroutine consumes the
        # shared operands with rlineto and returns to endchar.
        def index(items):
            pos = 1
            offsets = [pos]
            for item in items:
                pos += len(item)
                offsets.append(pos)
            return be16(len(items)) + bytes([1, *offsets]) + b"".join(items)

        prefix = bytes([1, 0, 4, 1]) + index([b"FDKTest"])
        subrs = be16(0) + index([bytes([5, 11])])
        char_offset = len(prefix) + len(index([bytes(4)])) + len(subrs)
        top = index([bytes([28]) + be16(char_offset) + bytes([17])])
        box = bytes([239, 239, 21, 248, 136, 139, 139, 248, 136, 252, 136, 139, 32, 29, 14])
        tables[b"CFF "] = prefix + top + subrs + index([bytes([14])] + [box] * 5)
        tables[b"maxp"] = be32(0x00005000) + be16(num_glyphs)
        del tables[b"glyf"], tables[b"loca"]
    tags = sorted(tables.keys())
    n = len(tags)
    search_range = 16
    while search_range * 2 <= n * 16:
        search_range *= 2
    header = struct.pack(">IHHHH", 0x4F54544F if cff else 0x00010000, n, search_range,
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

    data = header + directory + body
    # sanity: every probe codepoint must map to a real glyph
    for ch in PROBE:
        cp = ord(ch)
        assert any(s <= cp <= e for s, e, _, _ in CMAP_SEGMENTS), \
            f"probe {ch!r} unmapped"
    return data


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "fdk-test.ttf"
    data = build(*[arg for arg in sys.argv[2:] if arg not in ("--ui", "--thai")],
                 ui="--ui" in sys.argv, thai="--thai" in sys.argv)
    with open(out, "wb") as f:
        f.write(data)
    print(f"generated {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
