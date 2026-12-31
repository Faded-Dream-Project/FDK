/* otlayout.c — OpenType layout (GSUB and GPOS) for the built-in
 * shaper: script and language systems, features and their lookups,
 * coverage and class definitions, GDEF (glyph classes, mark attachment
 * classes, mark filtering sets), the lookup flags that rest on them
 * (ignore base glyphs, ligatures or marks; a mark attachment type; a
 * mark filtering set) and the lookup types the common scripts need.
 * Every offset is bounds-checked against the table it lives in; a
 * malformed table shapes as if it were absent.
 *
 * GSUB: type 1 (single), 2 (multiple), 3 (alternate), 4 (ligature), 5
 * (context) and 6 (chaining context), formats 1, 2 and 3, 7 (extension)
 * and 8 (reverse chaining single).
 * GPOS: type 1 (single adjustment), 2 (pair adjustment, both formats),
 * 3 (cursive), 4 (mark to base), 5 (mark to ligature), 6 (mark to mark),
 * 7 (context) and 8 (chaining context), and 9 (extension). Device
 * tables are read for their size only: adjustments apply at the font's
 * design metrics.
 *
 * The glyph classes decide what a lookup skips, as in HarfBuzz: a mark
 * attaches to the nearest preceding glyph that is not a mark, a mark to
 * mark lookup joins marks that belong to one base or one ligature
 * component, and a lookup's input, backtrack and lookahead sequences
 * run over the glyphs the lookup does not ignore. Without GDEF classes
 * a glyph is a mark when its character is a combining mark or when it
 * has no advance.
 */

#include "fdk_internal.h"
#include "fdk_font.h"

#include <stdlib.h>
#include <string.h>

#include "arabic_joining.inc"

typedef struct {
    const uint8_t *base;
    uint32_t len;
} tab;

static uint16_t rd16(tab t, uint32_t off)
{
    return off + 2 <= t.len ? fdk__be_u16(t.base + off) : 0;
}

static uint32_t rd32(tab t, uint32_t off)
{
    return off + 4 <= t.len ? fdk__be_u32(t.base + off) : 0;
}

static int16_t rds16(tab t, uint32_t off)
{
    return off + 2 <= t.len ? fdk__be_i16(t.base + off) : 0;
}

/* the sub-table at `off` of `t`, never reaching past `t`'s end */
static tab sub(tab t, uint32_t off)
{
    if (!t.base || off >= t.len)
        return (tab){ NULL, 0 };
    return (tab){ t.base + off, t.len - off };
}

static bool valid(tab t)
{
    return t.base != NULL;
}

#define DFLT_TAG 0x44464c54u
#define LATN_TAG 0x6c61746eu

/* ------------------------------------------------------------ coverage --- */

/* the coverage index of gid, or -1. Format 1: a sorted glyph array
 * (binary search); format 2: sorted ranges, each with the coverage
 * index of its first glyph. */
static int cov_index(tab c, uint32_t gid)
{
    uint16_t fmt = rd16(c, 0), n = rd16(c, 2);
    int lo = 0, hi = (int)n - 1;
    if (fmt == 1) {
        if (4u + 2u * n > c.len)
            return -1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            uint16_t g = rd16(c, 4 + 2 * mid);
            if (g == gid)
                return mid;
            if (g < gid)
                lo = mid + 1;
            else
                hi = mid - 1;
        }
        return -1;
    }
    if (fmt == 2) {
        if (4u + 6u * n > c.len)
            return -1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            uint32_t at = 4 + 6 * mid;
            uint16_t start = rd16(c, at), end = rd16(c, at + 2);
            if (gid < start)
                hi = mid - 1;
            else if (gid > end)
                lo = mid + 1;
            else
                return rd16(c, at + 4) + (int)(gid - start);
        }
    }
    return -1;
}

/* ------------------------------------------------------- class definition ---
 * Format 1: one class per glyph from a start glyph on; format 2:
 * sorted ranges, each with a class. Glyphs outside are class 0. */
static uint16_t class_of(tab d, uint32_t gid)
{
    uint16_t fmt = rd16(d, 0), n = rd16(d, 2);
    if (fmt == 1) {
        uint16_t start = rd16(d, 2);
        n = rd16(d, 4);
        if (6u + 2u * n > d.len || gid < start || gid - start >= n)
            return 0;
        return rd16(d, 6 + 2 * (gid - start));
    }
    if (fmt == 2) {
        if (4u + 6u * n > d.len)
            return 0;
        int lo = 0, hi = (int)n - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            uint32_t at = 4 + 6 * mid;
            uint16_t start = rd16(d, at);
            uint16_t end = rd16(d, at + 2);
            if (gid < start)
                hi = mid - 1;
            else if (gid > end)
                lo = mid + 1;
            else
                return rd16(d, at + 4);
        }
    }
    return 0;
}

/* --------------------------------------------------------------- GDEF ---
 * GlyphClassDef (1 base, 2 ligature, 3 mark, 4 component),
 * MarkAttachClassDef (a class per mark, read through a lookup's mark
 * attachment type) and, from version 1.2 on, MarkGlyphSetsDef (sets of
 * marks a lookup names through its mark filtering set). */
#define GDEF_BASE 1
#define GDEF_LIGATURE 2
#define GDEF_MARK 3
#define GDEF_COMPONENT 4

typedef struct {
    tab classes, attach, sets;
    uint16_t n_sets;
    bool has_classes;
} gdef;

static void gdef_open(gdef *g, const fdk_sfnt *sf)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47444546u, &len);
    memset(g, 0, sizeof *g);
    if (!base || len < 12)
        return;
    tab t = { base, len };
    g->classes = sub(t, rd16(t, 4));
    g->attach = sub(t, rd16(t, 10));
    g->has_classes = valid(g->classes);
    if (rd32(t, 0) < 0x00010002u)
        return;
    tab sets = sub(t, rd16(t, 12));
    uint16_t n = rd16(sets, 0);
    if (valid(sets) && 2u + 2u * n <= sets.len) {
        g->sets = sets;
        g->n_sets = n;
    }
}

static uint8_t gdef_class(const gdef *g, uint32_t gid)
{
    return g->has_classes ? (uint8_t)class_of(g->classes, gid) : 0;
}

static bool gdef_mark_in_set(const gdef *g, int set, uint32_t gid)
{
    if (set < 0 || set >= g->n_sets)
        return false;
    return cov_index(sub(g->sets, rd16(g->sets, 2 + 2 * set)), gid) >= 0;
}

/* ------------------------------------------------------------ the buffer ---
 * The glyphs with what the lookups need beside them: the GDEF class
 * (refreshed from the glyph ids after every substitution), whether the
 * glyph's own character is a combining mark (the class without GDEF),
 * and for a mark the ligature and component it belongs to (a ligature
 * id in the high half, the component number in the low; both 0 for a
 * mark of a plain base). `lig` may be NULL when the caller does not
 * keep the ligature information. */
typedef struct {
    fdk_shaped_glyph *g;
    size_t n, cap;
    int *components;  /* the characters a glyph came from (a ligature: the sum) */
    uint8_t *done;    /* the glyph was substituted by the lookup running */
    uint8_t *cls;     /* GDEF_BASE, GDEF_LIGATURE, GDEF_MARK, ... or 0 */
    uint8_t *guess;   /* the glyph's character is a combining mark */
    uint8_t *joining; /* the glyph's character's Unicode joining type */
    uint8_t *form;    /* the contextual form it takes: 1 isol, 2 fina, 3 init, 4 medi */
    uint32_t *lig;    /* (ligature id << 16) | component */
    gdef *gd;
    uint16_t next_lig_id;
} buf;

