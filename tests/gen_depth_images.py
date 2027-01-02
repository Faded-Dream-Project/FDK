#!/usr/bin/env python3
"""Generate FDK's 16-bit picture fixtures for tests/depth_regression.c,
with no library beyond Python's own.

PNGs with 16-bit samples of every colour type — RGBA, RGB with a tRNS
colour, grey with a tRNS level, grey and alpha — and an interlaced RGBA
one (Adam7), with samples chosen to tell the full depth from the high
byte: neighbours that differ in the low byte only, values next to 0 and
to 65535, and alpha values between. build/depth_expect.txt lists the
16-bit RGBA of every pixel of every file as an independent evaluation of
the format says it must decode to (a smaller depth scales by v * 65535 /
(2^depth - 1), a transparent sample has alpha 0). An 8-bit grey PNG and a
PPM are there for the scaling of smaller depths (v * 257), and an
oriented 16-bit PNG (eXIf, orientation 6) for the turn.

When Pillow is installed its own decode of the 8-bit bytes of the RGB
and RGBA files is written to build/depth_pillow.txt as well (Pillow
keeps the high bytes of 16-bit colour pictures and the full depth of
16-bit grey ones, which go to depth_pillow16.txt).

Usage: python3 tests/gen_depth_images.py BUILD_DIR
"""
import os
import struct
import sys
import zlib

W, H = 4, 3

# RGBA samples: (r, g, b, a) per pixel; neighbours differ in low bytes only
RGBA = [
    (0x0000, 0xFFFF, 0x1234, 0xFFFF), (0x0001, 0xFFFE, 0x1235, 0xFFFE), (0x8000, 0x7FFF, 0x0000, 0x8000),
    (0x0100, 0x00FF, 0xFEFF, 0x0001), (0xFF80, 0x8001, 0x0101, 0xC000), (0xABCD, 0xABCE, 0xFFFF, 0x7FFF),
    (0x0203, 0x0405, 0x0607, 0x4000), (0xFFFF, 0x0000, 0x8000, 0x0000), (0x7FFF, 0x8000, 0xFFFF, 0xE000),
    (0x1000, 0x2000, 0x3000, 0x9000), (0x0FFF, 0x1FFF, 0x2FFF, 0x2000), (0x3000, 0x3001, 0x3002, 0xB000),
]


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def be16(v):
    return struct.pack(">H", v)


def png(path, depth, ctype, rows, extra=(), interlace=0):
    """rows: for interlace 0 a list of rows of sample tuples; for Adam7 the
    function writes the passes itself from the same rows"""
    w, h = len(rows[0]), len(rows)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, ctype, 0, 0, interlace))
    for kind, data in extra:
        out += chunk(kind, data)
    channels = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    width = depth // 8

    def sample(v):
        return v.to_bytes(width, "big") if depth == 16 else bytes([v])

    if not interlace:
        raw = b"".join(b"\x00" + b"".join(sample(v) for px in row for v in px) for row in rows)
    else:
        xstart = [0, 4, 0, 2, 0, 1, 0]
        ystart = [0, 0, 4, 0, 2, 0, 1]
        xstep = [8, 8, 4, 4, 2, 2, 1]
        ystep = [8, 8, 8, 4, 4, 2, 2]
        raw = b""
        for p in range(7):
            ys = list(range(ystart[p], h, ystep[p]))
            xs = list(range(xstart[p], w, xstep[p]))
            if not ys or not xs:
                continue
            for y in ys:
                raw += b"\x00" + b"".join(sample(v) for x in xs for v in rows[y][x])
    out += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(out)


def expected_rgba(depth, ctype, row):
    """the 16-bit RGBA of a row of samples (an independent evaluation)"""
    full = (1 << depth) - 1
    scale = lambda v: v * 65535 // full  # noqa: E731
    out = []
    for px in row:
        if ctype == 6:
            r, g, b, a = (scale(v) for v in px)
        elif ctype == 4:
            r = g = b = scale(px[0])
            a = scale(px[1])
        elif ctype == 2:
            r, g, b = (scale(v) for v in px)
            a = 0 if (px[0], px[1], px[2]) == TRNS_RGB else 65535
        else:
            r = g = b = scale(px[0])
            a = 0 if px[0] == TRNS_GRAY else 65535
        out.append((r, g, b, a))
    return out


