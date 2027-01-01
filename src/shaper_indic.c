/* shaper_indic.c — the complex-script shapers' decisions (which script
 * in which font takes which shaper, and how each normalizes and
 * positions) and the Indic shaper: the nine Brahmic scripts of the
 * OpenType Indic specification (Devanagari, Bengali, Gurmukhi,
 * Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam).
 *
 * The shaper classifies every glyph by the Indic Syllabic Category and
 * the Indic Positional Category of its character (the generated table
 * indic_tables.h), cuts the text into syllables (consonant, vowel,
 * standalone, symbol and broken clusters of the specification's
 * grammar), and shapes each one:
 *
 *   1. the localized forms and the glyph composition (locl, ccmp),
 *      within each syllable;
 *   2. the base consonant is found (from the end of the syllable
 *      backwards, skipping the consonants with a below-base or a
 *      post-base form — which the font's blwf, vatu, pstf and pref
 *      lookups say — and a Ra that becomes a reph), the matras and the
 *      modifiers are given their visual positions, the glyphs are
 *      sorted into that order, a dotted circle is put before a broken
 *      cluster's marks, and each glyph gets the mask of the features
 *      that apply to it (rphf for the reph, half and blwf before the
 *      base, blwf, abvf and pstf after it, pref for a pre-base Ra);
 *   3. the basic features run, each in a stage of its own and within
 *      each syllable: nukt, akhn, rphf, rkrf, pref, blwf, abvf, half,
 *      pstf, vatu, cjct;
 *   4. the final reordering brings the pre-base matras and the
 *      pre-base-reordering consonants next to the base (after the last
 *      half form) and the reph to its place (after the main consonant,
 *      before or after the post-base forms, by script);
 *   5. the remaining features run together: init, pres, abvs, blws,
 *      psts, haln.
 *
 * The clusters merge where glyphs move, as the specification's
 * caret rules want. The virama and the joiners are matched as the
 * font's lookups name them (the features keep the joiners manual).
 */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "indic_tables.h"

#define TAG(a, b, c, d) FDK_OT_TAG(a, b, c, d)

/* ------------------------------------------------------------ categories --- */

/* the syllabic category and the visual position of a character (X and
 * END outside the table) */
void fdk__indic_class(uint32_t cp, uint8_t *cat, uint8_t *pos)
{
    int lo = 0, hi = FDK_INDIC_RANGES_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cp < indic_ranges[mid].first)
            hi = mid - 1;
        else if (cp > indic_ranges[mid].last)
            lo = mid + 1;
        else {
            *cat = indic_ranges[mid].cat;
            *pos = indic_ranges[mid].pos;
            return;
        }
    }
    *cat = ICAT_X;
    *pos = IPOS_END;
}

/* --------------------------------------------------------- the scripts ---
 * Per script: whether it has an old-style specification (the fonts
 * written for the first Indic tag; the new one is the tag ending in
 * 2), the virama, where the reph goes, how it forms (from an initial
 * Ra + virama; only with a ZWJ in Telugu; or the encoded repha
 * character of Malayalam) and whether the below-base forms apply
 * before the base too. */
enum { REPH_IMPLICIT, REPH_EXPLICIT, REPH_LOG_REPHA };
enum { BLWF_PRE_AND_POST, BLWF_POST_ONLY };

typedef struct {
    uint32_t script;
    bool old_spec;
    uint32_t virama;
    uint8_t reph_pos, reph_mode, blwf_mode;
} indic_config;

static const indic_config configs[] = {
    { 0, false, 0, IPOS_BEFORE_POST, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('D', 'e', 'v', 'a'), true, 0x094D, IPOS_BEFORE_POST, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('B', 'e', 'n', 'g'), true, 0x09CD, IPOS_AFTER_SUB, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('G', 'u', 'r', 'u'), true, 0x0A4D, IPOS_BEFORE_SUB, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('G', 'u', 'j', 'r'), true, 0x0ACD, IPOS_BEFORE_POST, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('O', 'r', 'y', 'a'), true, 0x0B4D, IPOS_AFTER_MAIN, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('T', 'a', 'm', 'l'), true, 0x0BCD, IPOS_AFTER_POST, REPH_IMPLICIT, BLWF_PRE_AND_POST },
    { TAG('T', 'e', 'l', 'u'), true, 0x0C4D, IPOS_AFTER_POST, REPH_EXPLICIT, BLWF_POST_ONLY },
    { TAG('K', 'n', 'd', 'a'), true, 0x0CCD, IPOS_AFTER_POST, REPH_IMPLICIT, BLWF_POST_ONLY },
    { TAG('M', 'l', 'y', 'm'), true, 0x0D4D, IPOS_AFTER_MAIN, REPH_LOG_REPHA, BLWF_PRE_AND_POST },
};

/* ------------------------------------------------------------ features ---
 * The basic features each in a stage of their own (after the initial
 * reordering); the others together after the final one. `global`
 * features apply to every glyph; the others to the glyphs the shaper
 * masks. The order is the stage order. */
enum {
    F_NUKT, F_AKHN, F_RPHF, F_RKRF, F_PREF, F_BLWF, F_ABVF, F_HALF, F_PSTF, F_VATU, F_CJCT,
    F_INIT, F_PRES, F_ABVS, F_BLWS, F_PSTS, F_HALN,
    F_COUNT
};
#define F_BASIC_END F_INIT /* the basic features end here */
#define F_GLOBAL (1u << 0)
static const struct {
    uint32_t tag;
    uint8_t flags;
} features[F_COUNT] = {
    { 0x6e756b74u /* nukt */, F_GLOBAL },  { 0x616b686eu /* akhn */, F_GLOBAL },
    { 0x72706866u /* rphf */, 0 },         { 0x726b7266u /* rkrf */, F_GLOBAL },
    { 0x70726566u /* pref */, 0 },         { 0x626c7766u /* blwf */, 0 },
    { 0x61627666u /* abvf */, 0 },         { 0x68616c66u /* half */, 0 },
    { 0x70737466u /* pstf */, 0 },         { 0x76617475u /* vatu */, F_GLOBAL },
    { 0x636a6374u /* cjct */, F_GLOBAL },
    { 0x696e6974u /* init */, 0 },         { 0x70726573u /* pres */, F_GLOBAL },
    { 0x61627673u /* abvs */, F_GLOBAL },  { 0x626c7773u /* blws */, F_GLOBAL },
    { 0x70737473u /* psts */, F_GLOBAL },  { 0x68616c6eu /* haln */, F_GLOBAL },
};

/* the mask bit of each feature that is not global (bit 0 is the
 * global one); a feature the font lacks keeps mask 0 and the shaper
 * skips what depends on it */
static uint32_t feature_bit(int f)
{
    return 1u << (f == F_RPHF ? 1 : f == F_PREF ? 2 : f == F_BLWF ? 3 : f == F_ABVF ? 4
                                 : f == F_HALF ? 5 : f == F_PSTF ? 6 : f == F_INIT ? 7 : 8);
}

/* ------------------------------------------------------------ the plan --- */

typedef struct {
    const indic_config *cfg;
    uint32_t script;
    bool old_spec;
    bool zero_context; /* the new specification: a would-substitute
                        * match counts only without context */
    uint16_t virama_glyph;
    uint32_t mask[F_COUNT]; /* the mask each feature's lookups run under */
    /* the lookups the reordering decisions ask about */
    uint16_t rphf[OTL_MAX_LOOKUPS], pref[OTL_MAX_LOOKUPS], blwf[OTL_MAX_LOOKUPS];
    uint16_t pstf[OTL_MAX_LOOKUPS], vatu[OTL_MAX_LOOKUPS];
    int n_rphf, n_pref, n_blwf, n_pstf, n_vatu;
    layout *l;
    uint32_t chosen; /* the font's script tag the lookups come from */
    uint32_t lang;
} indic_plan;

