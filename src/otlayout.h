/*
 * FDK — OpenType layout internals (otlayout.c) shared with the
 * complex-script shapers (shaper_indic.c, ...): the tables, the glyph
 * buffer and the lookup application they drive. Not installed, not
 * public API.
 */
#ifndef FDK_OTLAYOUT_H
#define FDK_OTLAYOUT_H

#include "fdk/fdk.h"
#include "fdk_font.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------- the tables --- */

typedef struct {
    const uint8_t *base;
    uint32_t len;
} tab;

uint16_t otl_rd16(tab t, uint32_t off);
uint32_t otl_rd32(tab t, uint32_t off);
int16_t otl_rds16(tab t, uint32_t off);
tab otl_sub(tab t, uint32_t off);
bool otl_valid(tab t);
int otl_cov_index(tab c, uint32_t gid);
uint16_t otl_class_of(tab d, uint32_t gid);

#define OTL_DFLT_TAG 0x44464c54u
#define OTL_LATN_TAG 0x6c61746eu

/* GDEF: GlyphClassDef (1 base, 2 ligature, 3 mark, 4 component),
 * MarkAttachClassDef and, from version 1.2 on, MarkGlyphSetsDef. */
#define GDEF_BASE 1
#define GDEF_LIGATURE 2
#define GDEF_MARK 3
#define GDEF_COMPONENT 4

/* The em scaling of a font at a size, as HarfBuzz computes it: the size
 * in 26.6 px, the fixed-point multiplier it derives from it (the scale
 * as 16.16 of the em, truncated) and the floating-point one. */
typedef struct {
    int32_t scale26;
    int64_t mult;
    float multf;
} otl_scale;

otl_scale otl_scale_at(int px266, int upem);

/* a font-unit value in 26.6 px, rounded as HarfBuzz rounds it */
static inline int otl_em_scale(int32_t v, int64_t mult)
{
    return (int)((v * mult + 32768) >> 16);
}


typedef struct {
    tab classes, attach, sets;
    tab var_store; /* the item variation store of version 1.3 (GPOS's
                    * VariationIndex device tables name its delta sets) */
    uint16_t n_sets;
    bool has_classes;
} gdef;

void otl_gdef_open(gdef *g, const fdk_sfnt *sf);
uint8_t otl_gdef_class(const gdef *g, uint32_t gid);
bool otl_gdef_mark_in_set(const gdef *g, int set, uint32_t gid);

/* ------------------------------------------------------------ the buffer ---
 * The glyphs with what the lookups need beside them: the GDEF class
 * (refreshed from the glyph ids after every substitution), the Unicode
 * properties of the glyph's character (a mark's category, a
 * default-ignorable, the joining type) and for a mark the ligature and
 * the component it belongs to (a ligature id in the high half, the
 * component number in the low; both 0 for the mark of a plain base).
 * A complex shaper adds the per-glyph category and position it
 * classifies by, the feature masks and the syllable serials. */
#define OTL_SUBSTITUTED 1 /* a substitution changed the glyph */
#define OTL_LIGATED 2     /* it is a ligature */
#define OTL_MULTIPLIED 4  /* a multiple substitution produced it */
#define OTL_ATTACHED 8    /* (GPOS) its chain entry is the glyph a mark attached to */
#define OTL_STCH_FIXED 16    /* a stretch tile of the Syriac 'stch' feature: fixed */
#define OTL_STCH_REPEATING 32 /* ... one that repeats to fill the width */

/* The ligature property of a glyph (buf.lig): the ligature's id in the
 * upper half; in the lower one a ligature's own component count with
 * OTL_LIG_BASE set, or else the component (from 1) a mark between or
 * after the components belongs to. A ligature's own component is 0 (as
 * HarfBuzz's). */
