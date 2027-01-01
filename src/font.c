/*
 * FDK — fonts and text, built in: no FreeType, no fontconfig.
 *
 * sfnt parsing (TrueType, OpenType/CFF and collections), cmap, metrics,
 * kerning (kern format 0; GSUB and GPOS through otlayout.c), UTF-8 layout
 * and a self-reliant system font discovery that walks the standard font
 * directories and the FDK_FONT_PATH override. The glyph engine itself is
 * glyph.c (outlines, grid fitting of stems and horizontal features, exact
 * area-coverage rasterization) and cff.c (Type 2 charstrings). FDK never
 * bundles fonts — it uses whatever the system already installed.
 *
 * Layout runs in 26.6 fixed point: advances accumulate exactly and every
 * glyph is rasterized at its quarter-pixel phase, so a string is as wide
 * at the end of a line as at its start and the pen after a word equals
 * fdk_text_width_266 of it. Coverage goes through a gamma/contrast table
 * (the model Skia uses) before it is blended, so antialiased text keeps
 * its intended weight on light and dark backgrounds.
 */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "sbit.h"
#include "otlayout.h"

#include <limits.h>
#include <stdio.h>

#include <dirent.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <fdk/fdk_unicode.h>

static size_t utf8_put(char *out, uint32_t cp);
static bool font_maps(const fdk_font *f, uint32_t cp);
static bool var_active(const fdk_font *f);

#ifdef _WIN32
/* MinGW has no strcasestr(); the font fast path only needs a
 * case-insensitive substring test. */
static const char *fdk_strcasestr(const char *haystack, const char *needle)
{
    size_t n = strlen(needle);
    for (; *haystack; haystack++)
        if (strncasecmp(haystack, needle, n) == 0)
            return haystack;
    return NULL;
}
#define strcasestr fdk_strcasestr
#endif

/* ------------------------------------------------------------- sfnt files --- */

/* sfnt data is big-endian. */
uint32_t fdk__be_u32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

uint16_t fdk__be_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

int16_t fdk__be_i16(const uint8_t *p)
{
    return (int16_t)fdk__be_u16(p);
}

const uint8_t *fdk__find_table(fdk_sfnt *t, uint32_t tag, uint32_t *len_out)
{
    if (t->size < t->dir + 12)
        return NULL;
    uint16_t num = fdk__be_u16(t->data + t->dir + 4);
    const uint8_t *d = t->data + t->dir + 12;
    if ((size_t)num * 16 > t->size - t->dir - 12)
        return NULL;
    for (uint16_t i = 0; i < num; i++) {
        const uint8_t *e = d + (size_t)i * 16;
        if (fdk__be_u32(e) == tag) {
            uint32_t off = fdk__be_u32(e + 8);
            uint32_t len = fdk__be_u32(e + 12);
            const uint8_t *p = t->data + off;
            if (off > t->size || len > t->size - off)
                return NULL;
            if (len_out)
                *len_out = len;
            return p;
        }
    }
    return NULL;
}

int fdk__sfnt_parse(fdk_sfnt *t, uint8_t *data, size_t size, int face)
{
    memset(t, 0, sizeof(*t));
    t->data = data;
    t->size = size;
    if (size < 12)
        goto bad;

    uint32_t sfnt = fdk__be_u32(data);
    if (sfnt == 0x74746366u) { /* 'ttcf' collection */
        uint32_t faces = fdk__be_u32(data + 8);
        if (face < 0 || (uint32_t)face >= faces ||
            12 + 4 * (size_t)face + 4 > size)
            goto bad;
        uint32_t off = fdk__be_u32(data + 12 + 4 * (size_t)face);
        if (off + 12 > size)
            goto bad;
        t->dir = off; /* the face's table directory */
        sfnt = fdk__be_u32(data + off);
    }
    bool cff = sfnt == 0x4F54544Fu; /* 'OTTO': CFF outlines */
    if (!cff && sfnt != 0x00010000u && sfnt != 0x74727565u /* 'true' */)
        goto bad;

    const uint8_t *head = fdk__find_table(t, 0x68656164u, NULL); /* 'head' */
    const uint8_t *maxp = fdk__find_table(t, 0x6D617870u, NULL); /* 'maxp' */
    const uint8_t *hhea = fdk__find_table(t, 0x68686561u, NULL); /* 'hhea' */
    if (!head || !maxp || !hhea)
        goto bad;

    t->units_per_em = fdk__be_u16(head + 18);
    t->loca_long = fdk__be_i16(head + 50);
    t->num_glyphs = fdk__be_u16(maxp + 4);
    t->num_hmetrics = fdk__be_u16(hhea + 34);
    /* the vertical header: how many long metrics vmtx has (HB reads v1.0
     * and 1.1; a vmtx without a vhea has none) */
    const uint8_t *vhea = fdk__find_table(t, 0x76686561u, NULL); /* 'vhea' */
    t->vmtx = fdk__find_table(t, 0x766D7478u, &t->vmtx_len); /* 'vmtx' */
    t->vorg = fdk__find_table(t, 0x564F5247u, &t->vorg_len); /* 'VORG' */
    if (vhea && fdk__be_u32(vhea) >= 0x00010000u)
        t->num_vmetrics = fdk__be_u16(vhea + 34);
    if (t->num_vmetrics > t->num_glyphs)
        t->num_vmetrics = t->num_glyphs;
    if (t->vmtx_len / 4 < t->num_vmetrics)
        t->num_vmetrics = (uint16_t)(t->vmtx_len / 4);
    t->ascender = fdk__be_i16(hhea + 4);
    t->descender = fdk__be_i16(hhea + 6);
    t->line_gap = fdk__be_i16(hhea + 8);
    if (t->units_per_em < 16 || t->units_per_em > 16384 || t->num_glyphs == 0)
        goto bad;
    if (t->num_hmetrics == 0 || t->num_hmetrics > t->num_glyphs)
        t->num_hmetrics = t->num_glyphs;

    t->cmap = fdk__find_table(t, 0x636D6170u, &t->cmap_len); /* 'cmap' */
    t->hmtx = fdk__find_table(t, 0x686D7478u, &t->hmtx_len); /* 'hmtx' */
    t->kern = fdk__find_table(t, 0x6B65726Eu, &t->kern_len); /* 'kern' */
    if (!t->cmap || !t->hmtx)
        goto bad;
    if (t->hmtx_len < (uint32_t)t->num_hmetrics * 4)
        goto bad;
    if (cff) {
        t->cff = fdk__find_table(t, 0x43464620u, &t->cff_len); /* 'CFF ' */
        if (!t->cff)
            t->cff = fdk__find_table(t, 0x43464632u, &t->cff_len), t->cff2 = true; /* 'CFF2' */
        if (!t->cff || t->cff_len < 4)
            goto bad;
        t->is_cff = true;
    } else {
        t->glyf = fdk__find_table(t, 0x676C7966u, &t->glyf_len); /* 'glyf' */
        t->loca = fdk__find_table(t, 0x6C6F6361u, &t->loca_len); /* 'loca' */
        t->cblc = fdk__find_table(t,0x43424c43u,&t->cblc_len);
        t->cbdt = fdk__find_table(t,0x43424454u,&t->cbdt_len);
        t->eblc = fdk__find_table(t,0x45424c43u,&t->eblc_len);
        t->ebdt = fdk__find_table(t,0x45424454u,&t->ebdt_len);
        t->ebsc = fdk__find_table(t,0x45425343u,&t->ebsc_len);
        if (!t->glyf || !t->loca) {
            /* a bitmap-only font: colour (CBLC/CBDT) or grey (EBLC/EBDT) */
            if (t->cblc && t->cbdt && t->cblc_len >= 8 && t->cbdt_len >= 4)
                return 0;
            if (t->eblc && t->ebdt && t->eblc_len >= 8 && t->ebdt_len >= 4)
                return 0;
            goto bad;
        }
        if (t->loca_len <
            (uint32_t)(t->num_glyphs + 1) * (t->loca_long ? 4 : 2))
            goto bad;
    }
    return 0;

bad:
    fdk__set_error("font: not a usable TrueType or OpenType file");
    return -1;
}

/* ---------------------------------------------------------------- cmap ----- */

static uint32_t fmt4_lookup(const uint8_t *sub, uint32_t len, uint32_t cp);
static uint32_t fmt12_lookup(const uint8_t *sub, uint32_t len, uint32_t cp);

uint32_t fdk__cmap_lookup(const fdk_sfnt *t, uint32_t cp)
{
    const uint8_t *cm = t->cmap;
    if (!cm || t->cmap_len < 4)
        return 0;
    uint16_t n = fdk__be_u16(cm + 2);
    if ((size_t)n * 8 + 4 > t->cmap_len)
        return 0;
    const uint8_t *bmp = NULL, *full = NULL, *any = NULL;
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t *rec = cm + 4 + (size_t)i * 8;
        uint16_t plat = fdk__be_u16(rec), enc = fdk__be_u16(rec + 2);
        uint32_t off = fdk__be_u32(rec + 4);
        if (off + 2 > t->cmap_len)
            continue;
        const uint8_t *sub = cm + off;
        uint16_t fmt = fdk__be_u16(sub);
        bool is_full = (plat == 3 && enc == 10) ||
                       (plat == 0 && (enc == 4 || enc == 5 || enc == 6));
        bool is_bmp = (plat == 3 && (enc == 1 || enc == 0)) ||
                      (plat == 0 && (enc == 3 || enc == 1 || enc == 0));
        if (is_full && (fmt == 12 || fmt == 13) && !full)
            full = sub;
        else if (is_bmp && fmt == 4 && !bmp)
            bmp = sub;
        else if (!any && fmt <= 13)
            any = sub;
    }
    if (full)
        return fmt12_lookup(full, t->cmap_len - (uint32_t)(full - cm), cp);
    if (bmp)
        return fmt4_lookup(bmp, t->cmap_len - (uint32_t)(bmp - cm), cp);
    /* fonts with only a legacy (Mac or symbol) subtable */
    if (any) {
        uint32_t alen = t->cmap_len - (uint32_t)(any - cm);
        uint16_t fmt = fdk__be_u16(any);
        if (fmt == 4)
            return fmt4_lookup(any, alen, cp);
        if (fmt == 12 || fmt == 13)
            return fmt12_lookup(any, alen, cp);
        if (fmt == 6 && alen >= 10 && cp <= 0xFFFF) {
            uint16_t first = fdk__be_u16(any + 6), count = fdk__be_u16(any + 8);
            if (cp < first || cp - first >= count ||
                10 + (size_t)(cp - first) * 2 + 2 > alen)
                return 0;
            return fdk__be_u16(any + 10 + (size_t)(cp - first) * 2);
        }
        if (fmt == 0 && alen >= 262 && cp < 256)
            return any[6 + cp];
    }
    return 0;
}

/* format 4: segmented maps for the BMP */
static uint32_t fmt4_lookup(const uint8_t *sub, uint32_t len, uint32_t cp)
{
    if (len < 14 || cp > 0xFFFF)
        return 0;
    uint16_t seg_count = fdk__be_u16(sub + 6) / 2;
    if (seg_count == 0 || 14 + (size_t)seg_count * 8 > len)
        return 0;
    const uint8_t *end_code = sub + 14;
    const uint8_t *start_code = end_code + (size_t)seg_count * 2 + 2;
    const uint8_t *id_delta = start_code + (size_t)seg_count * 2;
    const uint8_t *id_range = id_delta + (size_t)seg_count * 2;
    for (uint16_t i = 0; i < seg_count; i++) {
        uint16_t end = fdk__be_u16(end_code + (size_t)i * 2);
        if (cp > end)
            continue;
        uint16_t start = fdk__be_u16(start_code + (size_t)i * 2);
        if (cp < start)
            return 0; /* sorted segments: not present */
        uint16_t delta = fdk__be_u16(id_delta + (size_t)i * 2);
        uint16_t range = fdk__be_u16(id_range + (size_t)i * 2);
        if (range == 0)
            return (uint16_t)(cp + delta);
        const uint8_t *p = id_range + (size_t)i * 2 + range + (cp - start) * 2;
        if (p + 2 > sub + len)
            return 0;
        uint16_t gid = fdk__be_u16(p);
        if (gid == 0)
            return 0;
        return (uint16_t)(gid + delta);
    }
    return 0;
}

/* formats 12 and 13: segmented coverage for full Unicode (13 maps every
 * code point of a group to one glyph) */
static uint32_t fmt12_lookup(const uint8_t *sub, uint32_t len, uint32_t cp)
{
    if (len < 16)
        return 0;
    uint32_t groups = fdk__be_u32(sub + 12);
    if (16 + (size_t)groups * 12 > len)
        return 0;
    uint32_t lo = 0, hi = groups;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const uint8_t *g = sub + 16 + (size_t)mid * 12;
        uint32_t start = fdk__be_u32(g), end = fdk__be_u32(g + 4);
        if (cp < start)
            hi = mid;
        else if (cp > end)
            lo = mid + 1;
        else
            return fdk__be_u32(g + 8) +
                   (fdk__be_u16(sub) == 13 ? 0 : cp - start);
    }
    return 0;
}

/* ------------------------------------------------------ subpixel render --- */

/*
 * The subpixel mode text is rendered in (fdk.h: grayscale, or LCD for an
 * rgb or bgr panel). Set by the app, else by FDK_TEXT_RGBA, else what
 * the platform reports for the output; resolved on first use. Glyph
 * caches are built for one mode at a time (a cache entry's key holds
 * it): a change moves the epoch and every font empties its cache at its
 * next glyph.
 */
static unsigned text_epoch = 1;
static fdk_subpixel text_rgba = FDK_SUBPIXEL_NONE;
static bool text_rgba_read;

int fdk__parse_rgba(const char *s)
{
    if (!s)
        return -1;
    if (strcasecmp(s, "rgb") == 0)
        return FDK_SUBPIXEL_RGB;
    if (strcasecmp(s, "bgr") == 0)
        return FDK_SUBPIXEL_BGR;
    if (strcasecmp(s, "none") == 0 || strcasecmp(s, "unknown") == 0 ||
        strcasecmp(s, "verticalrgb") == 0 || strcasecmp(s, "verticalbgr") == 0)
        return FDK_SUBPIXEL_NONE;
    return -1;
}

/* the mode in force: set by the app or the environment, else what the
 * platform reports for the output, else grayscale; resolved once */
static fdk_subpixel text_subpixel(void)
{
    if (!text_rgba_read) {
        text_rgba_read = true;
        fdk_subpixel mode = FDK_SUBPIXEL_NONE;
        if (fdk__backend && fdk__backend->subpixel)
            mode = fdk__backend->subpixel();
        int env = fdk__parse_rgba(getenv("FDK_TEXT_RGBA"));
        text_rgba = env >= 0 ? (fdk_subpixel)env : mode;
    }
    return text_rgba;
}

/* ---------------------------------------------------------- font object --- */

#define FDK_FONT_CACHE 4096 /* glyph slots, a power of two */
#define FDK_SBIT_CACHE 64 /* decoded embedded bitmaps kept per font */
#define FDK_HINT_MAX_PX 36.0 /* grid fitting is for text sizes */

typedef struct {
    uint32_t key; /* gid << 3 | subpixel mode << 2 | phase */
    bool valid;
    bool lcd; /* three coverages per pixel (r, g, b), not one */
    uint8_t *bitmap;
    int w, h, xoff, yoff;
} fdk_cached_glyph;

/* colour bitmaps kept decoded per font */
#define FDK_COLOR_CACHE 64

struct fdk_font {
    uint8_t *data;
    char family[96];
    char style[32];
    char path[512];
    int face;
    fdk_sfnt sf;
    double px;    /* px per em */
    double scale; /* px per font unit */
    int asc, desc, lineh;
    int asc266, desc266, lineh266;
    int *adv; /* 26.6 advance per glyph id */
    fdk_zones zones;
    bool grid_fit;
    unsigned epoch; /* the subpixel mode the cache was built under */
    fdk_cached_glyph *cache;
    uint32_t feat_tag[16]; /* OpenType features asked for */
    uint32_t feat_val[16];
    int n_feat;
    fdk_font *fallback[FDK_FALLBACK_MAX]; /* borrowed, tried in order */
    int n_fallback;
    bool system_fallback; /* the system's fonts after the list */
    char language[16]; /* BCP 47 language tag as given ("" = the default) */
    uint32_t lang_tag; /* its OpenType language system tag, 0 = default */
    fdk_var *var; /* the axes of a variable font, NULL for a static one */
    /* decoded colour bitmaps (CBDT glyphs decode a PNG each; a few stay
     * decoded, replaced in turn) */
    struct {
        uint32_t gid[FDK_COLOR_CACHE];
        uint8_t ppem[FDK_COLOR_CACHE]; /* the strike the image came from */
        fdk_image img[FDK_COLOR_CACHE];
    } *ccache;
    int ccache_next;
    /* embedded bitmap strikes (EBLC/EBDT): the strike the font's size
     * selects (-1 when none does; a variable font away from its default
     * coordinates draws its outlines), whether the strikes are used at
     * all, and the decoded bitmaps kept for a run of text */
    fdk_sbit_strike strike;
    int sbit;
    bool sbit_on;
    struct {
        uint32_t gid[FDK_SBIT_CACHE]; /* glyph id + 1; 0 = an empty slot */
        uint8_t *cov[FDK_SBIT_CACHE]; /* the coverage, NULL when the glyph
                                         * has no bitmap (looked up again
                                         * only after the slot is reused) */
        int w[FDK_SBIT_CACHE], h[FDK_SBIT_CACHE];
        int bx[FDK_SBIT_CACHE], by[FDK_SBIT_CACHE];
    } *scache;
    int scache_next;
};

#define FDK_FONT_MAX_FEATURES ((int)(sizeof ((fdk_font *)0)->feat_tag / sizeof(uint32_t)))

/* the shaper in use (fdk_set_shaper) and the one that shaped last */
static int g_shaper = FDK_SHAPER_AUTO;
static fdk_shaper g_last_shaper = FDK_SHAPER_BUILTIN;

int fdk_set_shaper(fdk_shaper shaper)
{
    if (shaper < FDK_SHAPER_AUTO || shaper > FDK_SHAPER_HARFBUZZ)
        return -1;
    g_shaper = (int)shaper;
    return 0;
}

fdk_shaper fdk_get_shaper(void)
{
    return (fdk_shaper)g_shaper;
}

fdk_shaper fdk_shaper_last(void)
{
    return g_last_shaper;
}

bool fdk_font_set_feature(fdk_font *font, uint32_t tag, uint32_t value)
{
    if (!font || !tag)
        return false;
    for (int i = 0; i < font->n_feat; i++) {
        if (font->feat_tag[i] == tag) {
            font->feat_val[i] = value;
            return true;
        }
    }
    if (font->n_feat >= FDK_FONT_MAX_FEATURES)
        return false;
    font->feat_tag[font->n_feat] = tag;
    font->feat_val[font->n_feat] = value;
    font->n_feat++;
    return true;
}

int fdk_font_features(const fdk_font *font, uint32_t script, uint32_t *tags, int cap)
{
    if (!font || cap < 0 || (cap && !tags))
        return -1;
    return fdk__otl_features(&font->sf, script, tags, cap);
}

static uint32_t utf8_next(const char **p, const char *end);

/* the script of a run, from its letters (an ISO 15924 code packed
 * big-endian, as the layout engine maps it to the font's script tags):
 * the first character that belongs to a script decides, as HarfBuzz
 * guesses it (the Common and Inherited characters belong to none) */
#define ISO(a, b, c, d) FDK_OT_TAG(a, b, c, d)
#include "script_ranges.inc"

static uint32_t script_of_text(const char *utf8, int len)
{
    const char *p = utf8, *end = utf8 + len;
    while (p < end) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0)
            break;
        /* the ranges are by code point */
        size_t lo = 0, hi = sizeof script_ranges / sizeof script_ranges[0];
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (cp < script_ranges[mid].first)
                hi = mid;
            else if (cp > script_ranges[mid].last)
                lo = mid + 1;
            else
                return script_ranges[mid].iso;
        }
    }
    return ISO('L', 'a', 't', 'n');
}

