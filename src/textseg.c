/*
 * textseg.c — Unicode text segmentation over UTF-8: extended grapheme
 * cluster boundaries and word boundaries (UAX #29), line break
 * opportunities (UAX #14) and script runs (UAX #24). The tables come
 * from the Unicode 16.0.0 character database (tools/gen_textseg.py).
 *
 * A string is first analysed into one record per character (code point,
 * byte offset, classes); the boundary decisions then read the records
 * around a position. The public predicates analyse the string they are
 * asked about; a layout engine analyses once and asks about every
 * position. An invalid byte and an unpaired surrogate are each one
 * character of their own.
 */
#include "fdk_internal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "textseg_tables.inc"

/* Decode one character at *p (bounded by end). Invalid encodings and
 * surrogates become U+FFFD one byte at a time. */
static uint32_t seg_next(const char **p, const char *end)
{
    const unsigned char *s = (const unsigned char *)*p;
    if (s >= (const unsigned char *)end)
        return 0;
    unsigned c = s[0];
    if (c < 0x80) {
        *p = (const char *)(s + 1);
        return c;
    }
    int n = c >= 0xF0 && c <= 0xF4 ? 4 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xC2 && c <= 0xDF ? 2 : 0;
    if (!n || s + n > (const unsigned char *)end) {
        *p = (const char *)(s + 1);
        return 0xFFFD;
    }
    uint32_t cp = c & (0xFF >> (n + 1));
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *p = (const char *)(s + 1);
            return 0xFFFD;
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
        *p = (const char *)(s + 1);
        return 0xFFFD;
    }
    *p = (const char *)(s + n);
    return cp;
}

static int lookup8(const fdk_seg_range8 *t, int n, uint32_t cp)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cp < t[mid].lo)
            hi = mid - 1;
        else if (cp > t[mid].hi)
            lo = mid + 1;
        else
            return t[mid].v;
    }
    return -1;
}

static int lookup16(const fdk_seg_range16 *t, int n, uint32_t cp)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cp < t[mid].lo)
            hi = mid - 1;
        else if (cp > t[mid].hi)
            lo = mid + 1;
        else
            return t[mid].v;
    }
    return -1;
}

static int lb_raw(uint32_t cp)
{
    int v = lookup8(fdk_lb_ranges, (int)FDK_LB_RANGES_N, cp);
    return v < 0 ? FDK_LB_XX : v;
}

static int gcb_of(uint32_t cp, int flags)
{
    int v = lookup8(fdk_gcb_ranges, (int)FDK_GCB_RANGES_N, cp);
    if (v < 0)
        return (flags & FDK_SEG_EXTPICT) ? FDK_GCB_EXTPICT : FDK_GCB_OTHER;
    return v;
}

static int wb_of(uint32_t cp)
{
    int v = lookup8(fdk_wb_ranges, (int)FDK_WB_RANGES_N, cp);
    return v < 0 ? FDK_WB_OTHER : v;
}

static int incb_of(uint32_t cp)
{
    int v = lookup8(fdk_incb_ranges, (int)FDK_INCB_RANGES_N, cp);
    return v < 0 ? 0 : v;
}

static int flag_bits(uint32_t cp)
{
    int v = lookup8(fdk_textseg_flag_ranges, (int)FDK_TEXTSEG_FLAG_RANGES_N, cp);
    return v < 0 ? 0 : v;
}

/* ---- Analysis ---------------------------------------------------------- */
static int script_of(uint32_t cp)
{
    int v = lookup16(fdk_script_ranges, (int)FDK_SCRIPT_RANGES_N, cp);
    return v < 0 ? FDK_SCRIPT_COMMON : v;
}


/* Fill the records of a string: the classes after LB 1 (AI, SG, XX →
 * AL; SA → CM for a mark, else AL; CJ → NS, or ID with the Chinese
 * tailoring) and LB 9/10 (a mark or ZWJ joins its base's class; after
 * a space, a hard break, ZW or at the start it is AL, kept as its own
 * record). Returns the character count, or -1 when the buffer is too
 * small. */
