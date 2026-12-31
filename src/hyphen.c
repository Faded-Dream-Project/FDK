/*
 * hyphen.c — hyphenation patterns in TeX's format: the \patterns{...}
 * block of a pattern file (hyph-en-us.tex and the others of the hyph-utf8
 * set, UTF-8), the \hyphenation{...} exceptions and the left and right
 * minima.
 *
 * The patterns go into a trie whose symbols are the pattern's code
 * points: the letters, the dots of a word's ends and the digits of the
 * values (Liang's algorithm). A word is wrapped in dots and every
 * substring is walked in the trie; the digits met along the way raise
 * the value of the gap after the letter they follow, and a hyphen may go
 * into a gap whose value is odd, as far from both ends of the word as
 * the minima ask. A digit is a symbol of its own in the trie, because the
 * values a pattern carries depend on what follows it: after a letter the
 * walk continues through the digits it meets as well as through the
 * letter itself.
 *
 * No patterns ship with the toolkit; an application loads those of its
 * language and hands the hyphenator to a paragraph.
 */
#include "fdk_internal.h"
#include "fdk_font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t cp;    /* the code point on the edge into the node */
    uint8_t value;  /* a digit node: its value; 0 for a letter or a dot */
    uint8_t end;    /* a pattern ends here */
    uint32_t child; /* the first child (a node index), 0: none */
    uint32_t next;  /* the next sibling (a node index), 0: none */
} hnode;

struct fdk_hyphenator {
    hnode *nodes; /* nodes[0] is the root: no code point of its own */
    uint32_t n_nodes, cap_nodes;
    /* the exceptions: the lowercase code points of each word with '-' at
     * its points, 0 between two words */
    uint32_t *exceptions;
    size_t exc_len, exc_cap;
    int n_patterns, n_exceptions;
    int left, right;
};

#define HY_MAX_NODES (8u * 1024u * 1024u)
#define HY_MAX_FILE (64u * 1024u * 1024u)
#define HY_MAX_TOKEN 1024 /* code points of one pattern */
#define HY_MAX_WORD 1024  /* letters of a word that is hyphenated */

/* ---- the trie ---------------------------------------------------------- */

static uint32_t node_new(fdk_hyphenator *h)
{
    if (h->n_nodes >= HY_MAX_NODES)
        return 0;
    if (h->n_nodes >= h->cap_nodes) {
        uint32_t cap = h->cap_nodes ? h->cap_nodes * 2 : 1024;
        hnode *n = realloc(h->nodes, (size_t)cap * sizeof(hnode));
        if (!n)
            return 0;
        h->nodes = n;
        h->cap_nodes = cap;
    }
    uint32_t at = h->n_nodes++;
    memset(&h->nodes[at], 0, sizeof(hnode));
    return at;
}

static uint32_t child_cp(const fdk_hyphenator *h, uint32_t at, uint32_t cp)
{
    for (uint32_t c = h->nodes[at].child; c; c = h->nodes[c].next)
        if (h->nodes[c].cp == cp)
            return c;
    return 0;
}

/* the value of a digit node */
static void set_value(fdk_hyphenator *h, uint32_t at, uint32_t cp)
{
    if (cp >= '1' && cp <= '9')
        h->nodes[at].value = (uint8_t)(cp - '0');
}

/* add a pattern: its code points in order, the digits included */
static bool add_pattern(fdk_hyphenator *h, const uint32_t *cps, int n)
{
    uint32_t at = 0;
    for (int i = 0; i < n; i++) {
        uint32_t c = child_cp(h, at, cps[i]);
        if (!c) {
            c = node_new(h);
            if (!c)
                return false;
            h->nodes[c].cp = cps[i];
            set_value(h, c, cps[i]);
            uint32_t *link = &h->nodes[at].child; /* a new sibling goes last */
            while (*link)
                link = &h->nodes[*link].next;
            *link = c;
        }
        at = c;
    }
    h->nodes[at].end = 1;
    return true;
}

/* ---- the bytes of the file --------------------------------------------- */

/* decode one code point; its length, 0 at the end, -1 when the bytes are
 * not valid UTF-8 */
