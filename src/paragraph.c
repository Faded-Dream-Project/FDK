/*
 * paragraph.c — rich text layout. A paragraph is UTF-8 text with runs
 * of attributes (font, colour, background, underline, strike, rise)
 * laid out at a wrap width: itemized by font, script and bidi level,
 * shaped per item, broken into lines by the Unicode line breaking
 * rules (UAX #14, textseg.c), reordered by the bidi algorithm (UAX #9
 * levels from ucd.c) on every line, aligned or justified, with tab
 * stops, elision, caret positions with bidi affinity, hit testing and
 * selection boxes. Vertical writing lays the lines out as columns from
 * right to left, the ideographs and kana upright and the rest turned
 * 90 degrees.
 *
 * The layout is lazy: a change marks it stale and the next query or
 * draw recomputes it. The text is copied on creation; fonts are
 * borrowed and must outlive the paragraph. Positions and sizes are
 * 26.6 pixels.
 */
#include "fdk_internal.h"
#include "fdk_font.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int start, end; /* end < 0: to the end of the text */
    const fdk_font *font;
    fdk_color fg, bg;
    bool underline, strike;
    int rise;
} pstyle;

/* an item: one font, one style, one bidi level, one script */
typedef struct {
    int start, end;
    const fdk_font *font;
    int style;
    uint8_t level;
    bool tab;
} item;

typedef struct {
    int item;
    const fdk_font *font;
    uint32_t gid;
    int xo, yo; /* 26.6 */
    int start, end;  /* cluster bytes */
    int x;           /* on its line, 26.6 */
    int w;           /* its advance on the line, 26.6 (tabs, justification,
                      * elision and vertical writing adjust it) */
    uint8_t flags;
} pglyph;
#define GL_HIDDEN 1   /* a trimmed trailing space: no width, not drawn */
#define GL_TAB 2      /* a tab: its width comes from the stops */
#define GL_ELLIPSIS 4 /* the elision of a cut line */
#define GL_HYPHEN 8   /* the hyphen of a line cut inside a word */

/* a run of one bidi level on a line, in visual order */
typedef struct {
    int g0, g1; /* glyph range in logical order */
    int x;      /* where it starts, 26.6 */
    uint8_t level;
    bool rtl;
} vrun;

/* a caret position on a line: the leading or trailing edge of a glyph */
typedef struct {
    int x;
    int byte;
    uint8_t affinity;
    uint8_t trailing;
    int glyph;
} edge;

typedef struct {
    int start, end, break_end; /* logical bytes; end excludes the break,
                                * break_end is after it (the next line) */
    int g0, g1;
    int first_vrun, n_vruns;
    int first_edge, n_edges;
    int width;  /* the content's width after justification, 26.6 */
    int shift;  /* the alignment: where the content starts in the wrap width */
    int height, ascent, baseline;
    bool mandatory;
    int indent;
    int cut; /* elision: the content stops at this byte (-1: no cut) */
    int hyph; /* the glyph of the hyphen at the line's end (-1: none) */
} pline;

struct fdk_paragraph {
    char *text;
    int len;
    pstyle *styles;
    int n_styles, cap_styles;
    const fdk_font *font;
    int width, line_height, indent, max_lines;
    int break_flags; /* FDK_LINE_BREAK_* for the line breaking */
    char *ellipsis;
    const fdk_hyphenator *hyph; /* borrowed; hyphenates words that do not fit */
    fdk_text_direction direction;
    fdk_text_align align;
    bool vertical;
    fdk_tab_stop *tabs;
    int n_tabs, cap_tabs;
    /* the layout */
    bool stale, failed;
    fdk_seg_char *ch;
    int n_ch;
    uint16_t *scripts;
    uint8_t *levels;
    uint8_t *inside; /* a shaping cluster spans this character */
    int base;
    item *items;
    int n_items, cap_items;
    pglyph *glyphs;
    int n_glyphs, cap_glyphs;
    int n_shaped;     /* the glyphs of the text; the hyphens follow them */
    uint8_t *hyph_point; /* per character: a hyphen may go before it */
    int *hyph_adv;        /* per item: the hyphen's advance, -1 unknown, -2 none */
    uint32_t *hyph_gid;   /* per item: the hyphen's glyph and its font */
    const fdk_font **hyph_font;
    pline *lines;
    int n_lines, cap_lines;
    vrun *vruns;
    int n_vruns, cap_vruns;
    edge *edges;
    int n_edges, cap_edges;
    int extent_h, extent_v; /* of the whole layout */
    int ellipsized;
};

/* ---- growing arrays ---------------------------------------------------- */

#define GROW(arr, cap, n, type)                                                \
    do {                                                                       \
        if ((n) >= (cap)) {                                                    \
            int nc_ = (cap) ? (cap) * 2 : 64;                                  \
            void *p_ = realloc((arr), (size_t)nc_ * sizeof(type));             \
            if (!p_)                                                           \
                return false;                                                  \
            (arr) = p_;                                                        \
            (cap) = nc_;                                                       \
        }                                                                      \
    } while (0)

static void free_layout(fdk_paragraph *p)
{
    free(p->ch);
    free(p->scripts);
    free(p->levels);
    free(p->inside);
    free(p->items);
    free(p->glyphs);
    free(p->lines);
    free(p->vruns);
    free(p->edges);
    free(p->hyph_point);
    free(p->hyph_adv);
    free(p->hyph_gid);
    free(p->hyph_font);
    p->hyph_point = NULL;
    p->hyph_adv = NULL;
    p->hyph_gid = NULL;
    p->hyph_font = NULL;
    p->n_shaped = 0;
    p->ch = NULL;
    p->scripts = NULL;
    p->levels = NULL;
    p->inside = NULL;
    p->items = NULL;
    p->glyphs = NULL;
    p->lines = NULL;
    p->vruns = NULL;
    p->edges = NULL;
    p->n_ch = p->n_items = p->n_glyphs = p->n_lines = p->n_vruns = p->n_edges = 0;
    p->cap_items = p->cap_glyphs = 0;
    p->cap_lines = p->cap_vruns = p->cap_edges = 0;
}

/* ---- styles ------------------------------------------------------------ */

static int style_end(const fdk_paragraph *p, int s)
{
    return p->styles[s].end < 0 ? p->len : p->styles[s].end;
}

/* the latest style covering a byte, -1 for none */
static int style_at(const fdk_paragraph *p, int at)
{
    int s = -1;
    for (int i = 0; i < p->n_styles; i++)
        if (p->styles[i].start <= at && at < style_end(p, i))
            s = i;
    return s;
}

static const fdk_font *style_font(const fdk_paragraph *p, int s)
{
    return s >= 0 && p->styles[s].font ? p->styles[s].font : p->font;
}

static int style_rise(const fdk_paragraph *p, int s)
{
    return s >= 0 ? p->styles[s].rise : 0;
}

static fdk_color style_fg(const fdk_paragraph *p, int s)
{
    return s >= 0 ? p->styles[s].fg : 0xFF000000u;
}

/* ---- itemization and shaping ------------------------------------------- */

static bool add_item(fdk_paragraph *p, int start, int end, const fdk_font *font, int style,
                     int level, bool tab)
{
    GROW(p->items, p->cap_items, p->n_items, item);
    item *it = &p->items[p->n_items++];
    it->start = start;
    it->end = end;
    it->font = font;
    it->style = style;
    it->level = (uint8_t)level;
    it->tab = tab;
    return true;
}

static bool add_glyph(fdk_paragraph *p, int item_index, const fdk_font *font, uint32_t gid,
                      int adv, int xo, int yo, int start, int end, int flags)
{
    GROW(p->glyphs, p->cap_glyphs, p->n_glyphs, pglyph);
    pglyph *g = &p->glyphs[p->n_glyphs];
    g->item = item_index;
    g->font = font;
    g->gid = gid;
    g->xo = xo;
    g->yo = yo;
    g->start = start;
    g->end = end;
    g->x = 0;
    g->w = adv;
    g->flags = (uint8_t)flags;
    p->n_glyphs++;
    return true;
}

static bool itemize(fdk_paragraph *p)
{
    int start = 0;
    const fdk_font *font = NULL;
    int style = -1, level = -1, script = -1;
    bool tab = false;
    for (int i = 0; i < p->n_ch; i++) {
        const fdk_seg_char *c = &p->ch[i];
        int st = style_at(p, c->off);
        const fdk_font *f = style_font(p, st);
        bool is_tab = c->cp == '\t';
        if (i == 0) {
            font = f, style = st, level = p->levels[i], script = p->scripts[i], tab = is_tab;
            continue;
        }
        if (f != font || st != style || p->levels[i] != level || (int)p->scripts[i] != script ||
            is_tab != tab) {
            if (!add_item(p, start, c->off, font, style, level, tab))
                return false;
            start = c->off;
            font = f, style = st, level = p->levels[i], script = p->scripts[i], tab = is_tab;
        }
    }
    if (p->n_ch == 0)
        return true;
    return add_item(p, start, p->len, font, style, level, tab);
}

static bool upright_char(const fdk_paragraph *p, const pglyph *gl);

