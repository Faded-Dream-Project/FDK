#!/usr/bin/env python3
"""Generate FDK's colour bitmap fixture: a tiny TrueType font whose
glyphs 6..15 carry PNG bitmaps in CBLC/CBDT, through every index
subtable and image format combination a colour font may use.

Strike 1 (ppem 20), eight pixels per glyph bitmap:
  gids 6-7   index format 1, image format 17 (small metrics, PNG)
  gids 8-9   index format 3, image format 17 (16-bit offsets)
  gids 10-11 index format 2, image format 18 (one size and metrics for all)
  gids 12-13 index format 4, image format 17 (sparse glyph ids, 16-bit offsets)
  gids 14-15 index format 5, image format 18 (sparse glyph ids)
Strike 2 (ppem 40): gids 6-15 index format 1, image format 19 (big
metrics, PNG), sixteen-pixel bitmaps in other colours.

Each bitmap is a solid colour (one per glyph and strike), 8 or 16
pixels wide and high, bearing (1, 7) or (2, 14), advance 10 or 20. The
cmap maps U+E000..U+E009 to gids 6..15 (format 4); glyphs 1-5 are the
plain fixture letters. Usage: python3 tests/gen_emoji_font.py OUT.ttf
"""
import struct
import sys
import zlib

UPEM = 100
N_GLYPHS = 16
COLORS = [(0xE0, 0x10, 0x10), (0x10, 0xE0, 0x10), (0x10, 0x10, 0xE0),
          (0xE0, 0xE0, 0x10), (0xE0, 0x10, 0xE0), (0x10, 0xE0, 0xE0),
          (0xC0, 0x80, 0x10), (0x80, 0x10, 0xC0), (0x10, 0x80, 0xC0), (0x80, 0xC0, 0x10)]


def be16(v):
    return struct.pack(">H", v)


def be32(v):
    return struct.pack(">I", v)


def png(w, h, colour):
    """A solid-colour PNG (8-bit RGB, no interlace)."""
    raw = b"".join(b"\0" + bytes(colour) * w for _ in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9))
            + chunk(b"IEND", b""))


def small_metrics(w, bx, by, adv):
    return bytes([w, w, bx & 0xFF, by & 0xFF, adv])


def big_metrics(w, bx, by, adv):
    return small_metrics(w, bx, by, adv) + bytes([0, 0, w])


GLYF_LEN = 30  # the triangle's bytes, padded to even for the short loca


def glyf_square():
    """a filled triangle (10,10)-(60,10)-(60,70): every glyph of the
    fixture. One contour ending at point 2, no instructions, three
    on-curve points with 16-bit coordinates."""
    body = (be16(1) + be16(10) + be16(10) + be16(60) + be16(70)
            + be16(2) + be16(0) + bytes([1, 1, 1])
            + be16(10) + be16(50) + be16(0) + be16(10) + be16(0) + be16(60))
    assert len(body) == 29
    return body + b"\0"


