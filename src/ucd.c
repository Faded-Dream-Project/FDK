/*
 * FDK — Unicode in-tree (Phase 4): case mapping, bidi classes,
 * graphemes and a base-LTR visual reorder, all over the generated
 * tables in ucd_tables.h. No ICU, no libc locale tables.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk_unicode.h"
#include "ucd_tables.h"

int fdk_ucd_version(void)
{
    return (int)FDK_UCD_VERSION;
}

uint32_t fdk_utf8_next(const char *s, size_t *i)
{
    const uint8_t *u = (const uint8_t *)s;
    size_t k = *i;
    uint8_t b = u[k];
    if (b < 0x80) { /* ASCII, by far the common case */
        *i = k + 1;
        return b;
    }
    if ((b & 0xE0) == 0xC0 && (u[k + 1] & 0xC0) == 0x80) {
        *i = k + 2;
        return ((uint32_t)(b & 0x1F) << 6) | (u[k + 1] & 0x3F);
    }
    if ((b & 0xF0) == 0xE0 && (u[k + 1] & 0xC0) == 0x80
        && (u[k + 2] & 0xC0) == 0x80) {
        *i = k + 3;
        return ((uint32_t)(b & 0x0F) << 12)
               | ((uint32_t)(u[k + 1] & 0x3F) << 6) | (u[k + 2] & 0x3F);
    }
    if ((b & 0xF8) == 0xF0 && (u[k + 1] & 0xC0) == 0x80
        && (u[k + 2] & 0xC0) == 0x80 && (u[k + 3] & 0xC0) == 0x80) {
        *i = k + 4;
        return ((uint32_t)(b & 0x07) << 18)
               | ((uint32_t)(u[k + 1] & 0x3F) << 12)
               | ((uint32_t)(u[k + 2] & 0x3F) << 6) | (u[k + 3] & 0x3F);
    }
    *i = k + 1; /* malformed: skip one byte, return the replacement */
    return 0xFFFD;
}

/* the generated tables are anonymous structs of this exact shape */
typedef struct {
    uint32_t from, to;
} ucd_pair;

typedef struct {
    uint32_t first, last;
} ucd_range;

/* binary search over the pair tables */
static uint32_t map_pair(const ucd_pair *tab, int n, uint32_t cp)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab[mid].from == cp)
            return tab[mid].to;
        if (tab[mid].from < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return cp;
}

uint32_t fdk_utf8_upper(uint32_t cp)
{
    if (cp < 'a') /* fast path for ASCII lowercase */
        return cp;
    if (cp >= 'a' && cp <= 'z')
        return cp - 'a' + 'A';
    return map_pair((const ucd_pair *)case_upper, FDK_UCD_CASE_UPPER_N,
                    cp);
}

uint32_t fdk_utf8_lower(uint32_t cp)
{
    if (cp >= 'A' && cp <= 'Z')
        return cp - 'A' + 'a';
    return map_pair((const ucd_pair *)case_lower, FDK_UCD_CASE_LOWER_N,
                    cp);
}

static bool in_ranges(const ucd_range *tab, int n, uint32_t cp)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < tab[mid].first)
            hi = mid - 1;
        else if (cp > tab[mid].last)
            lo = mid + 1;
        else
            return true;
    }
    return false;
}

bool fdk_utf8_is_rtl(uint32_t cp)
{
    return in_ranges((const ucd_range *)bidi_rtl, FDK_UCD_BIDI_RTL_N, cp);
}

int fdk_utf8_width(uint32_t cp)
{
    return in_ranges((const ucd_range *)wide, FDK_UCD_WIDE_N, cp) ? 2 : 1;
}

/* combining marks: General_Category Mn, Mc, Me — approximated for the
 * grapheme walk by the ranges below (the common cases: combining
 * diacritics, Hebrew points, Arabic marks, Indic vowel signs) */
