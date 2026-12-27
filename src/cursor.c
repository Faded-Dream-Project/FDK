/*
 * cursor.c — system cursor themes, in raw C (Phase 2's last item).
 *
 * FDK ships no cursors, exactly as it ships no fonts: it loads the
 * shapes the user already has, from the Xcursor theme directories
 * (XCURSOR_PATH, ~/.icons, XDG data dirs, /usr/share/pixmaps), honoring
 * XCURSOR_THEME / XCURSOR_SIZE and each theme's Inheritance= chain.
 * The Xcursor container (magic "Xcur", a table of contents, ARGB image
 * chunks with nominal sizes and hotspots) is parsed here; no libXcursor.
 *
 * Backends turn the loaded image into a platform cursor: X11 gets a
 * 1-bit shape + mask cursor (X11 core cursors are two-color), Wayland
 * the full ARGB image on a wl_surface. FDK_CURSOR_NONE needs no image.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CURSOR_MAX_SIZE 512

/* modern name first, then the traditional X11 alias older themes use;
 * each is tried until a theme has one */
typedef struct {
    fdk_cursor shape;
    const char *names[4];
} cursor_name;
static const cursor_name cursor_names[] = {
    { FDK_CURSOR_DEFAULT,     { "left_ptr", "arrow", NULL } },
    { FDK_CURSOR_TEXT,        { "text", "xterm", NULL } },
    { FDK_CURSOR_POINTER,     { "pointer", "hand2", "hand", NULL } },
    { FDK_CURSOR_CROSSHAIR,   { "crosshair", "cross", NULL } },
    { FDK_CURSOR_WAIT,        { "wait", "watch", NULL } },
    { FDK_CURSOR_MOVE,        { "move", "fleur", NULL } },
    { FDK_CURSOR_RESIZE_NS,   { "sb_v_double_arrow", "ns-resize", NULL } },
    { FDK_CURSOR_RESIZE_EW,   { "sb_h_double_arrow", "ew-resize", NULL } },
    { FDK_CURSOR_RESIZE_NWSE, { "nwse-resize", "top_left_corner", NULL } },
    { FDK_CURSOR_RESIZE_NESW, { "nesw-resize", "top_right_corner", NULL } },
    { FDK_CURSOR_NOT_ALLOWED, { "not-allowed", "crossed_circle", NULL } },
};

static fdk_cursor_image *cursor_cache[FDK_CURSOR_COUNT];

/* ------------------------------------------------------------ Xcursor --- */

/* the Xcursor container is little-endian (fields and pixels alike);
 * only the magic is a literal byte sequence */
static uint32_t le_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8
           | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* pick the image chunk whose nominal size (chunk subtype) is closest to
 * `size`; among equal sizes the first in the file wins (animation
 * frame 0). Chunks: type 0xFFFD0002, then a 36-byte header and w*h
 * big-endian ARGB pixels. */