/* shape every item in logical order */
static bool shape(fdk_paragraph *p)
{
    fdk_shaped_glyph gs[512];
    const fdk_font *fonts[512];
    for (int i = 0; i < p->n_items; i++) {
        item *it = &p->items[i];
        if (it->tab) {
            /* one glyph per tab; its width is set per line by the stops */
            for (int b = it->start; b < it->end; b++)
                if (!add_glyph(p, i, it->font, 0, 0, 0, 0, b, b + 1, GL_TAB))
                    return false;
            continue;
        }
        if (!it->font)
            continue;
        int at = it->start;
        while (at < it->end) {
            int take = it->end - at;
            if (take > 256)
                take = 256;
            while (take > 0 && at + take < it->end &&
                   (((unsigned char)p->text[at + take]) & 0xC0) == 0x80)
                take--;
            int n = fdk__shape_run(it->font, p->text + at, take, gs, fonts, 512);
            if (n < 0)
                return false;
            /* the layout works in logical order: a shaper that returns a
             * right-to-left stretch in visual order (falling clusters) is
             * turned back */
            bool falling = false;
            for (int k = 0; k + 1 < n; k++)
                if (gs[k].cluster > gs[k + 1].cluster)
                    falling = true;
            if (falling) {
                for (int a = 0, b = n - 1; a < b; a++, b--) {
                    fdk_shaped_glyph t = gs[a];
                    gs[a] = gs[b];
                    gs[b] = t;
                    const fdk_font *tf = fonts[a];
                    fonts[a] = fonts[b];
                    fonts[b] = tf;
                }
            }
            for (int k = 0; k < n; k++) {
                int cs = at + (int)gs[k].cluster;
                int ce = k + 1 < n ? at + (int)gs[k + 1].cluster : at + take;
                if (ce <= cs)
                    ce = cs + 1;
                if (!add_glyph(p, i, fonts[k], gs[k].gid, gs[k].x_advance, gs[k].x_offset,
                               gs[k].y_offset, cs, ce, 0))
                    return false;
            }
            at += take;
        }
    }
    /* vertical writing: the characters that stand upright take their
     * vertical forms */
    if (p->vertical) {
        for (int g = 0; g < p->n_glyphs; g++) {
            pglyph *gl = &p->glyphs[g];
            if (gl->flags & (GL_TAB | GL_HIDDEN) || gl->start < 0 || !upright_char(p, gl))
                continue;
            uint32_t gid = gl->gid;
            int adv = gl->w;
            if (fdk__font_vertical_form(gl->font, p->text + gl->start, gl->end - gl->start,
                                        &gid, &adv)) {
                gl->gid = gid;
                gl->w = adv;
            }
            /* an upright glyph takes its place along the column by its
             * vertical advance (vmtx with its VVAR delta, or without
             * vmtx the font's line height), as HarfBuzz reports it */
            gl->gid = gid;
            gl->w = -fdk__font_v_advance_266(gl->font, gid);
        }
    }
    /* no line break may fall inside a shaping cluster: remember the
     * characters a cluster spans */
    p->inside = calloc((size_t)(p->n_ch > 0 ? p->n_ch : 1), 1);
    if (!p->inside)
        return false;
    for (int g = 0; g < p->n_glyphs; g++)
        for (int i = 0; i < p->n_ch; i++)
            if (p->glyphs[g].start < p->ch[i].off && p->ch[i].off < p->glyphs[g].end)
                p->inside[i] = 1;
    return true;
}

/* ---- helpers over the characters --------------------------------------- */

/* the index of the character at a byte offset (n_ch when past the end) */
static int char_index(fdk_paragraph *p, int byte)
{
    int lo = 0, hi = p->n_ch - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (byte < p->ch[mid].off)
            hi = mid - 1;
        else if (byte >= p->ch[mid].off + p->ch[mid].len)
            lo = mid + 1;
        else
            return mid;
    }
    return p->n_ch;
}

/* the glyph range whose clusters lie in the characters [i0, i1) */
static void glyph_range(fdk_paragraph *p, int i0, int i1, int *g0, int *g1)
{
    int b0 = p->ch[i0].off;
    int b1 = i1 < p->n_ch ? p->ch[i1].off : p->len;
    /* the glyphs of the text only: the hyphens of the lines are kept
     * after them (elision may have cut the array shorter) */
    int n = p->n_shaped < p->n_glyphs ? p->n_shaped : p->n_glyphs;
    int a = 0, b = 0;
    while (a < n && p->glyphs[a].end <= b0)
        a++;
    b = a;
    while (b < n && p->glyphs[b].start < b1)
        b++;
    *g0 = a;
    *g1 = b;
}

static int range_width(fdk_paragraph *p, int g0, int g1)
{
    int w = 0;
    for (int g = g0; g < g1; g++)
        w += p->glyphs[g].w;
    return w;
}

static bool is_mandatory(uint32_t cp)
{
    return cp == '\n' || cp == '\r' || cp == 0x2028 || cp == 0x2029 || cp == 0x85;
}

/* a break opportunity before character i, never inside a shaping
 * cluster */
static bool can_break(fdk_paragraph *p, int i)
{
    if (i <= 0)
        return false;
    if (is_mandatory(p->ch[i].cp))
        return true;
    if (p->inside[i])
        return false;
    return fdk__lb_break_before(p->ch, p->n_ch, i);
}

/* ---- line breaking ----------------------------------------------------- */

static bool add_line(fdk_paragraph *p, int start, int end, int break_end, int g0, int g1,
                     bool mandatory)
{
    GROW(p->lines, p->cap_lines, p->n_lines, pline);
    pline *l = &p->lines[p->n_lines++];
    memset(l, 0, sizeof *l);
    l->start = start;
    l->end = end;
    l->break_end = break_end;
    l->g0 = g0;
    l->g1 = g1;
    l->mandatory = mandatory;
    l->cut = -1;
    l->hyph = -1;
    return true;
}

/* ---- hyphenation -------------------------------------------------------- */

/* the hyphen of an item's font: U+2010 when the font has it, else the
 * hyphen-minus; shaped once per item (the font that supplies the glyph
 * may be a fallback) */
static bool hyphen_of_item(fdk_paragraph *p, int item, const fdk_font **font, uint32_t *gid,
                           int *adv)
{
    if (item < 0 || item >= p->n_items || !p->hyph_adv)
        return false;
    if (p->hyph_adv[item] == -1) {
        const fdk_font *f = p->items[item].font;
        p->hyph_adv[item] = -2;
        if (f) {
            const char *hy = fdk_font_covers(f, 0x2010) ? "\xE2\x80\x90" : "-";
            fdk_shaped_glyph gs[4];
            const fdk_font *fonts[4];
            int n = fdk__shape_run(f, hy, (int)strlen(hy), gs, fonts, 4);
            if (n >= 1) {
                p->hyph_font[item] = fonts[0];
                p->hyph_gid[item] = gs[0].gid;
                p->hyph_adv[item] = gs[0].x_advance;
            }
        }
    }
    if (p->hyph_adv[item] < 0)
        return false;
    *font = p->hyph_font[item];
    *gid = p->hyph_gid[item];
    *adv = p->hyph_adv[item];
    return true;
}

/* the characters a hyphen may go before: the hyphenator's points of the
 * whole text, kept where they cut a left-to-right word at a character
 * boundary */
static bool hyphen_points(fdk_paragraph *p)
{
    if (!p->hyph || p->vertical || p->n_ch == 0)
        return true;
    p->hyph_adv = malloc(sizeof(int) * (size_t)(p->n_items > 0 ? p->n_items : 1));
    p->hyph_gid = calloc((size_t)(p->n_items > 0 ? p->n_items : 1), sizeof(uint32_t));
    p->hyph_font = calloc((size_t)(p->n_items > 0 ? p->n_items : 1), sizeof(fdk_font *));
    p->hyph_point = calloc((size_t)p->n_ch, 1);
    int *points = malloc(sizeof(int) * (size_t)(p->n_ch + 1));
    if (!p->hyph_adv || !p->hyph_gid || !p->hyph_font || !p->hyph_point || !points)
        return false;
    for (int i = 0; i < p->n_items; i++)
        p->hyph_adv[i] = -1;
    int n = fdk_hyphenator_points(p->hyph, p->text, p->len, points, p->n_ch + 1);
    if (n < 0)
        n = 0; /* text the hyphenator refuses: no hyphenation */
    if (n > p->n_ch + 1)
        n = p->n_ch + 1;
    for (int k = 0; k < n; k++) {
        int c = char_index(p, points[k]);
        if (c > 0 && c < p->n_ch && p->levels[c] == 0 && p->levels[c - 1] == 0 && !p->inside[c])
            p->hyph_point[c] = 1;
    }
    free(points);
    return true;
}

static int line_height_of(const fdk_paragraph *p, const fdk_font *f)
{
    if (p->line_height)
        return p->line_height;
    return f ? fdk_font_line_height_266(f) : 64 * 16;
}

/* break the text into lines at the wrap width */
/* a character that is trimmed at a line's end */
static bool line_space(fdk_paragraph *p, int i)
{
    return p->ch[i].cp == ' ';
}