/* The contextual forms of the cursive scripts (Arabic, Syriac, ...):
 * a letter joins to the nearest non-transparent character on either
 * side when that character has a joining edge there — a dual-joining
 * or join-causing one on both, a right-joining one on its right (it
 * joins the character before it) and a left-joining one on its left.
 * A dual-joining letter is isolated, final, initial or medial; a
 * right-joining one isolated or final; a left-joining one isolated or
 * initial. The form decides which of the font's isol, fina, init and
 * medi features apply to the glyph. */
#define FORM_NONE 0
#define FORM_ISOL 1
#define FORM_FINA 2
#define FORM_INIT 3
#define FORM_MEDI 4

static bool joins_left(char type)  /* a joining edge towards the following character */
{
    return type == 'D' || type == 'C' || type == 'L';
}

static bool joins_right(char type) /* a joining edge towards the preceding character */
{
    return type == 'D' || type == 'C' || type == 'R';
}

static void buf_joining(buf *b)
{
    if (!b->joining || !b->form)
        return;
    for (size_t i = 0; i < b->n; i++) {
        char type = (char)b->joining[i];
        uint8_t form = FORM_NONE;
        if (type == 'D' || type == 'C' || type == 'R' || type == 'L') {
            bool prev = false, next = false;
            for (size_t q = i; q-- > 0;) {
                if (b->joining[q] == 'T')
                    continue;
                prev = joins_left((char)b->joining[q]);
                break;
            }
            for (size_t q = i + 1; q < b->n; q++) {
                if (b->joining[q] == 'T')
                    continue;
                next = joins_right((char)b->joining[q]);
                break;
            }
            if (type == 'R')
                form = prev ? FORM_FINA : FORM_ISOL;
            else if (type == 'L')
                form = next ? FORM_INIT : FORM_ISOL;
            else
                form = prev ? (next ? FORM_MEDI : FORM_FINA) : (next ? FORM_INIT : FORM_ISOL);
        }
        b->form[i] = form;
    }
}

static bool buf_is_mark(const buf *b, size_t i)
{
    if (b->cls[i] == GDEF_MARK)
        return true;
    return !b->gd->has_classes && ((b->guess && b->guess[i]) || b->g[i].x_advance == 0);
}

/* the glyph classes of the buffer from GDEF */
static void buf_reclass(buf *b)
{
    for (size_t i = 0; i < b->n; i++)
        b->cls[i] = gdef_class(b->gd, b->g[i].gid);
}

/* remove [at, at + count) */
static void buf_erase(buf *b, size_t at, size_t count)
{
    if (at + count > b->n)
        count = b->n - at;
    if (!count)
        return;
    size_t tail = b->n - at - count;
    memmove(b->g + at, b->g + at + count, tail * sizeof *b->g);
    memmove(b->components + at, b->components + at + count, tail * sizeof *b->components);
    memmove(b->done + at, b->done + at + count, tail * sizeof *b->done);
    memmove(b->cls + at, b->cls + at + count, tail * sizeof *b->cls);
    memmove(b->guess + at, b->guess + at + count, tail * sizeof *b->guess);
    memmove(b->form + at, b->form + at + count, tail * sizeof *b->form);
    if (b->lig)
        memmove(b->lig + at, b->lig + at + count, tail * sizeof *b->lig);
    b->n -= count;
}

/* open `count` empty slots at `at` (false when they do not fit) */
static bool buf_room(buf *b, size_t at, size_t count)
{
    if (b->n + count > b->cap)
        return false;
    size_t tail = b->n - at;
    memmove(b->g + at + count, b->g + at, tail * sizeof *b->g);
    memmove(b->components + at + count, b->components + at, tail * sizeof *b->components);
    memmove(b->done + at + count, b->done + at, tail * sizeof *b->done);
    memmove(b->cls + at + count, b->cls + at, tail * sizeof *b->cls);
    memmove(b->guess + at + count, b->guess + at, tail * sizeof *b->guess);
    memmove(b->form + at + count, b->form + at, tail * sizeof *b->form);
    if (b->lig)
        memmove(b->lig + at + count, b->lig + at, tail * sizeof *b->lig);
    b->n += count;
    return true;
}

/* ------------------------------------------------------ the lookup flags ---
 * RightToLeft (bit 0) is informational. IgnoreBaseGlyphs (0x02),
 * IgnoreLigatures (0x04) and IgnoreMarks (0x08) leave a class out of
 * every sequence the lookup matches; MarkAttachmentType (bits 8–15,
 * a GDEF mark attachment class) and UseMarkFilteringSet (0x10, with
 * the set index after the sub-table offsets) keep only the marks of
 * one class or set. */
typedef struct {
    uint16_t flag;
    int mark_set;
} props;

/* does the lookup pass over the glyph at i? */
static bool buf_skipped(const buf *b, size_t i, const props *p)
{
    uint16_t flag = p->flag;
    uint8_t cls = b->cls[i];
    if ((cls == GDEF_BASE && (flag & 0x0002u)) || (cls == GDEF_LIGATURE && (flag & 0x0004u)) ||
        (cls == GDEF_MARK && (flag & 0x0008u)))
        return true;
    if (cls == GDEF_MARK) {
        if (flag & 0x0010u)
            return !gdef_mark_in_set(b->gd, p->mark_set, b->g[i].gid);
        if (flag & 0xFF00u)
            return (flag >> 8) != class_of(b->gd->attach, b->g[i].gid);
    }
    return false;
}

static void lookup_props(tab lk, props *p)
{
    p->flag = lk.len >= 4 ? rd16(lk, 2) : 0;
    p->mark_set = -1;
    if ((p->flag & 0x0010u) && 6u + 2u * rd16(lk, 4) + 2u <= lk.len)
        p->mark_set = rd16(lk, 6 + 2 * rd16(lk, 4));
}

/* the next position from `from` on that the lookup sees; b->n at the end */
static size_t buf_next(const buf *b, size_t from, const props *p)
{
    for (size_t i = from; i < b->n; i++)
        if (!buf_skipped(b, i, p))
            return i;
    return b->n;
}

/* the position before *at that the lookup sees; false at the start */
static bool buf_prev(const buf *b, size_t *at, const props *p)
{
    while (*at > 0) {
        (*at)--;
        if (!buf_skipped(b, *at, p))
            return true;
    }
    return false;
}

/* the positions of an input sequence of `count` glyphs from i (the
 * glyphs the lookup sees); false when the buffer ends first */
static bool input_positions(const buf *b, size_t i, int count, const props *p, size_t *pos)
{
    pos[0] = i;
    for (int k = 1; k < count; k++) {
        pos[k] = buf_next(b, pos[k - 1] + 1, p);
        if (pos[k] >= b->n)
            return false;
    }
    return true;
}

/* ------------------------------------------------------------ the layout --- */

#define OTL_MAX_LOOKUPS 96
#define OTL_MAX_DEPTH 4
#define OTL_MAX_COMPONENTS 32

typedef struct {
    tab table; /* GSUB or GPOS */
    tab feature_list, lookup_list;
    uint16_t n_features, n_lookups, num_glyphs;
    uint16_t lookup[OTL_MAX_LOOKUPS]; /* the lookups to apply, in order */
    uint32_t lookup_alt[OTL_MAX_LOOKUPS]; /* the alternate each chooses */
    uint32_t lookup_tag[OTL_MAX_LOOKUPS]; /* the feature each comes from */
    int n_lookup;
} layout;

static bool layout_open(layout *l, const uint8_t *base, uint32_t len, uint16_t num_glyphs)
{
    memset(l, 0, sizeof *l);
    if (!base || len < 10)
        return false;
    l->num_glyphs = num_glyphs;
    l->table = (tab){ base, len };
    l->feature_list = sub(l->table, rd16(l->table, 6));
    l->lookup_list = sub(l->table, rd16(l->table, 8));
    l->n_features = rd16(l->feature_list, 0);
    l->n_lookups = rd16(l->lookup_list, 0);
    return valid(l->feature_list) && valid(l->lookup_list);
}