int fdk__seg_analyze(const char *utf8, int len, int flags, fdk_seg_char *out, int cap)
{
    const char *p = utf8, *end = utf8 + len;
    int n = 0;
    while (p < end) {
        const char *start = p;
        uint32_t cp = seg_next(&p, end);
        fdk_seg_char c;
        memset(&c, 0, sizeof c);
        c.cp = cp;
        c.off = (int)(start - utf8);
        c.len = (uint8_t)(p - start);
        c.flags = (uint8_t)flag_bits(cp);
        c.script = (uint16_t)script_of(cp);
        int raw = lb_raw(cp);
        c.raw = (uint8_t)raw;
        int cls = raw;
        switch (raw) {
        case FDK_LB_AI:
        case FDK_LB_SG:
        case FDK_LB_XX:
            cls = FDK_LB_AL;
            break;
        case FDK_LB_SA:
            cls = (c.flags & FDK_SEG_MARK) ? FDK_LB_CM : FDK_LB_AL;
            break;
        case FDK_LB_CJ:
            cls = (flags & FDK_LINE_BREAK_CHINESE) ? FDK_LB_ID : FDK_LB_NS;
            break;
        case FDK_LB_CM:
        case FDK_LB_ZWJ:
            /* resolved below, once the base is known */
            break;
        default:
            break;
        }
        if (raw == FDK_LB_CM || raw == FDK_LB_ZWJ) {
            int base = n > 0 ? out[n - 1].lb : FDK_LB_AL;
            bool joined = n > 0 && base != FDK_LB_BK && base != FDK_LB_CR && base != FDK_LB_LF &&
                          base != FDK_LB_NL && base != FDK_LB_SP && base != FDK_LB_ZW;
            cls = joined ? base : FDK_LB_AL;
            c.merged = joined;
        }
        c.lb = (uint8_t)cls;
        c.gcb = (uint8_t)gcb_of(cp, c.flags);
        c.wb = (uint8_t)wb_of(cp);
        if (n < cap)
            out[n] = c;
        n++;
    }
    return n <= cap ? n : -1;
}

bool fdk__seg_letter(uint8_t lb)
{
    return lb == FDK_LB_AL || lb == FDK_LB_HL;
}

bool fdk__seg_digit(uint8_t lb)
{
    return lb == FDK_LB_NU;
}

/* ---- Line breaks (UAX #14) --------------------------------------------- */

static bool lb_in(int c, int a, int b)
{
    return c == a || c == b;
}

static bool lb_jamo(int c)
{
    return c == FDK_LB_JL || c == FDK_LB_JV || c == FDK_LB_JT || c == FDK_LB_H2 ||
           c == FDK_LB_H3;
}

/* the base of the combining sequence ending at record i: the last
 * record before or at i that is not a joined mark (LB 9) */
static int lb_base(const fdk_seg_char *ch, int i)
{
    while (i >= 0 && ch[i].merged)
        i--;
    return i;
}

/* the base record before a run of spaces (LB 8, 14, 15a, 16, 17) */
static int lb_before_spaces(const fdk_seg_char *ch, int i)
{
    while (i >= 0 && ch[i].lb == FDK_LB_SP)
        i--;
    return lb_base(ch, i);
}

/* NU (SY|IS)* ending at i, or -1 */
static int lb_number_end(const fdk_seg_char *ch, int i)
{
    while (i >= 0 && (ch[i].lb == FDK_LB_SY || ch[i].lb == FDK_LB_IS))
        i--;
    return i >= 0 && ch[i].lb == FDK_LB_NU ? i : -1;
}

static bool lb_east_asian(const fdk_seg_char *c)
{
    return c && (c->flags & FDK_SEG_WIDE) != 0;
}

