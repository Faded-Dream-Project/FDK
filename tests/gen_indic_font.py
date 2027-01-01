#!/usr/bin/env python3
"""Generate FDK's Devanagari test font (a small, valid TrueType file).

The Indic shaper is tested against expectations that need no reference and
against libharfbuzz when its library loads (tests/indic_regression.c); CI
machines have no Devanagari font, so the test generates this one.

Glyphs are boxes (font units, y-up, 1000 to the em): the characters the
test strings use, and the forms the font's GSUB substitutes them with:

  ka, ra, ya, ta, a, e; halant, the vowel signs i, u and aa, the vowel sign
  e, anusvara, nukta, the dotted circle, ZWJ and ZWNJ, space;
  ka_nukta (nukt), reph (rphf: ra + halant, a mark), ya_sub (blwf: halant + ya),
  ka_half (half: ka + halant), ka_virama (half: ka + halant + ZWJ),
  ra_virama (pres: ra + halant + ZWJ), ki (pres: the i matra, which the
  shaper moves before the base, + ka), ka_aa (psts: ka + aa, through a
  mark filtering set), ka_reph (abvs: ka after a reph, a chaining context
  of two inputs whose recursion reaches a lookup no feature lists).

The lookups cover what the engine's tests need: a mark filtering set (the
ka + u ligature names set 0, which has no vowel sign, so it never forms;
ka + aa names set 1 and forms), an ignore-marks flag (ya + aa never forms),
a chaining context whose input has two glyphs and whose recursion reaches a
lookup no feature lists, a pair adjustment that a ZWJ between the glyphs
does not stop, two mark attachments (the u matra under ka, the reph above
ka), GDEF glyph classes and two mark glyph sets.

Usage: python3 tests/gen_indic_font.py OUT.ttf
"""
import struct
import sys

UPEM = 1000

# name: (advance, contours) — a contour is a list of on-curve points
GLYPHS = [
    (".notdef", 600, [[(50, 0), (550, 0), (550, 700), (50, 700)]]),
    ("space", 300, []),
    ("dottedcircle", 600, [[(100, 300), (130, 270), (160, 300), (130, 330)]]),
    ("ka", 600, [[(50, 0), (550, 0), (550, 700), (50, 700)]]),
    ("ra", 600, [[(50, 0), (550, 0), (550, 600), (50, 600)]]),
    ("ya", 600, [[(50, -100), (550, -100), (550, 600), (50, 600)]]),
    ("ta", 600, [[(50, 0), (550, 0), (550, 650), (50, 650)]]),
    ("a", 600, [[(50, 0), (550, 0), (550, 550), (50, 550)]]),
    ("e", 500, [[(50, 0), (450, 0), (450, 500), (50, 500)]]),
    ("acute", 0, [[(200, 600), (230, 630), (260, 600), (230, 570)]]),
    ("halant", 0, [[(200, -50), (400, -50), (300, -150)]]),
    ("imatra", 0, [[(50, 650), (150, 650), (150, 800), (50, 800)]]),
    ("aamatra", 300, [[(50, 500), (250, 500), (250, 600), (50, 600)]]),
    ("umatra", 0, [[(200, -150), (400, -150), (400, -50), (200, -50)]]),
    ("ematra", 300, [[(50, 500), (250, 500), (250, 560), (50, 560)]]),
    ("anusvara", 0, [[(200, 750), (400, 750), (400, 850), (200, 850)]]),
    ("nukta", 0, [[(250, 50), (350, 50), (350, 150), (250, 150)]]),
    ("zwj", 0, []),
    ("zwnj", 0, []),
    ("ka_nukta", 600, [[(50, 0), (550, 0), (550, 700), (50, 700)],
                       [(250, 50), (350, 50), (350, 150), (250, 150)]]),
    ("reph", 0, [[(200, 750), (400, 750), (400, 850), (200, 850)]]),
    ("ya_sub", 0, [[(50, -250), (550, -250), (550, -50), (50, -50)]]),
    ("ka_half", 400, [[(50, 0), (450, 0), (450, 700), (50, 700)]]),
    ("ka_virama", 500, [[(50, 0), (450, 0), (450, 700), (50, 700)],
                        [(200, -150), (400, -150), (300, -250)]]),
    ("ra_virama", 500, [[(50, 0), (450, 0), (450, 600), (50, 600)],
                        [(200, -150), (400, -150), (300, -250)]]),
    ("ki", 600, [[(50, 0), (550, 0), (550, 800), (50, 800)]]),
    ("ka_aa", 800, [[(50, 0), (750, 0), (750, 700), (50, 700)]]),
    ("ka_u", 600, [[(50, -150), (550, -150), (550, 700), (50, 700)]]),
    ("ka_reph", 600, [[(50, 0), (550, 0), (550, 750), (50, 750)]]),
]
GID = {name: i for i, (name, _, _) in enumerate(GLYPHS)}
N_GLYPHS = len(GLYPHS)

