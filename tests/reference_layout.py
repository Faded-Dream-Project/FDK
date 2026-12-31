#!/usr/bin/env python3
"""The lines of paragraphs as Pango or Qt lays them out — the reference
of FDK's layout (tests/clients/layout_dump.c prints the same format).

Test-only: Pango through ctypes (libpango-1.0, libpangoft2-1.0 and
libgobject-2.0 from the system), Qt through PyQt5 when it is installed
(an offscreen QGuiApplication). Neither is linked or loaded by the
toolkit. Both wrap words that are longer than the line (Pango's
PANGO_WRAP_WORD_CHAR, the wrap mode of GTK's labels; Qt's
WrapAtWordBoundaryOrAnywhere), as FDK does; their defaults would let
such a word overflow its line.

The specification arrives on standard input, one paragraph a line: the
width in pixels (0: no wrapping), a tab, the UTF-8 text. Output, one
paragraph after another:

    PARA <width in pixels>
    LINE <start byte> <end byte> <width in 26.6 px>
    END

The start and end are byte offsets into the UTF-8 text; the end excludes
the line's break. usage: reference_layout.py pango|qt FONT PIXELS
(PIXELS: the size in pixels; FONT: the file for Qt, the family for
Pango, which picks the face through fontconfig). FDK_QT_PATH names a
directory to import PyQt5 from when it is not on the interpreter's path.
"""
import ctypes
import sys


def utf16_map(text):
    """byte offsets of every UTF-16 unit of `text` (and one past the end)"""
    out = []
    for i, ch in enumerate(text):
        out.append(len(text[:i].encode("utf-8")))
        if ord(ch) > 0xFFFF:
            out.append(len(text[:i].encode("utf-8")))
    out.append(len(text.encode("utf-8")))
    return out


class Pango:
    def __init__(self, family, px):
        pango = ctypes.CDLL("libpango-1.0.so.0")
        ft2 = ctypes.CDLL("libpangoft2-1.0.so.0")
        gobject = ctypes.CDLL("libgobject-2.0.so.0")
        self.p = pango
        self.g = gobject
        self.SCALE = 1024
        ft2.pango_ft2_font_map_new.restype = ctypes.c_void_p
        pango.pango_font_map_create_context.restype = ctypes.c_void_p
        pango.pango_font_map_create_context.argtypes = [ctypes.c_void_p]
        pango.pango_layout_new.restype = ctypes.c_void_p
        pango.pango_layout_new.argtypes = [ctypes.c_void_p]
        # Pango 1.56 renamed pango_font_description_new_from_string
        from_string = "pango_font_description_from_string"
        if not hasattr(pango, from_string):
            from_string = "pango_font_description_new_from_string"
        self.from_string = getattr(pango, from_string)
        self.from_string.restype = ctypes.c_void_p
        self.from_string.argtypes = [ctypes.c_char_p]
        pango.pango_font_description_set_absolute_size.argtypes = [ctypes.c_void_p, ctypes.c_double]
        pango.pango_layout_set_font_description.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        pango.pango_layout_set_width.argtypes = [ctypes.c_void_p, ctypes.c_int]
        pango.pango_layout_set_wrap.argtypes = [ctypes.c_void_p, ctypes.c_int]
        pango.pango_layout_set_text.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
        pango.pango_layout_get_line_count.argtypes = [ctypes.c_void_p]
        pango.pango_layout_get_line_readonly.restype = ctypes.c_void_p
        pango.pango_layout_get_line_readonly.argtypes = [ctypes.c_void_p, ctypes.c_int]
        # PangoLayoutLine: layout pointer, gint start_index, guint length, ...
        pango.pango_layout_line_get_extents.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                                        ctypes.c_void_p]
        pango.pango_layout_get_pixel_size.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                                      ctypes.c_void_p]
        self.fontmap = ft2.pango_ft2_font_map_new()
        self.context = pango.pango_font_map_create_context(self.fontmap)
        # subpixel glyph positions, as FDK and Qt keep them (Pango rounds
        # them to whole pixels by default)
        pango.pango_context_set_round_glyph_positions.argtypes = [ctypes.c_void_p, ctypes.c_bool]
        pango.pango_context_set_round_glyph_positions(self.context, False)
        self.desc = self.from_string(family.encode("utf-8"))
        pango.pango_font_description_set_absolute_size(self.desc, float(px) * self.SCALE)
        self.layout = pango.pango_layout_new(self.context)
        pango.pango_layout_set_font_description(self.layout, self.desc)
        # PANGO_WRAP_WORD_CHAR: at a word boundary, or anywhere in a word
        # that is longer than the line
        pango.pango_layout_set_wrap(self.layout, 2)
        gobject.g_object_unref.argtypes = [ctypes.c_void_p]

    def dump(self, width, text):
        p, scale = self.p, self.SCALE
        p.pango_layout_set_width(self.layout, int(width) * scale if width > 0 else -1)
        data = text.encode("utf-8")
        p.pango_layout_set_text(self.layout, data, len(data))
        out = []
        for i in range(p.pango_layout_get_line_count(self.layout)):
            line = p.pango_layout_get_line_readonly(self.layout, i)
            start = ctypes.c_int32.from_address(line + 8).value
            length = ctypes.c_uint32.from_address(line + 12).value
            logical = (ctypes.c_int32 * 4)()
            p.pango_layout_line_get_extents(line, None, logical)
            out.append((start, start + length, int(round(logical[2] * 64 / scale))))
        return out


class Qt:
    def __init__(self, path, px):
        import os
        import sys
        os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
        if os.environ.get("FDK_QT_PATH"):
            # where PyQt5 lives when it is not on the interpreter's path
            sys.path.insert(0, os.environ["FDK_QT_PATH"])
        from PyQt5.QtGui import QFont, QTextLayout, QGuiApplication
        from PyQt5.QtGui import QTextOption
        self.QTextOption = QTextOption
        self.app = QGuiApplication(["reference_layout"])
        self.font = QFont(path)
        self.font.setPixelSize(int(px))
        self.QTextLayout = QTextLayout
        self.QGuiApplication = QGuiApplication

    def dump(self, width, text):
        layout = self.QTextLayout(text, self.font)
        option = self.QTextOption()
        # WrapAtWordBoundaryOrAnywhere: at a word boundary, or anywhere
        # in a word that is longer than the line
        option.setWrapMode(self.QTextOption.WrapAtWordBoundaryOrAnywhere)
        layout.setTextOption(option)
        layout.beginLayout()
        mapping = utf16_map(text)
        out = []
        while True:
            line = layout.createLine()
            if not line.isValid():
                break
            # an unlimited line is one wide enough for any text
            line.setLineWidth(float(width) if width > 0 else 1e9)
            start, end = line.textStart(), line.textStart() + line.textLength()
            out.append((mapping[start], mapping[end], int(round(line.naturalTextWidth() * 64))))
        layout.endLayout()
        return out


def main():
    if len(sys.argv) < 4 or sys.argv[1] not in ("pango", "qt"):
        print(__doc__, file=sys.stderr)
        return 2
    backend = (Pango if sys.argv[1] == "pango" else Qt)(sys.argv[2], sys.argv[3])
    for raw in sys.stdin:
        raw = raw.rstrip("\n")
        if "\t" not in raw:
            continue
        width, text = raw.split("\t", 1)
        print(f"PARA {int(width)}")
        for start, end, w in backend.dump(int(width), text):
            print(f"LINE {start} {end} {w}")
        print("END")
    return 0


if __name__ == "__main__":
    sys.exit(main())
