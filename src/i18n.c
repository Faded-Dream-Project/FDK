/*
 * FDK — message catalogs (Phase 4): the .fdkmo loader, lookups and
 * plural rules, all in-tree (no gettext, no locale data).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
#include "fdk_internal.h"
#include "fdk/fdk_i18n.h"

#define FDK_I18N_MAX 512

typedef struct {
    char *key;
    char *val;
} fdk_msg;

struct fdk_catalog {
    fdk_msg *msgs;
    int n;
    char lang[8]; /* "" = the default two-form rule */
};

/* the plural rule families: the classic CLDR shapes */
int fdk_plural_index(const char *lang, int n)
{
    if (!lang)
        return n == 1 ? 0 : 1; /* the default (English-like) rule */
    static const char *one_form[] = { "zh", "ja", "ko", "vi", "th",
                                      "id", NULL };
    static const char *three_form[] = { "ru", "uk", "hr", "sr", "bs",
                                        "sh", NULL };
    if (strcmp(lang, "ar") == 0) {
        /* six forms: zero, one, two, few, many, other */
        if (n == 0)
            return 0;
        if (n == 1)
            return 1;
        if (n == 2)
            return 2;
        if (n % 100 >= 3 && n % 100 <= 10)
            return 3;
        if (n % 100 >= 11 && n % 100 <= 99)
            return 4;
        return 5;
    }
    for (int i = 0; one_form[i]; i++)
        if (strcmp(lang, one_form[i]) == 0)
            return 0;
    for (int i = 0; three_form[i]; i++) {
        if (strcmp(lang, three_form[i]) != 0)
            continue;
        /* one, few, many: the Slavic shape */
        if (n % 10 == 1 && n % 100 != 11)
            return 0;
        if (n % 10 >= 2 && n % 10 <= 4 && !(n % 100 >= 12 && n % 100 <= 14))
            return 1;
        return 2;
    }
    return n == 1 ? 0 : 1; /* Germanic/Romance default, incl. "" */
}

fdk_catalog *fdk_catalog_load(const char *path)
{
    if (!path || !*path) {
        fdk__set_error("i18n: no catalog path");
        return NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fdk__set_error("i18n: cannot open %s", path);
        return NULL;
    }
    fdk_catalog *c = calloc(1, sizeof(*c));
    if (!c) {
        fclose(fp);
        fdk__set_error("i18n: out of memory");
        return NULL;
    }
    char line[FDK_I18N_MAX];
    int cap = 0;
    while (fgets(line, sizeof(line), fp)) {
        /* strip the newline */
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        char *hash = strchr(line, '#');
        if (hash)
            *hash = '\0'; /* comment to end of line */
        char *eq = strchr(line, '=');
        if (!eq)
            continue; /* blank or keyless: skip */
        char *key = line;
        *eq = '\0';
        char *val = eq + 1;
        /* trim spaces around both sides */
        while (*key == ' ' || *key == '\t')
            key++;
        char *e = key + strlen(key);
        while (e > key && (e[-1] == ' ' || e[-1] == '\t'))
            *--e = '\0';
        while (*val == ' ' || *val == '\t')
            val++;
        e = val + strlen(val);
        while (e > val && (e[-1] == ' ' || e[-1] == '\t'))
            *--e = '\0';
        if (!*key)
            continue;
        if (strcmp(key, "lang") == 0) {
            snprintf(c->lang, sizeof(c->lang), "%s", val);
            continue;
        }
        if (c->n == cap) {
            cap = cap ? cap * 2 : 32;
            fdk_msg *grown = fdk__mem_grow(c->msgs, (size_t)cap,
                                           sizeof(*grown));
            if (!grown) {
                fdk_catalog_destroy(c);
                fclose(fp);
                fdk__set_error("i18n: out of memory");
                return NULL;
            }
            c->msgs = grown;
        }
        c->msgs[c->n].key = strdup(key);
        c->msgs[c->n].val = strdup(val);
        if (!c->msgs[c->n].key || !c->msgs[c->n].val) {
            fdk_catalog_destroy(c);
            fclose(fp);
            fdk__set_error("i18n: out of memory");
            return NULL;
        }
        c->n++;
    }
    fclose(fp);
    if (c->n == 0 && !c->lang[0]) {
        fdk_catalog_destroy(c);
        fdk__set_error("i18n: %s carries no messages", path);
        return NULL;
    }
    return c;
}

void fdk_catalog_destroy(fdk_catalog *c)
{
    if (!c)
        return;
    for (int i = 0; i < c->n; i++) {
        free(c->msgs[i].key);
        free(c->msgs[i].val);
    }
    free(c->msgs);
    free(c);
}

static const char *catalog_get_raw(const fdk_catalog *c, const char *key)
{
    if (!c || !key)
        return NULL;
    for (int i = 0; i < c->n; i++)
        if (strcmp(c->msgs[i].key, key) == 0)
            return c->msgs[i].val;
    return NULL;
}

const char *fdk_catalog_get(const fdk_catalog *c, const char *key)
{
    return catalog_get_raw(c, key);
}

int fdk_catalog_nplurals(const fdk_catalog *c)
{
    const char *lang = (c && c->lang[0]) ? c->lang : NULL;
    if (lang && strcmp(lang, "ar") == 0)
        return 6;
    static const char *one_form[] = { "zh", "ja", "ko", "vi", "th",
                                      "id", NULL };
    static const char *three_form[] = { "ru", "uk", "hr", "sr", "bs",
                                        "sh", NULL };
    for (int i = 0; lang && one_form[i]; i++)
        if (strcmp(lang, one_form[i]) == 0)
            return 1;
    for (int i = 0; lang && three_form[i]; i++)
        if (strcmp(lang, three_form[i]) == 0)
            return 3;
    return 2;
}

const char *fdk_catalog_getn(const fdk_catalog *c, const char *key, int n,
                             char *buf, size_t cap)
{
    const char *val = catalog_get_raw(c, key);
    if (!val || !buf || cap == 0)
        return NULL;
    /* split the value into '|' forms and pick the language's form
     * (each segment copies cleanly; mutating in place once left the
     * middle forms carrying the remaining '|' separators) */
    char forms[8][FDK_I18N_MAX];
    char tmp[FDK_I18N_MAX];
    snprintf(tmp, sizeof(tmp), "%s", val);
    int nf = 0;
    char *seg = tmp;
    for (char *p = tmp;; p++) {
        if (*p == '|' || *p == '\0') {
            char saved = *p;
            *p = '\0';
            if (nf < 8)
                snprintf(forms[nf++], sizeof(forms[0]), "%s", seg);
            if (saved == '\0')
                break;
            seg = p + 1;
        }
    }
    int idx = fdk_plural_index(c && c->lang[0] ? c->lang : NULL, n);
    if (idx >= nf)
        idx = nf - 1; /* fewer forms than the rule: take the last */
    /* substitute {n} */
    char num[24];
    snprintf(num, sizeof(num), "%d", n);
    const char *src = forms[idx];
    size_t o = 0;
    while (*src) {
        if (src[0] == '{' && src[1] == 'n' && src[2] == '}') {
            if (o + strlen(num) + 1 > cap)
                return NULL;
            memcpy(buf + o, num, strlen(num));
            o += strlen(num);
            src += 3;
            continue;
        }
        if (o + 1 + 1 > cap)
            return NULL;
        buf[o++] = *src++;
    }
    buf[o] = '\0';
    return buf;
}