# code point -> glyph
CMAP = {
    0x20: "space", 0x25CC: "dottedcircle", 0x65: "e", 0x0301: "acute",
    0x0915: "ka", 0x0930: "ra", 0x092F: "ya", 0x0924: "ta", 0x0905: "a",
    0x094D: "halant", 0x093F: "imatra", 0x093E: "aamatra", 0x0941: "umatra",
    0x0946: "ematra", 0x0902: "anusvara", 0x093C: "nukta",
    0x200D: "zwj", 0x200C: "zwnj",
}


def be16(v):
    return struct.pack(">H", v & 0xFFFF)


def i16(v):
    return struct.pack(">h", v)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


# ------------------------------------------------------------ the builders ---
# A builder appends bytes; ptr() reserves an Offset16 slot and patch16()
# fills one with the distance from `base` to the end of the data.


class B:
    def __init__(self):
        self.data = bytearray()

    def add(self, data):
        self.data += data

    def here(self):
        return len(self.data)

    def ptr(self):
        pos = len(self.data)
        self.data += b"\0\0"
        return pos

    def patch16(self, pos, base):
        off = len(self.data) - base
        assert 0 <= off < 65536, off
        self.data[pos:pos + 2] = be16(off)

    def done(self):
        return bytes(self.data)


def coverage(names):
    """Coverage format 1: a sorted list of glyph ids."""
    gids = sorted(GID[n] for n in names)
    return be16(1) + be16(len(gids)) + b"".join(be16(g) for g in gids)


def ligature_sub(first, ligatures):
    """LigatureSubst format 1 covering `first`: one LigatureSet holding
    every ligature of (components, glyph), longest first as the format
    wants."""
    ligatures = sorted(ligatures, key=lambda l: -len(l[0]))
    b = B()
    b.add(be16(1))
    cov = b.ptr()
    b.add(be16(1))
    setp = b.ptr()
    b.patch16(cov, 0)
    b.add(coverage([first]))
    b.patch16(setp, 0)
    set_at = b.here()
    b.add(be16(len(ligatures)))
    lptrs = [b.ptr() for _ in ligatures]
    for p, (comps, lig) in zip(lptrs, ligatures):
        b.patch16(p, set_at)
        b.add(be16(GID[lig]) + be16(len(comps)) +
              b"".join(be16(GID[c]) for c in comps[1:]))
    return b.done()


def single_sub(pairs):
    """SingleSubst format 2: a list of (from, to)."""
    b = B()
    b.add(be16(2))
    cov = b.ptr()
    b.add(be16(len(pairs)) + b"".join(be16(GID[t]) for _, t in pairs))
    b.patch16(cov, 0)
    b.add(coverage([f for f, _ in pairs]))
    return b.done()


def multiple_sub(pairs):
    """MultipleSubst format 1: a list of (from, [to, ...])."""
    b = B()
    b.add(be16(1))
    cov = b.ptr()
    b.add(be16(len(pairs)))
    ptrs = [b.ptr() for _, _ in pairs]
    b.patch16(cov, 0)
    b.add(coverage([f for f, _ in pairs]))
    for p, (_, tos) in zip(ptrs, pairs):
        b.patch16(p, 0)
        b.add(be16(len(tos)) + b"".join(be16(GID[t]) for t in tos))
    return b.done()


