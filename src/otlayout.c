/* otlayout.c — OpenType layout (GSUB and GPOS) for the built-in
 * shaper: script and language systems, features and their lookups,
 * coverage and class definitions, and the lookup types the common
 * scripts need. Every offset is bounds-checked against the table it
 * lives in; a malformed table shapes as if it were absent.
 *
 * GSUB: type 1 (single), 3 (alternate), 4 (ligature), 5 (context) and
 * 6 (chaining context), formats 1, 2 and 3, and 7 (extension).
 * GPOS: type 1 (single adjustment), 2 (pair adjustment, both formats)
 * and 9 (extension). Device tables are read for their size only:
 * adjustments apply at the font's design metrics. Mark attachment
 * (GPOS 4, 5, 6) is a separate step (otl_attach). */

#include "fdk_internal.h"
#include "fdk_font.h"

#include <stdlib.h>
#include <string.h>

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

/* ---------------------------------------------------- the shaping buffer --- */

typedef struct {
    fdk_shaped_glyph *g;
    size_t n;
    int *components;  /* characters each glyph came from (a ligature: several) */
    uint8_t *done;    /* the glyph was substituted by the lookup running */
} buf;

static void buf_remove(buf *b, size_t at, size_t count)
{
    if (at + count > b->n)
        count = b->n - at;
    memmove(b->g + at, b->g + at + count, (b->n - at - count) * sizeof *b->g);
    memmove(b->components + at, b->components + at + count,
            (b->n - at - count) * sizeof *b->components);
    memmove(b->done + at, b->done + at + count, (b->n - at - count) * sizeof *b->done);
    b->n -= count;
}

/* ------------------------------------------------------------ the layout --- */

#define OTL_MAX_LOOKUPS 96
#define OTL_MAX_DEPTH 4

typedef struct {
    tab table; /* GSUB or GPOS */
    tab feature_list, lookup_list;
    uint16_t n_features, n_lookups, num_glyphs;
    uint16_t lookup[OTL_MAX_LOOKUPS]; /* the lookups to apply, in order */
    uint32_t lookup_alt[OTL_MAX_LOOKUPS]; /* the alternate each chooses */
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

/* ------------------------------------------------------- match records ---
 * SequenceLookupRecord: sequenceIndex, lookupListIndex. Applied at
 * position i + sequenceIndex (which must still exist). */

typedef struct {
    layout *l;
    int depth;
    uint32_t alternate; /* the alternate value of the lookup being applied */
} ctx;

/* ------------------------------------------------------------ GSUB ----- */

static bool gsub_apply(ctx *c, uint16_t index, buf *b);

/* RuleSet-driven formats 1 and 2 of context (type 5) and chaining
 * (type 6): `chaining` selects the record layout with backtrack and
 * lookahead sequences. */
static bool apply_rules(ctx *c, tab ruleset, buf *b, size_t i, tab back_classes, tab in_classes,
                        tab look_classes, bool chaining)
{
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
            for (int k = 0; k < nb && ok; k++, at += 2) {
                uint16_t want = rd16(rule, at);
                ok = i >= (size_t)k + 1 &&
                     (back_classes.base
                          ? class_of(back_classes, b->g[i - 1 - (size_t)k].gid) == want
                          : b->g[i - 1 - (size_t)k].gid == want);
            }
            if (!ok)
                continue;
        }
        /* inputGlyphCount (glyphCount), then the input sequence from
         * the second glyph on; the first glyph was matched already */
        uint16_t glyph_count = rd16(rule, at);
        at += 2;
        uint32_t input_at = at;
        at += 2u * (glyph_count ? glyph_count - 1 : 0);
        if (glyph_count == 0 || i + glyph_count > b->n)
            continue;
        for (int k = 1; k < glyph_count && ok; k++) {
            uint16_t want = rd16(rule, input_at + 2 * (k - 1));
            ok = in_classes.base ? class_of(in_classes, b->g[i + k].gid) == want
                                 : b->g[i + k].gid == want;
        }
        if (!ok)
            continue;
        if (chaining) {
            uint16_t nl = rd16(rule, at);
            uint32_t look_at = at + 2;
            at += 2 + 2u * nl;
            for (int k = 0; k < nl && ok; k++) {
                uint16_t want = rd16(rule, look_at + 2 * k);
                ok = i + glyph_count + (size_t)k < b->n &&
                     (look_classes.base
                          ? class_of(look_classes, b->g[i + glyph_count + k].gid) == want
                          : b->g[i + glyph_count + k].gid == want);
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
            if (i + seq < b->n)
                gsub_apply(c, li, b);
        }
        return true;
    }
    return false;
}

