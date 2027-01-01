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