static bool is_combining(uint32_t cp)
{
    return (cp >= 0x0300 && cp <= 0x036F) /* combining diacriticals */
           || (cp >= 0x0483 && cp <= 0x0489)
           || (cp >= 0x0591 && cp <= 0x05C7)   /* Hebrew points */
           || (cp >= 0x0610 && cp <= 0x061A)   /* Arabic marks */
           || (cp >= 0x064B && cp <= 0x065F)
           || (cp >= 0x0670 && cp <= 0x0670)
           || (cp >= 0x06D6 && cp <= 0x06DC)
           || (cp >= 0x0900 && cp <= 0x0903)  /* Indic signs */
           || (cp >= 0x093A && cp <= 0x094F)
           || (cp >= 0x0951 && cp <= 0x0957)
           || (cp >= 0x0E31 && cp <= 0x0E31)   /* Thai */
           || (cp >= 0x0E34 && cp <= 0x0E3A)
           || (cp >= 0x0E47 && cp <= 0x0E4E)
           || (cp >= 0x1AB0 && cp <= 0x1AFF)
           || (cp >= 0x1DC0 && cp <= 0x1DFF)
           || (cp >= 0x20D0 && cp <= 0x20F0)
           || (cp >= 0xFE00 && cp <= 0xFE0F) /* variation selectors */
           || (cp >= 0xFE20 && cp <= 0xFE2F);
}

uint32_t fdk_utf8_grapheme_next(const char *s, size_t *i)
{
    size_t k = *i;
    if (!s[k])
        return 0;
    uint32_t cp = fdk_utf8_next(s, &k); /* the base character */
    /* attach following combining marks to this cluster */
    for (;;) {
        size_t probe = k;
        uint32_t next = fdk_utf8_next(s, &probe);
        if (!is_combining(next))
            break;
        k = probe;
    }
    *i = k;
    return cp; /* the base: direction and width come from it */
}

/* Bidi mirroring: paired brackets swap inside an RTL run (U+3008 and
 * friends mirror too; the ASCII pairs cover the common cases) */
static uint32_t mirror_pair(uint32_t cp)
{
    switch (cp) {
    case '(': return ')';
    case ')': return '(';
    case '[': return ']';
    case ']': return '[';
    case '{': return '}';
    case '}': return '{';
    case '<': return '>';
    case '>': return '<';
    case 0x00AB: return 0x00BB; /* guillemets */
    case 0x00BB: return 0x00AB;
    default: return cp;
    }
}

/* strong-L approximation for run joining (UAX #9 N1, simplified):
 * letters and digits stay out of RTL runs, everything that is neither
 * R/AL nor letter-like is neutral and joins the run it sits in.
 * CJK between RTL clusters joins too (its bidi class is L; rare in
 * practice, documented divergence until the full algorithm lands) */
static bool is_ltr_strong(uint32_t cp)
{
    return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z')
           || (cp >= 'a' && cp <= 'z')
           || (cp >= 0x00C0 && cp <= 0x024F)   /* Latin-1 + ext */
           || (cp >= 0x0370 && cp <= 0x03FF)   /* Greek */
           || (cp >= 0x0400 && cp <= 0x04FF)   /* Cyrillic */
           || (cp >= 0x0530 && cp <= 0x058F)   /* Armenian */
           || (cp >= 0x0900 && cp <= 0x0DFF); /* Indic + SE Asian */
}

/* Arabic shaping (Phase 4): contextual presentation forms. The join
 * flags come from the generated forms table; marks are transparent
 * for joining, the tatweel joins both sides without a form of its
 * own, and lam + an alef variant takes its mandatory ligature. */

/* the generated Arabic tables are anonymous structs of this shape */
typedef struct {
    uint32_t base, join, iso, fin, ini, med;
} ucd_arabic_form;

