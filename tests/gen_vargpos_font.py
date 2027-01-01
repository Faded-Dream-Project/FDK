#!/usr/bin/env python3
"""Generate FDK's variable positioning fixture: a TrueType font with two
axes whose GPOS carries device tables — VariationIndex tables into the
item variation store of GDEF 1.3, and hinting tables keyed by the pixel
size — in a pair adjustment, a single adjustment and mark attachments,
for tests/vargpos_regression.c (compared with libharfbuzz).

Glyphs (units per em 1000, advance 600): 0 .notdef (empty), 1 'A' (a box
x 50..550, y 0..700), 2 'V' (the same box), 3 'a' (x 0..500, y 0..500),
4 U+0301 (x 200..300, y 600..750), a mark of class 1 in GDEF.

Axes: wght 400..900 (default 400), wdth 75..100 (default 100). GDEF's
variation store has one data subtable over three regions (R0 = wght at
its maximum, R1 = wdth at its minimum, R2 = both) and the rows (deltas
at R0, R1, R2):
  row 0  (150, 40, 190)   the advance of 'A' before 'V'
  row 1  (-30, 0, -30)    the x placement of 'A' before 'a'
  row 2  (20, 0, 20)      the x of the base 'a' anchor
  row 3  (0, 25, 25)      the y of the mark anchor
  row 4  (0, 0, -10)      the x of the mark anchor (the shared region)
  row 5  (-45, 0, -45)    the x placement of 'V' (a single adjustment)

GPOS (kern and mark in DFLT and latn):
  lookup 0 (kern): PairPos format 1 on 'A': before 'V' an xAdvance of
    -100 with a VariationIndex (0, 0) on the advance; before 'a' (a second
    subtable) an xPlacement of 0 and a yPlacement of 50 with a
    VariationIndex (0, 1) on x and a hinting table on y (format 2: 4-bit
    values, sizes 8 to 15, -1 pixel throughout).
  lookup 1 (kern): SinglePos format 1 on 'V': a VariationIndex (0, 5) on
    the x placement.
  lookup 2 (kern): SinglePos format 1 on 'a': a hinting table on the x
    placement (format 3: 8-bit values, sizes 10 to 41, +2 pixels at 16 px
    only).
  lookup 3 (mark): MarkBasePos: the mark (anchor format 3 at (100, 500),
    a VariationIndex (0, 4) on x and (0, 3) on y) on the base 'a' (anchor
    format 3 at (200, 400), a VariationIndex (0, 2) on x); in a second
    subtable the mark (anchor format 2, contour point 1) on the base 'A'
    (anchor format 2, contour point 2).

Usage: python3 tests/gen_vargpos_font.py OUT.ttf
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_indic_font import B, be16, be32, i16, lookup, layout_table  # noqa: E402

UPEM = 1000
N_GLYPHS = 5
N_AXES = 2
A, V, ALOW, ACUTE = 1, 2, 3, 4

BOXES = {
    A: (50, 0, 550, 700),
    V: (50, 0, 550, 700),
    ALOW: (0, 0, 500, 500),
    ACUTE: (200, 600, 300, 750),
}


def f2dot14(v):
    return be16(int(round(v * 16384)))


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
    segs = [(0x41, 0x41, A), (0x56, 0x56, V), (0x61, 0x61, ALOW), (0x301, 0x301, ACUTE),
            (0xFFFF, 0xFFFF, 0)]
    n = len(segs)
    sr = 2
    while sr * 2 <= n * 2:
        sr *= 2
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(sr)
           + be16(sr.bit_length() - 2) + be16(2 * n - sr))
    sub += b"".join(be16(e) for _, e, _ in segs)
    sub += be16(0)
    sub += b"".join(be16(s) for s, _, _ in segs)
    sub += b"".join(be16(g - s) if g else be16(1) for s, _, g in segs)
    sub += b"".join(be16(0) for _ in segs)
    return be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub


def box_glyph(box):
    x0, y0, x1, y1 = box
    return (struct.pack(">hhhhh", 1, x0, y0, x1, y1) + be16(3) + be16(0) + bytes([1, 1, 1, 1])
            + struct.pack(">hhhh", x0, x1 - x0, 0, x0 - x1)
            + struct.pack(">hhhh", y0, 0, y1 - y0, 0))


def coverage(gids):
    gids = sorted(gids)
    return be16(1) + be16(len(gids)) + b"".join(be16(g) for g in gids)


def class_def(entries):
    """ClassDef format 1 from the first gid of `entries` (a dict gid to
    class) to its last"""
    first = min(entries)
    classes = [entries.get(g, 0) for g in range(first, max(entries) + 1)]
    return be16(1) + be16(first) + be16(len(classes)) + b"".join(be16(c) for c in classes)


def var_index(outer, inner):
    """a VariationIndex device table"""
    return be16(outer) + be16(inner) + be16(0x8000)


def hinting(start, values, fmt):
    """a hinting device table: `values` (signed) per pixel size from
    `start`; fmt 1 (2 bits), 2 (4 bits) or 3 (8 bits) a value"""
    per = 16 // (1 << fmt)
    words = []
    for i in range(0, len(values), per):
        word = 0
        for j, v in enumerate(values[i:i + per]):
            word |= (v & ((1 << (1 << fmt)) - 1)) << (16 - (j + 1) * (1 << fmt))
        words.append(word)
    return (be16(start) + be16(start + len(values) - 1) + be16(fmt)
            + b"".join(be16(w) for w in words))


def variation_store():
    regions = be16(N_AXES) + be16(3)
    regions += f2dot14(0) + f2dot14(1) + f2dot14(1) + f2dot14(0) * 3
    regions += f2dot14(0) * 3 + f2dot14(-1) + f2dot14(-1) + f2dot14(0)
    regions += f2dot14(0) + f2dot14(1) + f2dot14(1) + f2dot14(-1) + f2dot14(-1) + f2dot14(0)
    rows = [(150, 40, 190), (-30, 0, -30), (20, 0, 20), (0, 25, 25), (0, 0, -10), (-45, 0, -45)]
    data = (be16(len(rows)) + be16(3) + be16(3) + be16(0) + be16(1) + be16(2)
            + b"".join(struct.pack(">hhh", *r) for r in rows))
    header_len = 12
    return (be16(1) + be32(header_len) + be16(1) + be32(header_len + len(regions))
            + regions + data)


def gdef():
    b = B()
    b.add(be32(0x00010003))
    gcd, att, lig, mac, mgs = b.ptr(), b.ptr(), b.ptr(), b.ptr(), b.ptr()
    store = b.here()
    b.add(be32(0))
    b.patch16(gcd, 0)
    b.add(class_def({ACUTE: 3}))
    b.patch16(mac, 0)
    b.add(class_def({ACUTE: 1}))
    # the variation store: a 32-bit offset from the table's start
    b.data[store:store + 4] = be32(b.here())
    b.add(variation_store())
    return b.done()


def pair_pos(first, pairs, vf1, devices):
    """PairPos format 1 on the glyph `first`: `pairs` of (second glyph,
    value record words with -1 where a device offset goes); `devices` the
    tables for the -1 slots in order, placed after their pair set (their
    offsets are from the pair set's start)"""
    b = B()
    b.add(be16(1))
    cov = b.ptr()
    b.add(be16(vf1) + be16(0))
    b.add(be16(len(pairs)))
    ptrs = [b.ptr() for _ in pairs]
    b.patch16(cov, 0)
    b.add(coverage([first]))
    # the device tables follow their PairSet, their offsets measured from
    # the PairSet's start (the immediate parent table)
    pending = []
    for p, (second, words) in zip(ptrs, pairs):
        b.patch16(p, 0)
        pair_set = b.here()
        b.add(be16(1))  # pairValueCount
        b.add(be16(second))
        for w in words:
            if w == -1:
                pending.append((b.ptr(), pair_set))
            else:
                b.add(be16(w))
        while pending and pending[0][1] == pair_set and pending[0][0] < b.here():
            slot, base = pending.pop(0)
            b.data[slot:slot + 2] = be16(b.here() - base)
            b.add(devices.pop(0))
    assert not pending and not devices
    return b.done()


def single_pos(gids, vf, words, devices):
    """SinglePos format 1: one value record (`words` with -1 for device
    slots) for every glyph of the coverage"""
    b = B()
    b.add(be16(1))
    cov = b.ptr()
    b.add(be16(vf))
    slots = []
    for w in words:
        if w == -1:
            slots.append(b.ptr())
        else:
            b.add(be16(w))
    b.patch16(cov, 0)
    b.add(coverage(gids))
    for slot, dev in zip(slots, devices):
        b.data[slot:slot + 2] = be16(b.here())
        b.add(dev)
    return b.done()


def anchor(parts, devices):
    """an anchor table: `parts` the leading words, `devices` the device
    tables after it (their offsets are from the anchor's start) for the
    -1 slots of `parts`"""
    b = B()
    slots = []
    for w in parts:
        if w == -1:
            slots.append(b.ptr())
        else:
            b.add(be16(w))
    for slot, dev in zip(slots, devices):
        b.data[slot:slot + 2] = be16(b.here())
        b.add(dev)
    return b.done()


def mark_base(mark_anchor, base_glyph, base_anchor):
    """MarkBasePos format 1: one mark (class 1) and one base"""
    b = B()
    b.add(be16(1))
    mcov, bcov = b.ptr(), b.ptr()
    b.add(be16(2))
    marr, barr = b.ptr(), b.ptr()
    b.patch16(mcov, 0)
    b.add(coverage([ACUTE]))
    b.patch16(bcov, 0)
    b.add(coverage([base_glyph]))
    marr_at = b.here()
    b.patch16(marr, 0)
    b.add(be16(1) + be16(1))
    mslot = b.ptr()
    b.data[mslot:mslot + 2] = be16(b.here() - marr_at)
    b.add(mark_anchor)
    barr_at = b.here()
    b.patch16(barr, 0)
    b.add(be16(1))
    b.add(be16(0))  # class 0: no anchor
    bslot = b.ptr()
    b.data[bslot:bslot + 2] = be16(b.here() - barr_at)
    b.add(base_anchor)
    return b.done()


def build():
    boxes = [b"", box_glyph(BOXES[A]), box_glyph(BOXES[V]), box_glyph(BOXES[ALOW]),
             box_glyph(BOXES[ACUTE])]
    glyf = b"".join(boxes)
    at = 0
    loca = []
    for g in boxes:
        loca.append(at)
        at += len(g)
    loca.append(at)
    assert all(len(g) % 2 == 0 for g in boxes)
    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0x000B) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 0, 0, 550, 750)
            + be16(0) + be16(8) + be16(2) + be16(0) + be16(0))
    hhea = (be32(0x00010000) + struct.pack(">hhh", 800, -200, 0) + be16(600)
            + struct.pack(">hhh", 0, 0, 550) + struct.pack(">hhh", 1, 0, 0)
            + b"\0" * 8 + be16(0) + be16(5))
    hmtx = b"".join(be16(600) + struct.pack(">h", 0) for _ in range(N_GLYPHS))
    maxp = be32(0x00010000) + be16(N_GLYPHS) + b"\0" * 26
    fvar = (be32(0x00010000) + be16(16) + be16(2) + be16(N_AXES) + be16(20) + be16(0) + be16(4 + 4 * N_AXES)
            + b"wght" + be32(400 << 16) + be32(400 << 16) + be32(900 << 16) + be16(0) + be16(256)
            + b"wdth" + be32(75 << 16) + be32(100 << 16) + be32(100 << 16) + be16(0) + be16(257))

    # ---- GPOS: the lookups of the fixture's description
    pair_av = pair_pos(A, [(V, [(-100) & 0xFFFF, -1])], 0x0044, [var_index(0, 0)])
    pair_aa = pair_pos(A, [(ALOW, [0, 50, -1, -1])], 0x0033,
                       [var_index(0, 1), hinting(8, [-1] * 8, 2)])
    single_v = single_pos([V], 0x0010, [-1], [var_index(0, 5)])
    single_a = single_pos([ALOW], 0x0010, [-1], [hinting(10, [0] * 6 + [2] + [0] * 25, 3)])
    mark_fmt3 = anchor([3, 100, 500, -1, -1], [var_index(0, 4), var_index(0, 3)])
    base_fmt3 = anchor([3, 200, 400, -1, 0], [var_index(0, 2)])
    mark_fmt2 = anchor([2, 0, 0, 1], [])
    base_fmt2 = anchor([2, 0, 0, 2], [])
    lookups = [
        lookup(2, [pair_av, pair_aa]),                 # 0: kern
        lookup(1, [single_v]),                         # 1: kern
        lookup(1, [single_a]),                         # 2: kern
        lookup(4, [mark_base(mark_fmt3, ALOW, base_fmt3),
                   mark_base(mark_fmt2, A, base_fmt2)]),  # 3: mark
    ]
    gpos = layout_table({b"DFLT": [b"kern", b"mark"], b"latn": [b"kern", b"mark"]},
                        {b"kern": [0, 1, 2], b"mark": [3]}, lookups)
    tables = {
        b"GDEF": gdef(), b"GPOS": gpos, b"cmap": cmap(), b"fvar": fvar, b"glyf": glyf,
        b"head": head, b"hhea": hhea, b"hmtx": hmtx,
        b"loca": b"".join(be16(o // 2) for o in loca), b"maxp": maxp,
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
