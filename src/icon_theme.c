/*
 * FDK — icon theme lookup (the freedesktop.org icon theme specification):
 * find the file of a named icon for a size.
 *
 * A theme lives under one of the icon roots (~/.icons, ~/.local/share/icons,
 * $XDG_DATA_DIRS/icons) in a directory named after it, described by an
 * index.theme file: an INI-like list of sections. The [Icon Theme] section
 * names the directories (and the themes it inherits from); every directory
 * section gives its size and whether the icons are fixed, scalable or
 * usable within a threshold around the size. For a requested size the
 * directories are searched in order of their distance from it (ties keep
 * the Directories order), then the inherited themes, then "hicolor", then
 * the unthemed directories (~/.icons, $XDG_DATA_DIRS/pixmaps,
 * /usr/share/pixmaps), each for name.png, name.svg and name.xpm.
 *
 * The Scale key is ignored: a lookup is for scale 1. Theme and icon names
 * are limited to characters that cannot leave the icon roots.
 */
#include "fdk_internal.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define ICON_NAME_MAX 64
#define ICON_TEXT_MAX (256 * 1024)
#define ICON_INHERITS_MAX 32
#define ICON_CHAIN_MAX 32
#define ICON_ROOTS_MAX 64
#define ICON_DIRS_MAX 2048

typedef struct {
    char name[ICON_NAME_MAX];
    int size, min, max, threshold;
    int type; /* 0 fixed, 1 scalable, 2 threshold */
} icon_dir;

typedef struct {
    icon_dir *dirs;
    int n_dirs;
    char inherits[ICON_INHERITS_MAX][ICON_NAME_MAX];
    int n_inherits;
} icon_theme;

typedef struct {
    char items[ICON_ROOTS_MAX][400];
    int n;
} str_list;

typedef struct {
    fdk_image *out;
    fdk_color color;   /* currentColor, or the foreground of a symbolic icon */
    fdk_color success, warning, error; /* the symbolic classes' colours */
    bool symbolic;
    int size;
} fdk_icon_loader;

/* Every candidate file in the order of the specification, until visit
 * returns true. */
typedef bool (*icon_visit)(const char *path, void *user);

static const char *const icon_exts[] = { "png", "svg", "xpm" };

/* what the lookups asked of the filesystem since the process began:
 * the stat calls of the cache's checks and the opens of icon files.
 * The regression watches them. */
static unsigned long cache_stats, cache_opens;

static void push(str_list *l, const char *s)
{
    if (l->n < ICON_ROOTS_MAX && strlen(s) < sizeof l->items[0]) {
        strcpy(l->items[l->n++], s);
    }
}

/* $XDG_DATA_HOME, or ~/.local/share */
static void data_home(char *buf, size_t n)
{
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        snprintf(buf, n, "%s", xdg);
        return;
    }
    const char *home = getenv("HOME");
    snprintf(buf, n, "%s/.local/share", home && *home ? home : "");
}

/* the icon roots, in the order of the specification */
static void icon_roots(str_list *roots)
{
    char buf[512];
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(buf, sizeof buf, "%s/.icons", home);
        push(roots, buf);
    }
    data_home(buf, sizeof buf);
    if (*buf) {
        snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "/icons");
        push(roots, buf);
    }
    const char *xdg = getenv("XDG_DATA_DIRS");
    if (!xdg || !*xdg)
        xdg = "/usr/local/share:/usr/share";
    char *copy = strdup(xdg);
    if (copy) {
        const char *tok = copy;
        while (tok) {
            const char *next = strchr(tok, ':');
            size_t len = next ? (size_t)(next - tok) : strlen(tok);
            if (len && len < 400) {
                snprintf(buf, sizeof buf, "%.*s/icons", (int)len, tok);
                push(roots, buf);
            }
            tok = next ? next + 1 : NULL;
        }
        free(copy);
    }
}

/* a name made of letters, digits and a few marks: nothing that could
 * climb out of the icon directories */
static bool plain_name(const char *s)
{
    size_t n = strlen(s);
    if (!n || n >= ICON_NAME_MAX || s[0] == '.')
        return false;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && !strchr("-_.+@", s[i]))
            return false;
    return true;
}

