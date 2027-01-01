/* shaper_use.c — the Universal Shaping Engine: the scripts the OpenType
 * specifications do not describe one by one (Tibetan, Sinhala,
 * Balinese, Cham, Grantha, Javanese, Kayah Li, the historical Brahmic
 * scripts, the Tifinagh and Mandaic ones, ...) shape by the USE rules
 * (https://learn.microsoft.com/en-us/typography/script-development/use):
 * every character has a category (a base, a consonant modifier, a
 * vowel sign by the side of the base it attaches to, a final, a
 * halant, a repha, ...); the buffer divides into clusters by a grammar
 * over the categories; the features apply in groups, the first ones
 * within each cluster (the default glyph preprocessing, rphf, pref,
 * the basic features); then the cluster is reordered — a repha moves
 * to the end of its cluster, the pre-base vowels and vowel modifiers
 * move back after the halant, or to the start — and the broken
 * clusters (marks without a base) get a dotted circle; the
 * topographical features (isol, init, medi, fina) join the clusters
 * and the other features (abvs, blws, haln, pres, psts) apply to the
 * whole buffer, as HarfBuzz does.
 */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"
#include "use_tables.h"

#include <stdlib.h>
#include <string.h>

#define TAG(a, b, c, d) FDK_OT_TAG(a, b, c, d)

/* does this script take the Universal Shaping Engine? (The list is
 * HarfBuzz's; the Indic, Khmer, Myanmar, Thai, Lao, Hangul and Hebrew
 * scripts have their own shapers.) */
bool fdk__shaper_use(uint32_t script)
{
    static const uint32_t scripts[] = {
        TAG('T', 'i', 'b', 't'), TAG('M', 'o', 'n', 'g'), TAG('S', 'i', 'n', 'h'),
        TAG('B', 'u', 'h', 'd'), TAG('H', 'a', 'n', 'o'), TAG('T', 'g', 'l', 'g'),
        TAG('T', 'a', 'g', 'b'), TAG('L', 'i', 'm', 'b'), TAG('T', 'a', 'l', 'e'),
        TAG('B', 'u', 'g', 'i'), TAG('K', 'h', 'a', 'r'), TAG('S', 'y', 'l', 'o'),
        TAG('T', 'f', 'n', 'g'), TAG('B', 'a', 'l', 'i'), TAG('N', 'k', 'o', 'o'),
        TAG('P', 'h', 'a', 'g'), TAG('C', 'h', 'a', 'm'), TAG('K', 'a', 'l', 'i'),
        TAG('L', 'e', 'p', 'c'), TAG('R', 'j', 'n', 'g'), TAG('S', 'a', 'u', 'r'),
        TAG('S', 'u', 'n', 'd'), TAG('E', 'g', 'y', 'p'), TAG('J', 'a', 'v', 'a'),
        TAG('K', 't', 'h', 'i'), TAG('M', 't', 'e', 'i'), TAG('L', 'a', 'n', 'a'),
        TAG('T', 'a', 'v', 't'), TAG('B', 'a', 't', 'k'), TAG('B', 'r', 'a', 'h'),
        TAG('M', 'a', 'n', 'd'), TAG('C', 'a', 'k', 'm'), TAG('P', 'l', 'r', 'd'),
        TAG('S', 'h', 'r', 'd'), TAG('T', 'a', 'k', 'r'), TAG('D', 'u', 'p', 'l'),
        TAG('G', 'r', 'a', 'n'), TAG('K', 'h', 'o', 'j'), TAG('S', 'i', 'n', 'd'),
        TAG('M', 'a', 'h', 'j'), TAG('M', 'a', 'n', 'i'), TAG('M', 'o', 'd', 'i'),
        TAG('P', 'a', 'u', 'c'), TAG('P', 'h', 'l', 'p'), TAG('S', 'i', 'd', 'd'),
        TAG('T', 'i', 'r', 'h'), TAG('A', 'h', 'o', 'm'), TAG('M', 'u', 'l', 't'),
        TAG('A', 'd', 'l', 'm'), TAG('B', 'h', 'k', 's'), TAG('M', 'a', 'r', 'c'),
        TAG('N', 'e', 'w', 'a'), TAG('N', 'a', 'g', 'm'), TAG('S', 'o', 'y', 'o'),
        TAG('Z', 'a', 'n', 'b'), TAG('D', 'o', 'g', 'r'), TAG('G', 'o', 'n', 'g'),
        TAG('R', 'o', 'h', 'g'), TAG('M', 'e', 'd', 'f'),
        TAG('S', 'o', 'g', 'o'), TAG('E', 'l', 'y', 'm'), TAG('N', 'a', 'n', 'd'),
        TAG('H', 'm', 'n', 'p'), TAG('W', 'c', 'h', 'o'), TAG('C', 'h', 'r', 's'),
        TAG('D', 'i', 'a', 'k'), TAG('K', 'i', 't', 's'), TAG('Y', 'e', 'z', 'i'),
        TAG('C', 'p', 'm', 'n'), TAG('O', 'u', 'g', 'r'), TAG('T', 'n', 's', 'a'),
        TAG('T', 'o', 't', 'o'), TAG('V', 'i', 't', 'h'), TAG('K', 'a', 'w', 'i'),
        TAG('G', 'a', 'r', 'a'), TAG('G', 'u', 'k', 'h'), TAG('K', 'r', 'a', 'i'),
        TAG('O', 'n', 'a', 'o'), TAG('S', 'u', 'n', 'u'), TAG('T', 'o', 'd', 'r'),
        TAG('T', 'u', 't', 'g'),
        TAG('G', 'o', 'n', 'm'), TAG('M', 'a', 'k', 'a'), TAG('S', 'o', 'g', 'd'),
    };
    for (size_t k = 0; k < sizeof scripts / sizeof scripts[0]; k++)
        if (scripts[k] == script)
            return true;
    return false;
}