/* Is a break allowed before record i? (LB 2: never at the start.) */
bool fdk__lb_break_before(const fdk_seg_char *ch, int n, int i)
{
    if (i <= 0)
        return false;
    int a = i - 1, b = i;
    int A = ch[a].lb, B = ch[b].lb;
    /* LB 9: a mark or ZWJ joined to its base never breaks from it */
    if (ch[b].merged)
        return false;
    /* LB 4, LB 5: hard breaks */
    if (A == FDK_LB_BK || A == FDK_LB_NL || A == FDK_LB_LF)
        return true;
    if (A == FDK_LB_CR)
        return B != FDK_LB_LF;
    /* LB 6 */
    if (B == FDK_LB_BK || B == FDK_LB_CR || B == FDK_LB_LF || B == FDK_LB_NL)
        return false;
    /* LB 7 */
    if (B == FDK_LB_SP || B == FDK_LB_ZW)
        return false;
    /* LB 8: ZW SP* ÷ */
    int p = lb_before_spaces(ch, a); /* the base before the spaces, or -1 */
    bool spaced = A == FDK_LB_SP;
    if (A == FDK_LB_ZW || (spaced && p >= 0 && ch[p].lb == FDK_LB_ZW))
        return true;
    /* LB 8a: ZWJ × */
    if (ch[a].raw == FDK_LB_ZWJ)
        return false;
    /* LB 11 */
    if (B == FDK_LB_WJ || A == FDK_LB_WJ)
        return false;
    /* LB 12, LB 12a */
    if (A == FDK_LB_GL)
        return false;
    if (B == FDK_LB_GL && !lb_in(A, FDK_LB_SP, FDK_LB_BA) && A != FDK_LB_HY)
        return false;
    /* LB 13 */
    if (lb_in(B, FDK_LB_CL, FDK_LB_CP) || lb_in(B, FDK_LB_EX, FDK_LB_SY))
        return false;
    /* LB 14: OP SP* × */
    if (A == FDK_LB_OP || (spaced && p >= 0 && ch[p].lb == FDK_LB_OP))
        return false;
    /* LB 15a: (sot|BK|CR|LF|NL|OP|QU|GL|SP|ZW) [Pi&QU] SP* × */
    {
        int q = spaced ? p : a;
        if (q >= 0 && ch[q].lb == FDK_LB_QU && (ch[q].flags & FDK_SEG_PI)) {
            int before = q - 1;
            if (before < 0 || lb_in(ch[before].lb, FDK_LB_BK, FDK_LB_CR) ||
                lb_in(ch[before].lb, FDK_LB_LF, FDK_LB_NL) ||
                lb_in(ch[before].lb, FDK_LB_OP, FDK_LB_QU) ||
                lb_in(ch[before].lb, FDK_LB_GL, FDK_LB_SP) || ch[before].lb == FDK_LB_ZW)
                return false;
        }
    }
    /* LB 15b: × [Pf&QU] ( SP | GL | WJ | CL | QU | CP | EX | IS | SY |
     * BK | CR | LF | NL | ZW | eot) */
    if (B == FDK_LB_QU && (ch[b].flags & FDK_SEG_PF)) {
        int after = b + 1;
        if (after >= n || lb_in(ch[after].lb, FDK_LB_SP, FDK_LB_GL) ||
            lb_in(ch[after].lb, FDK_LB_WJ, FDK_LB_CL) ||
            lb_in(ch[after].lb, FDK_LB_QU, FDK_LB_CP) ||
            lb_in(ch[after].lb, FDK_LB_EX, FDK_LB_IS) ||
            lb_in(ch[after].lb, FDK_LB_SY, FDK_LB_BK) ||
            lb_in(ch[after].lb, FDK_LB_CR, FDK_LB_LF) ||
            lb_in(ch[after].lb, FDK_LB_NL, FDK_LB_ZW))
            return false;
    }
    /* LB 15c: SP ÷ IS NU */
    if (A == FDK_LB_SP && B == FDK_LB_IS && b + 1 < n && ch[b + 1].lb == FDK_LB_NU)
        return true;
    /* LB 15d: × IS */
    if (B == FDK_LB_IS)
        return false;
    /* LB 16: (CL|CP) SP* × NS */
    if (B == FDK_LB_NS && (lb_in(A, FDK_LB_CL, FDK_LB_CP) ||
                           (spaced && p >= 0 && lb_in(ch[p].lb, FDK_LB_CL, FDK_LB_CP))))
        return false;
    /* LB 17: B2 SP* × B2 */
    if (B == FDK_LB_B2 && (A == FDK_LB_B2 || (spaced && p >= 0 && ch[p].lb == FDK_LB_B2)))
        return false;
    /* LB 18: SP ÷ */
    if (A == FDK_LB_SP)
        return true;
    /* LB 19: × [QU-Pi], [QU-Pf] × */
    if (B == FDK_LB_QU && !(ch[b].flags & FDK_SEG_PI))
        return false;
    if (A == FDK_LB_QU && !(ch[a].flags & FDK_SEG_PF))
        return false;
    /* LB 19a: quotes between non-East-Asian characters do not break */
    if (B == FDK_LB_QU && (!lb_east_asian(&ch[a]) || !lb_east_asian(b + 1 < n ? &ch[b + 1] : NULL)))
        return false;
    if (A == FDK_LB_QU && (!lb_east_asian(&ch[b]) || !lb_east_asian(a > 0 ? &ch[a - 1] : NULL)))
        return false;
    /* LB 20 */
    if (B == FDK_LB_CB || A == FDK_LB_CB)
        return true;
    /* LB 20a: (sot|BK|CR|LF|NL|SP|ZW|CB|GL) (HY|U+2010) × AL */
    int base = lb_base(ch, a);
    if (B == FDK_LB_AL && (A == FDK_LB_HY || ch[base].cp == 0x2010)) {
        int before = base - 1;
        if (before < 0 || lb_in(ch[before].lb, FDK_LB_BK, FDK_LB_CR) ||
            lb_in(ch[before].lb, FDK_LB_LF, FDK_LB_NL) ||
            lb_in(ch[before].lb, FDK_LB_SP, FDK_LB_ZW) ||
            lb_in(ch[before].lb, FDK_LB_CB, FDK_LB_GL))
            return false;
    }
    /* LB 21 */
    if (lb_in(B, FDK_LB_BA, FDK_LB_HY) || B == FDK_LB_NS || A == FDK_LB_BB)
        return false;
    /* LB 21a: HL (HY | BA-not-East-Asian) × [^HL] */
    if (B != FDK_LB_HL && (A == FDK_LB_HY || (A == FDK_LB_BA && !lb_east_asian(&ch[base]))) &&
        base > 0 && ch[base - 1].lb == FDK_LB_HL)
        return false;
    /* LB 21b */
    if (A == FDK_LB_SY && B == FDK_LB_HL)
        return false;
    /* LB 22 */
    if (B == FDK_LB_IN)
        return false;
    /* LB 23 */
    if ((lb_in(A, FDK_LB_AL, FDK_LB_HL) && B == FDK_LB_NU) ||
        (A == FDK_LB_NU && lb_in(B, FDK_LB_AL, FDK_LB_HL)))
        return false;
    /* LB 23a */
    if ((A == FDK_LB_PR && (lb_in(B, FDK_LB_ID, FDK_LB_EB) || B == FDK_LB_EM)) ||
        ((lb_in(A, FDK_LB_ID, FDK_LB_EB) || A == FDK_LB_EM) && B == FDK_LB_PO))
        return false;
    /* LB 24 */
    if ((lb_in(A, FDK_LB_PR, FDK_LB_PO) && lb_in(B, FDK_LB_AL, FDK_LB_HL)) ||
        (lb_in(A, FDK_LB_AL, FDK_LB_HL) && lb_in(B, FDK_LB_PR, FDK_LB_PO)))
        return false;
    /* LB 25: numbers */
    if (B == FDK_LB_NU) {
        if (lb_in(A, FDK_LB_HY, FDK_LB_IS) || lb_in(A, FDK_LB_PO, FDK_LB_PR))
            return false;
        if (A == FDK_LB_OP && a > 0 && lb_in(ch[a - 1].lb, FDK_LB_PO, FDK_LB_PR))
            return false;
        if (A == FDK_LB_IS && a > 1 && ch[a - 1].lb == FDK_LB_OP &&
            lb_in(ch[a - 2].lb, FDK_LB_PO, FDK_LB_PR))
            return false;
        if (lb_number_end(ch, a) >= 0)
            return false;
    }
    if (lb_in(B, FDK_LB_PO, FDK_LB_PR)) {
        int e = lb_in(A, FDK_LB_CL, FDK_LB_CP) ? a - 1 : a;
        if (lb_number_end(ch, e) >= 0)
            return false;
    }
    /* LB 25: (PR|PO) × OP (IS)? NU */
    if (B == FDK_LB_OP && lb_in(A, FDK_LB_PR, FDK_LB_PO) && b + 1 < n) {
        int k = ch[b + 1].lb == FDK_LB_IS ? b + 2 : b + 1;
        if (k < n && ch[k].lb == FDK_LB_NU)
            return false;
    }
    /* LB 26 */
    if ((A == FDK_LB_JL && (lb_in(B, FDK_LB_JL, FDK_LB_JV) || lb_in(B, FDK_LB_H2, FDK_LB_H3))) ||
        (lb_in(A, FDK_LB_JV, FDK_LB_H2) && lb_in(B, FDK_LB_JV, FDK_LB_JT)) ||
        (lb_in(A, FDK_LB_JT, FDK_LB_H3) && B == FDK_LB_JT))
        return false;
    /* LB 27 */
    if (lb_jamo(A) && B == FDK_LB_PO)
        return false;
    if (A == FDK_LB_PR && lb_jamo(B))
        return false;
    /* LB 28 */
    if (lb_in(A, FDK_LB_AL, FDK_LB_HL) && lb_in(B, FDK_LB_AL, FDK_LB_HL))
        return false;
    /* LB 28a: Brahmic orthographic syllables */
    {
        bool a_aks = A == FDK_LB_AK || A == FDK_LB_AS || ch[base].cp == 0x25CC;
        bool b_aks = B == FDK_LB_AK || B == FDK_LB_AS || ch[b].cp == 0x25CC;
        if (A == FDK_LB_AP && b_aks)
            return false;
        if (a_aks && lb_in(B, FDK_LB_VF, FDK_LB_VI))
            return false;
        int prev = lb_base(ch, base - 1);
        if (A == FDK_LB_VI && b_aks && prev >= 0 &&
            (lb_in(ch[prev].lb, FDK_LB_AK, FDK_LB_AS) || ch[prev].cp == 0x25CC))
            return false;
        if (a_aks && b_aks && b + 1 < n && ch[b + 1].lb == FDK_LB_VF)
            return false;
    }
    /* LB 29 */
    if (A == FDK_LB_IS && lb_in(B, FDK_LB_AL, FDK_LB_HL))
        return false;
    /* LB 30 */
    if (lb_in(A, FDK_LB_AL, FDK_LB_HL) || A == FDK_LB_NU) {
        if (B == FDK_LB_OP && !lb_east_asian(&ch[b]))
            return false;
    }
    if (A == FDK_LB_CP && !lb_east_asian(&ch[base]) &&
        (lb_in(B, FDK_LB_AL, FDK_LB_HL) || B == FDK_LB_NU))
        return false;
    /* LB 30a: RI × RI with an odd number of regional indicators before */
    if (B == FDK_LB_RI) {
        int count = 0;
        for (int j = lb_base(ch, a); j >= 0 && ch[j].lb == FDK_LB_RI; j = lb_base(ch, j - 1))
            count++;
        if (count & 1)
            return false;
    }
    /* LB 30b: EB × EM, [ExtPict & Cn] × EM */
    if (B == FDK_LB_EM && (A == FDK_LB_EB ||
                           ((ch[base].flags & (FDK_SEG_EXTPICT | FDK_SEG_UNASSIGNED)) ==
                            (FDK_SEG_EXTPICT | FDK_SEG_UNASSIGNED))))
        return false;
    /* LB 31 */
    return true;
}