static int dec(const char *s, const char *end, uint32_t *cp)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u >= (const unsigned char *)end)
        return 0;
    unsigned c = u[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    int n = c >= 0xF0 && c <= 0xF4 ? 4 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xC2 && c <= 0xDF ? 2 : 0;
    if (!n || u + n > (const unsigned char *)end)
        return -1;
    uint32_t v = c & (0xFFu >> (n + 1));
    for (int i = 1; i < n; i++) {
        if ((u[i] & 0xC0) != 0x80)
            return -1;
        v = (v << 6) | (u[i] & 0x3Fu);
    }
    if ((n == 3 && v < 0x800) || (n == 4 && v < 0x10000) || v > 0x10FFFF ||
        (v >= 0xD800 && v <= 0xDFFF))
        return -1;
    *cp = v;
    return n;
}

static bool is_digit(uint32_t cp)
{
    return cp >= '0' && cp <= '9';
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* a token of a pattern block as a pattern: its code points with the
 * letters mapped to lowercase and the digits as they are. Returns the
 * count, 0 when the token is not a pattern (no letter; a dot anywhere
 * but at the token's ends; two digits side by side; the '/' of a
 * nonstandard hyphenation), -1 when the token is too long or not
 * UTF-8. A digit may stand next to an end's dot (.4oth3, e2t1rot1.). */
static int pattern_of(const char *s, const char *end, uint32_t *cps, int cap)
{
    int n = 0, letters = 0;
    for (const char *p = s; p < end;) {
        uint32_t cp;
        int len = dec(p, end, &cp);
        if (len <= 0)
            return -1;
        p += len;
        if (n >= cap)
            return -1;
        if (cp == '/' || cp == '=')
            return 0;
        if (is_digit(cp) || cp == '.') {
            if (n && is_digit(cps[n - 1]) && is_digit(cp))
                return 0;
            cps[n++] = cp;
        } else {
            letters++;
            cps[n++] = fdk_utf8_lower(cp);
        }
    }
    for (int i = 0; i < n; i++)
        if (cps[i] == '.' && i != 0 && i != n - 1)
            return 0;
    return letters ? n : 0;
}

/* the body of the next \keyword{...} block from *at on: the bytes
 * between the braces; false when there is none. A % outside a block
 * starts a comment that runs to the end of its line. */
static bool block_at(const char *end, const char *keyword, const char **at, const char **body,
                     const char **body_end)
{
    size_t kl = strlen(keyword);
    const char *p = *at;
    while (p + 1 + kl < end) {
        if (*p == '%') {
            const char *nl = memchr(p, '\n', (size_t)(end - p));
            if (!nl)
                break;
            p = nl + 1;
            continue;
        }
        if (*p == '\\' && strncmp(p + 1, keyword, kl) == 0) {
            const char *q = p + 1 + kl;
            while (q < end && is_space(*q))
                q++;
            if (q < end && *q == '{') {
                const char *close = memchr(q + 1, '}', (size_t)(end - q - 1));
                if (!close)
                    return false;
                *at = close + 1;
                *body = q + 1;
                *body_end = close;
                return true;
            }
        }
        p++;
    }
    return false;
}

/* the next token of a block body (a comment runs to the end of its
 * line); false at the body's end */
static bool next_token(const char **p, const char *end, const char **start, const char **stop)
{
    while (*p < end) {
        if (**p == '%') {
            while (*p < end && **p != '\n')
                (*p)++;
        } else if (!is_space(**p)) {
            break;
        } else {
            (*p)++;
        }
    }
    if (*p >= end)
        return false;
    *start = *p;
    while (*p < end && !is_space(**p) && **p != '%')
        (*p)++;
    *stop = *p;
    return true;
}

/* the patterns of a \patterns{...} body */
static bool add_patterns(fdk_hyphenator *h, const char *body, const char *end)
{
    uint32_t *cps = malloc(sizeof(uint32_t) * HY_MAX_TOKEN);
    if (!cps)
        return false;
    const char *p = body, *start, *stop;
    while (next_token(&p, end, &start, &stop)) {
        int n = pattern_of(start, stop, cps, HY_MAX_TOKEN);
        if (n > 0) {
            if (!add_pattern(h, cps, n)) {
                free(cps);
                return false;
            }
            h->n_patterns++;
        }
    }
    free(cps);
    return true;
}

static bool exc_reserve(fdk_hyphenator *h, size_t extra)
{
    if (h->exc_len + extra + 1 <= h->exc_cap)
        return true;
    size_t cap = h->exc_cap ? h->exc_cap * 2 : 1024;
    while (cap < h->exc_len + extra + 1)
        cap *= 2;
    uint32_t *n = realloc(h->exceptions, cap * sizeof(uint32_t));
    if (!n)
        return false;
    h->exceptions = n;
    h->exc_cap = cap;
    return true;
}

/* the exceptions of a \hyphenation{...} body: words with - at their
 * points. A token that is not letters and hyphens, that starts or ends
 * with a hyphen or that has two hyphens side by side is left out. */
static bool add_exceptions(fdk_hyphenator *h, const char *body, const char *end)
{
    const char *p = body, *start, *stop;
    while (next_token(&p, end, &start, &stop)) {
        if (!exc_reserve(h, (size_t)(stop - start) + 1))
            return false;
        size_t at = h->exc_len;
        int letters = 0;
        bool ok = true, hyphen_before = true, ends_with_hyphen = false;
        for (const char *q = start; q < stop;) {
            uint32_t cp;
            int len = dec(q, stop, &cp);
            if (len <= 0 || is_space((char)cp) || cp == '%' || cp == '{' || cp == '}') {
                ok = false;
                break;
            }
            q += len;
            if (cp == '-') {
                if (hyphen_before) /* the first or two in a row */
                    ok = false;
                h->exceptions[at++] = '-';
                ends_with_hyphen = true;
                hyphen_before = true;
            } else {
                letters++;
                h->exceptions[at++] = fdk_utf8_lower(cp);
                ends_with_hyphen = false;
                hyphen_before = false;
            }
        }
        if (!ok || letters < 1 || ends_with_hyphen)
            continue;
        h->exceptions[at++] = 0;
        h->exc_len = at;
        h->n_exceptions++;
    }
    return true;
}

/* \lefthyphenmin=N and \righthyphenmin=N when the file sets them (the
 * language files of TeX Live do; the pattern files themselves need not) */
static void read_minima(fdk_hyphenator *h, const char *s, const char *end)
{
    static const char *const names[2] = {"lefthyphenmin", "righthyphenmin"};
    for (int k = 0; k < 2; k++) {
        size_t kl = strlen(names[k]);
        for (const char *p = s; p + 1 + kl < end; p++) {
            if (*p != '\\' || strncmp(p + 1, names[k], kl) != 0)
                continue;
            const char *q = p + 1 + kl;
            while (q < end && is_space(*q))
                q++;
            if (q >= end || *q != '=')
                continue;
            q++;
            while (q < end && is_space(*q))
                q++;
            if (q < end && is_digit((unsigned char)*q)) {
                int v = 0;
                while (q < end && is_digit((unsigned char)*q) && v < 1000)
                    v = v * 10 + (*q++ - '0');
                if (v >= 1)
                    *(k ? &h->right : &h->left) = v;
            }
            break;
        }
    }
}

/* the hunspell and libhyphen dictionary format (.dic): an encoding name
 * on the first line, LEFTHYPHENMIN and RIGHTHYPHENMIN lines, then one
 * pattern per line. Only UTF-8 is read; a file whose first line is not
 * one word is not a dictionary and loads nothing here. */
static bool hy_parse_dic(fdk_hyphenator *h, const char *s, const char *end)
{
    const char *nl = memchr(s, '\n', (size_t)(end - s));
    const char *stop = nl ? nl : end;
    while (stop > s && (stop[-1] == '\r' || stop[-1] == ' '))
        stop--;
    size_t first = (size_t)(stop - s);
    if (first == 0 || memchr(s, ' ', first) || memchr(s, '{', first) || memchr(s, '\\', first) ||
        memchr(s, '.', first) || memchr(s, '%', first))
        return true;
    if (first != 5 || strncasecmp(s, "UTF-8", 5) != 0) {
        fdk__set_error("fdk_hyphenator_load_mem: only UTF-8 patterns are read, not %.*s",
                       (int)first, s);
        return false;
    }
    /* the minima of a dictionary without the lines: libhyphen's 2 and 2
     * (a TeX pattern file keeps TeX's 2 and 3) */
    h->left = h->right = 2;
    static const char *const names[2] = {"LEFTHYPHENMIN", "RIGHTHYPHENMIN"};
    for (const char *p = nl ? nl + 1 : end; p < end;) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        const char *line_end = eol ? eol : end;
        const char *q = p;
        while (q < line_end && (*q == ' ' || *q == '\t' || *q == '\r'))
            q++;
        bool skip = q >= line_end || *q == '%';
        for (int k = 0; k < 2 && !skip; k++) {
            size_t kl = strlen(names[k]);
            if ((size_t)(line_end - q) > kl && strncasecmp(q, names[k], kl) == 0) {
                int v = 0;
                for (const char *d = q + kl; d < line_end; d++)
                    if (is_digit((unsigned char)*d))
                        v = v * 10 + (*d - '0');
                if (v >= 1)
                    *(k ? &h->right : &h->left) = v;
                skip = true;
            }
        }
        if (!skip && !add_patterns(h, q, line_end))
            return false;
        p = eol ? eol + 1 : end;
    }
    return true;
}

