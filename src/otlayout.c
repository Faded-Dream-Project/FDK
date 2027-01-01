/* otlayout.c — OpenType layout (GSUB and GPOS) for the built-in
 * shaper: script and language systems, features and their lookups,
 * coverage and class definitions, GDEF (glyph classes, mark attachment
 * classes, mark filtering sets), the lookup flags that rest on them
 * (ignore base glyphs, ligatures or marks; a mark attachment type; a
 * mark filtering set) and the lookup types the scripts need. Every
 * offset is bounds-checked against the table it lives in; a malformed
 * table shapes as if it were absent.
 *
 * GSUB: type 1 (single), 2 (multiple), 3 (alternate), 4 (ligature), 5
 * (context) and 6 (chaining context), formats 1, 2 and 3, 7 (extension)
 * and 8 (reverse chaining single).
 * GPOS: type 1 (single adjustment), 2 (pair adjustment, both formats),
 * 3 (cursive), 4 (mark to base), 5 (mark to ligature), 6 (mark to mark),
 * 7 (context) and 8 (chaining context), and 9 (extension). Device
 * tables are read for their size only: adjustments apply at the font's
 * design metrics.
 *
 * The glyph classes decide what a lookup skips, as in HarfBuzz: a mark
 * attaches to the nearest preceding glyph that is not a mark, a mark to
 * mark lookup joins marks that belong to one base or one ligature
 * component, and a lookup's input, backtrack and lookahead sequences run
 * over the glyphs the lookup does not ignore, passing over the
 * default-ignorable characters (ZWJ, ZWNJ and the like) unless the
 * sequence names them. Without GDEF classes a glyph is a mark when its
 * character is a non-spacing mark.
 *
 * The features run in stages, as the shapers order them: the lookups of
 * a stage apply in index order, each over the whole buffer, and the
 * complex-script shapers (shaper_indic.c, ...) put their pauses between
 * the stages and their feature masks on the glyphs (otlayout.h).
 */

#include "fdk_internal.h"
#include "fdk_font.h"
#include "otlayout.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "arabic_joining.inc"

/* ------------------------------------------------------------ the tables --- */

uint16_t otl_rd16(tab t, uint32_t off)
{
    return off + 2 <= t.len ? fdk__be_u16(t.base + off) : 0;
}

uint32_t otl_rd32(tab t, uint32_t off)
{
    return off + 4 <= t.len ? fdk__be_u32(t.base + off) : 0;
}

int16_t otl_rds16(tab t, uint32_t off)
{
    return off + 2 <= t.len ? fdk__be_i16(t.base + off) : 0;
}

/* the sub-table at `off` of `t`, never reaching past `t`'s end */
tab otl_sub(tab t, uint32_t off)
{
    if (!t.base || off >= t.len)
        return (tab){ NULL, 0 };
    return (tab){ t.base + off, t.len - off };
}

bool otl_valid(tab t)
{
    return t.base != NULL;
}

static uint16_t rd16(tab t, uint32_t off)
{
    return otl_rd16(t, off);
}

static uint32_t rd32(tab t, uint32_t off)
{
    return otl_rd32(t, off);
}

static int16_t rds16(tab t, uint32_t off)
{
    return otl_rds16(t, off);
}

static tab sub(tab t, uint32_t off)
{
    return otl_sub(t, off);
}

static bool valid(tab t)
{
    return otl_valid(t);
}

/* ------------------------------------------------------------ coverage --- */

/* the coverage index of gid, or -1. Format 1: a sorted glyph array
 * (binary search); format 2: sorted ranges, each with the coverage
 * index of its first glyph. */
int otl_cov_index(tab c, uint32_t gid)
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

static int cov_index(tab c, uint32_t gid)
{
    return otl_cov_index(c, gid);
}

/* ------------------------------------------------------- class definition ---
 * Format 1: one class per glyph from a start glyph on; format 2:
 * sorted ranges, each with a class. Glyphs outside are class 0. */
uint16_t otl_class_of(tab d, uint32_t gid)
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

static uint16_t class_of(tab d, uint32_t gid)
{
    return otl_class_of(d, gid);
}

/* --------------------------------------------------------------- GDEF ---
 * GlyphClassDef (1 base, 2 ligature, 3 mark, 4 component),
 * MarkAttachClassDef (a class per mark, read through a lookup's mark
 * attachment type) and, from version 1.2 on, MarkGlyphSetsDef (sets of
 * marks a lookup names through its mark filtering set; its coverage
 * offsets are 32-bit). */

void otl_gdef_open(gdef *g, const fdk_sfnt *sf)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47444546u, &len);
    memset(g, 0, sizeof *g);
    if (!base || len < 12)
        return;
    tab t = { base, len };
    g->classes = sub(t, rd16(t, 4));
    g->attach = sub(t, rd16(t, 10));
    g->has_classes = valid(g->classes);
    if (rd32(t, 0) < 0x00010002u)
        return;
    tab sets = sub(t, rd16(t, 12));
    uint16_t n = rd16(sets, 2);
    if (valid(sets) && 4u + 4u * n <= sets.len) {
        g->sets = sets;
        g->n_sets = n;
    }
    /* version 1.3: the item variation store after the mark glyph sets */
    if (rd32(t, 0) >= 0x00010003u && t.len >= 18)
        g->var_store = sub(t, rd32(t, 14));
}

uint8_t otl_gdef_class(const gdef *g, uint32_t gid)
{
    return g->has_classes ? (uint8_t)class_of(g->classes, gid) : 0;
}

bool otl_gdef_mark_in_set(const gdef *g, int set, uint32_t gid)
{
    if (set < 0 || set >= g->n_sets)
        return false;
    /* the coverage offsets of MarkGlyphSetsDef are 32-bit */
    /* MarkGlyphSetsDef: format (1), count, then Offset32 coverages */
    return cov_index(sub(g->sets, rd32(g->sets, 4 + 4u * (uint32_t)set)), gid) >= 0;
}

static uint8_t gdef_class(const gdef *g, uint32_t gid)
{
    return otl_gdef_class(g, gid);
}

static bool gdef_mark_in_set(const gdef *g, int set, uint32_t gid)
{
    return otl_gdef_mark_in_set(g, set, gid);
}

/* ------------------------------------------------------------- the scale --- */

otl_scale otl_scale_at(int px266, int upem)
{
    otl_scale k = { px266, 0, 0.0f };
    if (upem <= 0)
        return k;
    k.mult = ((int64_t)px266 << 16) / upem;
    k.multf = (float)px266 / (float)upem;
    return k;
}

/* ------------------------------------------------------------ the buffer --- */

/* the Unicode properties of a character the buffer keeps per glyph:
 * its mark category (guess bits) and whether it is default-ignorable
 * (ign: 1 ZWJ, 2 ZWNJ, 3 any other, 4 one the GSUB matches keep) */
#define IGN_ZWJ 1
#define IGN_ZWNJ 2
#define IGN_OTHER 3
#define IGN_HIDDEN 4

static void hangul_jamo_forms(buf *b, const uint32_t *cps);

static void char_props(uint32_t cp, uint8_t *guess, uint8_t *ign, uint8_t *joining)
{
    int gc = fdk__mark_category(cp);
    *guess = gc ? (uint8_t)(1 | (gc == 1 ? 2 : 0)) : 0;
    *joining = (uint8_t)fdk__joining_type(cp);
    *ign = 0;
    if (cp < 0x80 || !fdk__is_ignorable(cp))
        return;
    if (cp == 0x200D)
        *ign = IGN_ZWJ;
    else if (cp == 0x200C)
        *ign = IGN_ZWNJ;
    else if ((cp >= 0x180B && cp <= 0x180D) || cp == 0x180F || cp == 0x034F ||
             (cp >= 0xE0020 && cp <= 0xE007F))
        *ign = IGN_HIDDEN;
    else
        *ign = IGN_OTHER;
}

bool otl_buf_open(buf *b, fdk_shaped_glyph *g, size_t n, size_t cap, gdef *gd,
                  uint32_t *cps, uint32_t *lig, bool complex)
{
    memset(b, 0, sizeof *b);
    b->g = g;
    b->n = n;
    b->cap = cap;
    b->gd = gd;
    b->lig = lig;
    b->cps = cps;
    /* the scratch arrays: on allocation failure the font shapes as if
     * it had no layout tables */
    b->components = calloc(cap, sizeof *b->components);
    b->done = calloc(cap, 1);
    b->cls = calloc(cap, 1);
    b->form = calloc(cap, 1);
    b->guess = calloc(cap, 1);
    b->ign = calloc(cap, 1);
    b->joining = calloc(cap, 1);
    b->mask = calloc(cap, sizeof *b->mask);
    b->flags = calloc(cap, 1);
    if (complex) {
        b->cat = calloc(cap, 1);
        b->pos = calloc(cap, 1);
        b->syl = calloc(cap, sizeof *b->syl);
    }
    if (!b->components || !b->done || !b->cls || !b->form || !b->guess || !b->ign ||
        !b->joining || !b->mask || !b->flags ||
        (complex && (!b->cat || !b->pos || !b->syl))) {
        otl_buf_close(b);
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        b->components[i] = 1;
        b->mask[i] = 1;
        char_props(cps ? cps[i] : 0, &b->guess[i], &b->ign[i], &b->joining[i]);
    }
    otl_buf_reclass(b);
    otl_buf_joining(b);
    if (cps)
        hangul_jamo_forms(b, cps);
    return true;
}

void otl_buf_close(buf *b)
{
    free(b->components);
    free(b->done);
    free(b->cls);
    free(b->form);
    free(b->guess);
    free(b->ign);
    free(b->joining);
    free(b->flags);
    free(b->cat);
    free(b->pos);
    free(b->mask);
    free(b->syl);
    memset(b, 0, sizeof *b);
}

/* The contextual forms of the cursive scripts (Arabic, Syriac, NKo,
 * Mongolian, ...): a letter joins to the nearest non-transparent
 * character on either side when that character has a joining edge
 * there — a dual-joining or join-causing one on both, a right-joining
 * one on its right (it joins the character before it) and a
 * left-joining one on its left. A dual-joining letter is isolated,
 * final, initial or medial; a right-joining one isolated or final; a
 * left-joining one isolated or initial. The Syriac alaph (a
 * right-joining letter of a group of its own) and the letters after a
 * dalath rish follow the rules of the Syriac fonts' fin2, fin3 and med2
 * features: an alaph after a joining letter takes fina, or med2 when a
 * joining letter follows it (which then stays isolated); after a
 * right-joining letter it takes fin2 (fin3 after a dalath rish).
 *
 * The forms come from HarfBuzz's state machine: the state is the
 * joining kind of the last non-transparent character, and the entry
 * for a character says which form it takes and which the one before
 * it takes when it is the one that decides that (a letter is final or
 * medial, rather than initial or isolated, once the next joining
 * letter is seen). The form decides which of the font's isol, fina,
 * medi, init, fin2, fin3 and med2 features apply to the glyph. */

enum { ST_U, ST_R, ST_L, ST_D, ST_ALAPH_FINA, ST_ALAPH_FIN2, ST_DR };

/* the columns: U, L, R, D (and C), the alaph, the dalath rish */
typedef struct {
    uint8_t prev, curr, next;
} join_state;

static const join_state join_states[7][6] = {
    { { FORM_NONE, FORM_ISOL, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_NONE, FORM_ISOL, ST_R },
      { FORM_NONE, FORM_ISOL, ST_L }, { FORM_NONE, FORM_ISOL, ST_R }, { FORM_NONE, FORM_ISOL, ST_DR } },
    { { FORM_NONE, FORM_NONE, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_NONE, FORM_ISOL, ST_R },
      { FORM_NONE, FORM_ISOL, ST_L }, { FORM_NONE, FORM_FIN2, ST_ALAPH_FIN2 }, { FORM_NONE, FORM_ISOL, ST_DR } },
    { { FORM_NONE, FORM_NONE, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_INIT, FORM_FINA, ST_R },
      { FORM_INIT, FORM_FINA, ST_D }, { FORM_INIT, FORM_FINA, ST_ALAPH_FINA }, { FORM_INIT, FORM_FINA, ST_DR } },
    { { FORM_NONE, FORM_NONE, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_MEDI, FORM_FINA, ST_R },
      { FORM_MEDI, FORM_FINA, ST_D }, { FORM_MEDI, FORM_FINA, ST_ALAPH_FINA }, { FORM_MEDI, FORM_FINA, ST_DR } },
    { { FORM_NONE, FORM_NONE, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_MED2, FORM_ISOL, ST_R },
      { FORM_MED2, FORM_ISOL, ST_L }, { FORM_MED2, FORM_FIN2, ST_ALAPH_FIN2 }, { FORM_MED2, FORM_ISOL, ST_DR } },
    { { FORM_NONE, FORM_NONE, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_ISOL, FORM_ISOL, ST_R },
      { FORM_ISOL, FORM_ISOL, ST_L }, { FORM_ISOL, FORM_FIN2, ST_ALAPH_FIN2 }, { FORM_ISOL, FORM_ISOL, ST_DR } },
    { { FORM_NONE, FORM_NONE, ST_U }, { FORM_NONE, FORM_ISOL, ST_L }, { FORM_NONE, FORM_ISOL, ST_R },
      { FORM_NONE, FORM_ISOL, ST_L }, { FORM_NONE, FORM_FIN3, ST_ALAPH_FIN2 }, { FORM_NONE, FORM_ISOL, ST_DR } },
};

static int join_column(char type)
{
    switch (type) {
    case 'L': return 1;
    case 'R': return 2;
    case 'D':
    case 'C': return 3;
    case 'A': return 4;
    case 'a': return 5;
    default: return 0; /* U */
    }
}

void otl_buf_joining(buf *b)
{
    if (!b->joining || !b->form)
        return;
    size_t prev = b->n; /* none */
    int state = ST_U;
    for (size_t i = 0; i < b->n; i++) {
        char type = (char)b->joining[i];
        if (type == 'T') {
            b->form[i] = FORM_NONE;
            continue;
        }
        const join_state *e = &join_states[state][join_column(type)];
        if (e->prev != FORM_NONE && prev < b->n)
            b->form[prev] = e->prev;
        b->form[i] = e->curr;
        prev = i;
        state = e->next;
    }
}

/* the Hangul jamo of a syllable that stayed jamo (a leading jamo and
 * the vowel after it, and the final after them): the glyphs the font's
 * ljmo, vjmo and tjmo features apply to */
static void hangul_jamo_forms(buf *b, const uint32_t *cps)
{
    for (size_t i = 0; i + 1 < b->n; i++) {
        uint32_t l = cps[i], v = cps[i + 1];
        bool isl = (l >= 0x1100 && l <= 0x115F) || (l >= 0xA960 && l <= 0xA97C);
        bool isv = (v >= 0x1160 && v <= 0x11A7) || (v >= 0xD7B0 && v <= 0xD7C6);
        if (!isl || !isv)
            continue;
        b->form[i] = FORM_LJMO;
        b->form[i + 1] = FORM_VJMO;
        if (i + 2 < b->n) {
            uint32_t t = cps[i + 2];
            if ((t >= 0x11A8 && t <= 0x11FF) || (t >= 0xD7CB && t <= 0xD7FB))
                b->form[i + 2] = FORM_TJMO;
        }
    }
}

