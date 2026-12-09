/* settings.c — Phase 7: the tiny key-value store for app settings, in
 * the exact shape fdk.h declares: an opaque per-app store at
 * $XDG_CONFIG_HOME/<app_id>/settings.conf ("key = value" lines, '#'
 * comments), kept in memory and written on save/close. Values are
 * owned copies; set(key, NULL or "") removes. */

#include "fdk/fdk.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

struct fdk_settings {
    fdk_map *store;   /* key -> owned char* */
    fdk_vec owned;    /* every heap string ever handed out */
    char path[1024];
};

static char *own(fdk_settings *s, const char *v)
{
    char *p = strdup(v ? v : "");
    if (!p)
        return NULL;
    if (fdk_vec_push(&s->owned, &p) != 0) {
        free(p);
        return NULL;
    }
    return p;
}

fdk_settings *fdk_settings_open(const char *app_id)
{
    fdk_settings *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->store = fdk_map_create();
    if (!s->store) {
        free(s);
        return NULL;
    }
    fdk_vec_init(&s->owned, sizeof(char *));

    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
#if defined(_WIN32)
    /* real Windows has no HOME/XDG: %APPDATA% is the per-user config
     * root (Wine may provide HOME, but its Unix path is the fallback) */
    const char *appdata = getenv("APPDATA");
    if (xdg && *xdg)
        snprintf(s->path, sizeof(s->path), "%s/%s/settings.conf", xdg,
                 app_id);
    else if (appdata && *appdata)
        snprintf(s->path, sizeof(s->path), "%s/%s/settings.conf", appdata,
                 app_id);
    else if (home && *home)
        snprintf(s->path, sizeof(s->path), "%s/.config/%s/settings.conf",
                 home, app_id);
    else
        s->path[0] = '\0'; /* nowhere on disk: memory-only store */
#else
    if (xdg && *xdg)
        snprintf(s->path, sizeof(s->path), "%s/%s/settings.conf", xdg,
                 app_id);
    else if (home && *home)
        snprintf(s->path, sizeof(s->path), "%s/.config/%s/settings.conf",
                 home, app_id);
    else
        s->path[0] = '\0'; /* nowhere on disk: memory-only store */
#endif

    FILE *f = fopen(s->path, "r");
    if (!f)
        return s; /* a missing file is a fresh store, not an error */
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '#' || *p == '\n' || *p == '\0')
            continue;
        char *eq = strchr(p, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *key = p;
        char *val = eq + 1;
        while (*key == ' ' || *key == '\t')
            key++;
        for (char *e = key + strlen(key); e > key; e--)
            if (e[-1] == ' ' || e[-1] == '\t')
                e[-1] = '\0';
            else
                break;
        while (*val == ' ' || *val == '\t')
            val++;
        for (char *e = val + strlen(val); e > val; e--)
            if (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' ||
                e[-1] == '\t')
                e[-1] = '\0';
            else
                break;
        if (*key) {
            char *owned_val = own(s, val);
            if (owned_val)
                fdk_map_set(s->store, key, owned_val);
        }
    }
    fclose(f);
    return s;
}

void fdk_settings_close(fdk_settings *s)
{
    if (!s)
        return;
    fdk_settings_save(s); /* the declared contract: close() writes */
    for (size_t i = 0; i < s->owned.len; i++) {
        char *p;
        memcpy(&p, fdk_vec_at(&s->owned, i), sizeof(p));
        free(p);
    }
    fdk_vec_free(&s->owned);
    fdk_map_destroy(s->store);
    free(s);
}

const char *fdk_settings_get(fdk_settings *s, const char *key,
                             const char *def)
{
    const char *v = s ? fdk_map_get(s->store, key) : NULL;
    return v ? v : def;
}

int fdk_settings_get_int(fdk_settings *s, const char *key, int def)
{
    const char *v = fdk_settings_get(s, key, NULL);
    if (!v || !*v)
        return def;
    char *end = NULL;
    long r = strtol(v, &end, 10);
    return end && *end == '\0' ? (int)r : def;
}

