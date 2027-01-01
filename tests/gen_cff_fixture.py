#!/usr/bin/env python3
"""Generate FDK's Type 2 fixture: an OpenType font whose outlines are
Type 1 charstrings (the 'CFF' table), written by hand.

The charstrings use the forms a font generator rarely emits together and
the interpreter has to get exactly right (tests/cff_regression.c compares
every point with the values computed here):

  gid 1 'nums'    shortint operands (the 28 opcode) and the 16.16 fixed
                  form (255), positive and negative
  gid 2 'hvvh'    hvcurveto with its optional fifth argument (the end
                  point leaves the vertical), vhcurveto without
  gid 3 'hhvv'    hhcurveto and vvcurveto with an odd number of
                  arguments (the first one moves the first control point
                  on the other axis)
  gid 4 'cl'      rcurveline (two curves, then a line) and rlinecurve
                  (two lines, then a curve)
  gid 5 'hints'   a subroutine that takes the width and declares six
                  stems, three more stems in the charstring, then a
                  hint mask whose two bytes cover the nine (the count
                  spans the subroutine); the outline follows the mask

Units per em 1000, the advances 1000; the cmap maps U+E101..U+E105.
Usage: python3 tests/gen_cff_fixture.py OUT.otf
"""
import struct
import sys

UPEM = 1000
N_GLYPHS = 6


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


def index(entries, cff2=False):
    """an INDEX of byte strings: the count (uint32 in CFF2, uint16 in
    CFF), the offset size, the 1-based offsets"""
    if not entries:
        return b"\0\0\0\0" if cff2 else b"\0\0"
    data = b"".join(entries)
    size = 1 if len(data) + 1 < 256 else 2 if len(data) + 1 < 65536 else 4
    offsets = [1]
    for e in entries:
        offsets.append(offsets[-1] + len(e))
    out = (be32(len(entries)) if cff2 else be16(len(entries))) + bytes([size])
    for o in offsets:
        out += o.to_bytes(size, "big")
    return out + data


def cs_num(v):
    """a Type 2 charstring number in its shortest form"""
    if -107 <= v <= 107:
        return bytes([v + 139])
    if 108 <= v <= 1131:
        v -= 108
        return bytes([(v >> 8) + 247, v & 255])
    if -1131 <= v <= -108:
        v = -v - 108
        return bytes([(v >> 8) + 251, v & 255])
    return b"\x1c" + struct.pack(">h", v)


def cs_short(v):
    """the same number in the shortint form (opcode 28)"""
    return b"\x1c" + struct.pack(">h", v)


def cs_fixed(v):
    """the 16.16 fixed form (opcode 255)"""
    return b"\xff" + struct.pack(">i", int(round(v * 65536)))


HSTEM = b"\x01"
VSTEMHM = b"\x17"
HSTEMHM = b"\x12"
HINTMASK = b"\x14"
RMOVETO = b"\x15"
RLINETO = b"\x05"
RCURVELINE = b"\x18"
RLINECURVE = b"\x19"
VVCURVETO = b"\x1a"
HHCURVETO = b"\x1b"
VHCURVETO = b"\x1e"
HVCURVETO = b"\x1f"
CALLSUBR = b"\x0a"
RETURN = b"\x0b"
ENDCHAR = b"\x0e"

# the glyph names of the standard strings (SIDs 34..) the charset uses
FIRST_SID = 34  # 'A'