static tab feature_table(layout *l, uint16_t index)
{
    /* FeatureRecord: Tag (4 bytes) then Offset16 */
    if (index >= l->n_features || 2u + 6u * index + 6u > l->feature_list.len)
        return (tab){ NULL, 0 };
    return sub(l->feature_list, rd16(l->feature_list, 2 + 6 * index + 4));
}

/* the tag of feature `index` (it lives in the FeatureRecord) */
static uint32_t feature_tag(layout *l, uint16_t index)
{
    return rd32(l->feature_list, 2 + 6 * index);
}

/* the lookups of the features `want` for a script and a language: the
 * script's, else the DFLT or latn script; the language system asked
 * for, else the script's default. `alternate` of a feature is the
 * value its type 3 lookups choose (1 = the first alternate). */
static bool layout_collect(layout *l, uint32_t script, uint32_t lang,
                           const uint32_t *want, const uint32_t *alternate, int n_want)
{
    tab scripts = sub(l->table, rd16(l->table, 4));
    if (!valid(scripts))
        return false;
    uint16_t n_scripts = rd16(scripts, 0);
    if (2u + 6u * n_scripts > scripts.len)
        return false;
    int found = -1, dflt = -1;
    for (int i = 0; i < n_scripts; i++) {
        uint32_t tag = rd32(scripts, 2 + 6 * i);
        if (tag == script)
            found = i;
        if (tag == DFLT_TAG && dflt < 0)
            dflt = i;
        if (tag == LATN_TAG && dflt < 0)
            dflt = i;
    }
    if (found < 0)
        found = dflt;
    if (found < 0)
        return false;
    tab sc = sub(scripts, rd16(scripts, 2 + 6 * found + 4));
    if (!valid(sc))
        return false;
    tab ls = sub(sc, rd16(sc, 0)); /* the default language system */
    uint16_t n_lang = rd16(sc, 2);
    if (4u + 6u * n_lang > sc.len)
        return false;
    for (int i = 0; i < n_lang; i++)
        if (rd32(sc, 4 + 6 * i) == lang)
            ls = sub(sc, rd16(sc, 4 + 6 * i + 4));
    if (!valid(ls))
        return false;
    uint16_t req = rd16(ls, 2), n_idx = rd16(ls, 4);
    if (6u + 2u * n_idx > ls.len)
        return false;
    l->n_lookup = 0;
    for (int w = 0; w < n_want; w++) {
        tab f = { NULL, 0 };
        for (int k = 0; k < n_idx; k++) {
            uint16_t fi = rd16(ls, 6 + 2 * k);
            tab cand = feature_table(l, fi);
            if (valid(cand) && feature_tag(l, fi) == want[w]) {
                f = cand;
                break;
            }
        }
        if (req != 0xffff) { /* the required feature, whatever its tag */
            tab r = feature_table(l, req);
            if (valid(r) && feature_tag(l, req) == want[w])
                f = r;
        }
        if (!valid(f))
            continue;
        uint16_t n_l = rd16(f, 2);
        if (4u + 2u * n_l > f.len)
            continue;
        for (int q = 0; q < n_l; q++) {
            uint16_t li = rd16(f, 4 + 2 * q);
            if (li < l->n_lookups && l->n_lookup < OTL_MAX_LOOKUPS) {
                l->lookup[l->n_lookup] = li;
                l->lookup_alt[l->n_lookup] = alternate ? alternate[w] : 1;
                l->lookup_tag[l->n_lookup] = want[w];
                l->n_lookup++;
            }
        }
    }
    return true;
}

/* the Lookup table of `index` (type, flag, sub-table offsets) */
static tab lookup_table(layout *l, uint16_t index)
{
    /* LookupList: uint16 count, then an Offset16 per lookup */
    tab ll = l->lookup_list;
    if (4u + 2u * index >= ll.len)
        return (tab){ NULL, 0 };
    tab lk = sub(ll, rd16(ll, 2 + 2 * index));
    if (!valid(lk) || 6u + 2u > lk.len)
        return (tab){ NULL, 0 };
    return lk;
}

/* sub-table `s` of lookup `lk`: the sub-table and, for an extension
 * (GSUB 7 / GPOS 9), the type it wraps */
static tab lookup_sub(layout *l, tab lk, int s, int *type)
{
    *type = rd16(lk, 0);
    if (6u + 2u * (uint32_t)s + 2u > lk.len)
        return (tab){ NULL, 0 };
    tab st = sub(lk, rd16(lk, 6 + 2 * s));
    if ((*type == 7 || *type == 9) && valid(st)) {
        /* ExtensionFormat1: format, extensionLookupType, uint32 offset */
        uint32_t off = rd32(st, 4);
        *type = (int)rd16(st, 2);
        st = sub(l->table, (uint32_t)(st.base - l->table.base) + off);
    }
    return st;
}

static uint16_t lookup_count(tab lk)
{
    return rd16(lk, 4);
}

/* the features to apply: the user's (a user feature replaces the
 * default of the same tag; value 0 switches it off) then the defaults
 * the font has, in the order shapers apply them */
static int collect_features(layout *l, uint32_t script, uint32_t lang, const uint32_t *defaults,
                            int n_defaults, const uint32_t *tags, const uint32_t *values,
                            int n_tags)
{
    uint32_t want[32], alts[32];
    int nw = 0;
    for (int u = 0; u < n_tags && nw < 32; u++) {
        if (values && !values[u])
            continue;
        want[nw] = tags[u];
        alts[nw] = values ? values[u] : 1;
        nw++;
    }
    for (int d = 0; d < n_defaults && nw < 32; d++) {
        bool skip = false;
        for (int u = 0; u < n_tags; u++)
            skip |= tags[u] == defaults[d];
        if (!skip) {
            want[nw] = defaults[d];
            alts[nw] = 1;
            nw++;
        }
    }
    return layout_collect(l, script, lang, want, alts, nw) ? l->n_lookup : 0;
}

typedef struct {
    layout *l;
    buf *b;
    int depth;
    uint32_t alternate; /* the alternate value of the lookup being applied */
    props p;            /* its flags */
    bool pos;           /* GPOS (positioning) when set, GSUB otherwise */
    double k;           /* font units to 26.6 px (GPOS) */
    int *chain;         /* cursive links of the lookup running (GPOS) */
} ctx;

/* --------------------------------------------------------------- GSUB ----- */

static bool gsub_at(ctx *outer, uint16_t index, size_t i, bool whole, uint32_t tag);
static bool gpos_at(ctx *outer, uint16_t index, size_t i);

/* a lookup a context rule names, at the glyph the record points to
 * (GPOS lookups when the context positions) */
static bool nested(ctx *c, uint16_t index, size_t i)
{
    return c->pos ? gpos_at(c, index, i) : gsub_at(c, index, i, false, 0);
}

/* format 3 of context (type 5) and chaining (type 6): coverage
 * sequences and lookup records, over the glyphs the lookup sees */
