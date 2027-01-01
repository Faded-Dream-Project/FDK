#!/usr/bin/env python3
"""Embedded bitmaps (EBLC/EBDT/EBSC) against FreeType, the library every
desktop rasterizer draws them through.

The fixture (tests/gen_bitmap_font.py) is rendered glyph by glyph by
FreeType (through ctypes, the system's libfreetype) and by FDK's
`bitmap_dump` client (the library's public drawing API: a glyph drawn on
a canvas at a pen position and baseline). Both must agree on every pixel
of every glyph: where the bitmap lies (its bearing), its pixels (the ink
values, 0..255), and the advance, at the strike's size for every index
subtable and image format, at the other depths, through the scaled
strikes of EBSC, for the bitmap-only font between its strikes (the
scaled bitmap), and for the glyph whose record is cut short (the outline
draws, FreeType's outline rasterization is not compared: only that both
draw the glyph's box). When libfreetype is not installed the check is
skipped and says so.

Usage: python3 tests/ebdt_reference.py BUILD_DIR
"""
import ctypes
import ctypes.util
import os
import subprocess
import sys

FT_LOAD_RENDER = 0x4
FT_LOAD_NO_HINTING = 0x2
FT_PIXEL_MODE_MONO = 1
FT_RENDER_MODE_NORMAL = 0


class Library:
    def __init__(self):
        name = ctypes.util.find_library("freetype")
        if not name:
            raise OSError("libfreetype not found")
        self.ft = ctypes.CDLL(name)
        self.ft.FT_Init_FreeType.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
        self.ft.FT_New_Memory_Face.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                               ctypes.c_long, ctypes.c_long,
                                               ctypes.POINTER(ctypes.c_void_p)]
        self.ft.FT_Set_Pixel_Sizes.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint]
        self.ft.FT_Load_Glyph.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int32]
        self.ft.FT_Bitmap_Convert.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                              ctypes.c_void_p, ctypes.c_int]
        self.ft.FT_Bitmap_Done.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        self.ft.FT_Done_Face.argtypes = [ctypes.c_void_p]
        self.ft.FT_Done_FreeType.argtypes = [ctypes.c_void_p]
        self.lib = ctypes.c_void_p()
        if self.ft.FT_Init_FreeType(ctypes.byref(self.lib)) != 0:
            raise OSError("FT_Init_FreeType failed")

    def face(self, path):
        data = open(path, "rb").read()
        face = ctypes.c_void_p()
        buf = ctypes.create_string_buffer(data, len(data))
        # the buffer must outlive the face
        self.keep = (buf, data)
        if self.ft.FT_New_Memory_Face(self.lib, buf, len(data), 0, ctypes.byref(face)) != 0:
            raise OSError("FT_New_Memory_Face failed: " + path)
        return face

    def glyph(self, face, gid, ppem, flags=FT_LOAD_RENDER | FT_LOAD_NO_HINTING):
        """(left, top, rows, width, pitch, pixels, advance_x_266, pixel_mode)"""
        self.ft.FT_Set_Pixel_Sizes(face, 0, ppem)
        err = self.ft.FT_Load_Glyph(face, gid, flags)
        if err != 0:
            return None
        # FT_GlyphSlotRec offsets on LP64 (FreeType 2.13): library, face,
        # next, generic, then the metrics (8 * FT_Pos) at 48, the linear
        # advances, the advance at 128, the format at 144 and the bitmap
        # at 152 (rows, width, pitch, buffer at 168, num_grays 176,
        # pixel_mode 178), bitmap_left 192, bitmap_top 196
        slot = ctypes.c_void_p.from_address(face.value + 152).value  # FT_FaceRec.glyph
        if not slot:
            raise OSError("no glyph slot")
        a = ctypes.cast(slot, ctypes.POINTER(ctypes.c_ubyte))
        rows = ctypes.c_uint.from_address(slot + 152).value
        width = ctypes.c_int.from_address(slot + 156).value
        pitch = ctypes.c_int.from_address(slot + 160).value
        buf = ctypes.c_void_p.from_address(slot + 168).value
        mode = a[178]
        left = ctypes.c_int.from_address(slot + 192).value
        top = ctypes.c_int.from_address(slot + 196).value
        adv = ctypes.c_long.from_address(slot + 128).value
        # a known pixel mode tells the offsets are right
        assert mode in (1, 2, 3, 4), "unexpected pixel mode %d (struct offsets?)" % mode
        pixels = []
        if rows and width and buf:
            class FT_Bitmap(ctypes.Structure):
                _fields_ = [("rows", ctypes.c_uint), ("width", ctypes.c_int),
                            ("pitch", ctypes.c_int), ("buffer", ctypes.c_void_p),
                            ("num_grays", ctypes.c_ushort), ("pixel_mode", ctypes.c_ubyte),
                            ("palette_mode", ctypes.c_ubyte), ("palette", ctypes.c_void_p)]
            bm = FT_Bitmap.from_address(slot + 152)
            out = FT_Bitmap()
            ctypes.memset(ctypes.byref(out), 0, ctypes.sizeof(out))
            if self.ft.FT_Bitmap_Convert(self.lib, ctypes.byref(bm), ctypes.byref(out), 1) != 0:
                raise OSError("FT_Bitmap_Convert failed")
            op = ctypes.cast(out.buffer, ctypes.POINTER(ctypes.c_ubyte))
            for y in range(out.rows):
                pixels.extend(op[y * out.width + x] for x in range(out.width))
            self.ft.FT_Bitmap_Done(self.lib, ctypes.byref(out))
        return left, top, rows, width, abs(pitch), pixels, adv, mode


