/*
 * FDK — Unicode in-tree (Phase 4): case mapping, bidi classes,
 * graphemes and a base-LTR visual reorder, all over the generated
 * tables in ucd_tables.h. No ICU, no libc locale tables.
 */
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk_unicode.h"
#include "fdk_internal.h" /* the checked product allocations */
#include "ucd_tables.h"
#ifdef FDK_BIDI_DEBUG
#include <stdio.h>
#endif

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
bool fdk__is_combining(uint32_t cp)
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
        if (!fdk__is_combining(next))
            break;
        k = probe;
    }
    *i = k;
    return cp; /* the base: direction and width come from it */
}

static int ucd_ccc(uint32_t cp);

/* the mark category of a code point by the generated ranges: 1 Mn
 * (non-spacing), 2 Mc (spacing), 3 Me (enclosing), 0 none */
int fdk__mark_category(uint32_t cp)
{
    const struct {
        uint32_t first, last;
        uint8_t gc;
    } *tab = (const void *)mark_ranges;
    int lo = 0, hi = FDK_UCD_MARK_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < tab[mid].first)
            hi = mid - 1;
        else if (cp > tab[mid].last)
            lo = mid + 1;
        else
            return tab[mid].gc;
    }
    return 0;
}

/* a default-ignorable code point: the characters a shaper passes over
 * when it matches a lookup and hides after shaping (ZWJ, ZWNJ, the
 * soft hyphen, the variation selectors, ...) */
bool fdk__is_ignorable(uint32_t cp)
{
    return in_ranges((const ucd_range *)ignorable_ranges, FDK_UCD_IGNORABLE_N, cp);
}

/* a character a word continues with: a letter, a mark, a format
 * character or an unassigned code point, but no control, punctuation,
 * symbol, number or separator */
bool fdk__is_word_char(uint32_t cp)
{
    return !in_ranges((const ucd_range *)nonword_ranges, FDK_UCD_NONWORD_N, cp);
}

/* a character of the word a stretch covers (the Arabic shaper's
 * categories: letters, marks, numbers, symbols, unassigned) */
bool fdk__is_stretch_word(uint32_t cp)
{
    return in_ranges((const ucd_range *)stretch_word_ranges, FDK_UCD_STRETCH_WORD_N, cp);
}

/* The combining class as the shaper orders marks by it (HarfBuzz's
 * "modified" class): the Hebrew points, the Arabic signs and a few
 * others get classes that put them in the order fonts stack them. */
int fdk__mark_order(uint32_t cp)
{
    /* the Tai Tham sakot and the Tibetan padma follow the vowel marks,
     * the Tibetan tsak -phru precedes the vowel sign u */
    if (cp == 0x1A60 || cp == 0x0FC6)
        return 254;
    if (cp == 0x0F39)
        return 127;
    static const uint8_t hebrew[17] = { 22, 15, 16, 17, 23, 18, 19, 20, 21, 14, 24, 12, 25, 13, 10, 11, 26 };
    static const uint8_t arabic[10] = { 28, 29, 30, 31, 32, 33, 27, 34, 35, 36 };
    int c = ucd_ccc(cp);
    if (c >= 10 && c <= 26)
        return hebrew[c - 10];
    if (c >= 27 && c <= 36)
        return arabic[c - 27];
    if (c == 84)
        return 4; /* Telugu length mark */
    if (c == 91)
        return 5; /* Telugu ai length mark */
    if (c == 103)
        return 3; /* Thai sara u */
    if (c == 130)
        return 132; /* Tibetan sign i after sign u */
    if (c == 132)
        return 131;
    return c;
}

/* The class a mark is positioned by when the font has no mark
 * positioning: the side of its base it goes to (the Unicode values
 * 200 attached below left ... 234 double above), from its ordered
 * class and, for Thai and Lao, the character. The classes of the
 * Hebrew points and the Arabic signs map to above, below, and the
 * corners. */
int fdk__mark_side(uint32_t cp, int order)
{
    if (order >= 200)
        return order;
    /* Thai and Lao need some per-character work */
    if ((cp & ~0xFF) == 0x0E00) {
        if (order == 0) {
            switch (cp) {
            case 0x0E31: case 0x0E34: case 0x0E35: case 0x0E36: case 0x0E37:
            case 0x0E47: case 0x0E4C: case 0x0E4D: case 0x0E4E:
                return 232; /* above right */
            case 0x0EB1: case 0x0EB4: case 0x0EB5: case 0x0EB6: case 0x0EB7:
            case 0x0EBB: case 0x0ECC: case 0x0ECD:
                return 230; /* above */
            case 0x0EBC:
                return 220; /* below */
            default:
                break;
            }
        } else if (cp == 0x0E3A) {
            return 222; /* the Thai virama is below right */
        }
    }
    /* the classes HarfBuzz's modified classes map to (its combining
     * classes are the modified ones: fdk__mark_order) */
    switch (order) {
    /* sheva, the hataf vowels, hiriq, tsere, segol, patah, qamats,
     * qubuts and meteg */
    case 22: case 15: case 16: case 17: case 23: case 18: case 19: case 20: case 21:
    case 24: case 25: return 220; /* below */
    case 13: return 214; /* rafe: attached above */
    case 10: return 232; /* shin dot: above right */
    case 11: case 14: return 228; /* sin dot, holam: above left */
    case 26: return 230; /* point varika: above */
    case 12: break; /* dagesh */
    /* Arabic and Syriac: fathatan, dammatan, fatha, damma, shadda,
     * sukun and the superscript letters above, kasratan and kasra below */
    case 28: case 29: case 31: case 32: case 27: case 34: case 35: case 36: return 230;
    case 30: case 33: return 220;
    case 3: return 222; /* Thai sara u: below right */
    case 107: return 232; /* Thai mai: above right */
    case 118: return 220; /* Lao sign u: below */
    case 122: return 230; /* Lao mai: above */
    case 129: return 220; /* Tibetan sign aa: below */
    case 132: return 230; /* Tibetan sign i: above */
    case 131: return 220; /* Tibetan sign u: below */
    default: break;
    }
    return order;
}