static bool hy_parse(fdk_hyphenator *h, const char *s, const char *end)
{
    const char *at = s, *body, *body_end;
    bool blocks = false;
    read_minima(h, s, end);
    while (block_at(end, "patterns", &at, &body, &body_end)) {
        blocks = true;
        if (!add_patterns(h, body, body_end))
            return false;
    }
    at = s;
    while (block_at(end, "hyphenation", &at, &body, &body_end)) {
        blocks = true;
        if (!add_exceptions(h, body, body_end))
            return false;
    }
    return blocks || hy_parse_dic(h, s, end);
}

/* ---- the lookup -------------------------------------------------------- */

/* the walk of one place of the word through the trie: the values met
 * on the path are kept in tmp until a pattern ends, when they count */
static void walk(const fdk_hyphenator *h, uint32_t node, int pos, const uint32_t *word, int total,
                 uint8_t *tmp, uint8_t *val)
{
    bool digit = h->nodes[node].value != 0;
    uint8_t saved = 0;
    if (digit) {
        /* the digit marks the gap after the letter before it */
        saved = tmp[pos];
        if (h->nodes[node].value > tmp[pos])
            tmp[pos] = h->nodes[node].value;
    }
    if (h->nodes[node].end) {
        for (int k = 0; k <= total; k++)
            if (tmp[k] > val[k])
                val[k] = tmp[k];
    }
    if (pos < total) {
        for (uint32_t c = h->nodes[node].child; c; c = h->nodes[c].next) {
            if (h->nodes[c].value)
                walk(h, c, pos, word, total, tmp, val);
            else if (h->nodes[c].cp == word[pos])
                walk(h, c, pos + 1, word, total, tmp, val);
        }
    }
    if (digit)
        tmp[pos] = saved;
}

