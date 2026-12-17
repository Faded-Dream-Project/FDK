/*
 * FDK — Unicode in-tree (Phase 4).
 *
 * No ICU, no libc locale tables: the Unicode data lives in the library
 * (generated into src/ucd_tables.h, currently Unicode 15.0.0) and the
 * API is small, byte-oriented and testable:
 *
 *   fdk_utf8_next        — decode one code point, advance a byte index
 *   fdk_utf8_upper/lower — simple case mapping (1:1)
 *   fdk_utf8_is_rtl      — bidi class R or AL (RTL run segmentation)
 *   fdk_utf8_width       — East Asian width (1 or 2 columns)
 *   fdk_utf8_grapheme_next — advance one grapheme (base + combining)
 *   fdk_bidi_paragraph   — the paragraph embedding level (P2/P3)
 *   fdk_bidi_reorder     — logical -> visual order (full UAX #9)
 *
 * The bidi layer implements the full UAX #9: paragraph direction,
 * embeddings, overrides, isolates, numbers, bracket pairs and the
 * mirroring of paired brackets, with every class, bracket and mirror
 * glyph from the generated Unicode 15.0.0 tables.
 */
#ifndef FDK_UNICODE_H
#define FDK_UNICODE_H

#include "fdk/fdk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Decode the UTF-8 sequence at s[*i]; advances *i past it. Returns the
 * code point, 0xFFFD for malformed input (the index still advances by
 * one byte so a decoder loop always terminates). */
FDK_API uint32_t fdk_utf8_next(const char *s, size_t *i);

/* Simple case mapping (1:1, the UnicodeData.txt fields — not the
 * SpecialCasing.txt expansions). Unmapped code points return as-is. */
FDK_API uint32_t fdk_utf8_upper(uint32_t cp);
FDK_API uint32_t fdk_utf8_lower(uint32_t cp);

/* String case conversion (UAX #21 full mappings): multi-character
 * results (ss -> SS via the full tables), the Final_Sigma context
 * rule on lower (SIGMA -> final sigma at word end), titlecase (the
 * first cased letter of each word uppers, the rest lower; marks
 * never break a word), and the Turkish/Azeri dotted-I modes
 * (i <-> I-with-dot, I -> dotless-i on lower). Modes:
 * FDK_CASE_UPPER / FDK_CASE_LOWER / FDK_CASE_TITLE, optionally OR'd
 * with FDK_CASE_TURKISH. out receives NUL-terminated UTF-8 (cap
 * bytes incl. the NUL); returns the byte length written, or 0 when
 * out is too small. */
#define FDK_CASE_UPPER 0
#define FDK_CASE_LOWER 1
#define FDK_CASE_TITLE 2
#define FDK_CASE_TURKISH 0x100
FDK_API size_t fdk_utf8_case(const char *utf8, char *out, size_t cap, int mode);

/* Bidi class R or AL: the code points that form RTL runs. */
FDK_API bool fdk_utf8_is_rtl(uint32_t cp);

/* Advance one grapheme cluster: a base plus its following combining
 * marks (Mn/Mc/Me). Returns the cluster's code point, 0 at the end of
 * the string. */
FDK_API uint32_t fdk_utf8_grapheme_next(const char *s, size_t *i);

/* Terminal-style width: 2 for East Asian Wide and Fullwidth, else 1. */
FDK_API int fdk_utf8_width(uint32_t cp);

/* Arabic contextual shaping: substitute each Arabic letter with its
 * presentation form (isolated, initial, medial or final) chosen by its
 * joinable neighbours — marks are transparent, the tatweel joins both
 * sides, and lam+alef takes its mandatory ligature. Non-Arabic text
 * passes through unchanged. out receives NUL-terminated UTF-8 (cap
 * bytes incl. the NUL); returns the byte length written, or 0 when
 * out is too small. */
FDK_API size_t fdk_shape_arabic(const char *utf8, char *out, size_t cap);

/* Indic basics: the pre-base matras (the VOWEL SIGN I of each major
 * script) render LEFT of their consonant cluster, so the shaper moves
 * each one before the contiguous run of same-script consonants,
 * viramas and nuktas that precedes it (spacing matras like the
 * right-attaching AA end the cluster). Other pre-base signs (e/ee
 * matras, reph, ra-kar) come with the optional HarfBuzz path. out
 * receives NUL-terminated UTF-8 (cap bytes incl. the NUL); returns
 * the byte length written, or 0 when out is too small. */
FDK_API size_t fdk_shape_indic(const char *utf8, char *out, size_t cap);

/* Normalization forms (UAX #15). NFD fully decomposes canonically
 * and orders the combining marks; NFC additionally composes the
 * pairs Hangul-style plus the table pairs (exclusions are already
 * out). Compatibility decompositions (<compat>) are never applied.
 * out receives NUL-terminated UTF-8 (cap bytes incl. the NUL);
 * returns the byte length written, or 0 when out is too small. */
#define FDK_NFD 1
#define FDK_NFC 2
FDK_API size_t fdk_utf8_normalize(const char *utf8, char *out, size_t cap, int form);

/* The paragraph embedding level of a line (UAX #9 P2/P3): 1 when the
 * first strong character (L, R, AL — isolate contents skipped) is
 * right-to-left, else 0. */
FDK_API int fdk_bidi_paragraph(const char *utf8);

/* Reorder a line into visual order: the full UAX #9 (X1-X10 embeddings,
 * overrides and isolates, W1-W7, N0 bracket pairs, N1-N2, I1-I2, L1-L2,
 * and L4 mirroring of paired brackets on odd levels). base is the
 * paragraph embedding level, or -1 to take the paragraph's own (P2/P3,
 * fdk_bidi_paragraph). Grapheme clusters stay intact. out receives
 * NUL-terminated UTF-8 (cap bytes incl. the NUL); returns the byte
 * length written, or 0 when out is too small or the base is invalid. */
FDK_API size_t fdk_bidi_reorder_ex(const char *utf8, char *out, size_t cap, int base);

/* The reorder of a base-LTR paragraph: fdk_bidi_reorder_ex with base 0
 * (an RTL paragraph's own order comes with base -1 or
 * fdk_bidi_paragraph). */
FDK_API size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap);

/* The embedded Unicode version, 0x1500 = 15.0.0. */
FDK_API int fdk_ucd_version(void);

#ifdef __cplusplus
}
#endif
#endif