def charstrings():
    notdef = ENDCHAR

    # a square: every operand a shortint, two of them the fixed form
    nums = cs_short(100) + cs_fixed(-100) + RMOVETO
    nums += cs_short(400) + cs_short(0) + RLINETO
    nums += cs_short(0) + cs_fixed(500) + RLINETO
    nums += cs_short(-400) + cs_short(0) + RLINETO
    nums += ENDCHAR

    # a curve whose first tangent is horizontal and whose end point the
    # fifth argument moves off the vertical, then one whose first tangent
    # is vertical and whose end point stays level
    hvvh = cs_num(100) + cs_num(100) + RMOVETO
    hvvh += cs_num(100) + cs_num(50) + cs_num(100) + cs_num(100) + cs_num(40) + HVCURVETO
    hvvh += cs_num(50) + cs_num(-100) + cs_num(50) + cs_num(-100) + VHCURVETO
    hvvh += ENDCHAR

    # hhcurveto with five arguments: the first moves the first control
    # point up; vvcurveto with five: the first moves it right
    hhvv = cs_num(100) + cs_num(100) + RMOVETO
    hhvv += cs_num(20) + cs_num(40) + cs_num(60) + cs_num(30) + cs_num(40) + HHCURVETO
    hhvv += cs_num(10) + cs_num(30) + cs_num(20) + cs_num(-30) + cs_num(50) + VVCURVETO
    hhvv += ENDCHAR

    # two curves and a line, then two lines and a curve
    cl = cs_num(100) + cs_num(100) + RMOVETO
    cl += (b"".join(cs_num(v) for v in (50, 50, 50, 100, 100, 100, 0, -100, -100, 0, -100, -100,
                                         -50, 0))
           + RCURVELINE)
    cl += (b"".join(cs_num(v) for v in (0, 50, 50, 0, -50, -50, 0, 0, 0, 50))
           + RLINECURVE)
    cl += ENDCHAR

    # the width (the odd argument of the first stem) and six stems in a
    # subroutine, three more in the charstring, a mask of two bytes for
    # the nine, then a square drawn from the mask on
    subr0 = (cs_num(700) + b"".join(cs_num(v) for v in (10, 20, 30, 40, 50, 60, 70, 80, 90, 100,
                                                         110, 120))
             + HSTEM + RETURN)
    hints = cs_num(-107) + CALLSUBR  # local subr 0 (the bias of 33 or fewer)
    hints += b"".join(cs_num(v) for v in (10, 20, 30, 40, 50, 60)) + VSTEMHM
    hints += HINTMASK + b"\xff\xff"
    hints += cs_num(100) + cs_num(100) + RMOVETO
    hints += cs_num(200) + cs_num(0) + RLINETO
    hints += cs_num(0) + cs_num(200) + RLINETO
    hints += cs_num(-200) + cs_num(0) + RLINETO
    hints += ENDCHAR
    return [notdef, nums, hvvh, hhvv, cl, hints], [subr0]


def build():
    strings, subrs = charstrings()
    # the layout: header, Name INDEX, Top DICT, String INDEX, global
    # subrs, charset, the private DICT, the local subrs, the charstrings
    top_len = 2 * (5 + 1) + (2 * 5 + 1)  # charset and CharStrings (one operand), Private (two)
    at = 4
    name_at = at
    at += len(index([b"FDKCFF"]))
    top_at = at
    at += len(index([b"\0" * top_len]))
    strings_at = at
    at += len(index([]))
    gsubrs_at = at
    at += len(index([]))
    charset_at = at
    # charset format 0: the name SIDs of glyphs 1..n-1
    charset = b"\0" + b"".join(be16(FIRST_SID + gid) for gid in range(1, N_GLYPHS))
    at += len(charset)
    private_at = at
    # the private DICT: Subrs (offset from the DICT's start), nominalWidthX
    private_len = 5 + 1 + 5 + 1
    subrs_at = private_at + private_len
    private = (dict_int(subrs_at - private_at) + dict_op(19) + dict_int(0) + dict_op(21))
    assert len(private) == private_len
    at += private_len
    at += len(index(subrs))
    cs_at = at
    top = (dict_int(charset_at) + dict_op(15) + dict_int(cs_at) + dict_op(17)
           + dict_int(private_len) + dict_int(private_at) + dict_op(18))
    assert len(top) == top_len
    cff = (bytes([1, 0, 4, 4]) + index([b"FDKCFF"]) + index([top]) + index([]) + index([])
           + charset + private + index(subrs) + index(strings))

    # the OpenType wrapper
    segs = [(0xE101, 0xE105, 1), (0xFFFF, 0xFFFF, 0)]
    n = len(segs)
    sub = (be16(4) + be16(16 + 8 * n) + be16(0) + be16(2 * n) + be16(4) + be16(1) + be16(0)
           + b"".join(be16(e) for _, e, _ in segs) + be16(0)
           + b"".join(be16(s) for s, _, _ in segs)
           + b"".join(be16(((g - s) & 0xFFFF) if g else 1) for s, _, g in segs)
           + b"".join(be16(0) for _ in segs))
    cmap = be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub
    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", -100, -100, 700, 700) + be16(0) + be16(8) + be16(2)
            + be16(0) + be16(0))
    hhea = be32(0x00010000) + struct.pack(">hhh", 900, -100, 0) + be16(1000) + b"\0" * 22 + be16(N_GLYPHS)
    hmtx = b"".join(be16(1000) + be16(0) for _ in range(N_GLYPHS))
    maxp = be32(0x00005000) + be16(N_GLYPHS)  # version 0.5: CFF outlines
    tables = {b"CFF ": cff, b"cmap": cmap, b"head": head, b"hhea": hhea, b"hmtx": hmtx,
              b"maxp": maxp}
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
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    return 0


if __name__ == "__main__":
    sys.exit(main())
