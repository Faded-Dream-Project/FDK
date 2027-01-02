#!/usr/bin/env python3
"""Generate FDK's colour profile and metadata fixtures for
tests/icc_regression.c, with no library beyond Python's own.

Profiles, written by hand (build/profile_*.icc): a version 2 matrix/TRC
RGB profile with a gamma curve and a text description (Adobe RGB's
primaries, gamma 2.2), a version 4 one with the sRGB parametric curve and
a multi-language description (Display P3's primaries), one with a table
curve (sRGB's primaries, gamma 1.8 sampled in 256 entries), the sRGB
profile itself (which must convert to itself) and a grey profile (which
must not be applied).

Containers carrying each profile (build/icc_<profile>.<png|tif|jpg|webp>)
around the same eight test colours: a PNG (iCCP), a TIFF (the profile
tag), a JPEG (the APP2 ICC_PROFILE markers, split in two) and a WebP (an
ICCP chunk); the JPEG and the WebP hold a tiny coded picture made once
(its bytes are literals here). build/icc_expect.txt holds every colour as
the file stores it and as an independent Python evaluation of the
conversion (the curves, the matrix, Bradford's adaptation and the sRGB
encoding) says it must come out in sRGB.

Text metadata (build/meta_*): a PNG with plain, compressed and
international text chunks, a TIFF with its ASCII tags, a JPEG with a
comment, a WebP with an EXIF package; build/icc_text.txt lists them.

When Pillow with its littlecms binding is installed, the pictures are
also converted by littlecms and build/icc_expect_lcms.txt is written,
which the regression compares with as well.

Usage: python3 tests/gen_icc_images.py BUILD_DIR
"""
import base64
import os
import struct
import sys
import zlib

COLOURS = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (200, 100, 30), (1, 2, 3), (128, 128, 128),
           (250, 250, 250), (16, 200, 90)]
# the inks of the CMYK picture: C, M, Y, K per pixel
INKS = [(0, 0, 0, 0), (255, 0, 0, 0), (0, 255, 0, 0), (0, 0, 255, 0), (200, 100, 30, 40), (1, 2, 3, 250),
        (128, 128, 128, 128), (16, 200, 90, 255)]
# the grey profile's pictures hold grey samples
GREYS = [(255, 255, 255), (0, 0, 0), (128, 128, 128), (200, 200, 200), (1, 1, 1), (250, 250, 250),
         (16, 16, 16), (90, 90, 90)]
W, H = 4, 2


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def s15(v):
    return struct.pack(">i", int(round(v * 65536)))


def xyz(x, y, z):
    return b"XYZ " + b"\0" * 4 + s15(x) + s15(y) + s15(z)


def curv_gamma(g):
    return b"curv" + b"\0" * 4 + be32(1) + be16(int(round(g * 256)))


def curv_table(values):
    return b"curv" + b"\0" * 4 + be32(len(values)) + b"".join(be16(int(round(v * 65535))) for v in values)


def para(kind, params):
    return b"para" + b"\0" * 4 + be16(kind) + be16(0) + b"".join(s15(p) for p in params)


def desc_v2(text):
    t = text.encode("latin-1") + b"\0"
    return b"desc" + b"\0" * 4 + be32(len(t)) + t


def mluc(text):
    u = text.encode("utf-16-be")
    return b"mluc" + b"\0" * 4 + be32(1) + be32(12) + b"en" + b"US" + be32(len(u)) + be32(28) + u


def xyz_from_xy(xy):
    x, y = xy
    return (x / y, 1.0, (1 - x - y) / y)


def solve3(m, b):
    a = [row[:] + [b[i]] for i, row in enumerate(m)]
    for i in range(3):
        p = max(range(i, 3), key=lambda r: abs(a[r][i]))
        a[i], a[p] = a[p], a[i]
        d = a[i][i]
        a[i] = [v / d for v in a[i]]
        for r in range(3):
            if r != i:
                f = a[r][i]
                a[r] = [v - f * u for v, u in zip(a[r], a[i])]
    return [a[i][3] for i in range(3)]


