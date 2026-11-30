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
    int a = 0;
    while (a < n) {
        if (!fdk_utf8_is_rtl(lead[a])) {
            a++;
            continue;
        }
        int b = a;
        while (b < n && fdk_utf8_is_rtl(lead[b]))
            b++;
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
        memcpy(out + o, utf8 + start[k], end[k] - start[k]);
        o += end[k] - start[k];
    }
    out[o] = '\0';
    free(start);
    free(end);
    free(lead);
    return o;
}
