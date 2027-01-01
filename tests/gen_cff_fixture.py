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

    python3 tests/gen_cff_fixture.py --cid OUT.otf

writes the CID-keyed fixture instead: a font DICT array of two DICTs
chosen per glyph by an FDSelect of format 3, the second font DICT's
Subrs INDEX placed well past its private DICT (the offset is relative
to the DICT's start and is not bounded by the DICT's size — Noto Sans
CJK's 18 font DICTs keep their subrs hundreds of bytes to a megabyte
beyond a 20-40 byte DICT), a FontMatrix, nested local subrs and CIDs
in the charset (tests/cff_regression.c reads every point):

  gid 1    font DICT 0, which has no subrs: a square drawn directly
  gid 2    font DICT 1: a square drawn by its local subr 0
  gid 3    font DICT 1: local subr 1 moves the pen and calls subr 0

The cmap maps U+E101..U+E103.
"""
import struct
import sys

UPEM = 1000
N_GLYPHS = 6
CID_N_GLYPHS = 4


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
    segs = [(0xE101, 0xE101 + N_GLYPHS - 2, 1), (0xFFFF, 0xFFFF, 0)]
    return otf(cff, segs, N_GLYPHS)


def dict_real(v):
    """a DICT real number operand (the nibble encoding)"""
    text = ("%g" % v).upper()
    nibbles = {"0": 0x0, "1": 0x1, "2": 0x2, "3": 0x3, "4": 0x4, "5": 0x5, "6": 0x6, "7": 0x7,
               "8": 0x8, "9": 0x9, ".": 0xA, "E": 0xB, "-": 0xE}
    out = b"\x1e"
    ns = [nibbles[c] for c in text] + [0xF]
    if len(ns) % 2:
        ns.append(0xF)
    for i in range(0, len(ns), 2):
        out += bytes([(ns[i] << 4) | ns[i + 1]])
    return out


def build_cid():
    """a CID-keyed CFF (ROS, FDArray, FDSelect)"""
    notdef = ENDCHAR
    # font DICT 0 has no subrs: the square is drawn directly
    direct = cs_num(50) + cs_num(50) + RMOVETO
    direct += b"".join(cs_num(v) for v in (400, 0, 0, 400, -400, 0)) + RLINETO
    direct += ENDCHAR
    # two local subrs: the bias of 107 or fewer subrs is 107
    bias = 107
    subr_square = (b"".join(cs_num(v) for v in (400, 0, 0, 400, -400, 0)) + RLINETO + RETURN)
    subr_move = cs_num(100) + cs_num(100) + RMOVETO + cs_num(-bias) + CALLSUBR + RETURN
    via_subr = cs_num(50) + cs_num(50) + RMOVETO + cs_num(-bias) + CALLSUBR + ENDCHAR
    nested = cs_num(1 - bias) + CALLSUBR + ENDCHAR
    charstrings_ = [notdef, direct, via_subr, nested]

    # the layout: header, Name INDEX, Top DICT, String INDEX, global
    # subrs, charset, FDSelect, FDArray, the private DICTs, a gap, the
    # local subrs of font DICT 1, the charstrings
    ros = dict_int(0) + dict_int(391) + dict_int(392) + dict_op(1230)  # Adobe Identity
    matrix = dict_real(0.001) + bytes([139]) * 5 + dict_op(1207)
    top_len = (len(ros) + len(matrix)
               + 2 * (5 + 1)  # charset, CharStrings: one operand, one byte of operator
               + 2 * (5 + 2))  # FDArray, FDSelect: an escape operator's two bytes
    at = 4
    at += len(index([b"FDKCID"]))
    at += len(index([b"\0" * top_len]))
    at += len(index([]))
    at += len(index([]))
    charset_at = at
    # charset format 0: the CID of every glyph but notdef
    charset = b"\0" + b"".join(be16(gid) for gid in range(1, CID_N_GLYPHS))
    at += len(charset)
    fdselect_at = at
    # FDSelect format 3: glyphs 0-1 are font DICT 0's, 2-3 font DICT 1's
    fdselect = b"\x03" + be16(2) + be16(0) + b"\0" + be16(2) + b"\x01" + be16(CID_N_GLYPHS)
    at += len(fdselect)
    # the font DICTs hold only their Private [size, offset]
    fd_len = 2 * 5 + 1
    fda_at = at
    at += len(index([b"\0" * fd_len, b"\0" * fd_len]))
    private0_at = at
    # private DICT 0: nominalWidthX only
    private0 = dict_int(0) + dict_op(21)
    at += len(private0)
    private1_at = at
    # private DICT 1: its Subrs INDEX lies SUBR_GAP bytes past the DICT's end
    private1 = b"\0" * (5 + 1 + 5 + 1)  # Subrs, nominalWidthX
    subr_gap = 200
    subrs_at = private1_at + len(private1) + subr_gap
    private1 = dict_int(subrs_at - private1_at) + dict_op(19) + dict_int(0) + dict_op(21)
    assert len(private1) == 12
    at = subrs_at
    at += len(index([subr_square, subr_move]))
    cs_at = at
    top = (ros + matrix + dict_int(charset_at) + dict_op(15) + dict_int(cs_at) + dict_op(17)
           + dict_int(fdselect_at) + dict_op(1237) + dict_int(fda_at) + dict_op(1236))
    assert len(top) == top_len, (len(top), top_len)
    fd0 = dict_int(len(private0)) + dict_int(private0_at) + dict_op(18)
    fd1 = dict_int(len(private1)) + dict_int(private1_at) + dict_op(18)
    assert len(fd0) == len(fd1) == fd_len
    cff = (bytes([1, 0, 4, 4]) + index([b"FDKCID"]) + index([top]) + index([]) + index([])
           + charset + fdselect + index([fd0, fd1]) + private0 + private1 + b"\0" * subr_gap
           + index([subr_square, subr_move]) + index(charstrings_))

    # the OpenType wrapper
    segs = [(0xE101, 0xE103, 1), (0xFFFF, 0xFFFF, 0)]
    return otf(cff, segs, CID_N_GLYPHS)


def otf(cff, segs, n_glyphs):
    """wrap a 'CFF' table into an OpenType font ('OTTO')"""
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
    hhea = (be32(0x00010000) + struct.pack(">hhh", 900, -100, 0) + be16(1000) + b"\0" * 22
            + be16(n_glyphs))
    hmtx = b"".join(be16(1000) + be16(0) for _ in range(n_glyphs))
    maxp = be32(0x00005000) + be16(n_glyphs)  # version 0.5: CFF outlines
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
    cid = len(sys.argv) == 3 and sys.argv[1] == "--cid"
    if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and not cid):
        sys.stderr.write(__doc__)
        return 2
    path = sys.argv[2] if cid else sys.argv[1]
    with open(path, "wb") as f:
        f.write(build_cid() if cid else build())
    return 0


if __name__ == "__main__":
    sys.exit(main())