/* ---- Grapheme clusters (UAX #29) --------------------------------------- */

static bool gcb_hangul(int before, int after)
{
    switch (before) {
    case FDK_GCB_L:
        return after == FDK_GCB_L || after == FDK_GCB_V || after == FDK_GCB_LV ||
               after == FDK_GCB_LVT;
    case FDK_GCB_LV:
    case FDK_GCB_V:
        return after == FDK_GCB_V || after == FDK_GCB_T;
    case FDK_GCB_LVT:
    case FDK_GCB_T:
        return after == FDK_GCB_T;
    }
    return false;
}

/* GB9c: Consonant (Extend|Linker)* Linker (Extend|Linker)* × Consonant */
static bool gcb_incb_link(const fdk_seg_char *ch, int i)
{
    int q = i - 1;
    while (q >= 0 && (incb_of(ch[q].cp) & 1))
        q--;
    if (q < 0 || !(incb_of(ch[q].cp) & 2))
        return false;
    q--;
    while (q >= 0 && (incb_of(ch[q].cp) & 3))
        q--;
    return q >= 0 && (incb_of(ch[q].cp) & 4) != 0;
}

/* GB11: ExtPict Extend* ZWJ × ExtPict */
static bool gcb_emoji_zwj(const fdk_seg_char *ch, int i)
{
    int q = i - 1;
    if (q < 0 || ch[q].gcb != FDK_GCB_ZWJ)
        return false;
    q--;
    while (q >= 0 && ch[q].gcb == FDK_GCB_EXTEND)
        q--;
    return q >= 0 && ch[q].gcb == FDK_GCB_EXTPICT;
}