void otl_buf_mongolian_selectors(buf *b)
{
    if (!b->form || !b->cps)
        return;
    for (size_t i = 1; i < b->n; i++) {
        uint32_t cp = b->cps[i];
        if ((cp >= 0x180B && cp <= 0x180D) || cp == 0x180F)
            b->form[i] = b->form[i - 1];
    }
}

bool otl_buf_is_mark(const buf *b, size_t i)
{
    if (b->cls[i] == GDEF_MARK)
        return true;
    return !b->gd->has_classes && (b->guess[i] & 2) != 0;
}

/* the glyph classes of the buffer from GDEF */
void otl_buf_reclass(buf *b)
{
    for (size_t i = 0; i < b->n; i++)
        b->cls[i] = gdef_class(b->gd, b->g[i].gid);
}

/* Every glyph in [start, end) takes the lowest cluster of them; the
 * range grows over the glyphs at either end that share the cluster of
 * the glyph they follow or precede (a cluster is never split: what a
 * merge reaches, it reaches whole), as HarfBuzz merges. */
void otl_buf_merge_clusters(buf *b, size_t start, size_t end)
{
    if (end > b->n)
        end = b->n;
    if (start >= end)
        return;
    uint32_t cluster = b->g[start].cluster;
    for (size_t i = start + 1; i < end; i++)
        if (b->g[i].cluster < cluster)
            cluster = b->g[i].cluster;
    if (cluster != b->g[end - 1].cluster)
        while (end < b->n && b->g[end - 1].cluster == b->g[end].cluster)
            end++;
    if (cluster != b->g[start].cluster)
        while (start > 0 && b->g[start - 1].cluster == b->g[start].cluster)
            start--;
    for (size_t i = start; i < end; i++)
        b->g[i].cluster = cluster;
}

/* remove [at, at + count) */
void otl_buf_erase(buf *b, size_t at, size_t count)
{
    if (at + count > b->n)
        count = b->n - at;
    if (!count)
        return;
    size_t tail = b->n - at - count;
    memmove(b->g + at, b->g + at + count, tail * sizeof *b->g);
    memmove(b->components + at, b->components + at + count, tail * sizeof *b->components);
    memmove(b->done + at, b->done + at + count, tail * sizeof *b->done);
    memmove(b->cls + at, b->cls + at + count, tail * sizeof *b->cls);
    memmove(b->guess + at, b->guess + at + count, tail * sizeof *b->guess);
    memmove(b->ign + at, b->ign + at + count, tail * sizeof *b->ign);
    memmove(b->joining + at, b->joining + at + count, tail * sizeof *b->joining);
    memmove(b->form + at, b->form + at + count, tail * sizeof *b->form);
    if (b->lig)
        memmove(b->lig + at, b->lig + at + count, tail * sizeof *b->lig);
    if (b->cps)
        memmove(b->cps + at, b->cps + at + count, tail * sizeof *b->cps);
    memmove(b->mask + at, b->mask + at + count, tail * sizeof *b->mask);
    memmove(b->flags + at, b->flags + at + count, tail * sizeof *b->flags);
    if (b->cat) {
        memmove(b->cat + at, b->cat + at + count, tail * sizeof *b->cat);
        memmove(b->pos + at, b->pos + at + count, tail * sizeof *b->pos);
        memmove(b->syl + at, b->syl + at + count, tail * sizeof *b->syl);
    }
    b->n -= count;
}

/* open `count` empty slots at `at` (false when they do not fit) */
bool otl_buf_room(buf *b, size_t at, size_t count)
{
    if (b->n + count > b->cap)
        return false;
    size_t tail = b->n - at;
    memmove(b->g + at + count, b->g + at, tail * sizeof *b->g);
    memmove(b->components + at + count, b->components + at, tail * sizeof *b->components);
    memmove(b->done + at + count, b->done + at, tail * sizeof *b->done);
    memmove(b->cls + at + count, b->cls + at, tail * sizeof *b->cls);
    memmove(b->guess + at + count, b->guess + at, tail * sizeof *b->guess);
    memmove(b->ign + at + count, b->ign + at, tail * sizeof *b->ign);
    memmove(b->joining + at + count, b->joining + at, tail * sizeof *b->joining);
    memmove(b->form + at + count, b->form + at, tail * sizeof *b->form);
    if (b->lig)
        memmove(b->lig + at + count, b->lig + at, tail * sizeof *b->lig);
    if (b->cps)
        memmove(b->cps + at + count, b->cps + at, tail * sizeof *b->cps);
    memmove(b->mask + at + count, b->mask + at, tail * sizeof *b->mask);
    memmove(b->flags + at + count, b->flags + at, tail * sizeof *b->flags);
    if (b->cat) {
        memmove(b->cat + at + count, b->cat + at, tail * sizeof *b->cat);
        memmove(b->pos + at + count, b->pos + at, tail * sizeof *b->pos);
        memmove(b->syl + at + count, b->syl + at, tail * sizeof *b->syl);
    }
    b->n += count;
    return true;
}

/* a glyph copied from one position to another (the compacting in
 * ligate, a shaper's reorder): every property travels with it */
void otl_buf_copy(buf *b, size_t to, size_t from)
{
    b->g[to] = b->g[from];
    b->components[to] = b->components[from];
    b->cls[to] = b->cls[from];
    b->guess[to] = b->guess[from];
    b->ign[to] = b->ign[from];
    b->joining[to] = b->joining[from];
    b->form[to] = b->form[from];
    b->done[to] = b->done[from];
    if (b->lig)
        b->lig[to] = b->lig[from];
    if (b->cps)
        b->cps[to] = b->cps[from];
    b->mask[to] = b->mask[from];
    b->flags[to] = b->flags[from];
    if (b->cat) {
        b->cat[to] = b->cat[from];
        b->pos[to] = b->pos[from];
        b->syl[to] = b->syl[from];
    }
}

/* a glyph with every property the buffer keeps for it (the shapers'
 * moves and swaps go through one) */
typedef struct {
    fdk_shaped_glyph g;
    int components;
    uint8_t cls, guess, ign, joining, form, done, flags, cat, pos;
    uint32_t lig, cp, mask;
    uint16_t syl;
} slot;

static void slot_get(const buf *b, size_t i, slot *s)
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
    s->mask = b->mask[i];
    s->lig = b->lig ? b->lig[i] : 0;
    s->cp = b->cps ? b->cps[i] : 0;
    s->cat = b->cat ? b->cat[i] : 0;
    s->pos = b->pos ? b->pos[i] : 0;
    s->syl = b->syl ? b->syl[i] : 0;
}

static void slot_put(buf *b, size_t i, const slot *s)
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
    b->mask[i] = s->mask;
    if (b->lig)
        b->lig[i] = s->lig;
    if (b->cps)
        b->cps[i] = s->cp;
    if (b->cat) {
        b->cat[i] = s->cat;
        b->pos[i] = s->pos;
        b->syl[i] = s->syl;
    }
}

/* the glyph at `from` to `to`; the ones between shift one place
 * towards `from` */
void otl_buf_move(buf *b, size_t from, size_t to)
{
    if (from == to)
        return;
    slot t;
    slot_get(b, from, &t);
    if (from < to)
        for (size_t i = from; i < to; i++)
            otl_buf_copy(b, i, i + 1);
    else
        for (size_t i = from; i > to; i--)
            otl_buf_copy(b, i, i - 1);
    slot_put(b, to, &t);
}

/* the glyphs of [start, end) in the other order */
void otl_buf_reverse(buf *b, size_t start, size_t end)
{
    while (start + 1 < end) {
        slot a, z;
        slot_get(b, start, &a);
        slot_get(b, end - 1, &z);
        slot_put(b, start, &z);
        slot_put(b, end - 1, &a);
        start++;
        end--;
    }
}

/* ------------------------------------------------------ the lookup flags ---
 * RightToLeft (bit 0) is informational. IgnoreBaseGlyphs (0x02),
 * IgnoreLigatures (0x04) and IgnoreMarks (0x08) leave a class out of
 * every sequence the lookup matches; MarkAttachmentType (bits 8–15,
 * a GDEF mark attachment class) and UseMarkFilteringSet (0x10, with
 * the set index after the sub-table offsets) keep only the marks of
 * one class or set. */

/* does the lookup pass over the glyph at i? */
static bool buf_skipped(const buf *b, size_t i, const props *p)
{
    uint16_t flag = p->flag;
    uint8_t cls = b->cls[i];
    if ((cls == GDEF_BASE && (flag & 0x0002u)) || (cls == GDEF_LIGATURE && (flag & 0x0004u)) ||
        (cls == GDEF_MARK && (flag & 0x0008u)))
        return true;
    if (cls == GDEF_MARK) {
        if (flag & 0x0010u)
            return !gdef_mark_in_set(b->gd, p->mark_set, b->g[i].gid);
        if (flag & 0xFF00u)
            return (flag >> 8) != class_of(b->gd->attach, b->g[i].gid);
    }
    return false;
}

static void lookup_props(tab lk, props *p)
{
    p->flag = lk.len >= 4 ? rd16(lk, 2) : 0;
    p->mark_set = -1;
    if ((p->flag & 0x0010u) && 6u + 2u * rd16(lk, 4) + 2u <= lk.len)
        p->mark_set = rd16(lk, 6 + 2 * rd16(lk, 4));
}

/* ------------------------------------------------------------- the matcher --- */

/* is the glyph at i a default-ignorable the matcher passes over when
 * the sequence does not name it? In GPOS every one of them is; in GSUB
 * the joiners only when the lookup's feature does not keep them, and
 * the hidden ones (the Mongolian selectors, the tag characters, the
 * combining grapheme joiner) never. */
static bool ignorable_here(const matcher *m, size_t i)
{
    uint8_t ig = m->b->ign[i];
    if (!ig)
        return false;
    if (m->gpos)
        return true;
    if (ig == IGN_HIDDEN)
        return false;
    if (ig == IGN_ZWJ)
        return m->context || m->auto_zwj;
    if (ig == IGN_ZWNJ)
        return m->auto_zwnj;
    return true;
}

/* does the glyph at i match what a sequence wants? mode 0: the glyph id
 * `want`; 1: its class in `classes`; 2: its coverage; 3: anything */
static bool glyph_matches(const buf *b, size_t i, int mode, uint16_t want, tab classes)
{
    uint32_t gid = b->g[i].gid;
    switch (mode) {
    case 0: return gid == want;
    case 1: return class_of(classes, gid) == want;
    case 2: return cov_index(classes, gid) >= 0;
    default: return true;
    }
}

/* the walk of one sequence: forward from `from`, or backward from
 * `from` (exclusive). A glyph the lookup ignores is passed over. So is
 * a default-ignorable that does not match; one that matches ends the
 * walk on it. Any other glyph that does not match fails it, as does
 * the end of the syllable the walk started in. b->n is the failure. */
static size_t match_walk(const matcher *m, size_t from, int mode, uint16_t want, tab classes,
                         bool forward)
{
    const buf *b = m->b;
    size_t i = from;
    while (forward ? i < b->n : i > 0) {
        i = forward ? i : i - 1;
        bool ign = false;
        if (!buf_skipped(b, i, m->p)) {
            ign = ignorable_here(m, i);
            /* a glyph the feature does not cover ends the walk (an
             * ignorable one is passed over) */
            if (m->mask && !(b->mask[i] & m->mask)) {
                if (ign)
                    goto next;
                return b->n;
            }
            if (m->syl && b->syl[i] != m->syl) {
                if (ign)
                    goto next;
                return b->n;
            }
            /* an ignorable ends the walk only when the sequence names
             * it; a sequence that takes any glyph passes over it */
            if (glyph_matches(b, i, mode, want, classes) && !(ign && mode == 3))
                return i;
            if (!ign)
                return b->n;
        }
    next:
        if (forward)
            i++;
    }
    return b->n;
}

size_t otl_match_next(const matcher *m, size_t from, uint16_t want, tab classes)
{
    return match_walk(m, from, classes.base ? 1 : 0, want, classes, true);
}

size_t otl_match_prev(const matcher *m, size_t from, uint16_t want, tab classes)
{
    return match_walk(m, from, classes.base ? 1 : 0, want, classes, false);
}

bool otl_input_positions(const matcher *m, size_t i, int count, tab classes, const uint16_t *want,
                         size_t *pos)
{
    pos[0] = i;
    for (int k = 1; k < count; k++) {
        pos[k] = match_walk(m, pos[k - 1] + 1, classes.base ? 1 : 0, want[k - 1], classes, true);
        if (pos[k] >= m->b->n)
            return false;
    }
    return true;
}

/* the matcher of the lookup running at glyph i: its flags, the glyphs
 * it applies to and the syllable it stays in */
static matcher ctx_matcher(const ctx *c, size_t i, bool limit)
{
    matcher m = { c->b, &c->p, 0, c->auto_zwnj, c->auto_zwj, c->pos, false, 0 };
    m.mask = c->mask;
    if (limit && c->per_syllable && c->b->syl)
        m.syl = c->b->syl[i];
    return m;
}

/* ------------------------------------------------------------- the layout --- */

bool otl_layout_open(layout *l, const uint8_t *base, uint32_t len, uint16_t num_glyphs)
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

/* the script record of a layout table: the first of `tags` it has,
 * else DFLT, else latn; -1 when it has no script list */
static int script_record(layout *l, const uint32_t *tags, int n_tags)
{
    tab scripts = sub(l->table, rd16(l->table, 4));
    if (!valid(scripts))
        return -1;
    uint16_t n_scripts = rd16(scripts, 0);
    if (2u + 6u * n_scripts > scripts.len)
        return -1;
    for (int t = 0; t < n_tags; t++) {
        for (int i = 0; i < n_scripts; i++)
            if (rd32(scripts, 2 + 6 * i) == tags[t])
                return i;
    }
    /* else DFLT, the misspelt 'dflt' (many fonts have it) or latn */
    static const uint32_t fallbacks[] = { OTL_DFLT_TAG, 0x64666c74u /* dflt */, OTL_LATN_TAG };
    for (size_t pass = 0; pass < 3; pass++) {
        for (int i = 0; i < n_scripts; i++)
            if (rd32(scripts, 2 + 6 * i) == fallbacks[pass])
                return i;
    }
    return -1;
}

/* the script tag GSUB or GPOS shapes the script through: its own, else
 * DFLT, 'dflt' or latn; 0 when the table has none of them (the glyphs
 * then shape without features, but a complex shaper still reorders) */
uint32_t otl_chosen_script(layout *l, const uint32_t *tags, int n_tags)
{
    tab scripts = sub(l->table, rd16(l->table, 4));
    int r = script_record(l, tags, n_tags);
    if (r >= 0 && valid(scripts))
        return rd32(scripts, 2 + 6 * r);
    return 0;
}

/* the language system of a script for a language tag: the language's,
 * else the script's default */
