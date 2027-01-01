/* shaper_myanmar.c — the Myanmar shaper: the buffer divides into
 * syllables by a grammar over the Indic categories of the characters
 * (the kinzi, the medials, the vowel signs by their position, the
 * asat, the tones), as HarfBuzz's does. After locl and ccmp within
 * the syllables, the syllables are reordered: every glyph gets the
 * position it is drawn at (the kinzi and what precedes the base after
 * the main glyph, the medials ra and the left matras before the base,
 * the rest in the order the grammar stacks them), the glyphs are sorted
 * by it, the left matras are turned around; the broken syllables get a
 * dotted circle. Then rphf, pref, blwf and pstf apply one stage each,
 * and pres, abvs, blws, psts, the common features and the user's over
 * the whole buffer. */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"
#include "indic_tables.h"
#include "syllable_re.h"

#include <stdlib.h>
#include <string.h>

#define TAG(a, b, c, d) FDK_OT_TAG(a, b, c, d)

bool fdk__shaper_myanmar(uint32_t script)
{
    return script == TAG('M', 'y', 'm', 'r');
}

/* the syllable types of the grammar */
enum { MY_CONSONANT_SYLLABLE, MY_BROKEN_CLUSTER, MY_NON_MYANMAR_CLUSTER };

/* The grammar (HarfBuzz's myanmar machine, by the Indic categories):
 *
 *   j = ZWJ | ZWNJ;
 *   k = (Ra As H);                      the kinzi
 *   sm = SM | SMPst;
 *   c = C | Ra;
 *   medial_group = MY? As? MR? ((MW MH? ML? | MH ML? | ML) As?)?;
 *   main_vowel_group = (VPre.VS?)* VAbv* VBlw* A* (DB As?)?;
 *   post_vowel_group = VPst MH? ML? As* VAbv* A* (DB As?)?;
 *   tone_group = sm | PT A* DB? As?;
 *   complex_syllable_tail = As* medial_group main_vowel_group post_vowel_group* tone_group* j?;
 *   syllable_tail = (H (c | IV).VS?)* (H | complex_syllable_tail);
 *   consonant_syllable = (k | CS)? (c | IV | GB | DOTTEDCIRCLE).VS? syllable_tail;
 *   broken_cluster = k? VS? syllable_tail;
 *
 * in the letters of the table below (A is the vowel sign above, a the
 * asat and n the anusvara). */
#define MY_J "[JN]"
#define MY_K "[R][a][H]"
#define MY_SM "[SM]"
#define MY_C "[CR]"
#define MY_MEDIAL "[Y]?[a]?[r]?(([W][h]?[l]?|[h][l]?|[l])[a]?)?"
#define MY_MAIN_VOWEL "([P][v]?)*[A]*[B]*[n]*([D][a]?)?"
#define MY_POST_VOWEL "[T][h]?[l]?[a]*[A]*[n]*([D][a]?)?"
#define MY_TONE "(" MY_SM "|[t][n]*[D]?[a]?)"
#define MY_COMPLEX_TAIL "[a]*" MY_MEDIAL MY_MAIN_VOWEL "(" MY_POST_VOWEL ")*(" MY_TONE ")*" MY_J "?"
#define MY_TAIL "([H](" MY_C "|[I])[v]?)*([H]|" MY_COMPLEX_TAIL ")"
#define MY_SYLLABLE "(" MY_K "|[K])?(" MY_C "|[I]|[G]|[d])[v]?" MY_TAIL
#define MY_BROKEN "(" MY_K ")?[v]?" MY_TAIL

typedef struct {
    syl_regex consonant, broken;
    bool ready;
} myanmar_grammar;

static const myanmar_grammar *myanmar_grammar_get(void)
{
    static myanmar_grammar g;
    if (!g.ready) {
        uint8_t letter[128] = { 0 };
        letter['C'] = ICAT_C;
        letter['I'] = ICAT_V; /* the independent vowels: the table's vowel code */
        letter['D'] = ICAT_N; /* the dot below: the table's nukta code */
        letter['H'] = ICAT_H;
        letter['N'] = ICAT_ZWNJ;
        letter['J'] = ICAT_ZWJ;
        letter['M'] = ICAT_SMPst;
        letter['S'] = ICAT_SM;
        letter['G'] = ICAT_GB;
        letter['d'] = ICAT_DOTTEDCIRCLE;
        letter['a'] = ICAT_As;
        letter['n'] = ICAT_A;
        letter['R'] = ICAT_Ra;
        letter['K'] = ICAT_CS;
        letter['A'] = ICAT_VAbv;
        letter['B'] = ICAT_VBlw;
        letter['P'] = ICAT_VPre;
        letter['T'] = ICAT_VPst;
        letter['s'] = ICAT_As;
        letter['h'] = ICAT_MH;
        letter['r'] = ICAT_MR;
        letter['W'] = ICAT_MW;
        letter['Y'] = ICAT_MY;
        letter['t'] = ICAT_PT;
        letter['v'] = ICAT_VS;
        letter['l'] = ICAT_ML;
        g.ready = syl_regex_compile(&g.consonant, MY_SYLLABLE, letter) &&
                  syl_regex_compile(&g.broken, MY_BROKEN, letter);
    }
    return g.ready ? &g : NULL;
}