/* Liang's walk: the values of the gaps of a word wrapped in dots (the
 * gap k lies before word[k]) */
static void liang(const fdk_hyphenator *h, const uint32_t *word, int total, uint8_t *val)
{
    uint8_t tmp[HY_MAX_WORD + 3];
    if (total > HY_MAX_WORD + 2)
        total = HY_MAX_WORD + 2; /* a very long word: its first letters */
    for (int start = 0; start < total; start++) {
        memset(tmp, 0, (size_t)total + 1);
        for (uint32_t c = h->nodes[0].child; c; c = h->nodes[c].next) {
            if (h->nodes[c].value)
                walk(h, c, start, word, total, tmp, val);
            else if (h->nodes[c].cp == word[start])
                walk(h, c, start + 1, word, total, tmp, val);
        }
    }
}

/* whether an exception spells the word (its lowercase letters are
 * word[1]..word[n]); then, with val, the gaps it hyphenates are marked */
static bool exception_matches(const uint32_t *exc, const uint32_t *word, int n, uint8_t *val)
{
    int k = 1;
    for (size_t i = 0; exc[i]; i++) {
        if (exc[i] == '-') {
            if (val && k <= n)
                val[k] = 1; /* the gap before letter k */
            continue;
        }
        if (k > n || exc[i] != word[k])
            return false;
        k++;
    }
    return k == n + 1;
}