/* would any lookup of `n` substitute the glyph sequence? */
static bool would_substitute(layout *l, const uint16_t *lookups, int n, const uint16_t *glyphs,
                             int count, bool zero_context)
{
    for (int i = 0; i < n; i++)
        if (otl_would_substitute(l, lookups[i], glyphs, count, zero_context))
            return true;
    return false;
}

/* the position a consonant takes before the font's forms: BELOW_C when
 * blwf or vatu substitutes it with the virama (in either order, as the
 * fonts written for the old and the new specification list them),
 * POST_C for pstf or pref, else the base */
static uint8_t consonant_position(const indic_plan *p, uint16_t consonant)
{
    uint16_t glyphs[3] = { p->virama_glyph, consonant, p->virama_glyph };
    if (would_substitute(p->l, p->blwf, p->n_blwf, glyphs, 2, p->zero_context) ||
        would_substitute(p->l, p->blwf, p->n_blwf, glyphs + 1, 2, p->zero_context) ||
        would_substitute(p->l, p->vatu, p->n_vatu, glyphs, 2, p->zero_context) ||
        would_substitute(p->l, p->vatu, p->n_vatu, glyphs + 1, 2, p->zero_context))
        return IPOS_BELOW_C;
    if (would_substitute(p->l, p->pstf, p->n_pstf, glyphs, 2, p->zero_context) ||
        would_substitute(p->l, p->pstf, p->n_pstf, glyphs + 1, 2, p->zero_context))
        return IPOS_POST_C;
    if (would_substitute(p->l, p->pref, p->n_pref, glyphs, 2, p->zero_context) ||
        would_substitute(p->l, p->pref, p->n_pref, glyphs + 1, 2, p->zero_context))
        return IPOS_POST_C;
    return IPOS_BASE_C;
}

/* ---------------------------------------------------------- the glyphs ---
 * A glyph's category after it ligated is not trusted (the shaper
 * treats a ligature as a glyph of its own); the masks are the feature
 * bits of the glyph. */
static bool is_one_of(const buf *b, size_t i, uint64_t cats) /* bit per ICAT_* */
{
    if (b->flags[i] & OTL_LIGATED)
        return false;
    return (cats >> b->cat[i]) & 1;
}

#define CAT(c) (1ull << (c))
#define CONSONANT_CATS \
    (CAT(ICAT_C) | CAT(ICAT_CS) | CAT(ICAT_Ra) | CAT(ICAT_CM) | CAT(ICAT_V) | \
     CAT(ICAT_PLACEHOLDER) | CAT(ICAT_DOTTEDCIRCLE))
#define JOINER_CATS (CAT(ICAT_ZWJ) | CAT(ICAT_ZWNJ))

static bool is_consonant(const buf *b, size_t i)
{
    return is_one_of(b, i, CONSONANT_CATS);
}

static bool is_joiner(const buf *b, size_t i)
{
    return is_one_of(b, i, JOINER_CATS);
}

static bool is_halant(const buf *b, size_t i)
{
    return is_one_of(b, i, CAT(ICAT_H));
}

/* --------------------------------------------------------- syllables ---
 * The grammar of the specification (hb-ot-shaper-indic-machine.rl's
 * rules), as sets of end positions: for a non-terminal X and a start
 * p, ends(X, p) is the set of positions q where a match of X that
 * starts at p can end (bit q - base of the set). The matches are
 * memoized over a window of 64 positions from the syllable's start
 * (no syllable is longer in practice). */

enum {
    NT_c, NT_n, NT_reph, NT_cn, NT_symbol, NT_matra_group, NT_syllable_tail, NT_halant_group,
    NT_final_halant_group, NT_medial_group, NT_halant_or_matra, NT_complex_tail,
    NT_consonant_syllable, NT_vowel_syllable, NT_standalone_cluster, NT_symbol_cluster,
    NT_broken_cluster, NT_COUNT
};
#define W 64

typedef struct {
    const buf *b;
    size_t base, limit; /* the window [base, limit) */
    uint64_t memo[NT_COUNT][W];
    bool done[NT_COUNT][W];
} grammar;

enum {
    SYL_CONSONANT, SYL_VOWEL, SYL_STANDALONE, SYL_SYMBOL, SYL_BROKEN, SYL_NON_INDIC
};

static uint64_t ends(grammar *g, int nt, int k);

static uint8_t cat_at(const grammar *g, int k)
{
    size_t at = g->base + (size_t)k;
    if (k < 0 || at >= g->limit)
        return ICAT_X;
    return g->b->cat[at];
}

/* the category of the glyph at the relative position k is one of the
 * masked ones: the match ends after it */
static uint64_t atom(const grammar *g, int k, uint64_t cats)
{
    return (cats >> cat_at(g, k)) & 1 ? 1ull << (k + 1) : 0;
}

/* the ends of `nt` following each end in `set` (the ends are window
 * positions) */
static uint64_t then(grammar *g, uint64_t set, int nt)
{
    uint64_t out = 0;
    while (set) {
        int k = __builtin_ctzll(set);
        set &= set - 1;
        out |= ends(g, nt, k);
    }
    return out;
}

/* a category following each end in `set` */
static uint64_t then_atom(const grammar *g, uint64_t set, uint64_t cats)
{
    uint64_t out = 0;
    while (set) {
        int k = __builtin_ctzll(set);
        set &= set - 1;
        out |= atom(g, k, cats);
    }
    return out;
}

/* zero or more of `nt` from the empty match at k */
static uint64_t star(grammar *g, int k, int nt)
{
    uint64_t reach = 1ull << k;
    for (;;) {
        uint64_t more = then(g, reach, nt);
        if (more & ~reach)
            reach |= more;
        else
            return reach;
    }
}

static uint64_t star_atoms(const grammar *g, int k, uint64_t cats)
{
    uint64_t reach = 1ull << k;
    for (int j = k; j < W - 1; j++) {
        if ((cats >> cat_at(g, j)) & 1)
            reach |= 1ull << (j + 1);
        else
            break;
    }
    return reach;
}

/* z* (M | sm? MPst) N? H? */
static uint64_t matra_group(const grammar *g, int k)
{
    uint64_t z = star_atoms(g, k, JOINER_CATS);
    uint64_t core = then_atom(g, z, CAT(ICAT_M));
    uint64_t sm_opt = z | then_atom(g, z, CAT(ICAT_SM) | CAT(ICAT_SMPst));
    core |= then_atom(g, sm_opt, CAT(ICAT_MPst));
    uint64_t s = core | then_atom(g, core, CAT(ICAT_N));
    return s | then_atom(g, s, CAT(ICAT_H));
}