static bool apply_coverage_chain(ctx *c, tab st, size_t i, bool chaining)
{
    buf *b = c->b;
    uint32_t at = 2;
    if (chaining) {
        uint16_t nb = rd16(st, at);
        at += 2;
        size_t pos = i;
        for (int k = 0; k < nb; k++, at += 2) {
            tab cv = sub(st, rd16(st, at));
            if (!buf_prev(b, &pos, &c->p) || cov_index(cv, b->g[pos].gid) < 0)
                return false;
        }
    }
    uint16_t glyph_count = rd16(st, at);
    at += 2;
    if (glyph_count == 0 || glyph_count > OTL_MAX_COMPONENTS)
        return false;
    size_t pos[OTL_MAX_COMPONENTS];
    if (!input_positions(b, i, glyph_count, &c->p, pos))
        return false;
    for (int k = 0; k < glyph_count; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        if (cov_index(cv, b->g[pos[k]].gid) < 0)
            return false;
    }
    if (chaining) {
        uint16_t nl = rd16(st, at);
        at += 2;
        size_t lp = pos[glyph_count - 1];
        for (int k = 0; k < nl; k++, at += 2) {
            tab cv = sub(st, rd16(st, at));
            lp = buf_next(b, lp + 1, &c->p);
            if (lp >= b->n || cov_index(cv, b->g[lp].gid) < 0)
                return false;
        }
    }
    uint16_t n_seq = rd16(st, at);
    at += 2;
    for (int q = 0; q < n_seq; q++) {
        uint16_t seq = rd16(st, at + 4 * q), li = rd16(st, at + 4 * q + 2);
        if (seq < glyph_count)
            nested(c, li, pos[seq]);
    }
    return true;
}

/* RuleSet-driven formats 1 and 2 of context (type 5) and chaining
 * (type 6): the rules of the glyph at i's set, matched over the glyphs
 * the lookup sees */
static bool apply_rules(ctx *c, tab ruleset, size_t i, tab back_classes, tab in_classes,
                        tab look_classes, bool chaining)
{
    buf *b = c->b;
    uint16_t n_rules = rd16(ruleset, 0);
    if (2u + 2u * n_rules > ruleset.len)
        return false;
    for (int r = 0; r < n_rules; r++) {
        tab rule = sub(ruleset, rd16(ruleset, 2 + 2 * r));
        if (!valid(rule))
            continue;
        uint32_t at = 0;
        bool ok = true;
        if (chaining) {
            /* backtrackGlyphCount, backtrack... : the glyph before i
             * first, then further back, in the backtrack classes */
            uint16_t nb = rd16(rule, at);
            at += 2;
            if (nb > OTL_MAX_COMPONENTS)
                continue;
            size_t pos = i;
            for (int k = 0; k < nb && ok; k++, at += 2) {
                uint16_t want = rd16(rule, at);
                ok = buf_prev(b, &pos, &c->p) &&
                     (back_classes.base ? class_of(back_classes, b->g[pos].gid) == want
                                        : b->g[pos].gid == want);
            }
            if (!ok)
                continue;
        }
        /* inputGlyphCount (glyphCount), then the input sequence from
         * the second glyph on; the first glyph was matched already */
        uint16_t glyph_count = rd16(rule, at);
        at += 2;
        if (glyph_count == 0 || glyph_count > OTL_MAX_COMPONENTS)
            continue;
        uint32_t input_at = at;
        at += 2u * (glyph_count - 1);
        size_t pos[OTL_MAX_COMPONENTS];
        if (!input_positions(b, i, glyph_count, &c->p, pos))
            continue;
        for (int k = 1; k < glyph_count && ok; k++) {
            uint16_t want = rd16(rule, input_at + 2 * (k - 1));
            ok = in_classes.base ? class_of(in_classes, b->g[pos[k]].gid) == want
                                 : b->g[pos[k]].gid == want;
        }
        if (!ok)
            continue;
        if (chaining) {
            uint16_t nl = rd16(rule, at);
            uint32_t look_at = at + 2;
            at += 2 + 2u * nl;
            size_t lp = pos[glyph_count - 1];
            for (int k = 0; k < nl && ok; k++) {
                uint16_t want = rd16(rule, look_at + 2 * k);
                lp = buf_next(b, lp + 1, &c->p);
                ok = lp < b->n &&
                     (look_classes.base ? class_of(look_classes, b->g[lp].gid) == want
                                        : b->g[lp].gid == want);
            }
            if (!ok)
                continue;
        }
        /* seqLookupCount, then the records */
        uint16_t n_seq = rd16(rule, at);
        at += 2;
        if (at + 4u * n_seq > rule.len)
            continue;
        for (int q = 0; q < n_seq; q++) {
            uint16_t seq = rd16(rule, at + 4 * q), li = rd16(rule, at + 4 * q + 2);
            if (seq < glyph_count)
                nested(c, li, pos[seq]);
        }
        return true;
    }
    return false;
}

/* formats 1 and 2 of context and chaining: find the rule set of the
 * glyph at i (by coverage index, or by its input class), then apply
 * its rules */
static bool apply_rule_sets(ctx *c, tab st, size_t i, bool chaining)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    uint16_t fmt = rd16(st, 0);
    uint16_t n_sets;
    uint32_t sets_at;
    int index;
    tab back = { NULL, 0 }, in = { NULL, 0 }, look = { NULL, 0 };
    if (fmt == 1) {
        index = cov_index(cov, b->g[i].gid);
        n_sets = rd16(st, 4);
        sets_at = 6;
    } else if (fmt == 2 && chaining) {
        /* ChainContextFormat2: coverage, backtrack, input and lookahead
         * class definitions, then the rule sets by input class */
        back = sub(st, rd16(st, 4));
        in = sub(st, rd16(st, 6));
        look = sub(st, rd16(st, 8));
        index = (int)class_of(in, b->g[i].gid);
        if (cov_index(cov, b->g[i].gid) < 0)
            return false;
        n_sets = rd16(st, 10);
        sets_at = 12;
    } else if (fmt == 2) {
        /* ContextFormat2: coverage, the class definition, the rule sets */
        in = sub(st, rd16(st, 4));
        index = (int)class_of(in, b->g[i].gid);
        if (cov_index(cov, b->g[i].gid) < 0)
            return false;
        n_sets = rd16(st, 6);
        sets_at = 8;
    } else {
        return false;
    }
    if (index < 0 || index >= n_sets || sets_at + 2u * (uint32_t)index + 2u > st.len)
        return false;
    tab ruleset = sub(st, rd16(st, sets_at + 2 * index));
    if (!valid(ruleset))
        return false;
    return apply_rules(c, ruleset, i, back, in, look, chaining);
}

/* form the ligature `lig` over the components at pos[0..n_comp) (the
 * first is i): the glyphs the lookup skipped between the components
 * stay, right after the ligature, and belong to the component they
 * followed */
static void ligate(ctx *c, size_t i, const size_t *pos, int n_comp, uint16_t lig)
{
    buf *b = c->b;
    size_t last = pos[n_comp - 1];
    uint32_t cluster = b->g[i].cluster;
    int chars = 0;
    for (size_t r = i; r <= last; r++) {
        if (b->g[r].cluster < cluster)
            cluster = b->g[r].cluster;
        chars += b->components[r];
    }
    uint32_t last_id = b->lig ? b->lig[pos[n_comp - 1]] >> 16 : 0;
    if (++b->next_lig_id == 0)
        b->next_lig_id = 1;
    uint32_t id = (uint32_t)b->next_lig_id << 16;
    size_t w = i + 1;
    int comp = 0;
    for (size_t r = i + 1; r <= last; r++) {
        if (comp + 1 < n_comp && r == pos[comp + 1]) {
            comp++; /* a component: it goes into the ligature */
            continue;
        }
        if (b->lig)
            b->lig[r] = id | (uint32_t)(comp + 1);
        if (w != r) {
            b->g[w] = b->g[r];
            b->components[w] = b->components[r];
            b->cls[w] = b->cls[r];
            b->guess[w] = b->guess[r];
            b->done[w] = b->done[r];
            b->form[w] = b->form[r];
            if (b->lig)
                b->lig[w] = b->lig[r];
        }
        b->g[w].cluster = cluster;
        w++;
    }
    /* the tail closes up over the components */
    buf_erase(b, w, last + 1 - w);
    b->g[i].gid = lig;
    b->g[i].cluster = cluster;
    b->components[i] = chars;
    b->cls[i] = GDEF_LIGATURE;
    b->guess[i] = 0;
    b->done[i] = 1;
    if (b->lig) {
        b->lig[i] = id | (uint32_t)n_comp;
        /* marks after the ligature that followed its last component
         * (itself a ligature) now follow the whole ligature */
        if (last_id)
            for (size_t r = w; r < b->n && buf_is_mark(b, r); r++) {
                if ((b->lig[r] >> 16) != last_id)
                    break;
                b->lig[r] = id | (uint32_t)n_comp;
            }
    }
}