/* formats 1 and 2 of context and chaining: find the rule set of the
 * glyph at i (by coverage index, or by its input class), then apply
 * its rules */
static bool apply_rule_sets(ctx *c, tab st, buf *b, size_t i, bool chaining)
{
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
    return apply_rules(c, ruleset, b, i, back, in, look, chaining);
}

/* format 3 of context (type 5) and chaining (type 6): coverage
 * sequences and lookup records */
static bool apply_coverage_chain(ctx *c, tab st, buf *b, size_t i, bool chaining)
{
    uint32_t at = 2;
    if (chaining) {
        uint16_t nb = rd16(st, at);
        at += 2;
        for (int k = 0; k < nb; k++, at += 2) {
            size_t pos = i - 1 - (size_t)k;
            tab cv = sub(st, rd16(st, at));
            if (i < (size_t)k + 1 || cov_index(cv, b->g[pos].gid) < 0)
                return false;
        }
    }
    uint16_t glyph_count = rd16(st, at);
    at += 2;
    if (glyph_count == 0 || i + glyph_count > b->n)
        return false;
    for (int k = 0; k < glyph_count; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        if (cov_index(cv, b->g[i + k].gid) < 0)
            return false;
    }
    if (chaining) {
        uint16_t nl = rd16(st, at);
        at += 2;
        for (int k = 0; k < nl; k++, at += 2) {
            tab cv = sub(st, rd16(st, at));
            if (i + glyph_count + (size_t)k >= b->n ||
                cov_index(cv, b->g[i + glyph_count + k].gid) < 0)
                return false;
        }
    }
    uint16_t n_seq = rd16(st, at);
    at += 2;
    for (int q = 0; q < n_seq; q++) {
        uint16_t seq = rd16(st, at + 4 * q), li = rd16(st, at + 4 * q + 2);
        if (i + seq < b->n)
            gsub_apply(c, li, b);
    }
    return true;
}