static void font_clear_cache(fdk_font *f)
{
    for (int i = 0; i < FDK_FONT_CACHE; i++) {
        free(f->cache[i].bitmap);
        f->cache[i].bitmap = NULL;
        f->cache[i].valid = false;
    }
}

static int advance_266(const fdk_font *f, uint32_t gid)
{
    if (gid >= f->sf.num_glyphs)
        gid = 0;
    return f->adv[gid];
}

/* the glyph of a font at a quarter-pixel phase (0..3), rendered for the
 * subpixel mode in force, from the cache */
static const fdk_cached_glyph *font_glyph(fdk_font *f, uint32_t gid, int phase,
                                          fdk_subpixel sp)
{
    if (gid >= f->sf.num_glyphs)
        gid = 0; /* .notdef */
    if (f->epoch != text_epoch) { /* the mode changed: all stale */
        font_clear_cache(f);
        f->epoch = text_epoch;
    }
    uint32_t key = gid << 3 | (uint32_t)sp << 2 | (uint32_t)phase;
    fdk_cached_glyph *slot = &f->cache[key & (FDK_FONT_CACHE - 1)];
    if (slot->valid && slot->key == key)
        return slot;
    free(slot->bitmap);
    memset(slot, 0, sizeof(*slot));
    slot->key = key;
    slot->valid = true;
    fdk_outline o;
    memset(&o, 0, sizeof(o));
    if (fdk__outline_load(&f->sf, (uint16_t)gid, &o)) {
        fdk_glyph_bit gb;
        /* the hinting zones are the default instance's: a varied outline
         * is rendered unhinted */
        bool hint = f->grid_fit && f->px <= FDK_HINT_MAX_PX && !var_active(f);
        if (sp == FDK_SUBPIXEL_NONE)
            fdk__glyph_render(&o, hint ? &f->zones : NULL, f->scale,
                              phase * 0.25, &gb);
        else
            fdk__glyph_render_lcd(&o, hint ? &f->zones : NULL, f->scale,
                                  phase * 0.25, (int)sp, &gb);
        slot->lcd = sp != FDK_SUBPIXEL_NONE;
        slot->bitmap = gb.bitmap;
        slot->w = gb.w;
        slot->h = gb.h;
        slot->xoff = gb.xoff;
        slot->yoff = gb.yoff;
    }
    fdk__outline_free(&o);
    return slot;
}

/* kerning: legacy 'kern' format 0 subtable (GPOS arrives with shaping);
 * 26.6 pixels */
static int font_kern(const fdk_font *f, uint32_t left, uint32_t right)
{
    const fdk_sfnt *t = &f->sf;
    if (!t->kern || t->kern_len < 6)
        return 0;
    uint16_t ntables = fdk__be_u16(t->kern + 2);
    const uint8_t *kt = t->kern + 4;
    for (uint16_t i = 0; i < ntables; i++) {
        if ((size_t)(kt - t->kern) + 6 > t->kern_len)
            return 0;
        uint16_t length = fdk__be_u16(kt + 2);
        uint16_t coverage = fdk__be_u16(kt + 4);
        uint8_t format = (uint8_t)(coverage >> 8);
        if (format != 0) { /* only format 0 */
            kt += length ? length : 6;
            continue;
        }
        uint16_t npairs = fdk__be_u16(kt + 6);
        const uint8_t *pairs = kt + 14;
        if ((size_t)(kt - t->kern) + 14 + (size_t)npairs * 6 > t->kern_len)
            return 0;
        uint32_t key = left << 16 | right;
        uint32_t lo = 0, hi = npairs;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            const uint8_t *p = pairs + (size_t)mid * 6;
            uint32_t k = (uint32_t)fdk__be_u16(p) << 16 | fdk__be_u16(p + 2);
            if (k < key)
                lo = mid + 1;
            else if (k > key)
                hi = mid;
            else {
                /* scaled as HarfBuzz scales it: through its truncated
                 * fixed-point multiplier, rounded half up */
                int64_t mult =
                    otl_scale_at((int)(f->px * 64.0 + 0.5), f->sf.units_per_em).mult;
                return otl_em_scale(fdk__be_i16(p + 4), mult);
            }
        }
        kt += length;
    }
    return 0;
}

/* ------------------------------------------------------ coverage tables --- */

/*
 * Antialiasing blends coverage linearly, but a display's light output is
 * not linear in the pixel value: a half-covered pixel of black text on
 * white comes out at 22% light, not 50%, and white text on black at 22%
 * instead of 50% the other way round — light-on-dark text looks thin and
 * dark-on-light text looks smeared. Before blending, every coverage value
 * goes through a table built for the text color's luminance (the model
 * Skia uses): the coverage is contrast-boosted, blended with the text in
 * linear light, converted back to the display curve and undone to the
 * alpha that reproduces that value in the canvas's plain source-over
 * blend. gamma is the display's transfer exponent (2.2 ≈ sRGB), contrast
 * in 0..1 darkens the mid tones of dark text. The default is the
 * identity table (gamma 1, contrast 0): plain coverage, which is how
 * FreeType — and through it GTK and Qt — blend text; it is the darker,
 * sharper of the two looks on a 1x display. Skia's is gamma 2.2 with
 * contrast 0.5.
 */
#define LUT_BUCKETS 32

typedef struct {
    int key; /* text luminance + 1; 0 = empty. Off by one so that the
              * zero-initialized static table is empty, and black text
              * (luminance 0) builds its table instead of finding a
              * never-built one */
    uint8_t t[256];
} text_lut;

static text_lut luts[LUT_BUCKETS];
static double text_gamma = 1.0;
static double text_contrast = 0.0;
static bool text_env_read;

static void luts_reset(void)
{
    for (int i = 0; i < LUT_BUCKETS; i++)
        luts[i].key = 0;
}

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* FDK_TEXT_GAMMA / FDK_TEXT_CONTRAST override the defaults once */
static void text_env(void)
{
    if (text_env_read)
        return;
    text_env_read = true;
    const char *g = getenv("FDK_TEXT_GAMMA");
    if (g && *g)
        text_gamma = clampd(atof(g), 0.5, 4.0);
    const char *c = getenv("FDK_TEXT_CONTRAST");
    if (c && *c)
        text_contrast = clampd(atof(c), 0.0, 1.0);
}

static void lut_build(uint8_t *t, double src, double contrast, double gamma)
{
    double dst = 1.0 - src; /* the background is assumed to be the inverse */
    double lin_src = pow(src, gamma), lin_dst = pow(dst, gamma);
    double c = contrast * lin_dst; /* no boost for light text on dark */
    for (int i = 0; i < 256; i++) {
        double a = i / 255.0;
        double a2 = a + (1.0 - a) * c * a;
        double lin = lin_src * a2 + (1.0 - a2) * lin_dst;
        double out = lin > 0 ? pow(lin, 1.0 / gamma) : 0.0;
        double r = fabs(src - dst) < 1.0 / 256.0
                       ? a2
                       : (out - dst) / (src - dst);
        int v = (int)(r * 255.0 + 0.5);
        t[i] = v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
    }
    t[0] = 0;
    t[255] = 255;
}

static const uint8_t *text_table(fdk_color color)
{
    text_env();
    /* Rec. 601 luminance of the text color, as the display shows it */
    int lum = (54 * fdk_color_r(color) + 183 * fdk_color_g(color) +
               19 * fdk_color_b(color)) >>
              8;
    text_lut *L = &luts[lum >> 3];
    if (L->key != lum + 1) {
        lut_build(L->t, lum / 255.0, text_contrast, text_gamma);
        L->key = lum + 1;
    }
    return L->t;
}

void fdk_text_set_gamma(double gamma)
{
    text_env();
    text_gamma = clampd(gamma, 0.5, 4.0);
    luts_reset();
}

void fdk_text_set_contrast(double contrast)
{
    text_env();
    text_contrast = clampd(contrast, 0.0, 1.0);
    luts_reset();
}

double fdk_text_gamma(void)
{
    text_env();
    return text_gamma;
}

double fdk_text_contrast(void)
{
    text_env();
    return text_contrast;
}

void fdk_text_set_subpixel(fdk_subpixel mode)
{
    if (mode != FDK_SUBPIXEL_NONE && mode != FDK_SUBPIXEL_RGB &&
        mode != FDK_SUBPIXEL_BGR)
        return;
    text_rgba = mode;
    text_rgba_read = true;
    text_epoch++;
}

fdk_subpixel fdk_text_subpixel(void)
{
    return text_subpixel();
}

/* --------------------------------------------------------------- layout --- */

/* UTF-8 decode; advances *p, returns one codepoint (0 on end, '?' on
 * malformed input) */
static uint32_t utf8_next(const char **p, const char *end)
{
    if (*p >= end)
        return 0;
    const uint8_t *s = (const uint8_t *)*p;
    uint8_t c = *s++;
    if (c < 0x80) {
        *p = (const char *)s;
        return c;
    }
    int extra = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
        extra = 1;
        cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        extra = 2;
        cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        extra = 3;
        cp = c & 0x07;
    } else {
        (*p)++;
        return '?';
    }
    if ((size_t)(end - *p) < (size_t)extra + 1) {
        *p = end;
        return '?';
    }
    for (int i = 0; i < extra; i++) {
        uint8_t cc = *s++;
        if ((cc & 0xC0) != 0x80) {
            *p = (const char *)s;
            return '?';
        }
        cp = cp << 6 | (cc & 0x3F);
    }
    *p = (const char *)s;
    return cp;
}

/* CBLC (the index) and CBDT (the PNG data) of a colour glyph: the
 * strike whose pixel size is nearest the font's, the index subtable
 * that covers the glyph (formats 1 to 5; 7 reads like 1) and its image
 * data — format 17 (small metrics then a length-prefixed PNG), 18 (the
 * PNG alone, the metrics in the index subtable) and 19 (big metrics
 * then the PNG). Offsets are relative to the table, the strike's index
 * array, the index subtable's image data base, and the image record. */
typedef struct {
    const uint8_t *png;
    uint32_t len;
    int w, h, bx, by, adv, ppem;
} cbmp;

static bool cblc_glyph(const fdk_sfnt *sf, uint32_t gid, int px, cbmp *out)
{
    const uint8_t *loc = sf->cblc;
    if (!loc || !sf->cbdt || sf->cblc_len < 8)
        return false;
    uint32_t count = fdk__be_u32(loc + 4);
    if (count > (sf->cblc_len - 8) / 48)
        return false;
    /* the strike nearest the font's pixel size (the larger one on a tie) */
    int best = -1;
    long best_dist = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *strike = loc + 8 + i * 48;
        if (gid < fdk__be_u16(strike + 40) || gid > fdk__be_u16(strike + 42) || !strike[45])
            continue;
        long dist = (long)strike[45] - px;
        if (dist < 0)
            dist = -dist;
        if (best < 0 || dist < best_dist ||
            (dist == best_dist && strike[45] > loc[8 + (uint32_t)best * 48 + 45]))
            best = (int)i, best_dist = dist;
    }
    if (best < 0)
        return false;
    const uint8_t *strike = loc + 8 + (uint32_t)best * 48;
    out->ppem = strike[45];
    /* the index subtables (formats 1 to 5, sbit.c) in turn until one
     * gives a colour image */
    uint32_t iter = 0;
    fdk_sbit_image im;
    while (fdk__sbit_index(loc, sf->cblc_len, sf->cbdt, sf->cbdt_len, strike, gid, &iter, &im)) {
        uint32_t base = im.base, start = im.start, len = im.len;
        uint32_t w = (uint32_t)im.w, h = (uint32_t)im.h;
        int bx = im.bx, by = im.by, adv = im.adv;
        bool metrics = im.metrics;
        const uint8_t *record = sf->cbdt + base + start;
        const uint8_t *png = NULL;
        uint32_t png_len = 0, head = 0;
        if (im.image_format == 17) {
            /* small metrics, then the PNG's length */
            if (len < 9)
                return false;
            h = record[0], w = record[1];
            bx = (int8_t)record[2], by = (int8_t)record[3], adv = record[4];
            png_len = fdk__be_u32(record + 5);
            head = 9;
            png = record + 9;
        } else if (im.image_format == 18) {
            /* the PNG alone: the index subtable carries the metrics */
            if (len < 4 || !metrics)
                return false;
            png_len = fdk__be_u32(record);
            head = 4;
            png = record + 4;
        } else if (im.image_format == 19) {
            /* big metrics, then the PNG's length */
            if (len < 12)
                return false;
            h = record[0], w = record[1];
            bx = (int8_t)record[2], by = (int8_t)record[3], adv = record[4];
            png_len = fdk__be_u32(record + 8);
            head = 12;
            png = record + 12;
        } else {
            continue; /* a bitmapped format, not a colour one */
        }
        if (png_len > len - head || png_len < 24 ||
            fdk__be_u32(png + 16) != (uint32_t)w || fdk__be_u32(png + 20) != (uint32_t)h)
            return false;
        out->png = png;
        out->len = png_len;
        out->w = w, out->h = h, out->bx = bx, out->by = by, out->adv = adv;
        return true;
    }
    return false;
}

static bool color_glyph(fdk_canvas *cv, fdk_font *f, uint32_t gid, double x, double y)
{
    cbmp bm;
    if (!cblc_glyph(&f->sf, gid, (int)(f->px + 0.5), &bm))
        return false;
    /* decoded once and kept: a run of text repeats a glyph many
     * times, and each decode is a PNG */
    fdk_image *img = NULL;
    if (!f->ccache)
        f->ccache = calloc(1, sizeof(*f->ccache));
    if (f->ccache) {
        for (int k = 0; k < FDK_COLOR_CACHE; k++)
            if (f->ccache->gid[k] == gid + 1 && f->ccache->ppem[k] == bm.ppem) {
                img = &f->ccache->img[k];
                break;
            }
        if (!img) {
            int k = f->ccache_next++ % FDK_COLOR_CACHE;
            fdk_image_free(&f->ccache->img[k]);
            if (fdk__png_decode(bm.png, bm.len, &f->ccache->img[k])) {
                f->ccache->gid[k] = gid + 1;
                f->ccache->ppem[k] = bm.ppem;
                img = &f->ccache->img[k];
            } else {
                f->ccache->gid[k] = 0;
            }
        }
    }
    double s = f->px / bm.ppem;
    if (!img) {
        /* no cache (out of memory): decode for this draw alone */
        fdk_image tmp = {0};
        if (!fdk__png_decode(bm.png, bm.len, &tmp))
            return false;
        fdk_canvas_draw_image_at(cv, &tmp, x + s * bm.bx, y - s * bm.by, s * tmp.w, s * tmp.h);
        fdk_image_free(&tmp);
        return true;
    }
    fdk_canvas_draw_image_at(cv, img, x + s * bm.bx, y - s * bm.by, s * img->w, s * img->h);
    return true;
}

/* An embedded bitmap of the font's selected strike, decoded once and
 * kept: NULL when the glyph has none (its outline draws). */
static const fdk_sbit_metrics *sbit_glyph(fdk_font *f, uint32_t gid, uint8_t **cov,
                                           fdk_sbit_metrics *m)
{
    if (gid >= f->sf.num_glyphs)
        gid = 0;
    if (!f->scache)
        f->scache = calloc(1, sizeof(*f->scache));
    if (!f->scache) {
        /* no cache (out of memory): decode for this draw alone */
        static fdk_sbit_metrics alone;
        if (!fdk__sbit_decode(&f->sf, &f->strike, gid, cov, &alone))
            return NULL;
        *m = alone;
        return alone.w > 0 && alone.h > 0 && !*cov ? NULL : m;
    }
    for (int k = 0; k < FDK_SBIT_CACHE; k++)
        if (f->scache->gid[k] == gid + 1) {
            /* a NULL coverage with a slot in use is an empty bitmap: a
             * glyph that draws nothing and has the bitmap's advance */
            if (!f->scache->gid[k])
                return NULL;
            *cov = f->scache->cov[k];
            m->w = f->scache->w[k], m->h = f->scache->h[k];
            m->bx = f->scache->bx[k], m->by = f->scache->by[k];
            return m->w > 0 && m->h > 0 && !*cov ? NULL : m;
        }
    int k = f->scache_next++ % FDK_SBIT_CACHE;
    free(f->scache->cov[k]);
    fdk_sbit_metrics got = { 0 };
    uint8_t *bits = NULL;
    bool ok = fdk__sbit_decode(&f->sf, &f->strike, gid, &bits, &got);
    f->scache->gid[k] = ok ? gid + 1 : 0;
    f->scache->cov[k] = ok ? bits : NULL;
    f->scache->w[k] = got.w, f->scache->h[k] = got.h;
    f->scache->bx[k] = got.bx, f->scache->by[k] = got.by;
    if (!ok || (got.w > 0 && got.h > 0 && !bits))
        return NULL;
    *cov = bits;
    *m = got;
    return m;
}

/* Draw a glyph's embedded bitmap at pen position gx266 (26.6 px) on the
 * baseline y. At the strike's own size the coverage blends in the text
 * colour at whole pixels, rounded to the nearest; at another size (a
 * bitmap-only font between its strikes, a strike EBSC scales) the
 * bitmap scales as an image. The canvas's transform applies. False when
 * the glyph has no bitmap. */
static bool draw_sbit(fdk_canvas *cv, fdk_font *f, int gx266, int y, uint32_t gid,
                      fdk_color color)
{
    uint8_t *cov;
    fdk_sbit_metrics m;
    if (!sbit_glyph(f, gid, &cov, &m))
        return false;
    if (!cov)
        return true; /* an empty bitmap */
    double sx = f->px / f->strike.ppem_x * f->strike.scale_x;
    double sy = f->px / f->strike.ppem_y * f->strike.scale_y;
    /* the position in device space (the canvas's transform is a
     * translation) for the crisp bitmap; a general transform maps the
     * scaled one from the user position, and a font with outlines
     * draws its outline through it instead */
    int dx266 = gx266, dy = y;
    if (!fdk__ctm_identity(cv)) {
        int tx, ty;
        if (fdk__ctm_int_translation(cv, &tx, &ty))
            dx266 += tx * 64, dy += ty;
        else if (sx == 1.0 && sy == 1.0 && ((f->sf.glyf && f->sf.loca) || f->sf.cff))
            return false;
    }
    if (sx == 1.0 && sy == 1.0) {
        static const uint8_t identity[256] = {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
            22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41,
            42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
            62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81,
            82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100,
            101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116,
            117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132,
            133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
            149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164,
            165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175, 176, 177, 178, 179, 180,
            181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195, 196,
            197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212,
            213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 223, 224, 225, 226, 227, 228,
            229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241, 242, 243, 244,
            245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255
        };
        fdk__canvas_draw_glyph(cv, ((dx266 + 32) >> 6) + m.bx, dy - m.by, cov, m.w, m.h,
                               color, identity);
        return true;
    }
    /* scaled: the coverage becomes a picture in the text colour */
    size_t n = (size_t)m.w * (size_t)m.h;
    uint32_t *pixels = malloc(n * sizeof(uint32_t));
    if (!pixels)
        return true;
    for (size_t i = 0; i < n; i++)
        pixels[i] = ((uint32_t)cov[i] << 24) | (color & 0x00FFFFFFu);
    fdk_image img = { m.w, m.h, pixels };
    fdk_canvas_draw_image_at(cv, &img, gx266 / 64.0 + m.bx * sx, y - m.by * sy,
                             m.w * sx, m.h * sy);
    free(pixels);
    return true;
}

/* a glyph under a general transform: its outline is mapped to device
 * space glyph by glyph (no hinting, no LCD filtering, grayscale
 * coverage) and rasterized there. Integer translations keep the cached
 * hinted path. Returns false when the glyph has no outline. */
