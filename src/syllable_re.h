/* syllable_re.h — a small regular-expression matcher over the
 * categories of a buffer's glyphs, for the syllable grammars the Khmer
 * and Myanmar shapers read their clusters by.
 *
 * A pattern is a sequence of items; an item is a category letter (the
 * shaper says which category each letter means), a set of them in
 * brackets ([CRV]), or a group; it takes no quantifier, '?' (once or
 * not at all), '*' (any number) or '+' (one or more). '|' alternates,
 * '.' matches any category. The matcher finds the longest match that
 * starts at a glyph (0 when there is none), as HarfBuzz's generated
 * scanners do. */
#ifndef FDK_SYLLABLE_RE_H
#define FDK_SYLLABLE_RE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYL_RE_MAX_PROG 1024

typedef struct {
    uint8_t prog[SYL_RE_MAX_PROG];
    int len;
} syl_regex;

/* Compile `pattern`; `letter` maps each character of the pattern (by
 * its code, up to 128) to the category code it stands for. False when
 * the pattern is malformed or the program would not fit. */
bool syl_regex_compile(syl_regex *r, const char *pattern, const uint8_t *letter);
/* the end of the longest match at `start` over `cats[start..n)`, or
 * start when nothing matches */
size_t syl_regex_match(const syl_regex *r, const uint8_t *cats, size_t n, size_t start);

#endif