/* ------------------------------------------------------------ features ---
 * The features by group, in the order the groups apply. */
enum {
    F_RPHF, F_PREF,
    F_RKRF, F_ABVF, F_BLWF, F_HALF, F_PSTF, F_VATU, F_CJCT,
    F_ISOL, F_INIT, F_MEDI, F_FINA,
    F_ABVS, F_BLWS, F_HALN, F_PRES, F_PSTS,
    F_COUNT
};
static const uint32_t feature_tag[F_COUNT] = {
    0x72706866u /* rphf */, 0x70726566u /* pref */,
    0x726b7266u /* rkrf */, 0x61627666u /* abvf */, 0x626c7766u /* blwf */,
    0x68616c66u /* half */, 0x70737466u /* pstf */, 0x76617475u /* vatu */,
    0x636a6374u /* cjct */,
    0x69736f6cu /* isol */, 0x696e6974u /* init */, 0x6d656469u /* medi */,
    0x66696e61u /* fina */,
    0x61627673u /* abvs */, 0x626c7773u /* blws */, 0x68616c6eu /* haln */,
    0x70726573u /* pres */, 0x70737473u /* psts */,
};

/* the mask bits of the features that have one: bit 0 is every
 * feature's; rphf has bit 1, the topographical features the next four */
#define MASK_GLOBAL 1u
#define MASK_RPHF (1u << 1)
#define MASK_TOPO(F) ((1u << 2) << ((F) - F_ISOL))
#define MASK_ALL_TOPO (MASK_TOPO(F_ISOL) | MASK_TOPO(F_INIT) | MASK_TOPO(F_MEDI) | MASK_TOPO(F_FINA))

typedef struct {
    layout *l;
    uint32_t chosen, lang;
    uint32_t rphf_mask;
    uint32_t topo[F_COUNT - F_ISOL]; /* 0 when the font lacks the feature */
} use_plan;

/* ------------------------------------------------------------ clusters ---
 * The cluster types of the grammar, in the order the scanner's rules
 * list them (the longest match wins, the first of equals). */
enum {
    CL_VIRAMA_TERMINATED, CL_SAKOT_TERMINATED, CL_STANDARD, CL_NUMBER_JOINER_TERMINATED,
    CL_NUMERAL, CL_SYMBOL, CL_HIEROGLYPH, CL_BROKEN, CL_NON_CLUSTER
};

/* the scanner reads the clusters over a view of the glyphs: the
 * default ignorables it passes over are left out of it (HarfBuzz's
 * machine filters them out and the syllable then spans them) */
static uint8_t cat(const uint8_t *cats, size_t i)
{
    return cats[i];
}

static bool is_h(uint8_t c)
{
    return c == UCAT_H || c == UCAT_HVM || c == UCAT_IS || c == UCAT_Sk;
}

/* the grammar's pieces: each returns how far it got from `i`, within
 * [i, end); the stars and the optionals take what they can */

