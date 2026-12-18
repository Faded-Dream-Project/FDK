/* foundation.c — Phase 7: the containers a real application needs, in
 * the exact shape fdk.h declares (see the "foundation (7)" section):
 * a UTF-8 string, a chunked arena, a generic vector and a string-keyed
 * map. Every function that can fail returns 0 or -1 (out of memory);
 * a container that failed stays valid and unchanged. */

#include "fdk/fdk.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk_unicode.h"

/* ---------------------------------------------------------------- alloc ---
 * Checked allocations: every malloc/realloc of a product whose factors
 * come from parsed files, the display server or user sizes goes
 * through these — a multiplication that wraps size_t asks for a tiny
 * "successful" allocation and the writes then overrun the heap. */

void *fdk__mem_alloc(size_t n, size_t elem)
{
    if (elem != 0 && n > SIZE_MAX / elem)
        return NULL;
    return malloc(n * elem);
}

void *fdk__mem_grow(void *p, size_t n, size_t elem)
{
    if (elem != 0 && n > SIZE_MAX / elem)
        return NULL;
    return realloc(p, n * elem);
}

/* ---------------------------------------------------------------- str */

static int str_reserve(fdk_str *s, size_t cap)
{
    if (cap == SIZE_MAX)
        return -1; /* cap + 1 would wrap */
    if (s->cap >= cap + 1)
        return 0;
    size_t ncap = s->cap ? s->cap : 32;
    while (ncap < cap + 1) {
        if (ncap > SIZE_MAX / 2) { /* the doubling would wrap */
            ncap = cap + 1;
            break;
        }
        ncap *= 2;
    }
    char *p = realloc(s->data, ncap);
    if (!p)
        return -1;
    s->data = p;
    s->cap = ncap;
    if (s->len == 0)
        s->data[0] = '\0'; /* a fresh buffer is an empty string */
    return 0;
}

void fdk_str_init(fdk_str *s)
{
    s->data = NULL; /* data == NULL until first use, per the contract */
    s->len = 0;
    s->cap = 0;
}

void fdk_str_free(fdk_str *s)
{
    free(s->data);
    s->data = NULL;
    s->len = s->cap = 0;
}

void fdk_str_clear(fdk_str *s)
{
    s->len = 0;
    if (s->data)
        s->data[0] = '\0';
}

int fdk_str_reserve(fdk_str *s, size_t cap)
{
    return str_reserve(s, cap);
}

static size_t str_len_of(const char *utf8, size_t len)
{
    return len == (size_t)-1 ? strlen(utf8) : len;
}

int fdk_str_set(fdk_str *s, const char *utf8, size_t len)
{
    size_t n = str_len_of(utf8, len);
    if (str_reserve(s, n) != 0)
        return -1;
    memmove(s->data, utf8, n);
    s->len = n;
    s->data[n] = '\0';
    return 0;
}

int fdk_str_append(fdk_str *s, const char *utf8, size_t len)
{
    size_t n = str_len_of(utf8, len);
    if (str_reserve(s, s->len + n) != 0)
        return -1;
    memmove(s->data + s->len, utf8, n);
    s->len += n;
    s->data[s->len] = '\0';
    return 0;
}

int fdk_str_append_str(fdk_str *s, const fdk_str *other)
{
    return fdk_str_append(s, other->data, other->len);
}

int fdk_str_appendf(fdk_str *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    va_list copy;
    va_copy(copy, ap);
    int need = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (need < 0) {
        va_end(ap);
        return -1;
    }
    if (str_reserve(s, s->len + (size_t)need) != 0) {
        va_end(ap);
        return -1;
    }
    vsnprintf(s->data + s->len, (size_t)need + 1, fmt, ap);
    va_end(ap);
    s->len += (size_t)need;
    return 0;
}