static bool break_lines(fdk_paragraph *p)
{
    int i = 0;
    while (i < p->n_ch) {
        int last_break = -1; /* the last break opportunity that fits */
        int w = 0, w_content = 0, j = i;
        int limit = p->width;
        if (limit && p->n_lines == 0)
            limit = limit > p->indent ? limit - p->indent : 0;
        bool forced = false;
        int g0, g1;
        int reached = -1; /* the last glyph counted so far */
        int fit = i; /* where an unbreakable stretch stops fitting */
        /* the last hyphen point of a word that does not fit: the line
         * may end there, with the hyphen after it */
        int last_hyph = -1;
        for (; j < p->n_ch; j++) {
            if (j > i && can_break(p, j)) {
                if (is_mandatory(p->ch[j].cp)) {
                    forced = true;
                    break;
                }
                /* the line's width leaves the trimmed spaces out */
                if (!limit || w_content <= limit) {
                    last_break = j;
                } else {
                    break; /* beyond the width: the line ends at the last that fit */
                }
            }
            /* a glyph shared by the characters of a cluster (a ligature)
             * is counted with its first character only */
            glyph_range(p, j, j + 1, &g0, &g1);
            if (g1 > reached) {
                w += range_width(p, reached > g0 ? reached : g0, g1);
                reached = g1;
            }
            if (!line_space(p, j)) {
                w_content = w;
                if (limit && w > limit && fit == i)
                    fit = j > i ? j : j + 1;
            }
            /* a hyphen may go before the next character when the
             * characters up to here and the hyphen fit the line; a
             * break opportunity that fits lies further and wins */
            if (limit && p->hyph_point && j + 1 < p->n_ch && p->hyph_point[j + 1] &&
                j + 1 > last_break) {
                /* the item of the letter before the point */
                int item = g1 > g0 ? p->glyphs[g1 - 1].item : -1;
                const fdk_font *hf;
                uint32_t hg;
                int adv;
                if (hyphen_of_item(p, item, &hf, &hg, &adv) && w + adv <= limit)
                    last_hyph = j + 1;
            }
        }
        int line_end = j;
        bool hyphenated = false;
        bool overflows = j < p->n_ch || (limit && w_content > limit);
        /* the text's end closes the line only when its content fits; a
         * hyphen point of the word that does not fit lies further than
         * the last break opportunity that fits and wins, else that
         * opportunity ends the line */
        if (!forced && last_hyph > i && last_hyph > last_break && overflows) {
            line_end = last_hyph;
            hyphenated = true;
        } else if (!forced && last_break > i && overflows) {
            line_end = last_break;
        } else if (!forced && last_break < 0 && fit > i) {
            /* no opportunity fits: the stretch is cut where it stops
             * fitting, at a character boundary */
            line_end = fit;
            while (line_end < p->n_ch && p->inside[line_end])
                line_end++;
        }
        if (line_end == i && j < p->n_ch && !forced)
            line_end = j > i ? j : i + 1; /* at least one character */
        glyph_range(p, i, line_end, &g0, &g1);
        int start = p->ch[i].off;
        int end = line_end < p->n_ch ? p->ch[line_end].off : p->len;
        /* the spaces before the break are no line's content */
        int content = line_end;
        while (content > i && line_space(p, content - 1))
            content--;
        int content_end = content < p->n_ch ? p->ch[content].off : p->len;
        int break_end = end;
        if (forced) {
            /* the break characters belong to no line; CRLF is one break */
            int k = j + 1;
            if (p->ch[j].cp == '\r' && k < p->n_ch && p->ch[k].cp == '\n')
                k++;
            break_end = k < p->n_ch ? p->ch[k].off : p->len;
            while (g1 > g0 && p->glyphs[g1 - 1].start >= end)
                g1--;
        }
        if (!add_line(p, start, content_end, break_end, g0, g1, forced))
            return false;
        p->lines[p->n_lines - 1].indent = p->n_lines == 1 ? p->indent : 0;
        if (hyphenated) {
            /* the hyphen: a glyph after the text's, in the style of the
             * letter before the cut, at the byte the next line starts */
            int hg0, hg1;
            glyph_range(p, line_end - 1, line_end, &hg0, &hg1);
            int item = hg1 > hg0 ? p->glyphs[hg1 - 1].item : -1;
            const fdk_font *hf;
            uint32_t gid;
            int adv;
            if (!hyphen_of_item(p, item, &hf, &gid, &adv))
                return false;
            int hyph = p->n_glyphs;
            if (!add_glyph(p, item, hf, gid, adv, 0, 0, content_end, content_end, GL_HYPHEN))
                return false;
            p->lines[p->n_lines - 1].hyph = hyph;
        }
        i = forced ? char_index(p, break_end) : line_end;
    }
    /* a text that ends in a line break has an empty line after it */
    if (p->n_lines && p->lines[p->n_lines - 1].mandatory &&
        p->lines[p->n_lines - 1].break_end >= p->len) {
        if (!add_line(p, p->len, p->len, p->len, p->n_glyphs, p->n_glyphs, false))
            return false;
        p->lines[p->n_lines - 1].indent = p->n_lines == 1 ? p->indent : 0;
    }
    return true;
}

/* the default tab step: 8 spaces of the paragraph font */
static int default_tab(fdk_paragraph *p)
{
    if (!p->font)
        return 8 * 64 * 16;
    int sp = fdk_text_width_266(p->font, " ", 1);
    return sp > 0 ? sp * 8 : 8 * 64 * 16;
}

/* the width of a tab at a logical pen position: up to the next stop */
/* the first tab stop after a position; false when there is none */
static bool next_stop(fdk_paragraph *p, int after, int *align, int *pos)
{
    int found = -1;
    for (int t = 0; t < p->n_tabs; t++)
        if (p->tabs[t].position > after && (found < 0 || p->tabs[t].position < found)) {
            found = p->tabs[t].position;
            *align = (int)p->tabs[t].align;
        }
    if (found < 0)
        return false;
    *pos = found;
    return true;
}

/* the grid's next stop (a grid of 8 spaces when there are no stops) */
static int grid_stop(fdk_paragraph *p, int after)
{
    int def = default_tab(p);
    return (after / def + 1) * def;
}


/* the exact tab widths of a line: a left stop advances the pen to the
 * stop; a right or center stop leaves room for the text up to the
 * next tab or the line's end */
static void place_tabs(fdk_paragraph *p, pline *l)
{
    int pen = l->indent;
    for (int g = l->g0; g < l->g1; g++) {
        pglyph *gl = &p->glyphs[g];
        if (!(gl->flags & GL_TAB)) {
            if (!(gl->flags & GL_HIDDEN))
                pen += p->glyphs[g].w;
            continue;
        }
        /* the text after the tab, up to the next one */
        int seg = 0;
        for (int h = g + 1; h < l->g1; h++) {
            if (p->glyphs[h].flags & GL_TAB)
                break;
            if (!(p->glyphs[h].flags & GL_HIDDEN))
                seg += p->glyphs[h].w;
        }
        /* the nearest stop the text fits at: a right or center stop
         * whose text would start before the pen is passed over for the
         * next one, and the last one is then taken as a left stop (the
         * text starts there) */
        int w = 0, from = pen;
        for (;;) {
            int align = FDK_TAB_LEFT, pos;
            if (!next_stop(p, from, &align, &pos))
                pos = grid_stop(p, from), align = FDK_TAB_LEFT;
            int need = align == FDK_TAB_RIGHT   ? pos - seg - pen
                       : align == FDK_TAB_CENTER ? pos - seg / 2 - pen
                                                 : pos - pen;
            if (need >= 0) {
                w = need;
                break;
            }
            int a2, p2;
            if (next_stop(p, pos, &a2, &p2)) {
                from = pos;
                continue;
            }
            w = pos - pen;
            break;
        }
        p->glyphs[g].w = w;
        pen += w;
    }
}

/* the trailing spaces of a line take no width and are not drawn */
static void trim_spaces(fdk_paragraph *p, pline *l)
{
    for (int g = l->g1 - 1; g >= l->g0; g--) {
        pglyph *gl = &p->glyphs[g];
        if (gl->flags & (GL_TAB | GL_ELLIPSIS))
            break;
        if (gl->end - gl->start == 1 && p->text[gl->start] == ' ') {
            gl->flags |= GL_HIDDEN;
            p->glyphs[g].w = 0;
        } else
            break;
    }
}

/* is a character upright in vertical writing (ideographs, kana, the
 * CJK punctuation and iteration marks)? */
static bool upright_char(const fdk_paragraph *p, const pglyph *gl)
{
    if (gl->flags & (GL_TAB | GL_ELLIPSIS) || gl->start < 0)
        return false;
    int i = char_index((fdk_paragraph *)p, gl->start);
    if (i >= p->n_ch)
        return false;
    uint32_t cp = p->ch[i].cp;
    if (cp >= 0x3000 && cp <= 0x303F)
        return true; /* the CJK punctuation and iteration marks */
    const char *c = fdk__script_code(p->scripts[i]);
    static const char *const codes[] = { "Hani", "Hira", "Kana", "Bopo", "Tang" };
    for (size_t k = 0; k < sizeof codes / sizeof codes[0]; k++)
        if (!strncmp(c, codes[k], 4))
            return true;
    return false;
}

/* ---- placing a line ---------------------------------------------------- */

static bool add_edge(fdk_paragraph *p, int x, int byte, int affinity, int trailing, int glyph)
{
    GROW(p->edges, p->cap_edges, p->n_edges, edge);
    edge *e = &p->edges[p->n_edges++];
    e->x = x;
    e->byte = byte;
    e->affinity = (uint8_t)affinity;
    e->trailing = (uint8_t)trailing;
    e->glyph = glyph;
    return true;
}

static int cmp_edge(const void *a, const void *b)
{
    const edge *x = a, *y = b;
    if (x->x != y->x)
        return x->x < y->x ? -1 : 1;
    return x->byte < y->byte ? -1 : x->byte > y->byte ? 1 : 0;
}

static int glyph_level(fdk_paragraph *p, int g)
{
    int it = p->glyphs[g].item;
    return it >= 0 ? p->items[it].level : p->base;
}

/* the bidi runs of a line in visual order with their positions, the
 * justification, the alignment and the line box */