def chain3(inputs, records):
    """ChainContext format 3: the inputs (lists of glyph names) in sequence,
    then (sequence index, lookup index) records; no backtrack or lookahead."""
    b = B()
    b.add(be16(3) + be16(0))
    b.add(be16(len(inputs)))
    covs = [b.ptr() for _ in inputs]
    b.add(be16(0))
    b.add(be16(len(records)) + b"".join(be16(s) + be16(l) for s, l in records))
    for p, names in zip(covs, inputs):
        b.patch16(p, 0)
        b.add(coverage(names))
    return b.done()


def pair_pos(pairs, value):
    """PairPos format 1: `pairs` of (first, second), one xAdvance for the
    first glyph."""
    b = B()
    b.add(be16(1))
    cov = b.ptr()
    b.add(be16(0x0004) + be16(0))
    b.add(be16(len(pairs)))
    ptrs = [b.ptr() for _ in pairs]
    b.patch16(cov, 0)
    b.add(coverage([p[0] for p in pairs]))
    for p, (first, second) in zip(ptrs, pairs):
        b.patch16(p, 0)
        b.add(be16(1) + be16(GID[second]) + i16(value))
    return b.done()


def mark_base(marks, bases):
    """MarkBasePos format 1: `marks` maps a glyph to (class, x, y) and
    `bases` maps a glyph to its anchors, one per mark class. A mark's
    anchor may be (class, x, y, point): format 2, which names a contour
    point of the mark whose coordinates the anchor gives instead of x
    and y when the renderer reads points (the u matra's: its first
    point lies off the anchor, so a shaper that reads the point places
    the matra elsewhere than HarfBuzz, which uses x and y)."""
    n_classes = 1 + max(anchor[0] for _, anchor in marks.items())
    b = B()
    b.add(be16(1))
    mcov = b.ptr()
    bcov = b.ptr()
    b.add(be16(n_classes))
    marr = b.ptr()
    barr = b.ptr()
    b.patch16(mcov, 0)
    b.add(coverage(marks))
    b.patch16(bcov, 0)
    b.add(coverage(bases))
    marr_at = b.here()
    b.patch16(marr, 0)
    b.add(be16(len(marks)))
    mptrs = []
    for name, anchor in marks.items():
        b.add(be16(anchor[0]))
        mptrs.append(b.ptr())
    barr_at = b.here()
    b.patch16(barr, 0)
    b.add(be16(len(bases)))
    bptrs = []
    for name, anchors in bases.items():
        for _ in range(n_classes):
            bptrs.append(b.ptr())
    for (name, anchor), p in zip(marks.items(), mptrs):
        b.patch16(p, marr_at)
        if len(anchor) == 4:
            _, x, y, point = anchor
            b.add(be16(2) + i16(x) + i16(y) + be16(point))
        else:
            _, x, y = anchor
            b.add(be16(1) + i16(x) + i16(y))
    for bi, (name, anchors) in enumerate(bases.items()):
        for cls, (x, y) in enumerate(anchors):
            b.patch16(bptrs[bi * n_classes + cls], barr_at)
            b.add(be16(1) + i16(x) + i16(y))
    return b.done()


def lookup(kind, subtables, flag=0, mark_set=None):
    b = B()
    b.add(be16(kind) + be16(flag) + be16(len(subtables)))
    ptrs = [b.ptr() for _ in subtables]
    if mark_set is not None:
        # the set index follows the sub-table offsets, before the sub-tables
        assert flag & 0x0010
        b.add(be16(mark_set))
    for p, s in zip(ptrs, subtables):
        b.patch16(p, 0)
        b.add(s)
    return b.done()


