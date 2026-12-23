#!/usr/bin/env python3
"""Generate a deterministic Xcursor theme for the cursor tests.

The self-test cannot depend on which cursor themes the machine happens
to have installed, so it builds one: every shape gets a solid, unique
color, a fixed hotspot and two nominal sizes (24 and 32), and a second
theme exercises Inheritance= chains (only "text" in it; everything else
comes from the parent).

Xcursor container (little-endian throughout): header {magic bytes
"Xcur", header_size 16, version 1, ntoc}, then ntoc TOC entries {type
0xFFFD0002, subtype(nominal size), position}, then image chunks
{chunk_bytes, type 0xFFFD0002, subtype, version 1, width, height,
xhot, yhot, delay_ms} + ARGB pixels.

Usage: python3 tests/gen_cursor_theme.py ICONS_ROOT
Creates ICONS_ROOT/FDKCursor/... and ICONS_ROOT/FDKCursorChild/...
"""
import os
import struct
import sys

# shape file name -> (color, hotspot at size 24)
SHAPES = {
    "left_ptr":          ((0xE0, 0x30, 0x30), (3, 2)),
    "text":             ((0x30, 0xE0, 0x30), (11, 11)),
    "pointer":          ((0x30, 0x30, 0xE0), (7, 3)),
    "crosshair":        ((0xE0, 0xE0, 0x30), (11, 11)),
    "wait":             ((0xE0, 0x30, 0xE0), (11, 12)),
    "move":             ((0x30, 0xE0, 0xE0), (11, 11)),
    "sb_v_double_arrow": ((0xE0, 0x80, 0x30), (11, 11)),
    "sb_h_double_arrow": ((0x80, 0xE0, 0x30), (11, 11)),
    "nwse-resize":      ((0x60, 0x60, 0xE0), (9, 9)),
    "nesw-resize":      ((0xE0, 0x60, 0x60), (9, 9)),
    "not-allowed":      ((0x90, 0x90, 0x90), (11, 11)),
}

SIZES = (24, 32)


def chunk(width, height, nominal, hotspot, color):
    px = bytearray()
    r, g, b = color
    for y in range(height):
        for x in range(width):
            if x > width - 4 and y < 3:
                px += struct.pack("<I", 0)          # transparent corner
            elif y == x:
                px += struct.pack("<I", (0xFF << 24) | (255 - r) << 16
                                 | (255 - g) << 8 | (255 - b))  # diagonal
            else:
                px += struct.pack("<I", (0xFF << 24) | r << 16 | g << 8 | b)
    hx = min(hotspot[0], width - 1)
    hy = min(hotspot[1], height - 1)
    head = struct.pack("<IIIIIIIII", 36 + len(px), 0xFFFD0002, nominal, 1,
                       width, height, hx, hy, 0)
    return head + bytes(px)


def xcur(chunks):
    out = b"Xcur" + struct.pack("<III", 16, 1, len(chunks))
    pos = 16 + 12 * len(chunks)
    for c in chunks:
        out += struct.pack("<III", 0xFFFD0002, c[1], pos)
        pos += len(c[0])
    for c in chunks:
        out += c[0]
    return out


def build_theme(root, name, shapes, inherit=None):
    os.makedirs(os.path.join(root, name, "cursors"), exist_ok=True)
    for fname, (color, hotspot) in shapes.items():
        chunks = [(chunk(s, s, s, hotspot, color), s) for s in SIZES]
        with open(os.path.join(root, name, "cursors", fname), "wb") as f:
            f.write(xcur(chunks))
    if inherit:
        with open(os.path.join(root, name, "index.theme"), "w") as f:
            f.write("[Icon Theme]\nName=%s\nInherits=%s\n" % (name, inherit))


def truncated_theme(root):
    """FDKCursorTrunc: every file's winning image chunk is cut short.

    The TOC stays complete and valid, so the loader walks it and picks
    a chunk whose header starts inside the file but extends past EOF:
    the header-length bug reads hotspot bytes beyond the buffer. Each
    file carries TWO same-nominal chunks — the second exists only to
    push the first past offset 36, where the old pos<36 guard no
    longer helps and the first wins the best-size pick. Two cut
    depths: "text" loses everything from the first hotspot byte (the
    xhot/yhot reads are wholly past the end), "left_ptr" keeps every
    field the parser reads and misses only the last delay byte, so
    the pixel-length check must reject it.
    """
    name = "FDKCursorTrunc"
    os.makedirs(os.path.join(root, name, "cursors"), exist_ok=True)
    for fname, cut in (("text", 24), ("left_ptr", 35)):
        chunks = [(chunk(24, 24, 24, (11, 11), SHAPES[fname][0]), 24),
                  (chunk(24, 24, 24, (11, 11), SHAPES[fname][0]), 24)]
        data = xcur(chunks)
        pos = 16 + 12 * len(chunks)  # where the first chunk begins
        assert pos >= 36
        with open(os.path.join(root, name, "cursors", fname), "wb") as f:
            f.write(data[:pos + cut])


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "fdk-cursor-icons"
    os.makedirs(root, exist_ok=True)
    build_theme(root, "FDKCursor", SHAPES)
    # child theme: only "text" is its own; everything else inherits
    build_theme(root, "FDKCursorChild", {"text": SHAPES["text"]},
                inherit="FDKCursor")
    # truncated files: the header-length regression
    truncated_theme(root)
    print(f"generated cursor themes under {root}")


if __name__ == "__main__":
    main()