static uint64_t compute(grammar *g, int nt, int k)
{
    uint64_t one = 1ull << k;
    switch (nt) {
    case NT_c:
        return atom(g, k, CAT(ICAT_C) | CAT(ICAT_Ra));
    case NT_n: { /* (ZWNJ? RS)? (N N?)? */
        uint64_t zw = one | atom(g, k, CAT(ICAT_ZWNJ));
        uint64_t s = one | then_atom(g, zw, CAT(ICAT_RS));
        uint64_t n1 = then_atom(g, s, CAT(ICAT_N));
        return s | n1 | then_atom(g, n1, CAT(ICAT_N));
    }
    case NT_reph: /* Ra H | Repha */
        return atom(g, k, CAT(ICAT_Repha)) |
               then_atom(g, atom(g, k, CAT(ICAT_Ra)), CAT(ICAT_H));
    case NT_cn: { /* c ZWJ? n? */
        uint64_t c = ends(g, NT_c, k);
        uint64_t cz = c | then_atom(g, c, CAT(ICAT_ZWJ));
        return cz | then(g, cz, NT_n);
    }
    case NT_symbol: { /* Symbol N? */
        uint64_t s = atom(g, k, CAT(ICAT_Symbol));
        return s | then_atom(g, s, CAT(ICAT_N));
    }
    case NT_matra_group:
        return matra_group(g, k);
    case NT_syllable_tail: { /* (z? sm sm? ZWNJ?)? (A | VD)* */
        uint64_t z = one | atom(g, k, JOINER_CATS);
        uint64_t sm1 = then_atom(g, z, CAT(ICAT_SM) | CAT(ICAT_SMPst));
        uint64_t sm2 = sm1 | then_atom(g, sm1, CAT(ICAT_SM) | CAT(ICAT_SMPst));
        uint64_t s = one | sm2 | then_atom(g, sm2, CAT(ICAT_ZWNJ));
        uint64_t reach = s, grow = s;
        while (grow) {
            grow = then_atom(g, grow, CAT(ICAT_A) | CAT(ICAT_VD)) & ~reach;
            reach |= grow;
        }
        return reach;
    }
    case NT_halant_group: { /* z? H (ZWJ N?)? */
        uint64_t z = one | atom(g, k, JOINER_CATS);
        uint64_t h = then_atom(g, z, CAT(ICAT_H));
        uint64_t j = h | then_atom(g, h, CAT(ICAT_ZWJ));
        return j | then_atom(g, j, CAT(ICAT_N));
    }
    case NT_final_halant_group: /* halant_group | H ZWNJ */
        return ends(g, NT_halant_group, k) |
               then_atom(g, atom(g, k, CAT(ICAT_H)), CAT(ICAT_ZWNJ));
    case NT_medial_group: /* CM? */
        return one | atom(g, k, CAT(ICAT_CM));
    case NT_halant_or_matra: /* final_halant_group | matra_group* */
        return ends(g, NT_final_halant_group, k) | star(g, k, NT_matra_group);
    case NT_complex_tail: { /* (halant_group cn)* medial halant_or_matra syllable_tail */
        uint64_t reach = one, grow = one;
        while (grow) {
            grow = then(g, then(g, grow, NT_halant_group), NT_cn) & ~reach;
            reach |= grow;
        }
        uint64_t rest = then(g, then(g, then(g, reach, NT_medial_group), NT_halant_or_matra),
                            NT_syllable_tail);
        return rest;
    }
    case NT_consonant_syllable: /* (Repha | CS)? cn complex_syllable_tail */
        return then(g, then(g, one | atom(g, k, CAT(ICAT_Repha) | CAT(ICAT_CS)), NT_cn),
                    NT_complex_tail);
    case NT_vowel_syllable: { /* reph? V n? (ZWJ | complex_syllable_tail) */
        uint64_t r = one | ends(g, NT_reph, k);
        uint64_t v = then_atom(g, r, CAT(ICAT_V));
        uint64_t vn = v | then(g, v, NT_n);
        return then_atom(g, vn, CAT(ICAT_ZWJ)) | then(g, vn, NT_complex_tail);
    }
    case NT_standalone_cluster: { /* ((Repha | CS)? PLACEHOLDER | reph? DOTTEDCIRCLE) n? complex_syllable_tail */
        uint64_t opt = one | atom(g, k, CAT(ICAT_Repha) | CAT(ICAT_CS));
        uint64_t ph = then_atom(g, opt, CAT(ICAT_PLACEHOLDER));
        uint64_t r = one | ends(g, NT_reph, k);
        uint64_t dc = then_atom(g, r, CAT(ICAT_DOTTEDCIRCLE));
        uint64_t head = ph | dc;
        uint64_t hn = head | then(g, head, NT_n);
        return then(g, hn, NT_complex_tail);
    }
    case NT_symbol_cluster: /* symbol syllable_tail */
        return then(g, ends(g, NT_symbol, k), NT_syllable_tail);
    case NT_broken_cluster: { /* reph? n? complex_syllable_tail */
        uint64_t r = one | ends(g, NT_reph, k);
        uint64_t rn = r | then(g, r, NT_n);
        return then(g, rn, NT_complex_tail);
    }
    default:
        return 0;
    }
}

static uint64_t ends(grammar *g, int nt, int k)
{
    /* at the end of the buffer only the empty matches remain (the
     * categories beyond it read as X) */
    if (k < 0 || k >= W - 1)
        return 0;
    if (!g->done[nt][k]) {
        g->memo[nt][k] = compute(g, nt, k);
        g->done[nt][k] = true;
    }
    return g->memo[nt][k];
}

/* the type of the syllable at `start` and its end: the longest match
 * wins, ties go to the first of the syllable kinds in the grammar's
 * order; a glyph that matches nothing else is a non-Indic cluster */
static size_t syllable_at(const buf *b, size_t start, int *type)
{
    grammar g;
    memset(&g, 0, sizeof g);
    g.b = b;
    g.base = start;
    g.limit = b->n < start + W ? b->n : start + W;
    static const int kinds[] = { NT_consonant_syllable, NT_vowel_syllable, NT_standalone_cluster,
                                 NT_symbol_cluster };
    static const int types[] = { SYL_CONSONANT, SYL_VOWEL, SYL_STANDALONE, SYL_SYMBOL };
    size_t best = 0;
    *type = SYL_NON_INDIC;
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        uint64_t e = ends(&g, kinds[k], 0);
        if (e) {
            int last = 63 - __builtin_clzll(e);
            if ((size_t)last > best) {
                best = (size_t)last;
                *type = types[k];
            }
        }
    }
    if (getenv("FDK_SYL_TRACE")) fprintf(stderr, "syl at %zu: cps %04x cat %u pos %u best %zu type %d\n", start, b->cps ? b->cps[start] : 0, cat_at(&g, 0), b->pos[start], best, *type);
    uint64_t e = ends(&g, NT_broken_cluster, 0);
    if (e) {
        int last = 63 - __builtin_clzll(e);
        if ((size_t)last > best || ((size_t)last == best && *type == SYL_NON_INDIC)) {
            best = (size_t)last;
            *type = SYL_BROKEN;
        }
    }
    /* a syllable modifier on its own is not Indic */
    if (best <= 1 && cat_at(&g, 0) == ICAT_SMPst) {
        *type = SYL_NON_INDIC;
        return start + 1;
    }
    if (!best) {
        *type = SYL_NON_INDIC;
        return start + 1;
    }
    return start + best;
}

/* the syllables of the buffer: a serial per cluster (every glyph has
 * one, a non-Indic cluster is a syllable of its own) and the type of
 * each serial */
static void find_syllables(buf *b, uint8_t *types)
{
    size_t start = 0;
    int serial = 0;
    while (start < b->n) {
        int type;
        size_t end = syllable_at(b, start, &type);
        serial = serial == 0xffff ? 1 : serial + 1;
        types[serial] = (uint8_t)type;
        for (size_t i = start; i < end; i++)
            b->syl[i] = (uint16_t)serial;
        start = end;
    }
}

/* ------------------------------------------------- the dotted circles ---
 * A broken cluster (marks without a base) gets a dotted circle before
 * its marks (after the repha at its start), when the font has one. */
static bool insert_dotted_circles(buf *b, const fdk_sfnt *sf, const uint8_t *types)
{
    uint32_t gid = fdk__cmap_lookup(sf, 0x25CC);
    if (!gid || gid >= sf->num_glyphs)
        return false;
    bool any = false;
    for (size_t i = 0; i < b->n;) {
        uint16_t s = b->syl[i];
        if (types[s] != SYL_BROKEN) {
            i++;
            continue;
        }
        size_t end = i;
        while (end < b->n && b->syl[end] == s)
            end++;
        size_t at = i;
        while (at < end && b->cat[at] == ICAT_Repha)
            at++;
        if (!otl_buf_room(b, at, 1))
            return any;
        /* the opened slot keeps the properties of the glyph it now
         * precedes (its syllable, mask and cluster); it is the circle */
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
        any = true;
        i = end + 1;
    }
    return any;
}

/* ------------------------------------------------------------ reordering ---
 * The reorders move a glyph with every property it has: the glyph
 * itself, its classes and flags, its mask and its syllable. */

typedef struct {
    fdk_shaped_glyph g;
    int components;
    uint8_t cls, guess, ign, joining, form, done, flags, cat, pos;
    uint32_t lig, cp, mask;
    uint16_t syl;
} saved_glyph;

