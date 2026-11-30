/*
 * FDK test — message catalogs and plural rules (test-only tool).
 * Writes its own .fdkmo catalogs (English, Russian, Arabic, Chinese)
 * and checks lookups, plural picks and {n} substitution.
 *
 * Usage: i18n_test <tmp-dir>
 * Exit 0 = every check passed.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk_i18n.h"
#include "fdk/fdk.h"

static int fails = 0;

static void check(const char *name, bool ok)
{
    if (!ok) {
        fails++;
        printf("FAIL %s\n", name);
    }
}

static int write_cat(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return -1;
    fputs(text, f);
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: i18n_test <tmp-dir>\n");
        return 2;
    }
    char path[512];

    /* English: the default two-form rule */
    snprintf(path, sizeof(path), "%s/en.fdkmo", argv[1]);
    check("write en catalog", write_cat(path,
        "# english\n"
        "hello = Hello, world\n"
        "items = {n} item|{n} items\n"
        "no-eq-line\n"
        "  spaced  =  trimmed  \n") == 0);
    fdk_catalog *en = fdk_catalog_load(path);
    check("en loads", en != NULL);
    check("en get", en && strcmp(fdk_catalog_get(en, "hello"),
                                 "Hello, world") == 0);
    check("en get absent is NULL", !fdk_catalog_get(en, "missing"));
    check("en trims spaces", en && strcmp(fdk_catalog_get(en, "spaced"),
                                         "trimmed") == 0);
    char buf[128];
    check("en plural n=1", fdk_catalog_getn(en, "items", 1, buf,
                                            sizeof buf)
          && strcmp(buf, "1 item") == 0);
    check("en plural n=0 is 'other'", fdk_catalog_getn(en, "items", 0, buf,
                                                       sizeof buf)
          && strcmp(buf, "0 items") == 0);
    check("en plural n=42", fdk_catalog_getn(en, "items", 42, buf,
                                             sizeof buf)
          && strcmp(buf, "42 items") == 0);
    check("en nplurals", fdk_catalog_nplurals(en) == 2);

    /* Russian: the Slavic three-form rule */
    snprintf(path, sizeof(path), "%s/ru.fdkmo", argv[1]);
    check("write ru catalog", write_cat(path,
        "lang = ru\n"
        "hello = \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82\n"
        "apples = {n} \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA\xD0\xBE|"
        "{n} \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA\xD0\xB0|"
        "{n} \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA\n") == 0);
    fdk_catalog *ru = fdk_catalog_load(path);
    check("ru loads", ru != NULL);
    check("ru nplurals", ru && fdk_catalog_nplurals(ru) == 3);
    check("ru plural 1", ru && fdk_catalog_getn(ru, "apples", 1, buf,
                                                sizeof buf)
          && strcmp(buf, "1 \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA"
                         "\xD0\xBE") == 0);
    check("ru plural 3", ru && fdk_catalog_getn(ru, "apples", 3, buf,
                                                sizeof buf)
          && strcmp(buf, "3 \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA"
                         "\xD0\xB0") == 0);
    check("ru plural 11 is 'many'", ru && fdk_catalog_getn(ru, "apples",
                                                           11, buf,
                                                           sizeof buf)
          && strcmp(buf, "11 \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA") == 0);
    check("ru plural 111 stays 'many'",
          ru && fdk_catalog_getn(ru, "apples", 111, buf, sizeof buf)
          && strcmp(buf,
                    "111 \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA") == 0);
    check("ru plural 101 is 'one' again",
          ru && fdk_catalog_getn(ru, "apples", 101, buf, sizeof buf)
          && strcmp(buf,
                    "101 \xD1\x8F\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA"
                    "\xD0\xBE") == 0);

    /* Arabic: six forms */
    snprintf(path, sizeof(path), "%s/ar.fdkmo", argv[1]);
    check("write ar catalog", write_cat(path,
        "lang = ar\n"
        "k = z|o|t|f|m|y\n") == 0);
    fdk_catalog *ar = fdk_catalog_load(path);
    check("ar nplurals", ar && fdk_catalog_nplurals(ar) == 6);
    check("ar zero", ar && fdk_catalog_getn(ar, "k", 0, buf, sizeof buf)
          && strcmp(buf, "z") == 0);
    check("ar one", ar && fdk_catalog_getn(ar, "k", 1, buf, sizeof buf)
          && strcmp(buf, "o") == 0);
    check("ar two", ar && fdk_catalog_getn(ar, "k", 2, buf, sizeof buf)
          && strcmp(buf, "t") == 0);
    check("ar few (5)", ar && fdk_catalog_getn(ar, "k", 5, buf, sizeof buf)
          && strcmp(buf, "f") == 0);
    check("ar many (15)", ar && fdk_catalog_getn(ar, "k", 15, buf,
                                                 sizeof buf)
          && strcmp(buf, "m") == 0);
    check("ar other (200)", ar && fdk_catalog_getn(ar, "k", 200, buf,
                                                   sizeof buf)
          && strcmp(buf, "y") == 0);

    /* Chinese: a single form covers every count */
    snprintf(path, sizeof(path), "%s/zh.fdkmo", argv[1]);
    check("write zh catalog", write_cat(path,
        "lang = zh\n"
        "items = {n} \xE4\xB8\xAA\n") == 0);
    fdk_catalog *zh = fdk_catalog_load(path);
    check("zh nplurals", zh && fdk_catalog_nplurals(zh) == 1);
    check("zh one form for all n",
          zh && fdk_catalog_getn(zh, "items", 3, buf, sizeof buf)
          && fdk_catalog_getn(zh, "items", 11, buf, sizeof buf)
          && strcmp(buf, "11 \xE4\xB8\xAA") == 0);

    /* fewer forms than the rule: the last form applies */
    snprintf(path, sizeof(path), "%s/short.fdkmo", argv[1]);
    check("write short catalog", write_cat(path,
        "lang = ru\n"
        "k = only|two\n") == 0);
    fdk_catalog *shortc = fdk_catalog_load(path);
    check("short: 'many' falls back to the last form",
          shortc && fdk_catalog_getn(shortc, "k", 11, buf, sizeof buf)
          && strcmp(buf, "two") == 0);

    /* malformed: no messages at all fails with a clear error */
    snprintf(path, sizeof(path), "%s/bad.fdkmo", argv[1]);
    check("write bad catalog", write_cat(path, "# only a comment\n") == 0);
    fdk_catalog *bad = fdk_catalog_load(path);
    check("bad catalog rejected", bad == NULL);
    check("bad error explains", fdk_last_error()[0] != 0);

    /* a missing file fails cleanly */
    check("missing file rejected",
          !fdk_catalog_load("/nonexistent/nope.fdkmo"));

    /* direct plural-rule spot checks */
    check("rule: en 0 -> other", fdk_plural_index(NULL, 0) == 1);
    check("rule: fr 1 -> one, 2 -> other",
          fdk_plural_index("fr", 1) == 0 && fdk_plural_index("fr", 2) == 1);
    check("rule: ja 7 -> the only form", fdk_plural_index("ja", 7) == 0);

    fdk_catalog_destroy(en);
    fdk_catalog_destroy(ru);
    fdk_catalog_destroy(ar);
    fdk_catalog_destroy(zh);
    fdk_catalog_destroy(shortc);
    if (fails) {
        printf("i18n_test: %d FAILURES\n", fails);
        return 1;
    }
    printf("i18n_test: all catalog checks passed\n");
    return 0;
}