static bool draw_one_transformed(fdk_canvas *cv, fdk_font *f, double gx,
                                 double baseline, uint32_t gid, double yoff,
                                 fdk_color color, const uint8_t *lut)
{
    if (gid >= f->sf.num_glyphs)
        gid = 0;
    fdk_outline o;
    memset(&o, 0, sizeof(o));
    if (!fdk__outline_load(&f->sf, (uint16_t)gid, &o)) {
        /* no outline: a bitmap-only font's bitmap through the transform */
        return f->sbit >= 0 && draw_sbit(cv, f, (int)(gx * 64.0 + 0.5),
                                         (int)(baseline - yoff + 0.5), gid, color);
    }
    for (int c = 0; c < o.n; c++)
        for (int i = 0; i < o.c[c].n; i++) {
            fdk_gpoint *p = &o.c[c].pts[i];
            /* font units -> user space (y up) -> device (y down) */
            double x = gx + p->x * f->scale;
            double y = baseline - yoff - p->y * f->scale;
            if (!isfinite(x) || !isfinite(y)) {
                fdk__outline_free(&o);
                return false;
            }
            fdk__matrix_map(&cv->ctm, &x, &y);
            /* the rasterizer takes y-up points at scale 1 */
            p->x = x;
            p->y = -y;
        }
    fdk_glyph_bit gb;
    fdk__glyph_render(&o, NULL, 1.0, 0.0, &gb);
    fdk__outline_free(&o);
    if (gb.bitmap) {
        fdk__canvas_draw_glyph(cv, gb.xoff, -gb.yoff, gb.bitmap, gb.w, gb.h,
                               color, lut);
        free(gb.bitmap);
    }
    return true;
}

/* one glyph at pen position gx266 (26.6 px), baseline y */
static void draw_one(fdk_canvas *cv, fdk_font *f, int gx266, int y,
                     uint32_t gid, int yoff266, fdk_color color,
                     const uint8_t *lut)
{
    if (f->sf.cblc && color_glyph(cv,f,gid,gx266/64.,y-yoff266/64.)) return;
    if (f->sbit >= 0 && draw_sbit(cv, f, gx266, y - ((yoff266 + 32) >> 6), gid, color))
        return;
    if (!fdk__ctm_identity(cv)) {
        int tx, ty;
        if (fdk__ctm_int_translation(cv, &tx, &ty)) {
            gx266 += tx * 64;
            y += ty;
        } else {
            draw_one_transformed(cv, f, gx266 / 64., y, gid, yoff266 / 64.,
                                 color, lut);
            return;
        }
    }
    fdk_subpixel sp = text_subpixel();
    const fdk_cached_glyph *g = font_glyph(f, gid, (gx266 >> 4) & 3, sp);
    if (!g->bitmap)
        return;
    int gx = (gx266 >> 6) + g->xoff;
    int gy = y - ((yoff266 + 32) >> 6) - g->yoff;
    if (g->lcd)
        fdk__canvas_draw_glyph_lcd(cv, gx, gy, g->bitmap, g->w, g->h, color,
                                  lut);
    else
        fdk__canvas_draw_glyph(cv, gx, gy, g->bitmap, g->w, g->h, color, lut);
}

/* The HarfBuzz bridge was retired: libharfbuzz is outside the
 * dependency rule and the built-in engine shapes every script the
 * comparisons cover (tests/otlayout_regression.c, with libharfbuzz as
 * the reference in the tests only, tests/hbref.h). The entry points
 * stay: every shaper value selects the built-in engine and this
 * always reports it absent. */
bool fdk_harfbuzz_available(void)
{
    return false;
}

/* the box of a glyph in font units (xmin, ymin, xmax, ymax) as
 * HarfBuzz's glyph extents describe it: a TrueType glyph's header box
 * (the points, when the glyph is drawn at variable-font coordinates),
 * a CFF glyph's smallest box around its points, the off-curve ones
 * included; false when the font has no such glyph. `user` is the font
 * (NULL for none) */
static bool font_extents(const fdk_sfnt *sf, uint16_t gid, int32_t *box, void *user)
{
    const fdk_font *f = user;
    bool points = sf->is_cff || (f && var_active(f));
    if (!points)
        return fdk__glyf_header_box(sf, gid, box);
    fdk_outline o;
    memset(&o, 0, sizeof o);
    double xmin = 0, ymin = 0, xmax = 0, ymax = 0;
    bool any = false;
    if (fdk__outline_load((fdk_sfnt *)sf, gid, &o)) {
        for (int c = 0; c < o.n; c++) {
            for (int k = 0; k < o.c[c].n; k++) {
                fdk_gpoint *pt = &o.c[c].pts[k];
                if (!any || pt->x < xmin) xmin = pt->x;
                if (!any || pt->y < ymin) ymin = pt->y;
                if (!any || pt->x > xmax) xmax = pt->x;
                if (!any || pt->y > ymax) ymax = pt->y;
                any = true;
            }
        }
    }
    fdk__outline_free(&o);
    /* a glyph without extent in an axis has none at all in it */
    box[0] = any && xmin < xmax ? (int32_t)round(xmin) : 0;
    box[2] = any && xmin < xmax ? (int32_t)round(xmax) : 0;
    box[1] = any && ymin < ymax ? (int32_t)round(ymin) : 0;
    box[3] = any && ymin < ymax ? (int32_t)round(ymax) : 0;
    return true;
}

/* does the character join the cluster of the glyph before it? A mark
 * does, so does a ZWJ, a Hangul vowel or final after its consonant or
 * syllable, and the second of two regional indicators. */
static bool joins_cluster(uint32_t cp, uint32_t prev, bool prev_paired)
{
    if (fdk__mark_category(cp) || cp == 0x200D)
        return true;
    bool l = (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0xA960 && cp <= 0xA97F);
    bool v = (cp >= 0x1160 && cp <= 0x11A7) || (cp >= 0xD7B0 && cp <= 0xD7C6);
    bool t = (cp >= 0x11A8 && cp <= 0x11FF) || (cp >= 0xD7CB && cp <= 0xD7FB);
    if (v) /* after a leading consonant, a vowel or an LV syllable */
        return (prev >= 0x1100 && prev <= 0x115F) || (prev >= 0xA960 && prev <= 0xA97F) ||
               (prev >= 0x1160 && prev <= 0x11A7) || (prev >= 0xD7B0 && prev <= 0xD7C6) ||
               (prev >= 0xAC00 && prev <= 0xD7A3 && (prev - 0xAC00) % 28 == 0);
    if (t) /* after an LVT syllable or a final */
        return (prev >= 0x11A8 && prev <= 0x11FF) || (prev >= 0xD7CB && prev <= 0xD7FB) ||
               (prev >= 0xAC00 && prev <= 0xD7A3 && (prev - 0xAC00) % 28 != 0);
    if (cp >= 0x1F1E6 && cp <= 0x1F1FF) /* a regional indicator pairs with an odd one */
        return prev >= 0x1F1E6 && prev <= 0x1F1FF && !prev_paired;
    (void)l;
    return false;
}

/* Thai and Lao: an above-base mark, which the nikhahit of a decomposed
 * sara am passes over (Thai and Lao code points differ by 0x80) */
static bool thai_above_mark(uint32_t cp)
{
    cp &= ~0x80u;
    return cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E37) || (cp >= 0x0E47 && cp <= 0x0E4E) ||
           cp == 0x0E3B;
}

/* A Thai font without GSUB for the script shapes through the PUA
 * glyphs the platform encodings defined (th-otf shaping): a tone mark
 * or a below vowel moved off a tall or a low consonant's stack, the
 * descender of yo ying or tho than removed under a below vowel. The
 * mapped character, or `u` when the font has none of them. */
static uint32_t thai_pua(const fdk_font *f, uint32_t u, int action)
{
    /* action, character, the Windows and the Mac PUA code points */
    static const uint16_t map[][4] = {
        { 1, 0x0E48, 0xF70A, 0xF88B }, /* mai ek, shifted down */
        { 1, 0x0E49, 0xF70B, 0xF88E }, /* mai tho */
        { 1, 0x0E4A, 0xF70C, 0xF891 }, /* mai tri */
        { 1, 0x0E4B, 0xF70D, 0xF894 }, /* mai chattawa */
        { 1, 0x0E4C, 0xF70E, 0xF897 }, /* thanthakhat */
        { 1, 0x0E38, 0xF718, 0xF89B }, /* sara u */
        { 1, 0x0E39, 0xF719, 0xF89C }, /* sara uu */
        { 1, 0x0E3A, 0xF71A, 0xF89D }, /* phinthu */
        { 3, 0x0E48, 0xF705, 0xF88C }, /* mai ek, down and left */
        { 3, 0x0E49, 0xF706, 0xF88F }, /* mai tho */
        { 3, 0x0E4A, 0xF707, 0xF892 }, /* mai tri */
        { 3, 0x0E4B, 0xF708, 0xF895 }, /* mai chattawa */
        { 3, 0x0E4C, 0xF709, 0xF898 }, /* thanthakhat */
        { 2, 0x0E48, 0xF713, 0xF88A }, /* mai ek, shifted left */
        { 2, 0x0E49, 0xF714, 0xF88D }, /* mai tho */
        { 2, 0x0E4A, 0xF715, 0xF890 }, /* mai tri */
        { 2, 0x0E4B, 0xF716, 0xF893 }, /* mai chattawa */
        { 2, 0x0E4C, 0xF717, 0xF896 }, /* thanthakhat */
        { 2, 0x0E31, 0xF710, 0xF884 }, /* mai han-akat */
        { 2, 0x0E34, 0xF701, 0xF885 }, /* sara i */
        { 2, 0x0E35, 0xF702, 0xF886 }, /* sara ii */
        { 2, 0x0E36, 0xF703, 0xF887 }, /* sara ue */
        { 2, 0x0E37, 0xF704, 0xF888 }, /* sara uee */
        { 2, 0x0E47, 0xF712, 0xF889 }, /* maitaikhu */
        { 2, 0x0E4D, 0xF711, 0xF899 }, /* nikhahit */
        { 4, 0x0E0D, 0xF70F, 0xF89A }, /* yo ying, descender removed */
        { 4, 0x0E10, 0xF700, 0xF89E }, /* tho than */
        { 0, 0, 0, 0 },
    };
    for (int i = 0; map[i][0]; i++) {
        if (map[i][0] != (uint16_t)action || map[i][1] != (uint16_t)u)
            continue;
        for (int k = 2; k < 4; k++) {
            /* glyph 0 is .notdef: what a cmap answers for a code point
             * it does not map, so it is no glyph of the font's */
            uint32_t gid = fdk__cmap_lookup(&f->sf, map[i][k]);
            if (gid && gid < f->sf.num_glyphs)
                return map[i][k];
        }
        break;
    }
    return u;
}

/* the PUA shaping over the glyphs laid out so far (the font has no
 * GSUB script for Thai): two small machines, one for the marks above
 * the base and one for those below, walk the marks after each
 * consonant; the type of the consonant starts them */
static void thai_pua_shaping(const fdk_font *f, fdk_shaped_glyph *out, uint32_t *cps, size_t count)
{
    /* the consonant types: plain, above-base, removable descender,
     * strict descender, none */
    static const uint8_t start_above[] = { 0, 1, 0, 0, 3 };
    static const uint8_t start_below[] = { 0, 0, 1, 2, 2 };
    /* the edges by state and mark type (above, below, tone): the
     * action (0 none, 1 down, 2 left, 3 down-left, 4 remove the
     * descender) and the next state */
    static const uint8_t above[4][3][2] = {
        { { 0, 3 }, { 0, 0 }, { 1, 3 } },
        { { 2, 2 }, { 0, 1 }, { 3, 2 } },
        { { 0, 3 }, { 0, 2 }, { 2, 3 } },
        { { 0, 3 }, { 0, 3 }, { 0, 3 } },
    };
    static const uint8_t below[3][3][2] = {
        { { 0, 0 }, { 0, 2 }, { 0, 0 } },
        { { 0, 1 }, { 4, 2 }, { 0, 1 } },
        { { 0, 2 }, { 1, 2 }, { 0, 2 } },
    };
    int a = start_above[4], b = start_below[4];
    size_t base = 0;
    for (size_t i = 0; i < count; i++) {
        uint32_t u = cps[i];
        int mt = -1;
        if (u == 0x0E31 || (u >= 0x0E34 && u <= 0x0E37) || (u >= 0x0E47 && u <= 0x0E4E))
            mt = 0;
        else if (u >= 0x0E38 && u <= 0x0E3A)
            mt = 1;
        else if (u >= 0x0E48 && u <= 0x0E4C)
            mt = 2;
        if (mt < 0) {
            int ct = u == 0x0E1B || u == 0x0E1D || u == 0x0E1F   ? 1
                     : u == 0x0E0D || u == 0x0E10              ? 2
                     : u == 0x0E0E || u == 0x0E0F              ? 3
                     : u >= 0x0E01 && u <= 0x0E2E              ? 0
                                                              : 4;
            a = start_above[ct];
            b = start_below[ct];
            base = i;
            continue;
        }
        int action = above[a][mt][0] ? above[a][mt][0] : below[b][mt][0];
        a = above[a][mt][1];
        b = below[b][mt][1];
        size_t at = action == 4 ? base : i;
        uint32_t mapped = thai_pua(f, cps[at], action);
        if (mapped != cps[at]) {
            cps[at] = mapped;
            uint32_t gid = fdk__cmap_lookup(&f->sf, mapped);
            out[at].gid = gid < f->sf.num_glyphs ? (uint16_t)gid : 0;
        }
    }
}

/* one step of the canonical decomposition (Hangul by arithmetic, else
 * the table); the shapers that keep a character as it is (the Indic
 * ones never decompose Rra, Yyy and the Tamil Au) pass `indic` */
static bool decompose_step(bool indic, uint32_t cp, uint32_t *a, uint32_t *b)
{
    if (indic && (cp == 0x0931 || cp == 0x09DC || cp == 0x09DD || cp == 0x0B94))
        return false;
    /* the Khmer split matras Unicode gives no decomposition: the
     * vowel sign E and the sign (the Khmer shaper then moves the E) */
    if (cp == 0x17BE || cp == 0x17BF || cp == 0x17C0 || cp == 0x17C4 || cp == 0x17C5) {
        *a = 0x17C1;
        *b = cp;
        return true;
    }
    if (cp >= 0xAC00 && cp <= 0xD7A3) {
        int s = (int)(cp - 0xAC00);
        if (s % 28) {
            *a = cp - (uint32_t)(s % 28);
            *b = 0x11A7 + (uint32_t)(s % 28);
        } else {
            *a = 0x1100 + (uint32_t)(s / (21 * 28));
            *b = 0x1161 + (uint32_t)((s / 28) % 21);
        }
        return true;
    }
    return fdk__decompose_pair(cp, a, b);
}

/* HarfBuzz's normalization: the characters `ab` becomes when the font
 * maps them (its last part, and its first or that part's own
 * decomposition), in output order; 0 when it stays as it is (the
 * font maps none of that, so it is drawn as .notdef once) */
static int font_decompose(const fdk_font *f, bool indic, uint32_t ab, uint32_t *out, int depth)
{
    uint32_t a, b;
    if (depth >= 4 || !decompose_step(indic, ab, &a, &b) || (b && !font_maps(f, b)))
        return 0;
    bool has_a = font_maps(f, a);
    int n = font_decompose(f, indic, a, out, depth + 1);
    if (n) {
        if (b)
            out[n++] = b;
        return n;
    }
    if (!has_a)
        return 0;
    out[0] = a;
    if (b)
        out[1] = b;
    return b ? 2 : 1;
}

/* the composition of `a` + `b` (0 when they do not compose): the
 * canonical composition, except that the Indic scripts (`indic`) never
 * compose a mark with a mark and compose Bengali ya + nukta to yya */
/* The Hebrew presentation forms a letter and a mark compose to when the
 * font has no mark positioning (they are excluded from the standard
 * normalization): the letters with a dagesh, yod with hiriq, yod yod
 * with patach, alef with patach or qamats, vav with holam, bet, kaf and
 * pe with rafe, shin with its dots in either order. */
static bool hebrew_compose(uint32_t a, uint32_t b, uint32_t *ab)
{
    static const uint16_t dagesh[0x1B] = {
        0xFB30, 0xFB31, 0xFB32, 0xFB33, 0xFB34, 0xFB35, 0xFB36, 0, 0xFB38, 0xFB39, 0xFB3A, 0xFB3B,
        0xFB3C, 0, 0xFB3E, 0, 0xFB40, 0xFB41, 0, 0xFB43, 0xFB44, 0, 0xFB46, 0xFB47, 0xFB48, 0xFB49,
        0xFB4A
    };
    switch (b) {
    case 0x05B4: /* hiriq */
        if (a == 0x05D9) { *ab = 0xFB1D; return true; }
        break;
    case 0x05B7: /* patach */
        if (a == 0x05F2) { *ab = 0xFB1F; return true; }
        if (a == 0x05D0) { *ab = 0xFB2E; return true; }
        break;
    case 0x05B8: /* qamats */
        if (a == 0x05D0) { *ab = 0xFB2F; return true; }
        break;
    case 0x05B9: /* holam */
        if (a == 0x05D5) { *ab = 0xFB4B; return true; }
        break;
    case 0x05BC: /* dagesh */
        if (a >= 0x05D0 && a <= 0x05EA) { *ab = dagesh[a - 0x05D0]; return *ab != 0; }
        if (a == 0xFB2A) { *ab = 0xFB2C; return true; }
        if (a == 0xFB2B) { *ab = 0xFB2D; return true; }
        break;
    case 0x05BF: /* rafe */
        if (a == 0x05D1) { *ab = 0xFB4C; return true; }
        if (a == 0x05DB) { *ab = 0xFB4D; return true; }
        if (a == 0x05E4) { *ab = 0xFB4E; return true; }
        break;
    case 0x05C1: /* shin dot */
        if (a == 0x05E9) { *ab = 0xFB2A; return true; }
        if (a == 0xFB49) { *ab = 0xFB2C; return true; }
        break;
    case 0x05C2: /* sin dot */
        if (a == 0x05E9) { *ab = 0xFB2B; return true; }
        if (a == 0xFB49) { *ab = 0xFB2D; return true; }
        break;
    default:
        break;
    }
    return false;
}

static uint32_t compose_pair(uint32_t a, uint32_t b, bool indic, uint32_t *composed)
{
    if (indic) {
        if (fdk__mark_category(a))
            return 0;
        if (a == 0x09AF && b == 0x09BC) {
            *composed = 0x09DF;
            return 1;
        }
    }
    char pair[16], out[16];
    size_t n = utf8_put(pair, a);
    n += utf8_put(pair + n, b);
    pair[n] = 0;
    if (fdk_utf8_normalize(pair, out, sizeof out, FDK_NFC) <= 0)
        return 0;
    const char *q = out;
    uint32_t c = utf8_next(&q, out + strlen(out));
    if (*q != 0 || c == a)
        return 0;
    *composed = c;
    return 1;
}

/* ------------------------------------------------------------- Hangul ---
 * The Hangul shaper's preprocessing (HarfBuzz's): a leading jamo, a
 * vowel and a final compose to the syllable when the font has it, else
 * they stay jamo (the font's ljmo, vjmo and tjmo features shape them);
 * a syllable the font lacks, or one without a final that a final jamo
 * follows (so that tjmo can shape the final), comes out as jamo too; a
 * syllable takes the combining final after it when the font has the
 * result. The characters of a syllable share one cluster. A tone mark
 * (U+302E, U+302F) that follows a syllable and has a width of its own
 * moves before the syllable; one that stands alone gets a dotted circle
 * after it (before it, when it has no width), when the font has one. */

typedef struct {
    uint32_t cp;
    uint32_t cluster;
} hangul_char;