static void save_glyph(const buf *b, size_t i, saved_glyph *s)
{
    s->g = b->g[i];
    s->components = b->components[i];
    s->cls = b->cls[i];
    s->guess = b->guess[i];
    s->ign = b->ign[i];
    s->joining = b->joining[i];
    s->form = b->form[i];
    s->done = b->done[i];
    s->flags = b->flags[i];
    s->cat = b->cat[i];
    s->pos = b->pos[i];
    s->lig = b->lig ? b->lig[i] : 0;
    s->cp = b->cps ? b->cps[i] : 0;
    s->mask = b->mask[i];
    s->syl = b->syl[i];
}

static void restore_glyph(buf *b, size_t i, const saved_glyph *s)
{
    b->g[i] = s->g;
    b->components[i] = s->components;
    b->cls[i] = s->cls;
    b->guess[i] = s->guess;
    b->ign[i] = s->ign;
    b->joining[i] = s->joining;
    b->form[i] = s->form;
    b->done[i] = s->done;
    b->flags[i] = s->flags;
    b->cat[i] = s->cat;
    b->pos[i] = s->pos;
    if (b->lig)
        b->lig[i] = s->lig;
    if (b->cps)
        b->cps[i] = s->cp;
    b->mask[i] = s->mask;
    b->syl[i] = s->syl;
}

/* the glyph at `from` to `to`; the ones between shift one place towards
 * `from` */
static void move_glyph(buf *b, size_t from, size_t to)
{
    if (from == to)
        return;
    saved_glyph t;
    save_glyph(b, from, &t);
    if (from < to)
        for (size_t i = from; i < to; i++)
            otl_buf_copy(b, i, i + 1);
    else
        for (size_t i = from; i > to; i--)
            otl_buf_copy(b, i, i - 1);
    restore_glyph(b, to, &t);
}

static void swap_glyphs(buf *b, size_t i, size_t j)
{
    saved_glyph a, c;
    save_glyph(b, i, &a);
    save_glyph(b, j, &c);
    restore_glyph(b, i, &c);
    restore_glyph(b, j, &a);
}

static void reverse_range(buf *b, size_t start, size_t end)
{
    for (end--; start < end; start++, end--)
        swap_glyphs(b, start, end);
}

/* a stable sort by the visual position */
static void sort_by_position(buf *b, size_t start, size_t end)
{
    for (size_t i = start + 1; i < end; i++) {
        saved_glyph t;
        save_glyph(b, i, &t);
        size_t j = i;
        while (j > start && b->pos[j - 1] > t.pos) {
            otl_buf_copy(b, j, j - 1);
            j--;
        }
        restore_glyph(b, j, &t);
    }
}

static bool ligated_without_multiply(const buf *b, size_t i)
{
    return (b->flags[i] & (OTL_LIGATED | OTL_MULTIPLIED)) == OTL_LIGATED;
}

/* the initial reordering of a consonant, vowel, standalone or broken
 * syllable ([start, end)): the base consonant, the visual positions,
 * the sort and the masks of the basic features */
