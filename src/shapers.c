/* shapers.c — which shaper a script takes, as HarfBuzz decides it: the
 * script, and the script tag the font's GSUB applies under (a font
 * made for the DFLT or the latn script takes the default shaper for
 * most scripts, as a font without any script does not for the ones
 * whose shaper rearranges the text by its own rules). */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"

#include <string.h>

#define TAG(a, b, c, d) FDK_OT_TAG(a, b, c, d)

int fdk__shaper_kind(uint32_t script, uint32_t chosen)
{
    bool dflt = chosen == OTL_DFLT_TAG || chosen == OTL_LATN_TAG;
    /* Syriac joins only in a font that knows the script */
    if (script == TAG('A', 'r', 'a', 'b') ||
        (script == TAG('S', 'y', 'r', 'c') && chosen != OTL_DFLT_TAG))
        return SHAPER_ARABIC;
    if (fdk__shaper_indic(script)) {
        if (dflt)
            return SHAPER_DEFAULT;
        /* a 'dev3'-style tag: the Universal Shaping Engine */
        if ((chosen & 0xFFu) == '3')
            return SHAPER_USE;
        return SHAPER_INDIC;
    }
    if (script == TAG('K', 'h', 'm', 'r'))
        return SHAPER_KHMER;
    if (script == TAG('H', 'a', 'n', 'g'))
        return SHAPER_HANGUL;
    if (script == TAG('M', 'y', 'm', 'r')) {
        if (dflt || chosen == TAG('m', 'y', 'm', 'r'))
            return SHAPER_DEFAULT;
        return SHAPER_MYANMAR;
    }
    if (fdk__shaper_use(script)) {
        if (dflt)
            return SHAPER_DEFAULT;
        return SHAPER_USE;
    }
    return SHAPER_DEFAULT;
}

bool fdk__shaper_complex(uint32_t script, uint32_t chosen)
{
    switch (fdk__shaper_kind(script, chosen)) {
    case SHAPER_INDIC: case SHAPER_USE: case SHAPER_KHMER: case SHAPER_MYANMAR:
        return true;
    default:
        return false;
    }
}

/* when the shaper zeroes its marks' advances: 0 never, 1 before GPOS
 * (by GDEF, as the USE and Myanmar shapers do), 2 after it */
int fdk__shaper_zero_marks(uint32_t script, uint32_t chosen)
{
    switch (fdk__shaper_kind(script, chosen)) {
    case SHAPER_USE: case SHAPER_MYANMAR:
        return 1;
    case SHAPER_INDIC: case SHAPER_KHMER: case SHAPER_HANGUL:
        return 0;
    default:
        return 2;
    }
}

bool fdk__shaper_fallback_position(uint32_t script, uint32_t chosen)
{
    return !fdk__shaper_complex(script, chosen) && fdk__shaper_kind(script, chosen) != SHAPER_HANGUL;
}

bool fdk__shaper_no_short_circuit(uint32_t script, uint32_t chosen)
{
    switch (fdk__shaper_kind(script, chosen)) {
    case SHAPER_INDIC: case SHAPER_USE: case SHAPER_KHMER: case SHAPER_MYANMAR:
        return true;
    default:
        return false;
    }
}

/* the scripts whose letters join as the Arabic ones do (HarfBuzz's
 * list); the USE shaper gives their joining forms the masks of the
 * isol, fina, medi and init features instead of the clusters' forms */
bool fdk__shaper_arabic_joining(uint32_t script)
{
    static const uint32_t scripts[] = {
        TAG('A', 'd', 'l', 'm'), TAG('A', 'r', 'a', 'b'), TAG('C', 'h', 'r', 's'),
        TAG('R', 'o', 'h', 'g'), TAG('M', 'a', 'n', 'd'), TAG('M', 'a', 'n', 'i'),
        TAG('M', 'o', 'n', 'g'), TAG('N', 'k', 'o', 'o'), TAG('O', 'u', 'g', 'r'),
        TAG('P', 'h', 'a', 'g'), TAG('P', 'h', 'l', 'p'), TAG('S', 'o', 'g', 'd'),
        TAG('S', 'y', 'r', 'c')
    };
    for (size_t i = 0; i < sizeof scripts / sizeof scripts[0]; i++)
        if (scripts[i] == script)
            return true;
    return false;
}

/* the scripts written right to left (the horizontal ones; Mongolian,
 * vertical, is not among them) */
bool fdk__script_rtl(uint32_t script)
{
    static const uint32_t scripts[] = {
        TAG('A', 'd', 'l', 'm'), TAG('A', 'r', 'a', 'b'), TAG('A', 'r', 'm', 'i'), TAG('A', 'v', 's', 't'),
        TAG('C', 'h', 'r', 's'), TAG('C', 'p', 'r', 't'), TAG('E', 'l', 'y', 'm'), TAG('H', 'a', 't', 'r'),
        TAG('H', 'e', 'b', 'r'), TAG('K', 'h', 'a', 'r'), TAG('L', 'y', 'd', 'i'), TAG('M', 'a', 'n', 'd'),
        TAG('M', 'a', 'n', 'i'), TAG('N', 'b', 'a', 't'), TAG('N', 'k', 'o', 'o'), TAG('O', 'r', 'k', 'h'),
        TAG('O', 'u', 'g', 'r'), TAG('P', 'a', 'l', 'm'), TAG('P', 'h', 'l', 'p'), TAG('P', 'h', 'n', 'x'),
        TAG('P', 'r', 't', 'i'), TAG('R', 'o', 'h', 'g'), TAG('S', 'a', 'm', 'r'), TAG('S', 'o', 'g', 'd'),
        TAG('S', 'o', 'g', 'o'), TAG('S', 'y', 'r', 'c'), TAG('T', 'h', 'a', 'a')
    };
    for (size_t i = 0; i < sizeof scripts / sizeof scripts[0]; i++)
        if (scripts[i] == script)
            return true;
    return false;
}
