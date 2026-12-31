#!/usr/bin/env python3
"""Generate FDK's CFF2 fixture: a variable OpenType font whose outlines
are Type 2 charstrings with blends (the 'CFF2' table), not gvar.

Two glyphs (the shapes of gen_varfont_fixture.py) whose blends read an
item variation store of two regions on one axis (wght, default 400, peak
900): region 1 spans the default to the peak, region 2 the upper half:

  gid 1 'edge'  a rectangle (10,10)-(110,90) whose right edge moves by
                50 x region 1 + 20 x region 2 (one blended operand a
                time)
  gid 2 'peak'  a triangle (10,10) (110,10) whose apex moves to
                (60 + 25 r1, 120 + 40 r2): two operands in one blend
  gid 3 'peak0' the same triangle on data subtable 0, which addresses
                region 1 alone (its charstring starts with vsindex 0,
                and its blends carry one delta a value): the apex
                moves sideways but rises no more. The font DICT's
                private DICT selects subtable 1, with both regions.

Units per em 1000; the advances are 200; the cmap maps U+E100, U+E101
and U+E102 to the glyphs; a named instance Black sits at 900.
Usage: python3 tests/gen_cff2_fixture.py OUT.otf
"""
import struct
import sys

UPEM = 1000
N_GLYPHS = 4


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def dict_int(v):
    """a DICT operand: the five-byte form, so that a DICT's length does
    not depend on the values it holds"""
    return b"\x1d" + struct.pack(">i", v)


def dict_op(op):
    return bytes([12, op - 1200]) if op >= 1200 else bytes([op])


OP_FONT_MATRIX = 1200 + 7
OP_CHAR_STRINGS = 17
OP_PRIVATE = 18
OP_VSINDEX = 22
OP_VSTORE = 24
OP_FD_ARRAY = 1200 + 36


def index(entries):
    """a CFF2 INDEX of byte strings: a 32-bit count (an empty one is four
    zero bytes), then the offset size and the 1-based offsets"""
    if not entries:
        return b"\0\0\0\0"
    data = b"".join(entries)
    size = 1 if len(data) + 1 < 256 else 2 if len(data) + 1 < 65536 else 4
    offsets = [1]
    for e in entries:
        offsets.append(offsets[-1] + len(e))
    out = be32(len(entries)) + bytes([size])
    for o in offsets:
        out += o.to_bytes(size, "big")
    return out + data


def cs_num(v):
    """a Type 2 charstring number"""
    if -107 <= v <= 107:
        return bytes([v + 139])
    if 108 <= v <= 1131:
        v -= 108
        return bytes([(v >> 8) + 247, v & 255])
    if -1131 <= v <= -108:
        v = -v - 108
        return bytes([(v >> 8) + 251, v & 255])
    return b"\x1c" + struct.pack(">h", v)


BLEND = b"\x10"
RLINETO = b"\x05"
VSINDEX = b"\x0f"
RMOVETO = b"\x15"


def blend(values, deltas):
    """the operands of a blend: the values, then each value's deltas (one
    per region of the data subtable, in its order), then their count"""
    out = b""
    for v in values:
        out += cs_num(v)
    for d in deltas:
        for x in d:
            out += cs_num(x)
    return out + cs_num(len(values)) + BLEND


def charstrings():
    notdef = b""
    # the edge: a rectangle whose right side moves
    edge = cs_num(10) + cs_num(10) + RMOVETO
    edge += blend([100], [(50, 20)]) + cs_num(0) + RLINETO
    edge += cs_num(0) + cs_num(80) + RLINETO
    edge += blend([-100], [(-50, -20)]) + cs_num(0) + RLINETO
    edge += cs_num(0) + cs_num(-80) + RLINETO
    # the peak: a triangle whose apex moves in both directions
    peak = cs_num(10) + cs_num(10) + RMOVETO
    peak += cs_num(100) + cs_num(0) + RLINETO
    peak += blend([-50, 110], [(25, 0), (0, 40)]) + RLINETO
    peak += blend([-60, -110], [(-25, 0), (0, -40)]) + RLINETO
    # the same on data subtable 0 (region 1 alone): one delta a value
    peak0 = cs_num(0) + VSINDEX
    peak0 += cs_num(10) + cs_num(10) + RMOVETO
    peak0 += cs_num(100) + cs_num(0) + RLINETO
    peak0 += blend([-50, 110], [(25,), (0,)]) + RLINETO
    peak0 += blend([-60, -110], [(-25,), (0,)]) + RLINETO
    return [notdef, edge, peak, peak0]