static void initial_reordering_syllable(const indic_plan *p, buf *b, size_t start, size_t end)
{
    uint32_t script = p->script;

    /* for compatibility with legacy usage in Kannada, Ra + halant + ZWJ
     * behaves like Ra + ZWJ + halant */
    if (script == TAG('K', 'n', 'd', 'a') && start + 3 <= end &&
        is_one_of(b, start, CAT(ICAT_Ra)) && is_one_of(b, start + 1, CAT(ICAT_H)) &&
        is_one_of(b, start + 2, CAT(ICAT_ZWJ))) {
        otl_buf_merge_clusters(b, start + 1, start + 3);
        swap_glyphs(b, start + 1, start + 2);
    }

    /* 1. the base consonant: from the end of the syllable backwards,
     * skipping the consonants with a below-base or a post-base form,
     * until the first one; a Ra + halant that becomes a reph is no
     * candidate when the syllable has another consonant */
    size_t base = end;
    bool has_reph = false;
    {
        size_t limit = start;
        if (p->mask[F_RPHF] && start + 3 <= end &&
            ((p->cfg->reph_mode == REPH_IMPLICIT && !is_joiner(b, start + 2)) ||
             (p->cfg->reph_mode == REPH_EXPLICIT && b->cat[start + 2] == ICAT_ZWJ))) {
            uint16_t glyphs[3] = { b->g[start].gid, b->g[start + 1].gid,
                                   p->cfg->reph_mode == REPH_EXPLICIT ? b->g[start + 2].gid : 0 };
            if (would_substitute(p->l, p->rphf, p->n_rphf, glyphs, 2, p->zero_context) ||
                (p->cfg->reph_mode == REPH_EXPLICIT &&
                 would_substitute(p->l, p->rphf, p->n_rphf, glyphs, 3, p->zero_context))) {
                limit += 2;
                while (limit < end && is_joiner(b, limit))
                    limit++;
                base = start;
                has_reph = true;
            }
        } else if (p->cfg->reph_mode == REPH_LOG_REPHA && b->cat[start] == ICAT_Repha) {
            limit += 1;
            while (limit < end && is_joiner(b, limit))
                limit++;
            base = start;
            has_reph = true;
        }

        size_t i = end;
        bool seen_below = false;
        do {
            i--;
            if (is_consonant(b, i)) {
                if (b->pos[i] != IPOS_BELOW_C && (b->pos[i] != IPOS_POST_C || seen_below)) {
                    base = i;
                    break;
                }
                if (b->pos[i] == IPOS_BELOW_C)
                    seen_below = true;
                base = i;
            } else {
                /* a ZWJ after a halant stops the search and asks for an
                 * explicit half form; before a halant it asks for a
                 * subjoined form and the search goes on (Bengali Ra,
                 * halant, Ya forms Ya-phalaa by subjoining Ya) */
                if (start < i && b->cat[i] == ICAT_ZWJ && b->cat[i - 1] == ICAT_H)
                    break;
            }
        } while (i > limit);

        /* no other consonant: no reph, the Ra is the base */
        if (has_reph && base == start && limit - base <= 2)
            has_reph = false;
    }

    /* 2. the positions: everything before the base is pre-base */
    for (size_t i = start; i < base; i++)
        b->pos[i] = b->pos[i] < IPOS_PRE_C ? b->pos[i] : IPOS_PRE_C;
    if (base < end)
        b->pos[base] = IPOS_BASE_C;
    if (has_reph)
        b->pos[start] = IPOS_RA_TO_BECOME_REPH;

    /* the old-style fonts: the first post-base halant moves after the
     * last consonant (Kannada keeps a halant that is there already) */
    if (p->old_spec) {
        bool disallow_double_halants = script == TAG('K', 'n', 'd', 'a');
        for (size_t i = base + 1; i < end; i++) {
            if (b->cat[i] != ICAT_H)
                continue;
            size_t j;
            for (j = end - 1; j > i; j--)
                if (is_consonant(b, j) || (disallow_double_halants && b->cat[j] == ICAT_H))
                    break;
            if (b->cat[j] != ICAT_H && j > i)
                move_glyph(b, i, j);
            break;
        }
    }

    /* the joiners, the nukta, the vedic signs, the consonant medial and
     * the halant take the position of the glyph before them; a halant
     * after a left matra takes the position before the matra (Uniscribe
     * does not move the halant with the matra); a vowel modifier before
     * a syllable modifier takes its position */
    {
        uint64_t follow = JOINER_CATS | CAT(ICAT_N) | CAT(ICAT_RS) | CAT(ICAT_CM) | CAT(ICAT_H);
        uint8_t last_pos = IPOS_START;
        for (size_t i = start; i < end; i++) {
            if (CAT(b->cat[i]) & follow) {
                b->pos[i] = last_pos;
                if (b->cat[i] == ICAT_H && b->pos[i] == IPOS_PRE_M) {
                    for (size_t j = i; j > start; j--) {
                        if (b->pos[j - 1] != IPOS_PRE_M) {
                            b->pos[i] = b->pos[j - 1];
                            break;
                        }
                    }
                }
            } else if (b->pos[i] != IPOS_SMVD) {
                if (b->cat[i] == ICAT_MPst && i > start && b->cat[i - 1] == ICAT_SM)
                    b->pos[i - 1] = b->pos[i];
                last_pos = b->pos[i];
            }
        }
    }

    /* a post-base consonant owns the glyphs between it and the last
     * consonant or matra before it */
    {
        size_t last = base;
        for (size_t i = base + 1; i < end; i++) {
            if (is_consonant(b, i)) {
                for (size_t j = last + 1; j < i; j++)
                    if (b->pos[j] < IPOS_SMVD)
                        b->pos[j] = b->pos[i];
                last = i;
            } else if (CAT(b->cat[i]) & (CAT(ICAT_M) | CAT(ICAT_MPst))) {
                last = i;
            }
        }
    }

    /* the sort; then the base again, and the left matras in visual
     * order (the first one comes last), each matra's marks after it */
    {
        /* the glyphs' positions before the sort travel with them (in
         * the done marks, which are clear between the stages) */
        bool tracked = end - start <= 256;
        for (size_t i = start; i < end; i++)
            b->done[i] = tracked ? (uint8_t)(i - start) : 0;
        sort_by_position(b, start, end);

        size_t first_left_matra = end, last_left_matra = end;
        base = end;
        for (size_t i = start; i < end; i++) {
            if (b->pos[i] == IPOS_BASE_C) {
                base = i;
                break;
            }
            if (b->pos[i] == IPOS_PRE_M) {
                if (first_left_matra == end)
                    first_left_matra = i;
                last_left_matra = i;
            }
        }
        if (first_left_matra < last_left_matra) {
            reverse_range(b, first_left_matra, last_left_matra + 1);
            size_t i = first_left_matra;
            for (size_t j = i; j <= last_left_matra; j++) {
                if (CAT(b->cat[j]) & (CAT(ICAT_M) | CAT(ICAT_MPst))) {
                    reverse_range(b, i, j + 1);
                    i = j + 1;
                }
            }
        }
        /* the clusters after the base merge: all of them for the
         * old-style fonts and the long syllables, else those the sort
         * permuted (the cycles of the permutation) */
        if (p->old_spec || !tracked) {
            otl_buf_merge_clusters(b, base, end);
        } else {
            for (size_t i = base; i < end; i++) {
                if (b->done[i] == 0xff)
                    continue;
                size_t min = i, max = i;
                size_t j = start + b->done[i];
                while (j != i) {
                    if (j < min)
                        min = j;
                    if (j > max)
                        max = j;
                    size_t next = start + b->done[j];
                    b->done[j] = 0xff;
                    j = next;
                }
                if (base > min)
                    min = base;
                otl_buf_merge_clusters(b, min, max + 1);
            }
        }
        memset(b->done + start, 0, end - start);
    }

    /* the masks of the basic features: the reph's, the pre-base glyphs'
     * (the half forms, and in the new specification the below-base
     * forms too), the post-base glyphs' */
    {
        for (size_t i = start; i < end && b->pos[i] == IPOS_RA_TO_BECOME_REPH; i++)
            b->mask[i] |= p->mask[F_RPHF];
        uint32_t mask = p->mask[F_HALF];
        if (!p->old_spec && p->cfg->blwf_mode == BLWF_PRE_AND_POST)
            mask |= p->mask[F_BLWF];
        for (size_t i = start; i < base; i++)
            b->mask[i] |= mask;
        mask = p->mask[F_BLWF] | p->mask[F_ABVF] | p->mask[F_PSTF];
        for (size_t i = base + 1; i < end; i++)
            b->mask[i] |= mask;
    }

    /* the old-style Devanagari eyelash Ra: blwf applies to a Ra +
     * halant before the base too (unless a ZWJ follows the halant and
     * asks for the eyelash itself) */
    if (p->old_spec && script == TAG('D', 'e', 'v', 'a')) {
        for (size_t i = start; i + 1 < base; i++) {
            if (b->cat[i] == ICAT_Ra && b->cat[i + 1] == ICAT_H &&
                (i + 2 == base || b->cat[i + 2] != ICAT_ZWJ)) {
                b->mask[i] |= p->mask[F_BLWF];
                b->mask[i + 1] |= p->mask[F_BLWF];
            }
        }
    }

    /* a halant + Ra after the base that the font substitutes in pref is
     * the pre-base-reordering Ra (the first such pair) */
    if (p->mask[F_PREF] && base + 2 < end) {
        for (size_t i = base + 1; i + 1 < end; i++) {
            uint16_t glyphs[2] = { b->g[i].gid, b->g[i + 1].gid };
            if (would_substitute(p->l, p->pref, p->n_pref, glyphs, 2, p->zero_context)) {
                b->mask[i] |= p->mask[F_PREF];
                b->mask[i + 1] |= p->mask[F_PREF];
                break;
            }
        }
    }

    /* a ZWJ or ZWNJ disables the conjuncts by its presence (the
     * lookups do not skip them); a ZWNJ takes the half form from the
     * consonant before it */
    for (size_t i = start + 1; i < end; i++) {
        if (!is_joiner(b, i))
            continue;
        bool non_joiner = b->cat[i] == ICAT_ZWNJ;
        size_t j = i;
        do {
            j--;
            if (non_joiner)
                b->mask[j] &= (uint8_t)~p->mask[F_HALF];
        } while (j > start && !is_consonant(b, j));
    }
}

/* the initial reordering of the buffer: the positions the font's forms
 * give its consonants, a dotted circle in the broken clusters, then
 * every syllable that has a base */
static void initial_reordering(const indic_plan *p, buf *b, const uint8_t *types, const fdk_sfnt *sf)
{
    if (p->virama_glyph) {
        for (size_t i = 0; i < b->n; i++)
            if (b->pos[i] == IPOS_BASE_C)
                b->pos[i] = consonant_position(p, b->g[i].gid);
    }
    insert_dotted_circles(b, sf, types);
    size_t start = 0;
    while (start < b->n) {
        uint16_t s = b->syl[start];
        size_t end = start + 1;
        while (end < b->n && b->syl[end] == s)
            end++;
        if (s && types[s] != SYL_SYMBOL && types[s] != SYL_NON_INDIC)
            initial_reordering_syllable(p, b, start, end);
        start = end;
    }
}

/* the final reordering of a syllable: the pre-base matras and the
 * pre-base-reordering Ra next to the base (after the last half form),
 * the reph to its place, and the init feature for a left matra at a
 * word start */