/* ------------------------------------------------------------ features --- */

enum { F_RPHF, F_PREF, F_BLWF, F_PSTF, F_PRES, F_ABVS, F_BLWS, F_PSTS, F_COUNT };
static const uint32_t myanmar_tags[F_COUNT] = {
    0x72706866u /* rphf */, 0x70726566u /* pref */, 0x626c7766u /* blwf */, 0x70737466u /* pstf */,
    0x70726573u /* pres */, 0x61627673u /* abvs */, 0x626c7773u /* blws */, 0x70737473u /* psts */
};

typedef struct {
    layout *l;
    uint32_t chosen, lang;
} myanmar_plan;

static int stage_of(const myanmar_plan *p, const uint32_t *want, int n_want, uint32_t mask,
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

static void find_syllables(buf *b, const myanmar_grammar *g, uint8_t *types)
{
    size_t start = 0;
    int serial = 0;
    while (start < b->n) {
        /* the longest rule wins; of equals, the first listed (any
         * other character is the last rule) */
        int type = MY_NON_MYANMAR_CLUSTER;
        size_t end = 0;
        size_t e = syl_regex_match(&g->consonant, b->cat, b->n, start);
        if (e > start && e > end) {
            end = e;
            type = MY_CONSONANT_SYLLABLE;
        }
        e = syl_regex_match(&g->broken, b->cat, b->n, start);
        if (e > start && e > end) {
            end = e;
            type = MY_BROKEN_CLUSTER;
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
        if (types[s] != MY_BROKEN_CLUSTER) {
            i++;
            continue;
        }
        size_t end = i;
        while (end < b->n && b->syl[end] == s)
            end++;
        if (!otl_buf_room(b, i, 1))
            return any;
        b->g[i].gid = (uint16_t)gid;
        b->g[i].x_advance = 0;
        b->g[i].x_offset = 0;
        b->g[i].y_offset = 0;
        b->g[i].cluster = b->g[i + 1].cluster;
        b->components[i] = 0;
        b->cls[i] = 0;
        b->done[i] = 0;
        if (b->lig)
            b->lig[i] = 0;
        b->cps[i] = 0x25CC;
        b->cat[i] = ICAT_DOTTEDCIRCLE;
        b->pos[i] = IPOS_END;
        b->flags[i] = 0;
        b->ign[i] = 0;
        b->guess[i] = 0;
        any = true;
        i = end + 1;
    }
    return any;
}

static bool is_consonant(const buf *b, size_t i)
{
    if (b->flags[i] & OTL_LIGATED)
        return false;
    switch (b->cat[i]) {
    case ICAT_C: case ICAT_CS: case ICAT_Ra: case ICAT_IV: case ICAT_GB: case ICAT_DOTTEDCIRCLE:
        return true;
    default:
        return false;
    }
}

/* the positions of a syllable's glyphs (the kinzi and what comes
 * before the base after the main glyph, the base, then the medials and
 * the vowels by the order the grammar stacks them), the glyphs sorted
 * by them, the left matras turned around */
static void reorder_syllable(buf *b, size_t start, size_t end)
{
    size_t base = end;
    bool has_reph = false;
    size_t limit = start;
    if (start + 3 <= end && b->cat[start] == ICAT_Ra && b->cat[start + 1] == ICAT_As &&
        b->cat[start + 2] == ICAT_H) {
        limit += 3;
        base = start;
        has_reph = true;
    }
    if (!has_reph)
        base = limit;
    for (size_t i = limit; i < end; i++) {
        if (is_consonant(b, i)) {
            base = i;
            break;
        }
    }
    size_t i = start;
    for (; i < start + (has_reph ? 3 : 0); i++)
        b->pos[i] = IPOS_AFTER_MAIN;
    for (; i < base; i++)
        b->pos[i] = IPOS_PRE_C;
    if (i < end) {
        b->pos[i] = IPOS_BASE_C;
        i++;
    }
    uint8_t pos = IPOS_AFTER_MAIN;
    for (; i < end; i++) {
        uint8_t cat = b->cat[i];
        if (cat == ICAT_MR) {
            b->pos[i] = IPOS_PRE_C;
            continue;
        }
        if (cat == ICAT_VPre) {
            b->pos[i] = IPOS_PRE_M;
            continue;
        }
        if (cat == ICAT_VS) {
            b->pos[i] = i > 0 ? b->pos[i - 1] : pos;
            continue;
        }
        if (pos == IPOS_AFTER_MAIN && cat == ICAT_VBlw) {
            pos = IPOS_BELOW_C;
            b->pos[i] = pos;
            continue;
        }
        if (pos == IPOS_BELOW_C && cat == ICAT_A) {
            b->pos[i] = IPOS_BEFORE_SUB;
            continue;
        }
        if (pos == IPOS_BELOW_C && cat == ICAT_VBlw) {
            b->pos[i] = pos;
            continue;
        }
        if (pos == IPOS_BELOW_C && cat != ICAT_A) {
            pos = IPOS_AFTER_SUB;
            b->pos[i] = pos;
            continue;
        }
        b->pos[i] = pos;
    }
    /* a stable insertion sort by the position */
    for (size_t k = start + 1; k < end; k++) {
        size_t j = k;
        while (j > start && b->pos[j - 1] > b->pos[k])
            j--;
        if (j == k)
            continue;
        otl_buf_merge_clusters(b, j, k + 1);
        otl_buf_move(b, k, j);
    }
    /* the left matras turned around, each left matra's own sequence
     * (its variation selector and the like) back in its order */
    size_t first = end, last = end;
    for (size_t k = start; k < end; k++) {
        if (b->pos[k] == IPOS_PRE_M) {
            if (first == end)
                first = k;
            last = k;
        }
    }
    if (first < last) {
        otl_buf_reverse(b, first, last + 1);
        size_t i = first;
        for (size_t j = i; j <= last; j++) {
            if (b->cat[j] == ICAT_VPre) {
                otl_buf_reverse(b, i, j + 1);
                i = j + 1;
            }
        }
    }
}

/* ------------------------------------------------------------ the shaper --- */

size_t fdk__shaper_substitute_myanmar(buf *b, layout *l, const fdk_sfnt *sf, uint32_t chosen,
                                      uint32_t lang, const uint32_t *tags, const uint32_t *values,
                                      int n_tags)
{
    myanmar_plan plan;
    memset(&plan, 0, sizeof plan);
    myanmar_plan *p = &plan;
    p->l = l;
    p->chosen = chosen;
    p->lang = lang;

    for (size_t i = 0; i < b->n; i++) {
        uint8_t cat, pos;
        fdk__indic_class(b->cps ? b->cps[i] : 0, &cat, &pos);
        b->cat[i] = cat;
        b->pos[i] = pos;
        b->mask[i] = 1;
    }
    const myanmar_grammar *g = myanmar_grammar_get();
    uint8_t *types = malloc((b->n + 2) * sizeof *types);
    if (!g || !types) {
        free(types);
        return b->n;
    }
    find_syllables(b, g, types);
    ctx c;
    memset(&c, 0, sizeof c);
    c.l = l;
    c.b = b;
    stage_lookup lk[2 * OTL_MAX_LOOKUPS];
    int n;

    /* 1. locl and ccmp within the syllables */
    {
        static const uint32_t common[] = { 0x6c6f636cu /* locl */, 0x63636d70u /* ccmp */ };
        n = stage_of(p, common, 2, 1, true, true, tags, values, n_tags, lk, OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
    }

    /* 2. the reordering */
    insert_dotted_circles(b, sf, types);
    {
        size_t start = 0;
        while (start < b->n) {
            size_t end = start + 1;
            while (end < b->n && b->syl[end] == b->syl[start])
                end++;
            if (types[b->syl[start]] != MY_NON_MYANMAR_CLUSTER)
                reorder_syllable(b, start, end);
            start = end;
        }
    }

    /* 3. the basic features, a stage each, within the syllables */
    for (int f = F_RPHF; f <= F_PSTF; f++) {
        n = stage_of(p, &myanmar_tags[f], 1, 1, false, true, tags, values, n_tags, lk,
                     OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
    }

    /* 4. the other features over the whole buffer (the syllables are
     * let go) */
    n = stage_of(p, myanmar_tags + F_PRES, 4, 1, false, false, tags, values, n_tags, lk,
                 OTL_MAX_LOOKUPS);
    otl_apply_stage(&c, lk, n);

    /* 5. the common features and the user's features */
    {
        static const uint32_t common[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */,
                                           0x726c6967u /* rlig */, 0x63616c74u /* calt */,
                                           0x636c6967u /* clig */, 0x72636c74u /* rclt */, 0x6c696761u /* liga */ };
        n = stage_of(p, common, 7, 1, true, false, tags, values, n_tags, lk, OTL_MAX_LOOKUPS);
        for (int u = 0; u < n_tags && n < (int)(sizeof lk / sizeof lk[0]); u++) {
            if (!values || !values[u])
                continue;
            bool listed = false;
            for (int f = 0; f < F_COUNT && !listed; f++)
                listed = myanmar_tags[f] == tags[u];
            for (int w = 0; w < 7 && !listed; w++)
                listed = common[w] == tags[u];
            if (listed)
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