#define OTL_LIG_BASE 0x8000u
static inline int otl_lig_comp(uint32_t v)
{
    return (v & OTL_LIG_BASE) ? 0 : (int)(v & 0x7fffu);
}
static inline int otl_lig_ncomps(uint32_t v)
{
    return (v & OTL_LIG_BASE) && (v & 0x7fffu) > 1 ? (int)(v & 0x7fffu) : 1;
}

typedef struct {
    fdk_shaped_glyph *g;
    size_t n, cap;
    int *components;   /* the characters a glyph came from (a ligature: the sum) */
    uint8_t *done;     /* the glyph was substituted by the lookup running */
    uint8_t *cls;      /* GDEF_BASE, GDEF_LIGATURE, GDEF_MARK, ... or 0 */
    uint8_t *guess;    /* bits: 1 the character is a mark (Mn, Mc, Me), 2 non-spacing (Mn) */
    uint8_t *ign;      /* 0 none, 1 default-ignorable, 2 one hidden from GPOS only */
    uint8_t *joining;  /* the character's Unicode joining type */
    uint8_t *form;     /* the contextual form it takes: 1 isol, 2 fina, 3 init, 4 medi */
    uint8_t *flags;    /* OTL_SUBSTITUTED, ... */
    uint8_t *cat;      /* the shaper's syllabic category (indic_tables.h) */
    uint8_t *pos;      /* the shaper's visual position (IPOS_*) */
    uint32_t *lig;     /* (ligature id << 16) | component */
    uint32_t *cps;     /* each glyph's character (the caller's array; it travels
                        * with the glyphs through the substitutions) */
    uint32_t *mask;    /* the feature bits that apply (bit 0: every feature) */
    uint16_t *syl;     /* the syllable the glyph belongs to */
    gdef *gd;
    uint16_t next_lig_id;
} buf;

bool otl_buf_is_mark(const buf *b, size_t i);
void otl_buf_reclass(buf *b);
void otl_buf_erase(buf *b, size_t at, size_t count);
bool otl_buf_room(buf *b, size_t at, size_t count);
void otl_buf_merge_clusters(buf *b, size_t start, size_t end);
/* copy every property of the glyph at `from` over the one at `to` (the
 * shapers' reorders) */
void otl_buf_copy(buf *b, size_t to, size_t from);
/* the glyph at `from` to `to`, the ones between shifting one place
 * towards `from`; the glyphs of [start, end) in the other order */
void otl_buf_move(buf *b, size_t from, size_t to);
void otl_buf_reverse(buf *b, size_t start, size_t end);
/* the arrays of a buffer over `cap` glyphs (false when one is missing) */
bool otl_buf_open(buf *b, fdk_shaped_glyph *g, size_t n, size_t cap, gdef *gd,
                  uint32_t *cps, uint32_t *lig, bool complex);
void otl_buf_close(buf *b);

/* The contextual forms of the cursive scripts (Arabic, Syriac, ...).
 * A joining letter takes the isolated, final, initial or medial form;
 * the Syriac alaph and the letters after it the final or medial form
 * of the second or third kind (fin2, fin3, med2). */
#define FORM_NONE 0
#define FORM_ISOL 1
#define FORM_FINA 2
#define FORM_INIT 3
#define FORM_MEDI 4
#define FORM_FIN2 5
#define FORM_FIN3 6
#define FORM_MED2 7
/* the Hangul jamo a syllable was left as (the ljmo, vjmo and tjmo
 * features apply to them) */
#define FORM_LJMO 8
#define FORM_VJMO 9
#define FORM_TJMO 10

void otl_buf_joining(buf *b);
/* the Mongolian variation selectors take the form of the glyph before them */
void otl_buf_mongolian_selectors(buf *b);

/* ------------------------------------------------------ the lookup flags --- */
typedef struct {
    uint16_t flag;
    int mark_set;
} props;

/* the matcher of a lookup's sequences: the glyphs the lookup does not
 * ignore, within one syllable when `syl` is set, passing over the
 * default-ignorables the lookup does not name (ZWJ and ZWNJ unless the
 * shaper keeps them, the hidden ones in GPOS) */