static bool gsub_apply(ctx *c, uint16_t index, buf *b)
{
    if (c->depth >= OTL_MAX_DEPTH)
        return false;
    layout *l = c->l;
    tab lk = lookup_table(l, index);
    if (!valid(lk))
        return false;
    uint16_t n_subs = lookup_count(lk);
    c->depth++;
    bool any = false;
    for (size_t i = 0; i < b->n; i++) {
        if (b->done[i])
            continue;
        for (int s = 0; s < n_subs; s++) {
            int type = 0;
            tab st = lookup_sub(l, lk, s, &type);
            if (!valid(st) || type == 0)
                continue;
            bool hit = false;
            if (type == 1) {
                tab cov = sub(st, rd16(st, 2));
                int ci = cov_index(cov, b->g[i].gid);
                if (ci >= 0) {
                    uint16_t fmt = rd16(st, 0);
                    /* format 1 adds a signed delta modulo 65536 */
                    uint32_t gid = fmt == 1 ? (uint16_t)(b->g[i].gid + (uint16_t)rds16(st, 4))
                                            : rd16(st, 6 + 2 * ci);
                    if (fmt == 2 && 6u + 2u * rd16(st, 4) > st.len)
                        gid = b->g[i].gid;
                    if (gid != b->g[i].gid && gid < c->l->num_glyphs) {
                        b->g[i].gid = gid;
                        hit = true;
                    }
                }
            } else if (type == 3) {
                tab cov = sub(st, rd16(st, 2));
                int ci = cov_index(cov, b->g[i].gid);
                if (ci >= 0) {
                    tab alt = sub(st, rd16(st, 6 + 2 * ci));
                    uint16_t n_alt = rd16(alt, 0);
                    uint32_t pick = c->alternate ? c->alternate - 1 : 0;
                    if (n_alt && pick < n_alt && 2u + 2u * n_alt <= alt.len &&
                        rd16(alt, 2 + 2 * pick) < c->l->num_glyphs) {
                        b->g[i].gid = rd16(alt, 2 + 2 * pick);
                        hit = true;
                    }
                }
            } else if (type == 4) {
                tab cov = sub(st, rd16(st, 2));
                int ci = cov_index(cov, b->g[i].gid);
                uint16_t n_sets = rd16(st, 4);
                if (ci >= 0 && ci < n_sets) {
                    tab set = sub(st, rd16(st, 6 + 2 * ci));
                    uint16_t n_lig = rd16(set, 0);
                    for (int s2 = 0; s2 < n_lig && !hit; s2++) {
                        tab lig = sub(set, rd16(set, 2 + 2 * s2));
                        uint16_t n_comp = rd16(lig, 2);
                        if (n_comp == 0 || i + n_comp > b->n || 4u + 2u * n_comp > lig.len)
                            continue;
                        bool match = true;
                        for (int k = 1; k < n_comp && match; k++)
                            match = rd16(lig, 4 + 2 * (k - 1)) == b->g[i + k].gid;
                        if (!match || rd16(lig, 0) >= c->l->num_glyphs)
                            continue;
                        b->g[i].gid = rd16(lig, 0);
                        b->components[i] += n_comp - 1;
                        buf_remove(b, i + 1, n_comp - 1);
                        hit = true;
                    }
                }
            } else if (type == 5 || type == 6) {
                bool chaining = type == 6;
                uint16_t fmt = rd16(st, 0);
                if (fmt == 3)
                    hit = apply_coverage_chain(c, st, b, i, chaining);
                else if (fmt == 1 || fmt == 2)
                    hit = apply_rule_sets(c, st, b, i, chaining);
            }
            if (hit) {
                b->done[i] = 1;
                any = true;
                break;
            }
        }
    }
    c->depth--;
    return any;
}

/* Apply GSUB to the glyphs: the default features of the script and
 * the user's (a user feature replaces the default of the same tag). */
size_t fdk__otl_substitute(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, int *components,
                           uint32_t script, uint32_t lang, const uint32_t *tags,
                           const uint32_t *values, int n_tags)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47535542u, &len);
    layout l;
    if (!layout_open(&l, base, len, sf->num_glyphs) || !l.n_lookups)
        return n;
    uint32_t want[32];
    int nw = 0;
    /* the default features, in the order shapers apply them */
    static const uint32_t defaults[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */,
                                         0x726c6967u /* rlig */, 0x69736f6cu /* isol */,
                                         0x66696e61u /* fina */, 0x6d656469u /* medi */,
                                         0x696e6974u /* init */, 0x6c696761u /* liga */,
                                         0x636c6967u /* clig */, 0x63616c74u /* calt */ };
    /* a feature switched off (value 0) collects no lookups and also
     * switches the default of the same tag off */
    for (int u = 0; u < n_tags && nw < 32; u++) {
        if (!values || values[u])
            want[nw++] = tags[u];
    }
    for (size_t d = 0; d < sizeof defaults / sizeof defaults[0] && nw < 32; d++) {
        bool skip = false;
        for (int u = 0; u < n_tags; u++)
            if (tags[u] == defaults[d])
                skip = true;
        if (!skip)
            want[nw++] = defaults[d];
    }
    /* the alternate values follow the collected features: a user's
     * feature keeps its value, a default takes 1 */
    uint32_t alts[32];
    int k = 0;
    for (int u = 0; u < n_tags && k < nw; u++)
        if (!values || values[u])
            alts[k++] = values ? values[u] : 1;
    for (; k < nw; k++)
        alts[k] = 1;
    if (!layout_collect(&l, script, lang, want, alts, nw))
        return n;
    uint8_t *done = calloc(n, 1);
    if (!done)
        return n;
    buf b = { g, n, components, done };
    ctx c = { &l, 0, 1 };
    for (int k = 0; k < l.n_lookup; k++) {
        memset(done, 0, b.n);
        c.alternate = l.lookup_alt[k];
        gsub_apply(&c, l.lookup[k], &b);
    }
    free(done);
    return b.n;
}

/* -------------------------------------------------------------- GPOS ----- */

