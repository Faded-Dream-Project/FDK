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
 *   fdk_bidi_reorder     — logical -> visual order for a base-LTR line
 *
 * Phase 4 continues with full UAX #9 (numbers, embeddings, mirroring)
 * and complex-script shaping; the current reorder handles embedded
 * RTL runs in an LTR paragraph (e.g. Latin text with Hebrew words).
 */
#ifndef FDK_UNICODE_H
#define FDK_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Decode the UTF-8 sequence at s[*i]; advances *i past it. Returns the
 * code point, 0xFFFD for malformed input (the index still advances by
 * one byte so a decoder loop always terminates). */
uint32_t fdk_utf8_next(const char *s, size_t *i);

/* Simple case mapping (1:1, the UnicodeData.txt fields — not the
 * SpecialCasing.txt expansions). Unmapped code points return as-is. */
uint32_t fdk_utf8_upper(uint32_t cp);
uint32_t fdk_utf8_lower(uint32_t cp);

/* Bidi class R or AL: the code points that form RTL runs. */
bool fdk_utf8_is_rtl(uint32_t cp);

/* Advance one grapheme cluster: a base plus its following combining
 * marks (Mn/Mc/Me). Returns the cluster's code point, 0 at the end of
 * the string. */
uint32_t fdk_utf8_grapheme_next(const char *s, size_t *i);

/* Terminal-style width: 2 for East Asian Wide and Fullwidth, else 1. */
int fdk_utf8_width(uint32_t cp);

/* Arabic contextual shaping: substitute each Arabic letter with its
 * presentation form (isolated, initial, medial or final) chosen by its
 * joinable neighbours — marks are transparent, the tatweel joins both
 * sides, and lam+alef takes its mandatory ligature. Non-Arabic text
 * passes through unchanged. out receives NUL-terminated UTF-8 (cap
 * bytes incl. the NUL); returns the byte length written, or 0 when
 * out is too small. */
size_t fdk_shape_arabic(const char *utf8, char *out, size_t cap);

/* Normalization forms (UAX #15). NFD fully decomposes canonically
 * and orders the combining marks; NFC additionally composes the
 * pairs Hangul-style plus the table pairs (exclusions are already
 * out). Compatibility decompositions (<compat>) are never applied.
 * out receives NUL-terminated UTF-8 (cap bytes incl. the NUL);
 * returns the byte length written, or 0 when out is too small. */
#define FDK_NFD 1
#define FDK_NFC 2
size_t fdk_utf8_normalize(const char *utf8, char *out, size_t cap, int form);

/* Reorder a base-LTR line into visual order: maximal RTL runs (bidi
 * R/AL code points) are reversed in place. Grapheme clusters stay
 * intact. out receives NUL-terminated UTF-8 (cap bytes incl. the NUL);
 * returns the byte length written, or 0 when out is too small.
 * The full UAX #9 (numbers, embeddings, mirroring) arrives with the
 * rest of Phase 4. */
size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap);

/* The embedded Unicode version, 0x1500 = 15.0.0. */
int fdk_ucd_version(void);

#ifdef __cplusplus
}
#endif
#endif