TRNS_RGB = (0x0100, 0x00FF, 0xFEFF)  # the colour of pixel (3, 2) and of (3, 0): both are transparent
TRNS_GRAY = 0x00FF


def tiff(path, big, tags, strip_data, rows_per_strip=None):
    """a baseline TIFF written by hand: `tags` is a list of (tag, type,
    count, values) with type 3 (SHORT, 2 bytes) or 4 (LONG, 4 bytes);
    the strips are stored after the IFD in the order of the data; an
    image of one strip unless rows_per_strip splits `strip_data` (a
    list of rows)"""
    e = ">" if big else "<"
    out = (b"MM\x00\x2a" if big else b"II\x2a\x00") + struct.pack(e + "I", 8)

    def strip_bytes(rows):
        return b"".join(rows)

    strips = [strip_bytes(strip_data)]
    if rows_per_strip:
        strips = [strip_bytes(strip_data[i:i + rows_per_strip]) for i in range(0, len(strip_data), rows_per_strip)]
    elif len(strip_data) == 1 and isinstance(strip_data[0], bytes) and not isinstance(strip_data[0], str):
        strips = [strip_data[0]]  # one ready strip (compressed)
    # the IFD: the strip offsets and counts are tags 273 and 279
    entries = sorted(tags + [(273, 4, len(strips), None), (279, 4, len(strips), [len(st) for st in strips])])
    ifd_len = 2 + 12 * len(entries) + 4
    data_off = 8 + ifd_len
    # pass 1: the values too large for the entry (the strip offsets
    # among them: their size is known, their values come in pass 2)
    data = b""
    slots = {}
    for tag, typ, count, vals in entries:
        size = 2 if typ == 3 else 4
        n = count if tag != 273 else len(strips)
        if size * n <= 4:
            slots[tag] = (False, 0)
            continue
        slots[tag] = (True, len(data))
        data += b"\0" * (size * n)
        if size * n % 2:
            data += b"\0"
    strip_base = data_off + len(data)
    # pass 2: the values
    for tag, typ, count, vals in entries:
        size = 2 if typ == 3 else 4
        if tag == 273:
            vals = []
            off = strip_base
            for st in strips:
                vals.append(off)
                off += len(st)
        raw = b"".join(struct.pack(e + ("H" if typ == 3 else "I"), v) for v in vals)
        inline, at = slots[tag]
        if inline:
            data = data[:at] + raw + data[at + len(raw):]
        else:
            slots[tag] = (False, raw.ljust(4, b"\0"))
    out += struct.pack(e + "H", len(entries))
    for tag, typ, count, vals in entries:
        inline, at = slots[tag]
        out += struct.pack(e + "HHI", tag, typ, count)
        out += struct.pack(e + "I", data_off + at) if inline else at
    out += struct.pack(e + "I", 0)
    return out + data + b"".join(strips)


def tiff_samples(rows, big, width=2):
    """the sample bytes of rows of sample tuples, 2 bytes each"""
    e = ">" if big else "<"
    return [b"".join(struct.pack(e + "H", v) for px in row for v in px) for row in rows]