static tab language_system(layout *l, int script, uint32_t lang)
{
    tab scripts = sub(l->table, rd16(l->table, 4));
    tab sc = sub(scripts, rd16(scripts, 2 + 6 * script + 4));
    if (!valid(sc))
        return (tab){ NULL, 0 };
    tab ls = sub(sc, rd16(sc, 0)); /* the default language system */
    uint16_t n_lang = rd16(sc, 2);
    if (4u + 6u * n_lang > sc.len)
        return (tab){ NULL, 0 };
    for (int i = 0; i < n_lang; i++)
        if (rd32(sc, 4 + 6 * i) == lang)
            ls = sub(sc, rd16(sc, 4 + 6 * i + 4));
    return ls;
}

/* the feature table of `tag` in a language system (the required feature
 * when it has that tag) */
static tab find_feature(layout *l, tab ls, uint32_t tag)
{
    uint16_t req = rd16(ls, 2), n_idx = rd16(ls, 4);
    if (6u + 2u * n_idx > ls.len)
        return (tab){ NULL, 0 };
    for (int k = 0; k < n_idx; k++) {
        uint16_t fi = rd16(ls, 6 + 2 * k);
        tab cand = feature_table(l, fi);
        if (valid(cand) && feature_tag(l, fi) == tag)
            return cand;
    }
    if (req != 0xffff) {
        tab r = feature_table(l, req);
        if (valid(r) && feature_tag(l, req) == tag)
            return r;
    }
    return (tab){ NULL, 0 };
}

int otl_feature_lookups(layout *l, uint32_t script, uint32_t lang, uint32_t tag,
                        uint32_t alternate, uint16_t *out, int cap)
{
    uint32_t tags[1] = { script };
    int rec = script_record(l, tags, 1);
    if (rec < 0)
        return 0;
    tab ls = language_system(l, rec, lang);
    tab f = find_feature(l, ls, tag);
    if (!valid(f))
        return 0;
    uint16_t n_l = rd16(f, 2);
    if (4u + 2u * n_l > f.len)
        return 0;
    (void)alternate;
    int n = 0;
    for (int q = 0; q < n_l && n < cap; q++)
        out[n++] = rd16(f, 4 + 2 * q);
    return n_l;
}

/* the Lookup table of `index` (type, flag, sub-table offsets) */
tab otl_lookup_table(layout *l, uint16_t index)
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
tab otl_lookup_sub(layout *l, tab lk, int s, int *type)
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

uint16_t otl_lookup_count(tab lk)
{
    return rd16(lk, 4);
}

static int lookup_index_cmp(const void *a, const void *b)
{
    uint16_t x = ((const stage_lookup *)a)->index, y = ((const stage_lookup *)b)->index;
    return x < y ? -1 : x > y ? 1 : 0;
}

/* a stage applies its lookups in index order, each of them once (a
 * lookup two features of the stage name applies to both their masks) */
void otl_sort_stage(stage_lookup *lk, int n)
{
    if (n <= 0)
        return;
    qsort(lk, (size_t)n, sizeof *lk, lookup_index_cmp);
    int w = 0;
    for (int i = 1; i < n; i++) {
        if (lk[i].index != lk[w].index)
            lk[++w] = lk[i];
        else {
            lk[w].mask |= lk[i].mask;
            lk[w].auto_zwnj = lk[w].auto_zwnj && lk[i].auto_zwnj;
            lk[w].auto_zwj = lk[w].auto_zwj && lk[i].auto_zwj;
            lk[w].form = lk[w].form ? lk[w].form : lk[i].form;
        }
    }
}

int otl_collect(layout *l, uint32_t script, uint32_t lang, const uint32_t *want,
                const uint32_t *alternate, int n_want, stage_lookup *out, int cap)
{
    int n = 0;
    for (int w = 0; w < n_want; w++) {
        uint16_t lookups[OTL_MAX_LOOKUPS];
        int k = otl_feature_lookups(l, script, lang, want[w], alternate ? alternate[w] : 1,
                                    lookups, OTL_MAX_LOOKUPS);
        for (int q = 0; q < k && n < cap; q++) {
            out[n].index = lookups[q];
            out[n].mask = 1;
            out[n].alternate = alternate ? alternate[w] : 1;
            out[n].auto_zwnj = out[n].auto_zwj = true;
            out[n].per_syllable = false;
            out[n].form = 0;
            n++;
        }
    }
    otl_sort_stage(out, n);
    return n;
}

/* ------------------------------------------------------- would substitute ---
 * Would the lookup substitute this sequence of glyphs? The sub-tables
 * answer for the input sequence alone, over the glyph ids (never over
 * the buffer): a single, multiple or alternate substitution for a
 * sequence of one covered glyph, a ligature for the sequence of its
 * components, a context for an input sequence of its length whose
 * glyphs (or classes, or coverages) match. A chaining context with
 * `zero_context` counts only without backtrack and lookahead. */

static bool rule_would(tab rule, int mode, tab classes, const uint16_t *glyphs, int n)
{
    /* Rule: glyphCount, the lookup record count, the input from the
     * second glyph on, then the records (which do not matter here) */
    uint16_t count = rd16(rule, 0);
    if (count != n)
        return false;
    for (int k = 1; k < n; k++) {
        uint16_t want = rd16(rule, 4 + 2 * (k - 1));
        if (mode == 0 ? glyphs[k] != want : class_of(classes, glyphs[k]) != want)
            return false;
    }
    return true;
}

static bool chain_rule_would(tab rule, int mode, tab classes, const uint16_t *glyphs, int n,
                             bool zero_context)
{
    uint32_t at = 0;
    uint16_t nb = rd16(rule, at);
    at += 2 + 2u * nb;
    uint16_t count = rd16(rule, at);
    at += 2;
    uint32_t input_at = at;
    at += 2u * (count ? count - 1 : 0);
    uint16_t nl = rd16(rule, at);
    if (zero_context && (nb || nl))
        return false;
    if (count != n)
        return false;
    for (int k = 1; k < n; k++) {
        uint16_t want = rd16(rule, input_at + 2 * (k - 1));
        if (mode == 0 ? glyphs[k] != want : class_of(classes, glyphs[k]) != want)
            return false;
    }
    return true;
}

static bool rule_set_would(tab ruleset, int mode, tab classes, const uint16_t *glyphs, int n,
                           bool chaining, bool zero_context)
{
    uint16_t n_rules = rd16(ruleset, 0);
    if (2u + 2u * n_rules > ruleset.len)
        return false;
    for (int r = 0; r < n_rules; r++) {
        tab rule = sub(ruleset, rd16(ruleset, 2 + 2 * r));
        if (valid(rule) && (chaining ? chain_rule_would(rule, mode, classes, glyphs, n, zero_context)
                                     : rule_would(rule, mode, classes, glyphs, n)))
            return true;
    }
    return false;
}

static bool subtable_would(tab st, int type, const uint16_t *glyphs, int n, bool zero_context)
{
    if (n <= 0)
        return false;
    switch (type) {
    case 1:
    case 2:
    case 3:
        return n == 1 && cov_index(sub(st, rd16(st, 2)), glyphs[0]) >= 0;
    case 4: {
        /* LigatureSubstFormat1: coverage, the ligature sets by
         * coverage index, each a list of ligatures (glyph, component
         * count, the components after the first) */
        int ci = cov_index(sub(st, rd16(st, 2)), glyphs[0]);
        uint16_t n_sets = rd16(st, 4);
        if (ci < 0 || ci >= n_sets || 6u + 2u * ci + 2u > st.len)
            return false;
        tab set = sub(st, rd16(st, 6 + 2 * ci));
        uint16_t n_lig = rd16(set, 0);
        if (2u + 2u * n_lig > set.len)
            return false;
        for (int s = 0; s < n_lig; s++) {
            tab lig = sub(set, rd16(set, 2 + 2 * s));
            if (rd16(lig, 2) != n || 4u + 2u * (uint32_t)(n - 1) > lig.len)
                continue;
            bool match = true;
            for (int k = 1; k < n && match; k++)
                match = rd16(lig, 4 + 2 * (k - 1)) == glyphs[k];
            if (match)
                return true;
        }
        return false;
    }
    case 5:
    case 6: {
        uint16_t fmt = rd16(st, 0);
        bool chaining = type == 6;
        if (fmt == 3) {
            /* the coverages: (backtrack,) input (count included,) (lookahead) */
            uint32_t at = 2;
            if (chaining) {
                uint16_t nb = rd16(st, at);
                at += 2 + 2u * nb;
                uint16_t nl_at = at + 2 + 2u * rd16(st, at) + 2; /* after the input */
                if (zero_context && (nb || rd16(st, nl_at)))
                    return false;
            }
            uint16_t count = rd16(st, at);
            at += 2;
            if (count != n)
                return false;
            for (int k = 1; k < n; k++, at += 2)
                if (cov_index(sub(st, rd16(st, at)), glyphs[k]) < 0)
                    return false;
            return true;
        }
        if (fmt != 1 && fmt != 2)
            return false;
        tab classes = { NULL, 0 };
        int index;
        if (fmt == 1) {
            index = cov_index(sub(st, rd16(st, 2)), glyphs[0]);
            if (index < 0)
                return false;
        } else {
            /* the input class definition: before it (chaining) the
             * backtrack one */
            classes = sub(st, rd16(st, chaining ? 6 : 4));
            index = (int)class_of(classes, glyphs[0]);
        }
        uint16_t n_sets = rd16(st, chaining ? (fmt == 2 ? 10 : 6) : (fmt == 2 ? 6 : 4));
        uint32_t sets_at = chaining ? (fmt == 2 ? 12 : 8) : (fmt == 2 ? 8 : 6);
        if (index < 0 || index >= n_sets || sets_at + 2u * (uint32_t)index + 2u > st.len)
            return false;
        tab ruleset = sub(st, rd16(st, sets_at + 2 * index));
        if (!valid(ruleset))
            return false;
        return rule_set_would(ruleset, fmt == 2 ? 1 : 0, classes, glyphs, n, chaining,
                              zero_context);
    }
    default:
        return false;
    }
}

bool otl_would_substitute(layout *l, uint16_t index, const uint16_t *glyphs, int n,
                          bool zero_context)
{
    tab lk = otl_lookup_table(l, index);
    if (!otl_valid(lk))
        return false;
    uint16_t n_subs = otl_lookup_count(lk);
    for (int s = 0; s < n_subs; s++) {
        int type = 0;
        tab st = otl_lookup_sub(l, lk, s, &type);
        if (otl_valid(st) && subtable_would(st, type, glyphs, n, zero_context))
            return true;
    }
    return false;
}

/* --------------------------------------------------------------- GSUB ----- */

static bool gsub_at(ctx *outer, uint16_t index, size_t i);
static bool gpos_at(ctx *outer, uint16_t index, size_t i);

/* a lookup a context rule names, at the glyph the record points to
 * (GPOS lookups when the context positions) */
static bool nested(ctx *c, uint16_t index, size_t i)
{
    return c->pos ? gpos_at(c, index, i) : gsub_at(c, index, i);
}

/* format 3 of context (type 5) and chaining (type 6): coverage
 * sequences and lookup records, over the glyphs the lookup sees */
static bool apply_coverage_chain(ctx *c, tab st, size_t i, bool chaining)
{
    buf *b = c->b;
    matcher m = ctx_matcher(c, i, true), mc = m;
    mc.context = true;
    mc.mask = 0;
    uint32_t at = 2;
    if (chaining) {
        uint16_t nb = rd16(st, at);
        at += 2;
        size_t pos = i;
        for (int k = 0; k < nb; k++, at += 2) {
            tab cv = sub(st, rd16(st, at));
            pos = match_walk(&mc, pos, 2, 0, cv, false);
            if (pos >= b->n)
                return false;
        }
    }
    uint16_t glyph_count = rd16(st, at);
    at += 2;
    if (glyph_count == 0 || glyph_count > OTL_MAX_COMPONENTS)
        return false;
    /* the first coverage is the one of the glyph at i */
    if (cov_index(sub(st, rd16(st, at)), b->g[i].gid) < 0)
        return false;
    size_t pos[OTL_MAX_COMPONENTS];
    pos[0] = i;
    at += 2; /* the coverages of the other input glyphs follow */
    for (int k = 1; k < glyph_count; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        pos[k] = match_walk(&m, pos[k - 1] + 1, 2, 0, cv, true);
        if (pos[k] >= b->n)
            return false;
    }
    if (chaining) {
        uint16_t nl = rd16(st, at);
        at += 2;
        mc.syl = 0; /* the lookahead leaves the syllable */
        size_t lp = pos[glyph_count - 1];
        for (int k = 0; k < nl; k++, at += 2) {
            tab cv = sub(st, rd16(st, at));
            lp = match_walk(&mc, lp + 1, 2, 0, cv, true);
            if (lp >= b->n)
                return false;
        }
    }
    uint16_t n_seq = rd16(st, at);
    at += 2;
    for (int q = 0; q < n_seq; q++) {
        uint16_t seq = rd16(st, at + 4 * q), li = rd16(st, at + 4 * q + 2);
        if (seq < glyph_count)
            nested(c, li, pos[seq]);
    }
    return true;
}

/* RuleSet-driven formats 1 and 2 of context (type 5) and chaining
 * (type 6): the rules of the glyph at i's set, matched over the glyphs
 * the lookup sees */
static bool apply_rules(ctx *c, tab ruleset, size_t i, tab back_classes, tab in_classes,
                        tab look_classes, bool chaining)
{
    buf *b = c->b;
    uint16_t n_rules = rd16(ruleset, 0);
    if (2u + 2u * n_rules > ruleset.len)
        return false;
    matcher m = ctx_matcher(c, i, true);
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
            if (nb > OTL_MAX_COMPONENTS)
                continue;
            matcher mc = m;
            mc.context = true;
            mc.mask = 0;
            size_t pos = i;
            for (int k = 0; k < nb && ok; k++, at += 2) {
                uint16_t want = rd16(rule, at);
                pos = match_walk(&mc, pos, back_classes.base ? 1 : 0, want, back_classes, false);
                ok = pos < b->n;
            }
            if (!ok)
                continue;
        }
        /* glyphCount; in a chaining rule the input sequence follows at
         * once (the lookup records close it), in a simple rule the
         * lookup record count comes first */
        uint16_t glyph_count = rd16(rule, at);
        if (glyph_count == 0 || glyph_count > OTL_MAX_COMPONENTS)
            continue;
        uint16_t n_seq = chaining ? 0 : rd16(rule, at + 2);
        at += chaining ? 2 : 4;
        uint32_t input_at = at;
        at += 2u * (glyph_count - 1);
        size_t pos[OTL_MAX_COMPONENTS];
        pos[0] = i;
        ok = true;
        for (int k = 1; k < glyph_count && ok; k++) {
            uint16_t want = rd16(rule, input_at + 2 * (k - 1));
            pos[k] = match_walk(&m, pos[k - 1] + 1, in_classes.base ? 1 : 0, want, in_classes, true);
            ok = pos[k] < b->n;
        }
        if (!ok)
            continue;
        if (chaining) {
            uint16_t nl = rd16(rule, at);
            uint32_t look_at = at + 2;
            at += 2 + 2u * nl;
            n_seq = rd16(rule, at);
            at += 2;
            matcher mc = m;
            mc.context = true;
            mc.mask = 0;
            mc.syl = 0; /* the lookahead leaves the syllable */
            size_t lp = pos[glyph_count - 1];
            for (int k = 0; k < nl && ok; k++) {
                uint16_t want = rd16(rule, look_at + 2 * k);
                lp = match_walk(&mc, lp + 1, look_classes.base ? 1 : 0, want, look_classes, true);
                ok = lp < b->n;
            }
            if (!ok)
                continue;
        }
        /* the records */
        if (at + 4u * n_seq > rule.len)
            continue;
        for (int q = 0; q < n_seq; q++) {
            uint16_t seq = rd16(rule, at + 4 * q), li = rd16(rule, at + 4 * q + 2);
            if (seq < glyph_count)
                nested(c, li, pos[seq]);
        }
        return true;
    }
    return false;
}