/* a theme directory: plain names separated by slashes ("48x48/apps") */
static bool dir_name(const char *s)
{
    bool any = false;
    while (*s) {
        const char *slash = strchr(s, '/');
        size_t len = slash ? (size_t)(slash - s) : strlen(s);
        if (len >= ICON_NAME_MAX)
            return false;
        char part[ICON_NAME_MAX];
        memcpy(part, s, len);
        part[len] = 0;
        if (!plain_name(part))
            return false;
        any = true;
        s += len;
        if (*s == '/')
            s++;
    }
    return any;
}

/* strip the blanks at both ends; returns the start */
static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s))
        s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = 0;
    return s;
}

static bool key_is(const char *key, const char *want)
{
    while (*key && *want) {
        if (tolower((unsigned char)*key) != tolower((unsigned char)*want))
            return false;
        key++;
        want++;
    }
    return !*key && !*want;
}

/* read a whole file into memory (bounded); the text is NUL-terminated */
static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *buf = malloc(ICON_TEXT_MAX + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, ICON_TEXT_MAX, f);
    fclose(f);
    buf[n] = 0;
    return buf;
}

static bool add_dir(icon_theme *t, const char *name)
{
    if (t->n_dirs == ICON_DIRS_MAX)
        return false;
    if (t->n_dirs % 64 == 0) {
        icon_dir *grown = realloc(t->dirs, ((size_t)t->n_dirs + 64) * sizeof *grown);
        if (!grown)
            return false;
        t->dirs = grown;
    }
    icon_dir *d = &t->dirs[t->n_dirs++];
    memset(d, 0, sizeof *d);
    snprintf(d->name, sizeof d->name, "%s", name);
    return true;
}

static void parse_line(char *line, char *section, icon_theme *t)
{
    char *end = line + strlen(trim(line));
    if (line[0] == '[' && end > line + 1 && end[-1] == ']') {
        *--end = 0;
        snprintf(section, ICON_NAME_MAX, "%s", trim(line + 1));
        return;
    }
    char *eq = strchr(line, '=');
    if (!line[0] || line[0] == '#' || !eq)
        return;
    *eq = 0;
    char *key = trim(line), *value = trim(eq + 1);
    if (key_is(section, "Icon Theme")) {
        bool dirs = key_is(key, "Directories"), inherits = key_is(key, "Inherits");
        if (!dirs && !inherits)
            return;
        /* a comma separated list */
        char *save = NULL;
        for (char *item = strtok_r(value, ",", &save); item; item = strtok_r(NULL, ",", &save)) {
            char *name = trim(item);
            if (!*name)
                continue;
            if (dirs ? !dir_name(name) : !plain_name(name))
                continue;
            if (dirs)
                add_dir(t, name);
            else if (t->n_inherits < ICON_INHERITS_MAX)
                snprintf(t->inherits[t->n_inherits++], ICON_NAME_MAX, "%s", name);
        }
        return;
    }
    /* a directory section */
    icon_dir *d = NULL;
    for (int i = 0; i < t->n_dirs && !d; i++)
        if (!strcmp(t->dirs[i].name, section))
            d = &t->dirs[i];
    if (!d)
        return;
    if (key_is(key, "Size"))
        d->size = atoi(value);
    else if (key_is(key, "MinSize"))
        d->min = atoi(value);
    else if (key_is(key, "MaxSize"))
        d->max = atoi(value);
    else if (key_is(key, "Threshold"))
        d->threshold = atoi(value);
    else if (key_is(key, "Type")) {
        if (key_is(value, "Scalable"))
            d->type = 1;
        else if (key_is(value, "Fixed"))
            d->type = 0;
        else
            d->type = 2;
    }
}

static void parse_theme(char *text, icon_theme *t)
{
    char section[ICON_NAME_MAX] = "";
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
        parse_line(line, section, t);
    for (int i = 0; i < t->n_dirs; i++) {
        icon_dir *d = &t->dirs[i];
        if (d->size <= 0)
            d->size = 48;
        if (d->type == 1) {
            if (d->min <= 0)
                d->min = d->size;
            if (d->max <= 0)
                d->max = d->size;
        } else if (d->threshold < 0) {
            d->threshold = 2;
        }
    }
}

/* how far a directory is from the requested size */
static int distance(const icon_dir *d, int size)
{
    if (d->type == 1)
        return size < d->min ? d->min - size : size > d->max ? size - d->max : 0;
    int far = size > d->size ? size - d->size : d->size - size;
    if (d->type == 2)
        far = far > d->threshold ? far - d->threshold : 0;
    return far;
}