#define HANGUL_L(u) (((u) >= 0x1100 && (u) <= 0x115F) || ((u) >= 0xA960 && (u) <= 0xA97C))
#define HANGUL_V(u) (((u) >= 0x1160 && (u) <= 0x11A7) || ((u) >= 0xD7B0 && (u) <= 0xD7C6))
#define HANGUL_T(u) (((u) >= 0x11A8 && (u) <= 0x11FF) || ((u) >= 0xD7CB && (u) <= 0xD7FB))
#define HANGUL_COMBINING_L(u) ((u) >= 0x1100 && (u) <= 0x1112)
#define HANGUL_COMBINING_V(u) ((u) >= 0x1161 && (u) <= 0x1175)
#define HANGUL_COMBINING_T(u) ((u) >= 0x11A8 && (u) <= 0x11C2)
#define HANGUL_SYLLABLE(u) ((u) >= 0xAC00 && (u) <= 0xD7A3)
#define HANGUL_TONE(u) ((u) == 0x302E || (u) == 0x302F)

/* a glyph the font draws without width */
static bool hangul_zero_width(const fdk_font *f, uint32_t u)
{
    uint32_t gid = fdk__cmap_lookup(&f->sf, u);
    return gid && gid < f->sf.num_glyphs && advance_266(f, gid) == 0;
}

static void hangul_merge(hangul_char *g, size_t start, size_t end)
{
    uint32_t cluster = g[start].cluster;
    for (size_t i = start + 1; i < end; i++)
        if (g[i].cluster < cluster)
            cluster = g[i].cluster;
    for (size_t i = start; i < end; i++)
        g[i].cluster = cluster;
}

/* the text's characters after the preprocessing, into `out` (at most
 * `cap`); their number */
static size_t hangul_preprocess(const fdk_font *f, const char *utf8, int len, hangul_char *out,
                                size_t cap)
{
    hangul_char *u = malloc(((size_t)len / 2 + 2) * sizeof *u);
    if (!u)
        return 0;
    size_t n = 0;
    {
        const char *p = utf8, *end = utf8 + len;
        while (p < end && n < (size_t)len / 2 + 2) {
            const char *at = p;
            uint32_t cp = utf8_next(&p, end);
            if (!cp)
                break;
            u[n].cp = cp;
            u[n].cluster = (uint32_t)(at - utf8);
            n++;
        }
    }
    uint32_t circle = fdk__cmap_lookup(&f->sf, 0x25CC);
    if (circle >= f->sf.num_glyphs)
        circle = 0;
    size_t m = 0, start = 0, end = 0;
    for (size_t i = 0; i < n && m < cap;) {
        uint32_t c = u[i].cp;
        if (HANGUL_TONE(c)) {
            if (start < end && end == m) {
                /* a syllable just ended: the tone mark goes before it
                 * when it is not zero-width */
                out[m].cp = c;
                out[m].cluster = u[i].cluster;
                m++;
                if (!hangul_zero_width(f, c)) {
                    hangul_char tone = out[m - 1];
                    memmove(&out[start + 1], &out[start], (end - start) * sizeof out[0]);
                    out[start] = tone;
                    hangul_merge(out, start, end + 1);
                }
            } else if (circle) {
                /* a lone tone mark on a dotted circle */
                bool first = !hangul_zero_width(f, c);
                out[m].cp = first ? c : 0x25CC;
                out[m].cluster = u[i].cluster;
                out[m + 1].cp = first ? 0x25CC : c;
                out[m + 1].cluster = u[i].cluster;
                m += 2;
            } else {
                out[m].cp = c;
                out[m].cluster = u[i].cluster;
                m++;
            }
            start = end = m;
            i++;
            continue;
        }
        start = m;
        if (HANGUL_L(c) && i + 1 < n && HANGUL_V(u[i + 1].cp)) {
            uint32_t v = u[i + 1].cp, t = 0;
            if (i + 2 < n && HANGUL_T(u[i + 2].cp))
                t = u[i + 2].cp;
            if (HANGUL_COMBINING_L(c) && HANGUL_COMBINING_V(v) && (!t || HANGUL_COMBINING_T(t))) {
                uint32_t s = 0xAC00 + (c - 0x1100) * (21 * 28) + (v - 0x1161) * 28 + (t ? t - 0x11A7 : 0);
                if (font_maps(f, s)) {
                    out[m].cp = s;
                    out[m].cluster = u[i].cluster;
                    m++;
                    end = start + 1;
                    i += t ? 3 : 2;
                    continue;
                }
            }
            size_t len = t ? 3 : 2;
            if (m + len > cap)
                break;
            for (size_t k = 0; k < len; k++) {
                out[m + k].cp = u[i + k].cp;
                out[m + k].cluster = u[i + k].cluster;
            }
            m += len;
            end = start + len;
            hangul_merge(out, start, end);
            i += len;
            continue;
        }
        if (HANGUL_SYLLABLE(c)) {
            bool has = font_maps(f, c);
            uint32_t s = c - 0xAC00;
            uint32_t lindex = s / (21 * 28), vindex = (s % (21 * 28)) / 28, tindex = s % 28;
            if (!tindex && i + 1 < n && HANGUL_COMBINING_T(u[i + 1].cp) &&
                font_maps(f, c + (u[i + 1].cp - 0x11A7))) {
                /* the syllable takes the combining final */
                out[m].cp = c + (u[i + 1].cp - 0x11A7);
                out[m].cluster = u[i].cluster;
                m++;
                end = start + 1;
                i += 2;
                continue;
            }
            if (!has || (!tindex && i + 1 < n && HANGUL_T(u[i + 1].cp))) {
                /* the syllable as jamo, when the font has them */
                uint32_t d[3] = { 0x1100 + lindex, 0x1161 + vindex, 0x11A7 + tindex };
                if (font_maps(f, d[0]) && font_maps(f, d[1]) && (!tindex || font_maps(f, d[2]))) {
                    size_t len = tindex ? 3 : 2;
                    bool final_follows = has && !tindex;
                    if (m + len + final_follows > cap)
                        break;
                    for (size_t k = 0; k < len; k++) {
                        out[m + k].cp = d[k];
                        out[m + k].cluster = u[i].cluster;
                    }
                    if (final_follows) {
                        out[m + len] = u[i + 1];
                        len++;
                    }
                    m += len;
                    end = start + len;
                    hangul_merge(out, start, end);
                    i += final_follows ? 2 : 1;
                    continue;
                }
            }
            if (has)
                end = start + 1;
        }
        out[m].cp = c;
        out[m].cluster = u[i].cluster;
        m++;
        i++;
    }
    free(u);
    return m;
}

size_t fdk_font_shape(const fdk_font *font, const char *utf8, int len,
                      fdk_shaped_glyph *out, size_t max, int flags)
{
    if (!font || !utf8 || !out || max == 0)
        return 0;
    if (len < 0)
        len = (int)strlen(utf8);
    const fdk_font *f = font;
    (void)flags;
    g_last_shaper = FDK_SHAPER_BUILTIN;
    /* the built-in engine: one glyph per code point through the cmap,
     * normalized as the script wants it, then the font's GSUB
     * substitutions and GPOS adjustments (the legacy kern table when
     * GPOS has no kerning) */
    size_t count = 0;
    const char *p = utf8;
    const char *end = utf8 + len;
    uint32_t script = script_of_text(utf8, len);
    uint32_t chosen = fdk__otl_script_tag(&f->sf, script);
    /* the Brahmic scripts decompose a split matra the font has a glyph
     * for when its parts have glyphs too (the shaper then reorders the
     * parts), and never recompose one */
    bool split = fdk__shaper_no_short_circuit(script, chosen);
    /* the shapers that never compose a mark with a mark (the split
     * matras stay apart); Myanmar composes them as Unicode does */
    bool apart = split && fdk__shaper_kind(script, chosen) != SHAPER_MYANMAR;
    uint32_t *cps = calloc(max, sizeof *cps);
    uint32_t *lig = calloc(max, sizeof *lig);
    uint8_t *sflags = calloc(max, sizeof *sflags);
    int *adv = malloc(max * sizeof *adv);
    if (!cps || !lig || !sflags || !adv) {
        free(cps);
        free(lig);
        free(sflags);
        free(adv);
        return 0;
    }
    /* every cluster of the text is a lone character (HarfBuzz's
     * all_simple) */
    bool all_simple = true;
    /* Thai and Lao: the sara am decomposes and a font without GSUB for
     * the script shapes through its PUA glyphs */
    bool thai = script == ISO('T', 'h', 'a', 'i'), lao = script == ISO('L', 'a', 'o', 'o');
    bool hebrew = script == ISO('H', 'e', 'b', 'r');
    bool thai_gsub = chosen == FDK_OT_TAG('t', 'h', 'a', 'i');
    /* Hangul: the syllables compose and decompose, and the tone marks
     * move, before the characters map to glyphs */
    bool hangul = script == ISO('H', 'a', 'n', 'g');
    hangul_char *hangul_chars = NULL;
    size_t n_hangul = 0, at_hangul = 0;
    if (hangul) {
        hangul_chars = malloc(max * sizeof *hangul_chars);
        if (hangul_chars)
            n_hangul = hangul_preprocess(f, utf8, len, hangul_chars, max);
        else
            hangul = false;
    }
    /* the characters of a decomposition still to lay out, the first on
     * top (a character the font lacks is drawn through its canonical
     * decomposition, as HarfBuzz does) */
    uint32_t pending[16];
    int n_pending = 0;
    const char *pending_cluster = NULL; /* where the decomposed character began */
    uint32_t circle = fdk__cmap_lookup(&f->sf, 0x25CC);
    if (circle >= f->sf.num_glyphs)
        circle = 0;
    /* the byte offset a dotted circle goes at: the last character of a
     * vowel sequence the script's specification calls invalid (the
     * complex shapers' preprocessing); the circle is the font's glyph
     * for U+25CC, .notdef when it has none */
    long circle_at = -1;
    /* (as HarfBuzz does, whether or not the font draws the circle) */
    bool constraints = fdk__shaper_complex(script, chosen);
    while (count < max) {
        uint32_t cp;
        const char *cluster;
        /* the parts of a decomposition are final (the decomposition
         * went as far as it goes); only the text's own characters are
         * decomposed */
        bool decomposable;
        if (n_pending) {
            cp = pending[--n_pending];
            cluster = pending_cluster;
            decomposable = false;
        } else if (hangul) {
            decomposable = true;
            if (at_hangul >= n_hangul)
                break;
            cp = hangul_chars[at_hangul].cp;
            cluster = utf8 + hangul_chars[at_hangul].cluster;
            at_hangul++;
        } else {
            decomposable = true;
            cluster = p;
            cp = utf8_next(&p, end);
            if (cp == 0)
                break;
            {
                /* a character a mark follows is not a simple cluster;
                * the composition round below runs when there is one */
                const char *q = p;
                all_simple &= !fdk__mark_category(utf8_next(&q, end));
            }
            if (constraints && circle_at == cluster - utf8) {
                /* the circle before the character that follows the
                 * vowel: it takes that character's cluster, which a
                 * mark takes from the glyph before it */
                out[count].gid = (uint16_t)circle;
                out[count].x_advance = 0;
                out[count].x_offset = 0;
                out[count].y_offset = 0;
                out[count].cluster = count > 0 ? out[count - 1].cluster
                                              : (uint32_t)(cluster - utf8);
                cps[count] = 0x25CC;
                count++;
                if (count >= max)
                    break;
                circle_at = -1;
            }
            if (constraints) {
                const char *q = p;
                uint32_t b = utf8_next(&q, end);
                const char *r = q;
                uint32_t c = b ? utf8_next(&r, end) : 0;
                int k = fdk__indic_constraint(script, cp, b, c);
                if (k == 2)
                    circle_at = p - utf8;
                else if (k == 3)
                    circle_at = q - utf8;
            }
        }
        /* Thai and Lao: the sara am is a nikhahit and a sara aa (what
         * Uniscribe does, whether or not the font has a glyph for the
         * sara am), the nikhahit moving back over the above-base marks
         * once the sara aa has been laid out */
        size_t nikhahit = max;
        if ((thai || lao) && (cp == 0x0E33 || cp == 0x0EB3)) {
            if (count >= max)
                break;
            uint32_t hc = cp + 0x1A;
            uint32_t hg = fdk__cmap_lookup(&f->sf, hc);
            if (hg >= f->sf.num_glyphs)
                hg = 0;
            out[count].gid = (uint16_t)hg;
            out[count].x_advance = 0;
            out[count].x_offset = 0;
            out[count].y_offset = 0;
            out[count].cluster = (uint32_t)(cluster - utf8);
            cps[count] = hc;
            nikhahit = count;
            count++;
            cp -= 1; /* the sara aa follows */
        }
        /* HarfBuzz's normalization: a character the font does not map is
         * drawn through its canonical decomposition when the font maps
         * its parts (ế as e, circumflex and acute), and the scripts that
         * never short-circuit (the Indic ones) decompose every such
         * character even when the font maps it, so that the shaper can
         * reorder a split matra's parts */
        if (decomposable && (split || !font_maps(f, cp))) {
            uint32_t parts[8];
            int n_parts = font_decompose(f, split, cp, parts, 0);
            if (n_parts > 0 && n_parts + n_pending <= (int)(sizeof pending / sizeof pending[0])) {
                for (int k = n_parts - 1; k >= 0; k--)
                    pending[n_pending++] = parts[k];
                pending_cluster = cluster;
                continue;
            }
        }
        uint32_t gid = fdk__cmap_lookup(&f->sf, cp);
        if (gid >= f->sf.num_glyphs)
            gid = 0;
        out[count].gid = gid;
        out[count].x_advance = 0;
        out[count].x_offset = 0;
        out[count].y_offset = 0;
        out[count].cluster = (uint32_t)(cluster - utf8);
        cps[count] = cp;
        /* the characters that join the cluster of the glyph before
         * (the grapheme's first character) */
        if (count > 0 && joins_cluster(cp, cps[count - 1],
                                       count > 1 && cps[count - 1] >= 0x1F1E6 &&
                                           cps[count - 1] <= 0x1F1FF && out[count - 1].cluster == out[count - 2].cluster))
            out[count].cluster = out[count - 1].cluster;
        count++;
        if (nikhahit < count) {
            /* the nikhahit (at `nikhahit`) goes back over the
             * above-base marks before it; the glyphs it passes join
             * its cluster */
            size_t start = nikhahit;
            while (start > 0 && thai_above_mark(cps[start - 1]))
                start--;
            /* the marks it passed join its cluster; when it passed
             * none, it and the sara aa join the cluster before them */
            size_t first = start < nikhahit ? start : start > 0 ? start - 1 : start;
            uint32_t cluster = out[first].cluster;
            fdk_shaped_glyph t = out[nikhahit];
            uint32_t tc = cps[nikhahit];
            memmove(&out[start + 1], &out[start], (nikhahit - start) * sizeof out[0]);
            memmove(&cps[start + 1], &cps[start], (nikhahit - start) * sizeof cps[0]);
            out[start] = t;
            cps[start] = tc;
            out[start].cluster = cluster;
            out[count - 1].cluster = cluster;
        }
    }
    if (thai && !thai_gsub)
        thai_pua_shaping(f, out, cps, count);
    /* the marks after a starter in canonical order (by the class the
     * shaper orders them by), each keeping its cluster */
    for (size_t i = 0; i < count;) {
        if (!cps[i] || !fdk__mark_order(cps[i])) {
            i++;
            continue;
        }
        size_t e = i;
        while (e < count && cps[e] && fdk__mark_order(cps[e]))
            e++;
        /* insertion sort: stable, and the runs are short */
        for (size_t a = i + 1; a < e; a++) {
            fdk_shaped_glyph t = out[a];
            uint32_t cp = cps[a];
            int order = fdk__mark_order(cp);
            size_t b = a;
            while (b > i && fdk__mark_order(cps[b - 1]) > order) {
                out[b] = out[b - 1];
                cps[b] = cps[b - 1];
                b--;
            }
            out[b] = t;
            cps[b] = cp;
        }
        /* Hebrew: a patach or qamats, then a sheva or hiriq, then a
         * meteg or a mark below swap the last two (the sheva or hiriq
         * reads before the meteg), who share one cluster */
        if (hebrew) {
            for (size_t k = i + 2; k < e; k++) {
                int c0 = fdk__mark_order(cps[k - 2]);
                int c1 = fdk__mark_order(cps[k - 1]);
                int c2 = fdk__mark_order(cps[k]);
                if ((c0 == 20 || c0 == 21) && (c1 == 22 || c1 == 23) &&
                    (c2 == 25 || c2 == 220)) {
                    fdk_shaped_glyph t = out[k - 1];
                    uint32_t cp = cps[k - 1];
                    out[k - 1] = out[k];
                    cps[k - 1] = cps[k];
                    out[k] = t;
                    cps[k] = cp;
                    uint32_t cluster = out[k - 1].cluster < out[k].cluster ? out[k - 1].cluster
                                                                          : out[k].cluster;
                    out[k - 1].cluster = cluster;
                    out[k].cluster = cluster;
                    break;
                }
            }
        }
        i = e;
    }
    /* the composition round (HarfBuzz's third, which it skips over
     * text of simple clusters only — a character the decomposition
     * took apart then stays apart): a mark joins the starter before it
     * when the marks between them are all of a smaller class, the pair
     * composes and the font has the composite (á as one glyph; a mark
     * the font lacks through a composite it has). In the Indic scripts
     * a mark never composes with a mark (the split matras stay apart),
     * but Bengali ya + nukta composes to yya, a composition exclusion
     * the Indic shaper lifts */
    /* (Hangul never recomposes: its shaper composes the syllables
     * before the mapping) */
    if (!all_simple && !hangul) {
        /* a font without mark positioning gets the Hebrew presentation
         * forms composed (as HarfBuzz's normalizer does) */
        bool hebrew_forms = hebrew && !fdk__otl_has_mark(&f->sf, script, f->lang_tag);
        size_t w = 0, starter = 0;
        int prev_order = 0;
        for (size_t r = 0; r < count; r++) {
            int order = cps[r] ? fdk__mark_order(cps[r]) : 0;
            if (r > 0 && fdk__mark_category(cps[r])) {
                uint32_t composed = 0;
                if ((w == starter + 1 || prev_order < order) &&
                    ((compose_pair(cps[starter], cps[r], apart, &composed) ||
                      (hebrew_forms && hebrew_compose(cps[starter], cps[r], &composed))) &&
                     font_maps(f, composed))) {
                    cps[starter] = composed;
                    out[starter].gid = fdk__cmap_lookup(&f->sf, composed);
                    if (out[r].cluster < out[starter].cluster)
                        out[starter].cluster = out[r].cluster;
                    continue;
                }
            }
            cps[w] = cps[r];
            out[w] = out[r];
            w++;
            if (!order)
                starter = w - 1;
            prev_order = order;
        }
        count = w;
    }
    /* a single glyph gets the font's substitutions and adjustments too
     * (a localized form, a mark's position) */
    if (count > 0) {
        count = fdk__otl_substitute(&f->sf, out, count, max, cps, lig, sflags, script, f->lang_tag,
                                    f->feat_tag, f->feat_val, f->n_feat);
        /* the default-ignorables left (ZWJ, ZWNJ, ...) become the
         * space glyph, without width, or go when the font has none */
        uint32_t space = fdk__cmap_lookup(&f->sf, ' ');
        size_t w = 0;
        for (size_t i = 0; i < count; i++) {
            if (cps[i] >= 0x80 && fdk__is_ignorable(cps[i])) {
                if (!space || space >= f->sf.num_glyphs) {
                    /* removed: its cluster joins the glyph before it */
                    if (w > 0 && out[i].cluster < out[w - 1].cluster)
                        out[w - 1].cluster = out[i].cluster;
                    continue;
                }
                out[i].gid = space;
            }
            out[w] = out[i];
            cps[w] = cps[i];
            lig[w] = lig[i];
            sflags[w] = sflags[i];
            w++;
        }
        count = w;
        for (size_t i = 0; i < count; i++) {
            adv[i] = advance_266(f, out[i].gid);
            out[i].x_advance = adv[i];
        }
        bool kern_off = false;
        for (int i = 0; i < f->n_feat; i++)
            kern_off |= f->feat_tag[i] == FDK_OT_TAG('k', 'e', 'r', 'n') && f->feat_val[i] == 0;
        /* the legacy kern table when GPOS has no kerning for the script:
         * as HarfBuzz splits it, half the kerning comes off each
         * glyph's advance and the right one is drawn back by its half;
         * the pairs are consecutive glyphs that are not marks */
        if (!kern_off && !fdk__otl_gpos_kern(&f->sf, script, f->lang_tag, f->feat_tag, f->feat_val,
                                             f->n_feat)) {
            gdef gd;
            otl_gdef_open(&gd, &f->sf);
            for (size_t i = 0; i + 1 < count;) {
                size_t j = i + 1;
                while (j < count && otl_gdef_class(&gd, out[j].gid) == GDEF_MARK)
                    j++;
                if (j >= count)
                    break;
                int kern = font_kern(f, out[i].gid, out[j].gid);
                int half = kern >> 1, rest = kern - half;
                out[i].x_advance += half;
                out[j].x_advance += rest;
                out[j].x_offset += rest;
                i = j;
            }
        }
        bool fallback = false;
        fdk__otl_position(&f->sf, out, count, max, &count, cps, lig, adv, sflags, script, f->lang_tag,
                          f->feat_tag, f->feat_val, f->n_feat,
                          otl_scale_at((int)(f->px * 64.0 + 0.5), f->sf.units_per_em),
                          font_extents, (void *)f, &fallback);
        /* the hidden default-ignorables take no room */
        for (size_t i = 0; i < count; i++) {
            if (cps[i] >= 0x80 && fdk__is_ignorable(cps[i]))
                out[i].x_advance = out[i].x_offset = out[i].y_offset = 0;
        }
    }
    free(cps);
    free(lig);
    free(sflags);
    free(adv);
    free(hangul_chars);
    return count;
}