/* formats 1 and 2 of context and chaining: find the rule set of the
 * glyph at i (by coverage index, or by its input class), then apply
 * its rules */
static bool apply_rule_sets(ctx *c, tab st, size_t i, bool chaining)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    uint16_t fmt = rd16(st, 0);

    uint16_t n_sets;
    uint32_t sets_at;
    int index;
    tab back = { NULL, 0 }, in = { NULL, 0 }, look = { NULL, 0 };
    if (fmt == 1) {
        index = cov_index(cov, b->g[i].gid);
        n_sets = rd16(st, chaining ? 4 : 4);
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
    return apply_rules(c, ruleset, i, back, in, look, chaining);
}

/* form the ligature `lig` over the components at pos[0..n_comp) (the
 * first is i): the glyphs the lookup skipped between the components
 * stay, right after the ligature, and belong to the component they
 * followed */
static void ligate(ctx *c, size_t i, const size_t *pos, int n_comp, uint16_t lig)
{
    buf *b = c->b;
    size_t last = pos[n_comp - 1];
    uint32_t cluster = b->g[i].cluster;
    int chars = 0;
    for (size_t r = i; r <= last; r++) {
        if (b->g[r].cluster < cluster)
            cluster = b->g[r].cluster;
        chars += b->components[r];
    }
    /* the components' clusters merge, with what shares them (a mark
     * that followed the last component keeps its base's cluster) */
    otl_buf_merge_clusters(b, i, last + 1);
    uint32_t last_id = b->lig ? b->lig[pos[n_comp - 1]] >> 16 : 0;
    if (++b->next_lig_id == 0)
        b->next_lig_id = 1;
    uint32_t id = (uint32_t)b->next_lig_id << 16;
    size_t w = i + 1;
    int comp = 0;
    for (size_t r = i + 1; r <= last; r++) {
        if (comp + 1 < n_comp && r == pos[comp + 1]) {
            comp++; /* a component: it goes into the ligature */
            continue;
        }
        if (b->lig)
            b->lig[r] = id | (uint32_t)(comp + 1);
        if (w != r)
            otl_buf_copy(b, w, r);
        b->g[w].cluster = cluster;
        w++;
    }
    /* the tail closes up over the components */
    otl_buf_erase(b, w, last + 1 - w);
    b->g[i].gid = lig;
    b->g[i].cluster = cluster;
    b->components[i] = chars;
    b->cls[i] = GDEF_LIGATURE;
    b->done[i] = 1;
    if (b->flags)
        b->flags[i] = (uint8_t)((b->flags[i] | OTL_SUBSTITUTED | OTL_LIGATED) & ~OTL_MULTIPLIED);
    if (b->lig) {
        b->lig[i] = id | OTL_LIG_BASE | (uint32_t)n_comp;
        /* marks after the ligature that followed its last component
         * (itself a ligature) now follow the whole ligature */
        if (last_id)
            for (size_t r = w; r < b->n && otl_buf_is_mark(b, r); r++) {
                if ((b->lig[r] >> 16) != last_id)
                    break;
                b->lig[r] = id | (uint32_t)n_comp;
            }
    }
}

/* type 4: the ligatures whose first component is the glyph at i */
static bool gsub_ligature(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    uint16_t n_sets = rd16(st, 4);
    if (ci < 0 || ci >= n_sets || 6u + 2u * ci + 2u > st.len)
        return false;
    tab set = sub(st, rd16(st, 6 + 2 * ci));
    uint16_t n_lig = rd16(set, 0);
    if (2u + 2u * n_lig > set.len)
        return false;
    matcher m = ctx_matcher(c, i, true);
    for (int s = 0; s < n_lig; s++) {
        tab lig = sub(set, rd16(set, 2 + 2 * s));
        uint16_t n_comp = rd16(lig, 2);
        if (n_comp == 0 || n_comp > OTL_MAX_COMPONENTS ||
            4u + 2u * (uint32_t)(n_comp - 1) > lig.len || rd16(lig, 0) >= c->l->num_glyphs)
            continue;
        size_t pos[OTL_MAX_COMPONENTS];
        pos[0] = i;
        bool match = true;
        for (int k = 1; k < n_comp && match; k++) {
            pos[k] = match_walk(&m, pos[k - 1] + 1, 0, rd16(lig, 4 + 2 * (k - 1)),
                                (tab){ NULL, 0 }, true);
            match = pos[k] < b->n;
        }
        if (!match)
            continue;
        ligate(c, i, pos, n_comp, rd16(lig, 0));
        return true;
    }
    return false;
}

/* type 2: the glyph at i becomes a sequence of glyphs (the first takes
 * its place, the others follow; the sequence is cut at the buffer's
 * end) */
static bool gsub_multiple(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    uint16_t n_seq = rd16(st, 4);
    if (ci < 0 || ci >= n_seq || 6u + 2u * ci + 2u > st.len)
        return false;
    tab seq = sub(st, rd16(st, 6 + 2 * ci));
    uint16_t n = rd16(seq, 0);
    if (n == 0 || 2u + 2u * n > seq.len)
        return false;
    if (n > b->cap - i)
        n = (uint16_t)(b->cap - i);
    if (n >= 1 && !otl_buf_room(b, i + 1, n - 1))
        return false;
    uint8_t form = b->form[i], joining = b->joining[i];
    for (int k = 0; k < n; k++) {
        uint16_t gid = rd16(seq, 2 + 2 * k);
        if (gid >= c->l->num_glyphs)
            gid = 0;
        size_t at = i + (size_t)k;
        b->g[at].gid = gid;
        b->g[at].x_offset = 0;
        b->g[at].y_offset = 0;
        b->g[at].x_advance = 0;
        b->g[at].cluster = b->g[i].cluster;
        b->components[at] = k == 0 ? b->components[i] : 0;
        b->cls[at] = 0;
        /* the joining form and type travel with every glyph it became (as
         * HarfBuzz copies the glyph's properties to the parts): a ccmp
         * that takes a letter apart and puts it together again (Noto
         * Naskh's alef with hamza) must not lose the letter's form */
        b->form[at] = form;
        b->joining[at] = joining;
        b->done[at] = 1;
        if (b->lig)
            b->lig[at] = 0;
        if (b->cps)
            b->cps[at] = b->cps[i];
        b->mask[at] = b->mask[i];
        /* as HarfBuzz: only a sequence of more than one glyph counts as
         * a multiplication; during the stretch feature every glyph of
         * the sequence also learns its component (the ligature bases
         * keep theirs) */
        b->flags[at] = (uint8_t)(b->flags[i] | OTL_SUBSTITUTED | (n > 1 ? OTL_MULTIPLIED : 0));
        if (b->lig && c->stch)
            b->lig[at] = (b->lig[i] >> 16) ? b->lig[i] : (uint32_t)k;
        if (b->cat) {
            /* the shaper's classification of the source travels with
             * every glyph it became */
            b->cat[at] = b->cat[i];
            b->pos[at] = b->pos[i];
            b->syl[at] = b->syl[i];
        }
    }
    return true;
}

/* type 8: a substitution of the glyph at i that depends on the glyphs
 * before and after it, applied right to left */
static bool gsub_reverse(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    if (ci < 0)
        return false;
    uint32_t at = 4;
    uint16_t nb = rd16(st, at);
    at += 2;
    if (at + 2u * nb + 2u > st.len)
        return false;
    matcher m = ctx_matcher(c, i, false);
    m.context = true; /* both sequences are context */
    size_t pos = i;
    for (int k = 0; k < nb; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        pos = match_walk(&m, pos, 2, 0, cv, false);
        if (pos >= b->n)
            return false;
    }
    uint16_t nl = rd16(st, at);
    at += 2;
    if (at + 2u * nl + 2u > st.len)
        return false;
    pos = i;
    for (int k = 0; k < nl; k++, at += 2) {
        tab cv = sub(st, rd16(st, at));
        pos = match_walk(&m, pos + 1, 2, 0, cv, true);
        if (pos >= b->n)
            return false;
    }
    uint16_t n_sub = rd16(st, at);
    at += 2;
    if (ci >= n_sub || at + 2u * ci + 2u > st.len)
        return false;
    uint16_t gid = rd16(st, at + 2 * ci);
    if (gid >= c->l->num_glyphs || gid == b->g[i].gid)
        return false;
    b->g[i].gid = gid;
    b->done[i] = 1;
    if (b->flags)
        b->flags[i] |= OTL_SUBSTITUTED;
    return true;
}

/* one sub-table of a substitution at i */
static bool gsub_subtable(ctx *c, tab st, int type, size_t i)
{
    buf *b = c->b;
    if (type == 1 || type == 3) {
        tab cov = sub(st, rd16(st, 2));
        int ci = cov_index(cov, b->g[i].gid);
        if (ci < 0)
            return false;
        uint32_t gid = b->g[i].gid;
        if (type == 1) {
            uint16_t fmt = rd16(st, 0);
            /* format 1 adds a signed delta modulo 65536 */
            gid = fmt == 1 ? (uint16_t)(gid + (uint16_t)rds16(st, 4)) : rd16(st, 6 + 2 * ci);
            if (fmt == 2 && 6u + 2u * rd16(st, 4) > st.len)
                gid = b->g[i].gid;
        } else {
            tab alt = sub(st, rd16(st, 6 + 2 * ci));
            uint16_t n_alt = rd16(alt, 0);
            uint32_t pick = c->alternate ? c->alternate - 1 : 0;
            gid = n_alt && pick < n_alt && 2u + 2u * n_alt <= alt.len ? rd16(alt, 2 + 2 * pick)
                                                                       : b->g[i].gid;
        }
        if (gid == b->g[i].gid || gid >= c->l->num_glyphs)
            return false;
        b->g[i].gid = (uint16_t)gid;
        b->done[i] = 1;
        if (b->flags)
            b->flags[i] |= OTL_SUBSTITUTED;
        return true;
    }
    if (type == 2)
        return gsub_multiple(c, st, i);
    if (type == 4)
        return gsub_ligature(c, st, i);
    if (type == 5 || type == 6) {
        uint16_t fmt = rd16(st, 0);
        if (fmt == 3)
            return apply_coverage_chain(c, st, i, type == 6);
        if (fmt == 1 || fmt == 2)
            return apply_rule_sets(c, st, i, type == 6);
        return false;
    }
    if (type == 8)
        return gsub_reverse(c, st, i);
    return false;
}

/* the lookup `index` at the glyph i (the sub-tables in order until one
 * applies) */
static bool gsub_run(ctx *c, tab lk, size_t i)
{
    uint16_t n_subs = otl_lookup_count(lk);
    bool hit = false;
    for (int s = 0; s < n_subs && !hit; s++) {
        int type = 0;
        tab st = otl_lookup_sub(c->l, lk, s, &type);
        if (valid(st) && type != 0)
            hit = gsub_subtable(c, st, type, i);
    }
    return hit;
}

/* a lookup a rule names, at the glyph i: its own flags, the masks and
 * the joiner handling of the lookup running */
static bool gsub_at(ctx *outer, uint16_t index, size_t i)
{
    if (outer->depth >= OTL_MAX_DEPTH)
        return false;
    tab lk = otl_lookup_table(outer->l, index);
    if (!valid(lk))
        return false;
    ctx c = *outer;
    c.depth++;
    lookup_props(lk, &c.p);
    return gsub_run(&c, lk, i);
}

/* Apply a stage: each lookup over the whole buffer (right to left for
 * a reverse chaining lookup), on the glyphs its mask covers. The
 * glyphs a substitution produced are not substituted again by the same
 * lookup. */
void otl_apply_stage(ctx *c, const stage_lookup *lk, int n)
{
    buf *b = c->b;
    for (int q = 0; q < n; q++) {
        tab table = otl_lookup_table(c->l, lk[q].index);
        if (!valid(table))
            continue;
        ctx run = *c;
        run.depth = 0;
        run.alternate = lk[q].alternate;
        run.mask = lk[q].mask;
        run.auto_zwnj = lk[q].auto_zwnj;
        run.auto_zwj = lk[q].auto_zwj;
        run.per_syllable = lk[q].per_syllable;
        run.form = lk[q].form;
        lookup_props(table, &run.p);
        bool any = false;
        memset(b->done, 0, b->n);
        if (rd16(table, 0) == 8) {
            /* reverse chaining runs from the end */
            for (size_t step = 0; step < b->n; step++) {
                size_t at = b->n - 1 - step;
                if ((b->mask[at] & run.mask) && !b->done[at] && !buf_skipped(b, at, &run.p) &&
                    (!run.form || b->form[at] == run.form) && gsub_run(&run, table, at)) {
                    b->done[at] = 1;
                    any = true;
                }
            }
        } else {
            for (size_t at = 0; at < b->n; at++) {
                if ((b->mask[at] & run.mask) && !b->done[at] && !buf_skipped(b, at, &run.p) &&
                    (!run.form || b->form[at] == run.form) && gsub_run(&run, table, at)) {
                    b->done[at] = 1;
                    any = true;
                }
            }
        }
        if (any)
            otl_buf_reclass(b);
    }
}

/* the contextual form a feature applies to (FORM_NONE: any glyph): a
 * joining feature's lookups substitute only the glyphs the joining
 * algorithm gave that form */
static uint8_t feature_form(uint32_t tag)
{
    switch (tag) {
    case 0x69736f6cu: return FORM_ISOL; /* isol */
    case 0x66696e61u: return FORM_FINA; /* fina */
    case 0x66696e32u: return FORM_FIN2; /* fin2 */
    case 0x66696e33u: return FORM_FIN3; /* fin3 */
    case 0x696e6974u: return FORM_INIT; /* init */
    case 0x6d656469u: return FORM_MEDI; /* medi */
    case 0x6d656432u: return FORM_MED2; /* med2 */
    case 0x6c6a6d6fu: return FORM_LJMO; /* ljmo */
    case 0x766a6d6fu: return FORM_VJMO; /* vjmo */
    case 0x746a6d6fu: return FORM_TJMO; /* tjmo */
    default: return FORM_NONE;
    }
}

/* ------------------------------------------------------- the stage plan ---
 * The default shaper and the Arabic one: their stages of features, in
 * the order the shapers apply them. A user feature (a tag with a value)
 * takes the place of the font's default of that tag: value 0 switches
 * it off, any other value applies it in the last stage with that value
 * as the alternate a type 3 lookup chooses. */