/* a file that exists and has at least a byte (a directory of that name
 * is not an icon) */
static bool readable(const char *path)
{
    cache_opens++;
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    char byte;
    bool ok = fread(&byte, 1, 1, f) == 1;
    fclose(f);
    return ok;
}

/* ------------------------------------------------------------- the cache --
 * Every icon of a list is looked up at its size, so the directories of a
 * theme and of the themes it inherits from are consulted again and
 * again. What the filesystem said is therefore remembered: for every
 * root and theme, whether the theme is installed there and its parsed
 * description; for every directory, the icon names it holds. A lookup
 * checks the modification time of a directory before trusting its
 * listing (one stat) and those of the theme directory and of its
 * index.theme before trusting the description, so an icon installed or
 * removed, or a theme changed, is seen by the next lookup; a root
 * without the theme costs one stat. The cache keeps at most
 * ICON_CACHE_DIRS directories and ICON_CACHE_NAMES names per directory
 * (beyond those a directory is probed file by file, as before), is
 * guarded by a mutex when the build has threads (held for a whole
 * lookup or load), and is released by fdk_shutdown. */
#define ICON_CACHE_DIRS 4096
#define ICON_CACHE_NAMES 4096
#define ICON_CACHE_TOTAL_NAMES 131072
#define ICON_CACHE_THEMES 256
#define ICON_CACHE_TABLE 2048u /* a power of two: open addressing */


typedef struct {
    char *name;
    unsigned char exts; /* bit e: name.<extension e> is in the directory */
} cached_name;

typedef struct {
    char *path;
    cached_name *names;
    int n_names;
    time_t mtime; /* of the directory when it was listed */
    long nsec;
    bool absent;   /* there was no such directory */
    bool overflow; /* too many names to keep: probed file by file */
    bool uncertain; /* listed while the directory was still being
                     * modified within one clock tick: listed again next
                     * time whatever its time says */
} cached_dir;

typedef struct {
    char *root, *name;
    bool described; /* index.theme was read and parsed, and is unchanged */
    icon_theme t;
    time_t mtime; /* of index.theme when it was read */
    long nsec;
    off_t size;
    bool uncertain; /* as for a directory */
} cached_theme;

static cached_dir *dir_table[ICON_CACHE_TABLE];
static cached_dir dir_pool[ICON_CACHE_DIRS];
static int dir_pool_n;
static cached_theme theme_pool[ICON_CACHE_THEMES];
static int theme_pool_n;
static long names_total; /* the names kept over every directory */

/* A directory's modification time has the resolution of the kernel's
 * coarse clock (a few milliseconds): a change made in the same tick as
 * an earlier one keeps the same time. A listing made that close to the
 * directory's last change may therefore miss a change still to come
 * in the tick, and is marked uncertain: the next lookup lists the
 * directory again, whatever its time says, until a listing is made
 * well after the last change. (Windows fills the seconds only: a
 * listing stays uncertain for a second.) */
#define ICON_CACHE_TICK_MS 50

static void times_of(const struct stat *st, time_t *sec, long *nsec)
{
    *sec = st->st_mtime;
#ifdef _WIN32
    *nsec = 0;
#else
    *nsec = st->st_mtim.tv_nsec;
#endif
}

static bool recent(const struct stat *st)
{
    time_t sec;
    long nsec;
    times_of(st, &sec, &nsec);
#ifdef _WIN32
    time_t now = time(NULL);
    return now >= sec && now - sec < 2;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    int64_t age = (int64_t)(ts.tv_sec - sec) * 1000000000 + (ts.tv_nsec - nsec);
    return age >= 0 && age < (int64_t)ICON_CACHE_TICK_MS * 1000000;
#endif
}

static void free_theme(cached_theme *c)
{
    free(c->t.dirs);
    free(c->root);
    free(c->name);
}

#ifdef FDK_HAVE_THREADS
static mtx_t cache_lock;
static fdk_once_flag cache_once = FDK_ONCE_FLAG_INIT;

static void cache_init(void)
{
    mtx_init(&cache_lock, mtx_plain);
}

static void cache_enter(void)
{
    FDK_ONCE(&cache_once, cache_init);
    mtx_lock(&cache_lock);
}