static int draw_glyph_run(fdk_canvas *cv, fdk_font *f, int x266, int y,
                          const fdk_shaped_glyph *gs, size_t n,
                          fdk_color color)
{
    const uint8_t *lut = text_table(color);
    int pen = x266;
    for (size_t i = 0; i < n; i++) {
        draw_one(cv, f, pen + gs[i].x_offset, y, gs[i].gid, gs[i].y_offset,
                 color, lut);
        pen += gs[i].x_advance;
    }
    return pen;
}

/* the end of the next shaping chunk: 128 bytes at most, cut back to a
 * character boundary (never inside a UTF-8 sequence) */
static int chunk_end(const char *utf8, int at, int len)
{
    /* the end position: the whole rest when it is short enough (the old
     * code returned the rest's length here, which read as an end before
     * the chunk and sent the fallback loop back around forever) */
    int want = len - at < 128 ? len : at + 128;
    while (want < len && ((unsigned char)utf8[want] & 0xC0) == 0x80)
        want--;
    return want;
}

static fdk_font *font_for_cp(fdk_font *f, uint32_t cp, fdk_font *prev, int presentation);
static int presentation_after(const char *utf8, int p, int end);
static bool font_maps(const fdk_font *f, uint32_t cp);
static bool var_active(const fdk_font *f);
static bool fb_ignorable(uint32_t cp);

/* one font's stretch of text: shaped whole and drawn (or measured) */
static int shape_with(fdk_canvas *cv, fdk_font *f, int pen, int y,
                      const char *utf8, int len, fdk_shaped_glyph *gs,
                      fdk_color color)
{
    size_t n = fdk_font_shape(f, utf8, len, gs, 256, FDK_SHAPE_VISUAL);
    if (n == 0)
        return pen;
    return draw_glyph_run(cv, f, pen, y, gs, n, color);
}

/* Shape and lay out a non-ASCII run in 26.6 px, drawing it when cv is
 * given (NULL measures). Runs of up to 128 bytes shape in one pass, so
 * a ligature or kern pair is never split; longer text goes in chunks of
 * whole characters. With fallbacks, a chunk is cut where the font that
 * draws a character changes, and each stretch shapes with its font. */
static int shaped_run(fdk_canvas *cv, const fdk_font *font, int x266, int y,
                      const char *utf8, int len, fdk_color color)
{
    fdk_font *f = (fdk_font *)font;
    fdk_shaped_glyph gs[256];
    int pen = x266;
    int at = 0;
    bool fallback = f->n_fallback > 0 || f->system_fallback;
    while (at < len) {
        int end = chunk_end(utf8, at, len);
        if (fallback) {
            int start = at;
            fdk_font *cur = f;
            for (int p = at; p < end;) {
                const char *q = utf8 + p;
                uint32_t cp = utf8_next(&q, utf8 + end);
                int next = (int)(q - utf8);
                if (next <= p)
                    break;
                /* a default-ignorable character (variation selector,
                 * joiner, byte-order mark) has no glyph of its own: when
                 * the font in use does not map it, it is dropped rather
                 * than drawn from another font or as .notdef */
                if (fb_ignorable(cp) && !font_maps(cur, cp) && !font_maps(f, cp)) {
                    pen = shape_with(cv, cur, pen, y, utf8 + start, p - start, gs,
                                     color);
                    start = next;
                    p = next;
                    continue;
                }
                fdk_font *nf = font_for_cp(f, cp, cur,
                                           presentation_after(utf8, next, end));
                if (nf != cur) {
                    pen = shape_with(cv, cur, pen, y, utf8 + start, p - start, gs,
                                     color);
                    cur = nf;
                    start = p;
                }
                p = next;
            }
            pen = shape_with(cv, cur, pen, y, utf8 + start, end - start, gs, color);
            at = end;
            continue;
        }
        int take = end - at;
        size_t n = fdk_font_shape(f, utf8 + at, take, gs, 256, FDK_SHAPE_VISUAL);
        if (n == 0)
            break;
        pen = draw_glyph_run(cv, f, pen, y, gs, n, color);
        /* a chunk of 128 bytes is at most 128 glyphs: the shaper takes
         * all of it (it used to advance by the last glyph's cluster,
         * which a trailing mark — now in its base's cluster — turned
         * into a second draw of the mark) */
        at = end;
    }
    return pen;
}

/* Shape a logical-order run with the font's fallbacks but draw nothing:
 * the glyphs in order and, for each, the font that supplies it. A
 * layout engine draws the glyphs itself (grouped by font). Returns the
 * glyph count, or -1 when out is too small. */
/* Shape [start, stop) of utf8 with one font, in pieces of whole
 * characters of at most 256 bytes, and append the glyphs with their
 * font. False when out is too small. */
static bool shape_append(fdk_font *cur, const char *utf8, int start, int stop,
                         fdk_shaped_glyph *gs, fdk_shaped_glyph *out, const fdk_font **font_of,
                         size_t max, size_t *total)
{
    int at = start;
    while (at < stop) {
        int take = stop - at;
        if (take > 256)
            take = 256;
        while (take > 0 && at + take < stop &&
               (((unsigned char)utf8[at + take]) & 0xC0) == 0x80)
            take--;
        size_t n = fdk_font_shape(cur, utf8 + at, take, gs, 256, 0);
        if (*total + n > max)
            return false;
        for (size_t k = 0; k < n; k++) {
            out[*total + k] = gs[k];
            out[*total + k].cluster += (uint32_t)at;
            font_of[*total + k] = cur;
        }
        *total += n;
        at += take;
    }
    return true;
}

int fdk__shape_run(const fdk_font *font, const char *utf8, int len, fdk_shaped_glyph *out,
                   const fdk_font **font_of, size_t max)
{
    if (!font || !utf8 || len <= 0 || !out || !font_of)
        return 0;
    fdk_font *f = (fdk_font *)font;
    fdk_shaped_glyph gs[256];
    bool fallback = f->n_fallback > 0 || f->system_fallback;
    size_t total = 0;
    /* shape [start, stop) with one font and append the glyphs; -1 when
     * out is too small */
    int at = 0;
    while (at < len) {
        int end = chunk_end(utf8, at, len);
        int start = at;
        fdk_font *cur = f;
        for (int p = at; p < end;) {
            const char *q = utf8 + p;
            uint32_t cp = utf8_next(&q, utf8 + end);
            int next = (int)(q - utf8);
            if (next <= p)
                break;
            int flush_at = -1;
            fdk_font *next_font = cur;
            if (fallback) {
                if (fb_ignorable(cp) && !font_maps(cur, cp) && !font_maps(f, cp)) {
                    flush_at = p; /* dropped: the text before it is complete */
                } else {
                    fdk_font *nf = font_for_cp(f, cp, cur, presentation_after(utf8, next, end));
                    if (nf != cur) {
                        flush_at = p;
                        next_font = nf;
                    }
                }
            }
            if (flush_at >= 0) {
                /* the text before the change shapes with the font in use
                 * up to here */
                if (flush_at > start && !shape_append(cur, utf8, start, flush_at, gs, out,
                                                      font_of, max, &total))
                    return -1;
                start = flush_at;
                cur = next_font;
            }
            p = next;
        }
        if (end > start && !shape_append(cur, utf8, start, end, gs, out, font_of, max, &total))
            return -1;
        at = end;
    }
    return (int)total;
}

/* The vertical writing form of a character (the font's 'vert' or 'vrt2'
 * substitutions; for instance the full stop of a CJK script moves to
 * the top right of its box). False when the font has none for it: the
 * glyph and its advance are then unchanged. */
bool fdk__font_vertical_form(const fdk_font *font, const char *utf8, int len, uint32_t *gid,
                             int *advance)
{
    if (!font || !utf8 || len <= 0 || !gid || !advance || *gid == 0)
        return false;
    const fdk_font *f = font;
    uint32_t script = script_of_text(utf8, len);
    uint32_t cps[1] = { 0 };
    for (int k = 0; k < 2; k++) {
        fdk_shaped_glyph g;
        uint32_t tags[1], values[1] = { 1 };
        g.gid = *gid;
        g.x_advance = 0;
        g.x_offset = g.y_offset = 0;
        g.cluster = 0;
        tags[0] = k == 0 ? FDK_OT_TAG('v', 'e', 'r', 't') : FDK_OT_TAG('v', 'r', 't', '2');
        size_t n = fdk__otl_substitute(&f->sf, &g, 1, 1, cps, NULL, NULL, script, f->lang_tag,
                                       tags, values, 1);
        if (n != 1 || g.gid == *gid || g.gid >= f->sf.num_glyphs)
            continue;
        *gid = g.gid;
        *advance = advance_266(f, g.gid);
        return true;
    }
    return false;
}

int fdk_canvas_draw_shaped_266(fdk_canvas *cv, const fdk_font *font, int x266,
                               int y, const fdk_shaped_glyph *glyphs,
                               size_t n, fdk_color color)
{
    if (!cv || !font || (!glyphs && n))
        return x266;
    return draw_glyph_run(cv, (fdk_font *)font, x266, y, glyphs, n, color);
}

int fdk_canvas_draw_shaped(fdk_canvas *cv, const fdk_font *font, int x, int y,
                           const fdk_shaped_glyph *glyphs, size_t n,
                           fdk_color color)
{
    int pen = fdk_canvas_draw_shaped_266(cv, font, FDK_INT_TO_26_6(x), y,
                                         glyphs, n, color);
    return FDK_26_6_ROUND(pen);
}

int fdk_canvas_draw_text_266(fdk_canvas *cv, const fdk_font *font, int x266,
                             int y, const char *utf8, int len,
                             fdk_color color)
{
    if (!cv || !font || !utf8)
        return x266;
    if (len < 0)
        len = (int)strlen(utf8);
    if (len == 0)
        return x266;
    fdk_font *f = (fdk_font *)font;
    /* ASCII fast path: byte-wise drawing; anything else goes through the
     * shaper (harfbuzz when present, per-code-point fallback) — the input
     * is visual order by contract, so the direction is pinned LTR and
     * harfbuzz never reverses it again */
    bool ascii = true;
    for (const unsigned char *p = (const unsigned char *)utf8;
         p < (const unsigned char *)utf8 + len; p++) {
        if (*p >= 0x80) {
            ascii = false;
            break;
        }
    }
    if (!ascii)
        return shaped_run(cv, f, x266, y, utf8, len, color);
    const uint8_t *lut = text_table(color);
    const char *p = utf8;
    const char *end = utf8 + len;
    int pen = x266;
    uint32_t prev = 0xFFFFFFFFu;
    for (;;) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0)
            break;
        uint32_t gid = fdk__cmap_lookup(&f->sf, cp);
        if (gid >= f->sf.num_glyphs)
            gid = 0;
        if (prev != 0xFFFFFFFFu)
            pen += font_kern(f, prev, gid);
        draw_one(cv, f, pen, y, gid, 0, color, lut);
        pen += advance_266(f, gid);
        prev = gid;
    }
    return pen;
}

int fdk_canvas_draw_text(fdk_canvas *cv, const fdk_font *font, int x, int y,
                         const char *utf8, int len, fdk_color color)
{
    (void)fdk__record_text(cv, font, x, y, utf8, len, color);
    int pen = fdk_canvas_draw_text_266(cv, font, FDK_INT_TO_26_6(x), y, utf8,
                                       len, color);
    return FDK_26_6_ROUND(pen);
}

int fdk_text_width_266(const fdk_font *font, const char *utf8, int len)
{
    if (!font || !utf8)
        return 0;
    if (len < 0)
        len = (int)strlen(utf8);
    const fdk_font *f = font;
    bool ascii = true;
    for (const unsigned char *p = (const unsigned char *)utf8;
         p < (const unsigned char *)utf8 + len; p++) {
        if (*p >= 0x80) {
            ascii = false;
            break;
        }
    }
    if (!ascii)
        return shaped_run(NULL, f, 0, 0, utf8, len, 0);
    const char *p = utf8;
    const char *end = utf8 + len;
    int pen = 0;
    uint32_t prev = 0xFFFFFFFFu;
    for (;;) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0)
            break;
        uint32_t gid = fdk__cmap_lookup(&f->sf, cp);
        if (gid >= f->sf.num_glyphs)
            gid = 0;
        if (prev != 0xFFFFFFFFu)
            pen += font_kern(f, prev, gid);
        pen += advance_266(f, gid);
        prev = gid;
    }
    return pen;
}

int fdk_text_width(const fdk_font *font, const char *utf8, int len)
{
    return FDK_26_6_ROUND(fdk_text_width_266(font, utf8, len));
}

/* ------------------------------------------------------------ name table --- */

/* decode a UTF-16BE name record into ASCII-ish (for family/style display) */
static void name_utf16be(const uint8_t *s, uint16_t len, char *out,
                         size_t cap)
{
    size_t o = 0;
    for (uint16_t i = 0; i + 1 < len && o + 1 < cap; i += 2) {
        uint16_t u = fdk__be_u16(s + i);
        char c = '?';
        if (u < 0x80)
            c = (char)u;
        else if (u >= 0xA0 && u < 0x100)
            c = (char)u; /* Latin-1 supplement */
        out[o++] = c;
    }
    while (o > 0 && out[o - 1] == ' ')
        o--;
    out[o] = '\0';
}

/* family and style from a 'name' table */
static void font_names(const uint8_t *nm, uint32_t len, char *family,
                       size_t family_cap, char *style, size_t style_cap)
{
    family[0] = style[0] = '\0';
    if (!nm || len < 6)
        goto fallback;
    uint16_t count = fdk__be_u16(nm + 2);
    uint32_t str_off = fdk__be_u16(nm + 4);
    if ((size_t)count * 12 + 6 > len)
        goto fallback;
    int best_family = 0, best_style = 0;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *rec = nm + 6 + (size_t)i * 12;
        uint16_t platform = fdk__be_u16(rec), enc = fdk__be_u16(rec + 2);
        uint16_t lang = fdk__be_u16(rec + 4), name_id = fdk__be_u16(rec + 6);
        uint16_t slen = fdk__be_u16(rec + 8), off = fdk__be_u16(rec + 10);
        if (name_id != 1 && name_id != 2 && name_id != 16 && name_id != 17)
            continue;
        /* prefer (3,1) Windows Unicode English, then (1,0) Mac; the
         * typographic IDs 16/17 win over 1/2 */
        int pref = 0;
        if (platform == 3 && enc == 1 && lang == 0x0409u)
            pref = 5; /* Windows Unicode, English: best */
        else if (platform == 3 && enc == 1)
            pref = 3; /* Windows Unicode, any language */
        else if (platform == 1 && enc == 0)
            pref = 2; /* Mac Roman */
        if (!pref)
            continue;
        if (name_id >= 16)
            pref += 4;
        bool want_family = (name_id == 1 || name_id == 16);
        if ((want_family && pref <= best_family) ||
            (!want_family && pref <= best_style))
            continue;
        if (str_off + (uint32_t)off + slen > len)
            continue;
        const uint8_t *str = nm + str_off + off;
        char *dst = want_family ? family : style;
        size_t dcap = want_family ? family_cap : style_cap;
        if (platform == 3)
            name_utf16be(str, slen, dst, dcap);
        else
            snprintf(dst, dcap, "%.*s", slen < dcap * 2 ? slen : 0,
                      (const char *)str);
        if (want_family)
            best_family = pref;
        else
            best_style = pref;
    }
fallback:
    if (!family[0])
        snprintf(family, family_cap, "%s", "Unknown");
    if (!style[0])
        snprintf(style, style_cap, "%s", "Regular");
}

/* weight, italic flag and PANOSE family type from OS/2 (absent tables
 * leave *weight 0 and *pictorial false) */
static void font_os2(const uint8_t *os2, uint32_t len, int *weight,
                     bool *italic, bool *pictorial)
{
    *weight = 0;
    *italic = false;
    *pictorial = false;
    if (!os2 || len < 64)
        return;
    *weight = (int)fdk__be_u16(os2 + 4);
    *italic = (fdk__be_u16(os2 + 62) & 0x0001u) != 0; /* ITALIC bit */
    /* PANOSE family type at offset 32: 2 = text, 3-5 = pictorial */
    uint8_t family_type = os2[32];
    *pictorial = family_type >= 3 && family_type <= 5;
}

/* -------------------------------------------------------------- discovery --- */

typedef struct {
    char **paths;
    int n, cap;
} found_paths;

static void found_push(found_paths *f, const char *path)
{
    if (f->n == f->cap) {
        int cap = f->cap ? f->cap * 2 : 256;
        char **p = fdk__mem_grow(f->paths, (size_t)cap, sizeof(char *));
        if (!p)
            return;
        f->paths = p;
        f->cap = cap;
    }
    /* resolve symlinks first: the same face is often reachable through
     * /etc/alternatives and its real path, and counting it twice
     * inflates the font list */
#ifdef _WIN32
    char *real = _fullpath(NULL, path, 0);
#else
    char *real = realpath(path, NULL);
#endif
    const char *want = real ? real : path;
    for (int i = 0; i < f->n; i++)
        if (strcmp(f->paths[i], want) == 0) {
            free(real);
            return;
        }
    char *copy = strdup(want);
    if (copy)
        f->paths[f->n++] = copy;
    free(real);
}

static bool font_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return false;
    return strcasecmp(dot, ".ttf") == 0 || strcasecmp(dot, ".ttc") == 0 ||
           strcasecmp(dot, ".otf") == 0 || strcasecmp(dot, ".otc") == 0;
}

static void scan_dir(const char *dir, found_paths *f, int depth)
{
    if (depth > 6 || f->n >= 4096)
        return;
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    char path[1024];
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >=
            sizeof(path))
            continue;
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            scan_dir(path, f, depth + 1);
        } else if (S_ISREG(st.st_mode) && font_ext(e->d_name)) {
            found_push(f, path);
        }
    }
    closedir(d);
}