static bool place_line(fdk_paragraph *p, int li, int *y)
{
    pline *l = &p->lines[li];
    int n = l->g1 - l->g0;
    trim_spaces(p, l);
    place_tabs(p, l);
    /* L1: a trailing run of whitespace takes the paragraph level */
    uint8_t *lvl = malloc((size_t)(n > 0 ? n : 1));
    int *run_start = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int *run_level = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int *order = malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    if (!lvl || !run_start || !run_level || !order) {
        free(lvl);
        free(run_start);
        free(run_level);
        free(order);
        return false;
    }
    for (int k = 0; k < n; k++)
        lvl[k] = (uint8_t)glyph_level(p, l->g0 + k);
    for (int k = n - 1; k >= 0; k--) {
        const pglyph *gl = &p->glyphs[l->g0 + k];
        bool ws = (gl->flags & GL_HIDDEN) ||
                  (gl->end - gl->start == 1 &&
                   (p->text[gl->start] == ' ' || p->text[gl->start] == '\t'));
        if (!ws)
            break;
        lvl[k] = (uint8_t)p->base;
    }
    int nr = 0;
    for (int k = 0; k < n; k++) {
        if (nr == 0 || lvl[k] != lvl[k - 1])
            run_start[nr++] = k;
        run_level[nr - 1] = lvl[k];
    }
    free(lvl);
    /* L2: from the highest level down to the lowest odd one, reverse
     * every stretch of runs at that level or higher */
    int maxl = 0, minodd = 255;
    for (int r = 0; r < nr; r++) {
        if (run_level[r] > maxl)
            maxl = run_level[r];
        if (run_level[r] % 2 && run_level[r] < minodd)
            minodd = run_level[r];
    }
    for (int r = 0; r < nr; r++)
        order[r] = r;
    for (int lv = maxl; lv >= minodd && lv >= 1; lv--) {
        int a = 0;
        while (a < nr) {
            if (run_level[order[a]] < lv) {
                a++;
                continue;
            }
            int b = a;
            while (b + 1 < nr && run_level[order[b + 1]] >= lv)
                b++;
            for (int t = 0; t < (b - a + 1) / 2; t++) {
                int tmp = order[a + t];
                order[a + t] = order[b - t];
                order[b - t] = tmp;
            }
            a = b + 1;
        }
    }
    /* justification: the slack goes to the spaces that are not trimmed */
    int natural = 0, n_spaces = 0, slack = 0;
    for (int k = 0; k < n; k++)
        natural += p->glyphs[l->g0 + k].w;
    if (l->hyph >= 0)
        natural += p->glyphs[l->hyph].w;
    int room = p->width ? p->width - l->indent - natural : 0;
    if (p->align == FDK_TEXT_ALIGN_JUSTIFY && !l->mandatory && li + 1 < p->n_lines && room > 0) {
        for (int k = 0; k < n; k++) {
            const pglyph *gl = &p->glyphs[l->g0 + k];
            if (!(gl->flags & (GL_HIDDEN | GL_TAB | GL_ELLIPSIS)) && gl->end - gl->start == 1 &&
                p->text[gl->start] == ' ')
                n_spaces++;
        }
        slack = n_spaces ? room : 0;
    }
    int x = l->indent, given = 0;
    int first_vrun = p->n_vruns;
    for (int r = 0; r < nr; r++) {
        int run = order[r];
        int k0 = run_start[run];
        int ke = run + 1 < nr ? run_start[run + 1] : n;
        bool rtl = run_level[run] % 2 == 1;
        int run_x = x;
        for (int t = 0; t < ke - k0; t++) {
            int k = rtl ? ke - 1 - t : k0 + t;
            pglyph *gl = &p->glyphs[l->g0 + k];
            int adv = p->glyphs[l->g0 + k].w;
            if (slack && !(gl->flags & (GL_HIDDEN | GL_TAB | GL_ELLIPSIS)) &&
                gl->end - gl->start == 1 && p->text[gl->start] == ' ') {
                adv += slack / n_spaces + (given < slack % n_spaces ? 1 : 0);
                given++;
            }
            gl->x = x;
            p->glyphs[l->g0 + k].w = adv;
            x += adv;
        }
        GROW(p->vruns, p->cap_vruns, p->n_vruns, vrun);
        vrun *vr = &p->vruns[p->n_vruns++];
        vr->g0 = l->g0 + k0;
        vr->g1 = l->g0 + ke;
        vr->x = run_x;
        vr->level = (uint8_t)run_level[run];
        vr->rtl = rtl;
    }
    free(order);
    free(run_start);
    free(run_level);
    l->first_vrun = first_vrun;
    l->n_vruns = p->n_vruns - first_vrun;
    /* the hyphen ends the content: the word before it is the line's last
     * in logical and in visual order */
    if (l->hyph >= 0) {
        p->glyphs[l->hyph].x = x;
        x += p->glyphs[l->hyph].w;
    }
    l->width = x;
    /* alignment inside the wrap width */
    int shift = 0;
    if (p->width) {
        int free_ = p->width - x;
        if (p->align == FDK_TEXT_ALIGN_CENTER)
            shift = free_ / 2;
        else if (p->align == FDK_TEXT_ALIGN_END)
            shift = p->base ? 0 : free_;
        else if (p->base)
            shift = free_; /* start and justify align right in RTL */
    }
    if (shift) {
        for (int r = first_vrun; r < p->n_vruns; r++)
            p->vruns[r].x += shift;
        for (int g = l->g0; g < l->g1; g++)
            p->glyphs[g].x += shift;
        if (l->hyph >= 0)
            p->glyphs[l->hyph].x += shift;
        x += shift;
    }
    l->shift = shift;
    /* the caret edges: every content glyph's leading and trailing edge */
    l->first_edge = p->n_edges;
    for (int r = first_vrun; r < p->n_vruns; r++) {
        const vrun *vr = &p->vruns[r];
        int pen = vr->x;
        for (int t = 0; t < vr->g1 - vr->g0; t++) {
            int k = vr->rtl ? vr->g1 - 1 - t : vr->g0 + t;
            const pglyph *gl = &p->glyphs[k];
            int adv = p->glyphs[k].w;
            if (gl->flags & GL_ELLIPSIS) {
                pen += adv;
                continue;
            }
            if (vr->rtl) {
                if (!add_edge(p, pen + adv, gl->start, FDK_AFFINITY_BEFORE, 0, k) ||
                    !add_edge(p, pen, gl->end, FDK_AFFINITY_AFTER, 1, k))
                    return false;
            } else {
                if (!add_edge(p, pen, gl->start, FDK_AFFINITY_BEFORE, 0, k) ||
                    !add_edge(p, pen + adv, gl->end, FDK_AFFINITY_AFTER, 1, k))
                    return false;
            }
            pen += adv;
        }
    }
    if (l->hyph >= 0) {
        /* the hyphen's edges: the byte where the next line starts, before
         * and after it */
        const pglyph *hg = &p->glyphs[l->hyph];
        if (!add_edge(p, hg->x, hg->start, FDK_AFFINITY_BEFORE, 0, l->hyph) ||
            !add_edge(p, hg->x + hg->w, hg->end, FDK_AFFINITY_AFTER, 1, l->hyph))
            return false;
    }
    l->n_edges = p->n_edges - l->first_edge;
    if (l->n_edges > 1)
        qsort(p->edges + l->first_edge, (size_t)l->n_edges, sizeof(edge), cmp_edge);
    /* the line box: the tallest fonts on the line. A line is as tall as
     * the fonts' own line height (ascent + descent + the hhea line gap,
     * fdk_font_line_height_266) and never shorter than the tallest
     * ascent over the deepest descent, so two fonts with different
     * gaps still keep their ink apart */
    int ascent = 0, descent = 0, own = 0;
    for (int k = l->g0; k < l->g1; k++) {
        const pglyph *gl = &p->glyphs[k];
        if (!gl->font || (gl->flags & GL_HIDDEN))
            continue;
        int a = fdk_font_ascent_266(gl->font);
        int d = fdk_font_descent_266(gl->font);
        int h = fdk_font_line_height_266(gl->font);
        if (a > ascent)
            ascent = a;
        if (d > descent)
            descent = d;
        if (h > own)
            own = h;
    }
    if (!ascent && !descent && p->font) {
        ascent = fdk_font_ascent_266(p->font);
        descent = fdk_font_descent_266(p->font);
        own = fdk_font_line_height_266(p->font);
    }
    int ink_box = ascent + descent;
    if (own > ink_box)
        ink_box = own;
    int lh = p->line_height ? p->line_height : ink_box;
    if (lh <= 0)
        lh = 64 * 16;
    l->height = lh;
    l->ascent = ascent + (lh - ascent - descent) / 2; /* half-leading above */
    l->baseline = *y + l->ascent;
    *y += lh;
    return true;
}

/* ---- elision ----------------------------------------------------------- */

/* the glyphs of the ellipsis (the paragraph font, the base level) */
static bool ellipsis_glyphs(fdk_paragraph *p, int *g0, int *n)
{
    const char *e = p->ellipsis ? p->ellipsis : "\xE2\x80\xA6";
    int len = (int)strlen(e);
    fdk_shaped_glyph gs[64];
    const fdk_font *fonts[64];
    if (!p->font)
        return false;
    int k = fdk__shape_run(p->font, e, len, gs, fonts, 64);
    if (k <= 0)
        return false;
    *g0 = p->n_glyphs;
    for (int i = 0; i < k; i++)
        if (!add_glyph(p, -1, fonts[i], gs[i].gid, gs[i].x_advance, gs[i].x_offset, gs[i].y_offset,
                       0, 0, GL_ELLIPSIS))
            return false;
    *n = k;
    return true;
}

/* keep max_lines lines; the last one ends in an ellipsis where the
 * text that fits stops */