typedef struct {
    stage_lookup lk[OTL_MAX_LOOKUPS];
    int n;
    /* the stages: stage k applies lk[stage[k], stage[k + 1]) */
    int stage[OTL_MAX_LOOKUPS + 1];
    int n_stage;
    /* the Arabic features the font has no lookups for (a bit each, in
     * the order of the fallback's features: init, medi, fina, isol, rlig) */
    uint8_t missing;
    bool overflow;
} plan;

/* the lookups that follow start a new stage (an empty stage stays, so
 * that a shaper can tell its first feature's stage however the font is) */
static void plan_stage(plan *p)
{
    p->stage[p->n_stage++] = p->n;
}

static void plan_user(plan *p, layout *l, uint32_t script, uint32_t lang, uint32_t tag,
                      uint32_t value)
{
    stage_lookup add[OTL_MAX_LOOKUPS];
    uint32_t want = tag, alt = value;
    int k = otl_collect(l, script, lang, &want, &alt, 1, add, OTL_MAX_LOOKUPS);
    for (int i = 0; i < k; i++) {
        add[i].alternate = value;
        if (p->n < OTL_MAX_LOOKUPS)
            p->lk[p->n++] = add[i];
        else
            p->overflow = true;
    }
}

bool otl_user_value(const uint32_t *tags, const uint32_t *values, int n_tags, uint32_t tag,
                    uint32_t *value)
{
    for (int u = 0; u < n_tags; u++) {
        if (tags[u] != tag)
            continue;
        *value = values ? values[u] : 1;
        return true;
    }
    return false;
}

/* the lookups of one feature of a stage, unless the user set it; false
 * when the font has none for it */
static bool plan_feature(plan *p, layout *l, uint32_t script, uint32_t lang, uint32_t tag,
                         const uint32_t *tags, const uint32_t *values, int n_tags)
{
    uint32_t value;
    if (otl_user_value(tags, values, n_tags, tag, &value))
        return true;
    (void)value;
    uint32_t want = tag;
    int k = otl_collect(l, script, lang, &want, NULL, 1, p->lk + p->n, OTL_MAX_LOOKUPS - p->n);
    for (int i = p->n; i < p->n + k; i++)
        p->lk[i].form = feature_form(tag);
    p->n += k;
    if (k == 0 && p->n >= OTL_MAX_LOOKUPS)
        p->overflow = true;
    return k != 0;
}

typedef enum { SIMPLE_DEFAULT, SIMPLE_ARABIC, SIMPLE_HANGUL } simple_shaper;

/* the default features of the simple shapers as HarfBuzz stages them:
 * the Arabic shaper the stretch feature first (a stage of its own, which
 * the shaper's pass after it records), then the common ones, then the
 * joining features each in a stage of its own before the ligatures they
 * are defined on (lam-alef ligates in its final forms), then the
 * ligatures; the default and the Hangul shapers the common and the
 * horizontal features together. */
static void plan_gsub(plan *p, layout *l, simple_shaper shaper, uint32_t script, uint32_t lang,
                      const uint32_t *tags, const uint32_t *values, int n_tags)
{
    static const uint32_t forms[] = { 0x69736f6cu /* isol */, 0x66696e61u /* fina */,
                                      0x66696e32u /* fin2 */, 0x66696e33u /* fin3 */,
                                      0x6d656469u /* medi */, 0x6d656432u /* med2 */,
                                      0x696e6974u /* init */ };
    static const uint32_t common[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */,
                                       0x726c6967u /* rlig */ };
    static const uint32_t arabic_common[] = { 0x63636d70u /* ccmp */, 0x6c6f636cu /* locl */ };
    static const uint32_t horizontal[] = { 0x6c696761u /* liga */, 0x636c6967u /* clig */,
                                           0x63616c74u /* calt */, 0x72636c74u /* rclt */ };
    static const uint32_t arabic_ligatures[] = { 0x726c6967u /* rlig */, 0x63616c74u /* calt */,
                                                 0x6c696761u /* liga */, 0x636c6967u /* clig */ };
    if (shaper == SIMPLE_ARABIC) {
        plan_stage(p);
        plan_feature(p, l, script, lang, 0x73746368u /* stch */, tags, values, n_tags);
        plan_stage(p);
        for (size_t k = 0; k < sizeof arabic_common / sizeof arabic_common[0]; k++)
            plan_feature(p, l, script, lang, arabic_common[k], tags, values, n_tags);
        /* the fallback's feature order is init, medi, fina, isol, rlig
         * (the Syriac features have no fallback) */
        static const uint8_t fallback_bit[] = { 3, 2, 255, 255, 1, 255, 0 };
        for (size_t k = 0; k < sizeof forms / sizeof forms[0]; k++) {
            plan_stage(p);
            if (!plan_feature(p, l, script, lang, forms[k], tags, values, n_tags) &&
                fallback_bit[k] != 255)
                p->missing |= (uint8_t)(1u << fallback_bit[k]);
        }
        for (size_t k = 0; k < sizeof arabic_ligatures / sizeof arabic_ligatures[0]; k++) {
            plan_stage(p);
            bool has = plan_feature(p, l, script, lang, arabic_ligatures[k], tags, values, n_tags);
            if (k == 0 && !has)
                p->missing |= 1u << 4;
        }
        plan_stage(p);
        plan_feature(p, l, script, lang, 0x6d736574u /* mset */, tags, values, n_tags);
    } else {
        plan_stage(p);
        if (shaper == SIMPLE_HANGUL) {
            /* the jamo of the syllables that stayed jamo; the Hangul
             * shaper does not apply calt */
            static const uint32_t jamo[] = { 0x6c6a6d6fu /* ljmo */, 0x766a6d6fu /* vjmo */,
                                             0x746a6d6fu /* tjmo */ };
            for (size_t k = 0; k < sizeof jamo / sizeof jamo[0]; k++)
                plan_feature(p, l, script, lang, jamo[k], tags, values, n_tags);
        }
        for (size_t k = 0; k < sizeof common / sizeof common[0]; k++)
            plan_feature(p, l, script, lang, common[k], tags, values, n_tags);
        for (size_t k = 0; k < sizeof horizontal / sizeof horizontal[0]; k++)
            plan_feature(p, l, script, lang, horizontal[k], tags, values, n_tags);
    }
    plan_stage(p);
}

/* ------------------------------------------------------------ the shapers ---
 * Which shaper a script takes in a font: by its ISO 15924 code and the
 * script tag the font's GSUB has. The complex-script shapers live in
 * their own files; this decides and runs the simple ones. */

#define TAG(a, b, c, d) \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

typedef enum {
    SCRIPT_LATIN, SCRIPT_ARABIC, SCRIPT_SYRIAC, SCRIPT_DEVANAGARI, SCRIPT_BENGALI,
    SCRIPT_GURMUKHI, SCRIPT_GUJARATI, SCRIPT_ORIYA, SCRIPT_TAMIL, SCRIPT_TELUGU, SCRIPT_KANNADA,
    SCRIPT_MALAYALAM, SCRIPT_SINHALA, SCRIPT_KHMER, SCRIPT_MYANMAR, SCRIPT_THAI, SCRIPT_LAO,
    SCRIPT_HANGUL, SCRIPT_HEBREW, SCRIPT_TIBETAN, SCRIPT_MONGOLIAN, SCRIPT_OTHER
} script_id;

/* the OpenType script tags of a script, newest first (the Indic scripts
 * have three: the Indic 3 tag, the Indic 2 one and the old one) */
int otl_script_tags(uint32_t script, uint32_t *tags)
{
    static const struct {
        uint32_t iso;
        uint16_t script;
        const char *new_tag, *old_tag;
    } table[] = {
        { TAG('D', 'e', 'v', 'a'), SCRIPT_DEVANAGARI, "dev2", "deva" },
        { TAG('B', 'e', 'n', 'g'), SCRIPT_BENGALI, "bng2", "beng" },
        { TAG('G', 'u', 'r', 'u'), SCRIPT_GURMUKHI, "gur2", "guru" },
        { TAG('G', 'u', 'j', 'r'), SCRIPT_GUJARATI, "gjr2", "gujr" },
        { TAG('O', 'r', 'y', 'a'), SCRIPT_ORIYA, "ory2", "orya" },
        { TAG('T', 'a', 'm', 'l'), SCRIPT_TAMIL, "tml2", "taml" },
        { TAG('T', 'e', 'l', 'u'), SCRIPT_TELUGU, "tel2", "telu" },
        { TAG('K', 'n', 'd', 'a'), SCRIPT_KANNADA, "knd2", "knda" },
        { TAG('M', 'l', 'y', 'm'), SCRIPT_MALAYALAM, "mlm2", "mlym" },
        { TAG('M', 'y', 'm', 'r'), SCRIPT_MYANMAR, "mym2", "mymr" },
    };
    int n = 0;
    for (size_t k = 0; k < sizeof table / sizeof table[0]; k++) {
        if (table[k].iso != script)
            continue;
        uint32_t new_tag = TAG(table[k].new_tag[0], table[k].new_tag[1], table[k].new_tag[2],
                               table[k].new_tag[3]);
        if (table[k].script != SCRIPT_MYANMAR)
            tags[n++] = new_tag | '3';
        tags[n++] = new_tag;
        tags[n++] = TAG(table[k].old_tag[0], table[k].old_tag[1], table[k].old_tag[2],
                        table[k].old_tag[3]);
        return n;
    }
    /* a few scripts keep the spaces of their ISO code (or share a tag),
     * as HarfBuzz maps them */
    switch (script) {
    case TAG('L', 'a', 'o', 'o'): tags[n++] = TAG('l', 'a', 'o', ' '); return n;
    case TAG('Y', 'i', 'i', 'i'): tags[n++] = TAG('y', 'i', ' ', ' '); return n;
    case TAG('N', 'k', 'o', 'o'): tags[n++] = TAG('n', 'k', 'o', ' '); return n;
    case TAG('V', 'a', 'i', 'i'): tags[n++] = TAG('v', 'a', 'i', ' '); return n;
    case TAG('H', 'i', 'r', 'a'): /* Hiragana and Katakana share 'kana' */
    case TAG('K', 'a', 'n', 'a'): tags[n++] = TAG('k', 'a', 'n', 'a'); return n;
    default: break;
    }
    /* every other script: its ISO code with the first letter lower case
     * (Hangul -> hang, Khmer -> khmr, Thai -> thai) */
    tags[n++] = script ^ 0x20000000u;
    return n;
}

/* --------------------------------------------------------------- GPOS ----- */

/* ValueRecord fields: xPlacement, yPlacement, xAdvance, yAdvance and
 * four device offsets; the count of 16-bit words a format needs */
static int value_words(uint16_t format)
{
    int n = 0;
    for (int bit = 0; bit < 8; bit++)
        if (format & (1u << bit))
            n++;
    return n;
}

/* A device table's delta in 26.6 px, as HarfBuzz applies it. The third
 * word tells the kind: 0x8000 a VariationIndex (the outer and inner
 * index of a delta set in GDEF's variation store, scaled as a float and
 * rounded once; nothing for a static font); 1 to 3 a hinting table keyed
 * by the pixel size (signed 2-, 4- or 8-bit pixel deltas over a range
 * of sizes, turned into 26.6 px through the em's scale). */
static int device_delta(ctx *c, tab d)
{
    if (!valid(d) || d.len < 6)
        return 0;
    uint16_t kind = rd16(d, 4);
    if (kind == 0x8000) {
        if (!c->var || !c->store)
            return 0;
        double delta = fdk__var_store_delta(c->var, c->store, c->store_len, rd16(d, 0),
                                            rd16(d, 2));
        return (int)roundf((float)delta * c->k.multf);
    }
    if (kind < 1 || kind > 3)
        return 0;
    uint16_t start = rd16(d, 0), end = rd16(d, 2);
    if (!c->ppem || start > end || c->ppem < start || c->ppem > end)
        return 0;
    /* 2^kind bits per value: values per word = 16 >> kind */
    unsigned s = (unsigned)(c->ppem - start), f = kind;
    unsigned per_word = 16u >> f;
    uint32_t word = 6 + 2u * (s / per_word);
    if (word + 2 > d.len)
        return 0;
    unsigned pos = s % per_word;
    unsigned width = 1u << f;
    unsigned mask = (1u << width) - 1;
    int v = (rd16(d, word) >> (16 - (pos + 1) * width)) & mask;
    if ((unsigned)v >= (mask + 1) / 2)
        v -= (int)mask + 1;
    /* whole pixels of a font of ppem pixels per em, in 26.6 px */
    return (int)((int64_t)v * c->k.scale26 / c->ppem);
}

/* add a value record at `off` (format `fmt`) of the table `rec` to a
 * glyph: placement to the offset, advance to the advance, in font units
 * scaled by `k` into 26.6 px; its device tables (offsets from `base`,
 * the record's immediate parent table) correct them by pixel size or by
 * the variation coordinates */