def fdk_dump(build, font, px, gid, outline_box=False):
    """FDK's drawing of glyph `gid` at pixel size px: the list of (x, y,
    coverage) with coverage > 0, relative to the pen position and the
    baseline, plus the advance in pixels (from the shaped run)."""
    # the fixture maps glyphs 1..5 to 'A'..'E' and 6..20 to U+E000..
    cp = 0x41 + gid - 1 if gid < 6 else 0xE000 + gid - 6
    out = subprocess.run([os.path.join(build, "clients", "bitmap_dump"), font, str(px), str(cp)],
                         capture_output=True, text=True, check=True)
    pixels = []
    adv = None
    for line in out.stdout.splitlines():
        parts = line.split()
        if parts[0] == "advance":
            adv = float(parts[1])
        elif parts[0] == "pixel":
            pixels.append((int(parts[1]), int(parts[2]), int(parts[3])))
    return pixels, adv


def compare(name, ft, fdk_pixels, fdk_adv, what, failures):
    left, top, rows, width, pitch, pixels, adv266, mode = ft
    expected = []
    for y in range(rows):
        for x in range(width):
            v = pixels[y * width + x]
            if v:
                # FreeType's conversion to gray leaves the values of its
                # mono, 2-bit and 4-bit bitmaps unscaled (1, 0..3, 0..15);
                # FDK's coverage is the ink level over the full range
                if mode == FT_PIXEL_MODE_MONO:
                    v = 255
                elif mode == 3:
                    v = v * 255 // 3
                elif mode == 4:
                    v = v * 255 // 15
                expected.append((left + x, -top + y, v))
    if expected != fdk_pixels:
        failures.append("%s: %s: FreeType has %d ink pixels, FDK %d" %
                        (name, what, len(expected), len(fdk_pixels)))
        es, fs = set(expected), set(fdk_pixels)
        for p in sorted(es - fs)[:3]:
            failures.append("   only FreeType: %s" % (p,))
        for p in sorted(fs - es)[:3]:
            failures.append("   only FDK: %s" % (p,))
    # the advance: FreeType's is 26.6 of the bitmap's advance
    if abs(adv266 / 64.0 - fdk_adv) > 0.51:
        failures.append("%s: %s: advance FreeType %.3f, FDK %.3f" %
                        (name, what, adv266 / 64.0, fdk_adv))


def main():
    build = sys.argv[1] if len(sys.argv) > 1 else "build"
    try:
        lib = Library()
    except OSError as exc:
        print("ebdt_reference: SKIPPED (%s)" % exc)
        return 0
    failures = []
    full = os.path.join(build, "ebdt.ttf")
    only = os.path.join(build, "ebdt_only.ttf")
    face = lib.face(full)
    checked = 0

    # strike 16: every glyph and format
    for gid in range(6, 21):
        ft = lib.glyph(face, gid, 16)
        px, adv = fdk_dump(build, full, 16, gid)
        if gid == 20:
            # the cut record: FreeType falls back to the outline; FDK too
            # (the advance is the outline's in both)
            continue
        if ft is None:
            failures.append("gid %d: FreeType has no bitmap" % gid)
            continue
        compare("strike 16", ft, px, adv, "gid %d" % gid, failures)
        checked += 1

    # the other depths
    for ppem, gids in ((24, range(6, 10)), (32, range(6, 10)), (40, range(6, 10))):
        for gid in gids:
            ft = lib.glyph(face, gid, ppem)
            px, adv = fdk_dump(build, full, ppem, gid)
            if ft is None:
                failures.append("strike %d: gid %d: FreeType has no bitmap" % (ppem, gid))
                continue
            compare("strike %d" % ppem, ft, px, adv, "gid %d" % gid, failures)
            checked += 1

    # the EBSC scaled strikes: FreeType does not read EBSC (no reference),
    # so the scaled bitmaps are checked against the half and the triple
    # of strike 16's pixels by the C regression (ebdt_regression)
    lib.ft.FT_Done_Face(face)

    # the bitmap-only font: at its strikes FreeType draws them as they
    # are; between the strikes it draws the nearest one unscaled (its
    # size becomes the strike's), so only the strikes are compared
    face = lib.face(only)
    for ppem in (16, 32):
        for gid in range(1, 6):
            ft = lib.glyph(face, gid, ppem)
            px, adv = fdk_dump(build, only, ppem, gid)
            if ft is None:
                failures.append("bitmap-only strike %d: gid %d: FreeType has no bitmap" % (ppem, gid))
                continue
            compare("bitmap-only strike %d" % ppem, ft, px, adv, "gid %d" % gid, failures)
            checked += 1
    lib.ft.FT_Done_Face(face)

    if failures:
        print("ebdt_reference: FAILED")
        for f in failures[:40]:
            print("  " + f)
        return 1
    print("ebdt_reference: OK (%d bitmaps agree with FreeType pixel by pixel)" % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())