def layout_table(scripts, features, lookups):
    """GSUB or GPOS: `scripts` maps a tag to the feature tags it enables in
    its default language system; `features` maps a tag to its lookups.
    The script and the feature records are sorted by tag, as the
    specification requires of them."""
    b = B()
    b.add(be32(0x00010000))
    sl, fl, ll = b.ptr(), b.ptr(), b.ptr()
    tags = sorted(features)
    index = {t: i for i, t in enumerate(tags)}
    scripts = {t: scripts[t] for t in sorted(scripts)}
    feature_list = b.here()
    b.patch16(fl, 0)
    b.add(be16(len(tags)))
    fptrs = []
    for tag in tags:
        b.add(tag)
        fptrs.append(b.ptr())
    for tag, p in zip(tags, fptrs):
        b.patch16(p, feature_list)
        b.add(be16(0) + be16(len(features[tag])) + b"".join(be16(l) for l in features[tag]))
    script_list = b.here()
    b.patch16(sl, 0)
    b.add(be16(len(scripts)))
    sptrs = []
    for tag in scripts:
        b.add(tag)
        sptrs.append(b.ptr())
    for tag, p in zip(scripts, sptrs):
        script = b.here()
        b.patch16(p, script_list)
        dflt = b.ptr()
        b.add(be16(0))
        lang = b.here()
        b.patch16(dflt, script)
        b.add(be16(0) + be16(0) + be16(len(scripts[tag])))
        for f in scripts[tag]:
            b.add(be16(index[f]))
    lookup_list = b.here()
    b.patch16(ll, 0)
    b.add(be16(len(lookups)))
    lptrs = [b.ptr() for _ in lookups]
    for p, lk in zip(lptrs, lookups):
        b.patch16(p, lookup_list)
        b.add(lk)
    return b.done()


def gdef(marks, bases, ligatures, sets):
    """GDEF 1.0 with glyph classes, or 1.2 with mark glyph sets."""
    b = B()
    b.add(be32(0x00010002 if sets else 0x00010000))
    gcd = b.ptr()
    b.add(be16(0) + be16(0) + be16(0))  # no attach, caret or mark attach data
    mgs = b.ptr() if sets else None
    b.patch16(gcd, 0)
    cls = {g: 1 for g in bases}
    cls.update({g: 2 for g in ligatures})
    cls.update({g: 3 for g in marks})
    first, last = min(cls), max(cls)
    # ClassDef format 1: the classes of every glyph from `first` on
    b.add(be16(1) + be16(first) + be16(last - first + 1) +
          b"".join(be16(cls.get(g, 0)) for g in range(first, last + 1)))
    if sets:
        at = b.here()
        b.patch16(mgs, 0)
        b.add(be16(1) + be16(len(sets)))
        ptrs = []
        for _ in sets:
            ptrs.append(len(b.data))
            b.add(b"\0\0\0\0")  # Offset32
        for names, p in zip(sets, ptrs):
            b.data[p:p + 4] = be32(len(b.data) - at)
            b.add(coverage(names))
    return b.done()


def glyf_entry(contours):
    ncont = len(contours)
    if ncont == 0:
        return i16(0) + i16(0) * 4
    pts = [p for c in contours for p in c]
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    out = i16(ncont) + i16(min(xs)) + i16(min(ys)) + i16(max(xs)) + i16(max(ys))
    end = 0
    for c in contours:
        end += len(c)
        out += be16(end - 1)
    out += be16(0) + b"\x01" * len(pts)
    px = 0
    for p in pts:
        out += i16(p[0] - px)
        px = p[0]
    py = 0
    for p in pts:
        out += i16(p[1] - py)
        py = p[1]
    if len(out) % 2:
        out += b"\0"
    return out