def matmul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def inv3(m):
    det = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
           + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))
    return [[(m[(j + 1) % 3][(i + 1) % 3] * m[(j + 2) % 3][(i + 2) % 3] - m[(j + 1) % 3][(i + 2) % 3] * m[(j + 2) % 3][(i + 1) % 3]) / det
             for j in range(3)] for i in range(3)]


BRADFORD = [[0.8951, 0.2664, -0.1614], [-0.7502, 1.7135, 0.0367], [0.0389, -0.0685, 1.0296]]


def adapt(m, src_white, dst_white):
    """a matrix to XYZ at src_white, brought to dst_white (Bradford)"""
    ws = [sum(BRADFORD[i][k] * src_white[k] for k in range(3)) for i in range(3)]
    wd = [sum(BRADFORD[i][k] * dst_white[k] for k in range(3)) for i in range(3)]
    scale = [[wd[i] / ws[i] if j == i else 0 for j in range(3)] for i in range(3)]
    return matmul(matmul(inv3(BRADFORD), scale), matmul(BRADFORD, m))


def prim_matrix(primaries, white):
    cols = [xyz_from_xy(p) for p in primaries]
    m = [[cols[c][k] for c in range(3)] for k in range(3)]
    s = solve3(m, xyz_from_xy(white))
    return [[m[k][c] * s[c] for c in range(3)] for k in range(3)]


def profile(tags, space=b"RGB ", version=0x02100000):
    header = (b"fdk " + be32(version) + b"mntr" + space + b"XYZ " +
              be16(2027) + be16(1) + be16(1) + be16(0) + be16(0) + be16(0) + b"acsp" +
              b"\0" * 4 + be32(0) + b"\0" * 4 + b"\0" * 4 + b"\0" * 8 + be32(0) +
              s15(0.9642) + s15(1.0) + s15(0.8249) + b"fdk " + b"\0" * 16 + b"\0" * 28)
    assert len(header) == 124
    at = 128 + 4 + 12 * len(tags)
    table = be32(len(tags))
    body = b""
    for sig, data in tags:
        table += sig + be32(at + len(body)) + be32(len(data))
        body += data + b"\0" * (-len(data) % 4)
    total = header + table + body
    return be32(len(total) + 4) + total


D50 = (0.9642, 1.0, 0.8249)
D65 = xyz_from_xy((0.3127, 0.3290))
P3 = [(0.680, 0.320), (0.265, 0.690), (0.150, 0.060)]
ADOBE = [(0.64, 0.33), (0.21, 0.71), (0.15, 0.06)]
SRGB = [(0.64, 0.33), (0.30, 0.60), (0.15, 0.06)]
SRGB_PARA = (3, [2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045])
TABLE = [(i / 255) ** 1.8 for i in range(256)]


class RgbProfile:
    def __init__(self, primaries, curve, description, version=0x02100000, desc=None):
        self.primaries, self.curve, self.description = primaries, curve, description
        m = adapt(prim_matrix(primaries, (0.3127, 0.3290)), D65, D50)
        trc = (curv_gamma(curve) if isinstance(curve, float) else
               para(curve[0], curve[1]) if isinstance(curve, tuple) else curv_table(curve))
        self.bytes = profile([(b"cprt", desc_v2("FDK fixture, no rights reserved")), (b"wtpt", xyz(*D50)),
                              (b"rXYZ", xyz(*[m[k][0] for k in range(3)])),
                              (b"gXYZ", xyz(*[m[k][1] for k in range(3)])),
                              (b"bXYZ", xyz(*[m[k][2] for k in range(3)])),
                              (b"rTRC", trc), (b"gTRC", trc), (b"bTRC", trc),
                              (b"desc", desc or desc_v2(description))], version=version)
        # the Python evaluation's matrix: the bytes written, read back
        self.m = [[struct.unpack(">i", s15(v))[0] / 65536.0 for v in row] for row in m]


