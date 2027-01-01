/*
 * FDK — font engine internals shared by font.c (sfnt, cmap, discovery,
 * public API), glyph.c (scaling, grid fitting, rasterization)
 * and cff.c (Type 2 charstrings). Not installed, not public API.
 */
#ifndef FDK_FONT_H
#define FDK_FONT_H

#include "fdk/fdk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------ sfnt types --- */

struct fdk_var;

typedef struct {
    uint8_t *data;
    size_t size;
    size_t dir; /* table directory offset (non-zero for .ttc faces) */
    uint16_t units_per_em;
    uint16_t num_glyphs;
    uint16_t num_hmetrics;
    int16_t loca_long; /* indexToLocFormat */
    int16_t ascender, descender, line_gap;
    const uint8_t *cblc, *cbdt;
    uint32_t cblc_len, cbdt_len;
    const uint8_t *eblc, *ebdt, *ebsc; /* embedded bitmap strikes (sbit.c) */
    uint32_t eblc_len, ebdt_len, ebsc_len;
    const uint8_t *vmtx, *vorg; /* vertical metrics: 'vmtx' (with vhea's count) and VORG */
    uint32_t vmtx_len, vorg_len;
    uint16_t num_vmetrics; /* vhea's numberOfLongVerMetrics, 0 without a vhea */
    const uint8_t *glyf, *loca, *cmap, *hmtx, *kern;
    const uint8_t *cff; /* 'CFF ' or 'CFF2' table of an OpenType ('OTTO') font */
    uint32_t glyf_len, loca_len, cmap_len, hmtx_len, kern_len, cff_len;
    bool is_cff; /* outlines come from CFF charstrings, not 'glyf' */
    bool cff2;   /* the charstrings are CFF2: blend, no widths */
    void *cff_ctx; /* cff.c's parse of the CFF table, lazily built */
    const struct fdk_var *var; /* the variable-font state (varfont.c), set by the font */
} fdk_sfnt;

uint32_t fdk__be_u32(const uint8_t *p);
uint16_t fdk__be_u16(const uint8_t *p);
int16_t fdk__be_i16(const uint8_t *p);
const uint8_t *fdk__find_table(fdk_sfnt *t, uint32_t tag, uint32_t *len_out);

/* ------------------------------------------------------- variable fonts --- */

/* The axes and the current coordinates of a variable font (fvar), its
 * named instances, and the tables that carry the deltas (gvar, HVAR).
 * A coordinate is normalized to -1..1 per axis as the delta tables
 * expect it; the font's static outlines are the default instance. */
#define FDK_VAR_MAX_AXES 8

typedef struct {
    uint32_t tag;
    int32_t min, def, max; /* 16.16 */
    double value;          /* the coordinate set, in design units */
    double norm_raw;       /* -1..1, 0 at the default, before the avar maps */
    double norm;           /* -1..1, 0 at the default, through the avar maps */
    const uint8_t *avar;   /* the axis's avar segment map (the pairs), or NULL */
    uint16_t avar_pairs;
} fdk_var_axis;

typedef struct fdk_var {
    int n_axes;
    fdk_var_axis axes[FDK_VAR_MAX_AXES];
    const uint8_t *instances; /* fvar's instance records */
    uint16_t n_instances, instance_size;
    const uint8_t *gvar, *hvar, *vvar, *mvar; /* NULL when the font has no such table */
    uint32_t gvar_len, hvar_len, vvar_len, mvar_len;
    const uint8_t *avar_map2, *avar_store; /* avar version 2's index map and store */
    uint32_t avar_map2_len, avar_store_len;
    const uint8_t *shared, *data; /* gvar: shared tuples, glyph data */
    uint16_t shared_count, glyph_count;
    bool short_offsets;
    bool active; /* a coordinate is away from its default */
} fdk_var;

bool fdk__var_open(fdk_var *v, fdk_sfnt *sf);
int fdk__var_axes(const fdk_var *v, fdk_variation_axis *out, int cap);
bool fdk__var_set(fdk_var *v, uint32_t tag, double value);
int fdk__var_instances(const fdk_var *v, fdk_named_instance *out, int cap);
void fdk__var_instance_name(const fdk_var *v, const fdk_sfnt *sf, int index, char *out,
                            size_t cap);
bool fdk__var_set_instance(fdk_var *v, int index);
/* the outline deltas of a glyph (font units) for its n_points points
 * (a simple glyph's points and four phantom points; a composite's
 * component offsets and four phantom points); false when there are none.
 * The coordinates and contour ends of a simple glyph (NULL for a
 * composite) let the points a tuple leaves unnamed infer their deltas
 * from the named points of their contour. */