static void discover(found_paths *f)
{
    memset(f, 0, sizeof(*f));
    /* FDK_FONT_PATH overrides first, then the standard locations.
     * FDK_NO_SYSTEM_FONTS=1 stops after the override: hermetic runs
     * (self-tests, CI) see exactly the fonts they shipped. */
    const char *only = getenv("FDK_NO_SYSTEM_FONTS");
    const char *env = getenv("FDK_FONT_PATH");
    if (env && *env) {
        char *copy = strdup(env);
        if (copy) {
            for (char *tok = copy, *next; tok; tok = next) {
#ifdef _WIN32
                next = strchr(tok, ';'); /* drive letters keep their ':' */
#else
                next = strchr(tok, ':');
#endif
                if (next)
                    *next++ = '\0';
                if (*tok)
                    scan_dir(tok, f, 0);
            }
            free(copy);
        }
    }
    if (only && strcmp(only, "0") != 0)
        return; /* the override is the whole world */
    char dir[512];
#ifdef _WIN32
    /* the system font store; Segoe UI and the rest live here */
    const char *windir = getenv("WINDIR");
    if (!windir || !*windir)
        windir = getenv("SystemRoot");
    if (!windir || !*windir)
        windir = "C:\\Windows";
    snprintf(dir, sizeof(dir), "%s/Fonts", windir);
    scan_dir(dir, f, 0);
    /* per-user installs (Windows 10+) */
    const char *local = getenv("LOCALAPPDATA");
    if (local && *local) {
        snprintf(dir, sizeof(dir), "%s/Microsoft/Windows/Fonts", local);
        scan_dir(dir, f, 0);
    }
#endif
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(dir, sizeof(dir), "%s/.fonts", home);
        scan_dir(dir, f, 0);
        snprintf(dir, sizeof(dir), "%s/.local/share/fonts", home);
        scan_dir(dir, f, 0);
    }
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        snprintf(dir, sizeof(dir), "%s/fonts", xdg);
        scan_dir(dir, f, 0);
    }
    scan_dir("/usr/share/fonts", f, 0);
    scan_dir("/usr/local/share/fonts", f, 0);
    const char *data_dirs = getenv("XDG_DATA_DIRS");
    if (data_dirs && *data_dirs) {
        char *copy = strdup(data_dirs);
        if (copy) {
            for (char *tok = copy, *next; tok; tok = next) {
                next = strchr(tok, ':');
                if (next)
                    *next++ = '\0';
                if (!*tok)
                    continue;
                snprintf(dir, sizeof(dir), "%s/fonts", tok);
                scan_dir(dir, f, 0);
            }
            free(copy);
        }
    }
}

/* read one table of a font file without loading the file (the name table
 * of a big CJK font sits megabytes into the file) */
static uint8_t *read_table(FILE *fp, uint32_t tag, uint32_t *len_out)
{
    uint8_t hdr[12];
    if (fseek(fp, 0, SEEK_SET) != 0 || fread(hdr, 1, sizeof(hdr), fp) !=
                                          sizeof(hdr))
        return NULL;
    long dir = 0;
    if (fdk__be_u32(hdr) == 0x74746366u) { /* 'ttcf': face 0 */
        uint8_t off[4];
        if (fread(off, 1, 4, fp) != 4)
            return NULL;
        dir = (long)fdk__be_u32(off);
        if (dir <= 0 || fseek(fp, dir, SEEK_SET) != 0 ||
            fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
            return NULL;
    }
    uint16_t num = fdk__be_u16(hdr + 4);
    if ((uint32_t)num > 4096)
        return NULL;
    for (uint16_t i = 0; i < num; i++) {
        uint8_t e[16];
        if (fseek(fp, dir + 12 + 16L * i, SEEK_SET) != 0 ||
            fread(e, 1, sizeof(e), fp) != sizeof(e))
            return NULL;
        if (fdk__be_u32(e) != tag)
            continue;
        uint32_t off = fdk__be_u32(e + 8), len = fdk__be_u32(e + 12);
        if (len > 64u * 1024u * 1024u || fseek(fp, (long)off, SEEK_SET) != 0)
            return NULL;
        uint8_t *buf = malloc(len ? len : 1);
        if (!buf)
            return NULL;
        if (fread(buf, 1, len, fp) != len) {
            free(buf);
            return NULL;
        }
        *len_out = len;
        return buf;
    }
    return NULL;
}

/* one font file's metadata (shared by the enumerate walk and the
 * default-font fast path); false when the name table is unusable */
static bool font_info_from_path(const char *path, fdk_font_info *info)
{
    memset(info, 0, sizeof(*info));
    char family[96] = "", style[32] = "";
    FILE *fp = fopen(path, "rb");
    if (fp) {
        uint32_t len;
        uint8_t *nm = read_table(fp, 0x6E616D65u /* 'name' */, &len);
        if (nm) {
            font_names(nm, len, family, sizeof(family), style, sizeof(style));
            free(nm);
        }
        uint8_t *os2 = read_table(fp, 0x4F532F32u /* 'OS/2' */, &len);
        if (os2) {
            font_os2(os2, len, &info->weight, &info->italic_face,
                     &info->pictorial);
            free(os2);
        }
        fclose(fp);
    }
    snprintf(info->path, sizeof(info->path), "%s", path);
    snprintf(info->family, sizeof(info->family), "%s",
             family[0] ? family : "Unknown");
    snprintf(info->style, sizeof(info->style), "%s",
             style[0] ? style : "Regular");
    return family[0] != '\0';
}

int fdk_font_enumerate(fdk_font_info *out, int max_out)
{
    found_paths f;
    discover(&f);
    int total = f.n;
    int fill = max_out < f.n ? max_out : f.n;
    for (int i = 0; i < fill; i++) {
        fdk_font_info *info = out ? &out[i] : NULL;
        if (info)
            font_info_from_path(f.paths[i], info);
    }
    for (int i = 0; i < f.n; i++)
        free(f.paths[i]);
    free(f.paths);
    return total;
}

/* ------------------------------------------------------------- public API --- */

/* the advance of every glyph in 26.6 px at the current size and, for
 * a variable font, the current coordinates (HVAR) */
static void font_advances(fdk_font *f)
{
    int64_t mult = otl_scale_at((int)(f->px * 64.0 + 0.5), f->sf.units_per_em).mult;
    for (uint32_t gid = 0; gid < f->sf.num_glyphs; gid++) {
        /* a glyph of the selected bitmap strike advances by its bitmap's
         * advance (in the strike's pixels), as FreeType reports it */
        fdk_sbit_metrics bm;
        if (f->sbit >= 0 && fdk__sbit_metrics(&f->sf, &f->strike, gid, &bm) && bm.adv) {
            double sx = f->px / f->strike.ppem_x * f->strike.scale_x;
            f->adv[gid] = (int)(bm.adv * 64.0 * sx + 0.5);
            continue;
        }
        uint32_t idx =
            gid < f->sf.num_hmetrics ? gid : (uint32_t)f->sf.num_hmetrics - 1;
        uint16_t aw = fdk__be_u16(f->sf.hmtx + (size_t)idx * 4);
        /* the HVAR delta rounds to whole font units before it scales, as
         * HarfBuzz applies it (the reference of the variable font test) */
        double delta = fdk__var_hvar(f->var, (uint16_t)gid);
        double units = (double)aw + (delta >= 0 ? floor(delta + 0.5) : ceil(delta - 0.5));
        /* scaled as HarfBuzz scales an advance: through its truncated
         * fixed-point multiplier, rounded half up */
        f->adv[gid] = otl_em_scale((int32_t)units, mult);
    }
}

/* a variable font away from its default coordinates */
static bool var_active(const fdk_font *f)
{
    return f->var && f->var->active;
}

/* vmtx's advance of a glyph (font units): the glyph's long metric, the
 * last long metric for the glyphs past them, and units per em / 2
 * without any, as HarfBuzz reads the table; false without a vmtx */
static bool vmtx_advance(const fdk_sfnt *sf, uint32_t gid, int32_t *adv)
{
    if (!sf->vmtx || sf->vmtx_len < 4)
        return false;
    uint32_t n = sf->num_vmetrics;
    if (gid < n) {
        *adv = fdk__be_u16(sf->vmtx + gid * 4);
        return true;
    }
    if (n) {
        *adv = fdk__be_u16(sf->vmtx + (n - 1) * 4);
        return true;
    }
    *adv = sf->units_per_em / 2;
    return true;
}

/* vmtx's top side bearing of a glyph: the long metric's, or the short
 * one after the long metrics; false when the table has none for it */
static bool vmtx_tsb(const fdk_sfnt *sf, uint32_t gid, int32_t *tsb)
{
    if (!sf->vmtx)
        return false;
    uint32_t n = sf->num_vmetrics;
    if (gid < n) {
        *tsb = fdk__be_i16(sf->vmtx + gid * 4 + 2);
        return true;
    }
    uint32_t at = 4u * n + 2u * (gid - n);
    if (gid - n > (sf->vmtx_len - 4u * n) / 2 || at + 2 > sf->vmtx_len)
        return false;
    *tsb = fdk__be_i16(sf->vmtx + at);
    return true;
}

/* VORG's vertical origin of a glyph: its own, else the default; false
 * without a VORG */
static bool vorg_y(const fdk_sfnt *sf, uint32_t gid, int32_t *y)
{
    if (!sf->vorg || sf->vorg_len < 8)
        return false;
    uint32_t n = fdk__be_u16(sf->vorg + 6);
    if (n > (sf->vorg_len - 8) / 4)
        return false;
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint16_t g = fdk__be_u16(sf->vorg + 8 + 4 * mid);
        if (g < gid)
            lo = mid + 1;
        else if (g > gid)
            hi = mid;
        else {
            *y = fdk__be_i16(sf->vorg + 8 + 4 * mid + 2);
            return true;
        }
    }
    *y = fdk__be_i16(sf->vorg + 4);
    return true;
}

/* a delta rounds to whole font units, away from zero at one half */
static double round_units(double d)
{
    return d >= 0 ? floor(d + 0.5) : ceil(d - 0.5);
}

int fdk__font_v_advance_266(const fdk_font *f, uint32_t gid)
{
    if (gid >= f->sf.num_glyphs)
        gid = 0;
    int64_t mult = otl_scale_at((int)(f->px * 64.0 + 0.5), f->sf.units_per_em).mult;
    int32_t adv;
    if (vmtx_advance(&f->sf, gid, &adv)) {
        /* the VVAR delta rounds to whole font units before it scales, as
         * the HVAR delta does */
        adv += (int32_t)round_units(fdk__var_vvar_advance(f->var, (uint16_t)gid));
        return -otl_em_scale(adv, mult);
    }
    /* without vmtx: the height of the horizontal extents, downwards */
    return -(f->asc266 + f->desc266);
}

int fdk__font_v_origin_266(const fdk_font *f, uint32_t gid, int *x266)
{
    if (gid >= f->sf.num_glyphs)
        gid = 0;
    const fdk_sfnt *sf = &f->sf;
    int64_t mult = otl_scale_at((int)(f->px * 64.0 + 0.5), sf->units_per_em).mult;
    *x266 = f->adv[gid] / 2;
    int32_t y;
    if (vorg_y(sf, gid, &y)) {
        bool has = false;
        double delta = fdk__var_vvar_vorg(f->var, (uint16_t)gid, &has);
        /* the origin scales as a float and rounds once, as HarfBuzz
         * scales it (the delta is not rounded to font units) */
        double units = (double)y + delta;
        return (int)(units * f->px * 64.0 / sf->units_per_em + (units >= 0 ? 0.5 : -0.5));
    }
    int32_t box[4];
    int32_t tsb;
    bool has = false;
    double tsb_delta = fdk__var_vvar_tsb(f->var, (uint16_t)gid, &has);
    if (font_extents(sf, (uint16_t)gid, box, (fdk_font *)f) && vmtx_tsb(sf, gid, &tsb)) {
        /* the top of the glyph's extent (scaled and rounded) and the top
         * side bearing with its delta */
        int top = otl_em_scale(box[3], mult);
        tsb += (int32_t)round_units(tsb_delta);
        return top + otl_em_scale(tsb, mult);
    }
    (void)has;
    /* nothing to go by: the ascender */
    return f->asc266;
}

/* the line metrics at the font's size: the hhea values with the MVAR
 * deltas of the coordinates ('hasc', 'hdsc' and 'hlgp' adjust the
 * ascent, the descent and the line gap as HarfBuzz and FreeType apply
 * them, whatever table the values came from) */
static void font_line_metrics(fdk_font *f)
{
    double asc = f->sf.ascender, desc = -f->sf.descender, gap = f->sf.line_gap;
    if (f->var) {
        asc += fdk__var_metric(f->var, FDK_OT_TAG('h', 'a', 's', 'c'));
        desc -= fdk__var_metric(f->var, FDK_OT_TAG('h', 'd', 's', 'c'));
        gap += fdk__var_metric(f->var, FDK_OT_TAG('h', 'l', 'g', 'p'));
    }
    double s64 = f->scale * 64.0;
    f->asc = (int)(f->scale * asc + 0.5);
    f->desc = (int)(f->scale * desc + 0.5);
    f->lineh = f->asc + f->desc + (int)(f->scale * gap + 0.5);
    if (f->lineh < f->px / 2)
        f->lineh = (int)(f->px + 0.5); /* fonts with bad metrics */
    f->asc266 = (int)(s64 * asc + 0.5);
    f->desc266 = (int)(s64 * desc + 0.5);
    f->lineh266 = f->asc266 + f->desc266 + (int)(s64 * gap + 0.5);
    if (f->lineh266 < (int)(f->px * 32.0))
        f->lineh266 = (int)(f->px * 64.0 + 0.5);
}

/* The embedded bitmap strike a font's size selects, as FreeType's size
 * request does: a font with outlines takes a strike only at exactly its
 * pixel size (rounded), a bitmap-only font the strike nearest its size
 * (the larger one on a tie); none away from a variable font's default
 * coordinates. The decoded bitmaps of the previous strike are dropped. */
static void font_pick_strike(fdk_font *f)
{
    if (f->scache)
        for (int k = 0; k < FDK_SBIT_CACHE; k++) {
            free(f->scache->cov[k]);
            f->scache->cov[k] = NULL;
            f->scache->gid[k] = 0;
        }
    f->sbit = -1;
    memset(&f->strike, 0, sizeof(f->strike));
    if (!f->sbit_on || !f->sf.eblc || var_active(f))
        return;
    fdk_sbit_strike strikes[64];
    int n = fdk__sbit_strikes(&f->sf, strikes, 64);
    int px = (int)(f->px + 0.5);
    bool outlines = (f->sf.glyf && f->sf.loca) || f->sf.cff;
    int best = -1;
    long best_dist = 0;
    for (int i = 0; i < n; i++) {
        if (outlines) {
            if (strikes[i].ppem_x == px && strikes[i].ppem_y == px) {
                best = i;
                break;
            }
            continue;
        }
        long dist = (long)strikes[i].ppem_y - px;
        if (dist < 0)
            dist = -dist;
        if (best < 0 || dist < best_dist ||
            (dist == best_dist && strikes[i].ppem_y > strikes[best].ppem_y))
            best = i, best_dist = dist;
    }
    if (best < 0)
        return;
    f->sbit = best;
    f->strike = strikes[best];
}

static int font_apply_size(fdk_font *f, double px)
{
    if (!(px >= 2.0 && px <= 2048.0)) {
        fdk__set_error("font: pixel height %.2f out of range (2..2048)", px);
        return -1;
    }
    f->px = px;
    f->scale = px / f->sf.units_per_em;
    font_line_metrics(f);
    font_clear_cache(f);
    font_pick_strike(f);

    /* one advance table per size: layout never touches hmtx again */
    int *adv = fdk__mem_grow(f->adv, (size_t)f->sf.num_glyphs,
                             sizeof(int));
    if (!adv) {
        fdk__set_error("font: out of memory");
        return -1;
    }
    f->adv = adv;
    font_advances(f);
    fdk__zones_init(&f->zones, &f->sf, f->scale);
    return 0;
}

static fdk_font *font_from_data(uint8_t *data, size_t size, const char *path, int face_index, double px);
static uint32_t lang_tag_of(const char *bcp47);

fdk_font *fdk_font_load_px(const char *path, int face_index, double px)
{
    if (!path || !*path) {
        fdk__set_error("font: no path given");
        return NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fdk__set_error("font: cannot open %s", path);
        return NULL;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || (unsigned long)size > 64u * 1024u * 1024u) {
        fdk__set_error("font: %s has a bad size", path);
        fclose(fp);
        return NULL;
    }
    uint8_t *data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, fp) != (size_t)size) {
        fdk__set_error("font: cannot read %s", path);
        free(data);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    return font_from_data(data, (size_t)size, path, face_index, px);
}

/* a font read into memory (owned here): parse it and set it up */
static fdk_font *font_from_data(uint8_t *data, size_t size, const char *path, int face_index, double px)
{
    fdk_font *f = calloc(1, sizeof(*f));
    fdk_cached_glyph *cache = calloc(FDK_FONT_CACHE, sizeof(*cache));
    if (!f || !cache) {
        fdk__set_error("font: out of memory");
        free(cache);
        free(f);
        free(data);
        return NULL;
    }
    f->cache = cache;
    f->grid_fit = true;
    f->system_fallback = true;
    f->sbit_on = true;
    f->lang_tag = lang_tag_of("");
    f->face = face_index;
    if (fdk__sfnt_parse(&f->sf, data, (size_t)size, face_index) != 0) {
        free(data);
        free(cache);
        free(f);
        return NULL;
    }
    f->data = data;
    /* a variable font keeps its axis state next to the tables */
    fdk_var *var = malloc(sizeof *var);
    if (var) {
        if (fdk__var_open(var, &f->sf)) {
            f->var = var;
            f->sf.var = var;
        } else {
            free(var);
        }
    }
    {
        char family[96] = "", style[32] = "";
        uint32_t len = 0;
        /* two statements on purpose: the table length is an out
         * parameter, and the order of two arguments is unspecified */
        const uint8_t *nm =
            fdk__find_table(&f->sf, 0x6E616D65u /* 'name' */, &len);
        font_names(nm, len, family, sizeof(family), style, sizeof(style));
        snprintf(f->family, sizeof(f->family), "%s", family);
        snprintf(f->style, sizeof(f->style), "%s", style);
    }
    snprintf(f->path, sizeof(f->path), "%s", path);
    if (font_apply_size(f, px) != 0) {
        fdk_font_destroy(f);
        return NULL;
    }
    return f;
}

fdk_font *fdk_font_load_mem(const void *data, size_t size, int face_index, double px)
{
    if (!data || !size || size > 64u * 1024u * 1024u) {
        fdk__set_error("font: %s", data || size ? "the font data is too large" : "no font data");
        return NULL;
    }
    uint8_t *copy = malloc(size);
    if (!copy) {
        fdk__set_error("font: out of memory");
        return NULL;
    }
    memcpy(copy, data, size);
    return font_from_data(copy, size, "<memory>", face_index, px);
}

fdk_font *fdk_font_load(const char *path, int face_index, int pixel_height)
{
    return fdk_font_load_px(path, face_index, pixel_height);
}

/* Families that render symbols, not prose. Picked blindly by directory
 * order they once turned every letter into random glyphs. */
static const char *fdk_non_text_families[] = {
    "Emoji", "Symbol", "Dingbat", "Wingding", "Icon", "Ornament", "Music",
    "Chess", "Braille", "Sign", "Webding", "Ancient", "Aegean", NULL,
};

static bool font_is_text_font(const fdk_font_info *info)
{
    for (int i = 0; fdk_non_text_families[i]; i++)
        if (strstr(info->family, fdk_non_text_families[i]) ||
            strstr(info->style, fdk_non_text_families[i]))
            return false;
    return !info->pictorial;
}

/* --------------------------------------------------------- language systems --- */

/* BCP 47 language tags and the OpenType language system tags fonts
 * register (the OpenType registered list; checked against
 * libharfbuzz's own mapping in the layout regression). The script-less
 * tag of a language with several scripts is the one its script
 * lists first; zh-Hans and zh-Hant pick the Chinese script. */