static void cache_leave(void)
{
    mtx_unlock(&cache_lock);
}
#else
static void cache_enter(void)
{
}

static void cache_leave(void)
{
}
#endif

unsigned long fdk__icon_theme_stats(void)
{
    return cache_stats;
}

unsigned long fdk__icon_theme_opens(void)
{
    return cache_opens;
}

/* a directory's listing and its names */
static void free_names(cached_dir *d)
{
    for (int k = 0; k < d->n_names; k++)
        free(d->names[k].name);
    free(d->names);
    names_total -= d->n_names;
    d->names = NULL;
    d->n_names = 0;
}

void fdk__icon_theme_cache_free(void)
{
    cache_enter();
    for (int i = 0; i < dir_pool_n; i++) {
        free(dir_pool[i].path);
        free_names(&dir_pool[i]);
    }
    dir_pool_n = 0;
    names_total = 0;
    memset(dir_table, 0, sizeof dir_table);
    for (int i = 0; i < theme_pool_n; i++) {
        free(theme_pool[i].t.dirs);
        free(theme_pool[i].root);
        free(theme_pool[i].name);
    }
    theme_pool_n = 0;
    cache_leave();
}

static unsigned path_hash(const char *s)
{
    unsigned h = 2166136261u;
    while (*s)
        h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

static int name_cmp(const void *a, const void *b)
{
    return strcmp(((const cached_name *)a)->name, ((const cached_name *)b)->name);
}

static int name_find(const void *key, const void *entry)
{
    return strcmp((const char *)key, ((const cached_name *)entry)->name);
}

/* read the directory into the entry: the plain icon names, sorted, each
 * once with every extension it has */
static bool list_dir(cached_dir *d)
{
    DIR *dir = opendir(d->path);
    if (!dir)
        return false;
    cached_name *names = NULL;
    int n = 0, cap = 0;
    bool too_many = names_total >= ICON_CACHE_TOTAL_NAMES;
    struct dirent *e;
    while (!too_many && (e = readdir(dir))) {
        const char *base = e->d_name;
        if (base[0] == '.')
            continue;
        const char *dot = strrchr(base, '.');
        if (!dot || dot == base)
            continue;
        unsigned char exts = 0;
        for (size_t x = 0; x < sizeof icon_exts / sizeof *icon_exts; x++)
            if (!strcmp(dot + 1, icon_exts[x]))
                exts |= (unsigned char)(1 << x);
        if (!exts)
            continue;
        size_t blen = (size_t)(dot - base);
        char name[ICON_NAME_MAX];
        if (blen >= sizeof name)
            continue;
        memcpy(name, base, blen);
        name[blen] = 0;
        /* lookups only ever ask for plain names */
        if (!plain_name(name))
            continue;
        if (n == ICON_CACHE_NAMES) {
            too_many = true;
            break;
        }
        if (n == cap) {
            int grown = cap ? cap * 2 : 64;
            cached_name *bigger = realloc(names, (size_t)grown * sizeof *bigger);
            if (!bigger) {
                too_many = true;
                break;
            }
            names = bigger;
            cap = grown;
        }
        names[n].name = strdup(name);
        if (!names[n].name) {
            too_many = true;
            break;
        }
        names[n].exts = exts;
        n++;
    }
    closedir(dir);
    if (too_many) {
        for (int i = 0; i < n; i++)
            free(names[i].name);
        free(names);
        return false;
    }
    if (n)
        qsort(names, (size_t)n, sizeof *names, name_cmp);
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (m && !strcmp(names[m - 1].name, names[i].name)) {
            names[m - 1].exts |= names[i].exts;
            free(names[i].name);
        } else {
            names[m++] = names[i];
        }
    }
    d->names = names;
    d->n_names = m;
    names_total += m;
    return true;
}

/* the directory's listing, checked against the directory's state now;
 * NULL when no listing can be relied on (the cache is full, or the
 * directory holds too many names): the caller probes the files */