static size_t m_consonant_modifiers(const uint8_t *cats, size_t i, size_t end)
{
    while (i < end && cat(cats, i) == UCAT_CMAbv)
        i++;
    while (i < end && cat(cats, i) == UCAT_CMBlw)
        i++;
    for (;;) {
        size_t j = i;
        if (j + 1 < end && is_h(cat(cats, j)) && cat(cats, j + 1) == UCAT_B)
            j += 2;
        else if (j < end && cat(cats, j) == UCAT_SUB)
            j++;
        else
            break;
        while (j < end && cat(cats, j) == UCAT_CMAbv)
            j++;
        while (j < end && cat(cats, j) == UCAT_CMBlw)
            j++;
        i = j;
    }
    return i;
}

static size_t m_medial(const uint8_t *cats, size_t i, size_t end)
{
    static const uint8_t order[] = { UCAT_MPre, UCAT_MAbv, UCAT_MBlw, UCAT_MPst };
    for (size_t k = 0; k < sizeof order / sizeof order[0]; k++)
        if (i < end && cat(cats, i) == order[k])
            i++;
    return i;
}

/* dependent_vowels = VPre* VAbv* VBlw* VPst* | H: the stars, or a
 * halant; both ends are kept for what follows (the longest wins) */
static void m_dependent_vowels(const uint8_t *cats, size_t i, size_t end, size_t pos[2], int *n)
{
    static const uint8_t order[] = { UCAT_VPre, UCAT_VAbv, UCAT_VBlw, UCAT_VPst };
    size_t j = i;
    for (int k = 0; k < 4; k++)
        while (j < end && cat(cats, j) == order[k])
            j++;
    pos[0] = j;
    *n = 1;
    if (i < end && cat(cats, i) == UCAT_H) {
        pos[1] = i + 1;
        *n = 2;
    }
}

static size_t m_vowel_modifiers(const uint8_t *cats, size_t i, size_t end)
{
    if (i < end && cat(cats, i) == UCAT_HVM)
        i++;
    static const uint8_t order[] = { UCAT_VMPre, UCAT_VMAbv, UCAT_VMBlw, UCAT_VMPst };
    for (size_t k = 0; k < sizeof order / sizeof order[0]; k++)
        while (i < end && cat(cats, i) == order[k])
            i++;
    return i;
}

static size_t m_sakot_bases(const uint8_t *cats, size_t i, size_t end)
{
    while (i + 1 < end && cat(cats, i) == UCAT_Sk && cat(cats, i + 1) == UCAT_B)
        i += 2;
    return i;
}

static size_t m_final_consonants(const uint8_t *cats, size_t i, size_t end)
{
    static const uint8_t order[] = { UCAT_FAbv, UCAT_FBlw, UCAT_FPst };
    for (size_t k = 0; k < sizeof order / sizeof order[0]; k++)
        while (i < end && cat(cats, i) == order[k])
            i++;
    return i;
}

/* final_modifiers = FMAbv* FMBlw* | FMPst?: the longer of the two */
static size_t m_final_modifiers(const uint8_t *cats, size_t i, size_t end)
{
    size_t j = i, best = i;
    while (j < end && cat(cats, j) == UCAT_FMAbv)
        j++;
    while (j < end && cat(cats, j) == UCAT_FMBlw)
        j++;
    best = j;
    if (i < end && cat(cats, i) == UCAT_FMPst && i + 1 > best)
        best = i + 1;
    return best;
}

/* complex_syllable_middle = consonant_modifiers medial_consonants
 * dependent_vowels vowel_modifiers (Sk B)* — from each of the
 * dependent-vowel alternatives; the longest */
static size_t m_middle(const uint8_t *cats, size_t i, size_t end)
{
    size_t best = 0;
    i = m_consonant_modifiers(cats, i, end);
    i = m_medial(cats, i, end);
    size_t pos[2];
    int n;
    m_dependent_vowels(cats, i, end, pos, &n);
    for (int k = 0; k < n; k++) {
        size_t j = m_vowel_modifiers(cats, pos[k], end);
        j = m_sakot_bases(cats, j, end);
        if (j > best)
            best = j;
    }
    return best;
}

/* complex_syllable_tail = middle final_consonants final_modifiers */
static size_t m_complex_tail(const uint8_t *cats, size_t i, size_t end)
{
    size_t j = m_middle(cats, i, end);
    j = m_final_consonants(cats, j, end);
    return m_final_modifiers(cats, j, end);
}