static const struct {
    const char *bcp47;
    uint32_t tag;
} lang_tags[] = {
    { "az", 0x415A4520u },   { "be", 0x42454C20u },   { "bg", 0x42475220u },
    { "bn", 0x42454E20u },   { "br", 0x42524520u },   { "bs", 0x424F5320u },
    { "ca", 0x43415420u },   { "cs", 0x43535920u },   { "cu", 0x43534C20u },
    { "cy", 0x57454C20u },   { "da", 0x44414E20u },   { "de", 0x44455520u },
    { "el", 0x454C4C20u },   { "en", 0x454E4720u },   { "eo", 0x4E544F20u },
    { "es", 0x45535020u },   { "et", 0x45544920u },   { "eu", 0x45555120u },
    { "fa", 0x46415220u },   { "fi", 0x46494E20u },   { "fr", 0x46524120u },
    { "ga", 0x49524920u },   { "gl", 0x47414C20u },   { "gu", 0x47554A20u },
    { "ha", 0x48415520u },   { "he", 0x49575220u },   { "hi", 0x48494E20u },
    { "hr", 0x48525620u },   { "hu", 0x48554E20u },   { "hy", 0x48594520u },
    { "is", 0x49534C20u },   { "it", 0x49544120u },   { "ja", 0x4A414E20u },
    { "kk", 0x4B415A20u },   { "km", 0x4B484D20u },   { "kn", 0x4B414E20u },
    { "ko", 0x4B4F5220u },   { "lt", 0x4C544820u },   { "lv", 0x4C564920u },
    { "mk", 0x4D4B4420u },   { "ml", 0x4D414C20u },   { "mr", 0x4D415220u },
    { "ms", 0x4D4C5920u },   { "mt", 0x4D545320u },   { "ne", 0x4E455020u },
    { "nl", 0x4E4C4420u },   { "no", 0x4E4F5220u },   { "pa", 0x50414E20u },
    { "pl", 0x504C4B20u },   { "pt", 0x50544720u },   { "ro", 0x524F4D20u },
    { "ru", 0x52555320u },   { "sa", 0x53414E20u },   { "sk", 0x534B5920u },
    { "sl", 0x534C5620u },   { "sq", 0x53514920u },   { "sr", 0x53524220u },
    { "sv", 0x53564520u },   { "sw", 0x53574B20u },   { "ta", 0x54414D20u },
    { "te", 0x54454C20u },   { "th", 0x54484120u },   { "tr", 0x54524B20u },
    { "tt", 0x54415420u },   { "uk", 0x554B5220u },   { "ur", 0x55524420u },
    { "uz", 0x555A4220u },   { "vi", 0x56495420u },   { "wa", 0x574C4E20u },
    { "zh-Hans", 0x5A485320u }, { "zh-Hant", 0x5A485420u },
    { "zh-Hant-HK", 0x5A484820u },
};

static uint32_t lang_tag_of(const char *bcp47)
{
    if (!bcp47 || !*bcp47)
        return 0;
    for (size_t i = 0; i < sizeof lang_tags / sizeof lang_tags[0]; i++) {
        const char *a = bcp47, *b = lang_tags[i].bcp47;
        while (*a && *b) {
            char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
            char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
            if (ca != cb)
                break;
            a++, b++;
        }
        /* the whole tag, or a region subtag after it ("mk-MK") */
        if (!*b && (*a == '\0' || *a == '-'))
            return lang_tags[i].tag;
    }
    return 0; /* not in the list: the font's default language system */
}

bool fdk_font_set_language(fdk_font *font, const char *language)
{
    if (!font) {
        fdk__set_error("font: no font");
        return false;
    }
    if (language && strlen(language) >= sizeof(font->language)) {
        fdk__set_error("font: language tag too long");
        return false;
    }
    snprintf(font->language, sizeof(font->language), "%s", language ? language : "");
    font->lang_tag = lang_tag_of(font->language);
    font_clear_cache(font);
    return true;
}

const char *fdk_font_language(const fdk_font *font)
{
    return font ? font->language : "";
}

/* -------------------------------------------------------- variable fonts --- */

int fdk_font_variation_axes(const fdk_font *font, fdk_variation_axis *out, int cap)
{
    if (!font || !font->var || !out || cap <= 0)
        return 0;
    return fdk__var_axes(font->var, out, cap);
}

bool fdk_font_set_variation(fdk_font *font, uint32_t tag, double value)
{
    if (!font) {
        fdk__set_error("font: no font");
        return false;
    }
    if (!font->var || !fdk__var_set(font->var, tag, value)) {
        fdk__set_error("font: no such axis");
        return false;
    }
    font_line_metrics(font);
    font_pick_strike(font);
    font_advances(font);
    font_clear_cache(font);
    return true;
}

double fdk_font_variation(const fdk_font *font, uint32_t tag)
{
    if (!font || !font->var)
        return NAN;
    fdk_variation_axis axes[FDK_VAR_AXES_MAX];
    int n = fdk__var_axes(font->var, axes, FDK_VAR_AXES_MAX);
    for (int i = 0; i < n; i++)
        if (axes[i].tag == tag)
            return axes[i].value;
    return NAN;
}

int fdk_font_named_instances(const fdk_font *font, fdk_named_instance *out, int cap)
{
    if (!font || !font->var || !out || cap <= 0)
        return 0;
    int n = fdk__var_instances(font->var, out, cap);
    for (int i = 0; i < n; i++)
        fdk__var_instance_name(font->var, &font->sf, i, out[i].name, sizeof(out[i].name));
    return n;
}

bool fdk_font_set_named_instance(fdk_font *font, int index)
{
    if (!font) {
        fdk__set_error("font: no font");
        return false;
    }
    if (!font->var || !fdk__var_set_instance(font->var, index)) {
        fdk__set_error("font: no such instance");
        return false;
    }
    font_line_metrics(font);
    font_pick_strike(font);
    font_advances(font);
    font_clear_cache(font);
    return true;
}

/* --------------------------------------------------------- font fallback --- */

#ifdef FDK_HAVE_THREADS
static mtx_t fb_lock;
static fdk_once_flag fb_once = FDK_ONCE_FLAG_INIT;

static void fb_lock_init(void)
{
    mtx_init(&fb_lock, mtx_plain);
}

static void fb_enter(void)
{
    FDK_ONCE(&fb_once, fb_lock_init);
    mtx_lock(&fb_lock);
}

static void fb_leave(void)
{
    mtx_unlock(&fb_lock);
}
#else
static void fb_enter(void)
{
}

static void fb_leave(void)
{
}
#endif

/* The scripts a font file is probed for. A file is read once per
 * process, when a character first needs a script no loaded font covers;
 * the probe keeps the script bits and frees the data, and only a file
 * that covers the character at hand is loaded and kept. */
enum {
    FB_LATIN = 1u << 0,
    FB_GREEK = 1u << 1,
    FB_CYRILLIC = 1u << 2,
    FB_HEBREW = 1u << 3,
    FB_ARABIC = 1u << 4,
    FB_DEVANAGARI = 1u << 5,
    FB_INDIC = 1u << 6,
    FB_CJK = 1u << 7,
    FB_EMOJI = 1u << 8,
    FB_SYMBOL = 1u << 9
};

static const struct {
    uint32_t lo, hi, bit;
} fb_ranges[] = {
    {0x0000, 0x024F, FB_LATIN},       {0x1E00, 0x1EFF, FB_LATIN},
    {0x0370, 0x03FF, FB_GREEK},       {0x1F00, 0x1FFF, FB_GREEK},
    {0x0400, 0x052F, FB_CYRILLIC},    {0x0530, 0x058F, 0}, /* Armenian */
    {0x0590, 0x05FF, FB_HEBREW},      {0x0600, 0x06FF, FB_ARABIC},
    {0x0750, 0x077F, FB_ARABIC},      {0x08A0, 0x08FF, FB_ARABIC},
    {0xFB50, 0xFDFF, FB_ARABIC},      {0xFE70, 0xFEFF, FB_ARABIC},
    {0x0900, 0x097F, FB_DEVANAGARI},  {0x0980, 0x0BFF, FB_INDIC},
    {0x0C00, 0x0DFF, FB_INDIC},       {0x0E00, 0x0EFF, FB_INDIC}, /* Thai, Lao */
    {0x0F00, 0x0FFF, FB_INDIC},       /* Tibetan */
    {0x1000, 0x109F, FB_INDIC},       /* Myanmar */
    {0x1780, 0x17FF, FB_INDIC},       /* Khmer */
    {0x10A0, 0x10FF, 0},              /* Georgian */
    {0x1100, 0x11FF, FB_CJK},         /* Hangul jamo */
    {0x1800, 0x18AF, 0},              /* Mongolian */
    {0x2000, 0x206F, FB_SYMBOL},      {0x20A0, 0x20CF, FB_SYMBOL},
    {0x2100, 0x2BFF, FB_SYMBOL},      {0x2E80, 0x2FDF, FB_CJK},
    {0x3000, 0x30FF, FB_CJK},         {0x3130, 0x318F, FB_CJK},
    {0x31C0, 0x31EF, FB_CJK},         {0x3400, 0x4DBF, FB_CJK},
    {0x4E00, 0x9FFF, FB_CJK},         {0xA960, 0xA97F, FB_CJK},
    {0xAC00, 0xD7FF, FB_CJK},         {0xF900, 0xFAFF, FB_CJK},
    {0xFE30, 0xFE4F, FB_CJK},         {0xFF00, 0xFFEF, FB_CJK},
    {0x20000, 0x3FFFF, FB_CJK},       {0x1F100, 0x1F2FF, FB_EMOJI},
    {0x1F300, 0x1F5FF, FB_EMOJI},     {0x1F600, 0x1F64F, FB_EMOJI},
    {0x1F650, 0x1F67F, FB_EMOJI},     {0x1F680, 0x1F6FF, FB_EMOJI},
    {0x1F900, 0x1F9FF, FB_EMOJI},     {0x1FA00, 0x1FBFF, FB_EMOJI},
    {0x1F000, 0x1F0FF, FB_SYMBOL},    {0x1F700, 0x1F8FF, FB_SYMBOL},
};

/* the bit a code point is looked up under; 0 tries every text file */
static uint32_t fb_bit(uint32_t cp)
{
    for (size_t i = 0; i < sizeof fb_ranges / sizeof fb_ranges[0]; i++)
        if (cp >= fb_ranges[i].lo && cp <= fb_ranges[i].hi)
            return fb_ranges[i].bit;
    return 0;
}

/* the characters each bit is probed with */
static const struct {
    uint32_t cp, bit;
} fb_probes[] = {
    {'A', FB_LATIN},         {0x00E9, FB_LATIN},        {0x0151, FB_LATIN},
    {0x03B1, FB_GREEK},      {0x0430, FB_CYRILLIC},     {0x05D0, FB_HEBREW},
    {0x0627, FB_ARABIC},     {0x0915, FB_DEVANAGARI},   {0x0995, FB_INDIC},
    {0x0E01, FB_INDIC},      {0x0F40, FB_INDIC},        {0x1000, FB_INDIC},
    {0x1780, FB_INDIC},      {0x4E2D, FB_CJK},          {0x3042, FB_CJK},
    {0xAC00, FB_CJK},        {0x1F600, FB_EMOJI},       {0x2192, FB_SYMBOL},
    {0x20AC, FB_SYMBOL},
};

typedef struct {
    char path[512];
    char family[96], style[32];
    int weight; /* OS/2 usWeightClass, 0 unknown */
    uint32_t mask; /* the scripts the file covers */
    bool probed;
    bool text;   /* a text face, not symbols or emoji */
    bool colour; /* a colour glyph for the emoji probe */
} fb_file;

/* at most this many system fonts stay loaded (memory is bounded) */
#define FB_MAX_LOADED 32

/* code points no system font covers (bit 31: asked for colour) */
#define FB_NONE_MAX 256

static struct {
    bool known; /* the system's font files were listed */
    fb_file *files;
    int n_files;
    fdk_font *loaded[FB_MAX_LOADED];
    bool colour[FB_MAX_LOADED]; /* has colour emoji */
    int n_loaded;
    uint32_t none[FB_NONE_MAX];
    int n_none;
} fb_sys;

static bool fb_known_none(uint32_t cp, bool colour)
{
    uint32_t key = cp | (colour ? 0x80000000u : 0u);
    for (int i = 0; i < fb_sys.n_none; i++)
        if (fb_sys.none[i] == key)
            return true;
    return false;
}

static void fb_remember_none(uint32_t cp, bool colour)
{
    if (fb_sys.n_none < FB_NONE_MAX)
        fb_sys.none[fb_sys.n_none++] = cp | (colour ? 0x80000000u : 0u);
}

/* does a bitmap strike hold a colour image for the glyph? */
static bool fb_colour_glyph(const fdk_sfnt *sf, uint32_t gid)
{
    const uint8_t *loc = sf->cblc;
    if (!loc || !sf->cbdt || sf->cblc_len < 8)
        return false;
    uint32_t count = fdk__be_u32(loc + 4);
    if (count > (sf->cblc_len - 8) / 48)
        return false;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *strike = loc + 8 + i * 48;
        if (gid >= fdk__be_u16(strike + 40) && gid <= fdk__be_u16(strike + 42) &&
            strike[45])
            return true;
    }
    return false;
}