static cached_dir *dir_listing(const char *path)
{
    struct stat st;
    cache_stats++;
    bool exists = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    cached_dir **slot = &dir_table[path_hash(path) & (ICON_CACHE_TABLE - 1)];
    while (*slot && strcmp((*slot)->path, path)) {
        if (++slot == dir_table + ICON_CACHE_TABLE)
            slot = dir_table;
    }
    cached_dir *d = *slot;
    if (!d) {
        if (dir_pool_n == ICON_CACHE_DIRS)
            return NULL; /* full: the caller probes the directory */
        d = &dir_pool[dir_pool_n++];
        memset(d, 0, sizeof *d);
        d->path = strdup(path);
        if (!d->path) {
            dir_pool_n--;
            return NULL;
        }
        *slot = d;
    }
    time_t sec;
    long nsec;
    times_of(&st, &sec, &nsec);
    bool unchanged = d->absent ? !exists
                               : exists && !d->uncertain && d->mtime == sec && d->nsec == nsec;
    if (unchanged)
        return d->overflow ? NULL : d;
    /* new, changed or back from absence: list it again */
    free_names(d);
    d->absent = !exists;
    d->overflow = false;
    d->uncertain = false;
    if (!exists)
        return d;
    d->mtime = sec;
    d->nsec = nsec;
    if (!list_dir(d)) {
        /* unreadable, or too much to keep: the files are probed until
         * the directory changes */
        d->overflow = true;
        return NULL;
    }
    d->uncertain = recent(&st);
    return d;
}

/* whether a theme is installed under a root: one look for a whole
 * lookup, so a root without it costs one stat, not one per directory */