/* type 4: the ligatures whose first component is the glyph at i */
static bool gsub_ligature(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    uint16_t n_sets = rd16(st, 4);
    if (ci < 0 || ci >= n_sets || 6u + 2u * ci + 2u > st.len)
        return false;
    tab set = sub(st, rd16(st, 6 + 2 * ci));
    uint16_t n_lig = rd16(set, 0);
    if (2u + 2u * n_lig > set.len)
        return false;
    for (int s = 0; s < n_lig; s++) {
        tab lig = sub(set, rd16(set, 2 + 2 * s));
        uint16_t n_comp = rd16(lig, 2);
        if (n_comp == 0 || n_comp > OTL_MAX_COMPONENTS ||
            4u + 2u * (uint32_t)(n_comp - 1) > lig.len || rd16(lig, 0) >= c->l->num_glyphs)
            continue;
        size_t pos[OTL_MAX_COMPONENTS];
        bool match = input_positions(b, i, n_comp, &c->p, pos);
        for (int k = 1; match && k < n_comp; k++)
            match = rd16(lig, 4 + 2 * (k - 1)) == b->g[pos[k]].gid;
        if (!match)
            continue;
        ligate(c, i, pos, n_comp, rd16(lig, 0));
        return true;
    }
    return false;
}

/* type 2: the glyph at i becomes a sequence of glyphs (the first takes
 * its place, the others follow; the sequence is cut at the buffer's
 * end) */
static bool gsub_multiple(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    uint16_t n_seq = rd16(st, 4);
    if (ci < 0 || ci >= n_seq || 6u + 2u * ci + 2u > st.len)
        return false;
    tab seq = sub(st, rd16(st, 6 + 2 * ci));
    uint16_t n = rd16(seq, 0);
    if (n == 0 || 2u + 2u * n > seq.len)
        return false;
    if (n > b->cap - i)
        n = (uint16_t)(b->cap - i);
    if (n >= 1 && !buf_room(b, i + 1, n - 1))
        return false;
    for (int k = 0; k < n; k++) {
        uint16_t gid = rd16(seq, 2 + 2 * k);
        if (gid >= c->l->num_glyphs)
            gid = 0;
        size_t at = i + (size_t)k;
        b->g[at].gid = gid;
        b->g[at].x_offset = 0;
        b->g[at].y_offset = 0;
        b->g[at].x_advance = 0;
        b->g[at].cluster = b->g[i].cluster;
        b->components[at] = k == 0 ? b->components[i] : 0;
        b->cls[at] = 0;
        b->guess[at] = 0;
        b->form[at] = 0;
        b->done[at] = 1;
        if (b->lig)
            b->lig[at] = 0;
    }
    return true;
}

/* type 8: a substitution of the glyph at i that depends on the glyphs
 * before and after it, applied right to left */
static bool gsub_reverse(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    if (ci < 0)
        return false;
    uint32_t at = 4;
    uint16_t nb = rd16(st, at);
    at += 2;
    if (at + 2u * nb + 2u > st.len)
        return false;
    size_t pos = i;
    for (int k = 0; k < nb; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        if (!buf_prev(b, &pos, &c->p) || cov_index(cv, b->g[pos].gid) < 0)
            return false;
    }
    uint16_t nl = rd16(st, at);
    at += 2;
    if (at + 2u * nl + 2u > st.len)
        return false;
    pos = i;
    for (int k = 0; k < nl; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        pos = buf_next(b, pos + 1, &c->p);
        if (pos >= b->n || cov_index(cv, b->g[pos].gid) < 0)
            return false;
    }
    uint16_t n_sub = rd16(st, at);
    at += 2;
    if (ci >= n_sub || at + 2u * ci + 2u > st.len)
        return false;
    uint16_t gid = rd16(st, at + 2 * ci);
    if (gid >= c->l->num_glyphs || gid == b->g[i].gid)
        return false;
    b->g[i].gid = gid;
    b->done[i] = 1;
    return true;
}

/* one sub-table of a substitution at i */
static bool gsub_subtable(ctx *c, tab st, int type, size_t i)
{
    buf *b = c->b;
    if (type == 1 || type == 3) {
        tab cov = sub(st, rd16(st, 2));
        int ci = cov_index(cov, b->g[i].gid);
        if (ci < 0)
            return false;
        uint32_t gid = b->g[i].gid;
        if (type == 1) {
            uint16_t fmt = rd16(st, 0);
            /* format 1 adds a signed delta modulo 65536 */
            gid = fmt == 1 ? (uint16_t)(gid + (uint16_t)rds16(st, 4)) : rd16(st, 6 + 2 * ci);
            if (fmt == 2 && 6u + 2u * rd16(st, 4) > st.len)
                gid = b->g[i].gid;
        } else {
            tab alt = sub(st, rd16(st, 6 + 2 * ci));
            uint16_t n_alt = rd16(alt, 0);
            uint32_t pick = c->alternate ? c->alternate - 1 : 0;
            gid = n_alt && pick < n_alt && 2u + 2u * n_alt <= alt.len ? rd16(alt, 2 + 2 * pick)
                                                                       : b->g[i].gid;
        }
        if (gid == b->g[i].gid || gid >= c->l->num_glyphs)
            return false;
        b->g[i].gid = (uint16_t)gid;
        b->done[i] = 1;
        return true;
    }
    if (type == 2)
        return gsub_multiple(c, st, i);
    if (type == 4)
        return gsub_ligature(c, st, i);
    if (type == 5 || type == 6) {
        uint16_t fmt = rd16(st, 0);
        if (fmt == 3)
            return apply_coverage_chain(c, st, i, type == 6);
        if (fmt == 1 || fmt == 2)
            return apply_rule_sets(c, st, i, type == 6);
        return false;
    }
    if (type == 8)
        return gsub_reverse(c, st, i);
    return false;
}

/* the lookup `index` at the glyph i (the sub-tables in order until one
 * applies); `whole` runs it over the buffer, right to left for a
 * reverse chaining lookup */
static bool gsub_run(ctx *c, tab lk, size_t i)
{
    uint16_t n_subs = lookup_count(lk);
    bool hit = false;
    for (int s = 0; s < n_subs && !hit; s++) {
        int type = 0;
        tab st = lookup_sub(c->l, lk, s, &type);
        if (valid(st) && type != 0)
            hit = gsub_subtable(c, st, type, i);
    }
    return hit;
}

/* the contextual form a feature applies to (FORM_NONE: any glyph): a
 * joining feature's lookups substitute only the glyphs the joining
 * algorithm gave that form */
static uint8_t feature_form(uint32_t tag)
{
    switch (tag) {
    case 0x69736f6cu: return FORM_ISOL; /* isol */
    case 0x66696e61u: return FORM_FINA; /* fina */
    case 0x66696e32u: return FORM_FINA; /* fin2 */
    case 0x696e6974u: return FORM_INIT; /* init */
    case 0x6d656469u: return FORM_MEDI; /* medi */
    case 0x6d656432u: return FORM_MEDI; /* med2 */
    default: return FORM_NONE;
    }
}