/* symbol_cluster_tail = SMAbv+ SMBlw* | SMBlw+ */
static size_t m_symbol_tail(const uint8_t *cats, size_t i, size_t end)
{
    size_t j = i;
    while (j < end && cat(cats, j) == UCAT_SMAbv)
        j++;
    while (j < end && cat(cats, j) == UCAT_SMBlw)
        j++;
    return j;
}

static size_t m_virama_tail(const uint8_t *cats, size_t i, size_t end)
{
    i = m_consonant_modifiers(cats, i, end);
    if (i < end && (cat(cats, i) == UCAT_IS || cat(cats, i) == UCAT_RK))
        i++;
    else
        return 0;
    return i;
}

/* tail = complex_syllable_tail | sakot_terminated_cluster_tail |
 * symbol_cluster_tail | virama_terminated_cluster_tail (the longest;
 * these never have to be told apart, all that follows is optional) */
static size_t m_tail(const uint8_t *cats, size_t i, size_t end)
{
    size_t best = m_complex_tail(cats, i, end);
    size_t j = m_middle(cats, i, end);
    if (j < end && cat(cats, j) == UCAT_Sk && j + 1 > best)
        best = j + 1;
    j = m_symbol_tail(cats, i, end);
    if (j > best)
        best = j;
    j = m_virama_tail(cats, i, end);
    if (j > best)
        best = j;
    return best;
}

/* complex_syllable_start = (R | CS)? (B | GB) */
static size_t m_start(const uint8_t *cats, size_t i, size_t end)
{
    size_t j = i;
    if (j < end && (cat(cats, j) == UCAT_R || cat(cats, j) == UCAT_CS))
        j++;
    if (j < end && (cat(cats, j) == UCAT_B || cat(cats, j) == UCAT_GB))
        return j + 1;
    return 0;
}

/* the end of a cluster that starts at `i` (0: none) of each type,
 * before the optional ZWNJ */
static size_t cluster_end(const uint8_t *cats, size_t i, size_t end, int type)
{
    size_t j;
    switch (type) {
    case CL_VIRAMA_TERMINATED:
        j = m_start(cats, i, end);
        return j ? m_virama_tail(cats, j, end) : 0;
    case CL_SAKOT_TERMINATED:
        j = m_start(cats, i, end);
        if (!j)
            return 0;
        j = m_middle(cats, j, end);
        return j < end && cat(cats, j) == UCAT_Sk ? j + 1 : 0;
    case CL_STANDARD:
        j = m_start(cats, i, end);
        return j ? m_complex_tail(cats, j, end) : 0;
    case CL_NUMBER_JOINER_TERMINATED:
        if (i >= end || cat(cats, i) != UCAT_N)
            return 0;
        j = i + 1;
        while (j + 1 < end && cat(cats, j) == UCAT_HN && cat(cats, j + 1) == UCAT_N)
            j += 2;
        return j < end && cat(cats, j) == UCAT_HN ? j + 1 : 0;
    case CL_NUMERAL:
        if (i + 1 >= end || cat(cats, i) != UCAT_N)
            return 0;
        j = i + 1;
        while (j + 1 < end && cat(cats, j) == UCAT_HN && cat(cats, j + 1) == UCAT_N)
            j += 2;
        return j > i + 1 ? j : 0;
    case CL_SYMBOL:
        if (i >= end || (cat(cats, i) != UCAT_O && cat(cats, i) != UCAT_GB && cat(cats, i) != UCAT_SB))
            return 0;
        return m_tail(cats, i + 1, end);
    case CL_HIEROGLYPH:
        /* SB* G HR? HM? SE* (J SB* (G HR? HM? SE*)?)* */
        j = i;
        while (j < end && cat(cats, j) == UCAT_SB)
            j++;
        if (j >= end || cat(cats, j) != UCAT_G)
            return 0;
        j++;
        for (;;) {
            if (j < end && cat(cats, j) == UCAT_HR)
                j++;
            if (j < end && cat(cats, j) == UCAT_HM)
                j++;
            while (j < end && cat(cats, j) == UCAT_SE)
                j++;
            if (j >= end || cat(cats, j) != UCAT_J)
                break;
            j++;
            while (j < end && cat(cats, j) == UCAT_SB)
                j++;
            if (j >= end || cat(cats, j) != UCAT_G)
                continue;
            j++;
        }
        return j;
    case CL_BROKEN: {
        j = i;
        if (j < end && cat(cats, j) == UCAT_R)
            j++;
        size_t best = m_tail(cats, j, end);
        size_t k = j;
        while (k + 1 < end && cat(cats, k) == UCAT_HN && cat(cats, k + 1) == UCAT_N)
            k += 2;
        if (k < end && cat(cats, k) == UCAT_HN && k + 1 > best)
            best = k + 1;
        k = j;
        while (k + 1 < end && cat(cats, k) == UCAT_HN && cat(cats, k + 1) == UCAT_N)
            k += 2;
        if (k > j && k > best)
            best = k;
        if (best == i && j == i)
            return 0; /* nothing at all */
        return best > j ? best : j;
    }
    default:
        return 0;
    }
}