def assemble(glyph_list, cmap_map, layout_tables):
    """The sfnt file of a font: `glyph_list` the (name, advance, contours)
    glyphs in their glyph order, `cmap_map` the code points by glyph name,
    `layout_tables` the GDEF, GSUB and GPOS tables by tag."""
    GLYPHS = glyph_list
    CMAP = cmap_map
    GID = {name: k for k, (name, _, _) in enumerate(GLYPHS)}
    N_GLYPHS = len(GLYPHS)
    glyphs = [glyf_entry(c) for _, _, c in GLYPHS]
    offsets = [0]
    for g in glyphs:
        offsets.append(offsets[-1] + len(g))
    glyf = b"".join(glyphs)
    loca = b"".join(be16(o // 2) for o in offsets)
    hmtx = b"".join(be16(adv) + i16(50) for _, adv, _ in GLYPHS)

    cps = sorted(CMAP)
    bmp = [c for c in cps if c <= 0xFFFF]
    seg_count = len(bmp) + 1
    # searchRange: twice the largest power of two that fits the segments
    es = seg_count.bit_length() - 1
    sr = 2 << es
    end_codes = b"".join(be16(c) for c in bmp) + be16(0xFFFF)
    start_codes = b"".join(be16(c) for c in bmp) + be16(0xFFFF)
    # one glyph id array entry per segment: every idRangeOffset points
    # 2 * segCount bytes on, to the glyph id array entry of its segment
    range_offs = be16(2 * seg_count) * seg_count
    fmt4 = (be16(4) + be16(0) + be16(0) + be16(seg_count * 2) + be16(sr) +
            be16(es) + be16(seg_count * 2 - sr) + end_codes +
            be16(0) + start_codes + i16(0) * seg_count + range_offs +
            b"".join(be16(GID[CMAP[c]]) for c in bmp))
    fmt4 = fmt4[:2] + be16(len(fmt4)) + fmt4[4:]
    # a format 12 (segmented coverage) table as well when a code point
    # lies beyond the basic multilingual plane
    segs = []
    for c in cps:
        if segs and segs[-1][1] + 1 == c and GID[CMAP[c]] == GID[CMAP[segs[-1][0]]] + (c - segs[-1][0]):
            segs[-1][1] = c
        else:
            segs.append([c, c])
    groups = b"".join(be32(a) + be32(b) + be32(GID[CMAP[a]]) for a, b in segs)
    fmt12 = be16(12) + be16(0) + be32(16 + len(groups)) + be32(0) + be32(len(segs)) + groups
    beyond = len(bmp) != len(cps)
    at4 = 4 + (16 if beyond else 8)
    cmap = be16(0) + be16(2 if beyond else 1) + be16(3) + be16(1) + be32(at4)
    if beyond:
        cmap += be16(3) + be16(10) + be32(at4 + len(fmt4))
    cmap += fmt4 + (fmt12 if beyond else b"")

    head = struct.pack(
        ">IIIIHHqqhhhhHHhhh",
        0x00010000, 0x00010000, 0, 0x5F0F3CF5, 0x0003, UPEM, 0, 0,
        0, -300, 800, 900, 0, 8, 2, 0, 0)
    # hhea is 36 bytes: version, the three line metrics, the advance and
    # extent limits, the caret slope, four reserved shorts, the format,
    # the number of hmtx longs
    hhea = struct.pack(
        ">IhhhHhhhhhhhhhhhH",
        0x00010000, 900, -300, 0, 800, 0, 0, 800, 1, 0, 0, 0, 0, 0, 0, 0, N_GLYPHS)
    maxp = struct.pack(">IH", 0x00005000, N_GLYPHS)  # version 0.5: no outline limits

    tables = dict(layout_tables)
    tables.update({
        b"cmap": cmap,
        b"glyf": glyf,
        b"head": head,
        b"hhea": hhea,
        b"hmtx": hmtx,
        b"loca": loca,
        b"maxp": maxp,
    })
    names = sorted(tables)
    n = len(names)
    sr = 1
    while sr * 2 <= n:
        sr *= 2
    out = struct.pack(">IHHHH", 0x00010000, n, sr * 16, sr.bit_length() - 1, n * 16 - sr * 16)
    at = 12 + 16 * n
    for tag in names:
        data = tables[tag]
        padded = data + b"\0" * (-len(data) % 4)
        out += tag + be32(0) + be32(at) + be32(len(data)) + b"\0" * 0
        tables[tag] = padded
        at += len(padded)
    for tag in names:
        out += tables[tag]
    return out


def build():
    marks = ["imatra", "aamatra", "umatra", "ematra", "anusvara", "nukta", "halant", "acute",
             "reph"]
    bases = ["ka", "ra", "ya", "ta", "a", "e", "dottedcircle"]
    ligs = ["ka_nukta", "ya_sub", "ka_half", "ka_virama", "ra_virama", "ki", "ka_aa", "ka_u",
            "ka_reph"]

    gsub_lookups = [
        lookup(4, [ligature_sub("ka", [(["ka", "nukta"], "ka_nukta")])]),          # 0 nukt
        lookup(4, [ligature_sub("ra", [(["ra", "halant"], "reph")])]),             # 1 rphf
        lookup(4, [ligature_sub("halant", [(["halant", "ya"], "ya_sub")])]),       # 2 blwf
        lookup(4, [ligature_sub("ka", [(["ka", "halant"], "ka_half"),
                                       (["ka", "halant", "zwj"], "ka_virama"),
                                       (["ka", "halant", "zwnj"], "ka_virama")])]),  # 3 half
        lookup(4, [ligature_sub("imatra", [(["imatra", "ka"], "ki")])]),           # 4 pres
        # psts: ka + aa forms through mark set 1 (the vowel signs); ka + u names
        # set 0 (the nukta and the halant) and never forms; ya + aa is told to
        # ignore marks, so the vowel sign is skipped and it never forms either
        lookup(4, [ligature_sub("ka", [(["ka", "aamatra"], "ka_aa")])], 0x0010, 1),  # 5
        lookup(4, [ligature_sub("ka", [(["ka", "umatra"], "ka_u")])], 0x0010, 0),    # 6
        lookup(4, [ligature_sub("ya", [(["ya", "aamatra"], "ka_aa")])], 0x0008),     # 7
        # abvs: ka followed by a reph (two input glyphs, then the
        # recursion; the shaper has moved the reph behind the consonant by
        # the time this feature runs)
        lookup(6, [chain3([["ka"], ["reph"]], [(0, 9)])]),                             # 8
        lookup(1, [single_sub([("ka", "ka_reph")])]),                                 # 9
        # pres: ra + halant + ZWJ keeps the halant
        lookup(4, [ligature_sub("ra", [(["ra", "halant", "zwj"], "ra_virama")])]),  # 10
    ]
    gsub = layout_table(
        {b"dev2": [b"nukt", b"rphf", b"blwf", b"half", b"pres", b"psts", b"abvs"]},
        {b"nukt": [0], b"rphf": [1], b"blwf": [2], b"half": [3], b"pres": [4, 10],
         b"psts": [5, 6, 7], b"abvs": [8]},
        gsub_lookups)

    gpos_lookups = [
        lookup(2, [pair_pos([("ka", "aamatra")], -100)]),                           # 0 kern
        # mark: the u matra under ka, the reph above ka (or the ka after a
        # reph)
        # the u matra's anchor is format 2 naming its first contour point,
        # (200, -150): the matra sits by the anchor's (0, -100)
        lookup(4, [mark_base({"umatra": (0, 0, -100, 0), "reph": (1, 0, 0)},
                             {"ka": [(300, 0), (300, 750)], "ka_reph": [(300, 0), (300, 750)]})]),  # 1
    ]
    gpos = layout_table(
        {b"dev2": [b"kern", b"mark"], b"DFLT": [b"kern", b"mark"]},
        {b"kern": [0], b"mark": [1]},
        gpos_lookups)

    return assemble(GLYPHS, CMAP, {b"GDEF": gdef([GID[m] for m in marks], [GID[b] for b in bases], [GID[l] for l in ligs],
                      [["nukta", "halant"], ["imatra", "aamatra", "umatra", "ematra", "anusvara"]]),
                      b"GSUB": gsub, b"GPOS": gpos})


def main():
    if len(sys.argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    with open(sys.argv[1], "wb") as f:
        f.write(build())
    return 0


if __name__ == "__main__":
    sys.exit(main())