/* ---- full UAX #9 (seventh slice) ------------------------------------ */

/* the Bidi_Class of a code point: the generated table; unassigned code
 * points take the UCD's derived defaults (AL inside the Arabic blocks,
 * R inside Hebrew, L elsewhere) */
int fdk__bidi_class(uint32_t cp)
{
    int lo = 0, hi = FDK_UCD_BIDI_CLASSES_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < bidi_classes[mid].first)
            hi = mid - 1;
        else if (cp > bidi_classes[mid].last)
            lo = mid + 1;
        else
            return bidi_classes[mid].cls;
    }
    if (cp >= 0x0590 && cp <= 0x05FF)
        return FDK_BC_R;
    if ((cp >= 0x0600 && cp <= 0x07BF) || (cp >= 0x08A0 && cp <= 0x08FF)
        || (cp >= 0xFB50 && cp <= 0xFDFF)
        || (cp >= 0xFE70 && cp <= 0xFEFF))
        return FDK_BC_AL;
    return FDK_BC_L;
}

/* the UTF-8 length of a code point */
static int lead_len(uint32_t cp)
{
    return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
}

/* encode a code point as UTF-8; returns the byte length */
static size_t put_utf8(char *dst, uint32_t cp)
{
    if (cp < 0x80) {
        dst[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        dst[0] = (char)(0xC0 | (cp >> 6));
        dst[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = (char)(0xE0 | (cp >> 12));
        dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = (char)(0xF0 | (cp >> 18));
    dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* the mirror glyph of L4: the generated Bidi_Mirroring_Glyph table */
static uint32_t mirror_glyph(uint32_t cp)
{
    int lo = 0, hi = FDK_UCD_BIDI_MIRROR_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < bidi_mirror[mid].from)
            hi = mid - 1;
        else if (cp > bidi_mirror[mid].from)
            lo = mid + 1;
        else
            return bidi_mirror[mid].to;
    }
    return cp;
}

/* the generated bracket rows are anonymous structs of this shape (the
 * first field is the bracket character, the second its partner, the
 * type 'o' opens and 'c' closes) */
typedef struct {
    uint32_t self, partner;
    uint8_t type;
} ucd_bracket;

/* the BD16 pairing data of a bracket character, NULL when none */
static const ucd_bracket *bracket_row(uint32_t cp)
{
    const ucd_bracket *tab = (const ucd_bracket *)bidi_brackets;
    int lo = 0, hi = FDK_UCD_BIDI_BRACKETS_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (cp < tab[mid].self)
            hi = mid - 1;
        else if (cp > tab[mid].self)
            lo = mid + 1;
        else
            return &tab[mid];
    }
    return NULL;
}

/* the strong type a class carries into a context search: L, R (AL is
 * R), or -1 when the class is not strong. With n0 set, the numbers EN
 * and AN count as R too (N0 and N1 look at them that way). The -1
 * matters: L is 0, a valid strong type. */
static int strong_ctx(int cl, int n0)
{
    if (cl == FDK_BC_L)
        return FDK_BC_L;
    if (cl == FDK_BC_R || cl == FDK_BC_AL)
        return FDK_BC_R;
    if (n0 && (cl == FDK_BC_EN || cl == FDK_BC_AN))
        return FDK_BC_R;
    return -1;
}

/* removed by X9: the explicit embeds, overrides and PDF, and BN. They
 * take no part in W/N/I but still move in L2 on their X-pass level. */
static bool bidi_removed(int cl)
{
    return cl == FDK_BC_BN
           || (cl >= FDK_BC_RLE && cl <= FDK_BC_PDF);
}

/* NI (neutral or isolate formatting) for N1/N2 */
static bool bidi_ni(int cl)
{
    return cl == FDK_BC_ON || cl == FDK_BC_WS || cl == FDK_BC_S
           || cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI
           || cl == FDK_BC_PDI;
}

/* the paragraph embedding level (P2/P3): the first strong character
 * wins, isolate contents skipped; with none, LTR (a higher protocol
 * can pass its own base to fdk_bidi_reorder_ex) */
int fdk_bidi_paragraph(const char *utf8)
{
    if (!utf8)
        return 0;
    size_t i = 0;
    int isolates = 0;
    while (utf8[i]) {
        uint32_t cp = fdk_utf8_next(utf8, &i);
        int cl = fdk__bidi_class(cp);
        if (isolates > 0) {
            if (cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI)
                isolates++;
            else if (cl == FDK_BC_PDI)
                isolates--;
            continue;
        }
        if (cl == FDK_BC_L)
            return 0;
        if (cl == FDK_BC_R || cl == FDK_BC_AL)
            return 1;
        if (cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI)
            isolates++;
    }
    return 0;
}

/* one cluster of the reorder: a grapheme (its base and marks) with its
 * byte span, its class (the base's, resolved by the rules) and level */
typedef struct {
    size_t start, end;
    uint32_t lead;
    int grp;              /* the cluster this code point belongs to (the
                           * index of its base): the display reorder keeps
                           * base-first order inside it, the spec reorder
                           * does not (L3 is the renderer's job) */
    uint8_t cls, orig; /* resolved, and the class before the resolution */
    int lvl;
} bidi_cl;

/* write one cluster's bytes; a bracket on an odd level draws as its
 * mirror glyph (L4), which replaces the base while its marks stay */
static size_t emit_cluster(char *out, const char *utf8, const bidi_cl *cl,
                           bool mirror)
{
    size_t clen = cl->end - cl->start;
    if (!mirror) {
        memcpy(out, utf8 + cl->start, clen);
        return clen;
    }
    uint32_t g = cl->lvl % 2 == 1 ? mirror_glyph(cl->lead) : cl->lead;
    if (g == cl->lead) {
        memcpy(out, utf8 + cl->start, clen);
        return clen;
    }
    size_t o = put_utf8(out, g);
    memcpy(out + o, utf8 + cl->start + (size_t)lead_len(cl->lead),
           clen - (size_t)lead_len(cl->lead));
    return o + clen - (size_t)lead_len(cl->lead);
}


/* the full UAX #9 line reorder. base -1 takes the paragraph's own level
 * (P2/P3), 0 and 1 are an explicit base. The output is the input's
 * bytes in visual order, clusters whole, brackets on odd levels drawn
 * as their mirror glyphs (L4). Returns the byte length, 0 on a bad
 * argument or too small a cap. */
/* X1-X10, W, N, I and L1 of UAX #9 over the code points of c: their
 * resolved classes and embedding levels. live gets the indices of the
 * characters the reorder works on (the ones X9 does not remove), m their
 * count; the caller frees live. */
static bool bidi_resolve(bidi_cl *c, int n, int base, int **live_out, int *m_out)
{
    int *live = malloc((size_t)n * sizeof(*live));
    int *run = malloc((size_t)n * sizeof(*run));
    int *sos = malloc((size_t)n * sizeof(*sos));
    int *eos = malloc((size_t)n * sizeof(*eos));
    int *seq = malloc((size_t)n * sizeof(*seq));
    int *pseq = malloc((size_t)n * sizeof(*pseq));
    int *nseqa = malloc((size_t)n * sizeof(*nseqa));
    if (!live || !run || !sos || !eos || !seq || !pseq || !nseqa)
        goto fail;
    /* X1-X8: explicit levels, overrides and isolates. An isolate
     * initiator rides its enclosing level; the removed controls (X9)
     * keep the level of their position for the L2 moves. */
    struct {
        int level, ovrd;
        bool isolate;
    } st[64];
    int depth = 0, level = base, ovrd = -1; /* -1 = a neutral override */
    for (int k = 0; k < n; k++) {
        int cl = c[k].cls;
        if (cl == FDK_BC_RLE || cl == FDK_BC_LRE || cl == FDK_BC_RLO
            || cl == FDK_BC_LRO) {
            /* X2-X5: the next odd level for the R types, the next even
             * one for the L types; an over-deep one is ignored */
            int nl = (cl == FDK_BC_RLE || cl == FDK_BC_RLO)
                         ? (level + 1) | 1
                         : (level + 2) & ~1;
            if (nl <= 125 && depth < 64) {
                st[depth].level = level;
                st[depth].ovrd = ovrd;
                st[depth].isolate = false;
                depth++;
                level = nl;
                /* RLO/LRO override the direction, RLE/LRE do not */
                ovrd = cl == FDK_BC_RLO ? (int)FDK_BC_R
                      : cl == FDK_BC_LRO ? (int)FDK_BC_L
                                         : -1;
            }
            c[k].lvl = level;
        } else if (cl == FDK_BC_PDF) {
            /* X7: closes the nearest embedding; inside an isolate, or
             * with nothing open, it is just ON (no level change) */
            if (depth > 0 && !st[depth - 1].isolate) {
                depth--;
                level = st[depth].level;
                ovrd = st[depth].ovrd;
            }
            c[k].lvl = level;
        } else if (cl == FDK_BC_LRI || cl == FDK_BC_RLI
                   || cl == FDK_BC_FSI) {
            c[k].lvl = level; /* the initiator rides its enclosing level */
            /* X5a-X5c: an override in force retypes the initiator too */
            if (ovrd >= 0)
                c[k].cls = (uint8_t)ovrd;
            int nl = cl == FDK_BC_RLI ? (level + 1) | 1
                                      : (level + 2) & ~1;
            if (cl == FDK_BC_FSI) {
                /* X5c: the content's own first strong (P2/P3, nested
                 * isolates skipped, up to the matching PDI) decides */
                int d = 1;
                for (int q = k + 1; q < n && d > 0; q++) {
                    int cm = c[q].cls;
                    if (cm == FDK_BC_LRI || cm == FDK_BC_RLI
                        || cm == FDK_BC_FSI) {
                        d++;
                    } else if (cm == FDK_BC_PDI) {
                        d--;
                    } else if (d == 1) {
                        int s = strong_ctx(cm, 0);
                        if (s >= 0) {
                            nl = s == FDK_BC_R ? (level + 1) | 1
                                               : (level + 2) & ~1;
                            break;
                        }
                    }
                }
            }
            if (nl <= 125 && depth < 64) {
                st[depth].level = level;
                st[depth].ovrd = ovrd;
                st[depth].isolate = true;
                depth++;
                level = nl;
                ovrd = -1; /* an isolate resets the override */
            }
        } else if (cl == FDK_BC_PDI) {
            /* X6a: pop everything the matching isolate opened (with
             * the embeddings inside it); X6b: unmatched, it is ON */
            while (depth > 0 && !st[depth - 1].isolate)
                depth--;
            if (depth > 0) {
                depth--;
                level = st[depth].level;
                ovrd = st[depth].ovrd;
            }
            c[k].lvl = level;
            if (ovrd >= 0) /* X6a: the enclosing override retypes the PDI */
                c[k].cls = (uint8_t)ovrd;
        } else if (cl == FDK_BC_BN) {
            c[k].lvl = level; /* removed (X9), still moves in L2 */
        } else {
            /* X6: the character takes the embedding level; an override
             * replaces its direction */
            if (ovrd >= 0)
                c[k].cls = (uint8_t)ovrd;
            c[k].lvl = level;
        }
    }

#ifdef FDK_BIDI_DEBUG
    for (int k = 0; k < n; k++)
        fprintf(stderr, "X k=%d cp=%04X cls=%d lvl=%d\n", k, c[k].lead,
                c[k].cls, c[k].lvl);
#endif
    /* the class resolution sees the remaining (non-removed) clusters
     * only, in the live index; the removed ones are transparent */
    int m = 0;
    for (int k = 0; k < n; k++)
        if (!bidi_removed(c[k].cls))
            live[m++] = k;

    /* level runs (BD7): the same explicit level over the characters
     * X9 keeps. run[j] is the live index a run starts at; sos and eos
     * are the types of the surroundings (even level L, odd R; the
     * paragraph at the ends). */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        if (j > 0 && c[live[j - 1]].lvl == c[k].lvl)
            run[j] = run[j - 1];
        else
            run[j] = j;
    }
    /* BD13/BD14: the isolating run sequences. A level run extends
     * forward through its trailing isolate initiator to the run with
     * the matching PDI, and backward through a leading PDI to the run
     * with the matching initiator. The structure follows the characters'
     * original classes: an override may have retyped an initiator or
     * PDI to L or R (X5a-X5c, X6a), which only moves it in N1/N2 and
     * I1/I2 like any retyped character. */
    int *match = malloc((size_t)n * sizeof(*match));
    if (!match) {
        goto fail;
    }
    for (int j = 0; j < m; j++)
        match[j] = -1;
    {
        int st2[64], sp = 0;
        for (int j = 0; j < m; j++) {
            int cl = c[live[j]].orig;
            if (cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI) {
                if (sp < 64)
                    st2[sp++] = j;
            } else if (cl == FDK_BC_PDI) {
                if (sp > 0) {
                    int o = st2[--sp];
                    match[o] = j;
                    match[j] = o;
                }
            }
        }
    }
    {
        int nruns = 0;
        for (int j = 0; j < m; j++)
            if (run[j] + 1 > nruns)
                nruns = run[j] + 1;
        int *first = malloc((size_t)nruns * sizeof(int));
        int *last = malloc((size_t)nruns * sizeof(int));
        int *seqr = malloc((size_t)nruns * sizeof(int));
        int *queue = malloc((size_t)nruns * sizeof(int));
        if (!first || !last || !seqr || !queue) {
            free(first);
            free(last);
            free(seqr);
            free(queue);
            goto fail;
        }
        for (int r = 0; r < nruns; r++) {
            first[r] = last[r] = -1;
            seqr[r] = -1;
        }
        for (int j = 0; j < m; j++) {
            if (first[run[j]] < 0)
                first[run[j]] = j;
            last[run[j]] = j;
        }
        int nseq = 0;
        for (int j = 0; j < m; j++) {
            int r = run[j];
            if (seqr[r] >= 0)
                continue;
            int sid = nseq++;
            int qn = 0;
            queue[qn++] = r;
            seqr[r] = sid;
            for (int qi = 0; qi < qn; qi++) {
                int cur = queue[qi];
                int cl = c[live[last[cur]]].orig;
                if ((cl == FDK_BC_LRI || cl == FDK_BC_RLI
                     || cl == FDK_BC_FSI)
                    && match[last[cur]] >= 0) {
                    int r2 = run[match[last[cur]]];
                    if (seqr[r2] < 0) {
                        seqr[r2] = sid;
                        queue[qn++] = r2;
                    }
                }
                cl = c[live[first[cur]]].orig;
                if (cl == FDK_BC_PDI && match[first[cur]] >= 0) {
                    int r2 = run[match[first[cur]]];
                    if (seqr[r2] < 0) {
                        seqr[r2] = sid;
                        queue[qn++] = r2;
                    }
                }
            }
        }
        for (int j = 0; j < m; j++)
            seq[j] = seqr[run[j]];
        free(first);
        free(last);
        free(seqr);
        free(queue);
        for (int j = 0; j < m; j++) {
            pseq[j] = -1;
            nseqa[j] = -1;
        }
        for (int j = 0; j < m; j++) {
            for (int t = j - 1; t >= 0; t--)
                if (seq[t] == seq[j]) {
                    pseq[j] = t;
                    break;
                }
            for (int t = j + 1; t < m; t++)
                if (seq[t] == seq[j]) {
                    nseqa[j] = t;
                    break;
                }
        }
    }
    /* sos/eos of a sequence (X10): the higher of the levels on either
     * side of the sequence boundary — the first character's level and
     * the level of the character before it in the paragraph (not
     * counting the removed ones), the paragraph level when there is
     * none; likewise at the end, where an isolate initiator without a
     * matching PDI takes the paragraph level. Odd: R, even: L. */
    {
        int nseq = 0;
        for (int j = 0; j < m; j++)
            if (seq[j] + 1 > nseq)
                nseq = seq[j] + 1;
        for (int sid = 0; sid < nseq; sid++) {
            int f = -1, l = -1;
            for (int j = 0; j < m; j++) {
                if (seq[j] != sid)
                    continue;
                if (f < 0)
                    f = j;
                l = j;
            }
            if (f < 0)
                continue;
            int first = live[f], last = live[l];
            int prev_lev = base;
            for (int k = first - 1; k >= 0; k--)
                if (!bidi_removed(c[k].cls)) {
                    prev_lev = c[k].lvl;
                    break;
                }
            int lv = c[first].lvl > prev_lev ? c[first].lvl : prev_lev;
            int sv = lv % 2 ? FDK_BC_R : FDK_BC_L;
            int cl = c[last].orig;
            int next_lev = base;
            if (!(cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI) || match[l] >= 0) {
                for (int k = last + 1; k < n; k++)
                    if (!bidi_removed(c[k].cls)) {
                        next_lev = c[k].lvl;
                        break;
                    }
            }
            lv = c[last].lvl > next_lev ? c[last].lvl : next_lev;
            int ev = lv % 2 ? FDK_BC_R : FDK_BC_L;
            for (int j = 0; j < m; j++) {
                if (seq[j] != sid)
                    continue;
                sos[j] = sv;
                eos[j] = ev;
            }
        }
    }
    free(match);

    /* W1's mark resolution runs after N0 (see below): a mark takes
     * the class its base ended up with — the official vectors count a
     * mark after an N0-resolved bracket pair with the brackets' new
     * direction, and resolving before N0 would pin it to ON */

    /* W2: an EN in an AL context (the last strong since the run
     * start) is an AN; W3: an AL is an R — W2 runs over every EN before
     * any AL turns into an R, or the context would be lost */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        if (c[k].cls != FDK_BC_EN)
            continue;
        int last = sos[j];
        for (int t = pseq[j]; t >= 0; t = pseq[t]) {
            int cm = c[live[t]].cls;
            if (cm == FDK_BC_L || cm == FDK_BC_R || cm == FDK_BC_AL) {
                last = cm;
                break;
            }
        }
        if (last == FDK_BC_AL)
            c[k].cls = FDK_BC_AN;
    }
    for (int j = 0; j < m; j++)
        if (c[live[j]].cls == FDK_BC_AL)
            c[live[j]].cls = FDK_BC_R;
    /* W4: one ES or CS between two of a kind takes that kind */
    for (int j = 1; j < m - 1; j++) {
        int k = live[j];
        int a = c[live[j - 1]].cls, b = c[live[j + 1]].cls;
        if (c[k].cls == FDK_BC_ES && a == FDK_BC_EN && b == FDK_BC_EN)
            c[k].cls = FDK_BC_EN;
        else if (c[k].cls == FDK_BC_CS
                 && ((a == FDK_BC_EN && b == FDK_BC_EN)
                     || (a == FDK_BC_AN && b == FDK_BC_AN)))
            c[k].cls = (uint8_t)a;
    }
    /* W5: an ET run touching an EN becomes EN; W6: the remaining
     * separators are ON */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        if (c[k].cls != FDK_BC_ET && c[k].cls != FDK_BC_ES
            && c[k].cls != FDK_BC_CS)
            continue;
        bool near_en = false;
        if (c[k].cls == FDK_BC_ET) {
            int t = j - 1;
            while (t >= 0 && c[live[t]].cls == FDK_BC_ET)
                t--;
            if (t >= 0 && c[live[t]].cls == FDK_BC_EN)
                near_en = true;
            int u = j + 1;
            while (u < m && c[live[u]].cls == FDK_BC_ET)
                u++;
            if (u < m && c[live[u]].cls == FDK_BC_EN)
                near_en = true;
        }
        c[k].cls = near_en ? FDK_BC_EN : FDK_BC_ON;
    }
    /* W7: an EN in an L context (the last strong since the run start,
     * sos if none) is an L */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        if (c[k].cls != FDK_BC_EN)
            continue;
        int last = sos[j];
        for (int t = pseq[j]; t >= 0; t = pseq[t]) {
            int s = strong_ctx(c[live[t]].cls, 0);
            if (s >= 0) {
                last = s;
                break;
            }
        }
        if (last == FDK_BC_L)
            c[k].cls = FDK_BC_L;
    }

    /* N0: bracket pairs take their context's direction. BD16: the
     * characters of each isolating run sequence in logical order, a
     * stack of 63 openings; a closing bracket pairs with the topmost
     * matching opening (deeper ones are looked at when the top does not
     * match), and the stack is popped through it. */
    {
        struct {
            int j;
            uint32_t lead;
        } bstack[63];
        struct {
            int open, close, e;
        } *pairs = malloc((size_t)(m / 2 + 1) * sizeof *pairs);
        int np = 0;
        int nseq = 0;
        for (int j = 0; j < m; j++)
            if (seq[j] + 1 > nseq)
                nseq = seq[j] + 1;
        for (int sid = 0; pairs && sid < nseq; sid++) {
            int bd = 0;
            bool overflow = false;
            for (int j = 0; j < m; j++) {
                if (seq[j] != sid)
                    continue;
                int k = live[j];
                uint8_t cl = c[k].cls;
                if (overflow)
                    continue;
                const ucd_bracket *row = cl == FDK_BC_ON ? bracket_row(c[k].lead) : NULL;
                if (!row)
                    continue;
                if (row->type == 'o') {
                    if (bd < 63) {
                        bstack[bd].j = j;
                        bstack[bd].lead = c[k].lead;
                        bd++;
                    } else {
                        /* no room: no pairs in the rest of the sequence */
                        overflow = true;
                        np = 0;
                        bd = 0;
                    }
                } else if (row->type == 'c') {
                    int e = bd - 1;
                    while (e >= 0) {
                        uint32_t open_lead = bstack[e].lead;
                        bool eq = open_lead == row->partner;
                        /* U+3008/U+2329 and U+3009/U+232A are canonical
                         * equivalents and pair across */
                        if (!eq && (open_lead == 0x3008 || open_lead == 0x2329) &&
                            (row->partner == 0x3008 || row->partner == 0x2329))
                            eq = true;
                        if (eq) {
                            if (np < m / 2 + 1) {
                                pairs[np].open = bstack[e].j;
                                pairs[np].close = j;
                                pairs[np].e = c[live[bstack[e].j]].lvl % 2 == 0 ? FDK_BC_L
                                                                                   : FDK_BC_R;
                                np++;
                            }
                            bd = e;
                            break;
                        }
                        e--;
                    }
                }
            }
        }
#ifdef FDK_BIDI_DEBUG
        for (int p = 0; p < np; p++)
            fprintf(stderr, "N0 pair open=%d close=%d e=%d\n",
                    pairs[p].open, pairs[p].close, pairs[p].e);
#endif
        /* the pairs were collected innermost-first (a close pairs
         * with the top of the stack); N0 processes them in the logical
         * order of their opening brackets, and the context scans read
         * the classes as earlier pairs of N0 already retyped them */
        for (int a = 0; a < np; a++)
            for (int b = a + 1; b < np; b++)
                if (pairs[b].open < pairs[a].open) {
                    int oo = pairs[a].open, oc = pairs[a].close,
                        oe = pairs[a].e;
                    pairs[a].open = pairs[b].open;
                    pairs[a].close = pairs[b].close;
                    pairs[a].e = pairs[b].e;
                    pairs[b].open = oo;
                    pairs[b].close = oc;
                    pairs[b].e = oe;
                }
        for (int p = 0; p < np; p++) {
            int o = pairs[p].open, q = pairs[p].close, e = pairs[p].e;
            int inside_other = -1; /* L is 0: -1 means "none" */
            bool inside_e = false;
            for (int t = o + 1; t < q; t++) {
                if (seq[t] != seq[o])
                    continue; /* the content of an isolate inside the
                               * pair is another sequence */
                int s = strong_ctx(c[live[t]].cls, 1);
                if (s == e) {
                    inside_e = true;
                    break;
                }
                if (s >= 0 && inside_other < 0)
                    inside_other = s;
            }
            if (inside_e) { /* N0b: the embedding direction inside wins */
                c[live[o]].cls = (uint8_t)e;
                c[live[q]].cls = (uint8_t)e;
                continue;
            }
            if (inside_other < 0)
                continue; /* nothing strong inside: N1/N2 decide */
            /* N0c: the strong type in front of the pair (sos at the
             * run start); N0d: back to the embedding direction */
            int before = sos[o];
            for (int t = pseq[o]; t >= 0; t = pseq[t]) {
                int s = strong_ctx(c[live[t]].cls, 1);
                if (s >= 0) {
                    before = s;
                    break;
                }
            }
            if (before == inside_other) {
                c[live[o]].cls = (uint8_t)before;
                c[live[q]].cls = (uint8_t)before;
            } else {
                c[live[o]].cls = (uint8_t)e;
                c[live[q]].cls = (uint8_t)e;
            }
        }
        free(pairs);
    }

    /* W1 (deferred): every mark takes the class of the nearest
     * preceding non-mark character of its sequence — as the classes
     * stand NOW, after N0's bracket retyping; a leading mark takes
     * sos. The chains of consecutive marks collapse to the same base. */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        if (c[k].cls != FDK_BC_NSM)
            continue;
        int t = pseq[j];
        while (t >= 0 && c[live[t]].cls == FDK_BC_NSM)
            t = pseq[t];
        c[k].cls = t >= 0 ? c[live[t]].cls : (uint8_t)sos[j];
    }

    /* N1: neutrals between strong text of one direction join it (the
     * numbers count as R). N2: the rest takes the embedding direction of
     * its own level. */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        if (!bidi_ni(c[k].cls))
            continue;
        int before = sos[j];
        for (int t = pseq[j]; t >= 0; t = pseq[t]) {
            int s = strong_ctx(c[live[t]].cls, 1);
            if (s >= 0) {
                before = s;
                break;
            }
        }
        int after = eos[j];
        for (int t = nseqa[j]; t >= 0; t = nseqa[t]) {
            int s = strong_ctx(c[live[t]].cls, 1);
            if (s >= 0) {
                after = s;
                break;
            }
        }