/* GB12, GB13: an odd number of regional indicators before the break */
static bool gcb_ri_pair(const fdk_seg_char *ch, int i)
{
    int count = 0;
    for (int q = i - 1; q >= 0 && ch[q].gcb == FDK_GCB_REGIONAL_INDICATOR; q--)
        count++;
    return count & 1;
}

/* Is there a grapheme cluster boundary before record i? */
bool fdk__gcb_break_before(const fdk_seg_char *ch, int n, int i)
{
    (void)n;
    if (i <= 0)
        return false;
    int a = ch[i - 1].gcb, b = ch[i].gcb;
    if (a == FDK_GCB_CR && b == FDK_GCB_LF)
        return false; /* GB3 */
    if (a == FDK_GCB_CR || a == FDK_GCB_LF || a == FDK_GCB_CONTROL)
        return true; /* GB4 */
    if (b == FDK_GCB_CR || b == FDK_GCB_LF || b == FDK_GCB_CONTROL)
        return true; /* GB5 */
    if (gcb_hangul(a, b))
        return false; /* GB6, GB7, GB8 */
    if (b == FDK_GCB_EXTEND || b == FDK_GCB_ZWJ || b == FDK_GCB_SPACINGMARK)
        return false; /* GB9, GB9a */
    if (a == FDK_GCB_PREPEND)
        return false; /* GB9b */
    if ((incb_of(ch[i].cp) & 4) && gcb_incb_link(ch, i))
        return false; /* GB9c */
    if (b == FDK_GCB_EXTPICT && gcb_emoji_zwj(ch, i))
        return false; /* GB11 */
    if (b == FDK_GCB_REGIONAL_INDICATOR && gcb_ri_pair(ch, i))
        return false; /* GB12, GB13 */
    return true; /* GB999 */
}