double fdk_settings_get_double(fdk_settings *s, const char *key, double def)
{
    const char *v = fdk_settings_get(s, key, NULL);
    if (!v || !*v)
        return def;
    char *end = NULL;
    double r = strtod(v, &end);
    return end && *end == '\0' ? r : def;
}

bool fdk_settings_get_bool(fdk_settings *s, const char *key, bool def)
{
    const char *v = fdk_settings_get(s, key, NULL);
    if (!v)
        return def;
    return strcmp(v, "1") == 0 || strcmp(v, "true") == 0 ||
           strcmp(v, "yes") == 0;
}

int fdk_settings_set(fdk_settings *s, const char *key, const char *value)
{
    if (!s || !key || !*key)
        return -1;
    if (!value || !*value) { /* NULL or "" removes the key */
        fdk_map_remove(s->store, key);
        return 0;
    }
    char *p = own(s, value);
    if (!p)
        return -1;
    return fdk_map_set(s->store, key, p);
}

int fdk_settings_set_int(fdk_settings *s, const char *key, int value)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%d", value);
    return fdk_settings_set(s, key, buf);
}

int fdk_settings_set_double(fdk_settings *s, const char *key, double value)
{
    char buf[40];
    snprintf(buf, sizeof(buf), "%.6g", value);
    return fdk_settings_set(s, key, buf);
}

int fdk_settings_set_bool(fdk_settings *s, const char *key, bool value)
{
    return fdk_settings_set(s, key, value ? "1" : "0");
}

typedef struct {
    FILE *f;
    bool ok;
} save_ctx;

static bool save_visit(const char *key, void *value, void *user)
{
    save_ctx *c = user;
    const char *v = value ? (const char *)value : "";
    if (fprintf(c->f, "%s = %s\n", key, v) < 0)
        c->ok = false;
    return true; /* keep going */
}

/* mkdir -p: create every missing component of path (both separators).
 * Running `mkdir -p` through system() does not work on Windows (cmd.exe
 * has no -p and no quoting), which silently lost every settings save. */
static int ensure_dir(const char *path)
{
    char buf[1024];
    size_t n = strlen(path);
    if (n >= sizeof(buf))
        return -1;
    memcpy(buf, path, n + 1);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/' && *p != '\\')
            continue;
        if (p == buf + 2 && buf[1] == ':')
            continue; /* C:\: create the components, not "C:" */
        char sep = *p;
        *p = '\0';
#if defined(_WIN32)
        if (_mkdir(buf) != 0 && errno != EEXIST) {
            *p = sep;
            return -1;
        }
#else
        if (mkdir(buf, 0777) != 0 && errno != EEXIST) {
            *p = sep;
            return -1;
        }
#endif
        *p = sep;
    }
    if (!buf[0])
        return 0;
#if defined(_WIN32)
    return (_mkdir(buf) == 0 || errno == EEXIST) ? 0 : -1;
#else
    return (mkdir(buf, 0777) == 0 || errno == EEXIST) ? 0 : -1;
#endif
}

int fdk_settings_save(fdk_settings *s)
{
    if (!s || !s->path[0])
        return -1;
    /* the directory: one level (the app_id) below the config root */
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", s->path);
    char *slash = strrchr(dir, '/');
    if (!slash)
        slash = strrchr(dir, '\\');
    if (slash)
        *slash = '\0';
    if (ensure_dir(dir) != 0)
        return -1;

    /* atomic: write the .tmp, rename over the target */
    char tmp_path[1080];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", s->path);
    FILE *f = fopen(tmp_path, "w");
    if (!f)
        return -1;
    fprintf(f, "# FDK settings (hand-editable: key = value)\n");
    save_ctx ctx = { f, true };
    fdk_map_foreach(s->store, save_visit, &ctx);
    if (fclose(f) != 0)
        ctx.ok = false;
#if defined(_WIN32)
    /* the C runtime rename refuses to replace an existing file */
    if (ctx.ok)
        remove(s->path);
#endif
    if (ctx.ok && rename(tmp_path, s->path) != 0)
        ctx.ok = false;
    return ctx.ok ? 0 : -1;
}