/* a rule of the scanner by its type at `i`: the end of what it matches
 * with its optional ZWNJ (0: it does not match) */
static size_t rule_end(const uint8_t *cats, size_t i, size_t end, int type)
{
    size_t e = cluster_end(cats, i, end, type);
    if (e && e < end && cat(cats, e) == UCAT_ZWNJ)
        e++;
    return e;
}

/* find_syllables_use: the clusters by the longest rule that matches at
 * each glyph of the view; every glyph of the buffer from the first of
 * a cluster to the one before the next belongs to the cluster (the
 * default ignorables in between too); the type of each serial goes
 * into `types` */
static void find_clusters(buf *b, uint8_t *types, size_t *view, uint8_t *cats)
{
    /* the view: every glyph but the default ignorables the categories
     * share the CGJ class with, and a ZWNJ that a mark follows */
    size_t n = 0;
    for (size_t i = 0; i < b->n; i++) {
        if (cat(b->cat, i) == UCAT_CGJ)
            continue;
        if (cat(b->cat, i) == UCAT_ZWNJ) {
            size_t j = i + 1;
            while (j < b->n && cat(b->cat, j) == UCAT_CGJ)
                j++;
            if (j < b->n && fdk__mark_category(b->cps ? b->cps[j] : 0))
                continue;
        }
        view[n] = i;
        cats[n] = b->cat[i];
        n++;
    }
    size_t start = 0;
    int serial = 0;
    while (start < n) {
        /* the longest rule wins; of equals, the first listed: any
         * other character (the last rule) is no cluster */
        int type = CL_NON_CLUSTER;
        size_t end = 0;
        for (int t = CL_VIRAMA_TERMINATED; t <= CL_BROKEN; t++) {
            size_t e = rule_end(cats, start, n, t);
            if (e > end) {
                end = e;
                type = t;
            }
        }
        if (!end)
            end = start + 1;
        serial = serial == 0xffff ? 1 : serial + 1;
        types[serial] = (uint8_t)type;
        /* the glyphs of the buffer from the cluster's first to the
         * one before the next (the default ignorables between too) */
        size_t from = view[start], to = end < n ? view[end] : b->n;
        for (size_t i = from; i < to; i++)
            b->syl[i] = (uint16_t)serial;
        start = end;
    }
}

/* --------------------------------------------------------------- masks --- */

/* rphf applies to the first three glyphs of a cluster, to the first
 * one only when a repha starts it */
static void setup_rphf_mask(buf *b, const uint8_t *types)
{
    size_t start = 0;
    while (start < b->n) {
        size_t end = start + 1;
        while (end < b->n && b->syl[end] == b->syl[start])
            end++;
        size_t limit = b->cat[start] == UCAT_R ? 1 : end - start < 3 ? end - start : 3;
        for (size_t i = start; i < start + limit; i++)
            b->mask[i] |= MASK_RPHF;
        (void)types;
        start = end;
    }
}

/* the topographical features: a cluster joins the one before it when
 * that one is in the final or the isolated form; it then takes the
 * final form itself (or the isolated one when nothing joins) and the
 * one before it the medial (or initial) form */