#ifdef FDK_BIDI_DEBUG
        if (bidi_ni(c[k].cls))
            fprintf(stderr, "N j=%d cp=%04X cls=%d lvl=%d before=%d after=%d\n",
                    j, c[k].lead, c[k].cls, c[k].lvl, before, after);
#endif
        if (before == after)
            c[k].cls = (uint8_t)before; /* N1 */
        else
            c[k].cls = c[k].lvl % 2 == 0 ? FDK_BC_L : FDK_BC_R; /* N2 */
    }

    /* I1/I2: the implicit levels of the resolved classes (an isolate
     * initiator or PDI retyped by an override or by N1/N2 moves like any
     * other character of that type) */
    for (int j = 0; j < m; j++) {
        int k = live[j];
        int cl = c[k].cls;
        if (c[k].lvl % 2 == 0) {
            if (cl == FDK_BC_R)
                c[k].lvl += 1; /* I1 */
            else if (cl == FDK_BC_EN || cl == FDK_BC_AN)
                c[k].lvl += 2;
        } else if (cl == FDK_BC_L || cl == FDK_BC_EN
                   || cl == FDK_BC_AN) {
            c[k].lvl += 1; /* I2 */
        }
    }

    /* L1: separators, and any whitespace or isolate run in front of
     * one or at the end of the line, take the paragraph level (in the
     * characters' original classes) */
    for (int k = 0; k < n; k++) {
        int o = c[k].orig;
        if (o != FDK_BC_B && o != FDK_BC_S)
            continue;
        c[k].lvl = base;
        for (int t = k - 1; t >= 0; t--) {
            int p = c[t].orig;
            if (p != FDK_BC_WS && p != FDK_BC_LRI && p != FDK_BC_RLI
                && p != FDK_BC_FSI && p != FDK_BC_PDI)
                break;
            c[t].lvl = base;
        }
    }
    for (int k = n - 1; k >= 0; k--) {
        int o = c[k].orig;
        if (o != FDK_BC_WS && o != FDK_BC_LRI && o != FDK_BC_RLI
            && o != FDK_BC_FSI && o != FDK_BC_PDI)
            break;
        c[k].lvl = base;
    }
    free(run);
    free(sos);
    free(eos);
    free(seq);
    free(pseq);
    free(nseqa);
    *live_out = live;
    *m_out = m;
    return true;
