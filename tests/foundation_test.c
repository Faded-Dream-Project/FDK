/*
 * FDK foundation + settings unit test — pure software, no display
 * needed. Compiled and run by tests/selftest.py against libfdk.a.
 */
#define _POSIX_C_SOURCE 200809L /* setenv */

#include <fdk/fdk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "foundation_test: FAILED at %s:%d: %s\n",      \
                    __FILE__, __LINE__, #cond);                            \
            failures++;                                                    \
        }                                                                  \
    } while (0)

static int cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static bool count_visit(const char *key, void *value, void *user)
{
    (void)key;
    (void)value;
    size_t *seen = user;
    seen[0]++; /* the visitor counts; a per-key tally would over-run */
    return true;
}

int main(void)
{
    /* ---- str: init is NULL-data, append grows, erase/insert ---- */
    fdk_str s;
    fdk_str_init(&s);
    CHECK(s.data == NULL && s.len == 0);
    CHECK(fdk_str_append(&s, "hello", (size_t)-1) == 0);
    CHECK(fdk_str_append(&s, " world", (size_t)-1) == 0);
    CHECK(s.len == 11 && strcmp(s.data, "hello world") == 0);
    CHECK(fdk_str_set(&s, "abc", 2) == 0 && strcmp(s.data, "ab") == 0);
    CHECK(fdk_str_insert(&s, 1, "X-", 2) == 0 &&
          strcmp(s.data, "aX-b") == 0);
    CHECK(fdk_str_erase(&s, 1, 2) && strcmp(s.data, "ab") == 0);
    CHECK(!fdk_str_erase(&s, 5, 1)); /* out of range: unchanged */
    CHECK(fdk_str_append_char(&s, 0x1F600) == 0); /* an astral emoji */
    CHECK(s.len == 2 + 4 && strcmp(s.data, "ab\xf0\x9f\x98\x80") == 0);
    CHECK(fdk_str_appendf(&s, "/%d/%s", 42, "end") == 0 &&
          strcmp(s.data, "ab\xf0\x9f\x98\x80/42/end") == 0);
    fdk_str_free(&s);
    CHECK(s.data == NULL && s.len == 0 && s.cap == 0);

    /* ---- arena: chunked allocation, alignment, reset ---- */
    fdk_arena *a = fdk_arena_create(4096);
    CHECK(a != NULL);
    for (int i = 0; i < 500; i++)
        CHECK(fdk_arena_alloc(a, 40, 16) != NULL); /* crosses chunks */
    char *d = fdk_arena_strdup(a, "kept");
    CHECK(d && strcmp(d, "kept") == 0);
    CHECK(((uintptr_t)fdk_arena_alloc(a, 8, 64) & 63) == 0);
    fdk_arena_reset(a); /* keeps the first chunk: strdup stays valid */
    CHECK(strcmp(d, "kept") == 0);
    fdk_arena_destroy(a);

    /* ---- vec: push/insert/remove/sort/at ---- */
    fdk_vec v;
    fdk_vec_init(&v, sizeof(int));
    for (int i = 0; i < 100; i++)
        CHECK(fdk_vec_push(&v, &i) == 0);
    CHECK(v.len == 100);
    int hundred = 100;
    CHECK(fdk_vec_insert(&v, 0, &hundred) == 0);
    CHECK(*(int *)fdk_vec_at(&v, 0) == 100 &&
          *(int *)fdk_vec_at(&v, 1) == 0);
    fdk_vec_remove(&v, 0);
    fdk_vec_remove_range(&v, 90, 20); /* clamps at the end */
    CHECK(v.len == 90);
    /* sort ascending with a real comparator */
    fdk_vec_sort(&v, cmp_int);
    for (size_t i = 1; i < v.len; i++)
        CHECK(*(int *)fdk_vec_at(&v, i - 1) <= *(int *)fdk_vec_at(&v, i));
    fdk_vec_free(&v);

    /* ---- vec: capacity arithmetic must fail clean, not wrap ----
     * a hostile/buggy reserve that would overflow ncap*elem (or the
     * doubling loop itself) has to return -1, never hand back a
     * wrapped "small" allocation the writes would then overrun */
    fdk_vec big;
    fdk_vec_init(&big, sizeof(void *));
    CHECK(fdk_vec_reserve(&big, SIZE_MAX / 2) == -1);
    CHECK(fdk_vec_reserve(&big, SIZE_MAX / 2 + 1) == -1);
    CHECK(fdk_vec_reserve(&big, SIZE_MAX) == -1);
    /* the vector stays usable after the refused reserve */
    void *p = (void *)(uintptr_t)0x1234;
    CHECK(fdk_vec_push(&big, &p) == 0 && big.len == 1);
    fdk_vec_free(&big);
    /* an uninitialised (elem 0) vector refuses too */
    fdk_vec zero = { 0 };
    CHECK(fdk_vec_reserve(&zero, 8) == -1);

    /* ---- map: set/get/remove/rehash, foreach ---- */
    fdk_map *m = fdk_map_create();
    CHECK(m != NULL);
    char keys[64][16];
    for (int i = 0; i < 60; i++) {
        snprintf(keys[i], sizeof(keys[i]), "key-%d", i);
        CHECK(fdk_map_set(m, keys[i], (void *)(intptr_t)(i + 1)) == 0);
    }
    CHECK(fdk_map_count(m) == 60);
    for (int i = 0; i < 60; i++)
        CHECK((intptr_t)fdk_map_get(m, keys[i]) == i + 1);
    CHECK(fdk_map_get(m, "missing") == NULL);
    CHECK(fdk_map_remove(m, keys[30])); /* a hole in the cluster */
    for (int i = 0; i < 60; i++) {
        if (i == 30)
            continue;
        CHECK((intptr_t)fdk_map_get(m, keys[i]) == i + 1);
    }
    CHECK(fdk_map_count(m) == 59);
    /* foreach visits every entry exactly once */
    size_t visits = 0;
    fdk_map_foreach(m, count_visit, &visits);
    CHECK(visits == 59);
    fdk_map_destroy(m);

    /* ---- settings: the declared API, a real config file round-trip */
    /* XDG_CONFIG_HOME points the store at a scratch dir */
    char dir[4096];
    const char *tmp = getenv("TMPDIR");
    int nbytes = snprintf(dir, sizeof dir, "%s/fdk-cfg-XXXXXX", tmp ? tmp : "/tmp");
    if (nbytes < 0 || (size_t)nbytes >= sizeof dir || !mkdtemp(dir)
        || setenv("XDG_CONFIG_HOME", dir, 1) != 0)
        return 1;
    fdk_settings *st = fdk_settings_open("unit-test-app");
    CHECK(st != NULL);
    CHECK(fdk_settings_set(st, "name", "value") == 0);
    CHECK(fdk_settings_set_int(st, "count", 42) == 0);
    CHECK(fdk_settings_set_double(st, "ratio", 0.75) == 0);
    CHECK(fdk_settings_set_bool(st, "on", true) == 0);
    CHECK(fdk_settings_save(st) == 0);
    /* set(NULL) removes */
    CHECK(fdk_settings_set(st, "name", NULL) == 0);
    CHECK(fdk_settings_get(st, "name", "fallback") != NULL &&
          strcmp(fdk_settings_get(st, "name", "fallback"),
                 "fallback") == 0);
    fdk_settings_close(st);
    /* reopen: everything except the removed key survives the file */
    st = fdk_settings_open("unit-test-app");
    CHECK(st != NULL);
    CHECK(fdk_settings_get_int(st, "count", -1) == 42);
    CHECK(fdk_settings_get_double(st, "ratio", -1.0) == 0.75);
    CHECK(fdk_settings_get_bool(st, "on", false) == true);
    CHECK(fdk_settings_get(st, "name", "gone") != NULL &&
          strcmp(fdk_settings_get(st, "name", "gone"), "gone") == 0);
    fdk_settings_close(st);

    if (failures == 0)
        printf("foundation_test: all checks passed\n");
    return failures ? 1 : 0;
}