/* ---- the API ----------------------------------------------------------- */

static fdk_hyphenator *hy_new(void)
{
    fdk_hyphenator *h = calloc(1, sizeof *h);
    if (h) {
        h->left = 2;
        h->right = 3;
    }
    return h;
}

fdk_hyphenator *fdk_hyphenator_load_mem(const void *data, size_t size)
{
    if (size > HY_MAX_FILE || (!data && size)) {
        fdk__set_error("fdk_hyphenator_load_mem: %s", size > HY_MAX_FILE ? "the patterns are too large"
                                                                        : "no data");
        return NULL;
    }
    fdk__set_error("");
    fdk_hyphenator *h = hy_new();
    node_new(h); /* the root is node 0 */
    if (!h || h->n_nodes != 1) {
        fdk_hyphenator_destroy(h);
        fdk__set_error("fdk_hyphenator_load_mem: out of memory");
        return NULL;
    }
    if (!hy_parse(h, data, (const char *)data + size)) {
        fdk_hyphenator_destroy(h);
        if (!fdk_last_error()[0])
            fdk__set_error("fdk_hyphenator_load_mem: out of memory, or more patterns than a "
                           "hyphenator holds");
        return NULL;
    }
    if (!h->n_patterns && !h->n_exceptions) {
        fdk_hyphenator_destroy(h);
        fdk__set_error("fdk_hyphenator_load_mem: no \\patterns or \\hyphenation block");
        return NULL;
    }
    return h;
}