static const ucd_arabic_form *arabic_lookup(uint32_t cp)
{
    const ucd_arabic_form *tab = (const ucd_arabic_form *)arabic_forms;
    int lo = 0, hi = FDK_UCD_ARABIC_FORMS_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab[mid].base == cp)
            return &tab[mid];
        if (tab[mid].base < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* transparent for joining: the Arabic combining marks */
static bool arabic_transparent(uint32_t cp)
{
    return (cp >= 0x0610 && cp <= 0x061A) || (cp >= 0x064B && cp <= 0x065F)
           || cp == 0x0670 || (cp >= 0x06D6 && cp <= 0x06DC)
           || (cp >= 0x06DF && cp <= 0x06E4) || (cp >= 0x06E7 && cp <= 0x06E8)
           || (cp >= 0x06EA && cp <= 0x06ED);
}

/* join flags of a code point: 1 = toward the preceding letter,
 * 2 = toward the following one; the tatweel joins both sides */
static int arabic_join(uint32_t cp)
{
    if (cp == 0x0640) /* tatweel: join-causing, no form */
        return 3;
    const ucd_arabic_form *f = arabic_lookup(cp);
    return f ? (int)f->join : 0;
}

size_t fdk_shape_arabic(const char *utf8, char *out, size_t cap)
{
    if (!utf8 || !out || cap == 0)
        return 0;
    size_t len = strlen(utf8);
    if (len + 1 > cap)
        return 0;
    /* code points + consumed flags: the alef of a lam-alef ligature
     * is consumed by the lam */
    uint32_t *cps = malloc((len + 1) * sizeof(uint32_t));
    uint8_t *skip = calloc(len + 2, 1);
    uint32_t *shaped = malloc((len + 1) * sizeof(uint32_t));
    if (!cps || !skip || !shaped) {
        free(cps);
        free(skip);
        free(shaped);
        return 0;
    }
    int n = 0;
    for (size_t i = 0; i < len;)
        cps[n++] = fdk_utf8_next(utf8, &i);
    for (int i = 0; i < n; i++)
        shaped[i] = cps[i];

    /* joinable neighbours, looking through transparent marks */
    int prev_join_left(int idx, int before) {
        for (int j = idx - 1; j >= before; j--) {
            if (arabic_transparent(cps[j]))
                continue;
            return (arabic_join(cps[j]) & 2) != 0;
        }
        return 0;
    }
    int next_join_right(int idx) {
        for (int j = idx + 1; j < n; j++) {
            if (arabic_transparent(cps[j]))
                continue;
            return (arabic_join(cps[j]) & 1) != 0;
        }
        return 0;
    }

    for (int i = 0; i < n; i++) {
        if (cps[i] < 0x0600 || cps[i] > 0x06FF || skip[i])
            continue;
        int joins_prev = ((arabic_join(cps[i]) & 1) != 0)
                          && prev_join_left(i, 0);
        int joins_next = ((arabic_join(cps[i]) & 2) != 0)
                          && next_join_right(i);
        if (cps[i] == 0x0640)
            continue; /* tatweel: joins, never substitutes */
        /* lam + alef variant -> mandatory ligature */
        bool ligated = false;
        if (cps[i] == 0x0644 && joins_next) {
            int j = i + 1;
            while (j < n && arabic_transparent(cps[j]))
                j++;
            if (j < n) {
                for (int k = 0; k < FDK_UCD_ARABIC_LIGATURES_N; k++) {
                    if (arabic_ligatures[k].first == 0x0644
                        && arabic_ligatures[k].second == cps[j]) {
                        shaped[i] = joins_prev ? arabic_ligatures[k].fin
                                               : arabic_ligatures[k].iso;
                        skip[j] = 1;
                        shaped[j] = 0;
                        ligated = true;
                        break;
                    }
                }
            }
        }
        if (ligated)
            continue; /* the ligature is the form */
        const ucd_arabic_form *f = arabic_lookup(cps[i]);
        if (!f)
            continue;
        if (joins_prev && joins_next)
            shaped[i] = f->med ? f->med : f->fin;
        else if (joins_next)
            shaped[i] = f->ini;
        else if (joins_prev)
            shaped[i] = f->fin;
        else
            shaped[i] = f->iso;
    }

    size_t o = 0;
    for (int i = 0; i < n; i++) {
        if (skip[i])
            continue;
        uint32_t cp = shaped[i];
        if (cp < 0x80 && o + 1 < cap) {
            out[o++] = (char)cp;
        } else if (cp < 0x800 && o + 2 < cap) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000 && o + 3 < cap) {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (o + 4 < cap) {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            free(cps);
            free(skip);
            free(shaped);
            return 0; /* cap too small */
        }
    }
    out[o] = '\0';
    free(cps);
    free(skip);
    free(shaped);
    return o;
}

/* Normalization (UAX #15): canonical decomposition + ordering, then
 * composition for NFC. Hangul is algorithmic (never tabled), all other
 * mappings come from the generated tables. */

/* combining class of a code point (0 = starter, not reordered) */
static int ucd_ccc(uint32_t cp)
{
    /* the generated ranges carry the class in their third field */
    const struct {
        uint32_t first, last;
        uint8_t ccc;
    } *tab = (const void *)ccc_ranges;
    int lo = 0, hi = FDK_UCD_CCC_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < tab[mid].first)
            hi = mid - 1;
        else if (cp > tab[mid].last)
            lo = mid + 1;
        else
            return tab[mid].ccc;
    }
    return 0;
}