fail:
    free(live);
    free(run);
    free(sos);
    free(eos);
    free(seq);
    free(pseq);
    free(nseqa);
    return false;
}

/* The resolved embedding level (UAX #9) of every code point of a
 * paragraph: base 0 or 1, or -1 for the paragraph's own level (the
 * first strong character). A level is odd for right-to-left text. */
/* The paragraph embedding level (P2, P3) of n code points: the first
 * strong character outside isolates decides, LTR without one. */
int fdk__bidi_base(const uint32_t *cps, int n)
{
    int isolates = 0;
    for (int k = 0; cps && k < n; k++) {
        int cl = fdk__bidi_class(cps[k]);
        if (isolates > 0) {
            if (cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI)
                isolates++;
            else if (cl == FDK_BC_PDI)
                isolates--;
            continue;
        }
        if (cl == FDK_BC_L)
            return 0;
        if (cl == FDK_BC_R || cl == FDK_BC_AL)
            return 1;
        if (cl == FDK_BC_LRI || cl == FDK_BC_RLI || cl == FDK_BC_FSI)
            isolates++;
    }
    return 0;
}

bool fdk__bidi_levels(const uint32_t *cps, int n, int base, uint8_t *levels)
{
    if (!cps || !levels || n <= 0)
        return n == 0;
    if (base < 0)
        base = fdk__bidi_base(cps, n);
    bidi_cl *c = malloc((size_t)n * sizeof(*c));
    if (!c)
        return false;
    for (int k = 0; k < n; k++) {
        c[k].lead = cps[k];
        c[k].start = c[k].end = 0;
        c[k].grp = k;
        c[k].cls = c[k].orig = (uint8_t)fdk__bidi_class(cps[k]);
        c[k].lvl = base;
    }
    int *live = NULL, m = 0;
    bool ok = bidi_resolve(c, n, base, &live, &m);
    free(live);
    for (int k = 0; ok && k < n; k++)
        levels[k] = (uint8_t)c[k].lvl;
    free(c);
    return ok;
}

