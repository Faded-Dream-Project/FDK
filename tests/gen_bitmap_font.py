#!/usr/bin/env python3
"""Generate FDK's embedded bitmap fixtures (EBLC/EBDT, the grey bitmaps).

ebdt.ttf: a TrueType font with outlines (squares) whose glyphs 6..20
carry bitmaps in strike 16 (1 bit per pixel) through every index
subtable and image format, plus a strike of each other depth:

  gids   index  image  record
  6, 7     1      1    small metrics, byte-aligned rows
  8, 9     3      2    small metrics, bit-aligned
  10, 11   2      5    one size and big metrics in the index subtable,
                       bit-aligned pixels only
  12, 13   4      6    sparse glyph ids (id, 16-bit offset pairs); big
                       metrics, byte-aligned rows
  14, 15   5      7    sparse glyph ids, one size and big metrics,
                       bit-aligned rows
  16       1      8    composite, small metrics: 6 at (0, 0), 8 at (3, 2)
  17       1      8    composite: 7 at (1, 1) over 6 at (2, 3)
  18       1      9    composite, big metrics: 16 at (0, 0), 9 at (4, 1)
  19       1      6    an empty bitmap (no rows), advance 4
  20       1      1    a record cut short (its pixels are missing): the
                       outline draws and the advance is the outline's
  strike 24 (8 bits per pixel): gids 6..9, index 1, image 6
  strike 32 (4 bits): gids 6..9, index 2, image 5
  strike 40 (2 bits): gids 6..9, index 5, image 7
  EBSC: strike 16 scaled to 8 (half) and to 48 (triple)

The pixel value of a bitmap is a function of its place and the glyph's
number n (gid - 6), shared with the tests:
  1 bit:   ink when (3x + 5y + n) % 7 < 3
  d bits:  (7x + 11y + 3n) % 2**d
The metrics of glyph n in strike 16 come from k = PAIR[n] = [0, 1, 2, 3,
4, 4, 6, 7, 8, 8, 10, 11, 12, 13, 14][n] (glyphs 10 and 11, and 14 and 15,
share theirs): w = 5 + k % 4, h = 6 + k % 3, bx = k % 3, by = h - 1 -
k % 2, adv = w + 2 (the composites and the empty glyph have their own).

ebdt_only.ttf: the same header tables without outlines (a bitmap-only
font) with strikes 16 and 32 for glyphs 1..5 ('A'..'E'); the strike 32
bitmaps are the strike 16 ones with every pixel doubled.

Usage: python3 tests/gen_bitmap_font.py OUT.ttf OUT_ONLY.ttf
"""
import struct
import sys

UPEM = 100
N_GLYPHS = 21
N_ONLY = 6


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


# the glyph numbers that share metrics (an index subtable of format 2 or
# 5 gives one size to all its glyphs): 10 with 11, 14 with 15
PAIR = [0, 1, 2, 3, 4, 4, 6, 7, 8, 8, 10, 11, 12, 13, 14]


def metrics(n):
    k = PAIR[n]
    w = 5 + k % 4
    h = 6 + k % 3
    bx = k % 3
    by = h - 1 - k % 2
    return w, h, bx, by, w + 2


def pixel(x, y, n, depth):
    if depth == 1:
        return 1 if (3 * x + 5 * y + n) % 7 < 3 else 0
    return (7 * x + 11 * y + 3 * n) % (1 << depth)


def bitmap(w, h, n, depth):
    return [[pixel(x, y, n, depth) for x in range(w)] for y in range(h)]


def pack(rows, depth, aligned):
    bits = ""
    for row in rows:
        line = "".join(format(v, "0%db" % depth) for v in row)
        if aligned:
            line += "0" * (-len(line) % 8)
        bits += line
    bits += "0" * (-len(bits) % 8)
    return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))


def small(rows, bx, by, adv):
    return bytes([len(rows), len(rows[0]), bx & 255, by & 255, adv])