static void apply_value(ctx *c, tab rec, uint32_t off, uint16_t fmt, tab base, fdk_shaped_glyph *g)
{
    uint32_t at = off;
    uint16_t raw[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    for (int bit = 0; bit < 8; bit++) {
        if (!(fmt & (1u << bit)))
            continue;
        raw[bit] = rd16(rec, at);
        at += 2;
    }
    if (fmt & 1)
        g->x_offset += otl_em_scale((int16_t)raw[0], c->k.mult);
    if (fmt & 2)
        g->y_offset += otl_em_scale((int16_t)raw[1], c->k.mult);
    if (fmt & 4)
        g->x_advance += otl_em_scale((int16_t)raw[2], c->k.mult);
    /* yAdvance applies to vertical text, which FDK does not lay out */
    if (fmt & 0x10 && raw[4])
        g->x_offset += device_delta(c, sub(base, raw[4]));
    if (fmt & 0x20 && raw[5])
        g->y_offset += device_delta(c, sub(base, raw[5]));
    if (fmt & 0x40 && raw[6])
        g->x_advance += device_delta(c, sub(base, raw[6]));
}

/* an anchor's coordinates as floats in 26.6 px (as HarfBuzz scales them:
 * the callers round the differences they form); false when the anchor
 * lies outside its table or has an unknown format. Format 1 gives the
 * coordinates; format 3 the coordinates and two device tables (offsets
 * from the anchor's start). Format 2 names a contour point of the glyph
 * whose (hinted) coordinates would replace them: FDK draws unhinted, so
 * the point would only differ from the coordinates by the designer's
 * rounding (DejaVu Sans Bold Oblique: the dagesh's point sits one unit
 * off its anchor, and every Hebrew mark placed through it one or two
 * 26.6 units from where HarfBuzz puts it); the coordinates are used, as
 * HarfBuzz's own OpenType font functions use them (they answer no
 * contour points; only a FreeType-backed HarfBuzz does). */
static bool anchor_xy(ctx *c, tab st, uint32_t off, uint32_t gid, float *x, float *y)
{
    tab a = sub(st, off);
    if (!valid(a) || a.len < 6)
        return false;
    uint16_t fmt = rd16(a, 0);
    (void)gid;
    float k = c->k.multf;
    *x = (float)rds16(a, 2) * k;
    *y = (float)rds16(a, 4) * k;
    if (fmt == 1 || fmt == 2)
        return true;
    if (fmt != 3 || a.len < 10)
        return false;
    uint16_t xd = rd16(a, 6), yd = rd16(a, 8);
    if (xd)
        *x += device_delta(c, sub(a, xd));
    if (yd)
        *y += device_delta(c, sub(a, yd));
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

/* type 1: a single adjustment of the glyph at i */
static bool gpos_single(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    if (ci < 0)
        return false;
    uint16_t fmt = rd16(st, 0), vf = rd16(st, 4);
    int w = value_words(vf);
    uint32_t at;
    if (fmt == 1) {
        at = 6;
    } else if (fmt == 2) {
        uint16_t n = rd16(st, 6);
        if (ci >= n)
            return false;
        at = 8 + 2u * (uint32_t)ci * (uint32_t)w;
    } else {
        return false;
    }
    if (at + 2u * (uint32_t)w > st.len)
        return false;
    apply_value(c, st, at, vf, st, &b->g[i]);
    return true;
}

/* type 2: a pair adjustment of the glyph at i and the next one the
 * lookup sees */
static bool gpos_pair(ctx *c, tab st, size_t i)
{
    buf *b = c->b;
    uint16_t fmt = rd16(st, 0);
    tab cov = sub(st, rd16(st, 2));
    int ci = cov_index(cov, b->g[i].gid);
    matcher m = ctx_matcher(c, i, false);
    size_t j = match_walk(&m, i + 1, 3, 0, (tab){ NULL, 0 }, true);
    if (ci < 0 || j >= b->n)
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
            if (rd16(set, at) != b->g[j].gid)
                continue;
            /* the device offsets of a PairSet's records are from the
             * PairSet, the immediate parent table */
            apply_value(c, set, at + 2, vf1, set, &b->g[i]);
            apply_value(c, set, at + 2 + 2 * w1, vf2, set, &b->g[j]);
            return true;
        }
        return false;
    }
    if (fmt == 2) {
        /* PairPosFormat2: format, coverage, the two value formats,
         * classDef1 and classDef2 offsets, class1Count and
         * class2Count (16 bytes), then the records */
        tab cd1 = sub(st, rd16(st, 8)), cd2 = sub(st, rd16(st, 10));
        uint16_t n1 = rd16(st, 12), n2 = rd16(st, 14);
        uint16_t c1 = class_of(cd1, b->g[i].gid), c2 = class_of(cd2, b->g[j].gid);
        if (c1 >= n1 || c2 >= n2)
            return false;
        /* class1Records: for each class-1 glyph class an array of
         * class2Count pairs, each a ValueRecord1 followed at once by
         * its ValueRecord2 (no offsets) */
        int w1 = value_words(vf1), w2 = value_words(vf2);
        uint32_t at = 16 + 2u * ((uint32_t)c1 * n2 + c2) * (uint32_t)(w1 + w2);
        if (at + 2u * (uint32_t)(w1 + w2) > st.len)
            return false;
        apply_value(c, st, at, vf1, st, &b->g[i]);
        apply_value(c, st, at + 2 * w1, vf2, st, &b->g[j]);
        return true;
    }
    return false;
}

/* type 3: cursive attachment. The glyph at i has an entry anchor; the
 * nearest glyph before it that the lookup sees (j) has an exit anchor,
 * and the two points meet. A lookup not flagged RightToLeft keeps the
 * exit glyph where it is and ends its advance at the exit point (the
 * entry glyph is drawn back to the entry point); a RightToLeft lookup
 * does the mirror image. Across the writing direction the entry glyph
 * rides on the exit glyph's offset: `chain` records that link for the
 * end of the lookup, as the parent may itself still move. */
/* HarfBuzz's reverse_cursive_minor_offset over the attachment chains
 * (`chain` holds each glyph's parent): the glyph at i, a cursive child
 * hanging from an old parent, lets go of it; unless that parent is the
 * new one, the old parent's own chain is reversed the same way and the
 * old parent then hangs from i, its offset the other way round */
static void reverse_cursive(buf *b, int *chain, size_t i, size_t new_parent, int depth)
{
    if (depth > OTL_MAX_DEPTH || chain[i] < 0 || (b->flags[i] & OTL_ATTACHED))
        return;
    size_t old = (size_t)chain[i];
    chain[i] = -1;
    if (old >= b->n || old == new_parent)
        return;
    reverse_cursive(b, chain, old, new_parent, depth + 1);
    b->g[old].y_offset = -b->g[i].y_offset;
    chain[old] = (int)i;
}

static bool gpos_cursive(ctx *c, tab st, size_t i, int *chain)
{
    buf *b = c->b;
    tab cov = sub(st, rd16(st, 2));
    int cn = cov_index(cov, b->g[i].gid);
    uint16_t n = rd16(st, 4);
    if (cn < 0 || cn >= n || 6u + 4u * (uint32_t)n > st.len)
        return false;
    /* EntryExitRecord: an entry and an exit anchor, from the sub-table */
    uint32_t entry = rd16(st, 6 + 4 * cn), exit = 0;
    matcher m = ctx_matcher(c, i, false);
    size_t j = match_walk(&m, i, 3, 0, (tab){ NULL, 0 }, false);
    if (!entry || j >= b->n)
        return false;
    int cx = cov_index(cov, b->g[j].gid);
    if (cx < 0 || cx >= n)
        return false;
    exit = rd16(st, 6 + 4 * cx + 2);
    if (!exit)
        return false;
    float ex, ey, nx, ny; /* the exit of j and the entry of i */
    if (!anchor_xy(c, st, exit, b->g[j].gid, &ex, &ey) ||
        !anchor_xy(c, st, entry, b->g[i].gid, &nx, &ny))
        return false;
    /* the advance arithmetic follows the text direction (as HarfBuzz's),
     * the attachment the sub-table's RightToLeft flag: the exit glyph
     * is the child when the flag is set, the entry glyph otherwise */
    size_t child, parent;
    int y;
    if (!c->rtl) {
        b->g[j].x_advance = (int)roundf(ex) + b->g[j].x_offset;
        int d = (int)roundf(nx) + b->g[i].x_offset;
        b->g[i].x_advance -= d;
        b->g[i].x_offset -= d;
    } else {
        int d = (int)roundf(ex) + b->g[j].x_offset;
        b->g[j].x_advance -= d;
        b->g[j].x_offset -= d;
        b->g[i].x_advance = (int)roundf(nx) + b->g[i].x_offset;
    }
    if (c->p.flag & 0x0001u) {
        child = j;
        parent = i;
        y = (int)roundf(ny - ey);
    } else {
        child = i;
        parent = j;
        y = (int)roundf(ey - ny);
    }
    /* a child that hung from another glyph hands its old chain over
     * first: the old parent, and whatever it hung from up to the new
     * parent, now hangs from the child with its offset reversed (the
     * tree stays a tree) */
    reverse_cursive(b, chain, child, parent, 0);
    chain[child] = (int)parent;
    b->g[child].y_offset = y;
    return true;
}

/* The offsets of the attached glyphs once every lookup has run (as
 * HarfBuzz's propagation): an attached glyph rides on the glyph it is
 * attached to, its offset added to that one's; a mark also draws back
 * by every advance between its base and it, so that a kerning or other
 * adjustment of the base made after the attachment keeps the mark on
 * its anchor. A cursive link's child takes the parent's offset across
 * the writing direction only. The chains form no loop (a parent linked
 * to its child is let go when the child links to it), and a chain
 * propagates once, from its root down. */
static void propagate_one(buf *b, int *chain, size_t i, int depth, bool rtl)
{
    if (chain[i] < 0 || depth >= OTL_MAX_COMPONENTS)
        return;
    size_t j = (size_t)chain[i];
    bool mark = (b->flags[i] & OTL_ATTACHED) != 0;
    chain[i] = -1;
    propagate_one(b, chain, j, depth + 1, rtl);
    if (!mark) {
        b->g[i].y_offset += b->g[j].y_offset;
        return;
    }
    b->g[i].x_offset += b->g[j].x_offset;
    b->g[i].y_offset += b->g[j].y_offset;
    /* the glyphs between the base and the mark: drawn after the base,
     * they have moved the pen on (left to right, the base included);
     * drawn before it (right to left), their advances have still to be
     * crossed from the run's start, the base's own included in its
     * position already */
    if (rtl) {
        for (size_t k = j + 1; k <= i; k++)
            b->g[i].x_offset += b->g[k].x_advance;
    } else {
        for (size_t k = j; k < i; k++)
            b->g[i].x_offset -= b->g[k].x_advance;
    }
}

static void propagate_attachments(buf *b, int *chain, bool rtl)
{
    for (size_t i = 0; i < b->n; i++)
        propagate_one(b, chain, i, 0, rtl);
}

/* GPOS 4 (mark to base), 5 (mark to ligature) and 6 (mark to mark): the
 * mark at i moves so that its anchor meets the anchor of the glyph it
 * attaches to: the nearest glyph before it that is not a mark (4 and 5,
 * whatever the lookup's flags), or for a mark the nearest glyph before
 * it, which must be a mark of the same base or ligature component (6). */
static bool gpos_mark(ctx *c, tab st, size_t i, int type, int *chain)
{
    buf *b = c->b;
    if (rd16(st, 0) != 1)
        return false;
    /* MarkCoverage / Mark1Coverage (the moving glyph), BaseCoverage /
     * LigatureCoverage / Mark2Coverage (the one it attaches to) */
    tab mark_cov = sub(st, rd16(st, 2));
    tab base_cov = sub(st, rd16(st, 4));
    int mi = cov_index(mark_cov, b->g[i].gid);
    if (mi < 0)
        return false;
    size_t j;
    if (type == 6) {
        /* the nearest glyph before, whatever the lookup's flags: it
         * has to be a mark */
        props q = c->p;
        q.flag &= (uint16_t) ~0x000eu;
        matcher m = { b, &q, 0, c->auto_zwnj, c->auto_zwj, c->pos, false, 0 };
        m.mask = c->mask;
        j = match_walk(&m, i, 3, 0, (tab){ NULL, 0 }, false);
        if (j >= b->n || !otl_buf_is_mark(b, j))
            return false;
        if (b->lig) {
            uint32_t a = b->lig[i], d = b->lig[j];
            uint32_t id1 = a >> 16, id2 = d >> 16;
            int c1 = otl_lig_comp(a), c2 = otl_lig_comp(d);
            bool same = id1 == id2 ? (id1 == 0 || c1 == c2)
                                   : (id1 > 0 && c1 == 0) || (id2 > 0 && c2 == 0);
            if (!same)
                return false;
        }
    } else {
        /* ignore marks: the first non-mark before */
        props q = { 0x0008u, -1 };
        matcher m = { b, &q, 0, c->auto_zwnj, c->auto_zwj, c->pos, false, 0 };
        m.mask = c->mask;
        j = match_walk(&m, i, 3, 0, (tab){ NULL, 0 }, false);
        if (j >= b->n || otl_buf_is_mark(b, j))
            return false;
    }
    int bi = cov_index(base_cov, b->g[j].gid);
    if (bi < 0)
        return false;
    uint16_t n_classes = rd16(st, 6);
    tab marks = sub(st, rd16(st, 8));
    tab bases = sub(st, rd16(st, 10));
    uint16_t mcls;
    uint32_t manchor;
    if (n_classes == 0 || !mark_record(marks, mi, n_classes, &mcls, &manchor))
        return false;
    float bx, by, mx, my;
    uint32_t banchor;
    if (type == 5) {
        /* LigatureArray: offsets to a LigatureAttach per ligature; a
         * LigatureAttach holds classCount anchors per component. A mark
         * that followed one component attaches to it (when the ligature
         * is the one the shaper formed and the mark's component lies
         * in it), any other mark to the last component. */
        uint16_t n_lig = valid(bases) ? rd16(bases, 0) : 0;
        if (bi >= n_lig)
            return false;
        uint32_t la_off = rd16(bases, 2 + 2u * (uint32_t)bi);
        tab la = sub(bases, la_off);
        uint16_t n_comp = valid(la) ? rd16(la, 0) : 0;
        if (!la_off || n_comp == 0)
            return false;
        int comp = n_comp - 1;
        if (b->lig) {
            uint32_t mark_lig = b->lig[i], lig_lig = b->lig[j];
            int mark_comp = otl_lig_comp(mark_lig);
            if ((lig_lig >> 16) && lig_lig >> 16 == mark_lig >> 16 && mark_comp)
                comp = (mark_comp < n_comp ? mark_comp : n_comp) - 1;
        }
        uint32_t at = 2 + 2u * n_classes * (uint32_t)comp + 2u * mcls;
        banchor = at + 2 <= la.len ? rd16(la, at) : 0;
        bases = la;
    } else {
        /* BaseArray and Mark2Array: classCount anchors per glyph,
         * offsets from the array's start */
        uint32_t at = 2 + 2u * n_classes * (uint32_t)bi + 2u * mcls;
        banchor = valid(bases) && at + 2 <= bases.len ? rd16(bases, at) : 0;
    }
    if (!banchor || !anchor_xy(c, bases, banchor, b->g[j].gid, &bx, &by) ||
        !anchor_xy(c, marks, manchor, b->g[i].gid, &mx, &my))
        return false;
    /* the anchor difference; the attached glyph's own offset and the
     * advances between it and the mark are brought in once the lookups
     * have run (propagate_attachments), so that a later adjustment of
     * one of them moves the mark with its base. The offsets are set,
     * not added to: a later attachment replaces an earlier one (as in
     * HarfBuzz) */
    b->g[i].x_offset = (int)roundf(bx - mx);
    b->g[i].y_offset = (int)roundf(by - my);
    chain[i] = (int)j;
    b->flags[i] |= OTL_ATTACHED;
    /* an attached mark belongs to its base's cluster (as HarfBuzz
     * reports it): a caret never stops between a base and its mark */
    b->g[i].cluster = b->g[j].cluster;
    return true;
}

/* the lookup `index` at the glyph i (the sub-tables in order until one
 * applies) */
static bool gpos_at(ctx *outer, uint16_t index, size_t i)
{
    if (outer->depth >= OTL_MAX_DEPTH)
        return false;
    tab lk = otl_lookup_table(outer->l, index);
    if (!valid(lk))
        return false;
    ctx c = *outer;
    c.depth++;
    lookup_props(lk, &c.p);
    uint16_t n_subs = otl_lookup_count(lk);
    bool hit = false;
    for (int s = 0; s < n_subs && !hit; s++) {
        int type = 0;
        tab st = otl_lookup_sub(c.l, lk, s, &type);
        if (!valid(st))
            continue;
        if (type == 1)
            hit = gpos_single(&c, st, i);
        else if (type == 2)
            hit = gpos_pair(&c, st, i);
        else if (type == 3)
            hit = gpos_cursive(&c, st, i, outer->chain);
        else if (type >= 4 && type <= 6)
            hit = gpos_mark(&c, st, i, type, outer->chain);
        else if (type == 7 || type == 8) {
            uint16_t fmt = rd16(st, 0);
            if (fmt == 3)
                hit = apply_coverage_chain(&c, st, i, type == 8);
            else if (fmt == 1 || fmt == 2)
                hit = apply_rule_sets(&c, st, i, type == 8);
        }
    }
    return hit;
}