static size_t bidi_core(const char *utf8, char *out, size_t cap, int base,
                        bool display);
size_t fdk_bidi_reorder_ex(const char *utf8, char *out, size_t cap, int base)
{
    return bidi_core(utf8, out, cap, base, false);
}

/* the display reorder: the same algorithm with the combining marks put
 * back after their base inside each cluster (L3), which is what a
 * renderer needs — the conformance orderings leave that out */
size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap)
{
    return bidi_core(utf8, out, cap, 0, true);
}

static size_t bidi_core(const char *utf8, char *out, size_t cap, int base,
                        bool display)
{
    if (!utf8 || !out || cap == 0)
        return 0;
    size_t len = strlen(utf8);
    if (len + 1 > cap)
        return 0;
    if (base < 0)
        base = fdk_bidi_paragraph(utf8);
    if (base != 0 && base != 1)
        return 0;
    if (len == 0) {
        out[0] = '\0';
        return 0;
    }
    bidi_cl *c = malloc(len * sizeof(*c));
    if (!c)
        return 0;
    int n = 0;
    size_t i = 0;
    while (utf8[i] && n < (int)len) {
        /* one entry per CODE POINT: UAX #9 is defined over code
         * points and the conformance vectors count every combining
         * mark separately. grp records the cluster each code point
         * belongs to, so the display reorder can put marks back after
         * their base (L3) while the spec reorder leaves the pure L2
         * order (a mark may precede its base there). */
        int base_cp = n;
        size_t g = i;
        uint32_t glead = fdk_utf8_grapheme_next(utf8, &g);
        (void)glead;
        while (i < g && n < (int)len) {
            size_t probe = i;
            c[n].lead = fdk_utf8_next(utf8, &probe);
            c[n].start = i;
            i = probe;
            c[n].end = i;
            c[n].grp = base_cp;
            c[n].cls = c[n].orig = (uint8_t)fdk__bidi_class(c[n].lead);
            c[n].lvl = base;
            n++;
        }
    }

    int *live = NULL;
    int m = 0;
    if (!bidi_resolve(c, n, base, &live, &m)) {
        free(c);
        return 0;
    }


    /* L2: from the highest level down to the lowest odd one, reverse
     * every contiguous run at that level or higher. The runs are over
     * the live clusters: the X9-removed controls take no part (the
     * conformance orderings leave them out; their placement is
     * unconstrained), so each rides with the live cluster after it.
     * Levels below the lowest odd one never reverse: an even level
     * rides inside an odd one, so the deeper pass already set its order
     * (and with no odd level at all, nothing reverses — Latin in an
     * RTL paragraph reads left to right). */
    int front = -1, rear = -1; /* removed chains with no live slot */
    int *order = fdk__mem_alloc((size_t)(m > 0 ? m : 1), sizeof(*order));
    int *att = fdk__mem_alloc((size_t)(m > 0 ? m : 1), sizeof(*att));
    int *rnext = fdk__mem_alloc((size_t)n, sizeof(*rnext));
    if (!order || !att || !rnext) {
        free(order);
        free(att);
        free(rnext);
        free(c);
        free(live);
        return 0;
    }
    for (int j = 0; j < m; j++) {
        order[j] = j;
        att[j] = -1;
    }
    /* the removed clusters hang on the live cluster after them, in
     * their original order; the ones behind the last live cluster (all
     * of them, when the line is controls only) keep their order at the
     * end (or the front, with no live cluster at all) */
    {
        int pend = -1, tail = -1, j = 0;
        for (int k = 0; k < n; k++)
            rnext[k] = -1;
        for (int k = 0; k < n; k++) {
            if (!bidi_removed(c[k].cls)) {
                att[j] = pend;
                pend = tail = -1;
                j++;
                continue;
            }
            if (pend < 0) {
                pend = k;
            } else {
                rnext[tail] = k;
            }
            tail = k;
        }
        rear = pend;
        if (m == 0) {
            front = pend;
            rear = -1;
        }
    }
    int maxlvl = 0, minodd = 0;
    for (int j = 0; j < m; j++) {
        int lv = c[live[j]].lvl;
        if (lv > maxlvl)
            maxlvl = lv;
        if (lv % 2 == 1 && (minodd == 0 || lv < minodd))
            minodd = lv;
    }
    for (int lv = maxlvl; lv >= minodd && lv >= 1; lv--) {
        int a = 0;
        while (a < m) {
            if (c[live[order[a]]].lvl < lv) {
                a++;
                continue;
            }
            int b = a;
            while (b + 1 < m && c[live[order[b + 1]]].lvl >= lv)
                b++;
            for (int l = a, r = b; l < r; l++, r--) {
                int t = order[l];
                order[l] = order[r];
                order[r] = t;
            }
            a = b + 1;
        }
    }

    if (display) {
        /* L3-lite: inside every cluster the base leads and the marks
         * follow, whatever the reversals did to the order */
        int a = 0;
        while (a < m) {
            int b = a;
            while (b + 1 < m && c[live[order[b + 1]]].grp
                       == c[live[order[a]]].grp)
                b++;
            if (b > a) {
                for (int u = a; u < b; u++)
                    for (int v = a; v < b - (u - a); v++)
                        if (order[v] > order[v + 1]) {
                            int t = order[v];
                            order[v] = order[v + 1];
                            order[v + 1] = t;
                        }
            }
            a = b + 1;
        }
    }

#ifdef FDK_BIDI_DEBUG
    for (int j = 0; j < m; j++)
        fprintf(stderr, "F j=%d cp=%04X cls=%d lvl=%d\n", j, c[live[j]].lead,
                c[live[j]].cls, c[live[j]].lvl);
    for (int t = 0; t < m; t++)
        fprintf(stderr, "O %d\n", live[order[t]]);
#endif
    /* L4: a bracket on an odd level draws as its mirror glyph. The
     * mirror replaces the cluster's base; its marks stay, and the
     * write checks the cap per cluster (a mirror can be longer). */
    size_t olen = 0;
    {
        /* the removed clusters of a line with no live cluster at all,
         * then the live ones with the controls riding them, then the
         * controls behind the last live cluster */
        for (int k = front; k >= 0; k = rnext[k])
            if (olen + c[k].end - c[k].start + 1 <= cap)
                olen += emit_cluster(out + olen, utf8, &c[k], false);
        for (int t = 0; t < m; t++) {
            int j = order[t];
            for (int k = att[j]; k >= 0; k = rnext[k])
                if (olen + c[k].end - c[k].start + 1 <= cap)
                    olen += emit_cluster(out + olen, utf8, &c[k], false);
            if (olen + c[live[j]].end - c[live[j]].start + 4 + 1 > cap) {
                free(order);
                free(att);
                free(rnext);
                free(c);
                free(live);
                return 0;
            }
            olen += emit_cluster(out + olen, utf8, &c[live[j]], true);
        }
        for (int k = rear; k >= 0; k = rnext[k])
            if (olen + c[k].end - c[k].start + 1 <= cap)
                olen += emit_cluster(out + olen, utf8, &c[k], false);
    }
    out[olen] = '\0';
    free(order);
    free(att);
    free(rnext);
    free(c);
    free(live);
    return olen;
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

/* joinable neighbours, looking through transparent marks */
static int prev_join_left(const uint32_t *cps, int idx, int before) {
    for (int j = idx - 1; j >= before; j--) {
        if (arabic_transparent(cps[j]))
            continue;
        return (arabic_join(cps[j]) & 2) != 0;
    }
    return 0;
}
static int next_join_right(const uint32_t *cps, int n, int idx) {
    for (int j = idx + 1; j < n; j++) {
        if (arabic_transparent(cps[j]))
            continue;
        return (arabic_join(cps[j]) & 1) != 0;
    }
    return 0;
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
    uint32_t *cps = fdk__mem_alloc(len + 1, sizeof(uint32_t));
    uint8_t *skip = calloc(len + 2, 1);
    uint32_t *shaped = fdk__mem_alloc(len + 1, sizeof(uint32_t));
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

    for (int i = 0; i < n; i++) {
        if (cps[i] < 0x0600 || cps[i] > 0x06FF || skip[i])
            continue;
        int joins_prev = ((arabic_join(cps[i]) & 1) != 0)
                          && prev_join_left(cps, i, 0);
        int joins_next = ((arabic_join(cps[i]) & 2) != 0)
                          && next_join_right(cps, n, i);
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

/* The canonical decomposition of a code point in one step (the pair it
 * maps to; b is 0 for a single-character mapping): false when it has
 * none. */
bool fdk__decompose_pair(uint32_t cp, uint32_t *a, uint32_t *b)
{
    typedef struct {
        uint32_t cp, a, b;
    } ucd_decomp_pair;
    const ucd_decomp_pair *tab = (const ucd_decomp_pair *)nfd_decomp;
    int lo = 0, hi = FDK_UCD_NFD_DECOMP_N - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (tab[mid].cp == cp) {
            *a = tab[mid].a;
            *b = tab[mid].b;
            return true;
        }
        if (tab[mid].cp < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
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
    /* decomposition expands: check before the multiply */
    if (len > (SIZE_MAX / 4) - 8)
        return 0;
    size_t max_cp = len * 4 + 8;
    uint32_t *work = fdk__mem_alloc(max_cp, sizeof(uint32_t));
    if (!work)
        return 0;
    /* pass 1: fully decompose each code point */
    int n = 0;
    for (size_t i = 0; i < len;) {
        uint32_t cp = fdk_utf8_next(utf8, &i);
        uint32_t d[8];
        int dn = ucd_decompose(cp, d, 8);
        if (dn <= 0 || (size_t)n + (size_t)dn > max_cp
            || (size_t)n + (size_t)dn > (size_t)INT_MAX - 1) {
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
    return fdk__is_combining(cp) || (cp >= 0x200B && cp <= 0x200F)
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
    uint32_t *cps = fdk__mem_alloc(len + 1, sizeof(uint32_t));
    int max_out = (int)len * 3 + 8;
    uint32_t *work = fdk__mem_alloc((size_t)max_out, sizeof(uint32_t));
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
    uint32_t *cps = fdk__mem_alloc(len + 1, sizeof(uint32_t));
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