static void final_reordering_syllable(const indic_plan *p, buf *b, size_t start, size_t end)
{
    uint32_t script = p->script;

    /* a virama that ligated and multiplied again is a halant (a half
     * form that the font made from it) */
    if (p->virama_glyph) {
        for (size_t i = start; i < end; i++) {
            if (b->g[i].gid == p->virama_glyph && (b->flags[i] & OTL_LIGATED) &&
                (b->flags[i] & OTL_MULTIPLIED)) {
                b->cat[i] = ICAT_H;
                b->flags[i] &= (uint8_t)~(OTL_LIGATED | OTL_MULTIPLIED);
            }
        }
    }

    bool try_pref = p->mask[F_PREF] != 0;

    /* the base again: a pref candidate that did not form one makes the
     * consonant after it the base; Malayalam skips the unformed below
     * forms; a base that moved past the main consonant steps back */
    size_t base = start;
    while (base < end && b->pos[base] < IPOS_BASE_C)
        base++;
    if (base < end) {
        if (try_pref && base + 1 < end) {
            for (size_t i = base + 1; i < end; i++) {
                if (!(b->mask[i] & p->mask[F_PREF]))
                    continue;
                if (!(b->flags[i] & OTL_SUBSTITUTED && ligated_without_multiply(b, i))) {
                    base = i;
                    while (base < end && is_halant(b, base))
                        base++;
                    if (base < end)
                        b->pos[base] = IPOS_BASE_C;
                    try_pref = false;
                }
                break;
            }
        }
        if (base < end) {
            if (script == TAG('M', 'l', 'y', 'm')) {
                for (size_t i = base + 1; i < end; i++) {
                    while (i < end && is_joiner(b, i))
                        i++;
                    if (i == end || !is_halant(b, i))
                        break;
                    i++;
                    while (i < end && is_joiner(b, i))
                        i++;
                    if (i < end && is_consonant(b, i) && b->pos[i] == IPOS_BELOW_C) {
                        base = i;
                        b->pos[base] = IPOS_BASE_C;
                    }
                }
            }
            if (start < base && b->pos[base] > IPOS_BASE_C)
                base--;
        }
    }
    if (base == end && start < base && is_one_of(b, base - 1, CAT(ICAT_ZWJ)))
        base--;
    if (base < end)
        while (start < base && is_one_of(b, base, CAT(ICAT_N) | CAT(ICAT_H)))
            base--;

    /* the pre-base matras: right after the last standalone halant
     * before the base (a ZWJ after the halant keeps the search going),
     * or, when there is none, where they are; Malayalam and Tamil have
     * no half forms: their matras follow the chillus */
    if (start + 1 < end && start < base) {
        size_t new_pos = base == end ? base - 2 : base - 1;
        if (script != TAG('M', 'l', 'y', 'm') && script != TAG('T', 'a', 'm', 'l')) {
          search:
            while (new_pos > start &&
                   !is_one_of(b, new_pos, CAT(ICAT_M) | CAT(ICAT_MPst) | CAT(ICAT_H)))
                new_pos--;
            if (is_halant(b, new_pos) && b->pos[new_pos] != IPOS_PRE_M) {
                if (new_pos + 1 < end && b->cat[new_pos + 1] == ICAT_ZWJ && new_pos > start) {
                    new_pos--;
                    goto search;
                }
            } else {
                new_pos = start; /* no halant: no move */
            }
        }
        if (start < new_pos && b->pos[new_pos] != IPOS_PRE_M) {
            for (size_t i = new_pos; i > start; i--) {
                if (b->pos[i - 1] != IPOS_PRE_M)
                    continue;
                size_t old_pos = i - 1;
                if (old_pos < base && base <= new_pos)
                    base--;
                move_glyph(b, old_pos, new_pos);
                size_t merge_end = base + 1 < end ? base + 1 : end;
                otl_buf_merge_clusters(b, new_pos, merge_end);
                new_pos--;
            }
        } else {
            for (size_t i = start; i < base; i++) {
                if (b->pos[i] == IPOS_PRE_M) {
                    size_t merge_end = base + 1 < end ? base + 1 : end;
                    otl_buf_merge_clusters(b, i, merge_end);
                    break;
                }
            }
        }
    }

    /* the reph: after the first halant between the first post-reph
     * consonant and the main consonant (+ a joiner), else by the
     * script's position (after the main consonant; before the
     * post-base forms), else before the post-base matras and signs,
     * else at the end (before a trailing halant that follows a matra,
     * so it can interact with it). An encoded repha moves when it did
     * not ligate, a Ra + halant when it did. */
    if (start + 1 < end && b->pos[start] == IPOS_RA_TO_BECOME_REPH &&
        ((b->cat[start] == ICAT_Repha) != ligated_without_multiply(b, start))) {
        size_t new_reph_pos = 0;
        bool move = false;
        uint8_t reph_pos = p->cfg->reph_pos;
        if (reph_pos != IPOS_AFTER_POST) {
            new_reph_pos = start + 1;
            while (new_reph_pos < base && !is_halant(b, new_reph_pos))
                new_reph_pos++;
            if (new_reph_pos < base && is_halant(b, new_reph_pos)) {
                if (new_reph_pos + 1 < base && is_joiner(b, new_reph_pos + 1))
                    new_reph_pos++;
                move = true;
            }
            if (!move && reph_pos == IPOS_AFTER_MAIN) {
                new_reph_pos = base;
                while (new_reph_pos + 1 < end && b->pos[new_reph_pos + 1] <= IPOS_AFTER_MAIN)
                    new_reph_pos++;
                move = new_reph_pos < end;
            }
            if (!move && reph_pos == IPOS_AFTER_SUB) {
                new_reph_pos = base;
                while (new_reph_pos + 1 < end &&
                       !((1u << b->pos[new_reph_pos + 1]) &
                         ((1u << IPOS_POST_C) | (1u << IPOS_AFTER_POST) | (1u << IPOS_SMVD))))
                    new_reph_pos++;
                move = new_reph_pos < end;
            }
            if (!move) {
                new_reph_pos = start + 1;
                while (new_reph_pos < base && !is_halant(b, new_reph_pos))
                    new_reph_pos++;
                if (new_reph_pos < base && is_halant(b, new_reph_pos)) {
                    if (new_reph_pos + 1 < base && is_joiner(b, new_reph_pos + 1))
                        new_reph_pos++;
                    move = true;
                }
            }
        }
        if (!move) {
            new_reph_pos = end - 1;
            while (new_reph_pos > start && b->pos[new_reph_pos] == IPOS_SMVD)
                new_reph_pos--;
            if (is_halant(b, new_reph_pos)) {
                for (size_t i = base + 1; i < new_reph_pos; i++) {
                    if (CAT(b->cat[i]) & (CAT(ICAT_M) | CAT(ICAT_MPst)))
                        new_reph_pos--;
                }
            }
        }
        otl_buf_merge_clusters(b, start, new_reph_pos + 1);
        move_glyph(b, start, new_reph_pos);
        if (start < base && base <= new_reph_pos)
            base--;
    }

    /* the pre-base-reordering Ra that ligated: to where the pre-base
     * matras go (before the base, after the last half form) */
    if (try_pref && base + 1 < end) {
        for (size_t i = base + 1; i < end; i++) {
            if (!(b->mask[i] & p->mask[F_PREF]))
                continue;
            if (ligated_without_multiply(b, i)) {
                size_t new_pos = base;
                if (script != TAG('M', 'l', 'y', 'm') && script != TAG('T', 'a', 'm', 'l')) {
                    while (new_pos > start && !is_one_of(b, new_pos - 1,
                                                         CAT(ICAT_M) | CAT(ICAT_MPst) |
                                                             CAT(ICAT_H)))
                        new_pos--;
                }
                if (new_pos > start && is_halant(b, new_pos - 1)) {
                    if (new_pos < end && is_joiner(b, new_pos))
                        new_pos++;
                }
                size_t old_pos = i;
                otl_buf_merge_clusters(b, new_pos, old_pos + 1);
                move_glyph(b, old_pos, new_pos);
                if (new_pos <= base && base < old_pos)
                    base++;
            }
            break;
        }
    }

    /* init goes to a left matra at a word start: when the glyph before
     * is no letter, mark or format character, there is none */
    if (b->pos[start] == IPOS_PRE_M) {
        if (start == 0 || !(b->cps && fdk__is_word_char(b->cps[start - 1])))
            b->mask[start] |= p->mask[F_INIT];
    }
}

static void final_reordering(const indic_plan *p, buf *b)
{
    size_t start = 0;
    while (start < b->n) {
        uint16_t s = b->syl[start];
        size_t end = start + 1;
        while (end < b->n && b->syl[end] == s)
            end++;
        final_reordering_syllable(p, b, start, end);
        start = end;
    }
}

/* --------------------------------------------------------------- the plan --- */

/* a feature's mask and the lookups the reordering asks about; a
 * feature the font lacks (or the user switched off) has mask 0 and
 * whatever depends on it is skipped */