bool fdk__var_gvar(const fdk_var *v, uint16_t gid, double *dx, double *dy, int n_points,
                   const int32_t *xs, const int32_t *ys, const uint16_t *ends, int n_contours);
/* the advance delta of a glyph (font units) from HVAR */
double fdk__var_hvar(const fdk_var *v, uint16_t gid);
/* the vertical deltas of a glyph (font units) from VVAR: the advance
 * height; the top side bearing and the vertical origin, which have a
 * delta only when their index map is there (*has) */
double fdk__var_vvar_advance(const fdk_var *v, uint16_t gid);
double fdk__var_vvar_tsb(const fdk_var *v, uint16_t gid, bool *has);
double fdk__var_vvar_vorg(const fdk_var *v, uint16_t gid, bool *has);
/* the delta of a delta set of any item variation store at the font's
 * coordinates (font units): the VariationIndex device tables of GPOS
 * name one in GDEF's store */
double fdk__var_store_delta(const fdk_var *v, const uint8_t *store, uint32_t store_len,
                            uint32_t outer, uint32_t inner);
/* the delta of a font-wide metric from MVAR (font units): the tag of
 * its record ('hasc', 'hdsc', 'hlgp', 'xhgt', 'cpht', 'undo', 'unds',
 * 'strs', 'stro'...), 0 when the font has none */
double fdk__var_metric(const fdk_var *v, uint32_t tag);
/* the region scalars of an item variation store's data subtable (for
 * CFF2's blend): into out (at most cap), the count, or -1 */
int fdk__var_store_scalars(const fdk_var *v, const uint8_t *store, uint32_t store_len,
                           uint32_t outer, double *out, int cap);

/* Parse the sfnt wrapper of a file (TrueType, OpenType/CFF, collections).
 * Returns 0 on success, -1 with fdk__set_error() filled otherwise. */
int fdk__sfnt_parse(fdk_sfnt *t, uint8_t *data, size_t size, int face);

/* The vertical metrics of a glyph at the font's size and coordinates as
 * HarfBuzz reports them (26.6 px): the advance down the column — the
 * negative of vmtx's advance with its VVAR delta, or without vmtx of the
 * horizontal extents' height — and the origin, whose x is half the
 * horizontal advance and whose y is VORG's (with its VVAR delta), else
 * the glyph's top (its extent and top side bearing, with the VVAR
 * delta), else the ascender. */
int fdk__font_v_advance_266(const fdk_font *font, uint32_t gid);
int fdk__font_v_origin_266(const fdk_font *font, uint32_t gid, int *x266);

/* Glyph id for a code point (0 = not mapped). */
uint32_t fdk__cmap_lookup(const fdk_sfnt *t, uint32_t cp);

/* The Unicode joining type of a code point ('U', 'L', 'R', 'D', 'C' or
 * 'T'; otlayout.c's Arabic joining table). */
char fdk__joining_type(uint32_t cp);

/* OpenType layout (otlayout.c): src/otlayout.h, which the font and the
 * shapers include */

/* --------------------------------------------------------------- outlines --- */

/* An outline in font units, y-up, with the quadratic (TrueType) or cubic
 * (CFF) runs of off-curve points the format uses. `cubic` selects how a
 * run of off-curve points is interpreted by the flattener. */
typedef struct {
    double x, y;
    bool on;
} fdk_gpoint;

typedef struct {
    fdk_gpoint *pts;
    int n, cap;
} fdk_contour;

typedef struct {
    fdk_contour *c;
    int n, cap;
    bool cubic;
} fdk_outline;

bool fdk__outline_push(fdk_outline *o, double x, double y, bool on);
/* The point `index` of a glyph's outline in font units, numbered over
 * every contour's points in order (a composite's components in order),
 * the way GPOS's contour point anchors number them; false for a font
 * without TrueType outlines or a point the glyph does not have. */
bool fdk__outline_point(const fdk_sfnt *sf, uint16_t gid, uint16_t index, int32_t *x, int32_t *y);
bool fdk__outline_pt(fdk_outline *o, double x, double y, bool on);
void fdk__outline_free(fdk_outline *o);

/* Load one glyph's outline (composites resolved). False on malformed
 * data (the outline is then empty and the caller draws nothing). */