static bool theme_dir_exists(const char *root, const char *theme_name)
{
    char path[1024];
    int n = snprintf(path, sizeof path, "%s/%s", root, theme_name);
    struct stat st;
    cache_stats++;
    return n >= 0 && (size_t)n < sizeof path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool visit_files(const char *dir, const char *icon, icon_visit visit, void *user)
{
    char path[1024];
    const cached_dir *d = dir_listing(dir);
    if (!d) { /* no listing: the files themselves */
        for (size_t e = 0; e < sizeof icon_exts / sizeof *icon_exts; e++) {
            snprintf(path, sizeof path, "%s/%s.%s", dir, icon, icon_exts[e]);
            if (readable(path) && visit(path, user))
                return true;
        }
        return false;
    }
    if (d->absent || !d->n_names)
        return false;
    const cached_name *n = bsearch(icon, d->names, (size_t)d->n_names, sizeof *d->names,
                                   name_find);
    if (!n)
        return false;
    /* the file is still opened: an empty one is not an icon, and a
     * directory of that name is not either */
    for (size_t e = 0; e < sizeof icon_exts / sizeof *icon_exts; e++) {
        if (!(n->exts & (1u << e)))
            continue;
        snprintf(path, sizeof path, "%s/%s.%s", dir, icon, icon_exts[e]);
        if (readable(path) && visit(path, user))
            return true;
    }
    return false;
}

/* the theme under one root: its description while index.theme keeps its
 * modification time. NULL when the theme is not installed there or its
 * description cannot be kept (the cache is full, or out of memory). */
static const cached_theme *theme_at(const char *root, const char *theme_name)
{
    char path[1024];
    int n = snprintf(path, sizeof path, "%s/%s/index.theme", root, theme_name);
    if (n < 0 || (size_t)n >= sizeof path)
        return NULL;
    struct stat st;
    cache_stats++;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return NULL;
    cached_theme *c = NULL;
    for (int i = 0; i < theme_pool_n && !c; i++)
        if (!strcmp(theme_pool[i].root, root) && !strcmp(theme_pool[i].name, theme_name))
            c = &theme_pool[i];
    if (!c) {
        if (theme_pool_n == ICON_CACHE_THEMES)
            return NULL;
        c = &theme_pool[theme_pool_n++];
        memset(c, 0, sizeof *c);
        c->root = strdup(root);
        c->name = strdup(theme_name);
        if (!c->root || !c->name) {
            free_theme(c);
            theme_pool_n--;
            return NULL;
        }
    }
    time_t sec;
    long nsec;
    times_of(&st, &sec, &nsec);
    if (c->described && !c->uncertain && c->mtime == sec && c->nsec == nsec &&
        c->size == st.st_size)
        return c;
    /* new, changed, or read too close to a change: read it again */
    free(c->t.dirs);
    memset(&c->t, 0, sizeof c->t);
    c->described = false;
    char *text = slurp(path);
    if (!text)
        return NULL;
    parse_theme(text, &c->t);
    free(text);
    c->mtime = sec;
    c->nsec = nsec;
    c->size = st.st_size;
    c->described = true;
    c->uncertain = recent(&st);
    return c;
}

static bool visit_theme(const str_list *roots, const char *theme_name, const char *icon, int size, int depth,
                        icon_visit visit, void *user)
{
    if (depth > ICON_CHAIN_MAX)
        return false;
    /* the theme's description, from the first root that has it */
    const icon_theme *t = NULL;
    for (int r = 0; r < roots->n && !t; r++) {
        const cached_theme *c = theme_at(roots->items[r], theme_name);
        if (c && c->described)
            t = &c->t;
    }
    if (!t)
        /* a theme that is not installed: hicolor is still the fallback */
        return strcmp(theme_name, "hicolor") && visit_theme(roots, "hicolor", icon, size, depth + 1, visit, user);
    /* the directories by distance from the requested size; insertion
     * sort keeps the Directories order among equal distances */
    int *order = malloc((size_t)t->n_dirs * sizeof *order);
    bool found = false;
    if (order) {
        for (int i = 0; i < t->n_dirs; i++) {
            int j = i;
            while (j > 0 && distance(&t->dirs[order[j - 1]], size) > distance(&t->dirs[i], size)) {
                order[j] = order[j - 1];
                j--;
            }
            order[j] = i;
        }
        char path[1024];
        bool present[ICON_ROOTS_MAX];
        for (int r = 0; r < roots->n; r++)
            present[r] = theme_dir_exists(roots->items[r], theme_name);
        for (int i = 0; i < t->n_dirs && !found; i++) {
            for (int r = 0; r < roots->n && !found; r++) {
                if (!present[r])
                    continue;
                snprintf(path, sizeof path, "%s/%s/%s", roots->items[r], theme_name, t->dirs[order[i]].name);
                found = visit_files(path, icon, visit, user);
            }
        }
        free(order);
    }
    if (found)
        return true;
    for (int i = 0; i < t->n_inherits && !found; i++) {
        if (plain_name(t->inherits[i]))
            found = visit_theme(roots, t->inherits[i], icon, size, depth + 1, visit, user);
    }
    if (!found && strcmp(theme_name, "hicolor"))
        found = visit_theme(roots, "hicolor", icon, size, depth + 1, visit, user);
    return found;
}

/* the unthemed icons: ~/.icons, the pixmaps directories next to the
 * system icon directories, and /usr/share/pixmaps */
static bool visit_unthemed(const str_list *roots, const char *icon, icon_visit visit, void *user)
{
    char dir[512];
    const char *home = getenv("HOME");
    size_t home_len = home ? strlen(home) : 0;
    bool found = false;
    if (home_len) {
        snprintf(dir, sizeof dir, "%s/.icons", home);
        found = visit_files(dir, icon, visit, user);
    }
    for (int r = 0; r < roots->n && !found; r++) {
        size_t len = strlen(roots->items[r]);
        /* "<data>/icons" of a system directory -> "<data>/pixmaps"; the
         * user's own directories are not searched this way */
        if (len < 7 || strcmp(roots->items[r] + len - 6, "/icons")
            || (home_len && !strncmp(roots->items[r], home, home_len)))
            continue;
        snprintf(dir, sizeof dir, "%.*s/pixmaps", (int)(len - 6), roots->items[r]);
        found = visit_files(dir, icon, visit, user);
    }
    if (!found)
        found = visit_files("/usr/share/pixmaps", icon, visit, user);
    return found;
}

static bool take_first(const char *path, void *user)
{
    char **out = user;
    *out = strdup(path);
    return true;
}

static bool bad_request(const char *theme, const char *icon, int size)
{
    if (!icon || !plain_name(icon) || size <= 0 || size > 4096) {
        fdk__set_error("icon theme: bad icon name or size");
        return true;
    }
    if (theme && *theme && !plain_name(theme)) {
        fdk__set_error("icon theme: bad theme name");
        return true;
    }
    return false;
}

char *fdk_icon_theme_lookup(const char *theme, const char *icon, int size)
{
    if (bad_request(theme, icon, size))
        return NULL;
    if (!theme || !*theme)
        theme = "hicolor";
    str_list roots;
    roots.n = 0;
    icon_roots(&roots);
    char *found = NULL;
    cache_enter();
    if (!visit_theme(&roots, theme, icon, size, 0, take_first, &found))
        visit_unthemed(&roots, icon, take_first, &found);
    cache_leave();
    if (!found)
        fdk__set_error("icon theme: no icon named %s for %d pixels", icon, size);
    return found;
}

/* decode one candidate: a .svg is rendered at the requested size with
 * current_color for currentColor; anything else goes through
 * fdk_image_load (.xpm files, which FDK does not decode, fail and the
 * next candidate is tried) */
static bool load_one(const char *path, void *user)
{
    fdk_icon_loader *load = user;
    fdk_image img;
    memset(&img, 0, sizeof img);
    size_t len = strlen(path);
    if (len > 4 && !strcmp(path + len - 4, ".svg")) {
        if (load->size > 2048)
            return false;
        char *text = slurp(path);
        if (!text)
            return false;
        fdk_canvas *cv = fdk_canvas_create(load->size, load->size);
        bool ok = cv && (load->symbolic
                             ? fdk_canvas_draw_svg_symbolic(cv, 0, 0, load->size, text, load->color,
                                                            load->success, load->warning, load->error)
                             : fdk_canvas_draw_svg(cv, 0, 0, load->size, text, load->color));
        free(text);
        if (ok) {
            size_t bytes = (size_t)load->size * (size_t)load->size * sizeof(uint32_t);
            img.pixels = malloc(bytes);
            if (img.pixels) {
                memcpy(img.pixels, fdk_canvas_pixels(cv), bytes);
                img.w = img.h = load->size;
            }
        }
        fdk_canvas_destroy(cv);
        if (!img.pixels)
            return false;
    } else if (fdk_image_load(path, &img) != 0) {
        return false;
    }
    *load->out = img;
    return true;
}

/* load `icon` (and, for a symbolic icon, its -symbolic variant) */
static int load_icon(const char *theme, const char *icon, const fdk_icon_loader *load)
{
    if (!load->out) {
        fdk__set_error("icon theme: no image to load into");
        return -1;
    }
    if (bad_request(theme, icon, load->size))
        return -1;
    if (!theme || !*theme)
        theme = "hicolor";
    str_list roots;
    roots.n = 0;
    icon_roots(&roots);
    fdk_icon_loader ask = *load;
    cache_enter();
    bool found = visit_theme(&roots, theme, icon, ask.size, 0, load_one, &ask)
                 || visit_unthemed(&roots, icon, load_one, &ask);
    if (!found && ask.symbolic) {
        /* the name with the -symbolic suffix, as the symbolic icons are
         * installed */
        char alt[ICON_NAME_MAX + 9];
        snprintf(alt, sizeof alt, "%s-symbolic", icon);
        found = visit_theme(&roots, theme, alt, ask.size, 0, load_one, &ask)
                || visit_unthemed(&roots, alt, load_one, &ask);
    }
    cache_leave();
    if (!found) {
        fdk__set_error("icon theme: no icon named %s for %d pixels can be loaded", icon, ask.size);
        return -1;
    }
    return 0;
}

int fdk_icon_theme_load(const char *theme, const char *icon, int size, fdk_color current_color,
                        fdk_image *out)
{
    fdk_icon_loader load = { out, current_color, 0, 0, 0, false, size };
    return load_icon(theme, icon, &load);
}

int fdk_icon_theme_load_symbolic(const char *theme, const char *icon, int size, fdk_color fg,
                                 fdk_color success, fdk_color warning, fdk_color error,
                                 fdk_image *out)
{
    fdk_icon_loader load = { out, fg, success, warning, error, true, size };
    return load_icon(theme, icon, &load);
}

char *fdk_icon_lookup(const char *icon, int size)
{
    const char *theme = getenv("FDK_ICON_THEME");
    return fdk_icon_theme_lookup(theme && *theme ? theme : "hicolor", icon, size);
}

int fdk_icon_load(const char *icon, int size, fdk_color current_color, fdk_image *out)
{
    const char *theme = getenv("FDK_ICON_THEME");
    return fdk_icon_theme_load(theme && *theme ? theme : "hicolor", icon, size, current_color, out);
}

int fdk_icon_load_symbolic(const char *icon, int size, fdk_color fg, fdk_color success,
                           fdk_color warning, fdk_color error, fdk_image *out)
{
    const char *theme = getenv("FDK_ICON_THEME");
    return fdk_icon_theme_load_symbolic(theme && *theme ? theme : "hicolor", icon, size, fg,
                                        success, warning, error, out);
}