static void plan_feature(indic_plan *p, layout *l, int f, const uint32_t *tags,
                         const uint32_t *values, int n_tags)
{
    uint32_t value;
    uint16_t out[OTL_MAX_LOOKUPS];
    int k = 0;
    if (otl_user_value(tags, values, n_tags, features[f].tag, &value) && value == 0) {
        p->mask[f] = 0;
        return;
    }
    if (features[f].flags & F_GLOBAL) {
        p->mask[f] = 1; /* every glyph */
    } else {
        k = otl_feature_lookups(l, p->chosen, p->lang, features[f].tag, 1, out, OTL_MAX_LOOKUPS);
        p->mask[f] = k ? feature_bit(f) : 0;
    }
    uint16_t *dst = NULL;
    int *n = NULL;
    switch (f) {
    case F_RPHF: dst = p->rphf; n = &p->n_rphf; break;
    case F_PREF: dst = p->pref; n = &p->n_pref; break;
    case F_BLWF: dst = p->blwf; n = &p->n_blwf; break;
    case F_PSTF: dst = p->pstf; n = &p->n_pstf; break;
    case F_VATU: dst = p->vatu; n = &p->n_vatu; break;
    default: break;
    }
    if (dst && k) {
        memcpy(dst, out, (size_t)k * sizeof *dst);
        *n = k;
    }
}

/* the lookups of the features `want` for a stage: `mask` on the glyphs
 * they apply to, the joiners kept in the input sequences (unless
 * `auto_joiners`), the match within the syllable (unless the feature
 * says otherwise); a feature the user switched off is left out */
