/*
 * FDK — font engine internals shared by font.c (sfnt, cmap, discovery,
 * public API), glyph.c (scaling, vertical grid fitting, rasterization)
 * and cff.c (Type 2 charstrings). Not installed, not public API.
 */
#ifndef FDK_FONT_H
#define FDK_FONT_H

#include "fdk/fdk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------ sfnt types --- */

typedef struct {
    uint8_t *data;
    size_t size;
    size_t dir; /* table directory offset (non-zero for .ttc faces) */
    uint16_t units_per_em;
    uint16_t num_glyphs;
    uint16_t num_hmetrics;
    int16_t loca_long; /* indexToLocFormat */
    int16_t ascender, descender, line_gap;
    const uint8_t *glyf, *loca, *cmap, *hmtx, *kern;
    const uint8_t *cff; /* 'CFF ' table of an OpenType/CFF ('OTTO') font */
    uint32_t glyf_len, loca_len, cmap_len, hmtx_len, kern_len, cff_len;
    bool is_cff; /* outlines come from CFF charstrings, not 'glyf' */
    void *cff_ctx; /* cff.c's parse of the CFF table, lazily built */
} fdk_sfnt;

uint32_t fdk__be_u32(const uint8_t *p);
uint16_t fdk__be_u16(const uint8_t *p);
int16_t fdk__be_i16(const uint8_t *p);
const uint8_t *fdk__find_table(fdk_sfnt *t, uint32_t tag, uint32_t *len_out);

/* Parse the sfnt wrapper of a file (TrueType, OpenType/CFF, collections).
 * Returns 0 on success, -1 with fdk__set_error() filled otherwise. */
int fdk__sfnt_parse(fdk_sfnt *t, uint8_t *data, size_t size, int face);

/* Glyph id for a code point (0 = not mapped). */
uint32_t fdk__cmap_lookup(const fdk_sfnt *t, uint32_t cp);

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
bool fdk__outline_pt(fdk_outline *o, double x, double y, bool on);
void fdk__outline_free(fdk_outline *o);

/* Load one glyph's outline (composites resolved). False on malformed
 * data (the outline is then empty and the caller draws nothing). */
bool fdk__glyf_outline(const fdk_sfnt *t, uint16_t gid, fdk_outline *o);
bool fdk__cff_outline(const fdk_sfnt *t, uint16_t gid, fdk_outline *o);
bool fdk__outline_load(const fdk_sfnt *t, uint16_t gid, fdk_outline *o);
void fdk__cff_done(fdk_sfnt *t); /* releases cff_ctx */

/* ------------------------------------------------------------ glyph engine --- */

/*
 * Vertical grid fitting ("light" autohinting). The horizontal features of
 * a script — baseline, x-height, cap height, ascender, descender — are
 * computed once per face and size from reference glyphs, then snapped to
 * whole pixels; every glyph's points inside a zone move to the snapped
 * position and the points between are shifted proportionally. Horizontal
 * strokes that are not a zone (crossbars) are snapped on their own, with
 * their width kept at least one pixel. Vertical stems are never touched:
 * they keep their exact scaled width and position, which is what lets
 * glyphs sit at fractional x positions (subpixel positioning).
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
} fdk_zones;

void fdk__zones_init(fdk_zones *zf, const fdk_sfnt *sf, double scale);

/*
 * A rendered glyph: 8-bit area coverage per pixel (0..255), the bitmap
 * box relative to the pen (xoff) and the baseline (yoff, the top edge).
 */
typedef struct {
    uint8_t *bitmap; /* w*h bytes, malloc'd; NULL for an empty glyph */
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

#endif /* FDK_FONT_H */