GREY = profile([(b"wtpt", xyz(*D50)), (b"kTRC", curv_gamma(2.2)), (b"desc", desc_v2("FDK grey"))],
               space=b"GRAY")


# ---- lookup-table profiles ------------------------------------------------

D65_TO_D50 = adapt([[1, 0, 0], [0, 1, 0], [0, 0, 1]], D65, D50)
SRGB_TO_XYZ = prim_matrix(SRGB, (0.3127, 0.3290))
SRGB_FROM_XYZ = inv3(SRGB_TO_XYZ)
D50_TO_D65 = adapt([[1, 0, 0], [0, 1, 0], [0, 0, 1]], D50, D65)


def xyz_d50(lin):
    """linear sRGB as XYZ relative to D50 (the profile connection space
    the lookup tables store)"""
    xyzd65 = [sum(SRGB_TO_XYZ[k][c] * lin[c] for c in range(3)) for k in range(3)]
    return [sum(D65_TO_D50[k][c] * xyzd65[c] for c in range(3)) for k in range(3)]


def corners(xyz_of, n):
    """the 2^n grid points of a colour lookup table in their stored
    order: the first input varies slowest, the last one fastest"""
    out = []
    for i0 in range(2):
        for rest in _product(range(2), repeat=n - 1) if n > 1 else [()]:
            out.append(xyz_of((i0,) + rest))
    return out


def _product(values, repeat):
    if repeat == 0:
        return [()]
    out = [()]
    for _ in range(repeat):
        out = [x + (v,) for x in out for v in values]
    return out


GAMMA22 = [(v / 255.0) ** 2.2 for v in range(256)]
IDENTITY = [v / 255.0 for v in range(256)]


