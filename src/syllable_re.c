#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* syllable_re.c — the small regular-expression matcher the syllable
 * grammars run on (see syllable_re.h). The pattern compiles to a
 * program of a few instructions (a category set that consumes a glyph,
 * a split that tries two continuations, a jump, the end); the match
 * walks the glyphs once, carrying every continuation the program can
 * be in — so a pattern's alternatives never cost more than the
 * program's size per glyph, however ambiguous they are — and remembers
 * the farthest glyph at which the end was reached. */
#include "syllable_re.h"

#include <string.h>

enum { OP_CHAR = 1, OP_SPLIT, OP_JMP, OP_MATCH, OP_ANY };

typedef struct {
    syl_regex *r;
    const uint8_t *letter;
    bool ok;
} comp;

static int emit(comp *c, int op)
{
    if (c->r->len + 9 > SYL_RE_MAX_PROG) {
        c->ok = false;
        return c->r->len;
    }
    int at = c->r->len;
    c->r->prog[at] = (uint8_t)op;
    c->r->len = at + (op == OP_CHAR ? 9 : op == OP_SPLIT ? 5 : op == OP_JMP ? 3 : 1);
    return at;
}

static void patch16(comp *c, int at, int v)
{
    c->r->prog[at] = (uint8_t)(v >> 8);
    c->r->prog[at + 1] = (uint8_t)v;
}

static int read16(const syl_regex *r, int at)
{
    return (r->prog[at] << 8) | r->prog[at + 1];
}

/* the size of the instruction at `at` */
static int inst_len(const syl_regex *r, int at)
{
    return r->prog[at] == OP_CHAR   ? 9
           : r->prog[at] == OP_SPLIT ? 5
           : r->prog[at] == OP_JMP   ? 3
                                     : 1;
}

/* the program `src` appended to `c`'s, its offsets moved along */
static void place(comp *c, const syl_regex *src)
{
    int at = c->r->len;
    if (at + src->len > SYL_RE_MAX_PROG) {
        c->ok = false;
        return;
    }
    memcpy(c->r->prog + at, src->prog, (size_t)src->len);
    c->r->len = at + src->len;
    for (int i = at; i < c->r->len; i += inst_len(c->r, i)) {
        if (c->r->prog[i] == OP_SPLIT) {
            patch16(c, i + 1, read16(c->r, i + 1) + at);
            patch16(c, i + 3, read16(c->r, i + 3) + at);
        } else if (c->r->prog[i] == OP_JMP) {
            patch16(c, i + 1, read16(c->r, i + 1) + at);
        }
    }
}

/* the category set of a letter, a bracketed list or any glyph */
static void item_class(comp *c, const char **p)
{
    if (**p == '.') {
        emit(c, OP_ANY);
        (*p)++;
        return;
    }
    int at = emit(c, OP_CHAR);
    uint8_t *bits = c->r->prog + at + 1;
    memset(bits, 0, 8);
    bool set = **p == '[';
    if (set)
        (*p)++;
    for (;;) {
        int ch = (unsigned char)**p;
        if (!ch) {
            c->ok = false;
            return;
        }
        if (set && ch == ']') {
            (*p)++;
            break;
        }
        if (ch >= 128 || !c->letter[ch] || c->letter[ch] >= 64) {
            c->ok = false;
            return;
        }
        bits[c->letter[ch] >> 3] |= (uint8_t)(1u << (c->letter[ch] & 7));
        (*p)++;
        if (!set)
            break;
    }
}

static void alt(comp *c, const char **p);

/* one item with its quantifier: the item compiles on its own and is
 * then wrapped (a split in front for '?' and '*', a jump back for '*',
 * a split back for '+') */
static void item(comp *c, const char **p)
{
    syl_regex tmp;
    comp t = { &tmp, c->letter, true };
    tmp.len = 0;
    if (**p == '(') {
        (*p)++;
        alt(&t, p);
        if (**p != ')') {
            c->ok = false;
            return;
        }
        (*p)++;
    } else {
        item_class(&t, p);
    }
    if (!t.ok) {
        c->ok = false;
        return;
    }
    int quant = 0;
    if (**p == '?' || **p == '*' || **p == '+')
        quant = *(*p)++;
    if (quant == 0) {
        place(c, &tmp);
    } else if (quant == '?') {
        int sp = emit(c, OP_SPLIT);
        place(c, &tmp);
        patch16(c, sp + 1, sp + 5);
        patch16(c, sp + 3, c->r->len);
    } else if (quant == '*') {
        int sp = emit(c, OP_SPLIT);
        place(c, &tmp);
        int jmp = emit(c, OP_JMP);
        patch16(c, sp + 1, sp + 5);
        patch16(c, sp + 3, jmp + 3);
        patch16(c, jmp + 1, sp);
    } else {
        int body = c->r->len;
        place(c, &tmp);
        int sp = emit(c, OP_SPLIT);
        patch16(c, sp + 1, body);
        patch16(c, sp + 3, c->r->len);
    }
}

