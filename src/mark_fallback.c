/* mark_fallback.c — the fallback mark positioner: where a font has no
 * GPOS, the marks are placed by their ink over their base, as HarfBuzz
 * does: a mark goes to the side of the base its combining class names
 * (below, above, one of the corners, centred or at an edge, a gap of a
 * sixteenth of the em away), stacked in the order of their classes (two
 * marks of the same class share a slot, the next one stacks onto what
 * the previous ones built up), and its advance is zeroed. The base is
 * the first non-mark of each cluster (a base, then its marks); a
 * ligature shares its width between its components for the marks that
 * followed one of them. A spacing mark keeps its advance. A
 * right-to-left run measures from the base's origin rightwards (the
 * marks of a left-to-right one are drawn back over the base).
 */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"

#include <math.h>
#include <string.h>

typedef struct {
    /* as HarfBuzz's extents, in 26.6 px: x_bearing is the left edge,
     * y_bearing the top (y up), width and height the spans — the height
     * of a box from its top down to its bottom edge, negative */
    int32_t x_bearing, y_bearing, width, height;
} ext;

/* a glyph's control box in 26.6 px; false when the glyph has none (the
 * font lacks it) */
static bool glyph_extents(const fdk_sfnt *sf, uint16_t gid, float mult, otl_extents_fn extents,
                          void *user, ext *e)
{
    int32_t box[4] = { 0, 0, 0, 0 };
    if (gid >= sf->num_glyphs || !extents || !extents(sf, gid, box, user))
        return false;
    /* scaled as HarfBuzz scales its extents: the edges outward, so that
     * the box never loses ink to the rounding */
    e->x_bearing = (int32_t)floorf(box[0] * mult);
    e->y_bearing = (int32_t)floorf(box[3] * mult);
    e->width = (int32_t)ceilf(box[2] * mult) - e->x_bearing;
    e->height = (int32_t)ceilf(box[1] * mult) - e->y_bearing;
    return true;
}

/* the mark at i over `base` (the extents the marks before it built up,
 * which this one extends); `cls` is its combining class */
static void position_mark(fdk_shaped_glyph *g, size_t i, ext *base, int cls, int y_gap, int ltr,
                          const ext *mark)
{
    int32_t x_offset = 0, y_offset = 0;
    /* x: centred, or at the left or the right edge of the base */
    switch (cls) {
    case 233: /* double below */
    case 234: /* double above */
        if (ltr)
            x_offset += base->x_bearing + base->width - mark->width / 2 - mark->x_bearing;
        else
            x_offset += base->x_bearing - mark->width / 2 - mark->x_bearing;
        break;
    case 200: /* attached below left */
    case 218: /* below left */
    case 228: /* above left */
        x_offset += base->x_bearing - mark->x_bearing;
        break;
    case 216: /* attached above right */
    case 222: /* below right */
    case 232: /* above right */
        x_offset += base->x_bearing + base->width - mark->width - mark->x_bearing;
        break;
    case 202: /* attached below */
    case 214: /* attached above */
    case 220: /* below */
    case 230: /* above */
    default:
        x_offset += base->x_bearing + (base->width - mark->width) / 2 - mark->x_bearing;
        break;
    }
    g[i].x_offset = x_offset;
    g[i].y_offset = 0;
    /* y: under or over the base, a gap away, never the other way round;
     * the base grows by the mark for the next one */
    switch (cls) {
    case 233: case 218: case 220: case 222: /* below, a gap under the base */
        base->height -= y_gap;
        /* fall through */
    case 200: case 202: {
        int32_t bottom = base->y_bearing + base->height;
        y_offset = bottom - mark->y_bearing;
        if ((y_gap > 0) == (y_offset > 0)) { /* never shift a below mark up */
            base->height -= y_offset;
            y_offset = 0;
        }
        base->height += mark->height;
        break;
    }
    case 234: case 228: case 230: case 232: /* above, a gap over the base */
        base->y_bearing += y_gap;
        base->height -= y_gap;
        /* fall through */
    case 214: case 216: {
        int32_t top = base->y_bearing;
        y_offset = top - (mark->y_bearing + mark->height);
        if ((y_gap > 0) != (y_offset > 0)) { /* do not shift an above mark
                                                down too far */
            int32_t correction = -y_offset / 2;
            base->y_bearing += correction;
            base->height -= correction;
            y_offset += correction;
        }
        base->y_bearing -= mark->height;
        base->height += mark->height;
        break;
    }
    default:
        break;
    }
    g[i].y_offset = y_offset;
}