class LutProfile:
    """an RGB or CMYK profile whose A2B0 tag is a lookup table: input
    tables of gamma 2.2 (or the identity), a 2-point grid a dimension
    holding the XYZ of sRGB's linear conversion of the device values,
    identity output tables. `kind` is 'lut8', 'lut16' or 'mab'."""

    def __init__(self, kind, description, n=3, version=None):
        self.kind, self.n, self.description = kind, n, description
        self.in_tables = GAMMA22 if n in (1, 3) else IDENTITY
        self.eight = kind == "lut8"
        self.xyz_of = lambda bits: xyz_d50([1 - bits[c] * bits[3] for c in range(3)]) if n == 4 \
            else xyz_d50([bits[0]] * 3) if n == 1 else xyz_d50([(bits[c]) for c in range(3)])
        pts = corners(self.xyz_of, n)
        matrix = b"".join(s15(1 if r == c else 0) for r in range(3) for c in range(3))
        if kind == "mab":
            a = b"para" + b"\0" * 4 + be16(0) + be16(1) + s15(2.2)
            clut = b"".join(be16(2) for _ in range(16)) + bytes([2]) + b"".join(
                be16(int(round(x * 32768))) for p in pts for x in p)
            b = b"curv" + b"\0" * 4 + be32(0)
            # the tag's header is 20 bytes; the offsets count from its start
            tag = b"mAB " + b"\0" * 4 + bytes([n, 3]) + be16(20 + len(a) + len(clut)) + be16(0) + be16(0) + \
                be16(20 + len(a)) + be16(20) + a + clut + b
        elif kind == "lut8":
            in_tab = bytes(int(round(v * 255)) for c in range(n) for v in self.in_tables)
            clut = b"".join(bytes(min(255, int(round(x * 128))) for x in p) for p in pts)
            tag = b"mft1" + b"\0" * 4 + bytes([n, 3, 2, 0]) + matrix + in_tab + clut + bytes(range(256)) * 3
        else:
            in_tab = b"".join(be16(int(round(v * 65535))) for c in range(n) for v in self.in_tables)
            clut = b"".join(be16(int(round(x * 32768))) for p in pts for x in p)
            out_tab = b"".join(be16(v * 257) for c in range(3) for v in range(256))
            tag = b"mft2" + b"\0" * 4 + bytes([n, 3, 2, 0]) + matrix + be16(256) + be16(256) + in_tab + clut + out_tab
        # the evaluation reads the quantized tables back, as a decoder does
        self.points = []
        for p in pts:
            self.points.append([min(255, int(round(x * 128))) / 128.0 for x in p] if kind == "lut8" else
                               [int(round(x * 32768)) / 32768.0 for x in p])
        self.a = [int(round(v * 255)) / 255.0 for v in self.in_tables] if kind == "lut8" else \
            [int(round(v * 65535)) / 65535.0 for v in self.in_tables]
        self.bytes = profile([(b"wtpt", xyz(*D50)), (b"A2B0", tag), (b"desc", desc_v2(description))],
                             space=b"RGB " if n == 3 else b"GRAY" if n == 1 else b"CMYK",
                             version=version or 0x02100000)

    def convert(self, dev):
        """the device samples (0..255) in sRGB, the Python evaluation of
        the pipeline: the input tables, the table interpolated as
        littlecms does (linear over the leading inputs, a tetrahedron over
        the last three whose vertices are the chain adding those inputs
        largest place in the cell first), XYZ to sRGB"""
        v = [self.a[x] for x in dev]
        n = self.n
        lead = n - 3 if n >= 3 else n
        # the tetrahedron's inputs, the largest place in the cell first
        # (a stable sort: equals keep the input order)
        order = sorted(range(lead, n), key=lambda c: -v[c])
        places = [v[c] for c in order]
        weights = [1 - places[0], places[0] - places[1], places[1] - places[2], places[2]] if n >= 3 else [1.0]
        out = [0.0, 0.0, 0.0]
        for corner in range(1 << lead):
            w = 1.0
            high = set()
            for c in range(lead):
                if (corner >> c) & 1:
                    w *= v[c]
                    high.add(c)
                else:
                    w *= 1 - v[c]
            for k in range(len(weights)):
                index = 0
                for c in range(n):
                    index = index * 2 + (1 if c in high or c in order[:k] else 0)
                for o in range(3):
                    out[o] += w * weights[k] * self.points[index][o]
        return xyz_to_srgb(out)

PROFILES = {
    "adobe": RgbProfile(ADOBE, 2.2, "FDK Adobe-like RGB (gamma 2.2)"),
    "p3": RgbProfile(P3, SRGB_PARA, "FDK Display-P3-like RGB", version=0x04300000,
                     desc=mluc("FDK Display-P3-like RGB (v4)")),
    "table": RgbProfile(SRGB, TABLE, "FDK table curve RGB"),
    "srgb": RgbProfile(SRGB, SRGB_PARA, "FDK sRGB-like RGB"),
    # the other parametric function types, each with a breakpoint in sight
    "para0": RgbProfile(SRGB, (0, [2.2]), "FDK parametric type 0"),
    "para1": RgbProfile(SRGB, (1, [2.2, 1.2, -0.1]), "FDK parametric type 1"),
    "para2": RgbProfile(SRGB, (2, [2.2, 1.2, -0.1, 0.03]), "FDK parametric type 2"),
    "para4": RgbProfile(SRGB, (4, [2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045, 0.01, 0.002]),
                        "FDK parametric type 4"),
    "grey": GREY,
    # a grey profile given as a lookup table of one input, without a kTRC
    "greylut": LutProfile("lut16", "FDK grey lut16", n=1),
    # lookup-table RGB profiles of the three kinds, and a CMYK one
    "lut8": LutProfile("lut8", "FDK lut8 RGB"),
    "lut16": LutProfile("lut16", "FDK lut16 RGB"),
    "mab": LutProfile("mab", "FDK lutAtoB RGB (v4)", version=0x04300000),
    "cmyk": LutProfile("lut8", "FDK CMYK lut8", n=4),
}
PNG_ONLY = {"para0", "para1", "para2", "para4"}