static bool gsub_at(ctx *outer, uint16_t index, size_t i, bool whole, uint32_t tag)
{
    if (outer->depth >= OTL_MAX_DEPTH)
        return false;
    tab lk = lookup_table(outer->l, index);
    if (!valid(lk))
        return false;
    buf *b = outer->b;
    ctx c = *outer;
    c.depth++;
    lookup_props(lk, &c.p);
    bool any = false;
    uint8_t form = whole ? feature_form(tag) : FORM_NONE;
    if (!whole) {
        if (!b->done[i])
            any = gsub_run(&c, lk, i);
    } else if (rd16(lk, 0) == 8) {
        /* reverse chaining runs from the end */
        for (size_t step = 0; step < b->n; step++) {
            size_t at = b->n - 1 - step;
            if (!b->done[at] && (!form || b->form[at] == form) && gsub_run(&c, lk, at)) {
                b->done[at] = 1;
                any = true;
            }
        }
    } else {
        for (size_t at = 0; at < b->n; at++) {
            if (!b->done[at] && (!form || b->form[at] == form) && gsub_run(&c, lk, at)) {
                b->done[at] = 1;
                any = true;
            }
        }
    }
    if (any)
        buf_reclass(b);
    return any;
}

/* Apply GSUB to `n` glyphs in a buffer of `cap` (the glyphs may grow to
 * the capacity through multiple substitution): the default features of
 * the script and the user's. `guess` marks the glyphs whose character
 * is a combining mark and `lig` (when not NULL) receives the ligature
 * and component each mark belongs to, for GPOS. */
size_t fdk__otl_substitute(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, size_t cap,
                           uint8_t *guess, uint8_t *joining, uint32_t *lig, uint32_t script,
                           uint32_t lang, const uint32_t *tags, const uint32_t *values,
                           int n_tags)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47535542u, &len);
    layout l;
    if (!layout_open(&l, base, len, sf->num_glyphs) || !l.n_lookups || n == 0 || cap < n)
        return n;
    /* the default features, in the order shapers apply them */
    /* the joining forms before the ligatures they are defined on
     * (lam-alef ligates in its final forms), as shapers stage them */
    static const uint32_t defaults[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */,
                                         0x69736f6cu /* isol */, 0x66696e61u /* fina */,
                                         0x6d656469u /* medi */, 0x696e6974u /* init */,
                                         0x726c6967u /* rlig */, 0x6c696761u /* liga */,
                                         0x636c6967u /* clig */, 0x63616c74u /* calt */ };
    int n_lookup = collect_features(&l, script, lang, defaults, 10, tags, values, n_tags);
    if (n_lookup == 0)
        return n;
    buf b;
    memset(&b, 0, sizeof b);
    gdef gd;
    gdef_open(&gd, sf);
    b.g = g;
    b.n = n;
    b.cap = cap;
    b.gd = &gd;
    b.guess = guess;
    b.joining = joining;
    b.lig = lig;
    /* the scratch arrays: on allocation failure the font shapes as if
     * it had no GSUB */
    b.components = calloc(cap, sizeof *b.components);
    b.done = calloc(cap, 1);
    b.cls = calloc(cap, 1);
    b.form = calloc(cap, 1);
    if (!b.components || !b.done || !b.cls || !b.form) {
        free(b.components);
        free(b.done);
        free(b.cls);
        free(b.form);
        return n;
    }
    for (size_t i = 0; i < n; i++)
        b.components[i] = 1;
    buf_reclass(&b);
    buf_joining(&b);
    ctx c = { &l, &b, 0, 1, { 0, -1 }, false, 0, NULL };
    for (int k = 0; k < n_lookup; k++) {
        memset(b.done, 0, b.n);
        c.alternate = l.lookup_alt[k];
        gsub_at(&c, l.lookup[k], 0, true, l.lookup_tag[k]);
    }
    free(b.components);
    free(b.done);
    free(b.cls);
    free(b.form);
    return b.n;
}

/* --------------------------------------------------------------- GPOS ----- */

/* ValueRecord fields: xPlacement, yPlacement, xAdvance, yAdvance and
 * four device offsets; the count of 16-bit words a format needs */
static int value_words(uint16_t format)
{
    int n = 0;
    for (int bit = 0; bit < 8; bit++)
        if (format & (1u << bit))
            n++;
    return n;
}

/* add a value record at `off` (format `fmt`) to glyph i: placement to
 * the offset, advance to the advance, in font units scaled by `k`
 * into 26.6 px */
static void apply_value(tab st, uint32_t off, uint16_t fmt, fdk_shaped_glyph *g, double k)
{
    uint32_t at = off;
    int32_t v[4] = { 0, 0, 0, 0 };
    for (int bit = 0; bit < 8; bit++) {
        if (!(fmt & (1u << bit)))
            continue;
        int16_t raw = rds16(st, at);
        at += 2;
        if (bit < 4)
            v[bit] = raw;
    }
    if (fmt & 1u)
        g->x_offset += (int)(v[0] * k + (v[0] * k >= 0 ? .5 : -.5));
    if (fmt & 2u)
        g->y_offset += (int)(v[1] * k + (v[1] * k >= 0 ? .5 : -.5));
    if (fmt & 4u)
        g->x_advance += (int)(v[2] * k + (v[2] * k >= 0 ? .5 : -.5));
    /* yAdvance applies to vertical text, which FDK does not lay out */
}

/* an anchor's coordinates, scaled like the value records; false when
 * the anchor lies outside its table or has an unknown format */
static bool anchor_xy(tab st, uint32_t off, double k, int *x, int *y)
{
    tab a = sub(st, off);
    if (!valid(a) || a.len < 6)
        return false;
    uint16_t fmt = rd16(a, 0);
    if (fmt < 1 || fmt > 3)
        return false;
    /* formats 2 and 3 add a point number and device tables: the
     * coordinates are the same */
    int32_t ax = rds16(a, 2), ay = rds16(a, 4);
    *x = (int)(ax * k + (ax * k >= 0 ? .5 : -.5));
    *y = (int)(ay * k + (ay * k >= 0 ? .5 : -.5));
    return true;
}

/* the class and anchor offset (from the MarkArray) of the mark with
 * coverage index ci */
static bool mark_record(tab marks, int ci, uint16_t class_count, uint16_t *cls,
                        uint32_t *anchor)
{
    uint32_t at = 2 + 4u * (uint32_t)ci;
    if (!valid(marks) || at + 4 > marks.len)
        return false;
    *cls = rd16(marks, at);
    *anchor = rd16(marks, at + 2);
    return *cls < class_count && *anchor != 0;
}

/* type 1: a single adjustment of the glyph at i */
static bool gpos_single(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    if (ci < 0)
        return false;
    uint16_t fmt = rd16(st, 0), vf = rd16(st, 4);
    int w = value_words(vf);
    uint32_t at;
    if (fmt == 1) {
        at = 6;
    } else if (fmt == 2) {
        uint16_t n = rd16(st, 6);
        if (ci >= n)
            return false;
        at = 8 + 2u * (uint32_t)ci * (uint32_t)w;
    } else {
        return false;
    }
    if (at + 2u * (uint32_t)w > st.len)
        return false;
    apply_value(st, at, vf, &b->g[i], c->k);
    return true;
}

/* type 2: a pair adjustment of the glyph at i and the next one the
 * lookup sees */