static int stage_of(const indic_plan *p, const uint32_t *want, int n_want, uint32_t mask,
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

/* ------------------------------------------------------------ the shaper --- */

/* the category and position of every glyph's character */
static void classify(buf *b)
{
    for (size_t i = 0; i < b->n; i++) {
        uint8_t cat, pos;
        fdk__indic_class(b->cps ? b->cps[i] : 0, &cat, &pos);
        b->cat[i] = cat;
        b->pos[i] = pos;
    }
}

size_t fdk__shaper_substitute_indic(buf *b, layout *l, const fdk_sfnt *sf, uint32_t script,
                                     uint32_t chosen, uint32_t lang, const uint32_t *tags,
                                     const uint32_t *values, int n_tags)
{
    indic_plan plan;
    memset(&plan, 0, sizeof plan);
    indic_plan *p = &plan;
    p->cfg = &configs[0];
    for (size_t k = 1; k < sizeof configs / sizeof configs[0]; k++) {
        if (configs[k].script == script) {
            p->cfg = &configs[k];
            break;
        }
    }
    p->script = script; /* the ISO code: the script-specific rules compare it */
    p->chosen = chosen;
    p->lang = lang;
    p->old_spec = p->cfg->old_spec && (chosen & 0xFFu) != '2';
    p->zero_context = !p->old_spec && script != TAG('M', 'l', 'y', 'm');
    p->l = l;
    p->virama_glyph = (uint16_t)fdk__cmap_lookup(sf, p->cfg->virama);
    if (p->virama_glyph >= sf->num_glyphs)
        p->virama_glyph = 0;

    uint8_t *types = malloc((b->n + 2) * sizeof *types);
    if (!types)
        return b->n;

    for (int f = 0; f < F_COUNT; f++)
        plan_feature(p, l, f, tags, values, n_tags);

    classify(b);
    find_syllables(b, types);

    ctx c;
    memset(&c, 0, sizeof c);
    c.l = l;
    c.b = b;
    stage_lookup lk[OTL_MAX_LOOKUPS];
    int n;

    /* 1. the localized forms and the glyph composition, within each
     * syllable (the joiners are passed over here) */
    {
        static const uint32_t common[] = { 0x6c6f636cu /* locl */, 0x63636d70u /* ccmp */ };
        n = stage_of(p, common, 2, 1, true, true, tags, values, n_tags, lk, OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
    }

    /* 2. the reordering before the basic features: the consonants'
     * positions by the font's forms, a dotted circle in the broken
     * clusters, the sort and the masks */
    initial_reordering(p, b, types, sf);

    /* 3. the basic features, each in a stage of its own, on the glyphs
     * the shaper masked, the joiners part of the sequences */
    for (int f = 0; f < F_BASIC_END; f++) {
        n = stage_of(p, &features[f].tag, 1, p->mask[f], false, true, tags, values, n_tags, lk,
                     OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
    }

    /* 4. the final reordering */
    final_reordering(p, b);

    /* 5. the other features together: init on the left matras at word
     * starts, the rest on every glyph; then the common and horizontal
     * features (the joiners passed over, the whole buffer), and the
     * user's features (value as the alternate a type 3 lookup takes) */
    {
        stage_lookup all[2 * OTL_MAX_LOOKUPS];
        int na = 0;
        n = stage_of(p, &features[F_INIT].tag, 1, p->mask[F_INIT], false, true, tags, values,
                     n_tags, all + na, OTL_MAX_LOOKUPS);
        na += n;
        for (int f = F_PRES; f <= F_HALN; f++) {
            n = stage_of(p, &features[f].tag, 1, 1, false, true, tags, values, n_tags, all + na,
                         (int)(sizeof all / sizeof all[0]) - na);
            na += n;
        }
        otl_sort_stage(all, na);
        otl_apply_stage(&c, all, na);

        static const uint32_t common[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */,
                                           0x726c6967u /* rlig */, 0x63616c74u /* calt */,
                                           0x636c6967u /* clig */, 0x72636c74u /* rclt */, 0x6c696761u /* liga */ };
        n = stage_of(p, common, 7, 1, true, false, tags, values, n_tags, all,
                     OTL_MAX_LOOKUPS);
        for (int u = 0; u < n_tags && n < (int)(sizeof all / sizeof all[0]); u++) {
            if (!values || !values[u])
                continue;
            /* a feature of the plan runs in its own stage already */
            bool listed = false;
            for (int f = 0; f < F_COUNT && !listed; f++)
                listed = features[f].tag == tags[u];
            for (int w = 0; w < 7 && !listed; w++)
                listed = common[w] == tags[u];
            if (listed)
                continue;
            uint32_t want = tags[u];
            uint16_t lookups[OTL_MAX_LOOKUPS];
            int k = otl_feature_lookups(l, chosen, lang, want, values[u], lookups, OTL_MAX_LOOKUPS);
            for (int q = 0; q < k && n < (int)(sizeof all / sizeof all[0]); q++) {
                all[n].index = lookups[q];
                all[n].mask = 1;
                all[n].alternate = values[u];
                all[n].auto_zwnj = all[n].auto_zwj = true;
                all[n].per_syllable = false;
                all[n].form = FORM_NONE;
                n++;
            }
        }
        otl_sort_stage(all, n);
        otl_apply_stage(&c, all, n);
    }

    free(types);
    return b->n;
}

/* ------------------------------------------------------------ the hooks --- */

/* the scripts the Indic shaper shapes (the OpenType specifications
 * describe them one by one) */
bool fdk__shaper_indic(uint32_t script)
{
    for (size_t k = 1; k < sizeof configs / sizeof configs[0]; k++)
        if (configs[k].script == script)
            return true;
    return false;
}


/* --------------------------------------------------- the vowel constraints ---
 * The sequences the Indic and USE specifications call invalid (a
 * vowel letter or a sign that would read as another vowel, or a
 * split matra with a part missing): a dotted circle goes before the
 * last character of the sequence. 0 when the characters form none. */
int fdk__indic_constraint(uint32_t script, uint32_t a, uint32_t b, uint32_t c)
{
    static const struct {
        uint32_t script, a, b;
    } pairs[] = {
        { TAG('D', 'e', 'v', 'a'), 0x0905, 0x093A }, { TAG('D', 'e', 'v', 'a'), 0x0905, 0x093B },
        { TAG('D', 'e', 'v', 'a'), 0x0905, 0x093E }, { TAG('D', 'e', 'v', 'a'), 0x0905, 0x0945 },
        { TAG('D', 'e', 'v', 'a'), 0x0905, 0x0946 }, { TAG('D', 'e', 'v', 'a'), 0x0905, 0x0949 },
        { TAG('D', 'e', 'v', 'a'), 0x0905, 0x094A }, { TAG('D', 'e', 'v', 'a'), 0x0905, 0x094B },
        { TAG('D', 'e', 'v', 'a'), 0x0905, 0x094C }, { TAG('D', 'e', 'v', 'a'), 0x0905, 0x094F },
        { TAG('D', 'e', 'v', 'a'), 0x0905, 0x0956 }, { TAG('D', 'e', 'v', 'a'), 0x0905, 0x0957 },
        { TAG('D', 'e', 'v', 'a'), 0x0906, 0x093A }, { TAG('D', 'e', 'v', 'a'), 0x0906, 0x0945 },
        { TAG('D', 'e', 'v', 'a'), 0x0906, 0x0946 }, { TAG('D', 'e', 'v', 'a'), 0x0906, 0x0947 },
        { TAG('D', 'e', 'v', 'a'), 0x0906, 0x0948 }, { TAG('D', 'e', 'v', 'a'), 0x0909, 0x0941 },
        { TAG('D', 'e', 'v', 'a'), 0x090F, 0x0945 }, { TAG('D', 'e', 'v', 'a'), 0x090F, 0x0946 },
        { TAG('D', 'e', 'v', 'a'), 0x090F, 0x0947 },
        { TAG('B', 'e', 'n', 'g'), 0x0985, 0x09BE }, { TAG('B', 'e', 'n', 'g'), 0x098B, 0x09C3 },
        { TAG('B', 'e', 'n', 'g'), 0x098C, 0x09E2 },
        { TAG('G', 'u', 'r', 'u'), 0x0A05, 0x0A3E }, { TAG('G', 'u', 'r', 'u'), 0x0A05, 0x0A48 },
        { TAG('G', 'u', 'r', 'u'), 0x0A05, 0x0A4C }, { TAG('G', 'u', 'r', 'u'), 0x0A72, 0x0A3F },
        { TAG('G', 'u', 'r', 'u'), 0x0A72, 0x0A40 }, { TAG('G', 'u', 'r', 'u'), 0x0A72, 0x0A47 },
        { TAG('G', 'u', 'r', 'u'), 0x0A73, 0x0A41 }, { TAG('G', 'u', 'r', 'u'), 0x0A73, 0x0A42 },
        { TAG('G', 'u', 'r', 'u'), 0x0A73, 0x0A4B },
        { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0ABE }, { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0AC5 },
        { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0AC7 }, { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0AC8 },
        { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0AC9 }, { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0ACB },
        { TAG('G', 'u', 'j', 'r'), 0x0A85, 0x0ACC }, { TAG('G', 'u', 'j', 'r'), 0x0AC5, 0x0ABE },
        { TAG('O', 'r', 'y', 'a'), 0x0B05, 0x0B3E }, { TAG('O', 'r', 'y', 'a'), 0x0B0F, 0x0B57 },
        { TAG('O', 'r', 'y', 'a'), 0x0B13, 0x0B57 },
        { TAG('T', 'a', 'm', 'l'), 0x0B85, 0x0BC2 },
        { TAG('T', 'e', 'l', 'u'), 0x0C12, 0x0C4C }, { TAG('T', 'e', 'l', 'u'), 0x0C12, 0x0C55 },
        { TAG('T', 'e', 'l', 'u'), 0x0C3F, 0x0C55 }, { TAG('T', 'e', 'l', 'u'), 0x0C46, 0x0C55 },
        { TAG('T', 'e', 'l', 'u'), 0x0C4A, 0x0C55 },
        { TAG('K', 'n', 'd', 'a'), 0x0C89, 0x0CBE }, { TAG('K', 'n', 'd', 'a'), 0x0C8B, 0x0CBE },
        { TAG('K', 'n', 'd', 'a'), 0x0C92, 0x0CCC },
        { TAG('M', 'l', 'y', 'm'), 0x0D07, 0x0D57 }, { TAG('M', 'l', 'y', 'm'), 0x0D09, 0x0D57 },
        { TAG('M', 'l', 'y', 'm'), 0x0D0E, 0x0D46 }, { TAG('M', 'l', 'y', 'm'), 0x0D12, 0x0D3E },
        { TAG('M', 'l', 'y', 'm'), 0x0D12, 0x0D57 },
        { TAG('S', 'i', 'n', 'h'), 0x0D85, 0x0DCF }, { TAG('S', 'i', 'n', 'h'), 0x0D85, 0x0DD0 },
        { TAG('S', 'i', 'n', 'h'), 0x0D85, 0x0DD1 }, { TAG('S', 'i', 'n', 'h'), 0x0D8B, 0x0DDF },
        { TAG('S', 'i', 'n', 'h'), 0x0D8F, 0x0DDF }, { TAG('S', 'i', 'n', 'h'), 0x0D94, 0x0DDF },
        { TAG('S', 'i', 'n', 'h'), 0x0D8D, 0x0DD8 }, { TAG('S', 'i', 'n', 'h'), 0x0D91, 0x0DCA },
        { TAG('S', 'i', 'n', 'h'), 0x0D91, 0x0DD9 }, { TAG('S', 'i', 'n', 'h'), 0x0D91, 0x0DDA },
        { TAG('S', 'i', 'n', 'h'), 0x0D91, 0x0DDC }, { TAG('S', 'i', 'n', 'h'), 0x0D91, 0x0DDD },
        { TAG('S', 'i', 'n', 'h'), 0x0D91, 0x0DDE },
        /* the scripts of the Universal Shaping Engine */
        { TAG('B', 'r', 'a', 'h'), 0x11005, 0x11038 }, { TAG('B', 'r', 'a', 'h'), 0x1100B, 0x1103E },
        { TAG('B', 'r', 'a', 'h'), 0x1100F, 0x11042 },
        { TAG('K', 'h', 'o', 'j'), 0x11200, 0x1122C }, { TAG('K', 'h', 'o', 'j'), 0x11200, 0x11231 },
        { TAG('K', 'h', 'o', 'j'), 0x11200, 0x11233 }, { TAG('K', 'h', 'o', 'j'), 0x11206, 0x1122C },
        { TAG('K', 'h', 'o', 'j'), 0x1122C, 0x11230 }, { TAG('K', 'h', 'o', 'j'), 0x1122C, 0x11231 },
        { TAG('K', 'h', 'o', 'j'), 0x11240, 0x1122E },
        { TAG('S', 'i', 'n', 'd'), 0x112B0, 0x112E0 }, { TAG('S', 'i', 'n', 'd'), 0x112B0, 0x112E5 },
        { TAG('S', 'i', 'n', 'd'), 0x112B0, 0x112E6 }, { TAG('S', 'i', 'n', 'd'), 0x112B0, 0x112E7 },
        { TAG('S', 'i', 'n', 'd'), 0x112B0, 0x112E8 },
        { TAG('T', 'i', 'r', 'h'), 0x11481, 0x114B0 }, { TAG('T', 'i', 'r', 'h'), 0x1148B, 0x114BA },
        { TAG('T', 'i', 'r', 'h'), 0x1148D, 0x114BA }, { TAG('T', 'i', 'r', 'h'), 0x114AA, 0x114B5 },
        { TAG('T', 'i', 'r', 'h'), 0x114AA, 0x114B6 },
        { TAG('M', 'o', 'd', 'i'), 0x11600, 0x11639 }, { TAG('M', 'o', 'd', 'i'), 0x11600, 0x1163A },
        { TAG('M', 'o', 'd', 'i'), 0x11601, 0x11639 }, { TAG('M', 'o', 'd', 'i'), 0x11601, 0x1163A },
        { TAG('T', 'a', 'k', 'r'), 0x11680, 0x116AD }, { TAG('T', 'a', 'k', 'r'), 0x11680, 0x116B4 },
        { TAG('T', 'a', 'k', 'r'), 0x11680, 0x116B5 }, { TAG('T', 'a', 'k', 'r'), 0x11686, 0x116B2 },
    };
    if (script == TAG('D', 'e', 'v', 'a') && a == 0x0930 && b == 0x094D && c == 0x0907)
        return 3;
    for (size_t k = 0; k < sizeof pairs / sizeof pairs[0]; k++)
        if (pairs[k].script == script && pairs[k].a == a && pairs[k].b == b)
            return 2;
    return 0;
}