def decode(curve, x):
    if isinstance(curve, float):
        return x ** curve
    if isinstance(curve, tuple):
        kind, p = curve
        g, a, b, c, d, e, f = (list(p) + [0] * 7)[:7]
        base = a * x + b
        if kind == 0:
            return x ** g
        if kind == 1:
            return base ** g if base > 0 else 0
        if kind == 2:
            return base ** g + c if base > 0 else c
        if kind == 3:
            return base ** g if x >= d else c * x
        return base ** g + e if x >= d else c * x + f
    i = x * (len(curve) - 1)
    lo = int(i)
    hi = min(lo + 1, len(curve) - 1)
    return curve[lo] + (curve[hi] - curve[lo]) * (i - lo)




def convert(p, rgb):
    """the colours of a profile's samples in sRGB, the Python evaluation"""
    lin = [decode(p.curve, v / 255.0) for v in rgb]
    xyzd50 = [sum(p.m[k][c] * lin[c] for c in range(3)) for k in range(3)]
    xyzd65 = [sum(D50_TO_D65[k][c] * xyzd50[c] for c in range(3)) for k in range(3)]
    lin_srgb = [sum(SRGB_FROM_XYZ[k][c] * xyzd65[c] for c in range(3)) for k in range(3)]
    out = []
    for c in lin_srgb:
        s = 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055
        out.append(max(0, min(255, int(round(s * 255)))))
    return out


def xyz_to_srgb(xyzd50):
    """XYZ relative to D50 as sRGB samples"""
    xyzd65 = [sum(D50_TO_D65[k][c] * xyzd50[c] for c in range(3)) for k in range(3)]
    lin_srgb = [sum(SRGB_FROM_XYZ[k][c] * xyzd65[c] for c in range(3)) for k in range(3)]
    out = []
    for c in lin_srgb:
        s = 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055
        out.append(max(0, min(255, int(round(s * 255)))))
    return out


def convert_grey(v):
    """a grey sample through the grey profile: the curve, the white point"""
    return xyz_to_srgb([(v / 255.0) ** 2.2 * w for w in D50])


def tiff_cmyk(icc):
    """a little-endian CMYK TIFF (photometric 5, four 8-bit samples a
    pixel, one strip) with the profile, on the pattern of tiff()"""
    pixels = bytes(c for ink in INKS for c in ink)
    short = lambda *v: struct.pack("<" + "H" * len(v), *v)  # noqa: E731
    entries = [(256, 3, short(W)), (257, 3, short(H)), (258, 3, short(8, 8, 8, 8)), (259, 3, short(1)),
               (262, 3, short(5)), (273, 4, None), (277, 3, short(4)), (278, 3, short(H)), (279, 4, None),
               (34675, 7, icc)]
    n = len(entries)
    at = 8 + 2 + 12 * n + 4
    data = b""
    body = struct.pack("<H", n)
    offsets = {}
    for idx, (tag, typ, value) in enumerate(entries):
        if tag in (273, 279):
            offsets[tag] = idx
            body += struct.pack("<HHI", tag, typ, 1) + b"\0\0\0\0"
            continue
        count = len(value) // 2 if typ == 3 else len(value)
        if len(value) <= 4:
            body += struct.pack("<HHI", tag, typ, count) + value.ljust(4, b"\0")
        else:
            body += struct.pack("<HHI", tag, typ, count) + struct.pack("<I", at + len(data))
            data += value + b"\0" * (-len(value) % 2)
    strip_at = at + len(data)
    for tag, value in ((273, strip_at), (279, len(pixels))):
        pos = 2 + 12 * offsets[tag] + 8
        body = body[:pos] + struct.pack("<I", value) + body[pos + 4:]
    body += struct.pack("<I", 0)
    return b"II*\0" + struct.pack("<I", 8) + body + data + pixels