def big(rows, bx, by, adv):
    w = len(rows[0])
    return small(rows, bx, by, adv) + bytes([(-w // 2) & 255, 0, len(rows) + 2])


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


def cmap(segs):
    n = len(segs)
    sr = 2
    while sr * 2 <= n * 2:
        sr *= 2
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(sr)
           + be16(sr.bit_length() - 2) + be16(2 * n - sr))
    sub += b"".join(be16(e) for _, e, _ in segs)
    sub += be16(0)
    sub += b"".join(be16(s) for s, _, _ in segs)
    sub += b"".join(be16(((g - s) & 0xFFFF) if g else 1) for s, _, g in segs)
    sub += b"".join(be16(0) for _ in segs)
    return be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub


def head():
    return (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 0, 0, 60, 70)
            + be16(0) + be16(8) + be16(2) + be16(0) + be16(0))


def line_metrics():
    return struct.pack(">bbBbbbbbbbbb", 14, -4, 20, 1, 1, 0, 0, 0, 0, 0, 0, 0)


def strike(array_off, array_size, n_tables, first, last, ppem, depth):
    return (be32(array_off) + be32(array_size) + be32(n_tables) + be32(0)
            + line_metrics() + line_metrics() + be16(first) + be16(last)
            + bytes([ppem, ppem, depth, 1]))


def eblc(strikes):
    """strikes: [(first, last, ppem, depth, [(first, last, subtable)])] — the
    header, the strike records, then each strike's index subtable array
    followed by its subtables"""
    n = len(strikes)
    out = bytearray(be32(0x00020000) + be32(n))
    pos = 8 + 48 * n
    arrays = b""
    for first, last, ppem, depth, tables in strikes:
        array_size = 8 * len(tables)
        array = b""
        body = b""
        for f, l, sb in tables:
            array += be16(f) + be16(l) + be32(array_size + len(body))
            body += sb
        out += strike(pos, array_size + len(body), len(tables), first, last, ppem, depth)
        arrays += array + body
        pos += array_size + len(body)
    return bytes(out) + arrays


def glyf_square():
    # a 40 x 50 square: one contour of four on-curve points, no
    # instructions, 16-bit coordinate deltas
    return (struct.pack(">hhhhh", 1, 10, 0, 50, 50) + be16(3) + be16(0) + bytes([1, 1, 1, 1])
            + struct.pack(">hhhh", 10, 40, 0, -40) + struct.pack(">hhhh", 0, 0, 50, 0))


def build_full():
    entries = []      # (first, last, subtable bytes) of strike 16
    images = bytearray()

    def add(data):
        off = len(images)
        images.extend(data)
        return off

    rows = {n: bitmap(metrics(n)[0], metrics(n)[1], n, 1) for n in range(N_GLYPHS - 6)}

    def record(n, fmt):
        w, h, bx, by, adv = metrics(n)
        if fmt in (1, 2):
            return small(rows[n], bx, by, adv) + pack(rows[n], 1, fmt == 1)
        if fmt in (6, 7):
            return big(rows[n], bx, by, adv) + pack(rows[n], 1, fmt == 6)
        return pack(rows[n], 1, False)

    # index 1 / image 1: 32-bit offsets per glyph and one more
    offs = [len(images)]
    for n in (0, 1):
        add(record(n, 1))
        offs.append(len(images))
    entries.append((6, 7, be16(1) + be16(1) + be32(0) + b"".join(be32(o - offs[0]) for o in offs)))

    # index 3 / image 2: 16-bit offsets
    offs = [len(images)]
    for n in (2, 3):
        add(record(n, 2))
        offs.append(len(images))
    entries.append((8, 9, be16(3) + be16(2) + be32(offs[0])
                    + b"".join(be16(o - offs[0]) for o in offs)))

    # index 2 / image 5: one size, big metrics in the index subtable
    w, h, bx, by, adv = metrics(4)
    assert (w, h) == metrics(5)[:2]
    offs = [len(images)]
    for n in (4, 5):
        add(record(n, 5))
        offs.append(len(images))
    assert offs[1] - offs[0] == offs[2] - offs[1]
    entries.append((10, 11, be16(2) + be16(5) + be32(offs[0]) + be32(offs[1] - offs[0])
                    + big(rows[4], bx, by, adv)))

    # index 4 / image 6: sparse (glyph id, 16-bit offset) pairs, one more
    pairs = b""
    offs = [len(images)]
    for n in (6, 7):
        add(record(n, 6))
        offs.append(len(images))
    for k, gid in enumerate((12, 13)):
        pairs += be16(gid) + be16(offs[k] - offs[0])
    pairs += be16(0) + be16(offs[2] - offs[0])
    entries.append((12, 13, be16(4) + be16(6) + be32(offs[0]) + be32(2) + pairs))

    # index 5 / image 7: sparse glyph ids, one size and big metrics
    w, h, bx, by, adv = metrics(8)
    offs = [len(images)]
    for n in (8, 9):
        add(record(n, 7))
        offs.append(len(images))
    entries.append((14, 15, be16(5) + be16(7) + be32(offs[0]) + be32(offs[1] - offs[0])
                    + big(rows[8], bx, by, adv) + be32(2) + be16(14) + be16(15)))

    # composites: the box is the union of the components' places (a
    # composite may be a component: sizes keeps every glyph's box)
    sizes = {6 + n: (len(rows[n][0]), len(rows[n])) for n in rows}

    def composite(gid, gids_places, fmt):
        w = max(dx + sizes[g][0] for g, dx, dy in gids_places)
        h = max(dy + sizes[g][1] for g, dx, dy in gids_places)
        sizes[gid] = (w, h)
        adv = w + 2
        head = (small([[0] * w] * h, 0, h - 1, adv) + b"\0" if fmt == 8
                else big([[0] * w] * h, 0, h - 1, adv))
        comps = be16(len(gids_places)) + b"".join(be16(g) + struct.pack(">bb", dx, dy)
                                                  for g, dx, dy in gids_places)
        return head + comps

    composite_records = [composite(16, [(6, 0, 0), (8, 3, 2)], 8),
                         composite(17, [(7, 1, 1), (6, 2, 3)], 8),
                         composite(18, [(16, 0, 0), (9, 4, 1)], 9)]
    offs = [len(images)]
    for r in composite_records:
        add(r)
        offs.append(len(images))
    entries.append((16, 17, be16(1) + be16(8) + be32(0) + be32(offs[0]) + be32(offs[1])
                    + be32(offs[2])))
    entries.append((18, 18, be16(1) + be16(9) + be32(0) + be32(offs[2]) + be32(offs[3])))

    # gid 19: an empty bitmap (no rows) with an advance
    off = add(bytes([0, 0, 0, 0, 4, 0, 0, 6]))  # big metrics: no rows, no columns
    entries.append((19, 19, be16(1) + be16(6) + be32(0) + be32(off) + be32(off + 8)))
    # gid 20: a record cut short (the metrics say 5 x 6, no pixels follow)
    off = add(small(rows[0], 0, 5, 7))
    entries.append((20, 20, be16(1) + be16(1) + be32(0) + be32(off) + be32(off + 5)))

    strikes = [(6, 20, 16, 1, entries)]

    # a strike of each other depth for gids 6..9
    for ppem, depth, fmt, index in ((24, 8, 6, 1), (32, 4, 5, 2), (40, 2, 7, 5)):
        offs = [len(images)]
        recs = []
        for n in range(4):
            r = bitmap(*metrics(n)[:2], n, depth)
            if fmt == 6:
                recs.append(big(r, metrics(n)[2], metrics(n)[3], metrics(n)[4]) + pack(r, depth, True))
            elif fmt == 5:
                recs.append(pack(r, depth, False))
            else:
                recs.append(big(r, metrics(n)[2], metrics(n)[3], metrics(n)[4]) + pack(r, depth, False))
        for r in recs:
            add(r)
            offs.append(len(images))
        if index == 1:
            sub = be16(1) + be16(fmt) + be32(0) + b"".join(be32(o) for o in offs)
        elif index == 2:
            w, h, bx, by, adv = metrics(0)
            sub = (be16(2) + be16(fmt) + be32(offs[0]) + be32(offs[1] - offs[0])
                   + big(bitmap(w, h, 0, depth), bx, by, adv))
        else:
            w, h, bx, by, adv = metrics(0)
            sub = (be16(5) + be16(fmt) + be32(offs[0]) + be32(offs[1] - offs[0])
                   + big(bitmap(w, h, 0, depth), bx, by, adv) + be32(4)
                   + b"".join(be16(g) for g in (6, 7, 8, 9)))
        strikes.append((6, 9, ppem, depth, [(6, 9, sub)]))

    loc = eblc(strikes)
    # EBSC version 2: strike 16 scaled to 8 and to 48
    ebsc = be32(0x00020000) + be32(2)
    for ppem in (8, 48):
        ebsc += line_metrics() + line_metrics() + bytes([ppem, ppem, 16, 16])

    # one variation axis with no deltas: away from its default the font
    # is a variable font at work, and the outlines must draw
    fvar = (be32(0x00010000) + be16(16) + be16(2) + be16(1) + be16(20) + be16(0) + be16(8)
            + b"wght" + be32(100 << 16) + be32(400 << 16) + be32(900 << 16) + be16(0) + be16(256))
    gvar = (be32(0x00010000) + be16(1) + be16(0) + be32(20 + 2 * (N_GLYPHS + 1)) + be16(N_GLYPHS)
            + be16(0) + be32(20 + 2 * (N_GLYPHS + 1))
            + b"".join(be16(2 * i) for i in range(N_GLYPHS + 1)) + b"\0\0" * N_GLYPHS)

    # outlines: a square for every glyph (the tests never draw .notdef)
    square = glyf_square()
    glyf = square * N_GLYPHS
    loca = b"".join(be16(i * (len(square) // 2)) for i in range(N_GLYPHS + 1))
    segs = [(0x20, 0x20, 0), (0x41, 0x45, 1), (0xE000, 0xE000 + N_GLYPHS - 7, 6), (0xFFFF, 0xFFFF, 0)]
    tables = {
        b"EBLC": loc, b"EBDT": bytes(images), b"EBSC": ebsc, b"fvar": fvar, b"gvar": gvar,
        b"cmap": cmap(segs), b"glyf": glyf, b"head": head(),
        b"hhea": be32(0x00010000) + struct.pack(">hhh", 60, -10, 0) + be16(60) + b"\0" * 22 + be16(N_GLYPHS),
        b"hmtx": b"".join(be16(60) + be16(0) for _ in range(N_GLYPHS)),
        b"loca": loca,
        b"maxp": be32(0x00010000) + be16(N_GLYPHS) + b"\0" * 26,
    }
    return sfnt(tables)


def build_only():
    entries = []
    images = bytearray()

    def add(data):
        off = len(images)
        images.extend(data)
        return off

    strikes = []
    for ppem, k in ((16, 1), (32, 2)):
        offs = [len(images)]
        for n in range(N_ONLY - 1):
            r = bitmap(*metrics(n)[:2], n, 1)
            if k == 2:
                r = [[v for v in row for _ in range(2)] for row in r for _ in range(2)]
            w, h, bx, by, adv = metrics(n)
            rec = small(r, bx * k, by * k, adv * k) + pack(r, 1, True)
            add(rec)
            offs.append(len(images))
        sub = be16(1) + be16(1) + be32(0) + b"".join(be32(o) for o in offs)
        strikes.append((1, N_ONLY - 1, ppem, 1, [(1, N_ONLY - 1, sub)]))
    loc = eblc(strikes)
    segs = [(0x20, 0x20, 0), (0x41, 0x45, 1), (0xFFFF, 0xFFFF, 0)]
    tables = {
        b"EBLC": loc, b"EBDT": bytes(images),
        b"cmap": cmap(segs), b"head": head(),
        b"hhea": be32(0x00010000) + struct.pack(">hhh", 60, -10, 0) + be16(60) + b"\0" * 22 + be16(N_ONLY),
        b"hmtx": b"".join(be16(60) + be16(0) for _ in range(N_ONLY)),
        b"maxp": be32(0x00010000) + be16(N_ONLY) + b"\0" * 26,
    }
    return sfnt(tables)


def main():
    if len(sys.argv) != 3:
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build_full())
    with open(sys.argv[2], "wb") as f:
        f.write(build_only())
    return 0


if __name__ == "__main__":
    sys.exit(main())