typedef struct {
    const buf *b;
    const props *p;
    uint16_t syl;
    bool auto_zwnj, auto_zwj, gpos;
    bool context; /* a backtrack or lookahead sequence: it passes over
                   * the ZWJ whether or not the feature keeps it */
    uint32_t mask; /* the feature mask every glyph of an input sequence
                    * carries (as HarfBuzz's skipping iterator asks); the
                    * backtrack and lookahead sequences take any glyph */
} matcher;

/* the next position from `from` on whose glyph is `want` (by id, or by
 * its class in `classes` when they are given); b->n when there is none
 * or a glyph that is not passed over fails the match */
size_t otl_match_next(const matcher *m, size_t from, uint16_t want, tab classes);
/* the position before `from` (b->n at the start, or on a mismatch) */
size_t otl_match_prev(const matcher *m, size_t from, uint16_t want, tab classes);
/* the positions of an input sequence of `count` glyphs from i (the
 * glyphs the lookup sees) */
bool otl_input_positions(const matcher *m, size_t i, int count, tab classes,
                         const uint16_t *want, size_t *pos);

/* ------------------------------------------------------------- the layout --- */

#define OTL_MAX_LOOKUPS 96
#define OTL_MAX_DEPTH 4
#define OTL_MAX_COMPONENTS 32

typedef struct {
    tab table; /* GSUB or GPOS */
    tab feature_list, lookup_list;
    uint16_t n_features, n_lookups, num_glyphs;
    uint16_t lookup[OTL_MAX_LOOKUPS]; /* the lookups to apply, in order */
    uint32_t lookup_alt[OTL_MAX_LOOKUPS]; /* the alternate each chooses */
    uint32_t lookup_tag[OTL_MAX_LOOKUPS]; /* the feature each comes from */
    int n_lookup;
} layout;

bool otl_layout_open(layout *l, const uint8_t *base, uint32_t len, uint16_t num_glyphs);
/* the script of a layout table: the first of the candidate tags the
 * table has, else DFLT, else latn (what the lookups apply under) */
uint32_t otl_chosen_script(layout *l, const uint32_t *tags, int n_tags);
/* the lookups of one feature for a script and a language (into `out`,
 * at most `cap`; the count) */
int otl_feature_lookups(layout *l, uint32_t script, uint32_t lang, uint32_t tag, uint32_t alternate,
                        uint16_t *out, int cap);
tab otl_lookup_table(layout *l, uint16_t index);
tab otl_lookup_sub(layout *l, tab lk, int s, int *type);
uint16_t otl_lookup_count(tab lk);
/* would the lookup substitute this sequence of glyphs? With
 * `zero_context` only a rule without backtrack and lookahead counts. */
bool otl_would_substitute(layout *l, uint16_t index, const uint16_t *glyphs, int n,
                          bool zero_context);

/* a lookup of a stage: which glyphs it applies to (bit 0 = every glyph
 * the feature covers) and how its sequences treat the joiners */
typedef struct {
    uint16_t index;
    uint32_t mask;
    uint32_t alternate;
    bool auto_zwnj, auto_zwj, per_syllable;
    uint8_t form; /* the contextual form it applies to (FORM_NONE: any glyph) */
} stage_lookup;

/* the lookups of the features `want` for a script and a language, in
 * the order given (a stage applies them sorted by index, each once) */
int otl_collect(layout *l, uint32_t script, uint32_t lang, const uint32_t *want,
                const uint32_t *alternate, int n_want, stage_lookup *out, int cap);
void otl_sort_stage(stage_lookup *lk, int n);
/* did the user set the feature `tag`? Its value then (the shapers ask
 * before they plan a feature the user may have switched off) */
bool otl_user_value(const uint32_t *tags, const uint32_t *values, int n_tags, uint32_t tag,
                    uint32_t *value);