static bool elide(fdk_paragraph *p)
{
    if (p->max_lines <= 0 || p->n_lines <= p->max_lines)
        return true;
    int keep = p->max_lines;
    int g_end = p->lines[keep].g0; /* the first glyph of the first line left out */
    p->n_lines = keep;
    p->ellipsized = 1;
    pline *l = &p->lines[keep - 1];
    int eg0, en;
    if (!ellipsis_glyphs(p, &eg0, &en))
        return false;
    int ew = range_width(p, eg0, eg0 + en);
    int limit = p->width ? p->width - l->indent : 0;
    /* the last break opportunity that fits with the ellipsis */
    int cut = -1, w = 0, reached = -1;
    int i0 = char_index(p, l->start);
    for (int i = i0; i < p->n_ch && p->ch[i].off < l->end; i++) {
        if (i > i0 && can_break(p, i) && (!limit || w + ew <= limit))
            cut = p->ch[i].off;
        int gg0, gg1;
        /* a glyph shared by the characters of a cluster counts once */
        glyph_range(p, i, i + 1, &gg0, &gg1);
        if (gg1 > reached) {
            w += range_width(p, reached > gg0 ? reached : gg0, gg1);
            reached = gg1;
        }
        if (limit && w + ew > limit && cut < 0) {
            /* the first text does not fit: cut where it stops fitting */
            cut = p->ch[i].off > l->start ? p->ch[i].off : l->end;
            break;
        }
    }
    if (cut < 0 || cut > l->end)
        cut = l->end;
    while (cut > l->start && p->text[cut - 1] == ' ')
        cut--; /* the spaces before the cut are no content */
    l->cut = cut;
    l->end = cut;
    l->hyph = -1; /* the ellipsis takes the hyphen's place */
    int g1 = l->g0;
    while (g1 < g_end && p->glyphs[g1].start < cut)
        g1++;
    /* the ellipsis follows the content; the glyphs beyond it are gone */
    for (int i = 0; i < en; i++) {
        p->glyphs[g1 + i] = p->glyphs[eg0 + i];
    }
    l->g1 = g1 + en;
    p->n_glyphs = g1 + en;
    return true;
}

/* ---- the layout -------------------------------------------------------- */

static int paragraph_base(fdk_paragraph *p)
{
    uint32_t *cps = malloc((size_t)(p->n_ch > 0 ? p->n_ch : 1) * sizeof *cps);
    if (!cps)
        return 0;
    for (int i = 0; i < p->n_ch; i++)
        cps[i] = p->ch[i].cp;
    int base = fdk__bidi_base(cps, p->n_ch);
    free(cps);
    return base;
}

static int column_width(fdk_paragraph *p)
{
    int w = 0;
    for (int li = 0; li < p->n_lines; li++)
        if (p->lines[li].height > w)
            w = p->lines[li].height;
    return w;
}

static bool layout(fdk_paragraph *p)
{
    free_layout(p);
    p->extent_h = p->extent_v = 0;
    p->ellipsized = 0;
    int cap = p->len + 1;
    p->ch = malloc((size_t)cap * sizeof *p->ch);
    p->scripts = malloc((size_t)cap * sizeof *p->scripts);
    p->levels = malloc((size_t)cap * sizeof *p->levels);
    if (!p->ch || !p->scripts || !p->levels)
        return false;
    p->n_ch = fdk__seg_analyze(p->text, p->len, p->break_flags, p->ch, cap);
    if (p->n_ch < 0)
        return false;
    fdk__seg_scripts(p->ch, p->n_ch, p->scripts);
    p->base = p->direction == FDK_TEXT_LTR   ? 0
              : p->direction == FDK_TEXT_RTL ? 1
                                             : paragraph_base(p);
    if (p->n_ch == 0) {
        int lh = line_height_of(p, p->font);
        if (!add_line(p, 0, 0, p->len, 0, 0, true))
            return false;
        pline *l = &p->lines[0];
        l->height = lh;
        l->ascent = p->font ? fdk_font_ascent_266(p->font) +
                                 (lh - fdk_font_ascent_266(p->font) -
                                  fdk_font_descent_266(p->font)) / 2
                            : lh * 3 / 4;
        l->baseline = l->ascent;
        p->extent_v = lh;
        return true;
    }
    uint32_t *cps = malloc((size_t)p->n_ch * sizeof *cps);
    if (!cps)
        return false;
    for (int i = 0; i < p->n_ch; i++)
        cps[i] = p->ch[i].cp;
    bool ok = fdk__bidi_levels(cps, p->n_ch, p->base, p->levels);
    free(cps);
    if (!ok || !itemize(p) || !shape(p))
        return false;
    p->n_shaped = p->n_glyphs;
    if (!hyphen_points(p) || !break_lines(p) || !elide(p))
        return false;
    int y = 0;
    for (int li = 0; li < p->n_lines; li++)
        if (!place_line(p, li, &y))
            return false;
    p->extent_v = y;
    for (int li = 0; li < p->n_lines; li++) {
        int w = p->lines[li].width;
        if (w > p->extent_h)
            p->extent_h = w;
    }
    return true;
}

static bool ensure(fdk_paragraph *p)
{
    if (!p)
        return false;
    if (p->stale) {
        p->stale = false;
        p->failed = !layout(p);
    }
    return !p->failed;
}

/* ---- coordinates ------------------------------------------------------- */

static int line_top(fdk_paragraph *p, int li)
{
    int y = 0;
    for (int i = 0; i < li; i++)
        y += p->lines[i].height;
    return y;
}

/* a point of line li given in the line's own horizontal coordinates
 * (hx from the line's start, hy from its top): horizontal writing
 * stacks the lines; vertical writing turns every line into a column,
 * its top edge on the right, the columns from right to left */
static void line_point(fdk_paragraph *p, int li, int hx, int hy, int *x, int *y)
{
    if (!p->vertical) {
        *x = hx;
        *y = line_top(p, li) + hy;
        return;
    }
    int col = column_width(p);
    *x = (p->n_lines - 1 - li) * col + (col - hy);
    *y = hx;
}

/* the line at a paragraph point, -1 when outside */
static int line_at(fdk_paragraph *p, int x, int y)
{
    if (p->vertical) {
        int col = column_width(p);
        if (col <= 0 || x < 0)
            return -1;
        int li = p->n_lines - 1 - x / col;
        return li >= 0 && li < p->n_lines ? li : -1;
    }
    int top = 0;
    for (int li = 0; li < p->n_lines; li++) {
        top += p->lines[li].height;
        if (y < top)
            return li;
    }
    return -1;
}

/* the horizontal coordinates of a paragraph point on its line */
static void line_coords(fdk_paragraph *p, int li, int x, int y, int *hx, int *hy)
{
    if (!p->vertical) {
        *hx = x;
        *hy = y - line_top(p, li);
        return;
    }
    int col = column_width(p);
    *hx = y;
    *hy = col - (x - (p->n_lines - 1 - li) * col);
}

/* ---- API: lifetime and settings ---------------------------------------- */

fdk_paragraph *fdk_paragraph_create(const char *utf8, int len)
{
    if (!utf8 && len > 0)
        return NULL;
    if (len < 0)
        len = utf8 ? (int)strlen(utf8) : 0;
    if (len < 0)
        return NULL;
    fdk_paragraph *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->text = malloc((size_t)len + 1);
    if (!p->text) {
        free(p);
        return NULL;
    }
    if (len)
        memcpy(p->text, utf8, (size_t)len);
    p->text[len] = 0;
    p->len = len;
    p->stale = true;
    p->direction = FDK_TEXT_AUTO;
    p->align = FDK_TEXT_ALIGN_START;
    return p;
}

void fdk_paragraph_destroy(fdk_paragraph *p)
{
    if (!p)
        return;
    free_layout(p);
    free(p->text);
    free(p->styles);
    free(p->tabs);
    free(p->ellipsis);
    free(p);
}

int fdk_paragraph_add_style(fdk_paragraph *p, const fdk_run_style *s)
{
    if (!p || !s || s->start < 0 || s->start > p->len || (s->end >= 0 && s->end < s->start))
        return -1;
    if (p->n_styles >= p->cap_styles) {
        int nc = p->cap_styles ? p->cap_styles * 2 : 8;
        pstyle *ns = realloc(p->styles, (size_t)nc * sizeof *ns);
        if (!ns)
            return -1;
        p->styles = ns;
        p->cap_styles = nc;
    }
    pstyle *d = &p->styles[p->n_styles++];
    d->start = s->start;
    d->end = s->end;
    d->font = s->font;
    d->fg = s->foreground;
    d->bg = s->background;
    d->underline = s->underline;
    d->strike = s->strike;
    d->rise = s->rise;
    p->stale = true;
    return p->n_styles - 1;
}

void fdk_paragraph_clear_styles(fdk_paragraph *p)
{
    if (!p)
        return;
    p->n_styles = 0;
    p->stale = true;
}

void fdk_paragraph_set_font(fdk_paragraph *p, const fdk_font *font)
{
    if (!p)
        return;
    p->font = font;
    p->stale = true;
}

const fdk_font *fdk_paragraph_font(const fdk_paragraph *p)
{
    return p ? p->font : NULL;
}

void fdk_paragraph_set_width(fdk_paragraph *p, int width266)
{
    if (!p)
        return;
    p->width = width266 > 0 ? width266 : 0;
    p->stale = true;
}

void fdk_paragraph_set_line_height(fdk_paragraph *p, int height266)
{
    if (!p)
        return;
    p->line_height = height266 > 0 ? height266 : 0;
    p->stale = true;
}

void fdk_paragraph_set_indent(fdk_paragraph *p, int indent266)
{
    if (!p)
        return;
    p->indent = indent266 > 0 ? indent266 : 0;
    p->stale = true;
}

void fdk_paragraph_set_max_lines(fdk_paragraph *p, int lines)
{
    if (!p)
        return;
    p->max_lines = lines > 0 ? lines : 0;
    p->stale = true;
}