static fdk_cursor_image *xcursor_parse(const uint8_t *data, size_t n,
                                       int size)
{
    static const uint8_t magic[4] = { 'X', 'c', 'u', 'r' };
    if (n < 16 || memcmp(data, magic, 4) != 0 || le_u32(data + 4) < 16)
        return NULL;
    uint32_t ntoc = le_u32(data + 12);
    if (ntoc == 0 || ntoc > 1024 || n < 16u + 12u * ntoc)
        return NULL;

    uint32_t best = 0, best_delta = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < ntoc; i++) {
        const uint8_t *t = data + 16 + 12 * i;
        uint32_t pos = le_u32(t + 8);
        /* the full 36-byte chunk header must be inside the file
         * BEFORE any field of it is read — a TOC entry may point at
         * a header that starts inside the file but runs past EOF
         * (truncated files do exactly that), and reading width,
         * height or hotspot from it walks off the buffer */
        if (le_u32(t) != 0xFFFD0002u || pos < 36 || pos >= n
            || (uint64_t)pos + 36u > (uint64_t)n)
            continue;
        uint32_t nominal = le_u32(t + 4);
        uint32_t delta = nominal > (uint32_t)size
                             ? nominal - (uint32_t)size
                             : (uint32_t)size - nominal;
        if (delta < best_delta) {
            best_delta = delta;
            best = pos;
        }
    }
    if (best == 0)
        return NULL;

    /* image chunk header: {chunk_bytes, type, subtype(nominal),
     * version, width, height, xhot, yhot, delay} — 9 LE u32 */
    const uint8_t *c = data + best;
    uint32_t w = le_u32(c + 16), h = le_u32(c + 20);
    uint32_t xhot = le_u32(c + 24), yhot = le_u32(c + 28);
    if (le_u32(c + 4) != 0xFFFD0002u || le_u32(c + 12) != 1u /* version */
        || w == 0 || h == 0 || w > CURSOR_MAX_SIZE || h > CURSOR_MAX_SIZE)
        return NULL;
    if (xhot >= w || yhot >= h)
        return NULL;
    if ((uint64_t)best + 36u + (uint64_t)w * h * 4u > n)
        return NULL;

    fdk_cursor_image *img = malloc(sizeof(*img));
    if (!img)
        return NULL;
    img->argb = fdk__mem_alloc((size_t)w * (size_t)h, 4u);
    if (!img->argb) {
        free(img);
        return NULL;
    }
    for (uint32_t i = 0; i < w * h; i++)
        img->argb[i] = le_u32(c + 36 + 4 * i); /* ARGB */
    img->width = (int)w;
    img->height = (int)h;
    img->xhot = (int)xhot;
    img->yhot = (int)yhot;
    return img;
}

/* in-memory entry for the fuzzer and the OOM regression: the same
 * parse and the same checks, no file behind it */
fdk_cursor_image *fdk__cursor_parse_mem(const uint8_t *data, size_t n,
                                       int size)
{
    return xcursor_parse(data, n, size);
}

/* -------------------------------------------------------------- theme --- */

static char *read_file(const char *path, size_t *len)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (n < 0 || n > 32L * 1024L * 1024L) {
        fclose(fp);
        return NULL;
    }
    char *buf = malloc((size_t)n > 0 ? (size_t)n : 1);
    if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *len = (size_t)n;
    return buf;
}

typedef struct {
    char **items;
    int n, cap;
} str_list;

static void push_split(str_list *l, const char *s, char sep)
{
    if (!s || !*s)
        return;
    char *copy = strdup(s);
    if (!copy)
        return;
    char *tok = copy;
    while (tok) {
        char *next = strchr(tok, sep);
        if (next)
            *next++ = '\0';
        if (*tok && l->n < l->cap) {
            char *entry = strdup(tok);
            if (entry)
                l->items[l->n++] = entry;
        }
        tok = next;
    }
    free(copy);
}

static void push_str(str_list *l, const char *s)
{
    if (!s || !*s || l->n >= l->cap)
        return;
    char *entry = strdup(s);
    if (entry)
        l->items[l->n++] = entry;
}

/* search roots, in Xcursor's order: XCURSOR_PATH, or ~/.icons,
 * XDG_DATA_DIRS/icons, /usr/share/pixmaps */
static void cursor_roots(str_list *l)
{
    const char *path_env = getenv("XCURSOR_PATH");
    if (path_env && *path_env) {
        push_split(l, path_env, ':');
        return;
    }
    char buf[512];
    const char *home = getenv("HOME");
    if (home) {
        snprintf(buf, sizeof(buf), "%s/.icons", home);
        push_str(l, buf);
        snprintf(buf, sizeof(buf), "%s/.local/share/icons", home);
        push_str(l, buf);
    }
    const char *xdg = getenv("XDG_DATA_DIRS");
    if (!xdg || !*xdg)
        xdg = "/usr/local/share:/usr/share";
    char *copy = strdup(xdg);
    if (copy) {
        char *tok = copy;
        while (tok) {
            char *next = strchr(tok, ':');
            if (next)
                *next++ = '\0';
            if (*tok) {
                if (*tok == '/')
                    snprintf(buf, sizeof(buf), "%s/icons", tok);
                else
                    snprintf(buf, sizeof(buf), "/usr/local/%s/icons", tok);
                push_str(l, buf);
            }
            tok = next;
        }
        free(copy);
    }
    push_str(l, "/usr/share/pixmaps");
}