/* ValueRecord fields: xPlacement, yPlacement, xAdvance, yAdvance and
 * four device offsets; the count of 16-bit words a format needs */
static int value_words(uint16_t format)
{
    int n = 0;
    for (int bit = 0; bit < 4; bit++)
        if (format & (1u << bit))
            n++;
    for (int bit = 4; bit < 8; bit++)
        if (format & (1u << bit))
            n++;
    return n;
}

/* add a value record at `off` (format `fmt`) to glyph i: placement to
 * the offset, advance to the advance, in font units scaled by `scale`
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

static bool gpos_pair(tab st, buf *b, size_t i, double k)
{
    uint16_t fmt = rd16(st, 0);
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    if (ci < 0 || i + 1 >= b->n)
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
            if (rd16(set, at) != b->g[i + 1].gid)
                continue;
            apply_value(set, at + 2, vf1, &b->g[i], k);
            apply_value(set, at + 2 + 2 * w1, vf2, &b->g[i + 1], k);
            return true;
        }
        return false;
    }
    if (fmt == 2) {
        tab cd1 = sub(st, rd16(st, 10)), cd2 = sub(st, rd16(st, 12));
        uint16_t n1 = rd16(st, 14), n2 = rd16(st, 16);
        uint16_t c1 = class_of(cd1, b->g[i].gid), c2 = class_of(cd2, b->g[i + 1].gid);
        if (c1 >= n1 || c2 >= n2)
            return false;
        /* class1Records: for each class-1 glyph class an array of
         * class2Count pairs, each a ValueRecord1 followed at once by
         * its ValueRecord2 (no offsets) */
        int w1 = value_words(vf1), w2 = value_words(vf2);
        uint32_t at = 18 + 2u * ((uint32_t)c1 * n2 + c2) * (uint32_t)(w1 + w2);
        if (at + 2u * (uint32_t)(w1 + w2) > st.len)
            return false;
        apply_value(st, at, vf1, &b->g[i], k);
        apply_value(st, at + 2u * w1, vf2, &b->g[i + 1], k);
        return true;
    }
    return false;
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

/* GPOS 4 (mark to base), 5 (mark to ligature) and 6 (mark to mark): the
 * mark at i moves so that its anchor meets the anchor of the glyph it
 * attaches to — the base before the run of marks (4), the ligature
 * before them (5: its last component, as FDK does not track which
 * component a mark belongs to) or the mark right before it (6). */
/* GPOS 4 (mark to base), 5 (mark to ligature) and 6 (mark to mark): the
 * mark at i moves so that its anchor meets the anchor of the glyph it
 * attaches to: the base or ligature right before it (over the marks
 * between only when the lookup ignores marks; a ligature's last
 * component stands for the component the mark belongs to, which FDK
 * does not track), or for a mark the mark right before it. */