void fdk_paragraph_set_ellipsis(fdk_paragraph *p, const char *utf8)
{
    if (!p)
        return;
    free(p->ellipsis);
    p->ellipsis = utf8 && *utf8 ? strdup(utf8) : NULL;
    p->stale = true;
}

void fdk_paragraph_set_direction(fdk_paragraph *p, fdk_text_direction dir)
{
    if (!p)
        return;
    p->direction = dir;
    p->stale = true;
}

void fdk_paragraph_set_align(fdk_paragraph *p, fdk_text_align align)
{
    if (!p)
        return;
    p->align = align;
    p->stale = true;
}

/* The line breaking flags (FDK_LINE_BREAK_CHINESE treats the small
 * kana as ideographs, so a line may start before them). */
void fdk_paragraph_set_hyphenator(fdk_paragraph *p, const fdk_hyphenator *h)
{
    if (!p || p->hyph == h)
        return;
    p->hyph = h;
    p->stale = true;
}

const fdk_hyphenator *fdk_paragraph_hyphenator(const fdk_paragraph *p)
{
    return p ? p->hyph : NULL;
}

void fdk_paragraph_set_line_break_flags(fdk_paragraph *p, int flags)
{
    if (!p)
        return;
    flags &= FDK_LINE_BREAK_CHINESE;
    if (p->break_flags != flags) {
        p->break_flags = flags;
        p->stale = true;
    }
}

void fdk_paragraph_set_vertical(fdk_paragraph *p, bool vertical)
{
    if (!p)
        return;
    p->vertical = vertical;
    p->stale = true;
}

int fdk_paragraph_add_tab_stop(fdk_paragraph *p, int position266, fdk_tab_align align)
{
    if (!p || position266 < 0 || align < FDK_TAB_LEFT || align > FDK_TAB_CENTER)
        return -1;
    for (int i = 0; i < p->n_tabs; i++)
        if (p->tabs[i].position == position266)
            return -1;
    if (p->n_tabs >= p->cap_tabs) {
        int nc = p->cap_tabs ? p->cap_tabs * 2 : 8;
        fdk_tab_stop *nt = realloc(p->tabs, (size_t)nc * sizeof *nt);
        if (!nt)
            return -1;
        p->tabs = nt;
        p->cap_tabs = nc;
    }
    p->tabs[p->n_tabs].position = position266;
    p->tabs[p->n_tabs].align = align;
    p->n_tabs++;
    p->stale = true;
    return p->n_tabs - 1;
}

void fdk_paragraph_clear_tabs(fdk_paragraph *p)
{
    if (!p)
        return;
    p->n_tabs = 0;
    p->stale = true;
}

/* ---- API: queries ------------------------------------------------------ */

int fdk_paragraph_line_count(const fdk_paragraph *p)
{
    return ensure((fdk_paragraph *)p) ? p->n_lines : 0;
}

int fdk_paragraph_width_266(const fdk_paragraph *p)
{
    if (!ensure((fdk_paragraph *)p))
        return 0;
    return p->vertical ? column_width((fdk_paragraph *)p) * p->n_lines : p->extent_h;
}

int fdk_paragraph_height_266(const fdk_paragraph *p)
{
    if (!ensure((fdk_paragraph *)p))
        return 0;
    return p->vertical ? p->extent_h : p->extent_v;
}

bool fdk_paragraph_ellipsized(const fdk_paragraph *p)
{
    return ensure((fdk_paragraph *)p) ? p->ellipsized != 0 : false;
}

bool fdk_paragraph_line(const fdk_paragraph *p, int index, fdk_line_info *out)
{
    if (!p || !out || index < 0 || !ensure((fdk_paragraph *)p) || index >= p->n_lines)
        return false;
    fdk_paragraph *q = (fdk_paragraph *)p;
    const pline *l = &q->lines[index];
    out->start = l->start;
    out->end = l->end;
    out->height = l->height;
    out->ascent = l->ascent;
    if (!p->vertical) {
        out->x = l->indent + l->shift;
        out->y = line_top(q, index);
        out->width = l->width - l->indent;
        out->baseline = l->baseline;
    } else {
        /* a column: as wide as every column, as long as the content */
        int col = column_width(q);
        out->x = (q->n_lines - 1 - index) * col;
        out->y = l->indent + l->shift;
        out->width = col;
        out->height = l->width - l->indent;
        out->baseline = out->x + col - l->ascent;
    }
    return true;
}

/* the carets at a place, in the order a hit test takes them: the
 * line's own bytes first, then the base direction's runs (a character
 * typed at such a caret lands where it is drawn), then the byte
 * furthest in the direction looked */
static bool edge_before(fdk_paragraph *q, pline *l, const edge *a, const edge *b, int dir)
{
    bool ia = a->byte >= l->start && a->byte <= l->end;
    bool ib = b->byte >= l->start && b->byte <= l->end;
    if (ia != ib)
        return ia;
    int la = glyph_level(q, a->glyph) % 2, lb = glyph_level(q, b->glyph) % 2;
    bool pa = la == q->base % 2, pb = lb == q->base % 2;
    if (pa != pb)
        return pa;
    return dir > 0 ? a->byte > b->byte : a->byte < b->byte;
}

static void line_ends(fdk_paragraph *q, int li, int *first, int *last, fdk_caret_affinity *fa,
                      fdk_caret_affinity *la)
{
    pline *l = &q->lines[li];
    edge *e = q->edges + l->first_edge;
    int lo = -1, hi = -1;
    for (int i = 0; i < l->n_edges; i++) {
        if (lo < 0 || e[i].x < e[lo].x ||
            (e[i].x == e[lo].x && edge_before(q, l, &e[i], &e[lo], -1)))
            lo = i;
        if (hi < 0 || e[i].x > e[hi].x ||
            (e[i].x == e[hi].x && edge_before(q, l, &e[i], &e[hi], 1)))
            hi = i;
    }
    *first = lo >= 0 ? e[lo].byte : l->start;
    *last = hi >= 0 ? e[hi].byte : l->end;
    if (fa)
        *fa = lo >= 0 ? (fdk_caret_affinity)e[lo].affinity : FDK_AFFINITY_BEFORE;
    if (la)
        *la = hi >= 0 ? (fdk_caret_affinity)e[hi].affinity : FDK_AFFINITY_AFTER;
}

/* ---- drawing ----------------------------------------------------------- */

static void rect_out(fdk_paragraph *p, int li, int hx0, int hx1, fdk_rect_266 *r);
static int caret_hx(fdk_paragraph *q, int li, int byte, fdk_caret_affinity affinity, int *found);

/* boxes of a logical byte range on one line, in visual order */
static int line_rects(fdk_paragraph *p, int li, int start, int end, fdk_rect_266 *out, int cap)
{
    pline *l = &p->lines[li];
    int n = 0, run_start = -1, run_end = -1;
    for (int r = l->first_vrun; r < l->first_vrun + l->n_vruns; r++) {
        const vrun *vr = &p->vruns[r];
        for (int t = 0; t < vr->g1 - vr->g0; t++) {
            int k = vr->rtl ? vr->g1 - 1 - t : vr->g0 + t;
            const pglyph *gl = &p->glyphs[k];
            bool in = gl->start < end && gl->end > start && !(gl->flags & GL_HIDDEN) &&
                      (l->cut < 0 || gl->start < l->cut);
            if (!in)
                continue;
            if (run_start < 0) {
                run_start = gl->x;
                run_end = gl->x + p->glyphs[k].w;
            } else if (gl->x <= run_end) {
                if (gl->x + p->glyphs[k].w > run_end)
                    run_end = gl->x + p->glyphs[k].w;
            } else {
                if (n < cap)
                    rect_out(p, li, run_start, run_end, &out[n]);
                n++;
                run_start = gl->x;
                run_end = gl->x + p->glyphs[k].w;
            }
        }
    }
    if (run_start >= 0) {
        if (n < cap)
            rect_out(p, li, run_start, run_end, &out[n]);
        n++;
    }
    return n;
}

static void rect_out(fdk_paragraph *p, int li, int hx0, int hx1, fdk_rect_266 *r)
{
    int x0, y0, x1, y1;
    line_point(p, li, hx0, 0, &x0, &y0);
    line_point(p, li, hx1, p->lines[li].height, &x1, &y1);
    r->x = x0 < x1 ? x0 : x1;
    r->y = y0 < y1 ? y0 : y1;
    r->w = x0 < x1 ? x1 - x0 : x0 - x1;
    r->h = y0 < y1 ? y1 - y0 : y0 - y1;
}

int fdk_paragraph_selection_rects(const fdk_paragraph *p, int start, int end, fdk_rect_266 *out,
                                  int cap)
{
    if (!p || !ensure((fdk_paragraph *)p))
        return -1;
    fdk_paragraph *q = (fdk_paragraph *)p;
    if (start < 0)
        start = 0;
    if (end > q->len)
        end = q->len;
    if (end < start) {
        int t = start;
        start = end;
        end = t;
    }
    int n = 0;
    for (int li = 0; li < q->n_lines; li++) {
        const pline *l = &q->lines[li];
        if (start == end ? start < l->start || start > l->end
                         : l->break_end <= start || l->start >= end)
            continue;
        int k = line_rects(q, li, start, end, out + (n < cap ? n : cap), cap > n ? cap - n : 0);
        if (k == 0 && (l->g0 == l->g1 || start <= l->start)) {
            /* an empty line: the caret's box */
            if (n < cap)
                rect_out(q, li, l->indent, l->indent, &out[n]);
            n++;
        }
        n += k;
    }
    return n;
}