/* Position: applies the adjustments in 26.6 px (font units times `k`)
 * and returns true when GPOS adjusted anything. A font without GPOS has
 * its marks placed by the fallback positioner (true when it moved any).
 * `mark_extents` gives a glyph's control box in font units (NULL: none). */
/* the direction the attachments propagate in: a right-to-left script's
 * (HarfBuzz takes the direction from the script), else the one the
 * characters' bidi classes give the run */
static bool run_rtl(const uint32_t *cps, int n, uint32_t script)
{
    return fdk__script_rtl(script) || fdk__bidi_base(cps, n) == 1;
}

/* does the script's shaper take GPOS chosen under `chosen`? Only the
 * Hebrew shaper pins it to its own script tag */
static bool hebrew_gpos(uint32_t script, uint32_t chosen)
{
    return script != TAG('H', 'e', 'b', 'r') || chosen == TAG('h', 'e', 'b', 'r');
}

/* The stretch feature ('stch') of the Arabic shaper, after its stage:
 * every glyph a multiplication produced is a stretch tile, fixed when it
 * came from an even component of the multiplied glyph and repeating
 * otherwise (a ligature that was multiplied counts its components). */
static void record_stch(buf *b)
{
    for (size_t i = 0; i < b->n; i++) {
        if (!(b->flags[i] & OTL_MULTIPLIED))
            continue;
        uint32_t v = b->lig[i];
        int comp = (v >> 16) ? (int)(v & 0xFu) : (int)(v & 0x7FFFu);
        b->flags[i] |= (uint8_t)(comp % 2 ? OTL_STCH_REPEATING : OTL_STCH_FIXED);
    }
}

#define STCH_ANY (OTL_STCH_FIXED | OTL_STCH_REPEATING)

/* The stretch itself (HarfBuzz's apply_stch), once the glyphs are
 * positioned: the tiles of a run cover the width of the word after them
 * (in reading order: the default ignorables and the word characters up
 * to the first glyph that is neither), the fixed tiles at the start of
 * the run and the repeating ones tiled over what is left of the width,
 * as often as they fit and once more when a copy squeezed in fits
 * better. The tiles take no advance and sit at their offsets from the
 * start of the run, leftwards in a right-to-left run and rightwards in
 * a left-to-right one; the copies follow their tile in reading order
 * and add to the glyph count within the capacity. `flags` are the
 * glyphs' substitution flags from GSUB (the tiles' kind and whether an
 * ignorable was substituted), `adv` their own advances. The new count. */
static size_t apply_stch(buf *b, const int *adv, uint8_t *flags, size_t cap, bool rtl)
{
    size_t n = b->n;
    bool any = false;
    for (size_t i = 0; i < n; i++)
        any |= (flags[i] & STCH_ANY) != 0;
    if (!any || cap < n)
        return n;
    /* the tiles' own advances by position, kept through the insertions */
    int *width = malloc(cap * sizeof *width);
    if (!width)
        return n;
    for (size_t i = 0; i < n; i++)
        width[i] = adv[i];
    /* a tile of the glyph at i; a default ignorable no lookup
     * substituted; a word character (HarfBuzz's general categories for
     * the word the tiles cover) */
    #define STCH_TILE(i) ((flags[i] & STCH_ANY) != 0)
    for (size_t i = 0; i < b->n;) {
        if (!STCH_TILE(i)) {
            i++;
            continue;
        }
        size_t start = i, end;
        int w_fixed = 0, w_repeating = 0, n_repeating = 0, w_total = 0;
        while (i < b->n && STCH_TILE(i)) {
            if (flags[i] & OTL_STCH_FIXED)
                w_fixed += width[i];
            else {
                w_repeating += width[i];
                n_repeating++;
            }
            i++;
        }
        end = i;
        size_t context = i;
        while (context < b->n && !STCH_TILE(context) &&
               ((b->ign[context] && !(flags[context] & OTL_SUBSTITUTED)) ||
                fdk__is_stretch_word(b->cps[context]))) {
            w_total += b->g[context].x_advance;
            context++;
        }
        /* the copies of every repeating tile that fill the width, and
         * the overlap of the copies when one more fits better squeezed */
        int n_copies = 0, overlap = 0;
        int w_remaining = w_total - w_fixed;
        if (w_remaining > w_repeating && w_repeating > 0)
            n_copies = w_remaining / w_repeating - 1;
        int shortfall = w_remaining - w_repeating * (n_copies + 1);
        if (shortfall > 0 && n_repeating > 0) {
            n_copies++;
            int excess = (n_copies + 1) * w_repeating - w_remaining;
            if (excess > 0) {
                overlap = excess / (n_copies * n_repeating);
                w_remaining = 0;
            }
        }
        int x = w_remaining / 2;
        for (size_t k = start; k < end; k++) {
            int w = width[k];
            int repeat = (flags[k] & OTL_STCH_REPEATING) ? 1 + n_copies : 1;
            int step = w - overlap;
            int x0 = rtl ? x - w : x + w;
            b->g[k].x_advance = 0;
            b->g[k].x_offset = x0;
            if (repeat > 1 && otl_buf_room(b, k + 1, (size_t)(repeat - 1))) {
                size_t tail = b->n - (k + 1) - (size_t)(repeat - 1);
                memmove(width + k + repeat, width + k + 1, tail * sizeof *width);
                memmove(flags + k + repeat, flags + k + 1, tail * sizeof *flags);
                for (int r = 1; r < repeat; r++) {
                    size_t at = k + (size_t)r;
                    otl_buf_copy(b, at, k);
                    b->g[at].x_offset = rtl ? x0 - r * step : x0 + r * step;
                    width[at] = w;
                    flags[at] = flags[k];
                }
                /* the run grew by the copies, which are no tiles to
                 * stretch again */
                end += (size_t)(repeat - 1);
                k += (size_t)(repeat - 1);
            } else {
                repeat = 1;
            }
            x = rtl ? x0 - (repeat - 1) * step : x0 + (repeat - 1) * step;
        }
        i = end;
    }
    #undef STCH_TILE
    free(width);
    return b->n;
}

bool fdk__otl_position(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, size_t cap, size_t *count,
                       const uint32_t *cps, const uint32_t *lig, const int *adv, const uint8_t *flags,
                       uint32_t script, uint32_t lang,
                       const uint32_t *tags, const uint32_t *values, int n_tags, otl_scale k,
                       otl_extents_fn extents, void *user, bool *fallback)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47504f53u, &len);
    layout l;
    *fallback = false;
    *count = n;
    if (n == 0)
        return false;
    bool has_gpos = base && len >= 10 && otl_layout_open(&l, base, len, sf->num_glyphs);
    uint32_t script_tags[4];
    uint32_t chosen = has_gpos
                          ? otl_chosen_script(&l, script_tags, otl_script_tags(script, script_tags))
                          : fdk__otl_script_tag(sf, script);
    /* the Hebrew shaper takes GPOS only from a script system of its own
     * (no DFLT or latn fallback: a font without one gets its marks by
     * the fallback positioner, as HarfBuzz does) */
    has_gpos = has_gpos && hebrew_gpos(script, chosen);
    bool stretch = false;
    if (flags)
        for (size_t i = 0; i < n; i++)
            stretch |= (flags[i] & (OTL_STCH_FIXED | OTL_STCH_REPEATING)) != 0;
    if (has_gpos) {
        /* the font positions: the default GPOS features in one stage, in
         * index order (the common ones and the horizontal ones), then the
         * user's features */
        static const uint32_t defaults[] = {
            0x6162766du /* abvm */, 0x626c776du /* blwm */, 0x63636d70u /* ccmp */,
            0x6c6f636cu /* locl */, 0x6d61726bu /* mark */, 0x6d6b6d6bu /* mkmk */,
            0x63757273u /* curs */, 0x6b65726eu /* kern */, 0x64697374u /* dist */
        };
        uint32_t want[sizeof defaults / sizeof defaults[0] + 32];
        uint32_t alt[sizeof defaults / sizeof defaults[0] + 32];
        int nw = 0;
        for (size_t d = 0; d < sizeof defaults / sizeof defaults[0]; d++) {
            bool skip = false;
            for (int u = 0; u < n_tags; u++)
                skip |= tags[u] == defaults[d];
            if (!skip && nw < (int)(sizeof want / sizeof want[0])) {
                want[nw] = defaults[d];
                alt[nw] = 1;
                nw++;
            }
        }
        for (int u = 0; u < n_tags && nw < (int)(sizeof want / sizeof want[0]); u++) {
            if (values && !values[u])
                continue;
            want[nw] = tags[u];
            alt[nw] = values ? values[u] : 1;
            nw++;
        }
        stage_lookup stage[OTL_MAX_LOOKUPS];
        int ns = otl_collect(&l, chosen, lang, want, alt, nw, stage, OTL_MAX_LOOKUPS);
        gdef gd;
        otl_gdef_open(&gd, sf);
        buf b;
        if (!otl_buf_open(&b, g, n, cap, &gd, (uint32_t *)cps, (uint32_t *)lig, false))
            return false;
        ctx c = { .l = &l, .b = &b, .alternate = 1, .p = { 0, -1 }, .pos = true, .k = k,
                  .rtl = run_rtl(cps, (int)n, script), .mask = 1,
                  .store = gd.var_store.base, .store_len = gd.var_store.len, .var = sf->var,
                  .ppem = (k.scale26 + 32) >> 6, .sf = sf, .auto_zwnj = true, .auto_zwj = true,
                  .form = FORM_NONE };
        int *chain = malloc(n * sizeof *chain);
        bool any = false;
        c.chain = chain;
        if (chain) {
            /* the attachments of the whole run (a later attachment of a
             * glyph replaces the earlier one) */
            for (size_t i = 0; i < n; i++)
                chain[i] = -1;
            /* the shapers that zero the marks by GDEF before the
             * positioning (HarfBuzz's rule for the USE and Myanmar
             * shapers: a spacing mark loses its advance, whatever the
             * font's metrics say) */
            if (fdk__shaper_zero_marks(script, fdk__otl_script_tag(sf, script)) == 1) {
                for (size_t i = 0; i < n; i++)
                    if (otl_buf_is_mark(&b, i))
                        b.g[i].x_advance = 0;
            }
            for (int q = 0; q < ns; q++) {
                tab table = otl_lookup_table(&l, stage[q].index);
                if (!valid(table))
                    continue;
                ctx run = c;
                run.depth = 0;
                run.alternate = stage[q].alternate;
                run.mask = stage[q].mask;
                lookup_props(table, &run.p);
                for (size_t i = 0; i < n; i++)
                    if ((b.mask[i] & run.mask) && !buf_skipped(&b, i, &run.p))
                        any |= gpos_at(&run, stage[q].index, i);
            }
            /* the marks' advances are zeroed after positioning (HarfBuzz's
             * rule for the simple shapers: fonts nearly always set one, a
             * glyph the font lacks or a spacing mark has another), the
             * default ignorables take no room, and the attachments are
             * resolved last, over these final advances. The shaper is the
             * one GSUB's script chose (a complex shaper keeps the marks'
             * advances even when GPOS knows another script) */
            if (fdk__shaper_zero_marks(script, fdk__otl_script_tag(sf, script)) == 2) {
                for (size_t i = 0; i < n; i++)
                    if (otl_buf_is_mark(&b, i))
                        b.g[i].x_advance = 0;
            }
            for (size_t i = 0; i < n; i++)
                if (b.ign[i])
                    b.g[i].x_advance = 0;
            propagate_attachments(&b, chain, run_rtl(cps, (int)n, script));
            free(chain);
            /* the Syriac stretch last, over the final advances */
            if (stretch)
                n = apply_stch(&b, adv, (uint8_t *)flags, cap, run_rtl(cps, (int)n, script));
        }
        *count = n;
        otl_buf_close(&b);
        return any;
    }
    /* no GPOS: the marks lose their advances first, shifted back over
     * the glyph before them, and the fallback positioner then places
     * them by their extents (the complex shapers that do not fall back
     * keep them where that shift put them) */
    bool moved = false;
    if (fdk__shaper_zero_marks(script, chosen) != 0) {
        /* a mark by GDEF, or without GDEF classes by its character
         * (a non-spacing mark that is not default-ignorable) */
        gdef gd;
        otl_gdef_open(&gd, sf);
        bool rtl = run_rtl(cps, (int)n, script);
        for (size_t i = 0; i < n; i++) {
            bool mark = gd.has_classes ? otl_gdef_class(&gd, g[i].gid) == GDEF_MARK
                                       : fdk__mark_category(cps[i]) == 1 &&
                                             !(cps[i] >= 0x80 && fdk__is_ignorable(cps[i]));
            if (!mark)
                continue;
            /* the shift keeps the ink in place in a left-to-right run; a
             * right-to-left one loses the advance alone, as HarfBuzz
             * adjusts no offsets when zeroing there */
            if (!rtl)
                g[i].x_offset -= g[i].x_advance;
            g[i].x_advance = 0;
        }
    }
    if (fdk__shaper_fallback_position(script, chosen)) {
        moved = fdk__mark_fallback(sf, g, n, cps, lig, adv, k, extents, user,
                                   run_rtl(cps, (int)n, script));
        *fallback = moved;
    }
    if (stretch) {
        gdef gd;
        otl_gdef_open(&gd, sf);
        buf b;
        if (otl_buf_open(&b, g, n, cap, &gd, (uint32_t *)cps, (uint32_t *)lig, false)) {
            n = apply_stch(&b, adv, (uint8_t *)flags, cap, run_rtl(cps, (int)n, script));
            otl_buf_close(&b);
        }
    }
    *count = n;
    return moved;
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
        if (!otl_layout_open(&l, base, len, sf->num_glyphs))
            continue;
        any = true;
        int rec = script_record(&l, &script, 1);
        if (rec < 0)
            continue;
        tab ls = language_system(&l, rec, 0);
        if (!valid(ls))
            continue;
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


/* ------------------------------------------------------------ substitute ---
 * The GSUB run of a buffer: the complex-script shapers drive their own
 * stages (fdk__shaper_substitute); the default and the Arabic shapers
 * apply the plan above. The glyph ids in the buffer are the cmap's, the
 * advances are refreshed by the caller. */
#include "arabic_fallback.inc"
#include "arabic_win1256.inc"

/* the glyph ids of a fallback table's characters: a row counts only
 * when the font's cmap has its first character, its components and its
 * ligature (as HarfBuzz synthesizes its lookups); the count of rows that do */
static int fallback_ligature_gids(const fdk_sfnt *sf, const fdk_fallback_lig *rows, int n_rows,
                                  uint16_t gids[][4], uint8_t n_comp[], int max)
{
    int n = 0;
    for (int r = 0; r < n_rows && n < max; r++) {
        uint32_t first = fdk__cmap_lookup(sf, rows[r].first);
        uint32_t lig = fdk__cmap_lookup(sf, rows[r].ligature);
        if (!first || first >= sf->num_glyphs || !lig || lig >= sf->num_glyphs)
            continue;
        bool ok = true;
        for (int c = 0; c < rows[r].n; c++) {
            gids[n][c] = (uint16_t)fdk__cmap_lookup(sf, rows[r].comp[c]);
            ok &= gids[n][c] != 0 && gids[n][c] < sf->num_glyphs;
        }
        if (!ok)
            continue;
        gids[n][2] = (uint16_t)first;
        gids[n][3] = (uint16_t)lig;
        n_comp[n] = rows[r].n;
        n++;
    }
    return n;
}