bool fdk__glyf_outline(const fdk_sfnt *t, uint16_t gid, fdk_outline *o);
bool fdk__cff_outline(const fdk_sfnt *t, uint16_t gid, fdk_outline *o);
bool fdk__outline_load(const fdk_sfnt *t, uint16_t gid, fdk_outline *o);
bool fdk__glyf_header_box(const fdk_sfnt *t, uint16_t gid, int32_t box[4]);
/* an outline as canvas path commands (pathops.c): the font units scaled
 * by `scale`, y flipped to the canvas's y-down convention, the origin
 * at (0, 0) on the baseline */
bool fdk__outline_to_path(const fdk_outline *o, double scale, fdk_path *out);
void fdk__cff_done(fdk_sfnt *t); /* releases cff_ctx */

/* ------------------------------------------------------------ glyph engine --- */

/*
 * Grid fitting ("light" autohinting plus stem snapping). The horizontal
 * features of a script — baseline, x-height, cap height, ascender,
 * descender — are computed once per face and size from reference glyphs,
 * then snapped to whole pixels. In a glyph, every horizontal feature (a
 * flat stroke, the extremum of a round one) is an edge: at a zone it goes
 * to the zone's row, elsewhere to the nearest pixel row; two edges with
 * ink between them are a stroke and are placed a stroke width apart (a
 * stroke of 0.75 px or more is at least one pixel wide). Vertical stems
 * snap to the pixel columns the same way: the whole stem moves so its
 * left edge lies on a pixel boundary and the width (the weight) is kept
 * — except for strokes of the face's standard width when that width is
 * two pixels or more: they all take the same width, the nearest whole
 * pixel if rounding changes the weight by at most a fifth (a bold
 * face's 2.8 px stems are three solid pixels like its 3.0 px ones
 * instead of ending in an 80% column that differs between letters),
 * else the standard width itself, so the fringe is the same in every
 * letter. Strokes that round to one pixel keep their exact width:
 * taking a fifth from the thinnest stroke of a face lightens it.
 * Every other point is interpolated between the features around it
 * (TrueType's IUP), and keeps its fractional x position (subpixel
 * positioning).
 */
enum { FDK_ZONES_MAX = 8 };

typedef struct {
    double center; /* scaled position, y-down px, 0 = baseline */
    int target;    /* snapped position for flat points */
    bool bottom;   /* a zone letters descend to (baseline, descender) */
} fdk_zone;

typedef struct {
    fdk_zone z[FDK_ZONES_MAX];
    int n;
    double overshoot; /* how far a round letter may overshoot the flat
                       * position (px) and still snap to it */
    double under;     /* how far inside the flat line a feature of the same
                       * height may sit (px) and still snap to it */
    double ppem;      /* the size in pixels, for size-dependent limits */
    double stem;      /* the face's vertical stem width (px): the median
                      * over reference letters, 0 when it has none */
    double bar;       /* the same for horizontal strokes */
    double stem_snap; /* the width stems within 0.35 px of `stem` take: a
                      * whole pixel, or `stem`; 0 = exact widths */
    double bar_snap;  /* the same for bars */
} fdk_zones;

void fdk__zones_init(fdk_zones *zf, const fdk_sfnt *sf, double scale);

/*
 * A rendered glyph: 8-bit area coverage per pixel (0..255), the bitmap
 * box relative to the pen (xoff) and the baseline (yoff, the top edge).
 * An LCD render has three coverages per pixel (r, g, b in the panel's
 * order: w*h*3 bytes) and one pixel of margin left and right of the
 * outline's box for the filter.
 */
typedef struct {
    uint8_t *bitmap; /* caller frees after each render; NULL for empty glyphs */
    int w, h;
    int xoff;
    int yoff;
} fdk_glyph_bit;

/*
 * Scale an outline (px per font unit), shift it by dx px (the subpixel
 * phase), optionally grid-fit it vertically (zf = NULL disables) and
 * rasterize it with exact area coverage. The baseline is the x axis.
 */
void fdk__glyph_render(const fdk_outline *o, const fdk_zones *zf,
                       double scale, double dx, fdk_glyph_bit *out);

/* The same fit, sampled three times per pixel in x and passed through the
 * LCD filter for a panel of the given order (FDK_SUBPIXEL_RGB or
 * FDK_SUBPIXEL_BGR; anything else renders nothing). */
void fdk__glyph_render_lcd(const fdk_outline *o, const fdk_zones *zf,
                           double scale, double dx, int mode,
                           fdk_glyph_bit *out);

#endif /* FDK_FONT_H */