typedef struct {
    layout *l;
    buf *b;
    int depth;
    uint32_t alternate; /* the alternate value of the lookup being applied */
    props p;            /* its flags */
    bool pos;           /* GPOS (positioning) when set, GSUB otherwise */
    bool rtl;           /* (GPOS) the run reads right to left */
    bool stch;          /* a multiple substitution records its components
                         * (the stretch feature; the shaper's pass after
                         * the lookup then tells the tiles apart) */
    otl_scale k;        /* font units to 26.6 px (GPOS) */
    /* GPOS device tables: GDEF's variation store and the font's variable
     * state (NULL for a static font), and the pixel size the hinting
     * device tables are keyed by */
    const uint8_t *store;
    uint32_t store_len;
    const struct fdk_var *var;
    int ppem;
    const fdk_sfnt *sf; /* the font: its outlines (contour point anchors) */
    int *chain;         /* cursive links of the lookup running (GPOS) */
    /* the lookup running: the glyphs it applies to and how it matches */
    uint32_t mask;
    bool auto_zwnj, auto_zwj, per_syllable;
    uint8_t form; /* the contextual form it applies to (FORM_NONE: any) */
} ctx;

/* Apply GSUB to `n` glyphs in a buffer of `cap` (the glyphs may grow to
 * the capacity through multiple substitution): the default features of
 * the script and the user's, in the shaper's stages. `cps` holds each
 * glyph's character and `lig` (cap entries) receives the ligature and
 * the component each mark belongs to, for GPOS. `flags` (cap entries,
 * NULL for none) receives the glyphs' substitution flags, the stretch
 * tiles' kind included, which the positioning pass needs. Returns the
 * new count. */
size_t fdk__otl_substitute(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, size_t cap,
                           uint32_t *cps, uint32_t *lig, uint8_t *flags, uint32_t script,
                           uint32_t lang, const uint32_t *tags, const uint32_t *values, int n_tags);

/* Position: applies the GPOS adjustments in 26.6 px (font units through
 * the scale `k`) and returns true when GPOS adjusted anything. `adv` holds the
 * glyphs' own advances (before kerning). A font without GPOS has its
 * marks placed by the fallback positioner, which `extents` (a glyph's
 * control box in font units, NULL for none) serves; `fallback` then
 * tells whether it moved any. The Syriac stretch (`flags`) may add
 * glyphs up to the capacity `cap`: the count comes back in *count. */
typedef bool (*otl_extents_fn)(const fdk_sfnt *sf, uint16_t gid, int32_t *box, void *user);
bool fdk__otl_position(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, size_t cap, size_t *count,
                       const uint32_t *cps, const uint32_t *lig, const int *adv, const uint8_t *flags,
                       uint32_t script, uint32_t lang, const uint32_t *tags, const uint32_t *values,
                       int n_tags, otl_scale k, otl_extents_fn extents, void *user, bool *fallback);
/* the features a script's language system defines across GSUB and GPOS */
int fdk__otl_features(const fdk_sfnt *sf, uint32_t script, uint32_t *tags, int cap);
/* the OpenType script tags of an ISO 15924 script code, newest first */
int otl_script_tags(uint32_t script, uint32_t *tags);
/* the script tag a font's GSUB applies under for a script: the newest
 * of its tags the font has, else DFLT, else latn */
uint32_t fdk__otl_script_tag(const fdk_sfnt *sf, uint32_t script);
/* does the font's GPOS or GSUB have a mark feature for the script */
bool fdk__otl_has_mark(const fdk_sfnt *sf, uint32_t script, uint32_t lang);
/* does the font's GPOS kern this script (a kern feature under its
 * script, not switched off by the user)? The legacy kern table is used
 * when it does not. */
bool fdk__otl_gpos_kern(const fdk_sfnt *sf, uint32_t script, uint32_t lang, const uint32_t *tags,
                        const uint32_t *values, int n_tags);