/* glyphs of one font and colour in visual order: drawn as one run */
static void draw_glyphs(fdk_canvas *cv, const pglyph *const *vis, int n, int x, int y,
                        fdk_color color)
{
    fdk_shaped_glyph gs[256];
    while (n > 0) {
        int take = n < 256 ? n : 256;
        for (int i = 0; i < take; i++) {
            gs[i].gid = vis[i]->gid;
            gs[i].x_advance = vis[i]->w;
            gs[i].x_offset = vis[i]->xo;
            gs[i].y_offset = vis[i]->yo;
            gs[i].cluster = 0;
        }
        x = fdk_canvas_draw_shaped_266(cv, vis[0]->font, x, y, gs, (size_t)take, color);
        vis += take;
        n -= take;
    }
}

static void draw_line(fdk_paragraph *p, fdk_canvas *cv, int li, int x0, int y0)
{
    pline *l = &p->lines[li];
    /* backgrounds: every style with one, over its bytes on this line */
    for (int s = 0; s < p->n_styles; s++) {
        if (!fdk_color_a(p->styles[s].bg))
            continue;
        int a = p->styles[s].start > l->start ? p->styles[s].start : l->start;
        int b = style_end(p, s) < l->end ? style_end(p, s) : l->end;
        if (a >= b)
            continue;
        fdk_rect_266 boxes[32];
        int n = line_rects(p, li, a, b, boxes, 32);
        for (int i = 0; i < n && i < 32; i++) {
            int x, y;
            line_point(p, li, boxes[i].x, 0, &x, &y);
            (void)boxes[i].y;
            fdk_canvas_fill_rect(cv, FDK_26_6_ROUND(x0 + x), FDK_26_6_ROUND(y0 + y),
                                 FDK_26_6_ROUND(boxes[i].w) > 0 ? FDK_26_6_ROUND(boxes[i].w) : 1,
                                 FDK_26_6_ROUND(boxes[i].h), p->styles[s].bg);
        }
    }
    /* glyphs, visual run by visual run; a stretch of one font and
     * colour draws as one run */
    for (int r = l->first_vrun; r < l->first_vrun + l->n_vruns; r++) {
        const vrun *vr = &p->vruns[r];
        int count = vr->g1 - vr->g0;
        int t = 0;
        while (t < count) {
            int k = vr->rtl ? vr->g1 - 1 - t : vr->g0 + t;
            pglyph *gl = &p->glyphs[k];
            if (gl->flags & (GL_HIDDEN | GL_TAB)) {
                t++;
                continue;
            }
            int style = gl->item >= 0 ? p->items[gl->item].style : -1;
            fdk_color color = style_fg(p, style);
            int rise = style_rise(p, style);
            /* the stretch: consecutive glyphs in visual order with the
             * same font, colour and rise */
            const pglyph *vis[256];
            int n = 0;
            while (t + n < count && n < 256) {
                int kk = vr->rtl ? vr->g1 - 1 - (t + n) : vr->g0 + t + n;
                const pglyph *g2 = &p->glyphs[kk];
                /* the first glyph is the stretch's own (the ellipsis
                 * may start one); the rest must draw like it */
                if (n > 0 &&
                    (g2->flags & (GL_HIDDEN | GL_TAB | GL_ELLIPSIS) || g2->font != gl->font))
                    break;
                int s2 = g2->item >= 0 ? p->items[g2->item].style : -1;
                if (style_fg(p, s2) != color || style_rise(p, s2) != rise)
                    break;
                /* vertical writing: upright and rotated glyphs draw apart */
                if (p->vertical && upright_char(p, g2) != upright_char(p, gl))
                    break;
                vis[n++] = g2;
            }
            if (!p->vertical) {
                int x, y;
                line_point(p, li, gl->x, l->ascent - rise, &x, &y);
                draw_glyphs(cv, vis, n, x0 + x, FDK_26_6_ROUND(y0 + y), color);
                t += n;
                continue;
            }
            /* vertical: a stretch turns 90 degrees clockwise with its line
             * box centered in the column (the glyphs' tops to the right,
             * the baseline left of the center); an upright character
             * stands in the column, its advance box centered on the
             * column and its vertical origin at its place down it */
            int col = column_width(p);
            int col_x = (p->n_lines - 1 - li) * col;
            if (upright_char(p, gl)) {
                for (int i = 0; i < n; i++) {
                    const pglyph *g2 = vis[i];
                    if (!upright_char(p, g2))
                        continue;
                    /* the glyph's vertical origin sits on the column's
                     * center line at its place down the column; the
                     * horizontal origin the canvas draws by is below it
                     * by the origin's height (a rise moves it left) */
                    int vorg_x = 0;
                    int vorg_y = fdk__font_v_origin_266(g2->font, g2->gid, &vorg_x);
                    int x = x0 + col_x + col / 2 - vorg_x - rise;
                    draw_glyphs(cv, &g2, 1, x, FDK_26_6_ROUND(y0 + g2->x + vorg_y), color);
                }
            } else {
                int tx = col_x + col / 2 - (l->ascent - (l->height - l->ascent)) / 2 + rise;
                fdk_canvas_save(cv);
                if (!vr->rtl) {
                    fdk_canvas_translate(cv, (x0 + tx) / 64.0, (y0 + gl->x) / 64.0);
                    fdk_canvas_rotate(cv, 1.5707963267948966);
                    draw_glyphs(cv, vis, n, 0, 0, color);
                } else {
                    /* a right-to-left stretch reads upwards: its first
                     * glyph is the lowest */
                    int end = gl->x + gl->w;
                    for (int i = 0; i < n; i++) {
                        fdk_canvas_save(cv);
                        fdk_canvas_translate(cv, (x0 + tx) / 64.0,
                                             (y0 + end - vis[i]->x - vis[i]->w) / 64.0);
                        fdk_canvas_rotate(cv, 1.5707963267948966);
                        draw_glyphs(cv, &vis[i], 1, 0, 0, color);
                        fdk_canvas_restore(cv);
                    }
                }
                fdk_canvas_restore(cv);
            }
            t += n;
        }
    }
    /* the hyphen of a line cut inside a word, in the style of the word */
    if (l->hyph >= 0) {
        const pglyph *hg = &p->glyphs[l->hyph];
        int style = hg->item >= 0 ? p->items[hg->item].style : -1;
        int x, y;
        line_point(p, li, hg->x, l->ascent - style_rise(p, style), &x, &y);
        draw_glyphs(cv, &hg, 1, x0 + x, FDK_26_6_ROUND(y0 + y), style_fg(p, style));
    }
    /* decorations: a line per style with one, over its bytes */
    for (int s = 0; s < p->n_styles; s++) {
        if (!p->styles[s].underline && !p->styles[s].strike)
            continue;
        int a = p->styles[s].start > l->start ? p->styles[s].start : l->start;
        int b = style_end(p, s) < l->end ? style_end(p, s) : l->end;
        if (a >= b)
            continue;
        fdk_rect_266 boxes[32];
        int n = line_rects(p, li, a, b, boxes, 32);
        const fdk_font *f = style_font(p, s);
        fdk_font_metrics m;
        if (f)
            fdk_font_get_metrics(f, &m);
        else
            memset(&m, 0, sizeof m);
        for (int i = 0; i < n && i < 32; i++) {
            int off = p->styles[s].underline ? (m.underline_position ? m.underline_position
                                                                    : fdk_font_descent_266(f) / 2)
                                             : (m.strikeout_position ? m.strikeout_position
                                                                     : -fdk_font_ascent_266(f) / 3);
            int thick = p->styles[s].underline && m.underline_thickness ? m.underline_thickness
                       : !p->styles[s].underline && m.strikeout_thickness ? m.strikeout_thickness
                                                                         : 64;
            if (thick < 64)
                thick = 64;
            int hy = l->ascent + off - style_rise(p, s);
            if (p->vertical)
                /* the line runs along the column's right margin */
                hy = (column_width(p) - l->ascent - (l->height - l->ascent)) / 4;
            int x, y, x1, y1;
            line_point(p, li, boxes[i].x, hy, &x, &y);
            line_point(p, li, boxes[i].x + boxes[i].w, hy + thick, &x1, &y1);
            fdk_canvas_fill_rect(cv, FDK_26_6_ROUND(x0 + x), FDK_26_6_ROUND(y0 + y),
                                 FDK_26_6_ROUND(x1 - x) > 0 ? FDK_26_6_ROUND(x1 - x) : 1,
                                 FDK_26_6_ROUND(y1 - y) > 0 ? FDK_26_6_ROUND(y1 - y) : 1,
                                 style_fg(p, s));
        }
    }
}

void fdk_canvas_draw_paragraph(fdk_canvas *cv, const fdk_paragraph *p, int x266, int y266)
{
    if (!cv || !p || !ensure((fdk_paragraph *)p))
        return;
    fdk_paragraph *q = (fdk_paragraph *)p;
    for (int li = 0; li < q->n_lines; li++)
        draw_line(q, cv, li, x266, y266);
}

/* ---- geometry ---------------------------------------------------------- */

