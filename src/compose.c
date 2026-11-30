/* Built-in Compose engine: the input layer's self-sufficient dead-key
 * path when no input-method server is reachable. Parses the system
 * Compose file (XCOMPOSEFILE, then the standard locale location) and
 * runs the dead-key / Multi_key sequences on the keysym stream.
 * XIM stays preferred when a server exists (see platform_x11.c); this
 * engine is what makes dead keys work everywhere else. */
#include "fdk/fdk_compose.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a trie node: one keysym of a sequence; leaves carry the result (a
 * single UTF-8 string — files with multi-event results are skipped;
 * none of the common sequences use them) */
typedef struct cnode {
    uint32_t keysym;
    bool leaf;
    char result[8];
    struct cnode *child, *next; /* next keysym, alternatives */
} cnode;

struct fdk_compose {
    cnode root;
    cnode *state; /* NULL = at the root */
};

/* strip comments/blank lines; NULL when nothing to parse */
static char *compose_line(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s == '#' || *s == '\0' || *s == '\n')
        return NULL;
    for (char *p = s; *p; p++)
        if (*p == '#') {
            *p = '\0';
            break;
        }
    return s;
}

/* the result field: a quoted UTF-8 string (escapes \" and \\) */
static bool compose_result(const char *tok, char *out, size_t cap)
{
    if (tok[0] != '"')
        return false;
    const char *p = tok + 1;
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            if (!*p)
                return false;
        }
        if (n + 1 >= cap)
            return false;
        out[n++] = *p++;
    }
    if (*p != '"' || n == 0)
        return false;
    out[n] = '\0';
    return true;
}

/* follow (or build) the edge for one keysym */
static cnode *trie_step(cnode *cur, uint32_t ks)
{
    cnode *ch = cur->child;
    while (ch && ch->keysym != ks)
        ch = ch->next;
    if (ch)
        return ch;
    ch = calloc(1, sizeof *ch);
    if (!ch)
        return NULL;
    ch->keysym = ks;
    ch->next = cur->child;
    cur->child = ch;
    return ch;
}

fdk_compose *fdk_compose_open(uint32_t (*resolve)(const char *name))
{
    const char *path = getenv("XCOMPOSEFILE");
    char fallback[256];
    if (!path || !*path) {
        const char *xdg = getenv("XDG_DATA_DIRS");
        if (xdg && *xdg && strchr(xdg, ':') == NULL)
            snprintf(fallback, sizeof fallback,
                     "%s/X11/locale/en_US.UTF-8/Compose", xdg);
        else
            snprintf(fallback, sizeof fallback,
                     "/usr/share/X11/locale/en_US.UTF-8/Compose");
        path = fallback;
    }
    FILE *fp = fopen(path, "r");
    if (!fp)
        return NULL;
    fdk_compose *c = calloc(1, sizeof *c);
    if (!c) {
        fclose(fp);
        return NULL;
    }
    char line[512];
    while (fgets(line, sizeof line, fp)) {
        char *s = compose_line(line);
        if (!s)
            continue;
        /* lines are `<keysym> [<keysym> ...] : "result" name # comment`
         * — a bare first word (a `keysym` or `include` directive) is
         * skipped: the engine only learns sequences */
        if (s[0] != '<')
            continue;
        cnode *cur = &c->root;
        bool ok = true;
        char *save = s;
        for (;;) {
            char *tok = strtok_r(save, " \t", &save);
            if (!tok) {
                ok = false;
                break;
            }
            if (strcmp(tok, ":") == 0)
                break;
            if (tok[0] != '<') {
                ok = false;
                break;
            }
            char *close = strchr(tok, '>');
            if (!close) {
                ok = false;
                break;
            }
            *close = '\0';
            char *name = tok + 1; /* strtok_r tokens stay mutable */
            while (*name == ' ')
                name++;
            /* `<keysym modifier>`: keep the first word only */
            char *sp = strchr(name, ' ');
            if (sp)
                *sp = '\0';
            uint32_t ks = resolve ? resolve(name) : 0;
            if (!ks) {
                ok = false;
                break;
            }
            cur = trie_step(cur, ks);
            if (!cur) {
                ok = false;
                break;
            }
        }
        if (!ok)
            continue;
        char *tok = strtok_r(save, " \t", &save);
        char result[8];
        if (!tok || !compose_result(tok, result, sizeof result))
            continue;
        cur->leaf = true;
        snprintf(cur->result, sizeof cur->result, "%s", result);
    }
    fclose(fp);
    return c;
}

void fdk_compose_close(fdk_compose *c)
{
    if (!c)
        return;
    /* free the trie: children first via an explicit stack (depth and
     * branching are small, the stack cannot overflow sanely) */
    cnode *stack[4096];
    int top = 0;
    if (c->root.child && top < (int)(sizeof stack / sizeof *stack))
        stack[top++] = c->root.child;
    while (top) {
        cnode *node = stack[--top];
        while (node) {
            cnode *next = node->next;
            if (node->child && top < (int)(sizeof stack / sizeof *stack))
                stack[top++] = node->child;
            free(node);
            node = next;
        }
    }
    free(c);
}

int fdk_compose_feed(fdk_compose *c, uint32_t keysym, char *out,
                     size_t cap)
{
    if (!c || !out || cap == 0)
        return FDK_COMPOSE_REJECT;
    cnode *start = c->state ? c->state : &c->root;
    cnode *next = start->child;
    while (next && next->keysym != keysym)
        next = next->next;
    if (!next) {
        if (c->state) {
            /* not this sequence: reset and give the key one chance
             * to start a fresh one (XIM semantics: the dead key is
             * lost, the key itself is not) */
            c->state = NULL;
            return fdk_compose_feed(c, keysym, out, cap);
        }
        return FDK_COMPOSE_REJECT; /* a normal key, nothing pending */
    }
    if (next->leaf) {
        c->state = NULL;
        snprintf(out, cap, "%s", next->result);
        return FDK_COMPOSE_RESULT;
    }
    c->state = next;
    return FDK_COMPOSE_PARTIAL;
}
