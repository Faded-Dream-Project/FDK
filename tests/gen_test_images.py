#!/usr/bin/env python3
"""Generate the deterministic test-image set for the FDK selftests.

PNGs of every colour type and bit depth (gray 1/2/4/8/16, rgb 8/16,
palette 1/2/4/8 with and without tRNS, gray+alpha, rgba 8/16, one
Adam7-interlaced rgba, one with a dynamic-Huffman zlib stream), plus
tiny BMP/PPM/TGA files, hand-written flat-block JPEGs (baseline,
progressive, 4:2:0, restart markers, plus two broken ones), hand-written
GIFs (still, two frames with transparency, plus two broken ones),
hand-written lossless WebPs (1x1 and 2x1, plus two broken ones), three
small libwebp lossy WebPs (plus two broken ones) and a 400x300 rgb PNG
for the viewer test.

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


# --- a hand-written JPEG encoder for flat blocks --------------------------
# Standard luminance DC Huffman table (categories 0..11) and an AC table
# holding only the EOB symbol, so a block is a DC difference followed by
# an EOB (sequential) or a bare DC difference (progressive DC scan).

DC_BITS = [0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0]
DC_VALS = list(range(12))


def huff_codes(bits, vals):
    codes = {}
    code = 0
    k = 0
    for length, count in enumerate(bits, 1):
        for _ in range(count):
            codes[vals[k]] = (code, length)
            k += 1
            code += 1
        code <<= 1
    return codes


class Bits:
    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def put(self, value, length):
        for i in range(length - 1, -1, -1):
            self.acc = self.acc << 1 | (value >> i) & 1
            self.n += 1
            if self.n == 8:
                self.out.append(self.acc)
                if self.acc == 0xFF:
                    self.out.append(0)  # byte stuffing
                self.acc = 0
                self.n = 0

    def finish(self):
        while self.n:
            self.put(1, 1)
        return bytes(self.out)


def seg(marker, body):
    return bytes([0xFF, marker]) + struct.pack(">H", len(body) + 2) + body


def jpeg_flat(path, w, h, blocks, chroma=None, chroma_step=None,
              progressive=False, restart=0):
    """Write a JPEG whose blocks are flat: `blocks` holds (x, y, value)
    for the luma (or only) component; `chroma` is the (Cb, Cr) pair of
    the colour fixtures (4:2:0, constant unless `chroma_step` gives the
    Cb of the second MCU column)."""
    colour = chroma is not None
    comps = [(1, 2, 2), (2, 1, 1), (3, 1, 1)] if colour else [(1, 1, 1)]
    out = bytearray(b"\xff\xd8")
    out += seg(0xDB, bytes([0]) + bytes([1] * 64))
    sof = bytes([8]) + struct.pack(">HH", h, w) + bytes([len(comps)])
    for cid, hs, vs in comps:
        sof += bytes([cid, hs << 4 | vs, 0])
    out += seg(0xC2 if progressive else 0xC0, sof)
    dc = huff_codes(DC_BITS, DC_VALS)
    out += seg(0xC4, bytes([0]) + bytes(DC_BITS) + bytes(DC_VALS))
    if not progressive:
        out += seg(0xC4, bytes([0x10]) + bytes([1] + [0] * 15) + bytes([0]))
    if restart:
        out += seg(0xDD, struct.pack(">H", restart))
    sos = bytes([len(comps)])
    for cid, _, _ in comps:
        sos += bytes([cid, 0])
    sos += bytes([0, 0 if progressive else 63, 0])
    out += seg(0xDA, sos)
    bits = Bits()

    def dc_diff(value, prev):
        diff = (value - 128) * 8 - prev
        t = diff.bit_length() if diff else 0
        code, length = dc[t]
        bits.put(code, length)
        if t:
            bits.put(diff if diff > 0 else diff + (1 << t) - 1, t)
        return (value - 128) * 8

    def eob():
        bits.put(0, 1)

    luma = {}
    for x, y, v in blocks:
        luma[(x, y)] = v
    mcu_w, mcu_h = (w + 15) // 16, (h + 15) // 16
    if not colour:
        mcu_w, mcu_h = (w + 7) // 8, (h + 7) // 8
    preds = [0] * len(comps)
    n = 0
    for my in range(mcu_h):
        for mx in range(mcu_w):
            if restart and n and n % restart == 0:
                while bits.n:
                    bits.put(1, 1)  # pad the segment with ones
                rst = 0xD0 + (n // restart - 1) % 8
                bits.out += b"\xff" + bytes([rst])  # RST resets the byte alignment
                preds = [0] * len(comps)
            n += 1
            for i, (cid, hs, vs) in enumerate(comps):
                if not colour or cid == 1:
                    for v in range(vs):
                        for hh in range(hs):
                            x, y = mx * 8 * hs + hh * 8, my * 8 * vs + v * 8
                            preds[i] = dc_diff(luma.get((x, y), 128), preds[i])
                            if not progressive:
                                eob()
                else:
                    cb, cr = chroma
                    if chroma_step and mx == 1:
                        cb = chroma_step[0]
                    value = cb if cid == 2 else cr
                    preds[i] = dc_diff(value, preds[i])
                    if not progressive:
                        eob()
    out += bits.finish()
    out += b"\xff\xd9"
    with open(path, "wb") as f:
        f.write(out)


# --- a hand-written GIF encoder for small known pictures --------------------
# The palette is red, green, blue, white; the LZW stream is a clear code
# before every literal, which keeps the code size fixed at three bits.

GIF_PALETTE = [255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255]


def gif_header(w, h, loop=None):
    out = bytearray(b"GIF89a") + struct.pack("<HHBBB", w, h, 0x80 | 0x01, 0, 0)
    out += bytes(GIF_PALETTE + [0] * 4)  # four entries, padded to eight
    if loop is not None:
        out += b"\x21\xff\x0bNETSCAPE2.0\x03\x01" + struct.pack("<H", loop) + b"\x00"
    return out


def gif_control(disposal, delay, transparent):
    out = bytearray(b"\x21\xf9\x04")
    out.append((disposal & 7) << 2 | (1 if transparent >= 0 else 0))
    out += struct.pack("<H", delay)
    out.append(max(transparent, 0))
    return out + b"\x00"


def gif_image(idx, w, h, x=0, y=0, interlace=False):
    out = bytearray(b"\x2c") + struct.pack("<HHHHB", x, y, w, h, 0x40 if interlace else 0)
    codes = [8]
    for i in idx:
        codes += [i, 8]
    codes.append(9)
    acc = nbits = 0
    data = bytearray()
    for c in codes:
        acc |= c << nbits
        nbits += 4
        while nbits >= 8:
            data.append(acc & 0xFF)
            acc >>= 8
            nbits -= 8
    if nbits:
        data.append(acc & 0xFF)
    out.append(3)  # minimum code size
    for i in range(0, len(data), 255):
        block = data[i:i + 255]
        out.append(len(block))
        out += block
    return out + b"\x00"


def gif(path, w, h, frames, loop=None):
    """frames: (indices, disposal, delay, transparent) tuples"""
    out = gif_header(w, h, loop)
    for idx, disposal, delay, transparent in frames:
        out += gif_control(disposal, delay, transparent)
        out += gif_image(idx, w, h)
    with open(path, "wb") as f:
        f.write(out + b"\x3b")


# --- a hand-written VP8L (lossless WebP) writer for tiny pictures -----------
# Bits go least significant first. The stream holds the signature, the
# dimensions, no transform, no colour cache and no entropy image, then
# five Huffman codes in their simplest form (one symbol each, or two
# one-bit symbols for green) and the pixels as green codes alone: the
# other four channels cost no bits.

class WBits:
    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def put(self, value, nbits):
        for i in range(nbits):
            self.acc |= ((value >> i) & 1) << self.n
            self.n += 1
            if self.n == 8:
                self.out.append(self.acc)
                self.acc = 0
                self.n = 0

    def finish(self):
        if self.n:
            self.out.append(self.acc)
        return bytes(self.out)


def vp8l(bits, w, h, greens, red, blue, alpha):
    """greens: the green values of the pixels in raster order; the first
    two distinct ones get one-bit codes (so at most two are allowed)"""
    bits.put(0x2f, 8)
    bits.put(w - 1, 14)
    bits.put(h - 1, 14)
    bits.put(1, 1)   # alpha hint
    bits.put(0, 3)   # version
    bits.put(0, 1)   # no transform
    bits.put(0, 1)   # no colour cache
    bits.put(0, 1)   # no entropy image
    distinct = []
    for g in greens:
        if g not in distinct:
            distinct.append(g)
    assert len(distinct) <= 2
    if len(distinct) == 1:
        bits.put(1, 1)  # simple code
        bits.put(0, 1)  # one symbol
        bits.put(1, 1)  # eight-bit symbol
        bits.put(distinct[0], 8)
    else:
        bits.put(1, 1)  # simple code
        bits.put(1, 1)  # two symbols
        bits.put(1, 1)  # eight-bit first symbol
        bits.put(distinct[0], 8)
        bits.put(distinct[1], 8)
    for value in (red, blue, alpha, 0):
        bits.put(1, 1)
        bits.put(0, 1)
        bits.put(1, 1)
        bits.put(value, 8)
    for g in greens:
        if len(distinct) == 2:
            bits.put(distinct.index(g), 1)


def webp(path, w, h, greens, red, blue, alpha):
    bits = WBits()
    vp8l(bits, w, h, greens, red, blue, alpha)
    data = bits.finish()
    body = b"WEBP" + b"VP8L" + struct.pack("<I", len(data)) + data
    if len(data) & 1:
        body += b"\x00"
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)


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

    # 1-bpp 33x2 BMP — the stride regression: ceil(33*1/8)=5 bytes per
    # row, padded to 8. A decoder computing the row stride as
    # (w*bpp/8 + 3) & ~3 gets 4 and walks both rows out of the white
    # row's bytes/padding. Top row black, bottom row white, 2-entry
    # palette; the probe prints a whole-image hash so every pixel is
    # asserted exactly.
    pal1 = bytes([0, 0, 0, 0, 255, 255, 255, 0])  # BGR0: black, white
    # 33 one-bits MSB-first: 11111111 11111111 11111111 11111111 1...
    row_white = bytes([0xFF, 0xFF, 0xFF, 0xFF, 0x80]) + bytes(3)
    row_black = bytes(5) + bytes(3)                           # 33 zeros
    with open(d + "/s1.bmp", "wb") as f:
        f.write(b"BM")
        f.write(struct.pack("<IHHI", 62 + 16, 0, 0, 62))
        f.write(struct.pack("<IiiHHIIiiII", 40, 33, 2, 1, 1, 0, 16,
                            0, 0, 2, 0))
        f.write(pal1)
        f.write(row_white + row_black)  # rows are stored bottom-up

    # 4-bpp 9x2 BMP — the other stride regression: ceil(9*4/8)=5 bytes
    # per row, padded to 8 (the buggy stride computed 4). 16-entry
    # palette of distinct colours; top row nibble indices 0..8, bottom
    # row 15..7 — different content per row, so a stride that reads
    # into the wrong row's bytes cannot pass.
    pal4 = b"".join(bytes([i * 16 % 256, 255 - i * 16, i, 0])
                    for i in range(16))
    row_top = bytes([0x01, 0x23, 0x45, 0x67, 0x80]) + bytes(3)
    row_bot = bytes([0xFE, 0xDC, 0xBA, 0x98, 0x70]) + bytes(3)
    with open(d + "/s4.bmp", "wb") as f:
        f.write(b"BM")
        f.write(struct.pack("<IHHI", 118 + 16, 0, 0, 118))
        f.write(struct.pack("<IiiHHIIiiII", 40, 9, 2, 1, 4, 0, 16,
                            0, 0, 16, 0))
        f.write(pal4)
        f.write(row_bot + row_top)

    # hostile headers: the decoder's own error paths (each must be
    # REJECTED cleanly; under UBSan the old code trapped on all three)
    good4 = open(d + "/s4.bmp", "rb").read()
    with open(d + "/ev_off.bmp", "wb") as f:      # off high byte >= 0x80:
        f.write(good4[:13] + b"\x80" + good4[14:])  # shift-into-sign-bit
    with open(d + "/ev_hmin.bmp", "wb") as f:     # height = INT32_MIN:
        f.write(good4[:22] + struct.pack("<i", -2**31) + good4[26:])
    with open(d + "/ev_tga_rle.tga", "wb") as f:
        # 32768x32768 RLE claim in a 30-byte file: the old decoder
        # malloc'd 4 GB before validating one byte of pixel data
        f.write(bytes([0, 0, 10]) + bytes(9)
                + struct.pack("<HH", 32768, 32768) + bytes([32, 0x20])
                + bytes(20))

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

    # JPEGs whose every block is flat (DC only), written by hand so the
    # decoded pixels are known exactly: the quantization table is all
    # ones, so a block of value v stores the DC (v - 128) * 8 and the
    # picture comes back bit for bit.
    jpeg_flat(d + "/j_gray.jpg", 16, 16, [(0, 0, 40), (8, 0, 90), (0, 8, 150), (8, 8, 220)])
    jpeg_flat(d + "/j_gray_prog.jpg", 16, 16, [(0, 0, 40), (8, 0, 90), (0, 8, 150), (8, 8, 220)], progressive=True)
    jpeg_flat(d + "/j_rst.jpg", 24, 8, [(0, 0, 10), (8, 0, 128), (16, 0, 250)], restart=1)
    jpeg_flat(d + "/j_420.jpg", 32, 16, [(x, y, v) for y, row in ((0, (50, 90, 130, 170)), (8, (170, 130, 90, 50))) for x, v in zip((0, 8, 16, 24), row)], chroma=(128, 128))
    jpeg_flat(d + "/j_420_chroma.jpg", 32, 16, [(x, 0, 100) for x in (0, 8, 16, 24)] + [(x, 8, 100) for x in (0, 8, 16, 24)], chroma=(128, 128), chroma_step=(100, 128))
    # broken: cut inside the entropy-coded segment, and no frame at all
    with open(d + "/j_gray.jpg", "rb") as f:
        whole = f.read()
    with open(d + "/j_trunc.jpg", "wb") as f:
        f.write(whole[:whole.index(b"\xff\xda") + 14])
    with open(d + "/j_noframe.jpg", "wb") as f:
        f.write(b"\xff\xd8" + whole[whole.index(b"\xff\xda"):])

    # GIFs: a still picture, a two-frame animation whose second frame
    # is a transparent patch over the first (so the first frame is what
    # fdk_image_load shows), and broken ones (no image; cut inside the
    # second frame's data)
    still = [0, 1, 2, 3, 3, 2, 1, 0]
    # transparent everywhere (index 4, the padding entry) but one green
    # pixel at (2, 0)
    patch = [4, 4, 1, 4, 4, 4, 4, 4]
    gif(d + "/g_still.gif", 4, 2, [(still, 0, 0, -1)])
    gif(d + "/g_two.gif", 4, 2, [(still, 1, 20, 4), (patch, 1, 10, 4)], loop=0)
    with open(d + "/g_two.gif", "rb") as f:
        two = f.read()
    with open(d + "/g_trunc.gif", "wb") as f:
        f.write(two[:two.index(b"\x2c", two.index(b"\x2c") + 1) + 16])
    with open(d + "/g_noimage.gif", "wb") as f:
        f.write(gif_header(4, 2) + b"\x3b")

    # WebP (lossless): a 1x1 picture, a 2x1 picture whose two pixels
    # differ in green only, and broken ones (cut inside the codes; a
    # RIFF file with no image chunk)
    webp(d + "/w_1x1.webp", 1, 1, [0x34], 0x12, 0x56, 0x78)
    webp(d + "/w_2x1.webp", 2, 1, [0x34, 0x99], 0x12, 0x56, 0x78)
    with open(d + "/w_2x1.webp", "rb") as f:
        whole = f.read()
    with open(d + "/w_trunc.webp", "wb") as f:
        f.write(whole[:-4])
    with open(d + "/w_nochunk.webp", "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 4) + b"WEBP")

    # WebP (lossy): three libwebp-encoded VP8 key frames (a 16x16
    # gradient, a 17x13 sharp-edge picture, a single pixel) and two
    # broken ones (cut inside the token partition; a first partition
    # that reaches past the chunk)
    lossy = {
        "v_gradient.webp": bytes.fromhex("52494646540000005745425056503820480000003002009d012a1000100001402625a402745e8010dfc64015b77000fefe9261f1ec3657d00de309e444c7609e52d9e6d866bd5f337afffe1e7fff9d07f7f7fff5f8ff748fff9a8000"),
        "v_odd.webp": bytes.fromhex("524946467e000000574542505650382072000000d004009d012a11000d0000c81225a80274ca11c0de01f801fa9b3003f807e0062807f00f6ffbb0006a85704915ca0000feffa270d8ef8bfffc222bfff9744872d3fc60b3fffe509aff19b1d308fff7647cdbffdf4218cd5f359b3ee5ddb9ad39df9ffff3a9ec9227c63ffacc96114feb9000"),
        "v_dot.webp": bytes.fromhex("52494646320000005745425056503820260000007001009d012a0100010001402625a4027401400000fee022160ffce25ffd02ffc05dcc000000"),
    }
    for name, data in lossy.items():
        with open(d + "/" + name, "wb") as f:
            f.write(data)
    whole = lossy["v_odd.webp"]
    # cut inside the token partition, with the RIFF and chunk sizes kept
    # consistent so the cut reaches the VP8 decoder
    cut = bytearray(whole[:-20])
    cut[4:8] = struct.pack("<I", len(whole) - 20 - 8)
    cut[16:20] = struct.pack("<I", len(whole) - 20 - 20)
    with open(d + "/v_trunc.webp", "wb") as f:
        f.write(cut)
    bad = bytearray(whole)
    bad[20] |= 0xe0
    bad[21] = 0xff
    bad[22] |= 0x7f
    with open(d + "/v_badpart.webp", "wb") as f:
        f.write(bad)

    # WebP with an alpha chunk (a 6x5 lossy picture, 138 bytes) and a
    # seven-frame animation on a 12x10 canvas (892 bytes: lossy and lossless
    # frames, alpha, blending and disposal to background); a copy of the
    # animation whose first frame reaches outside the canvas
    animated = {
        "a_alpha.webp": bytes.fromhex(
            "524946468200000057454250565038580a00000010000000050000040000414c50481b000000112f303311113e14b291"
             "0407ef031894cbb24c44ff83c848e42507005650382040000000d201009d012a0600050012804225a40274010efe038e"
             "0000fede21e0e70be84aaca6d03e74000ebd7a89ff7f13fe2038decbfe07f83924ff62fe597552000000"),
        "a_anim.webp": bytes.fromhex(
            "524946467403000057454250565038580a000000120000000b0000090000414e494d06000000000000000200414e4d46"
             "5a0000000100000000000700000500006400000356503820420000001002009d012a0800060002804225b00274ba0002"
             "b97d5bcc0000feed10ff232279b2fcb86dce83b675efc7bc26223dbb765ffe5cdb5c3ed88f779bfd3dff8e6f0000414e"
             "4d466e000000020000010000050000040000280000015650384c560000002f050001105740160c3283fce562e88ac520"
             "db48a538ce733d8b9778a36ddb5885a53b68ffa37d332c1020ac3a732a66f1196603c2aeb607c2cf0bb300984c620473"
             "184128017447d019469e4944f43fb0fcd29c231b414e4d467a0000000000000000000b000009000046000000414c5048"
             "1900000011b98ce87f802c1b09e1208ee3fccd7efb3d620226a05a7105005650382040000000d001009d012a0c000a00"
             "02804225b00274010eb573d00000fef6e384e029ce13305013e4e6f0379b27bba5e1bf4e91ef93537e347fe15dc64dff"
             "e7bdb3620000414e4d465e000000020000020000050000030000000000025650382046000000f001009d012a06000400"
             "02804225004e86a8002ddacbc2c000fdd43cff63b854b62ff8919a64e342ff66b02fcffcdf8a9e42a78c04bfe3f60aa3"
             "5913627d929eb924d9234000414e4d46840000000000000000000500000300001e000001414c504819000000107396b9"
             "dcff2282a5c8eb0e3191b4d7fa1d40a0c3e6092c4f00565038204a0000007002009d012a0600040002804225b00274ba"
             "00d400fd0003b34f1a2000fe4d3ea6f0be846f721be13bd692391c2b81551a78f76b573ffff2e2f2fefe46d9c5e6e07b"
             "1aeeff8f5ba94000414e4d46800000000000000000000b00000900003c000000414c504820000000111720104852dd1f"
             "628d880807456da4402bf1027fbc110a1622fa1f603fb3375650382040000000d001009d012a0c000a0002804225b002"
             "74010eb573d00000fef6e384e029ce13305013e4e6f0379b27bba5e1bf492f1f7658e963fe783d475ffefcf2d7200000"
             "414e4d46740000000000000000000b0000090000050000035650384c5c0000002f0b4002002f401660b27b6ffe1e5984"
             "930a41004914710e3bc5121309901019e021ff37c798e73f4a73a4e1b4cc3d28a86da5c151001a8c062458da80fe693c"
             "6688e8ff1c80136ff83bad768fd86d15e4ed84af37a7d5ee0127de00"),
    }
    for name, data in animated.items():
        with open(d + "/" + name, "wb") as f:
            f.write(data)
    whole = animated["a_anim.webp"]
    outside = bytearray(whole)
    pos = 12
    while whole[pos:pos + 4] != b"ANMF":
        size = struct.unpack("<I", whole[pos + 4:pos + 8])[0]
        pos += 8 + size + (size & 1)
    outside[pos + 8] = 6  # x offset 2 * 6 with a 12-wide frame on a 12-wide canvas
    with open(d + "/a_outside.webp", "wb") as f:
        f.write(outside)

    # TIFF: a libtiff-encoded RGB file with LZW strips (13x7, 414 bytes)
    # and a copy whose strip offset reaches outside the file
    tiff = bytes.fromhex(
            "49492a001a0100000000000700050e000a15000f1c00142300192a001e3100233800283f002d4600324d003754003c00"
                "0d05070d0a0e0d0f150d141c0d19230d1e2a0d23310d28380d2d3f0d32460d374d0d3c540d41001a0a071a0f0e1a1415"
                "1a191c1a1e231a232a1a28311a2d381a323f1a37461a3c4d1a41541a4600270f0727140e271915271e1c27232327282a"
                "272d3127323827373f273c4627414d274654274b0034140734190e341e1534231c342823342d2a343231343738343c3f"
                "34414634464d344b54345000411907411e0e41231541281c412d2341322a413731413c3841413f414646414b4d415054"
                "4155004e1e074e230e4e28154e2d1c4e32234e372a4e3c314e41384e463f4e4b464e504d4e55544e5a000a0000010300"
                "010000000d00000001010300010000000700000002010300030000009801000003010300010000000100000006010300"
                "010000000200000011010400010000000800000015010300010000000300000016010300010000000700000017010400"
                "01000000110100001c010300010000000100000000000000080008000800")
    with open(d + "/t_lzw.tif", "wb") as f:
        f.write(tiff)
    bad = bytearray(tiff)
    ifd = struct.unpack_from("<I", bad, 4)[0]
    for i in range(struct.unpack_from("<H", bad, ifd)[0]):
        at = ifd + 2 + 12 * i
        if struct.unpack_from("<H", bad, at)[0] == 273:  # StripOffsets
            struct.pack_into("<I", bad, at + 8, 10 ** 7)
    with open(d + "/t_bad.tif", "wb") as f:
        f.write(bad)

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
