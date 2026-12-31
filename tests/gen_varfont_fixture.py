#!/usr/bin/env python3
"""Generate FDK's variable font fixture with sparse gvar point lists.

Two glyphs whose tuples name only some points, so the deltas of the
others have to be inferred (IUP) from the named points and the
original coordinates:

  gid 1 'edge'  a rectangle with a midpoint on its right edge:
                (10,10) (110,10) (110,50) (110,90) (10,90); the tuple
                names points 0, 1, 3 and 4 (deltas 0, 50, 50, 0) and
                leaves the midpoint (point 2) to infer 50 from its
                neighbours on the edge
  gid 2 'peak'  a triangle (10,10) (110,10) (60,120): the tuple names
                the base (deltas 0 and 50) and leaves the apex to
                infer 25 — halfway between its neighbours' deltas,
                where its x lies between theirs

One axis, wght 400 (default) to 900; the tuple peaks at +1. Units per
em 1000. The cmap maps U+E100 and U+E101 to the two glyphs.

The font also carries OS/2, post and MVAR tables: the metrics variations
of mvar_regression. One region (wght from the default to the peak) and
one delta set per metric, each delta at full weight:

  hasc +100  hdsc -50  hlgp +20   (the ascent, descent and line gap)
  xhgt +30   cpht +40            (OS/2 sxHeight 500, sCapHeight 700)
  undo -10   unds +15            (post: position -100, thickness 50)
  stro -8    strs +5             (OS/2: position 250, size 50)

With --avar2 the font also carries an avar version 2 table (the
fixture of avar2_regression): an identity segment map (the version 1
part) and the version 2 data after it — an index map naming delta set
0 for the axis and a store of one region (wght from the default to the
peak) whose delta pulls the mapped coordinate a quarter of the way back
to the default: a coordinate n becomes 0.75 n.
Usage: python3 tests/gen_varfont_fixture.py OUT.ttf [--avar2]
"""
import struct
import sys

UPEM = 1000
N_GLYPHS = 3


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def simple_glyph(points):
    """one closed contour of on-curve points, 16-bit coordinates"""
    body = be16(1) + struct.pack(">hhhh", min(x for x, _ in points), min(y for _, y in points),
                                 max(x for x, _ in points), max(y for _, y in points))
    body += be16(len(points) - 1) + be16(0) + bytes([1]) * len(points)
    # the coordinates are differences from the previous point
    body += b"".join(struct.pack(">h", x - (points[i - 1][0] if i else 0))
                     for i, (x, _) in enumerate(points))
    body += b"".join(struct.pack(">h", y - (points[i - 1][1] if i else 0))
                     for i, (_, y) in enumerate(points))
    return body + b"\0" * (-len(body) % 4)


EDGE = [(10, 10), (110, 10), (110, 50), (110, 90), (10, 90)]
PEAK = [(10, 10), (110, 10), (60, 120)]


def packed_points(points):
    """a packed point-number list: the count, one run's control byte (the
    count minus one, 8-bit numbers), then the deltas (increasing)"""
    out = bytes([len(points), len(points) - 1])
    prev = 0
    for p in points:
        out += bytes([p - prev])
        prev = p
    return out


def packed_deltas(values):
    """8-bit runs: a header per run of up to 64 values"""
    out = b""
    for i in range(0, len(values), 64):
        run = values[i:i + 64]
        out += bytes([len(run) - 1]) + bytes(v & 0xFF for v in run)
    return out


def glyph_variation(named, dx, dy):
    """one tuple with an embedded peak (1.0 on the axis) and private
    point numbers: the tuple header (size, index, peak) and, as the
    tuple's serialized data, the packed point list then the packed x
    and y deltas of the named points"""
    points = packed_points(named)
    data = points + packed_deltas(dx) + packed_deltas(dy)
    header = be16(0x0001) + be16(10)  # the data starts after the header and the tuple header
    tuple_header = be16(len(data)) + be16(0x8000 | 0x2000) + be16(16384)
    return header + tuple_header + data


def avar_table():
    """avar version 2: three identity pairs, then the two offsets of the
    version 2 data (the index map and the store, from the table's
    start), the map and the store"""
    seg = be16(3) + struct.pack(">hhhhhh", -16384, -16384, 0, 0, 16384, 16384)
    # the index map: format 0, 4-byte entries with 16 inner bits, one
    # entry (delta set 0 of data subtable 0)
    index_map = bytes([0, 0x3F]) + be16(1) + be32(0)
    # the store: one region from the default to the peak, one data
    # subtable with one 16-bit delta set: -0.25 at the peak (2.14)
    regions = struct.pack(">HH", 1, 1) + struct.pack(">hhh", 0, 16384, 16384)
    data = struct.pack(">HHH", 1, 1, 1) + be16(0) + be16(-4096 & 0xFFFF)
    store = struct.pack(">HIH", 1, 12, 1) + be32(12 + len(regions)) + regions + data
    map_at = 8 + len(seg) + 8
    store_at = map_at + len(index_map)
    return (be16(2) + be16(0) + be16(0) + be16(1) + seg + be32(map_at) + be32(store_at)
            + index_map + store)