def build():
    strings = charstrings()
    # the layout: header, top DICT, global subrs, store, FDArray, the
    # private DICT, the charstrings
    top_len = 7 + 6 + 6  # FDArray, CharStrings, vstore: five bytes each
    at = 5 + top_len
    gsubrs_at = at
    at += 4  # the empty global subrs INDEX
    vstore_at = at
    # the store: one region list of two regions and two data subtables
    # that hold no delta rows (the deltas are in the charstrings; a CFF2
    # store carries the regions alone): subtable 0 addresses region 1,
    # subtable 1 both regions
    regions = struct.pack(">HH", 1, 2) + struct.pack(">hhh", 0, 16384, 16384) \
        + struct.pack(">hhh", 8192, 16384, 16384)
    data0 = struct.pack(">HHH", 0, 0, 1) + be16(0)
    data1 = struct.pack(">HHH", 0, 0, 2) + be16(0) + be16(1)
    region_list_at = 8 + 8  # the header: format, the region list, the count, two offsets
    data0_at = region_list_at + len(regions)
    data1_at = data0_at + len(data0)
    store = (struct.pack(">HIH", 1, region_list_at, 2) + be32(data0_at) + be32(data1_at)
             + regions + data0 + data1)
    # the store follows its length (uint16)
    vstore = be16(len(store)) + store
    at += len(vstore)
    fda_at = at
    # the font DICT: a private DICT of two bytes (vsindex 1) that follows
    # the FDArray (the offset is from the start of the table; the five-byte
    # operands keep the DICT's length fixed, so the size is known before it)
    private = b"\x8c" + bytes([OP_VSINDEX])
    font_dict = dict_int(0) + dict_int(0) + dict_op(OP_PRIVATE)
    assert len(font_dict) == 11
    private_at = fda_at + len(index([font_dict]))
    font_dict = dict_int(len(private)) + dict_int(private_at) + dict_op(OP_PRIVATE)
    fda = index([font_dict])
    at += len(fda)
    assert at == private_at
    at += len(private)
    cs_at = at
    top = (dict_int(fda_at) + dict_op(OP_FD_ARRAY)
           + dict_int(cs_at) + dict_op(OP_CHAR_STRINGS)
           + dict_int(vstore_at) + dict_op(OP_VSTORE))
    assert len(top) == top_len
    cff2 = (bytes([2, 0, 5]) + be16(top_len) + top + b"\0\0\0\0" + vstore + fda + private
            + index(strings))

    # the OpenType wrapper
    segs = [(0xE100, 0xE102, 1), (0xFFFF, 0xFFFF, 0)]
    n = len(segs)
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(4) + be16(1) + be16(0)
           + b"".join(be16(e) for _, e, _ in segs) + be16(0)
           + b"".join(be16(s) for s, _, _ in segs)
           + b"".join(be16(((g - s) & 0xFFFF) if g else 1) for s, _, g in segs)
           + b"".join(be16(0) for _ in segs))
    cmap = be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub
    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 10, 10, 180, 160) + be16(0) + be16(8) + be16(2)
            + be16(0) + be16(0))
    hhea = be32(0x00010000) + struct.pack(">hhh", 900, -100, 0) + be16(300) + b"\0" * 22 + be16(N_GLYPHS)
    hmtx = b"".join(be16(200) + be16(0) for _ in range(N_GLYPHS))
    maxp = be32(0x00005000) + be16(N_GLYPHS)  # version 0.5: CFF outlines
    axis = b"wght" + be32(400 * 65536) + be32(400 * 65536) + be32(900 * 65536) + be16(0) + be16(256)
    instance = be16(257) + be16(0) + be32(900 * 65536)
    fvar = (be32(0x00010000) + be16(16) + be16(2) + be16(1) + be16(20) + be16(1) + be16(8)
            + axis + instance)
    style = "Black".encode("utf-16-be")
    name = (be16(0) + be16(1) + be16(6 + 12)  # the strings follow the 12-byte record
            + struct.pack(">HHHHHH", 3, 1, 0x409, 257, len(style), 0) + style)
    tables = {b"CFF2": cff2, b"cmap": cmap, b"fvar": fvar, b"head": head, b"hhea": hhea,
              b"hmtx": hmtx, b"maxp": maxp, b"name": name}
    tags = sorted(tables)
    n = len(tags)
    sr = 16
    while sr * 2 <= n * 16:
        sr *= 2
    header = struct.pack(">IHHHH", 0x4F54544F, n, sr, sr.bit_length() - 1, n * 16 - sr)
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
    data = build()
    with open(out, "wb") as f:
        f.write(data)
    print(f"generated {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