static bool gpos_pair(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    uint16_t fmt = rd16(st, 0);
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    size_t j = buf_next(b, i + 1, &c->p);
    if (ci < 0 || j >= b->n)
        return false;
    uint16_t vf1 = rd16(st, 4), vf2 = rd16(st, 6);
    if (fmt == 1) {
        uint16_t n_sets = rd16(st, 8);
        if (ci >= n_sets)
            return false;
        tab set = sub(st, rd16(st, 10 + 2 * ci));
        uint16_t n_pairs = rd16(set, 0);
        int w1 = value_words(vf1), w2 = value_words(vf2);
        /* PairValueRecord: the second glyph, then valueRecord1 and
         * valueRecord2 (16 bits per field) */
        for (int p = 0; p < n_pairs; p++) {
            uint32_t at = 2 + (2u + 2u * (uint32_t)(w1 + w2)) * (uint32_t)p;
            if (at + 2u + 2u * (uint32_t)(w1 + w2) > set.len)
                break;
            if (rd16(set, at) != b->g[j].gid)
                continue;
            apply_value(set, at + 2, vf1, &b->g[i], c->k);
            apply_value(set, at + 2 + 2 * w1, vf2, &b->g[j], c->k);
            return true;
        }
        return false;
    }
    if (fmt == 2) {
        /* PairPosFormat2: format, coverage, the two value formats,
         * classDef1 and classDef2 offsets, class1Count and
         * class2Count (16 bytes), then the records */
        tab cd1 = sub(st, rd16(st, 8)), cd2 = sub(st, rd16(st, 10));
        uint16_t n1 = rd16(st, 12), n2 = rd16(st, 14);
        uint16_t c1 = class_of(cd1, b->g[i].gid), c2 = class_of(cd2, b->g[j].gid);
        if (c1 >= n1 || c2 >= n2)
            return false;
        /* class1Records: for each class-1 glyph class an array of
         * class2Count pairs, each a ValueRecord1 followed at once by
         * its ValueRecord2 (no offsets) */
        int w1 = value_words(vf1), w2 = value_words(vf2);
        uint32_t at = 16 + 2u * ((uint32_t)c1 * n2 + c2) * (uint32_t)(w1 + w2);
        if (at + 2u * (uint32_t)(w1 + w2) > st.len)
            return false;
        apply_value(st, at, vf1, &b->g[i], c->k);
        apply_value(st, at + 2u * w1, vf2, &b->g[j], c->k);
        return true;
    }
    return false;
}

/* type 3: cursive attachment. The glyph at i has an entry anchor; the
 * nearest glyph before it that the lookup sees (j) has an exit anchor,
 * and the two points meet. A lookup not flagged RightToLeft keeps the
 * exit glyph where it is and ends its advance at the exit point (the
 * entry glyph is drawn back to the entry point); a RightToLeft lookup
 * does the mirror image. Across the writing direction the entry glyph
 * rides on the exit glyph's offset: `chain` records that link for the
 * end of the lookup, as the parent may itself still move. */
static bool gpos_cursive(ctx *c, tab st, size_t i, int *chain)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int cn = cov_index(cov, b->g[i].gid);
    uint16_t n = rd16(st, 4);
    if (cn < 0 || cn >= n || 6u + 4u * (uint32_t)n > st.len)
        return false;
    /* EntryExitRecord: an entry and an exit anchor, from the sub-table */
    uint32_t entry = rd16(st, 6 + 4 * cn), exit = 0;
    size_t j = i;
    if (!entry || !buf_prev(b, &j, &c->p))
        return false;
    int cx = cov_index(cov, b->g[j].gid);
    if (cx < 0 || cx >= n)
        return false;
    exit = rd16(st, 6 + 4 * cx + 2);
    if (!exit)
        return false;
    int ex, ey, nx, ny; /* the exit of j and the entry of i */
    if (!anchor_xy(st, exit, c->k, &ex, &ey) || !anchor_xy(st, entry, c->k, &nx, &ny))
        return false;
    int d;
    if (!(c->p.flag & 0x0001u)) {
        b->g[j].x_advance = ex + b->g[j].x_offset;
        d = nx + b->g[i].x_offset;
        b->g[i].x_advance -= d;
        b->g[i].x_offset -= d;
        chain[i] = (int)j;
        b->g[i].y_offset = ey - ny;
    } else {
        d = ex + b->g[j].x_offset;
        b->g[j].x_advance -= d;
        b->g[j].x_offset -= d;
        b->g[i].x_advance = nx + b->g[i].x_offset;
        chain[j] = (int)i;
        b->g[j].y_offset = ny - ey;
    }
    return true;
}

/* the cross-direction offsets of a cursive chain: a linked glyph rides
 * on the glyph it is linked to (a chain never loops: every link points
 * away from the position that was linked last) */
static void cursive_finish(buf *b, const int *chain)
{
    for (size_t i = 0; i < b->n; i++) {
        if (chain[i] < 0)
            continue;
        size_t at = i;
        int depth = 0;
        while (chain[at] >= 0 && depth++ < OTL_MAX_COMPONENTS)
            at = (size_t)chain[at];
        if (at != i)
            b->g[i].y_offset += b->g[at].y_offset;
    }
}

/* GPOS 4 (mark to base), 5 (mark to ligature) and 6 (mark to mark): the
 * mark at i moves so that its anchor meets the anchor of the glyph it
 * attaches to: the nearest glyph before it that is not a mark (4 and
 * 5, whatever the lookup's flags), or for a mark the nearest mark
 * before it that belongs to the same base or ligature component (6). */
static bool gpos_mark(ctx *c, tab st, size_t i, int type)
{
    buf *b = c->b;
    if (rd16(st, 0) != 1)
        return false;
    /* MarkCoverage / Mark1Coverage (the moving glyph), BaseCoverage /
     * LigatureCoverage / Mark2Coverage (the one it attaches to) */
    tab mark_cov = sub(st, rd16(st, 2));
    tab base_cov = sub(st, rd16(st, 4));
    int mi = cov_index(mark_cov, b->g[i].gid);
    if (mi < 0)
        return false;
    size_t j = i;
    if (type == 6) {
        /* the ignore flags do not apply between two marks */
        props q = c->p;
        q.flag &= (uint16_t)~0x000eu;
        if (!buf_prev(b, &j, &q) || !buf_is_mark(b, j))
            return false;
        if (b->lig) {
            uint32_t a = b->lig[i], d = b->lig[j];
            uint32_t id1 = a >> 16, id2 = d >> 16, c1 = a & 0xffffu, c2 = d & 0xffffu;
            bool same = id1 == id2 ? (id1 == 0 || c1 == c2)
                                   : (id1 > 0 && c1 == 0) || (id2 > 0 && c2 == 0);
            if (!same)
                return false;
        }
    } else {
        props q = { 0x0008u, -1 }; /* ignore marks: the first non-mark before */
        if (!buf_prev(b, &j, &q))
            return false;
    }
    int bi = cov_index(base_cov, b->g[j].gid);
    if (bi < 0)
        return false;
    uint16_t n_classes = rd16(st, 6);
    tab marks = sub(st, rd16(st, 8));
    tab bases = sub(st, rd16(st, 10));
    uint16_t mcls;
    uint32_t manchor;
    if (n_classes == 0 || !mark_record(marks, mi, n_classes, &mcls, &manchor))
        return false;
    int bx, by, mx, my;
    uint32_t banchor;
    if (type == 5) {
        /* LigatureArray: offsets to a LigatureAttach per ligature; a
         * LigatureAttach holds classCount anchors per component. A mark
         * that followed one component attaches to it (when the ligature
         * is the one the shaper formed and the mark's component lies
         * in it), any other mark to the last component. */
        uint16_t n_lig = valid(bases) ? rd16(bases, 0) : 0;
        if (bi >= n_lig)
            return false;
        uint32_t la_off = rd16(bases, 2 + 2u * (uint32_t)bi);
        tab la = sub(bases, la_off);
        uint16_t n_comp = valid(la) ? rd16(la, 0) : 0;
        if (!la_off || n_comp == 0)
            return false;
        int comp = n_comp - 1;
        if (b->lig) {
            uint32_t mark_lig = b->lig[i], lig_lig = b->lig[j];
            if ((lig_lig >> 16) && lig_lig >> 16 == mark_lig >> 16 && (mark_lig & 0xffffu))
                comp = ((int)(mark_lig & 0xffffu) < n_comp ? (int)(mark_lig & 0xffffu) : n_comp) - 1;
        }
        uint32_t at = 2 + 2u * n_classes * (uint32_t)comp + 2u * mcls;
        banchor = at + 2 <= la.len ? rd16(la, at) : 0;
        bases = la;
    } else {
        /* BaseArray and Mark2Array: classCount anchors per glyph,
         * offsets from the array's start */
        uint32_t at = 2 + 2u * n_classes * (uint32_t)bi + 2u * mcls;
        banchor = valid(bases) && at + 2 <= bases.len ? rd16(bases, at) : 0;
    }
    if (!banchor || !anchor_xy(bases, banchor, c->k, &bx, &by) ||
        !anchor_xy(marks, manchor, c->k, &mx, &my))
        return false;
    /* the mark's pen has moved past everything from the attached glyph
     * on; its anchor has to meet the attached glyph's anchor in that
     * glyph's final position. The offsets are set, not added to: a
     * later attachment replaces an earlier one (as in HarfBuzz) */
    int shift = 0;
    for (size_t q = j; q < i; q++)
        shift += b->g[q].x_advance;
    b->g[i].x_offset = b->g[j].x_offset + bx - mx - shift;
    b->g[i].y_offset = b->g[j].y_offset + by - my;
    /* an attached mark belongs to its base's cluster (as HarfBuzz
     * reports it): a caret never stops between a base and its mark */
    b->g[i].cluster = b->g[j].cluster;
    return true;
}