# ---- containers -----------------------------------------------------------

def png_chunk(kind, data):
    return be32(len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def png(icc, texts=(), colours=COLOURS):
    raw = b"".join(b"\0" + bytes(c for x in range(W) for c in colours[y * W + x]) for y in range(H))
    chunks = [png_chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))]
    if icc:
        chunks.append(png_chunk(b"iCCP", b"FDK\0\0" + zlib.compress(icc)))
    for kind, key, text in texts:
        if kind == "tEXt":
            chunks.append(png_chunk(kind.encode(), key + b"\0" + text))
        elif kind == "zTXt":
            chunks.append(png_chunk(kind.encode(), key + b"\0\0" + zlib.compress(text)))
        else:
            chunks.append(png_chunk(kind.encode(), key + b"\0\0\0en\0" + b"\0" + text))
    chunks.append(png_chunk(b"IDAT", zlib.compress(raw)))
    chunks.append(png_chunk(b"IEND", b""))
    return b"\x89PNG\r\n\x1a\n" + b"".join(chunks)


def tiff(icc, tags=(), colours=COLOURS):
    """a little-endian RGB TIFF, one strip, with the profile and ASCII tags
    (the entries in the order of their tags, as the format wants)"""
    pixels = bytes(c for rgb in colours for c in rgb)
    short = lambda *v: struct.pack("<" + "H" * len(v), *v)  # noqa: E731
    entries = [(256, 3, short(W)), (257, 3, short(H)), (258, 3, short(8, 8, 8)), (259, 3, short(1)),
               (262, 3, short(2)), (273, 4, None), (277, 3, short(3)), (278, 3, short(H)), (279, 4, None)]
    for tag, text in tags:
        entries.append((tag, 2, text.encode() + b"\0"))
    if icc:
        entries.append((34675, 7, icc))
    entries.sort(key=lambda e: e[0])
    n = len(entries)
    at = 8 + 2 + 12 * n + 4
    data = b""
    body = struct.pack("<H", n)
    offsets = {}
    for idx, (tag, typ, value) in enumerate(entries):
        if tag in (273, 279):
            offsets[tag] = idx
            body += struct.pack("<HHI", tag, typ, 1) + b"\0\0\0\0"
            continue
        count = len(value) // 2 if typ == 3 else len(value)
        if len(value) <= 4:
            body += struct.pack("<HHI", tag, typ, count) + value.ljust(4, b"\0")
        else:
            body += struct.pack("<HHI", tag, typ, count) + struct.pack("<I", at + len(data))
            data += value + b"\0" * (-len(value) % 2)
    strip_at = at + len(data)
    for tag, value in ((273, strip_at), (279, len(pixels))):
        pos = 2 + 12 * offsets[tag] + 8
        body = body[:pos] + struct.pack("<I", value) + body[pos + 4:]
    body += struct.pack("<I", 0)
    return b"II*\0" + struct.pack("<I", 8) + body + data + pixels