int fdk_paragraph_hit_test(const fdk_paragraph *p, int x266, int y266, fdk_caret_affinity *affinity)
{
    if (!p || !ensure((fdk_paragraph *)p))
        return -1;
    fdk_paragraph *q = (fdk_paragraph *)p;
    int li = line_at(q, x266, y266);
    if (li < 0) {
        /* before every line (above them, or right of every column) is
         * the start; past them the end */
        bool before = q->vertical ? x266 >= column_width(q) * q->n_lines : y266 < 0;
        if (affinity)
            *affinity = before ? FDK_AFFINITY_BEFORE : FDK_AFFINITY_AFTER;
        return before ? 0 : q->len;
    }
    int hx, hy;
    line_coords(q, li, x266, y266, &hx, &hy);
    pline *l = &q->lines[li];
    if (l->n_edges == 0) {
        if (affinity)
            *affinity = FDK_AFFINITY_AFTER;
        return hx * 2 <= l->width ? l->start : l->end;
    }
    edge *e = q->edges + l->first_edge;
    int best = 0;
    for (int i = 1; i < l->n_edges; i++)
        if (abs(e[i].x - hx) < abs(e[best].x - hx))
            best = i;
    /* several carets at one place (a run boundary, a trimmed space):
     * the line's own bytes, the base direction's side, then the point's
     * side decides the byte */
    int side = hx >= e[best].x ? 1 : -1;
    for (int i = 0; i < l->n_edges; i++)
        if (e[i].x == e[best].x && edge_before(q, l, &e[i], &e[best], side))
            best = i;
    if (affinity)
        *affinity = (fdk_caret_affinity)e[best].affinity;
    return e[best].byte;
}

int fdk_paragraph_caret_line(const fdk_paragraph *p, int byte)
{
    if (!p || !ensure((fdk_paragraph *)p) || byte < 0 || byte > p->len)
        return -1;
    fdk_paragraph *q = (fdk_paragraph *)p;
    for (int li = 0; li < q->n_lines; li++)
        if (byte < q->lines[li].break_end || li + 1 >= q->n_lines)
            return li;
    return q->n_lines ? q->n_lines - 1 : -1;
}

bool fdk_paragraph_caret_rect(const fdk_paragraph *p, int byte, fdk_caret_affinity affinity,
                              fdk_rect_266 *out)
{
    if (!p || !out || !ensure((fdk_paragraph *)p) || byte < 0 || byte > p->len)
        return false;
    fdk_paragraph *q = (fdk_paragraph *)p;
    int li = fdk_paragraph_caret_line(p, byte);
    if (li < 0)
        return false;
    int hx = caret_hx(q, li, byte, affinity, NULL);
    pline *l = &q->lines[li];
    if (!q->vertical) {
        out->x = hx;
        out->y = line_top(q, li);
        out->w = 64; /* one pixel */
        out->h = l->height;
    } else {
        int col = column_width(q);
        out->x = (q->n_lines - 1 - li) * col;
        out->y = hx;
        out->w = col;
        out->h = 64;
    }
    return true;
}

/* the x of a caret on its line in the line's own coordinates; vertical
 * writing adds the column's place */
static int caret_hx(fdk_paragraph *q, int li, int byte, fdk_caret_affinity affinity, int *found)
{
    pline *l = &q->lines[li];
    edge *e = q->edges + l->first_edge;
    for (int i = 0; i < l->n_edges; i++)
        if (e[i].byte == byte && e[i].affinity == affinity) {
            if (found)
                *found = 1;
            return e[i].x;
        }
    for (int i = 0; i < l->n_edges; i++)
        if (e[i].byte == byte) {
            if (found)
                *found = 1;
            return e[i].x;
        }
    /* a byte inside a dropped range or a cluster, or the line's end
     * after a trim: the nearest edge */
    if (found)
        *found = 0;
    int best = l->indent;
    int bestd = 1 << 30;
    for (int i = 0; i < l->n_edges; i++)
        if (abs(e[i].byte - byte) < bestd) {
            bestd = abs(e[i].byte - byte);
            best = e[i].x;
        }
    return best;
}

/* ---- caret movement ---------------------------------------------------- */

/* the caret position at the next x on a line: the glyph entered
 * decides the offset */
static bool neighbour(fdk_paragraph *q, int li, int x, int dir, int *byte,
                      fdk_caret_affinity *affinity)
{
    pline *l = &q->lines[li];
    edge *e = q->edges + l->first_edge;
    int next_x = -1;
    for (int i = 0; i < l->n_edges; i++) {
        if (dir > 0 ? e[i].x <= x : e[i].x >= x)
            continue;
        if (next_x < 0 || (dir > 0 ? e[i].x < next_x : e[i].x > next_x))
            next_x = e[i].x;
    }
    if (next_x < 0)
        return false;
    /* the caret moving right completes the glyph on its left (the
     * glyph's trailing edge), moving left it enters the glyph on its
     * right (the leading edge); a trimmed space has no extent and is
     * stepped over. Where runs of both directions meet, that is the
     * run the caret comes from. */
    for (int i = 0; i < l->n_edges; i++) {
        if (e[i].x != next_x || (q->glyphs[e[i].glyph].flags & GL_HIDDEN))
            continue;
        bool rtl = glyph_level(q, e[i].glyph) % 2 == 1;
        bool trailing = e[i].trailing != 0; /* the glyph's right edge */
        if (dir > 0 ? (trailing != rtl) : (trailing == rtl)) {
            *byte = e[i].byte;
            *affinity = (fdk_caret_affinity)e[i].affinity;
            return true;
        }
    }
    for (int i = 0; i < l->n_edges; i++) {
        if (e[i].x == next_x) {
            *byte = e[i].byte;
            *affinity = (fdk_caret_affinity)e[i].affinity;
            return true;
        }
    }
    return false;
}


static bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

int fdk_paragraph_move_caret(const fdk_paragraph *p, int byte, fdk_caret_affinity affinity,
                             fdk_caret_move move, fdk_caret_affinity *out)
{
    if (!p || !ensure((fdk_paragraph *)p) || byte < 0 || byte > p->len)
        return -1;
    fdk_paragraph *q = (fdk_paragraph *)p;
    if (out)
        *out = affinity;
    int li = fdk_paragraph_caret_line(p, byte);
    if (li < 0)
        return byte;
    /* a line without carets (no font) moves in logical order */
    if ((move == FDK_MOVE_LEFT || move == FDK_MOVE_RIGHT) && q->lines[li].n_edges == 0)
        move = move == FDK_MOVE_RIGHT ? FDK_MOVE_CHAR_FORWARD : FDK_MOVE_CHAR_BACKWARD;
    switch (move) {
    case FDK_MOVE_START:
        if (out)
            *out = FDK_AFFINITY_BEFORE; /* the first character is after it */
        return 0;
    case FDK_MOVE_END:
        if (out)
            *out = FDK_AFFINITY_AFTER;
        return q->len;
    case FDK_MOVE_LINE_START:
    case FDK_MOVE_LINE_END: {
        int first, last;
        fdk_caret_affinity fa, la;
        line_ends(q, li, &first, &last, &fa, &la);
        if (q->lines[li].n_edges == 0) {
            first = q->lines[li].start;
            last = q->lines[li].end;
            fa = FDK_AFFINITY_BEFORE;
            la = FDK_AFFINITY_AFTER;
        }
        if (out)
            *out = move == FDK_MOVE_LINE_START ? fa : la;
        return move == FDK_MOVE_LINE_START ? first : last;
    }
    case FDK_MOVE_LEFT:
    case FDK_MOVE_RIGHT: {
        int x = caret_hx(q, li, byte, affinity, NULL);
        int nb;
        fdk_caret_affinity na;
        if (neighbour(q, li, x, move == FDK_MOVE_RIGHT ? 1 : -1, &nb, &na)) {
            if (out)
                *out = na;
            return nb;
        }
        /* off the line: the neighbouring line's near end */
        int target = li + (move == FDK_MOVE_RIGHT ? 1 : -1);
        if (target < 0) {
            if (out)
                *out = FDK_AFFINITY_BEFORE;
            return 0;
        }
        if (target >= q->n_lines) {
            if (out)
                *out = FDK_AFFINITY_AFTER;
            return q->len;
        }
        int first, last;
        fdk_caret_affinity fa, la;
        line_ends(q, target, &first, &last, &fa, &la);
        if (out)
            *out = move == FDK_MOVE_RIGHT ? fa : la;
        return move == FDK_MOVE_RIGHT ? first : last;
    }
    case FDK_MOVE_UP:
    case FDK_MOVE_DOWN: {
        int target = li + (move == FDK_MOVE_DOWN ? 1 : -1);
        if (target < 0 || target >= q->n_lines)
            return byte;
        int hx = caret_hx(q, li, byte, affinity, NULL);
        int sx, sy;
        line_point(q, target, hx, q->lines[target].height / 2, &sx, &sy);
        return fdk_paragraph_hit_test(p, sx, sy, out);
    }
    case FDK_MOVE_CHAR_FORWARD:
    case FDK_MOVE_CHAR_BACKWARD: {
        bool forward = move == FDK_MOVE_CHAR_FORWARD;
        int r = forward ? fdk_utf8_next_grapheme(q->text, q->len, byte)
                       : fdk_utf8_prev_grapheme(q->text, q->len, byte);
        if (out)
            *out = forward ? FDK_AFFINITY_BEFORE : FDK_AFFINITY_AFTER;
        return r < 0 ? (forward ? q->len : 0) : r;
    }
    case FDK_MOVE_WORD_LEFT:
    case FDK_MOVE_WORD_RIGHT: {
        /* the next word boundary that starts a word (not a space); the
         * text's ends when there is none */
        bool right = move == FDK_MOVE_WORD_RIGHT;
        int b = byte;
        for (;;) {
            int r = right ? fdk_utf8_next_word(q->text, q->len, b)
                          : fdk_utf8_prev_word(q->text, q->len, b);
            if (r < 0) {
                b = right ? q->len : 0;
                break;
            }
            b = r;
            if (b == q->len || b == 0 || !is_space(q->text[b]))
                break;
            if (b == byte)
                break;
        }
        if (out)
            *out = right ? FDK_AFFINITY_BEFORE : FDK_AFFINITY_AFTER;
        return b;
    }
    }
    return byte;
}