/* ---- Word boundaries (UAX #29) ----------------------------------------- */

static bool wb_ignorable(int c)
{
    return c == FDK_WB_EXTEND || c == FDK_WB_FORMAT || c == FDK_WB_ZWJ;
}

static bool wb_ah(int c)
{
    return c == FDK_WB_ALETTER || c == FDK_WB_HEBREW_LETTER;
}

static bool wb_midnumletq(int c)
{
    return c == FDK_WB_MIDNUMLET || c == FDK_WB_SINGLE_QUOTE;
}

static bool wb_newline(int c)
{
    return c == FDK_WB_CR || c == FDK_WB_LF || c == FDK_WB_NEWLINE;
}

/* the next record after i that WB4 does not ignore, or n */
static int wb_next(const fdk_seg_char *ch, int n, int i)
{
    int j = i + 1;
    while (j < n && wb_ignorable(ch[j].wb))
        j++;
    return j;
}

/* the previous record before i that WB4 does not ignore, or -1 */
static int wb_prev(const fdk_seg_char *ch, int i)
{
    int j = i - 1;
    while (j >= 0 && wb_ignorable(ch[j].wb))
        j--;
    return j;
}

static int wb_class(const fdk_seg_char *ch, int n, int i)
{
    return i >= 0 && i < n ? ch[i].wb : FDK_WB_OTHER;
}

/* Is there a word boundary before record i? */
bool fdk__wb_break_before(const fdk_seg_char *ch, int n, int i)
{
    if (i <= 0)
        return false;
    int ai = i;
    while (ai < n && wb_ignorable(ch[ai].wb) && !wb_newline(ch[ai - 1].wb))
        ai++;
    /* WB4: an Extend, Format or ZWJ after any character but a newline
     * is ignored, so nothing breaks before it */
    if (wb_ignorable(ch[i].wb) && !wb_newline(ch[i - 1].wb))
        return false;
    int bi = i - 1;
    while (bi > 0 && wb_ignorable(ch[bi].wb) && !wb_newline(ch[bi - 1].wb))
        bi--;
    int A = ai < n ? ch[ai].wb : FDK_WB_OTHER; /* eot: no rule matches */
    int B = bi >= 0 ? ch[bi].wb : FDK_WB_OTHER;
    if (ch[i - 1].wb == FDK_WB_ZWJ && ai < n && (ch[ai].flags & FDK_SEG_EXTPICT))
        return false; /* WB3c */
    if (B == FDK_WB_CR && A == FDK_WB_LF)
        return false; /* WB3 */
    if (lb_in(B, FDK_WB_CR, FDK_WB_LF) || B == FDK_WB_NEWLINE)
        return true; /* WB3a */
    if (lb_in(A, FDK_WB_CR, FDK_WB_LF) || A == FDK_WB_NEWLINE)
        return true; /* WB3b */
    if (B == FDK_WB_WSEGSPACE && A == FDK_WB_WSEGSPACE && bi == i - 1)
        return false; /* WB3d */
    if (wb_ah(B) && wb_ah(A))
        return false; /* WB5 */
    int bn = wb_class(ch, n, wb_next(ch, n, ai));
    int bp = wb_class(ch, n, wb_prev(ch, bi));
    if (wb_ah(B) && (A == FDK_WB_MIDLETTER || wb_midnumletq(A)) && wb_ah(bn))
        return false; /* WB6 */
    if ((B == FDK_WB_MIDLETTER || wb_midnumletq(B)) && wb_ah(A) && wb_ah(bp))
        return false; /* WB7 */
    if (B == FDK_WB_HEBREW_LETTER && A == FDK_WB_SINGLE_QUOTE)
        return false; /* WB7a */
    if (B == FDK_WB_HEBREW_LETTER && A == FDK_WB_DOUBLE_QUOTE && bn == FDK_WB_HEBREW_LETTER)
        return false; /* WB7b */
    if (B == FDK_WB_DOUBLE_QUOTE && A == FDK_WB_HEBREW_LETTER && bp == FDK_WB_HEBREW_LETTER)
        return false; /* WB7c */
    if (B == FDK_WB_NUMERIC && A == FDK_WB_NUMERIC)
        return false; /* WB8 */
    if (wb_ah(B) && A == FDK_WB_NUMERIC)
        return false; /* WB9 */
    if (B == FDK_WB_NUMERIC && wb_ah(A))
        return false; /* WB10 */
    if ((B == FDK_WB_MIDNUM || wb_midnumletq(B)) && A == FDK_WB_NUMERIC && bp == FDK_WB_NUMERIC)
        return false; /* WB11 */
    if (B == FDK_WB_NUMERIC && (A == FDK_WB_MIDNUM || wb_midnumletq(A)) && bn == FDK_WB_NUMERIC)
        return false; /* WB12 */
    if (B == FDK_WB_KATAKANA && A == FDK_WB_KATAKANA)
        return false; /* WB13 */
    if ((wb_ah(B) || B == FDK_WB_NUMERIC || B == FDK_WB_KATAKANA || B == FDK_WB_EXTENDNUMLET) &&
        A == FDK_WB_EXTENDNUMLET)
        return false; /* WB13a */
    if (B == FDK_WB_EXTENDNUMLET && (wb_ah(A) || A == FDK_WB_NUMERIC || A == FDK_WB_KATAKANA))
        return false; /* WB13b */
    if (A == FDK_WB_REGIONAL_INDICATOR) {
        int count = 0;
        for (int q = bi; q >= 0 && ch[q].wb == FDK_WB_REGIONAL_INDICATOR;
             q = wb_prev(ch, q))
            count++;
        if (count & 1)
            return false; /* WB15, WB16 */
    }
    return true; /* WB999 */
}