def build():
    # ---- the outlines: .notdef empty, then squares
    glyf = glyf_square() * N_GLYPHS  # .notdef: an empty outline (all points of a square? no: gid 0 has the square too, the fixture never draws it)
    loca = b"".join(be16(i * (GLYF_LEN // 2)) for i in range(N_GLYPHS + 1))
    # format 4 cmap: 0x20 -> 5, 0x41-0x43 -> 1-3, 0xE000-0xE009 -> 6-15
    segs = [(0x20, 0x20, 5), (0x41, 0x43, 1), (0xE000, 0xE009, 6), (0xFFFF, 0xFFFF, 0)]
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
    cmap = be16(0) + be16(1) + be16(3) + be16(1) + be32(12) + sub
    head = (be32(0x00010000) + be32(0) + be32(0) + be32(0x5F0F3CF5) + be16(0) + be16(UPEM)
            + b"\0" * 16 + struct.pack(">hhhh", 10, 10, 60, 70)
            + be16(0) + be16(8) + be16(2) + be16(0) + be16(0))
    hhea = be32(0x00010000) + struct.pack(">hhh", 90, -10, 0) + be16(60) + b"\0" * 22 + be16(N_GLYPHS)
    hmtx = b"".join(be16(60) + be16(0) for _ in range(N_GLYPHS))
    maxp = be32(0x00010000) + be16(N_GLYPHS) + b"\0" * 26

    # ---- strike 1 (ppem 20): index subtables of formats 1..5
    image_buf = [b""]
    entries = []  # (first, last, subtable bytes)

    def add(png_data):
        off = len(image_buf[0])
        image_buf[0] += png_data
        return off

    # format 1 / image 17: small metrics + length + PNG; offsets for n+1
    recs = [small_metrics(8, 1, 7, 10) + be32(len(png(8, 8, c))) + png(8, 8, c) for c in COLORS[0:2]]
    offsets = [0]
    for r in recs:
        add(r)
        offsets.append(len(image_buf[0]))
    sub1 = be16(1) + be16(17) + be32(0) + b"".join(be32(o) for o in offsets)
    entries.append((6, 7, sub1))

    # format 3 / image 17: 16-bit offsets
    recs = [small_metrics(8, 1, 7, 10) + be32(len(png(8, 8, c))) + png(8, 8, c) for c in COLORS[2:4]]
    offsets = [len(image_buf[0])]  # the 16-bit offsets are relative to the data base (0)
    for r in recs:
        add(r)
        offsets.append(len(image_buf[0]))
    sub3 = be16(3) + be16(17) + be32(0) + b"".join(be16(o) for o in offsets)
    entries.append((8, 9, sub3))

    # format 2 / image 18: one size and big metrics; PNG only
    p = be32(len(png(8, 8, COLORS[4]))) + png(8, 8, COLORS[4])
    q = be32(len(png(8, 8, COLORS[5]))) + png(8, 8, COLORS[5])
    assert len(p) == len(q)
    off = add(p)
    add(q)
    sub2 = be16(2) + be16(18) + be32(off) + be32(len(p)) + big_metrics(8, 1, 7, 10)
    entries.append((10, 11, sub2))

    # format 4 / image 17: sparse glyphs, (glyph id, 16-bit offset) pairs
    # with one more pair for the last glyph's end
    pairs = b""
    offsets = [len(image_buf[0])]
    for gid, c in ((12, COLORS[6]), (13, COLORS[7])):
        r = small_metrics(8, 1, 7, 10) + be32(len(png(8, 8, c))) + png(8, 8, c)
        add(r)
        offsets.append(len(image_buf[0]))
    for k, gid in enumerate((12, 13)):
        pairs += be16(gid) + be16(offsets[k])
    pairs += be16(0) + be16(offsets[2])
    sub4 = be16(4) + be16(17) + be32(0) + be32(2) + pairs
    entries.append((12, 13, sub4))

    # format 5 / image 18: one size and big metrics, sparse glyph ids, PNG only
    p = be32(len(png(8, 8, COLORS[8]))) + png(8, 8, COLORS[8])
    q = be32(len(png(8, 8, COLORS[9]))) + png(8, 8, COLORS[9])
    assert len(p) == len(q)
    off = add(p)
    add(q)
    sub5 = (be16(5) + be16(18) + be32(off) + be32(len(p)) + big_metrics(8, 1, 7, 10)
            + be32(2) + be16(14) + be16(15))
    entries.append((14, 15, sub5))

    # the index subtable array, then the subtables after it
    array_size = 8 * len(entries)
    array = b""
    subs = b""
    for first, last, sb in entries:
        array += be16(first) + be16(last) + be32(array_size + len(subs))
        subs += sb
    # BitmapSizeTable: hori and vert line metrics (10 bytes each), glyph range,
    # ppem, bit depth 32, flags 1 (horizontal)
    line = b"\0" * 12  # sbitLineMetrics (12 bytes in CBLC), unread here
    strike1 = (be32(8 + 48 * 2) + be32(array_size + len(subs)) + be32(len(entries)) + be32(0)
               + line + line + be16(6) + be16(15) + bytes([20, 20, 32, 1]))

    # ---- strike 2 (ppem 40): format 1 / image 19, big metrics, 16-px bitmaps
    recs = [big_metrics(16, 2, 14, 20) + be32(len(png(16, 16, c))) + png(16, 16, c)
            for c in reversed(COLORS)]
    offsets = [len(image_buf[0])]  # strike 2's data base, then offsets relative to it
    for r in recs:
        add(r)
        offsets.append(len(image_buf[0]))
    sub_s2 = be16(1) + be16(19) + be32(offsets[0]) + b"".join(be32(o - offsets[0]) for o in offsets)
    array2 = be16(6) + be16(15) + be32(8)
    strike2 = (be32(8 + 48 * 2 + len(array) + len(subs)) + be32(8 + len(sub_s2)) + be32(1)
               + be32(0) + line + line + be16(6) + be16(15) + bytes([40, 40, 32, 1]))
    cblc = (be32(0x00020000) + be32(2) + strike1 + strike2 + array + subs + array2 + sub_s2)
    images = image_buf[0]

    tables = {b"CBDT": images, b"CBLC": cblc, b"cmap": cmap, b"glyf": glyf, b"head": head,
              b"hhea": hhea, b"hmtx": hmtx, b"loca": loca, b"maxp": maxp}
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


def main():
    out = sys.argv[1]
    data = build()
    with open(out, "wb") as f:
        f.write(data)
    print(f"generated {out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
