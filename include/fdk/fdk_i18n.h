/*
 * FDK — message catalogs (Phase 4): small, in-tree, no gettext.
 *
 * A .fdkmo catalog is UTF-8 text: `key = value` lines, `#` comments,
 * and one optional `lang = xx` line that selects the plural rule
 * family:
 *
 *     # messages-ru.fdkmo
 *     lang = ru
 *     hello = Привет
 *     items = {n} яблоко|{n} яблока|{n} яблок
 *
 * `|` separates the plural forms in the order the language's rule
 * produces them; `{n}` substitutes the count. Without `lang` the
 * two-form rule (n == 1 ? first : other) applies, like English.
 */
#ifndef FDK_I18N_H
#define FDK_I18N_H

#include "fdk/fdk.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fdk_catalog fdk_catalog;

/* Load a .fdkmo catalog. Returns NULL and sets fdk_last_error() on
 * failure (unreadable file, not UTF-8-safe lines are skipped, not
 * fatal). The catalog owns its strings; destroy frees it. */
FDK_API fdk_catalog *fdk_catalog_load(const char *path);

FDK_API void fdk_catalog_destroy(fdk_catalog *c);

/* The number of plural forms of the catalog's language (1, 2, 3 or 6
 * depending on the rule family). */
FDK_API int fdk_catalog_nplurals(const fdk_catalog *c);

/* A message by key, or NULL when the key is absent. The returned
 * string is owned by the catalog. */
FDK_API const char *fdk_catalog_get(const fdk_catalog *c, const char *key);

/* A plural message: the language's rule picks the form of the
 * key's value, `{n}` is replaced by n, and buf receives the result
 * (NUL-terminated, cap bytes incl. the NUL). Returns buf, or NULL
 * when the key is absent or buf is too small. */
FDK_API const char *fdk_catalog_getn(const fdk_catalog *c, const char *key, int n,
                             char *buf, size_t cap);

/* The plural form index a language uses for n (rule families:
 * 1-form CJK, 2-form Germanic/Romance default, 3-form Slavic,
 * 6-form Arabic). */
FDK_API int fdk_plural_index(const char *lang, int n);

#ifdef __cplusplus
}
#endif
#endif