/* ---- Scripts (UAX #24) ----------------------------------------------- */

static bool specific(int script)
{
    return script != FDK_SCRIPT_COMMON && script != FDK_SCRIPT_INHERITED;
}


/* ---- Public API -------------------------------------------------------- */

/* Analyse a string into a heap buffer (NULL when out of memory). */
static fdk_seg_char *analyze(const char *utf8, int len, int flags, int *count)
{
    int cap = len + 1;
    fdk_seg_char *ch = malloc((size_t)cap * sizeof *ch);
    if (!ch)
        return NULL;
    int n = fdk__seg_analyze(utf8, len, flags, ch, cap);
    if (n < 0) {
        free(ch);
        return NULL;
    }
    *count = n;
    return ch;
}

/* the record starting at byte `at`, or -1 (a byte inside a character) */
static int record_at(const fdk_seg_char *ch, int n, int at)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (at < ch[mid].off)
            hi = mid - 1;
        else if (at >= ch[mid].off + ch[mid].len)
            lo = mid + 1;
        else
            return at == ch[mid].off ? mid : -1;
    }
    return -1;
}

bool fdk_utf8_grapheme_boundary(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at < 0 || at > len)
        return false;
    if (at == 0 || at == len)
        return true;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, 0, &n);
    if (!ch)
        return false;
    int i = record_at(ch, n, at);
    bool r = i > 0 ? fdk__gcb_break_before(ch, n, i) : false;
    free(ch);
    return r;
}

typedef bool (*seg_boundary_fn)(const fdk_seg_char *, int, int);

static int step(const char *utf8, int len, int at, int flags, seg_boundary_fn boundary)
{
    int n;
    fdk_seg_char *ch = analyze(utf8, len, flags, &n);
    if (!ch)
        return -1;
    int i = record_at(ch, n, at);
    int r = -1;
    if (i >= 0 && i < n)
        for (int j = i + 1; j <= n; j++)
            if (j == n || boundary(ch, n, j)) {
                r = j == n ? len : ch[j].off;
                break;
            }
    free(ch);
    return r;
}

bool fdk_utf8_word_boundary(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at < 0 || at > len)
        return false;
    if (at == 0 || at == len)
        return true;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, 0, &n);
    if (!ch)
        return false;
    int i = record_at(ch, n, at);
    bool r = i > 0 ? fdk__wb_break_before(ch, n, i) : false;
    free(ch);
    return r;
}

bool fdk_utf8_line_break_boundary(const char *utf8, int len, int at, int flags)
{
    if (!utf8 || len < 0 || at < 0 || at > len)
        return false;
    if (at == 0)
        return false;
    if (at == len)
        return true;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, flags, &n);
    if (!ch)
        return false;
    int i = record_at(ch, n, at);
    bool r = i > 0 ? fdk__lb_break_before(ch, n, i) : false;
    free(ch);
    return r;
}

int fdk_utf8_next_grapheme(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at < 0 || at >= len)
        return -1;
    return step(utf8, len, at, 0, fdk__gcb_break_before);
}

