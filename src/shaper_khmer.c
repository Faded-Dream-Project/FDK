/* shaper_khmer.c — the Khmer shaper: the buffer divides into
 * syllables by a grammar over the Indic categories of the characters
 * (the coeng, the ro, the vowel signs by their position, the robat and
 * the signs around it), as HarfBuzz's does. The syllables are
 * reordered first — a coeng + ro moves to the start of its syllable
 * under the pref feature (the glyphs after it take cfar), a left matra
 * moves to the start, and the broken syllables get a dotted circle —
 * the masks of the features are set up there (blwf, abvf and pstf on
 * the glyphs after the base); then locl, ccmp and the basic features
 * apply within the syllables, and pres, abvs, blws and psts, the
 * common features and the user's over the whole buffer. */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"
#include "indic_tables.h"
#include "syllable_re.h"

#include <stdlib.h>
#include <string.h>

#define TAG(a, b, c, d) FDK_OT_TAG(a, b, c, d)

bool fdk__shaper_khmer(uint32_t script)
{
    return script == TAG('K', 'h', 'm', 'r');
}

/* the syllable types of the grammar */
enum { KH_CONSONANT_SYLLABLE, KH_BROKEN_CLUSTER, KH_NON_KHMER_CLUSTER };

/* The grammar (HarfBuzz's khmer machine, by the Indic categories):
 *
 *   c = (C | Ra | V);
 *   cn = c.((ZWJ|ZWNJ)?.Robatic)?;
 *   xgroup = ((ZWJ | ZWNJ)*.Xgroup)*;
 *   ygroup = Ygroup*;
 *   matra_group = VPre? xgroup VBlw? xgroup ((ZWJ|ZWNJ)?.VAbv)? xgroup VPst?;
 *   syllable_tail = xgroup matra_group xgroup (H.c)? ygroup;
 *   broken_cluster = Robatic? (H.cn)* (H | syllable_tail);
 *   consonant_syllable = (cn | PLACEHOLDER | DOTTEDCIRCLE) broken_cluster;
 *
 * in the letters of the table below. */
#define KH_C "[CRV]"
#define KH_CN KH_C "([JN]?[b])?"
#define KH_XGROUP "([JN]*[x])*"
#define KH_MATRA "[P]?" KH_XGROUP "[B]?" KH_XGROUP "([JN]?[A])?" KH_XGROUP "[T]?"
#define KH_TAIL KH_XGROUP KH_MATRA KH_XGROUP "([H]" KH_C ")?" "[y]*"
#define KH_BROKEN "[b]?([H]" KH_CN ")*([H]|" KH_TAIL ")"
#define KH_SYLLABLE "(" KH_CN "|[p]|[d])" KH_BROKEN

typedef struct {
    syl_regex consonant, broken;
    bool ready;
} khmer_grammar;

static const khmer_grammar *khmer_grammar_get(void)
{
    static khmer_grammar g;
    if (!g.ready) {
        /* the pattern letters and the categories they stand for */
        uint8_t letter[128] = { 0 };
        letter['C'] = ICAT_C;
        letter['R'] = ICAT_Ra;
        letter['V'] = ICAT_V;
        letter['H'] = ICAT_H;
        letter['J'] = ICAT_ZWJ;
        letter['N'] = ICAT_ZWNJ;
        letter['b'] = ICAT_Robatic;
        letter['x'] = ICAT_Xgroup;
        letter['y'] = ICAT_Ygroup;
        letter['P'] = ICAT_VPre;
        letter['B'] = ICAT_VBlw;
        letter['A'] = ICAT_VAbv;
        letter['T'] = ICAT_VPst;
        letter['p'] = ICAT_PLACEHOLDER;
        letter['d'] = ICAT_DOTTEDCIRCLE;
        g.ready = syl_regex_compile(&g.consonant, KH_SYLLABLE, letter) &&
                  syl_regex_compile(&g.broken, KH_BROKEN, letter);
    }
    return g.ready ? &g : NULL;
}

/* ------------------------------------------------------------ features --- */

enum { F_PREF, F_BLWF, F_ABVF, F_PSTF, F_CFAR, F_PRES, F_ABVS, F_BLWS, F_PSTS, F_COUNT };
static const uint32_t khmer_tags[F_COUNT] = {
    0x70726566u /* pref */, 0x626c7766u /* blwf */, 0x61627666u /* abvf */, 0x70737466u /* pstf */,
    0x63666172u /* cfar */, 0x70726573u /* pres */, 0x61627673u /* abvs */, 0x626c7773u /* blws */,
    0x70737473u /* psts */
};

typedef struct {
    layout *l;
    uint32_t chosen, lang;
    uint32_t mask[F_CFAR + 1]; /* the basic features' bits; 0 when the font lacks it */
} khmer_plan;

/* the lookups of the features `first..first+n` for a stage: `mask` on
 * the glyphs they apply to, the joiners kept in the input sequences
 * (unless `auto_joiners`), the match within the syllable (unless
 * `per_syllable` is clear); a feature the user switched off is left
 * out */