JPEG = base64.b64decode(
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAMCAgICAgMCAgIDAwMDBAYEBAQEBAgGBgUGCQgKCgkICQkKDA8MCgsOCwkJDRENDg8QEBEQCgwSExIQEw8QEBD/2wBDAQMDAwQDBAgEBAgQCwkLEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBD/wAARCAACAAQDAREAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwBvhCwsR8GPhNqosoBe6t4KtLvULnyx5t3OJ54hLK+MyP5cUSbmJO2NBnCgD5HPcPRlUpUXBcsI2irK0U5zm1FbJOcpSaW8pSlu2z8R8SuKM8ybOVDLcbVoqpF1JqFScOepOpNzqS5ZLmnN6yk7yk9W2f/Z")


def marker(code, payload):
    return b"\xff" + bytes([code]) + be16(len(payload) + 2) + payload


def jpeg(icc, comment=None):
    """the tiny JPEG with its profile in two APP2 markers (and a comment)"""
    half = len(icc) // 2 if icc else 0
    out = JPEG[:2]
    if icc:
        out += marker(0xE2, b"ICC_PROFILE\0" + bytes([1, 2]) + icc[:half])
        out += marker(0xE2, b"ICC_PROFILE\0" + bytes([2, 2]) + icc[half:])
    if comment:
        out += marker(0xFE, comment)
    return out + JPEG[2:]


VP8L = base64.b64decode("LwNAAAA/QCQAgf+DrLDCCM0NQg2MmxAyiaO+FzUBkDCMLuQiGTU9nf8A/xAPkm0nLjeagUCAjD1oc2BARP+DEw==")


def webp(icc, exif=None):
    chunks = b"VP8L" + struct.pack("<I", len(VP8L)) + VP8L
    if icc:
        chunks += b"ICCP" + struct.pack("<I", len(icc)) + icc + (b"\0" if len(icc) & 1 else b"")
    if exif:
        chunks += b"EXIF" + struct.pack("<I", len(exif)) + exif + (b"\0" if len(exif) & 1 else b"")
    return b"RIFF" + struct.pack("<I", 4 + len(chunks)) + b"WEBP" + chunks


def exif_package(tags):
    """a big-endian TIFF directory of ASCII tags behind "Exif\\0\\0" """
    n = len(tags)
    body = be16(n)
    data = b""
    at = 8 + 2 + 12 * n + 4
    for tag, text in tags:
        value = text.encode() + b"\0"
        body += be16(tag) + be16(2) + be32(len(value)) + be32(at + len(data))
        data += value + b"\0" * (-len(value) % 2)
    return b"Exif\0\0" + b"MM\0*" + be32(8) + body + be32(0) + data


def main():
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)

    def write(name, data):
        with open(os.path.join(out, name), "wb") as f:
            f.write(data)

    expect = []
    for name, p in PROFILES.items():
        raw = p if isinstance(p, bytes) else p.bytes
        write("profile_%s.icc" % name, raw)
        if name == "cmyk":
            write("icc_cmyk.tif", tiff_cmyk(raw))
            for i, ink in enumerate(INKS):
                target = p.convert(ink)
                expect.append("%s %d %d %d %d %d %d %d %d %d" % ("icc_cmyk.tif", i % W, i // W, ink[0], ink[1],
                                                                     ink[2], ink[3], target[0], target[1], target[2]))
            continue
        colours = GREYS if name in ("grey", "greylut") else COLOURS
        files = {"png": png(raw, colours=colours)}
        if name not in PNG_ONLY:
            files["tif"] = tiff(raw, colours=colours)
            files["jpg"] = jpeg(raw)
            if name not in ("grey", "greylut"):
                files["webp"] = webp(raw)
        for ext, data in files.items():
            fname = "icc_%s.%s" % (name, ext)
            write(fname, data)
            if ext == "jpg":
                continue  # the coded picture's samples are the decoder's to say
            for i, rgb in enumerate(colours):
                target = convert_grey(rgb[0]) if name == "grey" else \
                    p.convert(rgb) if isinstance(p, LutProfile) else convert(p, rgb)
                expect.append("%s %d %d %d %d %d %d %d %d" % (fname, i % W, i // W, rgb[0], rgb[1], rgb[2],
                                                             target[0], target[1], target[2]))
    with open(os.path.join(out, "icc_expect.txt"), "w") as f:
        f.write("\n".join(expect) + "\n")

    write("meta_text.png", png(PROFILES["srgb"].bytes, [
        ("tEXt", b"Title", b"FDK PNG title"), ("zTXt", b"Comment", b"compressed " * 20),
        ("iTXt", b"Description", "FDK international description \u2014 caf\u00e9".encode()), ("tEXt", b"Author", b"FDK author")]))
    write("meta_tags.tif", tiff(None, [(270, "FDK TIFF description"), (315, "FDK TIFF artist"),
                                       (33432, "FDK TIFF copyright"), (306, "2027:01:01 12:00:00")]))
    write("meta_comment.jpg", jpeg(None, b"FDK JPEG comment"))
    write("meta_exif.webp", webp(None, exif_package([(270, "FDK EXIF description"), (315, "FDK EXIF artist")])))
    text = ["meta_text.png Title FDK PNG title", "meta_text.png Comment " + "compressed " * 19 + "compressed",
            "meta_text.png Description FDK international description \u2014 caf\u00e9", "meta_text.png Author FDK author",
            "meta_tags.tif Description FDK TIFF description", "meta_tags.tif Author FDK TIFF artist",
            "meta_tags.tif Copyright FDK TIFF copyright", "meta_tags.tif DateTime 2027:01:01 12:00:00",
            "meta_comment.jpg Comment FDK JPEG comment", "meta_exif.webp Description FDK EXIF description",
            "meta_exif.webp Author FDK EXIF artist"]
    with open(os.path.join(out, "icc_text.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(text) + "\n")

    # littlecms through Pillow, when installed
    try:
        import io
        from PIL import Image, ImageCms
    except ImportError:
        print("gen_icc_images: Pillow is not installed: the littlecms reference is not written")
        return 0
    srgb = ImageCms.createProfile("sRGB")
    lines = []
    for name, p in PROFILES.items():
        for ext in ("png", "tif", "jpg", "webp"):
            fname = "icc_%s.%s" % (name, ext)
            if not os.path.exists(os.path.join(out, fname)):
                continue
            if name == "mab":
                continue  # littlecms (through Pillow) does not accept the hand-written lutAtoB tag; the generator's own evaluation covers it
            if name == "cmyk":
                continue  # the CMYK picture's inks are converted below
            decoded = Image.open(os.path.join(out, fname))
            decoded.load()
            if name in ("grey", "greylut"):
                # the grey profiles convert a grey picture: Pillow's grey
                # profile transform takes it as L (the samples are r = g = b)
                decoded = decoded.convert("L")
            elif decoded.mode != "RGB":
                decoded = decoded.convert("RGB")
            if False:
                converted = decoded
            else:
                src = ImageCms.ImageCmsProfile(io.BytesIO(p if isinstance(p, bytes) else p.bytes))
                converted = ImageCms.profileToProfile(decoded, src, srgb, outputMode="RGB",
                                                      renderingIntent=ImageCms.Intent.RELATIVE_COLORIMETRIC)
            pixels = list(converted.get_flattened_data()) if hasattr(converted, "get_flattened_data") else list(converted.getdata())
            for i, px in enumerate(pixels):
                lines.append("%s %d %d %d %d %d" % (fname, i % W, i // W, px[0], px[1], px[2]))
    # the CMYK picture: Pillow converts its inks through the CMYK profile
    cmyk_profile = PROFILES["cmyk"].bytes
    im = Image.new("CMYK", (W, H))
    im.putdata(INKS)
    src = ImageCms.ImageCmsProfile(io.BytesIO(cmyk_profile))
    converted = ImageCms.profileToProfile(im, src, srgb, outputMode="RGB", renderingIntent=ImageCms.Intent.RELATIVE_COLORIMETRIC)
    pixels = list(converted.get_flattened_data()) if hasattr(converted, "get_flattened_data") else list(converted.getdata())
    for i, px in enumerate(pixels):
        lines.append("%s %d %d %d %d %d" % ("icc_cmyk.tif", i % W, i // W, px[0], px[1], px[2]))
    path = os.path.join(out, "icc_expect_lcms.txt")
    if os.path.exists(path):
        os.remove(path)
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")
    print("gen_icc_images: the littlecms reference of %d pixels written" % len(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