int fdk_utf8_prev_grapheme(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at <= 0 || at > len)
        return -1;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, 0, &n);
    if (!ch)
        return -1;
    int i = at == len ? n : record_at(ch, n, at);
    int r = -1;
    if (i >= 0)
        for (int j = i - 1; j >= 0; j--)
            if (j == 0 || fdk__gcb_break_before(ch, n, j)) {
                r = ch[j].off;
                break;
            }
    free(ch);
    return r;
}

int fdk_utf8_next_word(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at < 0 || at >= len)
        return -1;
    return step(utf8, len, at, 0, fdk__wb_break_before);
}

int fdk_utf8_prev_word(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at <= 0 || at > len)
        return -1;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, 0, &n);
    if (!ch)
        return -1;
    int i = at == len ? n : record_at(ch, n, at);
    int r = -1;
    if (i >= 0)
        for (int j = i - 1; j >= 0; j--)
            if (j == 0 || fdk__wb_break_before(ch, n, j)) {
                r = ch[j].off;
                break;
            }
    free(ch);
    return r;
}

int fdk_utf8_next_line_break(const char *utf8, int len, int at, int flags)
{
    if (!utf8 || len < 0 || at < 0 || at >= len)
        return -1;
    return step(utf8, len, at, flags, fdk__lb_break_before);
}

int fdk_utf8_prev_line_break(const char *utf8, int len, int at, int flags)
{
    if (!utf8 || len < 0 || at <= 0 || at > len)
        return -1;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, flags, &n);
    if (!ch)
        return -1;
    int i = at == len ? n : record_at(ch, n, at);
    int r = -1;
    if (i >= 0) {
        r = 0; /* the start of the text */
        for (int j = i - 1; j > 0; j--)
            if (fdk__lb_break_before(ch, n, j)) {
                r = ch[j].off;
                break;
            }
    }
    free(ch);
    return r;
}

uint32_t fdk_utf8_script(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at < 0 || at >= len)
        return 0;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, 0, &n);
    if (!ch)
        return 0;
    int i = record_at(ch, n, at);
    uint32_t r = 0;
    if (i >= 0) {
        uint16_t *scripts = malloc((size_t)n * sizeof *scripts);
        if (scripts) {
            fdk__seg_scripts(ch, n, scripts);
            r = FDK_SCRIPT_CODE(fdk_script_codes[scripts[i]]);
            free(scripts);
        }
    }
    free(ch);
    return r;
}

/* The script of every record: Common and Inherited characters take the
 * script of the text before them, else of the text after them (UAX
 * #24); text with no script character at all is Common. */
void fdk__seg_scripts(const fdk_seg_char *ch, int n, uint16_t *out)
{
    int first = FDK_SCRIPT_COMMON;
    for (int k = 0; k < n; k++)
        if (specific(ch[k].script)) {
            first = ch[k].script;
            break;
        }
    int run = first;
    for (int i = 0; i < n; i++) {
        if (specific(ch[i].script))
            run = ch[i].script;
        out[i] = (uint16_t)run;
    }
}

int fdk_utf8_next_script_run(const char *utf8, int len, int at)
{
    if (!utf8 || len < 0 || at < 0 || at >= len)
        return -1;
    int n;
    fdk_seg_char *ch = analyze(utf8, len, 0, &n);
    if (!ch) {
        return -1;
    }
    uint16_t *scripts = malloc((size_t)n * sizeof *scripts);
    int i = record_at(ch, n, at);
    int r = -1;
    if (scripts && i >= 0) {
        fdk__seg_scripts(ch, n, scripts);
        r = len;
        for (int j = i + 1; j < n; j++)
            if (scripts[j] != scripts[i]) {
                r = ch[j].off;
                break;
            }
    }
    free(scripts);
    free(ch);
    return r;
}

/* The ISO 15924 code (four letters, NUL-terminated) of a script index. */
const char *fdk__script_code(int script)
{
    return script >= 0 && script < FDK_SCRIPT_COUNT ? fdk_script_codes[script] : "Zyyy";
}

/* ---- Internal: the breaks of a whole string ----------------------------- */

bool fdk__line_breaks(const char *utf8, int len, int flags, uint8_t *brk)
{
    int n;
    fdk_seg_char *ch = analyze(utf8, len, flags, &n);
    if (!ch)
        return false;
    for (int i = 0; i < len; i++)
        brk[i] = 0;
    for (int i = 1; i < n; i++)
        if (fdk__lb_break_before(ch, n, i))
            brk[ch[i].off] = 1;
    free(ch);
    return true;
}