/* ------------------------------------------------------------ the shapers ---
 * The complex-script shapers (shaper_indic.c and the others) run GSUB
 * in stages over their own classification of the glyphs; these run one
 * stage of lookups. */
void otl_apply_stage(ctx *c, const stage_lookup *lk, int n);

/* The shapers a script takes (shapers.c decides by the script and by
 * the script tag the font's GSUB applies under, as HarfBuzz does). */
enum {
    SHAPER_DEFAULT, SHAPER_ARABIC, SHAPER_HANGUL, SHAPER_INDIC, SHAPER_USE, SHAPER_KHMER, SHAPER_MYANMAR
};
int fdk__shaper_kind(uint32_t script, uint32_t chosen);
/* Does this script take a complex-script shaper, one that runs GSUB in
 * stages over its own classification of the glyphs? */
bool fdk__shaper_complex(uint32_t script, uint32_t chosen);
bool fdk__shaper_indic(uint32_t script);
/* the Indic syllabic category and the position of a character (the
 * Khmer and Myanmar shapers classify by it too; indic_tables.h) */
void fdk__indic_class(uint32_t cp, uint8_t *cat, uint8_t *pos);
bool fdk__shaper_use(uint32_t script);
bool fdk__shaper_khmer(uint32_t script);
bool fdk__shaper_arabic_joining(uint32_t script);
bool fdk__script_rtl(uint32_t script);
bool fdk__shaper_myanmar(uint32_t script);
/* the complex-script shapers' whole GSUB run; the new glyph count */
size_t fdk__shaper_substitute_indic(buf *b, layout *l, const fdk_sfnt *sf, uint32_t script,
                                    uint32_t chosen, uint32_t lang, const uint32_t *tags,
                                    const uint32_t *values, int n_tags);
size_t fdk__shaper_substitute_use(buf *b, layout *l, const fdk_sfnt *sf, uint32_t script,
                                  uint32_t chosen, uint32_t lang, const uint32_t *tags,
                                  const uint32_t *values,
                                  int n_tags);
size_t fdk__shaper_substitute_khmer(buf *b, layout *l, const fdk_sfnt *sf, uint32_t chosen,
                                    uint32_t lang, const uint32_t *tags, const uint32_t *values,
                                    int n_tags);
size_t fdk__shaper_substitute_myanmar(buf *b, layout *l, const fdk_sfnt *sf, uint32_t chosen,
                                      uint32_t lang, const uint32_t *tags, const uint32_t *values,
                                      int n_tags);
/* when the shaper zeroes its marks' advances: 0 never, 1 before GPOS,
 * 2 after it */
int fdk__shaper_zero_marks(uint32_t script, uint32_t chosen);
/* does the script's marks get the fallback positioning in a font
 * without GPOS? (the complex shapers place theirs by their rules) */
bool fdk__shaper_fallback_position(uint32_t script, uint32_t chosen);
/* does the script's normalization decompose a character the font has
 * when its parts have glyphs too (the split matras of the Brahmic
 * scripts)? */
bool fdk__shaper_no_short_circuit(uint32_t script, uint32_t chosen);

/* the vowel constraints (shaper_indic.c): the characters a, b (and c
 * after them) form a sequence the Indic specification calls invalid,
 * which a dotted circle before its last character separates; 0 when
 * they form none, else the sequence's length */
int fdk__indic_constraint(uint32_t script, uint32_t a, uint32_t b, uint32_t c);

/* The fallback positioner (mark_fallback.c): the marks of a font
 * without GPOS, placed by their extents over their bases, their
 * advances zeroed (a right-to-left run from its base's origin
 * rightwards). Returns true when it moved any. */
bool fdk__mark_fallback(const fdk_sfnt *sf, fdk_shaped_glyph *g, size_t n, const uint32_t *cps,
                        const uint32_t *lig, const int *adv, otl_scale k, otl_extents_fn extents,
                        void *user, bool rtl);

#endif