static fdk_cursor_image *theme_lookup(const char *theme, const char *name,
                                      int size, int depth);

static fdk_cursor_image *theme_lookup_file(const char *root,
                                           const char *theme,
                                           const char *name, int size)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s/cursors/%s", root, theme, name);
    size_t n = 0;
    char *data = read_file(path, &n);
    if (!data)
        return NULL;
    fdk_cursor_image *img = xcursor_parse((const uint8_t *)data, n, size);
    free(data);
    return img;
}

/* "Inherits=parent,other" from <root>/<theme>/index.theme */
static char *theme_parents(const char *root, const char *theme)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s/index.theme", root, theme);
    size_t n = 0;
    char *data = read_file(path, &n);
    if (!data)
        return NULL;
    char *found = NULL;
    char *line = data;
    while (line && !found) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, "Inherits=", 9) == 0) {
            found = strdup(line + 9);
            if (found) {
                size_t len = strlen(found);
                while (len && (found[len - 1] == ' '
                               || found[len - 1] == '\r'
                               || found[len - 1] == '\t'))
                    found[--len] = '\0';
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(data);
    return found;
}

static fdk_cursor_image *theme_lookup(const char *theme, const char *name,
                                      int size, int depth)
{
    if (!theme || !*theme || !name || depth > 8)
        return NULL;
    str_list roots = { NULL, 0, 0 };
    roots.cap = 16;
    roots.items = calloc((size_t)roots.cap, sizeof(char *));
    if (!roots.items)
        return NULL;
    cursor_roots(&roots);

    fdk_cursor_image *img = NULL;
    for (int i = 0; i < roots.n && !img; i++)
        img = theme_lookup_file(roots.items[i], theme, name, size);
    if (!img) {
        /* follow the inheritance chain of the first root that has an
         * index.theme for this theme */
        for (int i = 0; i < roots.n && !img; i++) {
            char *parents = theme_parents(roots.items[i], theme);
            if (!parents)
                continue;
            char *tok = parents;
            while (tok && !img) {
                char *next = strchr(tok, ',');
                if (next)
                    *next++ = '\0';
                if (*tok)
                    img = theme_lookup(tok, name, size, depth + 1);
                tok = next;
            }
            free(parents);
        }
    }
    for (int i = 0; i < roots.n; i++)
        free(roots.items[i]);
    free(roots.items);
    return img;
}

static int wanted_size(void)
{
    const char *s = getenv("XCURSOR_SIZE");
    if (s) {
        int v = atoi(s);
        if (v >= 1 && v <= CURSOR_MAX_SIZE)
            return v;
    }
    return 24;
}

const fdk_cursor_image *fdk__cursor_load(fdk_cursor shape)
{
    if (shape < 0 || shape >= FDK_CURSOR_COUNT || shape == FDK_CURSOR_NONE)
        return NULL;
    if (cursor_cache[shape])
        return cursor_cache[shape];

    const cursor_name *want = NULL;
    for (size_t i = 0; i < sizeof(cursor_names) / sizeof(cursor_names[0]);
         i++)
        if (cursor_names[i].shape == shape)
            want = &cursor_names[i];
    if (!want)
        return NULL;

    const char *theme = getenv("XCURSOR_THEME");
    if (!theme || !*theme)
        theme = "default";
    int size = wanted_size();
    for (int i = 0; want->names[i]; i++) {
        fdk_cursor_image *img = theme_lookup(theme, want->names[i], size, 0);
        if (img) {
            cursor_cache[shape] = img;
            return img;
        }
    }
    return NULL;
}

void fdk__cursor_shutdown(void)
{
    for (int i = 0; i < FDK_CURSOR_COUNT; i++) {
        if (cursor_cache[i]) {
            free(cursor_cache[i]->argb);
            free(cursor_cache[i]);
            cursor_cache[i] = NULL;
        }
    }
}