/* one code point as UTF-8 (1 to 4 bytes) */
static size_t utf8_put(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | cp >> 6);
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | cp >> 12);
        out[1] = (char)(0x80 | (cp >> 6 & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | cp >> 18);
    out[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    out[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* the glyph the font draws for the code point, 0 when it has none */
static bool font_maps(const fdk_font *f, uint32_t cp)
{
    uint32_t gid = fdk__cmap_lookup(&f->sf, cp);
    return gid != 0 && gid < f->sf.num_glyphs;
}

/* the tables the probe reads: the header tables the parser needs, the
 * character map, the names and the colour bitmaps */
static bool fb_wanted(uint32_t tag)
{
    return tag == 0x68656164u /* head */ || tag == 0x6D617870u /* maxp */ ||
           tag == 0x68686561u /* hhea */ || tag == 0x636D6170u /* cmap */ ||
           tag == 0x6E616D65u /* name */ || tag == 0x4F532F32u /* OS/2 */ ||
           tag == 0x43424C43u /* CBLC */ || tag == 0x43424454u /* CBDT */;
}

static bool fb_read_at(FILE *fp, uint8_t *data, size_t size, uint32_t off,
                       uint32_t len)
{
    if (len == 0 || off > size || len > size - off)
        return true; /* outside the file: the parser rejects it */
    return fseek(fp, (long)off, SEEK_SET) == 0 &&
           fread(data + off, 1, len, fp) == len;
}

/* Read a font file once: the scripts it covers, whether it is a text
 * face and whether it has colour emoji. Only the tables the probe
 * needs are read (a CJK font's outlines stay on disk); the data is
 * released again, and a file is loaded for good only when it is
 * chosen. */
static void fb_probe(fb_file *file)
{
    file->probed = true;
    FILE *fp = fopen(file->path, "rb");
    if (!fp)
        return;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || (unsigned long)size > 64u * 1024u * 1024u) {
        fclose(fp);
        return;
    }
    /* zeroed: the tables left on disk read as zeros, never as a
     * previous file's bytes */
    uint8_t *data = calloc(1, (size_t)size);
    if (!data) {
        fclose(fp);
        return;
    }
    /* the table directory: at the start, or where a collection's first
     * face says */
    uint32_t dir = 0;
    bool ok = fread(data, 1, 12, fp) == 12;
    if (ok && fdk__be_u32(data) == 0x74746366u /* 'ttcf' */) {
        ok = fread(data + 12, 1, 4, fp) == 4 &&
             (dir = fdk__be_u32(data + 12)) + 12 <= (uint32_t)size &&
             fb_read_at(fp, data, (size_t)size, dir, 12);
    }
    if (ok) {
        uint16_t n_tables = fdk__be_u16(data + dir + 4);
        if (dir + 12 + 16u * n_tables <= (uint32_t)size) {
            ok = fb_read_at(fp, data, (size_t)size, dir, 12 + 16u * n_tables);
            for (uint16_t i = 0; ok && i < n_tables; i++) {
                const uint8_t *rec = data + dir + 12 + 16 * i;
                uint32_t tag = fdk__be_u32(rec);
                if (fb_wanted(tag))
                    ok = fb_read_at(fp, data, (size_t)size, fdk__be_u32(rec + 8),
                                    fdk__be_u32(rec + 12));
            }
        }
    }
    fclose(fp);
    fdk_sfnt sf;
    memset(&sf, 0, sizeof(sf));
    if (ok && fdk__sfnt_parse(&sf, data, (size_t)size, 0) == 0) {
        for (size_t i = 0; i < sizeof fb_probes / sizeof fb_probes[0]; i++) {
            uint32_t gid = fdk__cmap_lookup(&sf, fb_probes[i].cp);
            if (gid == 0 || gid >= sf.num_glyphs)
                continue;
            file->mask |= fb_probes[i].bit;
            if (fb_probes[i].bit == FB_EMOJI && fb_colour_glyph(&sf, gid))
                file->colour = true;
        }
        /* the family name decides text against symbols */
        uint32_t len = 0;
        const uint8_t *nm = fdk__find_table(&sf, 0x6E616D65u /* 'name' */, &len);
        fdk_font_info info;
        memset(&info, 0, sizeof(info));
        char style[32] = "";
        font_names(nm, len, file->family, sizeof(file->family), style, sizeof(style));
        snprintf(file->style, sizeof(file->style), "%s", style);
        uint32_t os2_len = 0;
        const uint8_t *os2 = fdk__find_table(&sf, 0x4F532F32u /* OS/2 */, &os2_len);
        if (os2 && os2_len >= 8)
            file->weight = fdk__be_u16(os2 + 4);
        snprintf(info.family, sizeof(info.family), "%s", file->family);
        snprintf(info.style, sizeof(info.style), "%s", style);
        file->text = font_is_text_font(&info);
    }
    fdk__cff_done(&sf);
    free(data);
}

/* sans, serif or mono by the family name */
static int fb_generic(const char *family)
{
    if (strstr(family, "Mono"))
        return 1;
    if (strstr(family, "Serif"))
        return 2;
    return 0;
}

/* how well a file stands in for the font asking: the same kind (sans,
 * serif, mono), the same family brand (its first word), an upright
 * regular weight */
static int fb_score(const fb_file *file, const fdk_font *for_font)
{
    int sc = 0;
    if (fb_generic(file->family) == fb_generic(for_font->family))
        sc += 8;
    size_t a = strcspn(file->family, " "), b = strcspn(for_font->family, " ");
    if (a && a == b && strncmp(file->family, for_font->family, a) == 0)
        sc += 4;
    bool upright = !strstr(file->style, "Italic") && !strstr(file->style, "Oblique");
    if (upright && file->weight == 400)
        sc += 2;
    else if (upright && (file->weight == 0 || file->weight == 300 ||
                         file->weight == 500))
        sc += 1;
    return sc;
}

/* The system font that draws cp at the size of the font asking, loaded
 * and kept; NULL when no file covers it (remembered, so a character
 * nothing has is not searched for again). Text comes from text faces,
 * the best family match first; emoji from a font with colour glyphs
 * when there is one, monochrome emoji after those. With colour_only
 * only a font with colour glyphs is taken (whatever the script). At
 * most FB_TRIES_PER_LOOKUP files are loaded per question; one that
 * turns out not to cover the character is released again. The caller
 * holds the fallback lock. */
#define FB_TRIES_PER_LOOKUP 4

static fdk_font *fb_system_lookup(uint32_t cp, const fdk_font *for_font,
                                 bool colour_only)
{
    uint32_t bit = fb_bit(cp);
    double px = for_font->px;
    for (int i = 0; i < fb_sys.n_loaded; i++) {
        fdk_font *f = fb_sys.loaded[i];
        if (f->px == px && font_maps(f, cp) &&
            (!colour_only || fb_sys.colour[i]))
            return f;
    }
    if (fb_known_none(cp, colour_only))
        return NULL;
    if (!fb_sys.known) {
        fb_sys.known = true;
        found_paths f;
        discover(&f);
        fb_sys.files = calloc(f.n ? (size_t)f.n : 1, sizeof(fb_file));
        if (fb_sys.files) {
            for (int i = 0; i < f.n; i++)
                snprintf(fb_sys.files[i].path, sizeof(fb_sys.files[i].path), "%s",
                         f.paths[i]);
            fb_sys.n_files = f.n;
        }
        for (int i = 0; i < f.n; i++)
            free(f.paths[i]);
        free(f.paths);
    }
    if (fb_sys.n_files <= 0 || !fb_sys.files) {
        fb_remember_none(cp, colour_only);
        return NULL;
    }
    uint8_t *tried = calloc((size_t)fb_sys.n_files, 1);
    if (!tried)
        return NULL;
    fdk_font *found = NULL;
    /* a script nobody probed for has no shortlist: more files may be
     * tried before the character is given up */
    int max_loads = bit ? FB_TRIES_PER_LOOKUP : 4 * FB_TRIES_PER_LOOKUP;
    for (int loads = 0; loads < max_loads;) {
        int best = -1, best_score = -1;
        for (int i = 0; i < fb_sys.n_files; i++) {
            fb_file *file = &fb_sys.files[i];
            if (tried[i] || strcmp(file->path, for_font->path) == 0)
                continue; /* never the asking font's own file */
            if (!file->probed)
                fb_probe(file);
            if (colour_only) {
                if (!file->colour)
                    continue;
            } else {
                if (!file->text || (bit && !(file->mask & bit)))
                    continue;
            }
            /* a colour glyph wins an emoji; then the family match */
            int sc = fb_score(file, for_font);
            if (bit == FB_EMOJI && file->colour)
                sc += 16;
            if (sc > best_score)
                best = i, best_score = sc;
        }
        if (best < 0 || fb_sys.n_loaded >= FB_MAX_LOADED)
            break;
        tried[best] = 1;
        loads++;
        fb_file *file = &fb_sys.files[best];
        fdk_font *f = fdk_font_load_px(file->path, 0, px);
        if (!f) {
            file->mask = 0; /* unreadable now: never tried again */
            file->colour = false;
            continue;
        }
        if (!font_maps(f, cp)) {
            fdk_font_destroy(f); /* not this one */
            continue;
        }
        /* a system font draws alone: the asking font's list is the
         * fallback chain */
        f->system_fallback = false;
        fb_sys.colour[fb_sys.n_loaded] = file->colour;
        fb_sys.loaded[fb_sys.n_loaded++] = f;
        found = f;
        break;
    }
    free(tried);
    if (!found)
        fb_remember_none(cp, colour_only);
    return found;
}

/* the font that draws cp: the font itself, an explicit fallback or a
 * system font (loaded on demand). prev is the font of the character
 * before; a combining mark, a variation selector or a joiner stays
 * with it when it maps them. presentation: 1 when the text selector
 * U+FE0E follows (text glyphs even for emoji), 2 when the emoji
 * selector U+FE0F follows (colour glyphs whatever the character). */
static fdk_font *font_for_cp(fdk_font *f, uint32_t cp, fdk_font *prev,
                             int presentation)
{
    if (cp < 0x20 || cp == 0x7F || cp == ' ')
        return f; /* controls and spaces: the font itself */
    /* an emoji is drawn in colour when a font has it so: by default
     * for the emoji blocks, on request (U+FE0F) for any character */
    bool colour_first = presentation == 2 ||
                        (fb_bit(cp) == FB_EMOJI && presentation != 1);
    /* a colour font's own glyph is already the coloured one */
    if (font_maps(f, cp) && (!colour_first || (f->sf.cblc && f->sf.cbdt)))
        return f;
    bool follows = fdk__is_combining(cp) || fb_ignorable(cp);
    if (follows && prev && font_maps(prev, cp))
        return prev;
    for (int i = 0; i < f->n_fallback; i++)
        if (font_maps(f->fallback[i], cp))
            return f->fallback[i];
    if (f->system_fallback) {
        fb_enter();
        fdk_font *s = fb_system_lookup(cp, f, colour_first);
        fb_leave();
        if (s)
            return s;
    }
    if (colour_first) {
        /* nothing had it in colour: the font itself, then text faces */
        if (font_maps(f, cp))
            return f;
        if (f->system_fallback) {
            fb_enter();
            fdk_font *s = fb_system_lookup(cp, f, false);
            fb_leave();
            if (s)
                return s;
        }
    }
    if (follows && prev)
        return prev;
    return f;
}

/* a default-ignorable character that shapes nothing on its own */
static bool fb_ignorable(uint32_t cp)
{
    return cp == 0xFEFF || (cp >= 0x200B && cp <= 0x200F) ||
           (cp >= 0x2060 && cp <= 0x2064) || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xE0100 && cp <= 0xE01EF);
}

/* the presentation selector after the character at p, if any (0 none) */
static int presentation_after(const char *utf8, int p, int end)
{
    if (p >= end)
        return 0;
    const char *q = utf8 + p;
    uint32_t cp = utf8_next(&q, utf8 + end);
    if (cp == 0xFE0E)
        return 1;
    if (cp == 0xFE0F)
        return 2;
    return 0;
}

void fdk__font_fallback_shutdown(void)
{
    fb_enter();
    for (int i = 0; i < fb_sys.n_loaded; i++)
        fdk_font_destroy(fb_sys.loaded[i]);
    fb_sys.n_loaded = 0;
    free(fb_sys.files);
    fb_sys.files = NULL;
    fb_sys.n_files = 0;
    fb_sys.known = false;
    fb_sys.n_none = 0;
    fb_leave();
}

bool fdk_font_set_fallbacks(fdk_font *font, fdk_font *const *fallbacks, int count)
{
    if (!font || count < 0 || count > FDK_FALLBACK_MAX || (!fallbacks && count > 0)) {
        fdk__set_error("font: bad fallback list");
        return false;
    }
    for (int i = 0; i < count; i++) {
        if (!fallbacks[i] || fallbacks[i] == font) {
            fdk__set_error("font: a fallback must be another font");
            return false;
        }
    }
    for (int i = 0; i < count; i++)
        font->fallback[i] = fallbacks[i];
    font->n_fallback = count;
    return true;
}

int fdk_font_fallback_count(const fdk_font *font)
{
    return font ? font->n_fallback : 0;
}

bool fdk_font_set_system_fallback(fdk_font *font, bool on)
{
    if (!font) {
        fdk__set_error("font: no font");
        return false;
    }
    font->system_fallback = on;
    return true;
}

bool fdk_font_system_fallback(const fdk_font *font)
{
    return font && font->system_fallback;
}

bool fdk_font_covers(const fdk_font *font, uint32_t codepoint)
{
    if (!font)
        return false;
    return font_maps(font_for_cp((fdk_font *)font, codepoint, NULL, 0), codepoint);
}

const fdk_font *fdk_font_for(const fdk_font *font, uint32_t codepoint)
{
    if (!font)
        return NULL;
    return font_for_cp((fdk_font *)font, codepoint, NULL, 0);
}

/* A regular, upright face — what a default font should be. OS/2
 * metadata decides; without OS/2 fall back to the style name. */
static bool info_is_regular(const fdk_font_info *i)
{
    if (i->weight > 0)
        return i->weight >= 350 && i->weight <= 450 && !i->italic_face;
    return strcasecmp(i->style, "Regular") == 0 ||
           strcasecmp(i->style, "Book") == 0 ||
           strcasecmp(i->style, "Normal") == 0 ||
           strcasecmp(i->style, "Roman") == 0;
}

/* the default font must actually render basic latin text */
static bool font_renders_latin(const fdk_font *f)
{
    static const char probe[] = "FDKaz09:!";
    for (const char *c = probe; *c; c++) {
        uint32_t gid = fdk__cmap_lookup(&f->sf, (uint8_t)*c);
        if (gid == 0)
            return false;
    }
    return advance_266(f, fdk__cmap_lookup(&f->sf, 'F')) > 0;
}

/* A candidate must be a text font (never a symbols/pictorial family)
 * and must actually render basic latin. Loads are attempted, so broken
 * files are skipped, not fatal. */
static fdk_font *try_text_font(const fdk_font_info *info, double px)
{
    if (!font_is_text_font(info))
        return NULL;
    fdk_font *f = fdk_font_load_px(info->path, 0, px);
    if (!f)
        return NULL;
    if (!font_renders_latin(f)) {
        fdk_font_destroy(f);
        return NULL;
    }
    return f;
}

fdk_font *fdk_font_load_default_px(double px)
{
    /* a degenerate size (0 from an unset scale once reached this and
     * the scaler never terminated); sizes below readable are clamped */
    if (px < 4)
        px = 4;
    /* well-known text families, sans first, then mono, then serif */
    static const char *preferred[] = {
        "DejaVu Sans", "Liberation Sans", "Noto Sans", "FreeSans",
        "Ubuntu", "Cantarell", "Roboto", "Arial", "Noto Sans Display",
        "Open Sans", "Source Sans", "Segoe UI",
        "Noto Sans Mono", "DejaVu Sans Mono", "Liberation Mono",
        "Noto Serif", "DejaVu Serif", "Liberation Serif", "FreeSerif",
        "Noto Serif Display", "Source Serif", "Times New Roman",
        NULL,
    };
    /* Fast path: the top preference (DejaVu Sans) is on virtually
     * every Linux and its files are named dejavu*. Parse only those
     * files instead of every font on the system — a full enumeration
     * opens and parses thousands of files, which once made every app
     * take seconds to open. With FDK_FONT_PATH set the search order
     * matters (tests craft directories whose fonts must win over the
     * system's), so the override always takes the full, ordered scan.
     * Missing or broken, the full scan below still decides. */
    if (!getenv("FDK_FONT_PATH")) {
        found_paths f;
        discover(&f);
        for (int i = 0; i < f.n; i++) {
            const char *base = strrchr(f.paths[i], '/');
            base = base ? base + 1 : f.paths[i];
            if (!strcasestr(base, "dejavu"))
                continue;
            fdk_font_info info;
            if (!font_info_from_path(f.paths[i], &info))
                continue;
            if (strcasecmp(info.family, preferred[0]) != 0 ||
                !info_is_regular(&info))
                continue;
            fdk_font *fast = try_text_font(&info, px);
            if (fast) {
                for (int k = 0; k < f.n; k++)
                    free(f.paths[k]);
                free(f.paths);
                return fast;
            }
        }
        for (int i = 0; i < f.n; i++)
            free(f.paths[i]);
        free(f.paths);
    }

    /* large systems carry thousands of faces; the Regular one is not
     * necessarily in the first 256 scan slots */
    enum { PICK_SCAN = 4096 };
    fdk_font_info *infos = malloc((size_t)PICK_SCAN * sizeof(*infos));
    if (!infos) {
        fdk__set_error("font: out of memory");
        return NULL;
    }
    int n = fdk_font_enumerate(infos, PICK_SCAN);
    if (n == 0) {
        free(infos);
        fdk__set_error("font: no fonts found on this system "
                       "(set FDK_FONT_PATH)");
        return NULL;
    }
    if (n > PICK_SCAN)
        n = PICK_SCAN;

    /* every tier prefers the family's Regular face: matching a family
     * used to return whichever face the directory walk hit first, and
     * an ExtraCondensed-Bold-Italic is not a default font */
    for (int p = 0; preferred[p]; p++) {
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < n; i++) {
                if (strcasecmp(infos[i].family, preferred[p]) != 0)
                    continue;
                if (pass == 0 && !info_is_regular(&infos[i]))
                    continue;
                fdk_font *f = try_text_font(&infos[i], px);
                if (f) {
                    free(infos);
                    return f;
                }
            }
        }
    }
    /* families that say they are text fonts; prefer Regular style */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const char *hay = infos[i].family;
            if (!strstr(hay, "Sans") && !strstr(hay, "Serif") &&
                !strstr(hay, "Mono"))
                continue;
            if (pass == 0 && !info_is_regular(&infos[i]))
                continue;
            fdk_font *f = try_text_font(&infos[i], px);
            if (f) {
                free(infos);
                return f;
            }
        }
    }
    free(infos);
    /* Nothing text-like on the system: refuse with a clear message
     * instead of silently rendering garbage from an arbitrary font
     * (directory order once picked a symbols font and every letter
     * came out as random glyphs). */
    fdk__set_error("font: no text font found on this system — install "
                   "DejaVu, Liberation or Noto, or set FDK_FONT_PATH");
    return NULL;
}

fdk_font *fdk_font_load_default(int pixel_height)
{
    return fdk_font_load_default_px(pixel_height);
}

void fdk_font_destroy(fdk_font *font)
{
    if (!font)
        return;
    if (font->ccache) {
        for (int k = 0; k < FDK_COLOR_CACHE; k++)
            fdk_image_free(&font->ccache->img[k]);
        free(font->ccache);
        font->ccache = NULL;
    }
    if (font->scache) {
        for (int k = 0; k < FDK_SBIT_CACHE; k++)
            free(font->scache->cov[k]);
        free(font->scache);
        font->scache = NULL;
    }
    fdk__cff_done(&font->sf);
    free(font->var);
    font->var = NULL;
    font_clear_cache(font);
    free(font->cache);
    free(font->adv);
    free(font->data);
    free(font);
}

void fdk_font_set_embedded_bitmaps(fdk_font *font, bool on)
{
    if (!font || font->sbit_on == on)
        return;
    font->sbit_on = on;
    font_pick_strike(font);
    font_advances(font);
    font_clear_cache(font);
}

bool fdk_font_embedded_bitmaps(const fdk_font *font)
{
    return font && font->sbit_on;
}

int fdk_font_set_size(fdk_font *font, int pixel_height)
{
    if (!font)
        return -1;
    return font_apply_size(font, pixel_height);
}

int fdk_font_set_size_px(fdk_font *font, double px)
{
    if (!font)
        return -1;
    return font_apply_size(font, px);
}

double fdk_font_pixel_height(const fdk_font *font)
{
    return font ? font->px : 0.0;
}

void fdk_font_set_grid_fit(fdk_font *font, bool on)
{
    if (!font || font->grid_fit == on)
        return;
    font->grid_fit = on;
    font_clear_cache(font);
}

bool fdk_font_grid_fit(const fdk_font *font)
{
    return font ? font->grid_fit : false;
}

int fdk_font_ascent(const fdk_font *font)
{
    return font ? font->asc : 0;
}

int fdk_font_descent(const fdk_font *font)
{
    return font ? font->desc : 0;
}

int fdk_font_line_height(const fdk_font *font)
{
    return font ? font->lineh : 0;
}

void fdk_font_get_metrics(const fdk_font *font, fdk_font_metrics *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof *out);
    if (!font)
        return;
    const fdk_sfnt *t = &font->sf;
    double k = t->units_per_em ? font->px * 64.0 / t->units_per_em : 0;
    out->ascent = font->asc266;
    out->descent = font->desc266;
    uint32_t os2_len = 0, post_len = 0, hhea_len = 0;
    const uint8_t *os2 = fdk__find_table((fdk_sfnt *)t, 0x4F532F32u /* 'OS/2' */, &os2_len);
    const uint8_t *post = fdk__find_table((fdk_sfnt *)t, 0x706F7374u /* 'post' */, &post_len);
    const uint8_t *hhea = fdk__find_table((fdk_sfnt *)t, 0x68686561u /* 'hhea' */, &hhea_len);
    /* a variable font's MVAR deltas of the coordinates (font units) */
    const fdk_var *var = font->var;
#define MDELTA(a, b, c, d) (var ? fdk__var_metric(var, FDK_OT_TAG(a, b, c, d)) : 0.0)
    if (hhea && hhea_len >= 10)
        out->line_gap = (int)((fdk__be_i16(hhea + 8) + MDELTA('h', 'l', 'g', 'p')) * k);
    if (post && post_len >= 12) {
        out->underline_position = (int)(-(fdk__be_i16(post + 8) + MDELTA('u', 'n', 'd', 'o')) * k);
        out->underline_thickness = (int)((fdk__be_i16(post + 10) + MDELTA('u', 'n', 'd', 's')) * k);
    }
    /* the strikeout line is in every version of OS/2; the x and cap
     * heights came with version 2 */
    if (os2 && os2_len >= 30) {
        out->strikeout_thickness = (int)((fdk__be_i16(os2 + 26) + MDELTA('s', 't', 'r', 's')) * k);
        out->strikeout_position = (int)(-(fdk__be_i16(os2 + 28) + MDELTA('s', 't', 'r', 'o')) * k);
    }
    if (os2 && os2_len >= 90 && fdk__be_u16(os2) >= 2) {
        out->x_height = (int)((fdk__be_i16(os2 + 86) + MDELTA('x', 'h', 'g', 't')) * k);
        out->cap_height = (int)((fdk__be_i16(os2 + 88) + MDELTA('c', 'p', 'h', 't')) * k);
    }
#undef MDELTA
}

int fdk_font_ascent_266(const fdk_font *font)
{
    return font ? font->asc266 : 0;
}

int fdk_font_descent_266(const fdk_font *font)
{
    return font ? font->desc266 : 0;
}

int fdk_font_line_height_266(const fdk_font *font)
{
    return font ? font->lineh266 : 0;
}

void fdk_font_get_info(const fdk_font *font, fdk_font_info *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!font)
        return;
    snprintf(out->path, sizeof(out->path), "%s", font->path);
    snprintf(out->family, sizeof(out->family), "%s", font->family);
    snprintf(out->style, sizeof(out->style), "%s", font->style);
}

/* -------------------------------------------------------- text outlines ---
 * Glyph outlines as paths: the outline as stored (un-hinted), scaled to
 * the font's pixel size with y growing down and the baseline at y = 0;
 * text places the glyphs at their advances. */
bool fdk_font_glyph_path(const fdk_font *font, uint32_t codepoint, fdk_path *out)
{
    if (!font || !out) {
        fdk__set_error("fdk_font_glyph_path: bad argument");
        return false;
    }
    uint32_t gid = fdk__cmap_lookup(&font->sf, codepoint);
    fdk_outline o = { NULL, 0, 0, false };
    bool loaded = fdk__outline_load(&font->sf, (uint16_t)gid, &o);
    bool ok = loaded ? fdk__outline_to_path(&o, font->scale, out) : false;
    fdk__outline_free(&o);
    if (!ok)
        fdk__set_error("fdk_font_glyph_path: the glyph has no usable outline");
    return ok;
}

bool fdk_canvas_text_path(const fdk_font *font, const char *utf8, int len,
                          double x, double y, fdk_path *out)
{
    if (!font || !utf8 || !out || !isfinite(x) || !isfinite(y)) {
        fdk__set_error("fdk_canvas_text_path: bad argument");
        return false;
    }
    if (len < 0)
        len = (int)strlen(utf8);
    fdk_path *glyph = fdk_path_create();
    if (!glyph)
        return false;
    bool ok = true;
    bool any = false;
    double pen = x;
    size_t i = 0;
    while (ok && i < (size_t)len) {
        uint32_t cp = fdk_utf8_next(utf8, &i);
        if (!cp)
            break;
        uint32_t gid = fdk__cmap_lookup(&font->sf, cp);
        fdk_path_reset(glyph);
        if (fdk_font_glyph_path(font, cp, glyph)) {
            fdk_matrix m = fdk_matrix_translation(pen, y);
            ok = fdk_path_transform(glyph, m) && fdk__path_append(out, glyph);
            any = true;
        }
        pen += advance_266(font, gid) / 64.0;
    }
    fdk_path_destroy(glyph);
    (void)any;
    if (!ok)
        fdk__set_error("fdk_canvas_text_path: the path could not take the text");
    return ok;
}