static void setup_topographical_masks(buf *b, const uint8_t *types, const uint32_t *topo, bool joining)
{
    uint32_t all = 0;
    for (int k = 0; k < 4; k++)
        all |= topo[k];
    if (!all)
        return;
    uint32_t other = ~all;
    /* the scripts that join as the Arabic ones do: each glyph takes the
     * feature of the form the joining algorithm gave it (the Syriac
     * forms of the second and third kind have no feature here) */
    if (joining) {
        for (size_t i = 0; i < b->n; i++) {
            uint32_t mask = 0;
            switch (b->form[i]) {
            case FORM_ISOL: mask = topo[F_ISOL - F_ISOL]; break;
            case FORM_FINA: mask = topo[F_FINA - F_ISOL]; break;
            case FORM_MEDI: mask = topo[F_MEDI - F_ISOL]; break;
            case FORM_INIT: mask = topo[F_INIT - F_ISOL]; break;
            default: break;
            }
            b->mask[i] = (b->mask[i] & other) | mask;
        }
        return;
    }
    size_t last_start = 0;
    int last_form = -1;
    size_t start = 0;
    while (start < b->n) {
        size_t end = start + 1;
        while (end < b->n && b->syl[end] == b->syl[start])
            end++;
        int type = types[b->syl[start]];
        if (type == CL_HIEROGLYPH || type == CL_NON_CLUSTER) {
            last_form = -1;
        } else {
            bool join = last_form == F_FINA || last_form == F_ISOL;
            if (join) {
                last_form = last_form == F_FINA ? F_MEDI : F_INIT;
                for (size_t i = last_start; i < start; i++)
                    b->mask[i] = (b->mask[i] & other) | topo[last_form - F_ISOL];
            }
            last_form = join ? F_FINA : F_ISOL;
            for (size_t i = start; i < end; i++)
                b->mask[i] = (b->mask[i] & other) | topo[last_form - F_ISOL];
        }
        last_start = start;
        start = end;
    }
}

/* ------------------------------------------------------------ reordering --- */

/* a glyph moves with every property it has */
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

static bool is_halant(const buf *b, size_t i)
{
    uint8_t c = b->cat[i];
    return (c == UCAT_H || c == UCAT_HVM || c == UCAT_IS) && !(b->flags[i] & OTL_LIGATED);
}

static bool is_post_base(uint8_t c)
{
    switch (c) {
    case UCAT_FAbv: case UCAT_FBlw: case UCAT_FPst: case UCAT_FMAbv: case UCAT_FMBlw:
    case UCAT_FMPst: case UCAT_MAbv: case UCAT_MBlw: case UCAT_MPst: case UCAT_MPre:
    case UCAT_VAbv: case UCAT_VBlw: case UCAT_VPst: case UCAT_VPre: case UCAT_VMAbv:
    case UCAT_VMBlw: case UCAT_VMPst: case UCAT_VMPre:
        return true;
    default:
        return false;
    }
}

static void reorder_cluster(buf *b, size_t start, size_t end)
{
    /* the repha moves to the end of the cluster, before the first
     * post-base glyph; the glyphs between shift back one place */
    if (b->cat[start] == UCAT_R && end - start > 1) {
        for (size_t i = start + 1; i < end; i++) {
            bool post = is_post_base(b->cat[i]) || is_halant(b, i);
            if (post || i == end - 1) {
                if (post)
                    i--;
                otl_buf_merge_clusters(b, start, i + 1);
                move_glyph(b, start, i);
                break;
            }
        }
    }
    /* the pre-base vowels and vowel modifiers move back after the last
     * halant (to the start when there is none) */
    size_t j = start;
    for (size_t i = start; i < end; i++) {
        uint8_t c = b->cat[i];
        if (is_halant(b, i)) {
            j = i + 1;
        } else if ((c == UCAT_VPre || c == UCAT_VMPre) && otl_lig_comp(b->lig ? b->lig[i] : 0) == 0 &&
                   j < i) {
            otl_buf_merge_clusters(b, j, i + 1);
            move_glyph(b, i, j);
        }
    }
}

/* the broken clusters get a dotted circle before their marks (after
 * the repha at their start), when the font has one */
static bool insert_dotted_circles(buf *b, const fdk_sfnt *sf, const uint8_t *types)
{
    uint32_t gid = fdk__cmap_lookup(sf, 0x25CC);
    if (!gid || gid >= sf->num_glyphs)
        return false;
    bool any = false;
    for (size_t i = 0; i < b->n;) {
        uint16_t s = b->syl[i];
        if (types[s] != CL_BROKEN) {
            i++;
            continue;
        }
        size_t end = i;
        while (end < b->n && b->syl[end] == s)
            end++;
        size_t at = i;
        while (at < end && b->cat[at] == UCAT_R)
            at++;
        if (!otl_buf_room(b, at, 1))
            return any;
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
        b->cat[at] = UCAT_B;
        b->pos[at] = 0;
        b->flags[at] = 0;
        b->ign[at] = 0;
        b->guess[at] = 0;
        any = true;
        i = end + 1;
    }
    return any;
}