fdk_hyphenator *fdk_hyphenator_load(const char *path)
{
    if (!path || !*path) {
        fdk__set_error("fdk_hyphenator_load: no path");
        return NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fdk__set_error("fdk_hyphenator_load: cannot open %s", path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        fdk__set_error("fdk_hyphenator_load: cannot read %s", path);
        return NULL;
    }
    long size = ftell(fp);
    if (size < 0 || (unsigned long)size > HY_MAX_FILE) {
        fclose(fp);
        fdk__set_error("fdk_hyphenator_load: %s is too large", path);
        return NULL;
    }
    rewind(fp);
    char *buf = malloc((size_t)size + 1);
    if (!buf) {
        fclose(fp);
        fdk__set_error("fdk_hyphenator_load: out of memory");
        return NULL;
    }
    if (size && fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        fclose(fp);
        fdk__set_error("fdk_hyphenator_load: cannot read %s", path);
        return NULL;
    }
    fclose(fp);
    fdk_hyphenator *h = fdk_hyphenator_load_mem(buf, (size_t)size);
    free(buf);
    return h;
}

void fdk_hyphenator_destroy(fdk_hyphenator *h)
{
    if (!h)
        return;
    free(h->nodes);
    free(h->exceptions);
    free(h);
}

bool fdk_hyphenator_set_minima(fdk_hyphenator *h, int left, int right)
{
    if (!h) {
        fdk__set_error("fdk_hyphenator_set_minima: no hyphenator");
        return false;
    }
    if (left < 1 || right < 1) {
        fdk__set_error("fdk_hyphenator_set_minima: the minima are below 1");
        return false;
    }
    h->left = left;
    h->right = right;
    return true;
}

void fdk_hyphenator_minima(const fdk_hyphenator *h, int *left, int *right)
{
    if (left)
        *left = h ? h->left : 2;
    if (right)
        *right = h ? h->right : 3;
}

bool fdk_hyphenator_stats(const fdk_hyphenator *h, int *patterns, int *exceptions)
{
    if (!h) {
        fdk__set_error("fdk_hyphenator_stats: no hyphenator");
        return false;
    }
    if (patterns)
        *patterns = h->n_patterns;
    if (exceptions)
        *exceptions = h->n_exceptions;
    return true;
}

static bool is_apostrophe(uint32_t cp)
{
    return cp == '\'' || cp == 0x2019;
}

int fdk_hyphenator_points(const fdk_hyphenator *h, const char *utf8, int len, int *out, int cap)
{
    if (!h || !utf8 || len < 0 || (cap > 0 && !out)) {
        fdk__set_error("fdk_hyphenator_points: bad arguments");
        return -1;
    }
    if (len == 0)
        return 0;
    /* the text must be UTF-8; its characters are counted on the way */
    const char *p = utf8, *end = utf8 + len;
    int n = 0;
    while (p < end) {
        uint32_t cp;
        int l = dec(p, end, &cp);
        if (l <= 0) {
            fdk__set_error("fdk_hyphenator_points: the text is not UTF-8 at byte %d",
                           (int)(p - utf8));
            return -1;
        }
        p += l;
        n++;
    }
    fdk_seg_char *ch = malloc(sizeof(fdk_seg_char) * (size_t)n);
    uint32_t *word = malloc(sizeof(uint32_t) * ((size_t)n + 2));
    int *letter_char = malloc(sizeof(int) * ((size_t)n + 2));
    uint8_t *val = malloc((size_t)n + 3), *barrier = malloc((size_t)n + 2);
    if (!ch || !word || !letter_char || !val || !barrier) {
        free(ch);
        free(word);
        free(letter_char);
        free(val);
        free(barrier);
        fdk__set_error("fdk_hyphenator_points: out of memory");
        return -1;
    }
    fdk__seg_analyze(utf8, len, 0, ch, n);
    int total = 0, i = 0;
    while (i < n) {
        /* a word: a run of letters; the marks of a letter (merged into
         * it by the segmentation) stay with it */
        if (ch[i].merged || !fdk__seg_letter(ch[i].lb)) {
            i++;
            continue;
        }
        int start = i, k = 1;
        bool pending = false; /* the next letter follows an apostrophe */
        word[0] = '.';
        for (;;) {
            word[k] = fdk_utf8_lower(ch[i].cp);
            letter_char[k] = i;
            barrier[k] = pending;
            pending = false;
            k++;
            i++;
            while (i < n && ch[i].merged)
                i++;
            if (i + 1 < n && is_apostrophe(ch[i].cp) && fdk__seg_letter(ch[i + 1].lb) &&
                !ch[i + 1].merged) {
                /* the word goes on past the apostrophe; the gap there is
                 * no point */
                i++;
                pending = true;
            } else if (i >= n || ch[i].merged || !fdk__seg_letter(ch[i].lb)) {
                break;
            }
        }
        word[k] = '.';
        int n_letters = k - 1;
        /* a digit at either end of the word: TeX hyphenates letters only */
        bool digit = (start > 0 && fdk__seg_digit(ch[start - 1].lb)) ||
                     (i < n && fdk__seg_digit(ch[i].lb));
        if (digit || n_letters < 2 || n_letters > HY_MAX_WORD)
            continue;
        memset(val, 0, (size_t)k + 2);
        bool found = false, blocked = false;
        for (int j = 1; j <= n_letters; j++)
            blocked = blocked || barrier[j];
        for (size_t e = 0; e < h->exc_len && !found && !blocked;) {
            if (exception_matches(h->exceptions + e, word, n_letters, NULL)) {
                exception_matches(h->exceptions + e, word, n_letters, val);
                found = true;
            }
            while (e < h->exc_len && h->exceptions[e])
                e++;
            e++;
        }
        int left = found ? 1 : h->left, right = found ? 1 : h->right;
        if (!found) {
            if (n_letters < left + right)
                continue;
            liang(h, word, k + 1, val);
        }
        /* the gap before letter j (1 is the first letter): a hyphen never
         * starts a word */
        for (int j = 2; j <= n_letters; j++) {
            /* left letters before the gap, right letters after it */
            if (!(val[j] & 1) || barrier[j] || j - 1 < left || n_letters - j + 1 < right)
                continue;
            if (total < cap)
                out[total] = ch[letter_char[j]].off;
            total++;
        }
    }
    free(ch);
    free(word);
    free(letter_char);
    free(val);
    free(barrier);
    return total;
}