static void seq(comp *c, const char **p)
{
    while (c->ok && **p && **p != '|' && **p != ')')
        item(c, p);
}

/* a sequence, or the first of several alternatives (a split chooses,
 * the first jumps over the others) */
static void alt(comp *c, const char **p)
{
    seq(c, p);
    if (!c->ok || **p != '|')
        return;
    (*p)++;
    /* what compiled so far is the first alternative: it moves after
     * the split that chooses */
    syl_regex first;
    first.len = c->r->len;
    memcpy(first.prog, c->r->prog, (size_t)c->r->len);
    c->r->len = 0;
    int sp = emit(c, OP_SPLIT);
    place(c, &first);
    int jmp = emit(c, OP_JMP);
    /* the rest compiles on its own (it ends at ')' or at the end) */
    syl_regex rest;
    comp r = { &rest, c->letter, true };
    rest.len = 0;
    alt(&r, p);
    place(c, &rest);
    if (!r.ok)
        c->ok = false;
    patch16(c, sp + 1, sp + 5);
    patch16(c, sp + 3, jmp + 3);
    patch16(c, jmp + 1, c->r->len);
}

bool syl_regex_compile(syl_regex *r, const char *pattern, const uint8_t *letter)
{
    comp c = { r, letter, true };
    r->len = 0;
    const char *p = pattern;
    alt(&c, &p);
    if (!c.ok || *p)
        return false;
    emit(&c, OP_MATCH);
    return c.ok;
}

/* every instruction reachable from `pc` without consuming a glyph
 * joins the set; the end being among them is remembered */
static void closure(const syl_regex *r, int pc, uint8_t *in, int *set, int *n, bool *match)
{
    int work[2 * SYL_RE_MAX_PROG];
    int top = 0;
    work[top++] = pc;
    while (top > 0) {
        pc = work[--top];
        if (in[pc])
            continue;
        in[pc] = 1;
        uint8_t op = r->prog[pc];
        if (op == OP_SPLIT) {
            work[top++] = read16(r, pc + 1);
            work[top++] = read16(r, pc + 3);
        } else if (op == OP_JMP) {
            work[top++] = read16(r, pc + 1);
        } else {
            if (op == OP_MATCH)
                *match = true;
            set[(*n)++] = pc;
        }
    }
}

size_t syl_regex_match(const syl_regex *r, const uint8_t *cats, size_t n, size_t start)
{
    uint8_t in_cur[SYL_RE_MAX_PROG], in_next[SYL_RE_MAX_PROG];
    int cur[SYL_RE_MAX_PROG], next[SYL_RE_MAX_PROG];
    int ncur = 0, nnext;
    bool match = false;
    memset(in_cur, 0, sizeof in_cur);
    closure(r, 0, in_cur, cur, &ncur, &match);
    size_t best = start;
    size_t pos = start;
    for (;;) {
        if (match)
            best = pos;
        if (pos >= n)
            break;
        memset(in_next, 0, sizeof in_next);
        nnext = 0;
        match = false;
        uint8_t cat = cats[pos];
        bool any = false;
        for (int k = 0; k < ncur; k++) {
            int pc = cur[k];
            if (r->prog[pc] == OP_ANY) {
                closure(r, pc + 1, in_next, next, &nnext, &match);
                any = true;
            } else if (r->prog[pc] == OP_CHAR && (r->prog[pc + 1 + (cat >> 3)] & (1u << (cat & 7)))) {
                closure(r, pc + 9, in_next, next, &nnext, &match);
                any = true;
            }
        }
        if (!any)
            break;
        memcpy(in_cur, in_next, sizeof in_cur);
        memcpy(cur, next, sizeof cur);
        ncur = nnext;
        pos++;
    }
    return best;
}