/* full canonical decomposition of one code point (Hangul algorithmic,
 * everything else tabled, recursion inlined: the table is closed under
 * decomposition, so two levels of 1:2 pairs bound the result) */
static int ucd_decompose(uint32_t cp, uint32_t *out, int cap)
{
    /* Hangul syllable -> [L, V] or [L, V, T] */
    if (cp >= 0xAC00 && cp <= 0xD7A3) {
        int s = (int)(cp - 0xAC00);
        int l = 0x1100 + s / (21 * 28);
        int v = 0x1161 + (s % (21 * 28)) / 28;
        int t = s % 28;
        if (cap < (t ? 3 : 2))
            return 0;
        out[0] = (uint32_t)l;
        out[1] = (uint32_t)v;
        if (t)
            out[2] = (uint32_t)(0x11A7 + t);
        return t ? 3 : 2;
    }
    typedef struct {
        uint32_t cp, a, b;
    } ucd_decomp_pair;
    const ucd_decomp_pair *tab = (const ucd_decomp_pair *)nfd_decomp;
    int lo = 0, hi = FDK_UCD_NFD_DECOMP_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab[mid].cp == cp) {
            if (tab[mid].b == 0)
                return ucd_decompose(tab[mid].a, out, cap);
            /* expand a (a starter decomposes at most once more) */
            int na = ucd_decompose(tab[mid].a, out, cap);
            if (na <= 0 || na + 1 > cap)
                return 0;
            int nb = ucd_decompose(tab[mid].b, out + na, cap - na);
            return nb > 0 ? na + nb : 0;
        }
        if (tab[mid].cp < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    if (cap < 1)
        return 0;
    out[0] = cp; /* no canonical mapping: itself */
    return 1;
}

/* try to compose starter + c (Hangul algorithmic, else the table) */
static uint32_t ucd_compose(uint32_t starter, uint32_t c)
{
    /* Hangul: L + V, or LV + T */
    if (starter >= 0x1100 && starter <= 0x1112 && c >= 0x1161
        && c <= 0x1175)
        return 0xAC00 + (starter - 0x1100) * 21 * 28
               + (c - 0x1161) * 28;
    if (starter >= 0xAC00 && starter <= 0xD7A3
        && (starter - 0xAC00) % 28 == 0 && c > 0x11A7 && c <= 0x11C2)
        return starter + (c - 0x11A7);
    typedef struct {
        uint32_t a, b, cp;
    } ucd_compose_pair;
    const ucd_compose_pair *tab = (const ucd_compose_pair *)nfc_compose;
    int lo = 0, hi = FDK_UCD_NFC_COMPOSE_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab[mid].a == starter) {
            if (tab[mid].b == c)
                return tab[mid].cp;
            if (tab[mid].b < c)
                lo = mid + 1;
            else
                hi = mid - 1;
        } else if (tab[mid].a < starter) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return 0;
}