def main():
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)

    def write(name, data):
        with open(os.path.join(out, name), "wb") as f:
            f.write(data)

    files = []
    rows_rgba = [[RGBA[y * W + x] for x in range(W)] for y in range(H)]
    png(os.path.join(out, "depth_rgba16.png"), 16, 6, rows_rgba)
    files.append(("depth_rgba16.png", 16, 6, rows_rgba))

    rows_rgb = [[px[:3] for px in row] for row in rows_rgba]
    rows_rgb[2][3] = TRNS_RGB
    png(os.path.join(out, "depth_rgb16.png"), 16, 2, rows_rgb, extra=[(b"tRNS", be16(TRNS_RGB[0]) + be16(TRNS_RGB[1]) + be16(TRNS_RGB[2]))])
    files.append(("depth_rgb16.png", 16, 2, rows_rgb))

    rows_gray = [[(px[0],) for px in row] for row in rows_rgba]
    rows_gray[1][2] = (TRNS_GRAY,)
    png(os.path.join(out, "depth_gray16.png"), 16, 0, rows_gray, extra=[(b"tRNS", be16(TRNS_GRAY))])
    files.append(("depth_gray16.png", 16, 0, rows_gray))

    rows_ga = [[(px[0], px[3]) for px in row] for row in rows_rgba]
    png(os.path.join(out, "depth_ga16.png"), 16, 4, rows_ga)
    files.append(("depth_ga16.png", 16, 4, rows_ga))

    png(os.path.join(out, "depth_rgba16_adam7.png"), 16, 6, rows_rgba, interlace=1)
    files.append(("depth_rgba16_adam7.png", 16, 6, rows_rgba))

    # an oriented picture: the same rows with an eXIf chunk saying 6
    rows_turned = [[(px[0] ^ 0x0101, px[1], px[2], px[3]) for px in row] for row in rows_rgba]
    exif = b"Exif\0\0" + b"MM\0*" + be32(8) + be16(1) + be16(0x0112) + be16(3) + be32(1) + be16(6) * 2 + be32(0)
    png(os.path.join(out, "depth_orient16.png"), 16, 6, rows_turned, extra=[(b"eXIf", exif[6:])])
    files.append(("depth_orient16.png", 16, 6, rows_turned))

    rows_gray8 = [[(px[0] >> 8,) for px in row] for row in rows_rgba]
    png(os.path.join(out, "depth_gray8.png"), 8, 0, rows_gray8, extra=[(b"tRNS", be16(TRNS_GRAY))])
    files.append(("depth_gray8.png", 8, 0, rows_gray8))

    ppm = b"P6\n%d %d\n255\n" % (W, H) + bytes(v for row in rows_rgba for px in row for v in (px[0] >> 8, px[1] >> 8, px[2] >> 8))
    write("depth_rgb8.ppm", ppm)

    # ---------------------------------------------------------- TIFFs ---
    # baseline TIFFs with 16-bit samples, written by hand: the same
    # samples as the PNGs, so the expectations are the same rows
    tiff_expect = []  # (name, rows of 16-bit (r, g, b, a))

    def size_tags(w, h, bits, spp, photo, extra=()):
        return [(256, 4, 1, [w]), (257, 4, 1, [h]), (258, 3, spp, [bits] * spp), (259, 3, 1, [1]),
                (262, 3, 1, [photo]), (277, 3, 1, [spp]), (284, 3, 1, [1])] + list(extra)

    # RGBA, little endian, unassociated alpha (ExtraSamples 2): one strip
    rows = [[(px[0], px[1], px[2], px[3]) for px in row] for row in rows_rgba]
    write("depth_rgba16.tiff", tiff("", False, size_tags(W, H, 16, 4, 2, [(338, 3, 1, [2])]), tiff_samples(rows, False)))
    tiff_expect.append(("depth_rgba16.tiff", rows))

    # RGB, big endian, two strips (two rows, then one)
    rows = [[px[:3] for px in row] for row in rows_rgba]
    write("depth_rgb16_be.tiff", tiff("", True, size_tags(W, H, 16, 3, 2) + [(278, 3, 1, [2])],
                                       tiff_samples(rows, True), rows_per_strip=2))
    tiff_expect.append(("depth_rgb16_be.tiff", [[px + (0xFFFF,) for px in row] for row in rows]))

    # grey, 16 bits, deflate-compressed with the differencing predictor
    # (every sample stores its difference from the one before it, from
    # zero at the strip's start; the predictor belongs to the compressed
    # layouts, as libtiff reads it)
    rows = [[(px[0],) for px in row] for row in rows_rgba]
    differenced = []
    for row in rows:
        prev = 0
        out_row = []
        for (v,) in row:
            out_row.append(((v - prev) & 0xFFFF,))
            prev = v
        differenced.append(out_row)
    tags = [t for t in size_tags(W, H, 16, 1, 1, [(317, 3, 1, [2])]) if t[0] != 259] + [(259, 3, 1, [8])]
    write("depth_gray16_pred.tiff", tiff("", False, tags, [zlib.compress(b"".join(tiff_samples(differenced, False)))]))
    tiff_expect.append(("depth_gray16_pred.tiff", [[(v, v, v, 0xFFFF) for (v,) in row] for row in rows]))

    # grey with alpha, 16 bits, associated (premultiplied) alpha: the
    # stored colour is half of the full one under alpha 0x8000 and
    # scales back up on load (the division rounds down)
    rows = []
    for y in range(H):
        row = []
        for x in range(W):
            v = rows_rgba[y][x][0]
            a = 0x8000 if (x + y) % 2 else 0xFFFF
            row.append((v * a // 0xFFFF, a))
        rows.append(row)
    full = [[rows_rgba[y][x][0] for x in range(W)] for y in range(H)]
    write("depth_ga16_assoc.tiff", tiff("", False, size_tags(W, H, 16, 2, 1, [(338, 3, 1, [1])]),
                                        tiff_samples(rows, False)))
    def unassociated(x, y):
        stored, a = rows[y][x]
        if a == 0xFFFF:
            return stored
        return min(0xFFFF, stored * 0xFFFF // a)

    tiff_expect.append(("depth_ga16_assoc.tiff", [[(unassociated(x, y),) * 3 + (rows[y][x][1],) for x in range(W)]
                                                  for y in range(H)]))

    # an 8-bit grey and an 8-bit palette: scaled by 257 on load; the
    # palette's colours are 16-bit in the file and stay as they are
    rows = [[(px[0] >> 8,) for px in row] for row in rows_rgba]
    write("depth_gray8.tiff", tiff("", False, size_tags(W, H, 8, 1, 1), [bytes(v for px in row for v in px) for row in rows]))
    tiff_expect.append(("depth_gray8.tiff", [[(v * 257, v * 257, v * 257, 0xFFFF) for (v,) in row] for row in rows]))

    palette = [(0x1234, 0x5678, 0x9ABC), (0xFFFF, 0x0001, 0x8000), (0x0100, 0xFEFF, 0x7FFF)]
    rows = [[((x + y) % 3,) for x in range(W)] for y in range(H)]
    cmap = []
    for channel in range(3):
        for i in range(256):
            cmap.append(palette[i][channel] if i < 3 else 0)
    write("depth_palette8.tiff", tiff("", False, size_tags(W, H, 8, 1, 3, [(320, 3, 3 * 256, cmap)]),
                                      [bytes(v for px in row for v in px) for row in rows]))
    tiff_expect.append(("depth_palette8.tiff", [[palette[(x + y) % 3] + (0xFFFF,) for x in range(W)] for y in range(H)]))

    # CMYK, 16 bits: the ink coverage times the black plate, inverted
    cmyk = [[(0x1000, 0x2000, 0x3000, 0x4000), (0xFFFF, 0x8000, 0, 0xFFFF), (0, 0, 0, 0), (0x1234, 0x1234, 0x1234, 0xFFFF)],
            [(0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF), (0x8000, 0x8000, 0x8000, 0x8000), (1, 2, 3, 0xFFFF), (0xFFFF, 0, 0xFFFF, 0x8000)],
            [(0x5555, 0x5555, 0x5555, 0x5555), (0, 0xFFFF, 0, 0xFFFF), (0xFFFF, 0, 0, 0x8000), (0x0FFF, 0xF000, 0x00FF, 0xFFFF)]]

    def cmyk_to_rgb(c, m, y, k):
        return tuple(0xFFFF - (v * k // 0xFFFF) for v in (c, m, y))

    write("depth_cmyk16.tiff", tiff("", True, size_tags(W, H, 16, 4, 5), tiff_samples(cmyk, True)))
    tiff_expect.append(("depth_cmyk16.tiff", [[cmyk_to_rgb(*px) + (0xFFFF,) for px in row] for row in cmyk]))

    # deflate-compressed RGBA, 16 bits: the strip is a zlib stream
    rows = [[(px[0], px[1], px[2], px[3]) for px in row] for row in rows_rgba]
    tags = [t for t in size_tags(W, H, 16, 4, 2, [(338, 3, 1, [2])]) if t[0] != 259] + [(259, 3, 1, [8])]
    write("depth_rgba16_deflate.tiff", tiff("", False, tags, [zlib.compress(b"".join(tiff_samples(rows, False)))]))
    tiff_expect.append(("depth_rgba16_deflate.tiff", rows))

    # an oriented TIFF: the orientation tag (274) says 6
    rows = [[(px[0] ^ 0x0101, px[1], px[2], px[3]) for px in row] for row in rows_rgba]
    write("depth_orient16.tiff", tiff("", False, size_tags(W, H, 16, 4, 2, [(338, 3, 1, [2]), (274, 3, 1, [6])]),
                                      tiff_samples(rows, False)))
    tiff_expect.append(("depth_orient16.tiff", rows))

    with open(os.path.join(out, "depth_expect.txt"), "w") as f:
        for name, depth, ctype, rows in files:
            turned = name == "depth_orient16.png"
            expected = [expected_rgba(depth, ctype, row) for row in rows]
            for y in range(H):
                for x in range(W):
                    r, g, b, a = expected[y][x]
                    if turned:
                        # orientation 6: the stored (x, y) lands at (h - 1 - y, x)
                        f.write("%s %d %d %d %d %d %d\n" % (name, H - 1 - y, x, r, g, b, a))
                    else:
                        f.write("%s %d %d %d %d %d %d\n" % (name, x, y, r, g, b, a))
        # the PPM at 8 bits scaled: v * 257
        for y in range(H):
            for x in range(W):
                f.write("depth_rgb8.ppm %d %d %d %d %d 65535\n" % (x, y, ((rows_rgba[y][x][0] >> 8) * 257),
                                                                   ((rows_rgba[y][x][1] >> 8) * 257),
                                                                   ((rows_rgba[y][x][2] >> 8) * 257)))
        # the TIFFs: their 16-bit samples as stored (the oriented one turned)
        for name, rows in tiff_expect:
            turned = name == "depth_orient16.tiff"
            for y in range(H):
                for x in range(W):
                    r, g, b, a = rows[y][x]
                    if turned:
                        f.write("%s %d %d %d %d %d %d\n" % (name, H - 1 - y, x, r, g, b, a))
                    else:
                        f.write("%s %d %d %d %d %d %d\n" % (name, x, y, r, g, b, a))

    try:
        from PIL import Image
    except ImportError:
        print("gen_depth_images: Pillow is not installed: its decode is not written")
        return 0
    lines8, lines16 = [], []
    for name, depth, ctype, rows in files:
        if name in ("depth_orient16.png", "depth_rgb16.png"):
            continue  # Pillow neither turns a PNG's eXIf nor applies a colour key on load; the generator's own evaluation covers them
        im = Image.open(os.path.join(out, name))
        if im.mode in ("I", "I;16", "I;16B", "I;16L", "I;16N"):
            px = list(im.getdata())
            lines16.append("%s %s" % (name, " ".join(str(v) for v in px)))
            continue
        rgb = im.convert("RGBA")
        for i, p in enumerate(rgb.getdata()):
            lines8.append("%s %d %d %d %d %d %d" % (name, i % W, i // W, p[0], p[1], p[2], p[3]))
    # the TIFFs Pillow decodes to 8 bits (the high bytes of the 16-bit
    # samples, the palette's colours): its decode against FDK's 8-bit
    # load, and the 16-bit grey one against the full depth (the CMYK
    # file converts through Pillow's own CMYK arithmetic, the oriented
    # one is not turned by Pillow, and grey with alpha at 16 bits is
    # not read by it)
    for name in ("depth_rgba16.tiff", "depth_rgb16_be.tiff", "depth_rgba16_deflate.tiff",
                 "depth_gray8.tiff", "depth_palette8.tiff"):
        im = Image.open(os.path.join(out, name))
        if im.mode in ("I", "I;16", "I;16B", "I;16L", "I;16N"):
            lines16.append("%s %s" % (name, " ".join(str(v) for v in im.getdata())))
            continue
        rgb = im.convert("RGBA")
        for i, p in enumerate(rgb.getdata()):
            lines8.append("%s %d %d %d %d %d %d" % (name, i % W, i // W, p[0], p[1], p[2], p[3]))
    im = Image.open(os.path.join(out, "depth_gray16_pred.tiff"))
    if im.mode in ("I", "I;16", "I;16B", "I;16L", "I;16N"):
        lines16.append("%s %s" % ("depth_gray16_pred.tiff", " ".join(str(v) for v in im.getdata())))
    with open(os.path.join(out, "depth_pillow.txt"), "w") as f:
        f.write("\n".join(lines8) + "\n")
    with open(os.path.join(out, "depth_pillow16.txt"), "w") as f:
        f.write("\n".join(lines16) + "\n")
    print("gen_depth_images: Pillow's decode of %d colour pixels and %d grey pictures written" % (len(lines8), len(lines16)))
    return 0


def be32(v):
    return struct.pack(">I", v)


if __name__ == "__main__":
    sys.exit(main())