/* the lookup `index` at the glyph i (the sub-tables in order until one
 * applies) */
static bool gpos_at(ctx *outer, uint16_t index, size_t i)
{
    if (outer->depth >= OTL_MAX_DEPTH)
        return false;
    tab lk = lookup_table(outer->l, index);
    if (!valid(lk))
        return false;
    ctx c = *outer;
    c.depth++;
    lookup_props(lk, &c.p);
    uint16_t n_subs = lookup_count(lk);
    bool hit = false;
    for (int s = 0; s < n_subs && !hit; s++) {
        int type = 0;
        tab st = lookup_sub(c.l, lk, s, &type);
        if (!valid(st))
            continue;
        if (type == 1)
            hit = gpos_single(&c, st, i);
        else if (type == 2)
            hit = gpos_pair(&c, st, i);
        else if (type == 3)
            hit = gpos_cursive(&c, st, i, outer->chain);
        else if (type >= 4 && type <= 6)
            hit = gpos_mark(&c, st, i, type);
        else if (type == 7 || type == 8) {
            uint16_t fmt = rd16(st, 0);
            if (fmt == 3)
                hit = apply_coverage_chain(&c, st, i, type == 8);
            else if (fmt == 1 || fmt == 2)
                hit = apply_rule_sets(&c, st, i, type == 8);
        }
    }
    return hit;
}

bool fdk__otl_position(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, const uint8_t *guess,
                       const uint32_t *lig, uint32_t script, uint32_t lang, const uint32_t *tags,
                       const uint32_t *values, int n_tags, double k)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47504f53u, &len);
    layout l;
    if (!layout_open(&l, base, len, sf->num_glyphs) || !l.n_lookups || n == 0)
        return false;
    /* the default GPOS features in the order HarfBuzz applies them:
     * marks attach before anything kerns */
    static const uint32_t defaults[] = {
        0x6d61726bu /* mark */, 0x6d6b6d6bu /* mkmk */, 0x6b65726eu /* kern */,
        0x64697374u /* dist */
    };
    int n_lookup = collect_features(&l, script, lang, defaults, 4, tags, values, n_tags);
    if (n_lookup == 0)
        return false;
    gdef gd;
    gdef_open(&gd, sf);
    buf b;
    memset(&b, 0, sizeof b);
    b.g = g;
    b.n = n;
    b.cap = n;
    b.gd = &gd;
    b.guess = (uint8_t *)guess; /* read only while positioning */
    b.lig = (uint32_t *)lig;
    b.cls = calloc(n, 1);
    int *chain = malloc(n * sizeof *chain);
    if (!b.cls || !chain) {
        free(b.cls);
        free(chain);
        return false;
    }
    buf_reclass(&b);
    /* the marks' advances are zeroed after positioning (HarfBuzz's
     * rule: fonts nearly always set one, a glyph the font lacks or a
     * spacing mark has another); a font without mark positioning
     * keeps the marks where their advances put them */
    bool mark_positioning = false;
    for (uint16_t q = 0; q < l.n_lookups && !mark_positioning; q++) {
        tab lk = lookup_table(&l, q);
        uint16_t type = rd16(lk, 0);
        if (valid(lk) && type == 9 && lookup_count(lk)) {
            int wrapped = 0;
            lookup_sub(&l, lk, 0, &wrapped);
            type = (uint16_t)wrapped;
        }
        mark_positioning = valid(lk) && type >= 4 && type <= 6;
    }
    ctx c = { &l, &b, 0, 1, { 0, -1 }, true, k, chain };
    bool any = false;
    for (int li = 0; li < n_lookup; li++) {
        for (size_t i = 0; i < n; i++)
            chain[i] = -1;
        for (size_t i = 0; i < n; i++)
            any |= gpos_at(&c, l.lookup[li], i);
        cursive_finish(&b, chain);
    }
    for (size_t i = 0; i < n; i++) {
        if (!buf_is_mark(&b, i))
            continue;
        if (!mark_positioning)
            b.g[i].x_offset += b.g[i].x_advance;
        b.g[i].x_advance = 0;
    }
    free(b.cls);
    free(chain);
    return any;
}

/* ------------------------------------------------------------ features ---
 * The feature tags a script's language system defines across GSUB and
 * GPOS (each tag once), into `tags` (at most `cap`); the number found,
 * or -1 when the font has neither table. */
int fdk__otl_features(const fdk_sfnt *sf, uint32_t script, uint32_t *tags, int cap)
{
    int n = 0;
    bool any = false;
    static const uint32_t tables[2] = { 0x47535542u, 0x47504f53u };
    for (int t = 0; t < 2; t++) {
        uint32_t len;
        const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, tables[t], &len);
        layout l;
        if (!layout_open(&l, base, len, sf->num_glyphs))
            continue;
        any = true;
        tab scripts = sub(l.table, rd16(l.table, 4));
        uint16_t n_scripts = rd16(scripts, 0);
        if (2u + 6u * n_scripts > scripts.len)
            continue;
        int found = -1, dflt = -1;
        for (int i = 0; i < n_scripts; i++) {
            uint32_t tag = rd32(scripts, 2 + 6 * i);
            if (tag == script)
                found = i;
            if (tag == DFLT_TAG && dflt < 0)
                dflt = i;
            if (tag == LATN_TAG && dflt < 0)
                dflt = i;
        }
        if (found < 0)
            found = dflt;
        if (found < 0)
            continue;
        tab sc = sub(scripts, rd16(scripts, 2 + 6 * found + 4));
        tab ls = sub(sc, rd16(sc, 0));
        uint16_t n_idx = rd16(ls, 4);
        if (6u + 2u * n_idx > ls.len)
            continue;
        for (int k = 0; k < n_idx; k++) {
            uint16_t fi = rd16(ls, 6 + 2 * k);
            tab f = feature_table(&l, fi);
            if (!valid(f))
                continue;
            uint32_t tag = feature_tag(&l, fi);
            bool seen = false;
            for (int q = 0; q < n && !seen; q++)
                seen = tags[q] == tag;
            if (!seen && n < cap)
                tags[n++] = tag;
            else if (!seen)
                n++;
        }
    }
    return any ? n : -1;
}
