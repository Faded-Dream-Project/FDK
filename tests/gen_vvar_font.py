#!/usr/bin/env python3
"""Generate FDK's vertical-metrics fixture: a variable TrueType font with
vhea/vmtx, VORG, VVAR and HVAR, two axes, for tests/vvar_regression.c.

Glyphs (units per em 1000): 0 .notdef (empty), then four boxes of
different heights:
  gid 1 'A'  x 0..500   y 0..700     hmtx 600   vmtx 1000, tsb 100
  gid 2 'B'  x 0..600   y -100..800  hmtx 700   vmtx 1100, tsb 200
  gid 3 'C'  x 0..700   y 50..900    hmtx 800   tsb 50 (short)
  gid 4 'D'  x 0..800   y 0..1000    hmtx 900   tsb 0 (short)
numberOfLongVerMetrics is 3 (glyphs 0 to 2): glyphs 3 and 4 take the
last long advance, 1100. VORG: defaultVertOriginY 880, pairs (2, 900)
and (3, 950).

Axes: wght 400..900 (default 400) and wdth 75..100 (default 100). The
variation store of VVAR has two data subtables (outer 0 and 1) over three
regions: R0 = wght at its maximum (scalar n), R1 = wdth at its minimum
(scalar -n), R2 = both. The delta sets (rows):
  outer 0: row 0 advance of gid 1 +200 at R0; row 1 origin of gid 1 -50
           at R0; row 2 tsb of gid 1 +10 at R0; row 3 advance of gid 3
           -100 at R0; row 4 advance of gid 4 +50 at R2; row 5 nothing
  outer 1: row 0 advance of gid 2 +300 at R1; row 1 origin of gid 2 +40
           at R1
The maps (DeltaSetIndexMap): advances in format 1 (32-bit count, 2-byte
entries: outer in the upper bits), tsb and origins in format 0 (16-bit
count, 1-byte entries):
  advance: gid 1 -> (0, 0), gid 2 -> (1, 0), gid 3 -> (0, 3), gid 4 -> (0, 4)
  tsb:      gid 1 -> (0, 2), the rest -> (0, 5)
  origin:   gid 1 -> (0, 1), gid 2 -> (1, 1), the rest -> (0, 5)
(glyph 0 is the first entry of each: no delta)
HVAR: gid 1 +100 at R0 and gid 2 +60 at R1 through its own store (so the
horizontal advance, and half of it the origin's x, move too).

The ideographs U+4E00..U+4E03 map to the same glyphs as 'A'..'D', for
the vertical writing of the paragraph (upright characters).

Usage: python3 tests/gen_vvar_font.py OUT.ttf
"""
import struct
import sys

UPEM = 1000
N_GLYPHS = 5
N_AXES = 2


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def f2dot14(v):
    return be16(int(round(v * 16384)) & 0xFFFF)


def sfnt(tables):
    tags = sorted(tables)
    n = len(tags)
    sr = 16
    while sr * 2 <= n * 16:
        sr *= 2
    header = struct.pack(">IHHHH", 0x00010000, n, sr, sr.bit_length() - 1, n * 16 - sr)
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


def cmap():
    segs = [(0x20, 0x20, 0), (0x41, 0x44, 1), (0x4E00, 0x4E03, 1), (0xFFFF, 0xFFFF, 0)]
    n = len(segs)
    sr = 2
    while sr * 2 <= n * 2:
        sr *= 2
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(sr)
           + be16(sr.bit_length() - 2) + be16(2 * n - sr))
    sub += b"".join(be16(e) for _, e, _ in segs)
    sub += be16(0)
    sub += b"".join(be16(s) for s, _, _ in segs)
    sub += b"".join(be16(g - s) for s, _, g in segs)
    sub += b"".join(be16(0) for _ in segs)
    return be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub


def box(xmax, ymin, ymax):
    # one contour, four on-curve points from (0, 0)-ish: x 0..xmax, y ymin..ymax
    return (struct.pack(">hhhhh", 1, 0, ymin, xmax, ymax) + be16(3) + be16(0)
            + bytes([1, 1, 1, 1]) + struct.pack(">hhhh", 0, xmax, 0, -xmax)
            + struct.pack(">hhhh", ymin, 0, ymax - ymin, 0))


def glyph_data():
    # .notdef: empty, then the four boxes
    return b"", box(500, 0, 700), box(600, -100, 800), box(700, 50, 900), box(800, 0, 1000)