def build(avar2=False):
    # .notdef is empty (no bytes between its two loca entries); the two
    # glyphs follow it
    e, q = simple_glyph(EDGE), simple_glyph(PEAK)
    glyf = e + q
    loca = b"".join(be16(o // 2) for o in (0, 0, len(e), len(e) + len(q)))
    segs = [(0xE100, 0xE101, 1), (0xFFFF, 0xFFFF, 0)]
    n = len(segs)
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(4) + be16(1) + be16(0)
           + b"".join(be16(e) for _, e, _ in segs) + be16(0)
           + b"".join(be16(s) for s, _, _ in segs)
           + b"".join(be16(((g - s) & 0xFFFF) if g else 1) for s, _, g in segs)
           + b"".join(be16(0) for _ in segs))
    cmap = be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub
    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 10, 10, 160, 120) + be16(0) + be16(8) + be16(2)
            + be16(0) + be16(0))
    hhea = be32(0x00010000) + struct.pack(">hhh", 900, -100, 0) + be16(300) + b"\0" * 22 + be16(N_GLYPHS)
    # the advances are 200 and the left side bearings the x of the glyphs'
    # boxes (10), as a consistent font carries them
    hmtx = b"".join(be16(200) + be16(10 if i else 0) for i in range(N_GLYPHS))
    maxp = be32(0x00010000) + be16(N_GLYPHS) + b"\0" * 26
    # fvar: one axis, one named instance at 900
    axis = b"wght" + be32(400 * 65536) + be32(400 * 65536) + be32(900 * 65536) + be16(0) + be16(256)
    # subfamilyNameID, flags, then the coordinate of each axis
    instance = be16(257) + be16(0) + be32(900 * 65536)
    fvar = (be32(0x00010000) + be16(16) + be16(2) + be16(1) + be16(20) + be16(1) + be16(8)
            + axis + instance)
    # name: the named instance's subfamily name (id 257), Windows Unicode
    style = "Black".encode("utf-16-be")
    name = (be16(0) + be16(1) + be16(6 + 12)  # the strings follow the 12-byte record
            + struct.pack(">HHHHHH", 3, 1, 0x409, 257, len(style), 0) + style)
    # OS/2 version 2 (96 bytes): the typo and Windows metrics, the strikeout
    # line and (from version 2) the x and cap heights
    os2 = (struct.pack(">HhHHH", 2, 200, 400, 5, 0) + struct.pack(">hhhhhhhhhh", 0, 0, 0, 0, 0, 0, 0, 0, 50, 250)
           + struct.pack(">h", 0) + bytes(10) + bytes(16) + b"FDK "
           + struct.pack(">HHHhhhHH", 0x40, 0x20, 0xE101, 900, -100, 0, 900, 100)
           + struct.pack(">IIhhHHH", 0, 0, 500, 700, 0x20, 0x20, 2))
    assert len(os2) == 96
    # post version 3 (no glyph names): the underline position and thickness
    post = be32(0x00030000) + struct.pack(">ihh", 0, -100, 50) + bytes(20)
    assert len(post) == 32
    # MVAR: the value records (tag, outer, inner) in tag order, then an
    # item variation store with one region and one data subtable of one
    # delta set per record (16-bit deltas)
    deltas = {b"hasc": 100, b"hdsc": -50, b"hlgp": 20, b"xhgt": 30, b"cpht": 40,
              b"undo": -10, b"unds": 15, b"stro": -8, b"strs": 5}
    tags = sorted(deltas)
    n = len(tags)
    store_at = 12 + 8 * n
    mvar = (struct.pack(">HHHHH", 1, 0, 0, 8, n) + be16(store_at)
            + b"".join(tag + struct.pack(">HH", 0, i) for i, tag in enumerate(tags)))
    # the region: wght from the default (0) to the peak (1), the peak at 1
    regions = struct.pack(">HH", 1, 1) + struct.pack(">hhh", 0, 16384, 16384)
    data = struct.pack(">HHH", n, 1, 1) + be16(0) + b"".join(be16(deltas[t] & 0xFFFF) for t in tags)
    # the store's header (8 bytes) and the one data offset (4) come first
    store = struct.pack(">HIH", 1, 12, 1) + be32(12 + len(regions)) + regions + data
    assert len(store) == 12 + len(regions) + len(data)
    mvar += store
    # gvar: axis count 1, shared tuple count 0, glyph count, flags 0 (16-bit offsets)
    g1 = glyph_variation([0, 1, 3, 4], [0, 50, 50, 0], [0, 0, 0, 0])
    g2 = glyph_variation([0, 1], [0, 50], [0, 0])
    data_at = 20 + 2 * (N_GLYPHS + 1)
    # the offsets are from the data offset on; gid 0 has no variation data
    offsets = [0, 0, len(g1), len(g1) + len(g2)]
    # version, axis count, shared tuple count, shared tuples offset (none),
    # glyph count, flags (16-bit offsets), the data offset, then the offsets
    gvar = (be32(0x00010000) + be16(1) + be16(0) + be32(0) + be16(N_GLYPHS) + be16(0)
            + be32(data_at) + b"".join(be16(o // 2) for o in offsets) + g1 + g2)
    tables = {b"cmap": cmap, b"fvar": fvar, b"glyf": glyf, b"gvar": gvar, b"head": head,
              b"hhea": hhea, b"hmtx": hmtx, b"loca": loca, b"maxp": maxp, b"name": name,
              b"OS/2": os2, b"post": post, b"MVAR": mvar}
    if avar2:
        tables[b"avar"] = avar_table()
    tags = sorted(tables)
    n = len(tags)
    sr = 16
    while sr * 2 <= n * 16:
        sr *= 2
    header = struct.pack(">IHHHH", 0x00010000, n, sr, sr.bit_length() - 1, n * 16 - sr)
    offset = 12 + 16 * n
    directory = b""
    out = b""
    for tag in tags:
        data = tables[tag]
        directory += tag + struct.pack(">III", 0, offset, len(data))
        pad = (-len(data)) % 4
        out += data + b"\0" * pad
        offset += len(data) + pad
    return header + directory + out


def main():
    out = sys.argv[1]
    data = build(avar2="--avar2" in sys.argv[2:])
    with open(out, "wb") as f:
        f.write(data)
    print(f"generated {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
