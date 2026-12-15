#!/usr/bin/env python3
"""Generate the deterministic test-image set for the FDK selftests.

PNGs of every colour type and bit depth (gray 1/2/4/8/16, rgb 8/16,
palette 1/2/4/8 with and without tRNS, gray+alpha, rgba 8/16, one
Adam7-interlaced rgba, one with a dynamic-Huffman zlib stream), plus
tiny BMP/PPM/TGA files and a 400x300 rgb PNG for the viewer test.

Usage: gen_test_images.py <output-dir>
"""
import os
import random
import struct
import sys
import zlib


def chunk(t, d):
    return (struct.pack(">I", len(d)) + t + d
            + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF))


def png(path, w, h, depth, ct, rows, pal=None, trns=None, interlace=0,
        raw=None):
    ihdr = struct.pack(">IIBBBBB", w, h, depth, ct, 0, 0, interlace)
    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
    if pal:
        out += chunk(b"PLTE", pal)
    if trns:
        out += chunk(b"tRNS", trns)
    if raw is None:
        raw = b"".join(b"\x00" + r for r in rows)
    out += chunk(b"IDAT", zlib.compress(raw, 9))
    out += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(out)


def main():
    d = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(d, exist_ok=True)

    png(d + "/g8.png", 4, 2, 8, 0,
        [bytes([10, 20, 30, 40]), bytes([50, 60, 70, 80])])
    png(d + "/g1.png", 8, 2, 1, 0, [bytes([0xAA]), bytes([0x55])])
    png(d + "/g16.png", 2, 1, 16, 0,
        [bytes([0x12, 0x34, 0x56, 0x78, 0xAB, 0xCD])])
    png(d + "/rgb8.png", 2, 1, 8, 2,
        [bytes([255, 0, 0, 0, 255, 0])])
    png(d + "/rgb16.png", 2, 1, 16, 2,
        [bytes([0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0])])
    png(d + "/pal8.png", 3, 1, 8, 3, [bytes([0, 1, 2])],
        pal=bytes([255, 0, 0, 0, 255, 0, 0, 0, 255]))
    png(d + "/pal4.png", 4, 1, 4, 3, [bytes([0x01, 0x23])],
        pal=bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0]))
    png(d + "/pal2.png", 8, 1, 2, 3, [bytes([0b00011011, 0b11100100])],
        pal=bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0]))
    png(d + "/paltrns.png", 2, 1, 8, 3, [bytes([0, 1])],
        pal=bytes([10, 20, 30, 40, 50, 60]), trns=bytes([128, 255]))
    png(d + "/ga8.png", 2, 1, 8, 4,
        [bytes([100, 255, 200, 128])])
    png(d + "/rgba8.png", 2, 1, 8, 6,
        [bytes([1, 2, 3, 255, 4, 5, 6, 0])])
    png(d + "/rgba16.png", 2, 1, 16, 6,
        [bytes([0, 1, 0, 2, 0, 3, 0xFF, 0xFF, 0, 4, 0, 5, 0, 6, 0, 0])])
    png(d + "/gtrns.png", 2, 1, 8, 0, [bytes([7, 9])],
        trns=struct.pack(">H", 7))

    # Adam7-interlaced 4x4 rgba: pixel(x,y) = (x*10, y*10, x+y, 255)
    G = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
         (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
    raw = b""
    for (xs, ys, xstep, ystep) in G:
        pw = (4 - xs + xstep - 1) // xstep
        ph = (4 - ys + ystep - 1) // ystep
        if pw <= 0 or ph <= 0:
            continue
        for sy in range(ph):
            row = b""
            for sx in range(pw):
                x, y = xs + sx * xstep, ys + sy * ystep
                row += bytes([x * 10 % 256, y * 10 % 256,
                              (x + y) % 256, 255])
            raw += b"\x00" + row
    png(d + "/adam7.png", 4, 4, 8, 6, [], interlace=1, raw=raw)

    # a PNG whose zlib stream uses dynamic Huffman blocks
    random.seed(7)
    data = bytes(random.randrange(256) for _ in range(5000)) + b"A" * 500
    rows = [data[i:i + 100] for i in range(0, 5500, 100)]
    png(d + "/dyn.png", 100, 55, 8, 0, rows)

    # BMP: 2x1 24-bit, red then green (BGR order, rows bottom-up)
    with open(d + "/t.bmp", "wb") as f:
        f.write(b"BM")
        f.write(struct.pack("<IHHI", 54 + 8, 0, 0, 54))
        f.write(struct.pack("<IiiHHIIiiII", 40, 2, 1, 1, 24, 0, 8,
                            0, 0, 0, 0))
        f.write(bytes([0, 0, 255, 0, 255, 0, 0, 0]))  # BGR red, green + pad
    # PPM: 2x1
    with open(d + "/t.ppm", "wb") as f:
        f.write(b"P6\n2 1\n255\n" + bytes([255, 0, 0, 0, 255, 0]))
    # TGA: 2x1 24-bit uncompressed truecolor, top-down (desc 0x20)
    with open(d + "/t.tga", "wb") as f:
        f.write(bytes([0, 0, 2]))          # id, cmap type, image type 2
        f.write(bytes(9))                    # cmap spec + x/y origin (0)
        f.write(struct.pack("<HH", 2, 1))   # width, height
        f.write(bytes([24, 0x20]))          # bpp, descriptor: top-left
        f.write(bytes([0, 0, 255, 0, 255, 0]))  # BGR: red, green

    # --- corrupt / truncated inputs: the decoder's error paths (bad
    # signature, truncated IDAT, bad CRC, unknown-but-critical chunk,
    # truncated file) — each must be REJECTED cleanly, not crash
    with open(d + "/g8.png", "rb") as f:
        good = f.read()
    with open(d + "/bad_sig.png", "wb") as f:
        f.write(b"\x89PNG\r\n\x1b\n" + good[8:])  # wrong byte 8
    with open(d + "/trunc_idat.png", "wb") as f:
        i = good.find(b"IDAT")
        f.write(good[:i + 8 + 5])  # header + a 5-byte IDAT stub
    with open(d + "/bad_crc.png", "wb") as f:
        i = good.find(b"IDAT")
        f.write(good[:i] + b"IDAT" + good[i + 8:i + 12]
                + b"\x00\x00\x00\x00"      # a wrong CRC
                + good[good.find(b"IEND") - 4:])
    with open(d + "/no_end.png", "wb") as f:
        i = good.find(b"IEND")
        f.write(good[:i])  # everything but the IEND chunk
    with open(d + "/crit_unknown.png", "wb") as f:
        # an unknown CRITICAL chunk (uppercase, outside the spec's set):
        # a conforming decoder must reject the file
        ihdr_end = good.find(b"IDAT")
        f.write(good[:ihdr_end] + chunk(b"ZZZZ", b"payload")
                + good[ihdr_end:])

    # the viewer test image: 400x300, left half red, right half green
    w, h = 400, 300
    rows_out = []
    for _ in range(h):
        rows_out.append(bytes([255, 0, 0]) * (w // 2)
                        + bytes([0, 255, 0]) * (w - w // 2))
    png(d + "/big.png", w, h, 8, 2, rows_out)
    print("generated")


if __name__ == "__main__":
    main()