static bool gpos_mark(tab st, buf *b, size_t i, double k, int type,
                      bool skip_marks)
{
    if (rd16(st, 0) != 1 || i == 0)
        return false;
    tab mark_cov = sub(st, rd16(st, 2));
    tab base_cov = sub(st, rd16(st, 4));
    int mi, bi;
    size_t j;
    if (type == 6) {
        /* mark to mark: the mark at i is a Mark2 that attaches back to
         * a Mark1 right before it */
        mi = cov_index(base_cov, b->g[i].gid);
        j = i - 1;
        bi = cov_index(mark_cov, b->g[j].gid);
    } else {
        mi = cov_index(mark_cov, b->g[i].gid);
        j = i - 1;
        /* only a lookup that ignores marks reaches over the marks
         * between a mark and its base (the lookup flag) */
        if (skip_marks)
            while (j > 0 && cov_index(mark_cov, b->g[j].gid) >= 0)
                j--;
        bi = cov_index(base_cov, b->g[j].gid);
    }
    if (mi < 0 || bi < 0)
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
         * LigatureAttach holds classCount anchors per component */
        uint16_t n_lig = valid(bases) ? rd16(bases, 0) : 0;
        if (bi >= n_lig)
            return false;
        uint32_t la_off = rd16(bases, 2 + 2u * (uint32_t)bi);
        tab la = sub(bases, la_off);
        uint16_t n_comp = valid(la) ? rd16(la, 0) : 0;
        if (!la_off || n_comp == 0)
            return false;
        uint32_t at = 2 + 2u * n_classes * (uint32_t)(n_comp - 1) + 2u * mcls;
        banchor = at + 2 <= la.len ? rd16(la, at) : 0;
        bases = la;
    } else {
        /* BaseArray and Mark2Array: classCount anchors per glyph,
         * offsets from the array's start */
        uint32_t at = 2 + 2u * n_classes * (uint32_t)bi + 2u * mcls;
        banchor = valid(bases) && at + 2 <= bases.len ? rd16(bases, at) : 0;
    }
    if (!banchor || !anchor_xy(bases, banchor, k, &bx, &by) ||
        !anchor_xy(marks, manchor, k, &mx, &my))
        return false;
    /* the mark's pen has moved past everything from the attached glyph
     * on; its anchor has to meet the attached glyph's anchor in that
     * glyph's final position */
    int shift = 0;
    for (size_t q = j; q < i; q++)
        shift += b->g[q].x_advance;
    b->g[i].x_offset += b->g[j].x_offset + bx - mx - shift;
    b->g[i].y_offset += b->g[j].y_offset + by - my;
    /* an attached mark belongs to its base's cluster (as HarfBuzz
     * reports it): a caret never stops between a base and its mark */
    b->g[i].cluster = b->g[j].cluster;
    return true;
}

bool fdk__otl_position(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, uint32_t script,
                       uint32_t lang, const uint32_t *tags, const uint32_t *values,
                       int n_tags, double k)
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
    uint32_t want[32];
    int nw = 0;
    for (int u = 0; u < n_tags && nw < 32; u++) {
        if (!values || values[u])
            want[nw++] = tags[u];
    }
    for (size_t d = 0; d < sizeof defaults / sizeof defaults[0] && nw < 32; d++) {
        bool skip = false;
        for (int u = 0; u < n_tags; u++)
            if (tags[u] == defaults[d])
                skip = true;
        if (!skip)
            want[nw++] = defaults[d];
    }
    uint32_t alts[32];
    int ai = 0;
    for (int u = 0; u < n_tags && ai < nw; u++)
        if (!values || values[u])
            alts[ai++] = values ? values[u] : 1;
    for (; ai < nw; ai++)
        alts[ai] = 1;
    if (!layout_collect(&l, script, lang, want, alts, nw))
        return false;
    int *components = NULL;
    uint8_t *done = NULL;
    buf b = { g, n, components, done };
    bool any = false;
    for (int li = 0; li < l.n_lookup; li++) {
        tab lk = lookup_table(&l, l.lookup[li]);
        if (!valid(lk))
            continue;
        for (int s = 0; s < lookup_count(lk); s++) {
            int type = 0;
            tab st = lookup_sub(&l, lk, s, &type);
            if (!valid(st) || type < 1 || type > 6)
                continue;
            /* the lookup flag: IgnoreMarks lets a mark reach over the
             * marks before it; a lookup restricted to a GDEF mark
             * attachment type (bits 8–15) applies to a mark set FDK
             * does not read, so it is left out (Liberation Sans keeps
             * its mark-to-mark lookup for the Hebrew marks that way) */
            uint16_t flag = lk.len >= 4 ? rd16(lk, 2) : 0;
            if (flag & 0xFF00u)
                continue;
            bool skip_marks = (flag & 0x0008u) != 0;
            for (size_t i = 0; i < b.n; i++) {
                if (type >= 4 && type <= 6) {
                    if (gpos_mark(st, &b, i, k, type, skip_marks))
                        any = true;
                } else if (type == 1) {
                    tab cov = sub(st, rd16(st, 2));
                    int ci = cov_index(cov, b.g[i].gid);
                    uint16_t fmt = rd16(st, 0), vf = rd16(st, 4);
                    if (ci < 0)
                        continue;
                    uint32_t at = fmt == 1 ? 6 : 8 + 2 * value_words(vf) * (uint32_t)ci;
                    apply_value(st, at, vf, &b.g[i], k);
                    any = true;
                } else if (gpos_pair(st, &b, i, k)) {
                    any = true;
                }
            }
        }
    }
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