static int stage_of(const khmer_plan *p, const uint32_t *want, int n_want, uint32_t mask,
                    bool auto_joiners, bool per_syllable, const uint32_t *tags,
                    const uint32_t *values, int n_tags, stage_lookup *out, int cap)
{
    int n = 0;
    for (int w = 0; w < n_want; w++) {
        uint32_t value;
        if (otl_user_value(tags, values, n_tags, want[w], &value) && value == 0)
            continue;
        uint16_t lookups[OTL_MAX_LOOKUPS];
        int k = otl_feature_lookups(p->l, p->chosen, p->lang, want[w], 1, lookups, OTL_MAX_LOOKUPS);
        for (int q = 0; q < k && n < cap; q++) {
            out[n].index = lookups[q];
            out[n].mask = mask;
            out[n].alternate = 1;
            out[n].auto_zwnj = auto_joiners;
            out[n].auto_zwj = auto_joiners;
            out[n].per_syllable = per_syllable;
            out[n].form = FORM_NONE;
            n++;
        }
    }
    otl_sort_stage(out, n);
    return n;
}

/* ------------------------------------------------------------ syllables --- */

static void find_syllables(buf *b, const khmer_grammar *g, uint8_t *types)
{
    size_t start = 0;
    int serial = 0;
    while (start < b->n) {
        /* the longest rule; of equals, the consonant syllable (the
         * first listed) */
        /* the longest rule wins; of equals, the first listed (any
         * other character is the last rule) */
        int type = KH_NON_KHMER_CLUSTER;
        size_t end = 0;
        size_t e = syl_regex_match(&g->consonant, b->cat, b->n, start);
        if (e > start && e > end) {
            end = e;
            type = KH_CONSONANT_SYLLABLE;
        }
        e = syl_regex_match(&g->broken, b->cat, b->n, start);
        if (e > start && e > end) {
            end = e;
            type = KH_BROKEN_CLUSTER;
        }
        if (!end)
            end = start + 1;
        serial = serial == 0xffff ? 1 : serial + 1;
        types[serial] = (uint8_t)type;
        for (size_t i = start; i < end; i++)
            b->syl[i] = (uint16_t)serial;
        start = end;
    }
}

/* the broken syllables get a dotted circle before their marks, when
 * the font has one */
static bool insert_dotted_circles(buf *b, const fdk_sfnt *sf, const uint8_t *types)
{
    uint32_t gid = fdk__cmap_lookup(sf, 0x25CC);
    if (!gid || gid >= sf->num_glyphs)
        return false;
    bool any = false;
    for (size_t i = 0; i < b->n;) {
        uint16_t s = b->syl[i];
        if (types[s] != KH_BROKEN_CLUSTER) {
            i++;
            continue;
        }
        size_t end = i;
        while (end < b->n && b->syl[end] == s)
            end++;
        if (!otl_buf_room(b, i, 1))
            return any;
        /* the opened slot keeps the properties of the glyph it now
         * precedes (its syllable, mask and cluster); it is the circle */
        size_t at = i;
        b->g[at].gid = (uint16_t)gid;
        b->g[at].x_advance = 0;
        b->g[at].x_offset = 0;
        b->g[at].y_offset = 0;
        b->g[at].cluster = b->g[at + 1].cluster;
        b->components[at] = 0;
        b->cls[at] = 0;
        b->done[at] = 0;
        if (b->lig)
            b->lig[at] = 0;
        b->cps[at] = 0x25CC;
        b->cat[at] = ICAT_DOTTEDCIRCLE;
        b->pos[at] = IPOS_END;
        b->flags[at] = 0;
        b->ign[at] = 0;
        b->guess[at] = 0;
        any = true;
        i = end + 1;
    }
    return any;
}

/* a coeng + ro (the second subscript at most) moves to the start of
 * the syllable under pref, the glyphs after it take cfar; a left matra
 * moves to the start; the glyphs after the base take blwf, abvf and
 * pstf */
static void reorder_syllable(const khmer_plan *p, buf *b, size_t start, size_t end)
{
    uint32_t post = p->mask[F_BLWF] | p->mask[F_ABVF] | p->mask[F_PSTF];
    for (size_t i = start + 1; i < end; i++)
        b->mask[i] |= post;
    int num_coengs = 0;
    for (size_t i = start + 1; i < end; i++) {
        if (b->cat[i] == ICAT_H && num_coengs <= 2 && i + 1 < end) {
            num_coengs++;
            if (b->cat[i + 1] == ICAT_Ra) {
                b->mask[i] |= p->mask[F_PREF];
                b->mask[i + 1] |= p->mask[F_PREF];
                otl_buf_merge_clusters(b, start, i + 2);
                /* the coeng and the ro to the start, in their order */
                otl_buf_move(b, i, start);
                otl_buf_move(b, i + 1, start + 1);
                if (p->mask[F_CFAR])
                    for (size_t j = i + 2; j < end; j++)
                        b->mask[j] |= p->mask[F_CFAR];
                num_coengs = 2; /* done */
            }
        } else if (b->cat[i] == ICAT_VPre) {
            otl_buf_merge_clusters(b, start, i + 1);
            otl_buf_move(b, i, start);
        }
    }
}