/* the ligatures of one fallback table over the buffer: a row's first
 * glyph followed by its components (the marks between passed over when
 * `skip_marks`, as the lookups' IgnoreMarks flag asks) becomes the
 * ligature, the components going and their clusters joining its */
static bool fallback_ligate(buf *b, const uint16_t gids[][4], const uint8_t n_comp[], int n,
                            bool skip_marks)
{
    bool any = false;
    for (size_t i = 0; i + 1 < b->n; i++) {
        for (int r = 0; r < n; r++) {
            if (gids[r][2] != b->g[i].gid)
                continue;
            size_t at[2], j = i + 1;
            bool ok = true;
            for (int c = 0; c < n_comp[r] && ok; c++) {
                if (skip_marks)
                    while (j < b->n && otl_buf_is_mark(b, j))
                        j++;
                ok = j < b->n && gids[r][c] == b->g[j].gid;
                at[c] = j;
                j++;
            }
            if (!ok)
                continue;
            otl_buf_merge_clusters(b, i, at[n_comp[r] - 1] + 1);
            for (int c = n_comp[r] - 1; c >= 0; c--)
                otl_buf_erase(b, at[c], 1);
            b->g[i].gid = gids[r][3];
            b->flags[i] |= OTL_SUBSTITUTED | OTL_LIGATED;
            if (b->lig)
                b->lig[i] = ((uint32_t)b->next_lig_id++ << 16) | OTL_LIG_BASE | n_comp[r];
            any = true;
            break;
        }
    }
    return any;
}

/* The Arabic fallback (HarfBuzz's arabic_fallback_shape), for a font
 * whose GSUB has none of the joining features: the letters take the
 * glyph of their form's presentation-form character and the mandatory
 * ligatures form from the glyphs of their parts, whatever of them the
 * font's cmap has. `missing` has a bit for each feature the font lacks,
 * in the order init, medi, fina, isol, rlig. The forms come first, each
 * over the glyphs of its form, then the ligatures of three letters, of
 * two and of shadda with a vowel mark (which pass no marks over). */
static bool arabic_fallback(buf *b, const fdk_sfnt *sf, uint8_t missing)
{
    static const uint8_t forms_of[4] = { FORM_INIT, FORM_MEDI, FORM_FINA, FORM_ISOL };
    enum { N_LETTERS = 0x6D4 - 0x621 };
    uint16_t letter[N_LETTERS], form[N_LETTERS][4];
    for (int u = 0; u < N_LETTERS; u++) {
        letter[u] = (uint16_t)fdk__cmap_lookup(sf, (uint32_t)(0x621 + u));
        for (int f = 0; f < 4; f++) {
            uint32_t s = arabic_fallback_forms[u][f];
            uint32_t gid = s ? fdk__cmap_lookup(sf, s) : 0;
            form[u][f] = (uint16_t)(gid && gid != letter[u] && gid < sf->num_glyphs ? gid : 0);
        }
    }
    bool any = false;
    for (int f = 0; f < 4; f++) {
        if (!(missing & (1u << f)))
            continue;
        for (size_t i = 0; i < b->n; i++) {
            if (b->form[i] != forms_of[f] || otl_buf_is_mark(b, i))
                continue;
            for (int u = 0; u < N_LETTERS; u++) {
                if (letter[u] && letter[u] == b->g[i].gid && form[u][f]) {
                    b->g[i].gid = form[u][f];
                    b->flags[i] |= OTL_SUBSTITUTED;
                    any = true;
                }
            }
        }
    }
    if (missing & (1u << 4)) {
        uint16_t gids[64][4];
        uint8_t n_comp[64];
        int n = fallback_ligature_gids(sf, arabic_fallback_ligature3,
                                       ARABIC_FALLBACK_LIGATURE3_N, gids, n_comp, 64);
        any |= fallback_ligate(b, gids, n_comp, n, true);
        n = fallback_ligature_gids(sf, arabic_fallback_ligature,
                                   ARABIC_FALLBACK_LIGATURE_N, gids, n_comp, 64);
        any |= fallback_ligate(b, gids, n_comp, n, true);
        n = fallback_ligature_gids(sf, arabic_fallback_ligature_mark,
                                   ARABIC_FALLBACK_LIGATURE_MARK_N, gids, n_comp, 64);
        any |= fallback_ligate(b, gids, n_comp, n, false);
    }
    if (any)
        otl_buf_reclass(b);
    return any;
}

/* The Windows-1256 Arabic fonts (HarfBuzz's arabic_fallback_plan_init_win1256,
 * which it builds on Windows only): the fonts Windows shipped before
 * Unicode cmaps number their glyphs after the code page and carry no
 * GSUB, so alef is glyph 199, lam 225, alef maksura 236, yeh 237 and
 * sukun 250. Their positional forms and ligatures are the table's
 * (arabic_win1256.inc), applied in the order of HarfBuzz's manifest:
 * the lam-alef ligatures, the initial, medial and final forms over the
 * glyphs of each form (marks passed over), then the ligatures of shadda
 * with a vowel mark (which pass none over). A form beyond the font's
 * glyphs is not substituted. */
static bool win1256_font(const fdk_sfnt *sf)
{
    for (int i = 0; i < WIN1256_DETECTION_N; i++) {
        uint32_t gid = fdk__cmap_lookup(sf, win1256_detection[i][0]);
        if (gid != win1256_detection[i][1] || gid >= sf->num_glyphs)
            return false;
    }
    return true;
}

static bool win1256_forms(buf *b, const fdk_sfnt *sf, uint8_t form, const uint16_t rows[][2],
                          int n)
{
    bool any = false;
    for (size_t i = 0; i < b->n; i++) {
        if (b->form[i] != form || otl_buf_is_mark(b, i))
            continue;
        for (int r = 0; r < n; r++) {
            if (rows[r][0] == b->g[i].gid && rows[r][1] < sf->num_glyphs) {
                b->g[i].gid = rows[r][1];
                b->flags[i] |= OTL_SUBSTITUTED;
                any = true;
                break;
            }
        }
    }
    return any;
}

static bool win1256_ligatures(buf *b, const fdk_sfnt *sf, const uint16_t rows[][3], int n,
                              bool skip_marks)
{
    uint16_t gids[8][4];
    uint8_t n_comp[8];
    int m = 0;
    for (int r = 0; r < n && m < 8; r++) {
        if (rows[r][2] >= sf->num_glyphs)
            continue;
        gids[m][0] = rows[r][1];
        gids[m][2] = rows[r][0];
        gids[m][3] = rows[r][2];
        n_comp[m] = 1;
        m++;
    }
    return fallback_ligate(b, gids, n_comp, m, skip_marks);
}

static bool arabic_fallback_win1256(buf *b, const fdk_sfnt *sf)
{
    if (!win1256_font(sf))
        return false;
    bool any = win1256_ligatures(b, sf, win1256_lam_alef, WIN1256_LAM_ALEF_N, true);
    any |= win1256_forms(b, sf, FORM_INIT, win1256_init_medi, WIN1256_INIT_MEDI_N);
    any |= win1256_forms(b, sf, FORM_INIT, win1256_init, WIN1256_INIT_N);
    any |= win1256_forms(b, sf, FORM_MEDI, win1256_init_medi, WIN1256_INIT_MEDI_N);
    any |= win1256_forms(b, sf, FORM_MEDI, win1256_medi, WIN1256_MEDI_N);
    any |= win1256_forms(b, sf, FORM_MEDI, win1256_medi_fina_lam_alef, WIN1256_MEDI_FINA_LAM_ALEF_N);
    any |= win1256_forms(b, sf, FORM_FINA, win1256_fina, WIN1256_FINA_N);
    any |= win1256_forms(b, sf, FORM_FINA, win1256_medi_fina_lam_alef, WIN1256_MEDI_FINA_LAM_ALEF_N);
    any |= win1256_ligatures(b, sf, win1256_shadda, WIN1256_SHADDA_N, false);
    if (any)
        otl_buf_reclass(b);
    return any;
}

size_t fdk__otl_substitute(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, size_t cap,
                           uint32_t *cps, uint32_t *lig, uint8_t *flags, uint32_t script, uint32_t lang,
                           const uint32_t *tags, const uint32_t *values, int n_tags)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47535542u, &len);
    layout l;
    bool has_gsub = otl_layout_open(&l, base, len, sf->num_glyphs);
    if (n == 0 || cap < n)
        return n;
    uint32_t script_tags[4];
    uint32_t chosen = otl_chosen_script(&l, script_tags, otl_script_tags(script, script_tags));
    bool complex = fdk__shaper_complex(script, chosen);
    /* the complex shapers reorder and insert their dotted circles with
     * or without a GSUB table (an empty one shapes nothing, as HarfBuzz
     * does); the default shapers have nothing to do without one, but
     * the Arabic shaper joins the letters and falls back on the
     * presentation forms whatever the font's GSUB holds */
    if (!complex && (!has_gsub || !l.n_lookups) && script != TAG('A', 'r', 'a', 'b'))
        return n;
    gdef gd;
    otl_gdef_open(&gd, sf);
    buf b;
    if (!otl_buf_open(&b, g, n, cap, &gd, cps, lig, complex))
        return n;
    if (complex) {
        switch (fdk__shaper_kind(script, chosen)) {
        case SHAPER_INDIC:
            n = fdk__shaper_substitute_indic(&b, &l, sf, script, chosen, lang, tags, values, n_tags);
            break;
        case SHAPER_USE:
            n = fdk__shaper_substitute_use(&b, &l, sf, script, chosen, lang, tags, values, n_tags);
            break;
        case SHAPER_KHMER:
            n = fdk__shaper_substitute_khmer(&b, &l, sf, chosen, lang, tags, values, n_tags);
            break;
        case SHAPER_MYANMAR:
            n = fdk__shaper_substitute_myanmar(&b, &l, sf, chosen, lang, tags, values, n_tags);
            break;
        default:
            break;
        }
        otl_buf_close(&b);
        return n;
    }
    /* the default features in the shapers' stages, then the user's
     * features (a user feature takes the place of the default of its
     * tag: value 0 switches it off) */
    /* the Arabic shaper applies to Arabic even in a font without an
     * Arabic script system (its joining is not the font's to provide);
     * Syriac only when the font has its script */
    simple_shaper shaper =
        script == TAG('A', 'r', 'a', 'b') ||
                (script == TAG('S', 'y', 'r', 'c') && chosen != OTL_DFLT_TAG && chosen != OTL_LATN_TAG)
            ? SIMPLE_ARABIC
            : fdk__shaper_kind(script, chosen) == SHAPER_HANGUL ? SIMPLE_HANGUL : SIMPLE_DEFAULT;
    plan p;
    memset(&p, 0, sizeof p);
    plan_gsub(&p, &l, shaper, chosen, lang, tags, values, n_tags);
    ctx c = { .l = &l, .b = &b, .alternate = 1, .p = { 0, -1 }, .mask = 1,
              .auto_zwnj = true, .auto_zwj = true, .form = FORM_NONE };
    for (int s = 0; s + 1 < p.n_stage; s++) {
        /* the stretch feature's stage: its multiplications record their
         * components, and the shaper's pass after it tells the tiles
         * apart (even components are fixed, odd ones repeat) */
        c.stch = shaper == SIMPLE_ARABIC && s == 0 && p.stage[1] > p.stage[0];
        otl_apply_stage(&c, p.lk + p.stage[s], p.stage[s + 1] - p.stage[s]);
        if (c.stch && b.lig)
            record_stch(&b);
        c.stch = false;
        /* the Arabic fallback after the required ligatures: a font
         * without any of the joining features shapes through the
         * presentation forms, or — when its cmap has none — through the
         * glyph table of the Windows-1256 fonts (HarfBuzz runs the
         * fallback only when every joining feature is missing) */
        if (shaper == SIMPLE_ARABIC && s == 9 && p.missing == 31 &&
            script == TAG('A', 'r', 'a', 'b') && !arabic_fallback(&b, sf, p.missing))
            arabic_fallback_win1256(&b, sf);

    }
    /* the user's features, in their order */
    for (int u = 0; u < n_tags; u++) {
        if (!values || !values[u])
            continue;
        plan q;
        memset(&q, 0, sizeof q);
        plan_user(&q, &l, chosen, lang, tags[u], values[u]);
        for (int i = 0; i < q.n; i++)
            q.lk[i].form = feature_form(tags[u]);
        otl_apply_stage(&c, q.lk, q.n);
    }
    n = b.n;
    if (flags)
        memcpy(flags, b.flags, n);
    otl_buf_close(&b);
    return n;
}

/* does the font's GPOS or GSUB have a mark feature for the script (as
 * HarfBuzz's plan asks: a font without one gets the Hebrew presentation
 * forms composed) */
bool fdk__otl_has_mark(const fdk_sfnt *sf, uint32_t script, uint32_t lang)
{
    static const uint32_t tables[2] = { 0x47504f53u, 0x47535542u };
    for (int t = 0; t < 2; t++) {
        uint32_t len;
        const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, tables[t], &len);
        layout l;
        uint32_t script_tags[4];
        if (!otl_layout_open(&l, base, len, sf->num_glyphs))
            continue;
        uint32_t chosen = otl_chosen_script(&l, script_tags, otl_script_tags(script, script_tags));
        uint16_t lookups[OTL_MAX_LOOKUPS];
        if (otl_feature_lookups(&l, chosen, lang, 0x6d61726bu /* mark */, 1, lookups, OTL_MAX_LOOKUPS) > 0)
            return true;
    }
    return false;
}

uint32_t fdk__otl_script_tag(const fdk_sfnt *sf, uint32_t script)
{
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47535542u, &len);
    layout l;
    uint32_t tags[4];
    if (!otl_layout_open(&l, base, len, sf->num_glyphs))
        return 0;
    return otl_chosen_script(&l, tags, otl_script_tags(script, tags));
}

bool fdk__otl_gpos_kern(const fdk_sfnt *sf, uint32_t script, uint32_t lang, const uint32_t *tags,
                        const uint32_t *values, int n_tags)
{
    for (int u = 0; u < n_tags; u++)
        if (tags[u] == 0x6b65726eu /* kern */ && values && values[u] == 0)
            return false;
    uint32_t len;
    const uint8_t *base = fdk__find_table((fdk_sfnt *)sf, 0x47504f53u, &len);
    layout l;
    uint32_t script_tags[4];
    if (!otl_layout_open(&l, base, len, sf->num_glyphs))
        return false;
    uint32_t chosen = otl_chosen_script(&l, script_tags, otl_script_tags(script, script_tags));
    uint16_t lookups[OTL_MAX_LOOKUPS];
    return hebrew_gpos(script, chosen) &&
           otl_feature_lookups(&l, chosen, lang, 0x6b65726eu, 1, lookups, OTL_MAX_LOOKUPS) > 0;
}