int fdk_str_append_char(fdk_str *s, uint32_t cp)
{
    char buf[4];
    size_t n = 0;
    if (cp < 0x80) {
        buf[n++] = (char)cp;
    } else if (cp < 0x800) {
        buf[n++] = (char)(0xC0 | cp >> 6);
        buf[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        buf[n++] = (char)(0xE0 | cp >> 12);
        buf[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
        buf[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        buf[n++] = (char)(0xF0 | cp >> 18);
        buf[n++] = (char)(0x80 | (cp >> 12 & 0x3F));
        buf[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
        buf[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        return -1; /* not a scalar value: the string is unchanged */
    }
    return fdk_str_append(s, buf, n);
}

bool fdk_str_erase(fdk_str *s, size_t pos, size_t len)
{
    if (!s->data || pos > s->len || pos + len > s->len)
        return false;
    memmove(s->data + pos, s->data + pos + len, s->len - pos - len + 1);
    s->len -= len;
    return true;
}

int fdk_str_insert(fdk_str *s, size_t pos, const char *utf8, size_t len)
{
    if (pos > s->len)
        return -1;
    size_t n = str_len_of(utf8, len);
    if (str_reserve(s, s->len + n) != 0)
        return -1;
    memmove(s->data + pos + n, s->data + pos, s->len - pos + 1);
    memcpy(s->data + pos, utf8, n);
    s->len += n;
    return 0;
}

/* -------------------------------------------------------------- arena */

struct fdk_arena {
    char *base;      /* first chunk: kept across reset */
    char *raw;       /* the malloc block base points into (for free) */
    size_t base_cap;
    size_t used;
    char *cur;       /* the chunk being carved now */
    char *cur_raw;   /* its malloc block (cur is aligned forward) */
    size_t cur_cap, cur_used;
    struct fdk_arena *next;
};

fdk_arena *fdk_arena_create(size_t chunk)
{
    if (chunk < 4096)
        chunk = 4096;
    fdk_arena *a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    a->raw = malloc(chunk + 64);
    if (!a->raw) {
        free(a);
        return NULL;
    }
    a->base = a->raw;
    {
        size_t slack = (size_t)(-(uintptr_t)a->base) & (size_t)63;
        a->base += slack;
        chunk -= slack;
    }
    a->base_cap = chunk;
    a->used = 0;
    a->cur = NULL;
    a->cur_cap = 0;
    a->cur_used = 0;
    return a;
}

void *fdk_arena_alloc(fdk_arena *a, size_t size, size_t align)
{
    if (align == 0)
        align = 1;
    if (align & (align - 1))
        return NULL; /* powers of two only */
    for (fdk_arena *c = a; c; c = c->next) {
        size_t cap = c == a ? a->base_cap : c->cur_cap;
        char *base = c == a ? a->base : c->cur;
        size_t used = c == a ? a->used : c->cur_used;
        size_t aligned = (used + align - 1) & ~(align - 1);
        if (aligned + size <= cap) {
            void *p = base + aligned;
            used = aligned + size;
            if (c == a)
                a->used = used;
            else
                c->cur_used = used;
            return p;
        }
        if (c->next)
            continue;
        /* carve a fresh chunk at least as large as the request. The
         * usable start is rounded to 64 so every smaller alignment
         * works from the same origin (malloc only promises 16). */
        size_t ncap = cap * 2;
        if (size + align + 64 > ncap)
            ncap = size + align + 64;
        struct fdk_arena *chunk = calloc(1, sizeof(*chunk));
        if (!chunk)
            return NULL;
        chunk->cur_raw = malloc(ncap);
        if (!chunk->cur_raw) {
            free(chunk);
            return NULL;
        }
        chunk->cur = chunk->cur_raw;
        size_t slack =
            (size_t)(-(uintptr_t)chunk->cur) & (size_t)63;
        chunk->cur_cap = ncap - slack;
        chunk->cur_used = 0;
        chunk->cur += slack;
        c->next = chunk;
    }
    return NULL;
}

char *fdk_arena_strdup(fdk_arena *a, const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = fdk_arena_alloc(a, n, 1);
    if (p)
        memcpy(p, s, n);
    return p;
}

void fdk_arena_reset(fdk_arena *a)
{
    /* keep the first chunk, free the rest */
    struct fdk_arena *c = a->next;
    while (c) {
        struct fdk_arena *n = c->next;
        free(c->cur_raw);
        free(c);
        c = n;
    }
    a->next = NULL;
    a->used = 0;
    a->cur_used = 0;
}

void fdk_arena_destroy(fdk_arena *a)
{
    fdk_arena_reset(a);
    free(a->raw);
    free(a);
}

/* ---------------------------------------------------------------- vec */

void fdk_vec_init(fdk_vec *v, size_t elem_size)
{
    v->data = NULL;
    v->len = v->cap = 0;
    v->elem = elem_size ? elem_size : 1;
}

void fdk_vec_free(fdk_vec *v)
{
    free(v->data);
    v->data = NULL;
    v->len = v->cap = 0;
}

int fdk_vec_reserve(fdk_vec *v, size_t cap)
{
    if (v->cap >= cap)
        return 0;
    if (v->elem == 0)
        return -1; /* an uninitialised vector cannot reserve */
    size_t ncap = v->cap ? v->cap : 8;
    while (ncap < cap) {
        if (ncap > SIZE_MAX / 2) {
            /* the doubling would wrap size_t: fall back to the exact
             * capacity, checked below */
            ncap = cap;
            break;
        }
        ncap *= 2;
    }
    /* ncap * elem must never wrap: a wrapped byte count asks for a
     * tiny "successful" allocation and then overflows the heap */
    if (ncap > SIZE_MAX / v->elem)
        return -1;
    void *p = realloc(v->data, ncap * v->elem);
    if (!p)
        return -1;
    v->data = p;
    v->cap = ncap;
    return 0;
}

int fdk_vec_push(fdk_vec *v, const void *elem)
{
    if (fdk_vec_reserve(v, v->len + 1) != 0)
        return -1;
    if (elem)
        memcpy((char *)v->data + v->len * v->elem, elem, v->elem);
    v->len++;
    return 0;
}

int fdk_vec_insert(fdk_vec *v, size_t index, const void *elem)
{
    if (index > v->len)
        return -1;
    if (fdk_vec_reserve(v, v->len + 1) != 0)
        return -1;
    memmove((char *)v->data + (index + 1) * v->elem,
            (char *)v->data + index * v->elem,
            (v->len - index) * v->elem);
    if (elem)
        memcpy((char *)v->data + index * v->elem, elem, v->elem);
    v->len++;
    return 0;
}

void fdk_vec_remove(fdk_vec *v, size_t index)
{
    if (index >= v->len)
        return;
    memmove((char *)v->data + index * v->elem,
            (char *)v->data + (index + 1) * v->elem,
            (v->len - index - 1) * v->elem);
    v->len--;
}

void fdk_vec_remove_range(fdk_vec *v, size_t index, size_t count)
{
    if (index >= v->len)
        return;
    if (index + count > v->len)
        count = v->len - index;
    memmove((char *)v->data + index * v->elem,
            (char *)v->data + (index + count) * v->elem,
            (v->len - index - count) * v->elem);
    v->len -= count;
}

void fdk_vec_clear(fdk_vec *v)
{
    v->len = 0;
}

void *fdk_vec_at(const fdk_vec *v, size_t index)
{
    if (index >= v->len)
        return NULL;
    return (char *)v->data + index * v->elem;
}

void fdk_vec_sort(fdk_vec *v, int (*cmp)(const void *, const void *))
{
    if (v->len > 1 && cmp)
        qsort(v->data, v->len, v->elem, cmp);
}

/* ---------------------------------------------------------------- map */

struct fdk_map {
    struct entry {
        char *key;
        void *value;
    } *slots;
    size_t cap; /* power of two */
    size_t len;
};

static size_t fnv1a(const char *s)
{
    size_t h = 1469598103934665603ull;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ull;
    }
    return h;
}

fdk_map *fdk_map_create(void)
{
    fdk_map *m = calloc(1, sizeof(*m));
    if (!m)
        return NULL;
    m->cap = 16;
    m->slots = calloc(m->cap, sizeof(m->slots[0]));
    if (!m->slots) {
        free(m);
        return NULL;
    }
    return m;
}

void fdk_map_destroy(fdk_map *m)
{
    if (!m)
        return;
    for (size_t i = 0; i < m->cap; i++)
        free(m->slots[i].key);
    free(m->slots);
    free(m);
}

static bool map_grow(fdk_map *m)
{
    if (m->len * 4 <= m->cap * 3)
        return true; /* keep the load factor under 0.75 */
    size_t ncap = m->cap * 2;
    struct entry *ns = calloc(ncap, sizeof(m->slots[0]));
    if (!ns)
        return false;
    for (size_t i = 0; i < m->cap; i++) {
        if (!m->slots[i].key)
            continue;
        size_t j = fnv1a(m->slots[i].key) & (ncap - 1);
        while (ns[j].key)
            j = (j + 1) & (ncap - 1);
        ns[j] = m->slots[i];
    }
    free(m->slots);
    m->slots = ns;
    m->cap = ncap;
    return true;
}

int fdk_map_set(fdk_map *m, const char *key, void *value)
{
    if (!m || !key)
        return -1;
    if (!map_grow(m))
        return -1;
    size_t i = fnv1a(key) & (m->cap - 1);
    while (m->slots[i].key) {
        if (strcmp(m->slots[i].key, key) == 0) {
            m->slots[i].value = value;
            return 0;
        }
        i = (i + 1) & (m->cap - 1);
    }
    m->slots[i].key = strdup(key);
    if (!m->slots[i].key)
        return -1;
    m->slots[i].value = value;
    m->len++;
    return 0;
}

void *fdk_map_get(const fdk_map *m, const char *key)
{
    if (!m || !m->slots || !key)
        return NULL;
    size_t i = fnv1a(key) & (m->cap - 1);
    while (m->slots[i].key) {
        if (strcmp(m->slots[i].key, key) == 0)
            return m->slots[i].value;
        i = (i + 1) & (m->cap - 1);
    }
    return NULL;
}

bool fdk_map_remove(fdk_map *m, const char *key)
{
    if (!m || !m->slots || !key)
        return false;
    size_t i = fnv1a(key) & (m->cap - 1);
    while (m->slots[i].key) {
        if (strcmp(m->slots[i].key, key) == 0) {
            free(m->slots[i].key);
            m->slots[i].key = NULL;
            m->slots[i].value = NULL;
            m->len--;
            /* rehash the cluster after the hole: entries after it may
             * have probed across i, so lookups would die in the gap */
            size_t j = (i + 1) & (m->cap - 1);
            while (m->slots[j].key) {
                struct entry e = m->slots[j];
                m->slots[j].key = NULL;
                m->slots[j].value = NULL;
                size_t k = fnv1a(e.key) & (m->cap - 1);
                while (m->slots[k].key)
                    k = (k + 1) & (m->cap - 1);
                m->slots[k] = e;
                j = (j + 1) & (m->cap - 1);
            }
            return true;
        }
        i = (i + 1) & (m->cap - 1);
    }
    return false;
}

size_t fdk_map_count(const fdk_map *m)
{
    return m ? m->len : 0;
}

void fdk_map_foreach(fdk_map *m, fdk_map_visit visit, void *user)
{
    if (!m || !m->slots || !visit)
        return;
    for (size_t i = 0; i < m->cap; i++)
        if (m->slots[i].key &&
            !visit(m->slots[i].key, m->slots[i].value, user))
            return;
}