size_t fdk_utf8_normalize(const char *utf8, char *out, size_t cap,
                         int form)
{
    if (!utf8 || !out || cap == 0)
        return 0;
    size_t len = strlen(utf8);
    int max_cp = len * 4 + 8; /* decomposition expands */
    uint32_t *work = malloc((size_t)max_cp * sizeof(uint32_t));
    if (!work)
        return 0;
    /* pass 1: fully decompose each code point */
    int n = 0;
    for (size_t i = 0; i < len;) {
        uint32_t cp = fdk_utf8_next(utf8, &i);
        uint32_t d[8];
        int dn = ucd_decompose(cp, d, 8);
        if (dn <= 0 || n + dn > max_cp) {
            free(work);
            return 0;
        }
        for (int k = 0; k < dn; k++)
            work[n++] = d[k];
    }
    /* pass 2: canonical ordering — stable insertion sort of each
     * combining run (ccc > 0) after its starter */
    for (int i = 1; i < n; i++) {
        int c = ucd_ccc(work[i]);
        if (c <= 0)
            continue;
        int j = i;
        while (j > 0) {
            int pc = ucd_ccc(work[j - 1]);
            if (pc <= 0 || pc <= c)
                break;
            uint32_t t = work[j];
            work[j] = work[j - 1];
            work[j - 1] = t;
            j--;
        }
    }
    /* pass 3 (NFC): compose — track the last starter and the last
     * nonzero class; a character is blocked when an intervening mark
     * has a class >= its own (UAX #15) */
    if (form == FDK_NFC) {
        int starter_idx = -1;
        int last_ccc = 0;
        for (int i = 0; i < n; i++) {
            int c = ucd_ccc(work[i]);
            if (c == 0) {
                /* class 0 still composes: the Hangul V and T jamo
                 * (they are starters for the table pairs but compose
                 * with the preceding syllable). Blocked like the
                 * marks: any intervening mark (last_ccc != 0) blocks
                 * — a jamo after Tibetan marks stays its own starter */
                if (starter_idx >= 0 && last_ccc == 0) {
                    uint32_t comp = ucd_compose(work[starter_idx], work[i]);
                    if (comp) {
                        work[starter_idx] = comp;
                        memmove(&work[i], &work[i + 1],
                                (size_t)(n - i - 1) * sizeof(uint32_t));
                        n--;
                        i--;
                        continue; /* the composed char is the starter */
                    }
                }
                starter_idx = i;
                last_ccc = 0;
                continue;
            }
            if (starter_idx >= 0 && last_ccc < c) {
                uint32_t comp = ucd_compose(work[starter_idx], work[i]);
                if (comp) {
                    work[starter_idx] = comp;
                    /* the composed char may compose further (LV+T) */
                    int nc = ucd_ccc(comp);
                    (void)nc;
                    memmove(&work[i], &work[i + 1],
                            (size_t)(n - i - 1) * sizeof(uint32_t));
                    n--;
                    i--; /* re-examine this index (shifted content) */
                    continue;
                }
            }
            last_ccc = c;
        }
    }
    /* emit UTF-8 */
    size_t o = 0;
    for (int i = 0; i < n; i++) {
        uint32_t cp = work[i];
        if (cp < 0x80 && o + 1 < cap) {
            out[o++] = (char)cp;
        } else if (cp < 0x800 && o + 2 < cap) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000 && o + 3 < cap) {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (o + 4 < cap) {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            free(work);
            return 0; /* cap too small */
        }
    }
    out[o] = '\0';
    free(work);
    return o;
}

/* String case conversion: full mappings (multi-character), the
 * Final_Sigma context rule, titlecase, and the Turkish/Azeri
 * dotted-I modes. */

typedef struct {
    uint32_t cp, n, c1, c2, c3;
} ucd_case_full;