def build():
    boxes = glyph_data()
    glyf = b"".join(boxes)
    at = 0
    loca = []
    for g in boxes:
        loca.append(at)
        at += len(g)
    loca.append(at)
    # the offsets are even: every glyph is padded to two bytes
    assert all(len(g) % 2 == 0 for g in boxes)

    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0x000B) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 0, -100, 800, 1000)
            + be16(0) + be16(8) + be16(2) + be16(0) + be16(0))
    hhea = (be32(0x00010000) + struct.pack(">hhh", 800, -200, 0) + be16(900)
            + struct.pack(">hhh", 0, 0, 800) + struct.pack(">hhh", 1, 0, 0)
            + b"\0" * 8 + be16(0) + be16(5))
    hmtx = b"".join(be16(a) + struct.pack(">h", 0) for a in (600, 600, 700, 800, 900))
    # vhea: ascender, descender, line gap, advance height max, min top side
    # bearing, min bottom side bearing, y max extent, caret slope, ... and
    # numberOfLongVerMetrics at offset 34
    vhea = (be32(0x00010000) + struct.pack(">hhh", 880, -120, 0) + be16(1300)
            + struct.pack(">hhh", 50, -100, 1000) + struct.pack(">hhh", 1, 0, 0)
            + b"\0" * 8 + be16(0) + be16(3))
    # three long metrics (advance, top side bearing), then the short ones
    vmtx = (be16(1000) + struct.pack(">h", 880) + be16(1000) + struct.pack(">h", 100)
            + be16(1100) + struct.pack(">h", 200) + struct.pack(">h", 50) + struct.pack(">h", 0))
    vorg = (be16(1) + be16(0) + struct.pack(">h", 880) + be16(2) + be16(2) + struct.pack(">h", 900)
            + be16(3) + struct.pack(">h", 950))
    maxp = be32(0x00010000) + be16(N_GLYPHS) + b"\0" * 26

    # ---- the axes
    fvar = (be32(0x00010000) + be16(16) + be16(2) + be16(N_AXES) + be16(20) + be16(0) + be16(4 + 4 * N_AXES)
            + b"wght" + be32(400 << 16) + be32(400 << 16) + be32(900 << 16) + be16(0) + be16(256)
            + b"wdth" + be32(75 << 16) + be32(100 << 16) + be32(100 << 16) + be16(0) + be16(257))
    gvar = (be32(0x00010000) + be16(N_AXES) + be16(0) + be32(20 + 2 * (N_GLYPHS + 1)) + be16(N_GLYPHS)
            + be16(0) + be32(20 + 2 * (N_GLYPHS + 1))
            + b"".join(be16(2 * i) for i in range(N_GLYPHS + 1)) + b"\0\0" * N_GLYPHS)

    # ---- the regions: R0 wght (0, 1, 1), R1 wdth (-1, -1, 0), R2 both
    regions = be16(N_AXES) + be16(3)
    regions += f2dot14(0) + f2dot14(1) + f2dot14(1) + f2dot14(0) * 3
    regions += f2dot14(0) * 3 + f2dot14(-1) + f2dot14(-1) + f2dot14(0)
    regions += f2dot14(0) + f2dot14(1) + f2dot14(1) + f2dot14(-1) + f2dot14(-1) + f2dot14(0)

    def data_table(rows):
        """rows: a list of three deltas per region (R0, R1, R2), int16 each"""
        return (be16(len(rows)) + be16(3) + be16(3) + be16(0) + be16(1) + be16(2)
                + b"".join(struct.pack(">hhh", *r) for r in rows))

    def store(tables):
        """an item variation store over the regions with the data tables"""
        header_len = 8 + 4 * len(tables)
        off = header_len + len(regions)
        out = be16(1) + be32(header_len) + be16(len(tables))
        offs = b""
        for t in tables:
            offs += be32(off)
            off += len(t)
        return out + offs + regions + b"".join(tables)

    vvar_store = store([
        # outer 0: six rows (R0, R1, R2 deltas)
        data_table([(200, 0, 200), (-50, 0, -50), (10, 0, 10), (-100, 0, -100), (0, 0, 50),
                    (0, 0, 0)]),
        # outer 1: two rows
        data_table([(0, 300, 300), (0, 40, 40)]),
    ])
    # the maps: format 1 (32-bit count, 2-byte entries) for the advances,
    # format 0 (16-bit count, 1-byte entries) for the others; entries hold
    # the outer index above 3 bits of row
    adv_entries = [0, (0 << 3) | 0, (1 << 3) | 0, (0 << 3) | 3, (0 << 3) | 4]
    # (a map: a format byte, an entry format byte — bits 4-5 the entry's
    # size minus one, bits 0-3 the row index's bit count minus one — then
    # the count, 16-bit in format 0 and 32-bit in format 1, and the entries)
    adv_map = bytes([1, ((2 - 1) << 4) | (3 - 1)]) + be32(len(adv_entries)) \
        + b"".join(be16(e) for e in adv_entries)
    tsb_map = bytes([0, ((1 - 1) << 4) | (3 - 1)]) + be16(len(adv_entries)) \
        + bytes([0, (0 << 3) | 2, 5, 5, 5])
    org_map = bytes([0, ((1 - 1) << 4) | (3 - 1)]) + be16(len(adv_entries)) \
        + bytes([0, (0 << 3) | 1, (1 << 3) | 1, 5, 5])
    # the header: the version, the store, then the maps of the advances,
    # the top side bearings, the bottom side bearings (none) and the origins
    at = 24
    store_off, at = at, at + len(vvar_store)
    adv_off, at = at, at + len(adv_map)
    tsb_off, at = at, at + len(tsb_map)
    org_off = at
    vvar = (be16(1) + be16(0) + be32(store_off) + be32(adv_off) + be32(tsb_off) + be32(0)
            + be32(org_off) + vvar_store + adv_map + tsb_map + org_map)
    # HVAR: its own store (gid 1 +100 at R0, gid 2 +60 at R1), one map
    hvar_store = store([data_table([(100, 60, 160), (0, 0, 0)])])
    hvar_map = bytes([0, ((1 - 1) << 4) | (2 - 1)]) + be16(5) + bytes([0, 0, 0, 0, 0])
    hvar = be16(1) + be16(0) + be32(20) + be32(20 + len(hvar_store)) + be32(0) + be32(0) \
        + hvar_store + hvar_map

    tables = {
        b"HVAR": hvar, b"VORG": vorg, b"VVAR": vvar, b"cmap": cmap(), b"fvar": fvar, b"gvar": gvar,
        b"glyf": glyf, b"head": head, b"hhea": hhea, b"hmtx": hmtx, b"loca": b"".join(be16(o // 2) for o in loca),
        b"maxp": maxp, b"vhea": vhea, b"vmtx": vmtx,
    }
    return sfnt(tables)


def main():
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    return 0


if __name__ == "__main__":
    sys.exit(main())