/* ------------------------------------------------------------ the shaper --- */

size_t fdk__shaper_substitute_khmer(buf *b, layout *l, const fdk_sfnt *sf, uint32_t chosen,
                                    uint32_t lang, const uint32_t *tags, const uint32_t *values,
                                    int n_tags)
{
    khmer_plan plan;
    memset(&plan, 0, sizeof plan);
    khmer_plan *p = &plan;
    p->l = l;
    p->chosen = chosen;
    p->lang = lang;
    uint16_t lookups[OTL_MAX_LOOKUPS];
    for (int k = 0; k <= F_CFAR; k++) {
        uint32_t value;
        if (otl_user_value(tags, values, n_tags, khmer_tags[k], &value) && value == 0)
            continue;
        if (otl_feature_lookups(l, chosen, lang, khmer_tags[k], 1, lookups, OTL_MAX_LOOKUPS) > 0)
            p->mask[k] = 1u << (1 + k);
    }

    for (size_t i = 0; i < b->n; i++) {
        uint8_t cat, pos;
        fdk__indic_class(b->cps ? b->cps[i] : 0, &cat, &pos);
        b->cat[i] = cat;
        b->pos[i] = pos;
        b->mask[i] = 1;
    }
    const khmer_grammar *g = khmer_grammar_get();
    uint8_t *types = malloc((b->n + 2) * sizeof *types);
    if (!g || !types) {
        free(types);
        return b->n;
    }
    find_syllables(b, g, types);

    /* 1. the reordering */
    insert_dotted_circles(b, sf, types);
    {
        size_t start = 0;
        while (start < b->n) {
            size_t end = start + 1;
            while (end < b->n && b->syl[end] == b->syl[start])
                end++;
            if (types[b->syl[start]] != KH_NON_KHMER_CLUSTER)
                reorder_syllable(p, b, start, end);
            start = end;
        }
    }

    ctx c;
    memset(&c, 0, sizeof c);
    c.l = l;
    c.b = b;
    stage_lookup lk[2 * OTL_MAX_LOOKUPS];
    int n;

    /* 2. locl and ccmp, and the basic features on their glyphs, all in
     * one stage within the syllables */
    {
        static const uint32_t common[] = { 0x6c6f636cu /* locl */, 0x63636d70u /* ccmp */ };
        n = stage_of(p, common, 2, 1, true, true, tags, values, n_tags, lk, OTL_MAX_LOOKUPS);
        for (int k = 0; k <= F_CFAR; k++) {
            if (!p->mask[k])
                continue;
            n += stage_of(p, &khmer_tags[k], 1, p->mask[k], false, true, tags, values, n_tags,
                          lk + n, (int)(sizeof lk / sizeof lk[0]) - n);
        }
        otl_sort_stage(lk, n);
        otl_apply_stage(&c, lk, n);
    }

    /* 3. the other features over the whole buffer (the syllables are
     * let go) */
    n = stage_of(p, khmer_tags + F_PRES, 4, 1, false, false, tags, values, n_tags, lk,
                 OTL_MAX_LOOKUPS);
    otl_apply_stage(&c, lk, n);

    /* 4. the common features (clig among them, as the Khmer
     * specification asks; liga is not applied) and the user's features */
    {
        static const uint32_t common[] = { 0x726c6967u /* rlig */, 0x63616c74u /* calt */,
                                           0x636c6967u /* clig */, 0x72636c74u /* rclt */ };
        n = stage_of(p, common, 4, 1, true, false, tags, values, n_tags, lk, OTL_MAX_LOOKUPS);
        for (int u = 0; u < n_tags && n < (int)(sizeof lk / sizeof lk[0]); u++) {
            if (!values || !values[u])
                continue;
            bool listed = false;
            for (int f = 0; f < F_COUNT && !listed; f++)
                listed = khmer_tags[f] == tags[u];
            for (int w = 0; w < 4 && !listed; w++)
                listed = common[w] == tags[u];
            if (listed || tags[u] == 0x6c6f636cu /* locl */ || tags[u] == 0x63636d70u /* ccmp */)
                continue;
            uint16_t found[OTL_MAX_LOOKUPS];
            int k = otl_feature_lookups(l, chosen, lang, tags[u], values[u], found, OTL_MAX_LOOKUPS);
            for (int q = 0; q < k && n < (int)(sizeof lk / sizeof lk[0]); q++) {
                lk[n].index = found[q];
                lk[n].mask = 1;
                lk[n].alternate = values[u];
                lk[n].auto_zwnj = lk[n].auto_zwj = true;
                lk[n].per_syllable = false;
                lk[n].form = FORM_NONE;
                n++;
            }
        }
        otl_sort_stage(lk, n);
        otl_apply_stage(&c, lk, n);
    }
    free(types);
    return b->n;
}