/* ------------------------------------------------------------ the shaper --- */

static void classify(buf *b)
{
    for (size_t i = 0; i < b->n; i++)
        b->cat[i] = use_category(b->cps ? b->cps[i] : 0);
}

/* the lookups of the features `want` for a stage: `mask` on the glyphs
 * they apply to, the joiners kept in the input sequences (unless
 * `auto_joiners`), the match within the cluster (unless `per_syllable`
 * is clear); a feature the user switched off is left out */
static int stage_of(const use_plan *p, const uint32_t *want, int n_want, uint32_t mask,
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

static void clear_substitution_flags(buf *b)
{
    for (size_t i = 0; i < b->n; i++)
        b->flags[i] &= (uint8_t)~OTL_SUBSTITUTED;
}

size_t fdk__shaper_substitute_use(buf *b, layout *l, const fdk_sfnt *sf, uint32_t script,
                                  uint32_t chosen, uint32_t lang, const uint32_t *tags,
                                  const uint32_t *values, int n_tags)
{
    /* the letters of the Arabic-joining scripts take the forms of the
     * joining algorithm; the Mongolian variation selectors those of the
     * glyph before them */
    bool joining = fdk__shaper_arabic_joining(script);
    if (script == TAG('M', 'o', 'n', 'g'))
        otl_buf_mongolian_selectors(b);
    use_plan plan;
    memset(&plan, 0, sizeof plan);
    use_plan *p = &plan;
    p->l = l;
    p->chosen = chosen;
    p->lang = lang;
    uint16_t lookups[OTL_MAX_LOOKUPS];
    uint32_t value;
    if (!(otl_user_value(tags, values, n_tags, feature_tag[F_RPHF], &value) && value == 0) &&
        otl_feature_lookups(l, chosen, lang, feature_tag[F_RPHF], 1, lookups, OTL_MAX_LOOKUPS) > 0)
        p->rphf_mask = MASK_RPHF;
    for (int k = 0; k < 4; k++) {
        if (otl_user_value(tags, values, n_tags, feature_tag[F_ISOL + k], &value) && value == 0)
            continue;
        if (otl_feature_lookups(l, chosen, lang, feature_tag[F_ISOL + k], 1, lookups,
                                OTL_MAX_LOOKUPS) > 0)
            p->topo[k] = MASK_TOPO(F_ISOL + k);
    }

    for (size_t i = 0; i < b->n; i++)
        b->mask[i] = MASK_GLOBAL;
    classify(b);

    uint8_t *types = malloc((b->n + 2) * sizeof *types);
    size_t *view = malloc((b->n + 1) * sizeof *view);
    uint8_t *cats = malloc((b->n + 1) * sizeof *cats);
    if (!types || !view || !cats) {
        free(types);
        free(view);
        free(cats);
        return b->n;
    }
    find_clusters(b, types, view, cats);
    free(view);
    free(cats);
    setup_rphf_mask(b, types);
    setup_topographical_masks(b, types, p->topo, joining);

    ctx c;
    memset(&c, 0, sizeof c);
    c.l = l;
    c.b = b;
    stage_lookup lk[2 * OTL_MAX_LOOKUPS];
    int n;

    /* 1. the default glyph preprocessing, within each cluster */
    {
        static const uint32_t want[] = { 0x6c6f636cu /* locl */, 0x63636d70u /* ccmp */,
                                        0x6e756b74u /* nukt */, 0x616b686eu /* akhn */ };
        n = stage_of(p, want, 3, MASK_GLOBAL, true, true, tags, values, n_tags, lk, OTL_MAX_LOOKUPS);
        n += stage_of(p, want + 3, 1, MASK_GLOBAL, false, true, tags, values, n_tags, lk + n,
                      OTL_MAX_LOOKUPS - n);
        otl_apply_stage(&c, lk, n);
    }

    /* 2. rphf: the repha */
    clear_substitution_flags(b);
    if (p->rphf_mask) {
        n = stage_of(p, &feature_tag[F_RPHF], 1, p->rphf_mask, false, true, tags, values, n_tags, lk,
                     OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
        /* a substituted repha is a repha */
        size_t start = 0;
        while (start < b->n) {
            size_t end = start + 1;
            while (end < b->n && b->syl[end] == b->syl[start])
                end++;
            for (size_t i = start; i < end && (b->mask[i] & p->rphf_mask); i++) {
                if (b->flags[i] & OTL_SUBSTITUTED) {
                    b->cat[i] = UCAT_R;
                    break;
                }
            }
            start = end;
        }
    }

    /* 3. pref: the pre-base vowel */
    clear_substitution_flags(b);
    n = stage_of(p, &feature_tag[F_PREF], 1, MASK_GLOBAL, false, true, tags, values, n_tags, lk,
                 OTL_MAX_LOOKUPS);
    otl_apply_stage(&c, lk, n);
    {
        size_t start = 0;
        while (start < b->n) {
            size_t end = start + 1;
            while (end < b->n && b->syl[end] == b->syl[start])
                end++;
            for (size_t i = start; i < end; i++) {
                if (b->flags[i] & OTL_SUBSTITUTED) {
                    b->cat[i] = UCAT_VPre;
                    break;
                }
            }
            start = end;
        }
    }

    /* 4. the basic features, within each cluster */
    {
        n = stage_of(p, &feature_tag[F_RKRF], 7, MASK_GLOBAL, false, true, tags, values, n_tags, lk,
                     OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
    }

    /* 5. the reordering and the dotted circles */
    insert_dotted_circles(b, sf, types);
    {
        size_t start = 0;
        while (start < b->n) {
            size_t end = start + 1;
            while (end < b->n && b->syl[end] == b->syl[start])
                end++;
            int type = types[b->syl[start]];
            if (type != CL_HIEROGLYPH && type != CL_NON_CLUSTER && type != CL_NUMERAL &&
                type != CL_NUMBER_JOINER_TERMINATED)
                reorder_cluster(b, start, end);
            start = end;
        }
    }

    /* 6. the topographical features, then the other ones, over the
     * whole buffer (the clusters are let go) */
    /* each topographical feature applies to the glyphs of its form:
     * the stage collects them one by one for that */
    {
        int total = 0;
        for (int f = F_ISOL; f <= F_FINA; f++) {
            if (!p->topo[f - F_ISOL])
                continue;
            n = stage_of(p, &feature_tag[f], 1, p->topo[f - F_ISOL], true, false, tags, values,
                         n_tags, lk + total, OTL_MAX_LOOKUPS - total);
            total += n;
        }
        otl_sort_stage(lk, total);
        otl_apply_stage(&c, lk, total);
    }
    {
        n = stage_of(p, &feature_tag[F_ABVS], 5, MASK_GLOBAL, false, false, tags, values, n_tags,
                     lk, OTL_MAX_LOOKUPS);
        otl_apply_stage(&c, lk, n);
    }

    /* 7. the common features and the user's features */
    {
        stage_lookup all[2 * OTL_MAX_LOOKUPS];
        int na = 0;
        static const uint32_t common[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */,
                                           0x726c6967u /* rlig */, 0x63616c74u /* calt */,
                                           0x636c6967u /* clig */, 0x72636c74u /* rclt */, 0x6c696761u /* liga */ };
        na = stage_of(p, common, 7, MASK_GLOBAL, true, false, tags, values, n_tags, all,
                      OTL_MAX_LOOKUPS);
        for (int u = 0; u < n_tags && na < (int)(sizeof all / sizeof all[0]); u++) {
            if (!values || !values[u])
                continue;
            bool listed = false;
            for (int f = 0; f < F_COUNT && !listed; f++)
                listed = feature_tag[f] == tags[u];
            for (int w = 0; w < 7 && !listed; w++)
                listed = common[w] == tags[u];
            if (listed)
                continue;
            uint16_t found[OTL_MAX_LOOKUPS];
            int k = otl_feature_lookups(l, chosen, lang, tags[u], values[u], found, OTL_MAX_LOOKUPS);
            for (int q = 0; q < k && na < (int)(sizeof all / sizeof all[0]); q++) {
                all[na].index = found[q];
                all[na].mask = MASK_GLOBAL;
                all[na].alternate = values[u];
                all[na].auto_zwnj = all[na].auto_zwj = true;
                all[na].per_syllable = false;
                all[na].form = FORM_NONE;
                na++;
            }
        }
        otl_sort_stage(all, na);
        otl_apply_stage(&c, all, na);
    }
    free(types);
    return b->n;
}