/* the marks after the base glyph at `base`, up to `end` */
static void position_around_base(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t base, size_t end,
                                 const uint32_t *cps, const uint32_t *lig, const int *adv,
                                 otl_scale k, otl_extents_fn extents, void *user, bool rtl, bool *moved)
{
    ext base_extents;
    if (!glyph_extents(sf, g[base].gid, k.multf, extents, user, &base_extents)) {
        /* no extents (a bitmap-only font's missing glyph): the marks lose
         * their advance and keep their ink where it is (right-to-left
         * runs only lose it, as HarfBuzz adjusts no offsets there) */
        for (size_t i = base + 1; i < end; i++) {
            if (fdk__mark_category(cps[i]) != 1)
                continue;
            if (!rtl)
                g[i].x_offset -= g[i].x_advance;
            g[i].x_advance = 0;
        }
        return;
    }
    base_extents.y_bearing += g[base].y_offset;
    /* the base's advance places the marks better than its ink does (it
     * also works for a glyph without ink) */
    base_extents.x_bearing = 0;
    base_extents.width = adv ? adv[base] : g[base].x_advance;
    /* the components of a ligature share its width */
    int n_comp = lig ? otl_lig_ncomps(lig[base]) : 1;
    uint32_t base_id = lig ? lig[base] >> 16 : 0;
    /* the shift the marks after a spacing mark accumulate (left to
     * right: back over the base's advance, then over that mark's; a
     * right-to-left run starts at the base's origin and adds them) */
    int x_offset = rtl ? 0 : -g[base].x_advance, y_offset = 0;
    ext component = base_extents;
    int last_component = -1, last_class = 255;
    ext cluster = base_extents;
    int y_gap = k.scale26 / 16; /* a sixteenth of the em, 26.6 px */
    for (size_t i = base + 1; i < end; i++) {
        int gc = fdk__mark_category(cps[i]);
        int order = gc ? fdk__mark_order(cps[i]) : 0;
        if (gc == 1)
            order = fdk__mark_side(cps[i], order);
        if (!order) {
            /* a spacing mark keeps its place; the marks after it
             * account for its advance */
            x_offset += rtl ? g[i].x_advance : -g[i].x_advance;
            continue;
        }
        if (n_comp > 1) {
            int comp = (lig[i] >> 16) == base_id && otl_lig_comp(lig[i]) ? otl_lig_comp(lig[i]) - 1
                                                                         : n_comp - 1;
            if (comp >= n_comp)
                comp = n_comp - 1;
            if (comp != last_component) {
                last_component = comp;
                last_class = 255;
                component = base_extents;
                component.x_bearing += (rtl ? n_comp - 1 - comp : comp) * component.width / n_comp;
                component.width /= n_comp;
            }
        }
        if (order != last_class) {
            last_class = order;
            cluster = component;
        }
        ext mark;
        if (glyph_extents(sf, g[i].gid, k.multf, extents, user, &mark)) {
            position_mark(g, i, &cluster, order, y_gap, !rtl, &mark);
            *moved = true;
        } else {
            g[i].x_offset = 0;
            g[i].y_offset = 0;
        }
        g[i].x_offset += x_offset;
        g[i].y_offset += y_offset;
        g[i].x_advance = 0;
    }
}

static void position_cluster(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t start, size_t end,
                             const uint32_t *cps, const uint32_t *lig, const int *adv, otl_scale k,
                             otl_extents_fn extents, void *user, bool rtl, bool *moved)
{
    if (end - start < 2)
        return;
    for (size_t i = start; i < end; i++) {
        if (fdk__mark_category(cps[i]))
            continue; /* a mark belongs to the base before it */
        size_t j;
        for (j = i + 1; j < end; j++)
            if (!fdk__mark_category(cps[j]))
                break;
        position_around_base(sf, g, i, j, cps, lig, adv, k, extents, user, rtl, moved);
        i = j - 1;
    }
}

bool fdk__mark_fallback(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, const uint32_t *cps,
                        const uint32_t *lig, const int *adv, otl_scale k, otl_extents_fn extents,
                        void *user, bool rtl)
{
    bool moved = false;
    size_t start = 0;
    for (size_t i = 1; i < n; i++) {
        if (fdk__mark_category(cps[i]))
            continue;
        position_cluster(sf, g, start, i, cps, lig, adv, k, extents, user, rtl, &moved);
        start = i;
    }
    position_cluster(sf, g, start, n, cps, lig, adv, k, extents, user, rtl, &moved);
    return moved;
}