static const ucd_case_full *case_full_lookup(const ucd_case_full *tab,
                                             int n_tab, uint32_t cp)
{
    int lo = 0, hi = n_tab - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab[mid].cp == cp)
            return &tab[mid];
        if (tab[mid].cp < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* cased: has a case mapping (simple or full/multi-char, like I-with-
 * dot or H-with-line-below) or is a Greek/Coptic letter (the uncased
 * ones) */
static bool ucd_cased(uint32_t cp)
{
    if (fdk_utf8_upper(cp) != cp || fdk_utf8_lower(cp) != cp)
        return true;
    if (case_full_lookup((const ucd_case_full *)case_full_upper,
                         FDK_UCD_CASE_FULL_UPPER_N, cp))
        return true;
    if (case_full_lookup((const ucd_case_full *)case_full_lower,
                         FDK_UCD_CASE_FULL_LOWER_N, cp))
        return true;
    return cp >= 0x0370 && cp <= 0x03FF && cp != 0x0374 && cp != 0x0375
           && cp != 0x037E && cp != 0x0387;
}

/* case-ignorable for the rule: marks and format characters */
static bool ucd_case_ignorable(uint32_t cp)
{
    return is_combining(cp) || (cp >= 0x200B && cp <= 0x200F)
           || (cp >= 0x2060 && cp <= 0x2064);
}

/* is the sigma at idx word-final (preceded by cased, not followed by
 * cased, looking through case-ignorable)? */
static bool sigma_is_final(const uint32_t *cps, int n, int idx)
{
    bool cased_before = false;
    for (int j = idx - 1; j >= 0; j--) {
        if (ucd_case_ignorable(cps[j]))
            continue;
        if (ucd_cased(cps[j]))
            cased_before = true;
        break;
    }
    if (!cased_before)
        return false;
    for (int j = idx + 1; j < n; j++) {
        if (ucd_case_ignorable(cps[j]))
            continue;
        return !ucd_cased(cps[j]);
    }
    return true; /* nothing after: final */
}

/* append one code point's full case mapping; returns bytes used or
 * 0 on overflow; upper/lower picked by `to_upper`, with the
 * Turkish dotted-I overrides */
static size_t case_map_cp(uint32_t cp, bool to_upper, bool turkish,
                          uint32_t *out, int cap)
{
    if (turkish) {
        if (to_upper && cp == 0x0069) { /* i -> I-with-dot */
            if (cap < 1)
                return 0;
            out[0] = 0x0130;
            return 1;
        }
        if (!to_upper && cp == 0x0049) { /* I -> dotless i */
            if (cap < 1)
                return 0;
            out[0] = 0x0131;
            return 1;
        }
        if (to_upper && cp == 0x0131) { /* dotless i -> I */
            if (cap < 1)
                return 0;
            out[0] = 0x0049;
            return 1;
        }
    }
    const ucd_case_full *full = case_full_lookup(
        (const ucd_case_full *)case_full_upper,
        FDK_UCD_CASE_FULL_UPPER_N, cp);
    if (!to_upper)
        full = case_full_lookup((const ucd_case_full *)case_full_lower,
                                FDK_UCD_CASE_FULL_LOWER_N, cp);
    if (full) {
        if (cap < (int)full->n)
            return 0;
        out[0] = full->c1;
        if (full->n > 1)
            out[1] = full->c2;
        if (full->n > 2)
            out[2] = full->c3;
        return full->n;
    }
    if (cap < 1)
        return 0;
    out[0] = to_upper ? fdk_utf8_upper(cp) : fdk_utf8_lower(cp);
    return 1;
}

size_t fdk_utf8_case(const char *utf8, char *out, size_t cap, int mode)
{
    if (!utf8 || !out || cap == 0)
        return 0;
    size_t len = strlen(utf8);
    int base_mode = mode & 0xFF;
    bool turkish = (mode & FDK_CASE_TURKISH) != 0;
    uint32_t *cps = malloc((len + 1) * sizeof(uint32_t));
    int max_out = (int)len * 3 + 8;
    uint32_t *work = malloc((size_t)max_out * sizeof(uint32_t));
    if (!cps || !work) {
        free(cps);
        free(work);
        return 0;
    }
    int n = 0;
    for (size_t i = 0; i < len;)
        cps[n++] = fdk_utf8_next(utf8, &i);

    int wn = 0;
    if (base_mode == FDK_CASE_TITLE) {
        /* first cased letter of each word uppers, the rest lower;
         * marks never break a word */
        bool word_start = true;
        for (int i = 0; i < n; i++) {
            uint32_t cp = cps[i];
            if (ucd_case_ignorable(cp)) { /* stays in the word */
                size_t k = case_map_cp(cp, false, turkish, work + wn,
                                       max_out - wn);
                if (!k || wn + (int)k > max_out)
                    goto overflow;
                wn += (int)k;
                continue;
            }
            bool cased = ucd_cased(cp);
            size_t k;
            if (cased && word_start) {
                k = case_map_cp(cp, true, turkish, work + wn,
                                max_out - wn);
                word_start = false;
            } else {
                word_start = !cased; /* non-cased: word boundary */
                k = case_map_cp(cp, false, turkish, work + wn,
                                max_out - wn);
            }
            if (!k || wn + (int)k > max_out)
                goto overflow;
            wn += (int)k;
        }
    } else {
        bool to_upper = base_mode == FDK_CASE_UPPER;
        for (int i = 0; i < n; i++) {
            uint32_t cp = cps[i];
            /* Final_Sigma: the word-final sigma lowers to the final
             * form (03C2) */
            if (!to_upper && cp == 0x03A3
                && sigma_is_final(cps, n, i)) {
                if (wn + 1 > max_out)
                    goto overflow;
                work[wn++] = 0x03C2;
                continue;
            }
            size_t k = case_map_cp(cp, to_upper, turkish, work + wn,
                                   max_out - wn);
            if (!k || wn + (int)k > max_out)
                goto overflow;
            wn += (int)k;
        }
    }

    /* emit UTF-8 */
    size_t o = 0;
    for (int i = 0; i < wn; i++) {
        uint32_t cp = work[i];
        if (cp < 0x80 && o + 1 < cap) {
            out[o++] = (char)cp;
        } else if (cp < 0x800 && o + 2 < cap) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000 && o + 3 < cap) {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (o + 4 < cap) {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            goto overflow;
        }
    }
    out[o] = '\0';
    free(cps);
    free(work);
    return o;

overflow:
    free(cps);
    free(work);
    return 0;
}

/* Indic basics: move each pre-base matra (VOWEL SIGN I, one per
 * script) before its consonant cluster — the contiguous run of
 * same-script letters (Lo) and non-spacing marks (virama, nukta;
 * spacing matras like AA break the cluster) that precedes it. */

/* same script block as a matra (the matra itself is its anchor) */
static bool indic_same_block(uint32_t cp, uint32_t matra)
{
    uint32_t a = matra & ~0x7F, b = cp & ~0x7F;
    return cp >= 0x0900 && cp <= 0x0D7F && a == b;
}

/* The Indic block layout is uniform across the nine scripts: +05..+39
 * is the letter region, +3C the nukta, +4D the virama. Spacing
 * matras (+3E..+4C) attach to the previous syllable — they are no
 * cluster member and end any walk. */
static bool indic_is_letter(uint32_t cp, uint32_t matra)
{
    if (!indic_same_block(cp, matra))
        return false;
    uint32_t base = matra & ~0x7F;
    return cp >= base + 0x05 && cp <= base + 0x39;
}

static bool indic_is_virama(uint32_t cp, uint32_t matra)
{
    return indic_same_block(cp, matra)
           && cp == (matra & ~0x7F) + 0x4D;
}

/* cluster member: letter, nukta, virama, or the joiners */
static bool indic_cluster_cp(uint32_t cp, uint32_t matra)
{
    return indic_is_letter(cp, matra)
           || indic_is_virama(cp, matra)
           || (indic_same_block(cp, matra) && cp == (matra & ~0x7F) + 0x3C)
           || cp == 0x200C || cp == 0x200D;
}

size_t fdk_shape_indic(const char *utf8, char *out, size_t cap)
{
    if (!utf8 || !out || cap == 0)
        return 0;
    size_t len = strlen(utf8);
    if (len + 1 > cap)
        return 0;
    uint32_t *cps = malloc((len + 1) * sizeof(uint32_t));
    if (!cps)
        return 0;
    int n = 0;
    for (size_t i = 0; i < len;)
        cps[n++] = fdk_utf8_next(utf8, &i);

    for (int i = 0; i < n; i++) {
        bool is_matra = false;
        for (int k = 0; k < FDK_UCD_MATRA_LEFT_N; k++)
            if (cps[i] == indic_matra_left[k])
                is_matra = true;
        if (!is_matra)
            continue;
        /* walk back over the cluster: skip nuktas and joiners, and
         * include letters one at a time — continuing through a
         * letter only when a virama sits before it (the conjunct
         * chain ka-virama-ssha-i walks to ka). A spacing matra or
         * another script ends the walk, so a syllable never absorbs
         * the previous syllable's consonant. */
        int start = i;
        while (start > 0) {
            uint32_t prev = cps[start - 1];
            if (!indic_cluster_cp(prev, cps[i]))
                break;
            start--;
            if (indic_is_letter(prev, cps[i])) {
                if (start > 0 && indic_is_virama(cps[start - 1], cps[i]))
                    continue; /* conjunct: the walk goes on */
                break; /* plain consonant: its cluster is complete */
            }
        }
        if (start == i)
            continue; /* no cluster before it: leave it (odd input) */
        /* rotate: [cluster][matra] -> [matra][cluster] */
        uint32_t matra = cps[i];
        for (int j = i; j > start; j--)
            cps[j] = cps[j - 1];
        cps[start] = matra;
    }

    size_t o = 0;
    for (int i = 0; i < n; i++) {
        uint32_t cp = cps[i];
        if (cp < 0x80 && o + 1 < cap) {
            out[o++] = (char)cp;
        } else if (cp < 0x800 && o + 2 < cap) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000 && o + 3 < cap) {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (o + 4 < cap) {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            free(cps);
            return 0; /* cap too small */
        }
    }
    out[o] = '\0';
    free(cps);
    return o;
}

size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap)
{
    if (!utf8 || !out || cap == 0)
        return 0;
    /* split into grapheme clusters, then reverse each maximal RTL run
     * (clusters stay intact: a base and its combining marks never
     * separate) */
    size_t len = strlen(utf8);
    if (len + 1 > cap)
        return 0;
    if (len == 0) {
        out[0] = '\0';
        return 0;
    }
    /* byte spans of clusters */
    size_t *start = malloc((len + 1) * sizeof(size_t));
    size_t *end = malloc((len + 1) * sizeof(size_t));
    uint32_t *lead = malloc((len + 1) * sizeof(uint32_t));
    if (!start || !end || !lead) {
        free(start);
        free(end);
        free(lead);
        return 0;
    }
    int n = 0;
    size_t i = 0;
    while (utf8[i] && n < (int)len) {
        start[n] = i;
        lead[n] = fdk_utf8_grapheme_next(utf8, &i);
        end[n] = i;
        n++;
    }
    /* reverse maximal RTL runs of clusters (a run's RTL-ness comes
     * from its base character) */
    /* run flags: mirror only clusters that were inside an RTL run */
    uint8_t *rtl_run = calloc((size_t)n, 1);
    if (!rtl_run) {
        free(start);
        free(end);
        free(lead);
        return 0;
    }
    int a = 0;
    while (a < n) {
        if (!fdk_utf8_is_rtl(lead[a])) {
            a++;
            continue;
        }
        /* the run extends past interior neutrals (spaces, brackets,
         * punctuation) while a further RTL cluster follows; trailing
         * neutrals return to the base (LTR) direction */
        int b = a + 1;
        int last_r = a;
        while (b < n) {
            if (fdk_utf8_is_rtl(lead[b]))
                last_r = b;
            else if (is_ltr_strong(lead[b]))
                break;
            b++;
        }
        b = last_r + 1; /* run ends after the last RTL cluster */
        memset(rtl_run + a, 1, (size_t)(b - a));
        for (int l = a, r = b - 1; l < r; l++, r--) {
            size_t s = start[l], e = end[l];
            uint32_t c = lead[l];
            start[l] = start[r];
            end[l] = end[r];
            lead[l] = lead[r];
            start[r] = s;
            end[r] = e;
            lead[r] = c;
        }
        a = b;
    }
    size_t o = 0;
    for (int k = 0; k < n; k++) {
        /* clusters of an RTL run mirror their paired brackets */
        size_t len = end[k] - start[k];
        unsigned char c0 = (unsigned char)utf8[start[k]];
        if (rtl_run[k] && len == 1 && c0 != 0 && c0 < 0x80) {
            uint32_t m = mirror_pair(c0);
            if (m < 0x80) {
                out[o++] = (char)m;
                continue;
            }
        }
        memcpy(out + o, utf8 + start[k], len);
        o += len;
    }
    out[o] = '\0';
    free(rtl_run);
    free(start);
    free(end);
    free(lead);
    return o;
}
