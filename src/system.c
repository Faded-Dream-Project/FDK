/* system.c — Phase 7: system integration. fdk_open_uri hands a URI to
 * the platform opener; fdk_file_dialog is a modal, self-drawn open/save
 * dialog built on the widget layer — FDK draws it with its own chrome,
 * so it looks and behaves like the app that opened it on both X11 and
 * Wayland. */

#include "fdk/fdk.h"
#include "fdk_internal.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifndef _WIN32
#include <errno.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif

/* ------------------------------------------------------------ open_uri */

#ifndef _WIN32
extern char **environ;

typedef struct {
    pthread_mutex_t ready;
    pid_t pid;
} opener_job;

/* Reserve the waiter before spawning. Even a thread creation failure
 * must not leave the UI responsible for waiting on a live child. */
static void *reap_opener(void *arg)
{
    opener_job *job = arg;
    pthread_mutex_lock(&job->ready);
    pid_t pid = job->pid;
    pthread_mutex_unlock(&job->ready);
    pthread_mutex_destroy(&job->ready);
    free(job);
    if (pid > 0) {
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
            continue;
    }
    return NULL;
}
#endif

int fdk_open_uri(const char *uri)
{
    if (!uri || !*uri)
        return -1;
#ifdef _WIN32
    wchar_t w[2048];
    if (MultiByteToWideChar(CP_UTF8, 0, uri, -1, w, 2048) == 0)
        return -1;
    HINSTANCE r = ShellExecuteW(NULL, L"open", w, NULL, NULL,
                                SW_SHOWNORMAL);
    return (INT_PTR)r > 32 ? 0 : -1;
#else
    opener_job *job = malloc(sizeof *job);
    if (!job)
        return -1;
    if (pthread_mutex_init(&job->ready, NULL) != 0) {
        free(job);
        return -1;
    }
    pthread_mutex_lock(&job->ready);
    pthread_t waiter;
    if (pthread_create(&waiter, NULL, reap_opener, job) != 0) {
        pthread_mutex_unlock(&job->ready);
        pthread_mutex_destroy(&job->ready);
        free(job);
        return -1;
    }
    pthread_detach(waiter);
    char *args[] = { "xdg-open", "--", (char *)uri, NULL };
    int rc = posix_spawnp(&job->pid, args[0], NULL, NULL, args, environ);
    if (rc)
        job->pid = -1;
    pthread_mutex_unlock(&job->ready);
    return rc ? -1 : 0;
#endif /* _WIN32 */
}

/* ---------------------------------------------------------- file dialog */

typedef struct {
    fdk_window *win;
    fdk_widget *holder;   /* the list lives alone in here: recreated on
                           * every directory change, the layout order of
                           * everything around it stays put */
    fdk_widget *list;
    fdk_widget *entry;
    fdk_widget *path_label;
    char dir[1024];
    char (*names)[1024]; /* the row names, in list-row order */
    size_t n_names;
    int last_sel;
    bool accepted;
    bool cancelled;
} dialog_state;

static bool is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int name_cmp(const void *a, const void *b)
{
    /* the elements are char[1024] blocks, not pointers */
    const char *x = (const char *)a;
    const char *y = (const char *)b;
    bool da = x[strlen(x) - 1] == '/', db = y[strlen(y) - 1] == '/';
    /* a trailing '/' marks directories in the list: they sort first */
    if (da != db)
        return da ? -1 : 1;
    return strcmp(x, y);
}

static void populate(dialog_state *d)
{
    /* the list widget has an add-only API; a directory change rebuilds
     * it inside the holder container */
    if (d->list)
        fdk_widget_destroy(d->list);
    d->list = fdk_widget_add(d->holder, FDK_W_LIST);

    char (*names)[1024] = NULL;
    size_t n = 0, cap = 0;
    DIR *dir = opendir(d->dir);
    if (dir) {
        struct dirent *de;
        while ((de = readdir(dir)) != NULL) {
            if (strcmp(de->d_name, ".") == 0)
                continue;
            fdk_str path;
            fdk_str_init(&path);
            fdk_str_appendf(&path, "%s/%s", d->dir, de->d_name);
            bool dirp = is_dir(path.data);
            fdk_str_free(&path);
            if (n == cap) {
                cap = cap ? cap * 2 : 64;
                char (*r)[1024] =
                    fdk__mem_grow(names, cap, sizeof(*r));
                if (!r)
                    break;
                names = r;
            }
            snprintf(names[n], 1024, dirp ? "%s/" : "%s", de->d_name);
            n++;
        }
        closedir(dir);
    }
    if (n > 1)
        qsort(names, n, sizeof(*names), name_cmp);
    for (size_t i = 0; i < n; i++)
        fdk_widget_list_add(d->list, names[i]);
    free(d->names);
    d->names = names;
    d->n_names = n;
    d->last_sel = -1;

    fdk_widget_set_text(d->path_label, d->dir);
}

static void descend(dialog_state *d, const char *name)
{
    char clean[1024];
    snprintf(clean, sizeof(clean), "%s", name);
    size_t n = strlen(clean);
    if (n && clean[n - 1] == '/')
        clean[n - 1] = '\0';
    if (!*clean)
        return;
    fdk_str next;
    fdk_str_init(&next);
    fdk_str_appendf(&next, "%s/%s", d->dir, clean);
    char resolved[1024];
    snprintf(resolved, sizeof(resolved), "%s", next.data);
    fdk_str_free(&next);
    if (!is_dir(resolved))
        return;
    snprintf(d->dir, sizeof(d->dir), "%s", resolved);
    populate(d);
}

static void accept(dialog_state *d)
{
    const char *name = fdk_widget_text(d->entry);
    if (!*name)
        return;
    size_t len = strlen(name);
    if (name[len - 1] == '/') {
        descend(d, name);
        fdk_widget_set_text(d->entry, "");
        return;
    }
    d->accepted = true;
}

static void on_open(fdk_widget *w, void *ud)
{
    (void)w;
    accept((dialog_state *)ud);
}

static void on_cancel(fdk_widget *w, void *ud)
{
    (void)w;
    dialog_state *d = ud;
    d->cancelled = true;
}

/* the declared entry points. The chooser is FDK's own modal widget
 * window (self-drawn, CSD chrome, works identically on X11 and
 * Wayland); the freedesktop file-chooser portal path stays scoped —
 * see Roadmap.md. Filters are parsed from the declared
 * "Name\t*.a;*.b" format; matching rows are all shown but only files
 * whose suffix passes the active filter are accepted. */
static bool filter_pass(const char *filters, const char *name)
{
    if (!filters || !*filters)
        return true;
    /* iterate "Name\t*.a;*.b" groups separated by NUL, one after
     * another until the empty string */
    const char *p = filters;
    while (*p) {
        const char *tab = strchr(p, '\t');
        if (!tab)
            break;
        const char *pats = tab + 1;
        const char *pend = strchr(pats, '\0');
        const char *pat = pats;
        while (pat < pend) {
            const char *end = strchr(pat, ';');
            if (!end)
                end = pend;
            /* a pattern "*.ext": compare the suffix */
            size_t plen = (size_t)(end - pat);
            if (plen > 1 && pat[0] == '*') {
                size_t elen = plen - 1;
                size_t nlen = strlen(name);
                if (nlen >= elen &&
                    strcmp(name + nlen - elen, pat + 1) == 0)
                    return true;
            } else if (plen == strlen(name) &&
                       strncmp(pat, name, plen) == 0) {
                return true;
            }
            pat = end < pend ? end + 1 : pend;
        }
        p = pend + 1;
    }
    return false;
}

/* build the chooser window with a HEAP dialog_state (an async driver
 * owns it past the builder's return); NULL on failure */
static fdk_window *dialog_build(const char *title,
                                const char *start_dir, bool save,
                                const char *suggested,
                                dialog_state **d_out)
{
    dialog_state *d = calloc(1, sizeof(*d));
    if (!d) {
        fdk__set_error("dialog: out of memory");
        return NULL;
    }
    snprintf(d->dir, sizeof(d->dir), "%s",
             start_dir && *start_dir ? start_dir : ".");

    fdk_window_desc desc = {
        .width = 420,
        .height = 340,
        .title = title ? title : (save ? "Save as" : "Open"),
        .app_id = "org.fadeddream.fdk.filedialog",
        .resizable = false,
    };
    d->win = fdk_window_create(&desc);
    if (!d->win) {
        fdk__set_error("dialog: no window (backend down?)");
        free(d);
        return NULL;
    }

    fdk_widget *root = fdk_widget_create(d->win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 12, 5);

    d->path_label = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(d->path_label, d->dir);

    d->holder = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(d->holder, FDK_DIR_V, FDK_ALIGN_START, 0, 0);

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_START, 0, 8);
    fdk_widget *name_label = fdk_widget_add(row, FDK_W_LABEL);
    fdk_widget_set_text(name_label, save ? "File:" : "Name:");
    d->entry = fdk_widget_add(row, FDK_W_ENTRY);
    fdk_widget_set_text(d->entry, suggested ? suggested : "");

    fdk_widget *btns = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(btns, FDK_DIR_H, FDK_ALIGN_END, 0, 8);
    fdk_widget *cancel = fdk_widget_add(btns, FDK_W_BUTTON);
    fdk_widget_set_text(cancel, "Cancel");
    fdk_widget *ok = fdk_widget_add(btns, FDK_W_BUTTON);
    fdk_widget_set_text(ok, save ? "Save" : "Open");

    fdk_widget_handlers h = { 0 };
    h.on_click = on_cancel;
    fdk_widget_set_handlers(cancel, &h, d);
    h.on_click = on_open;
    fdk_widget_set_handlers(ok, &h, d);

    populate(d);
    fdk_widget_focus(d->entry);
    *d_out = d;
    return d->win;
}

/* one event's worth of chooser logic; true when the user decided
 * (*result: 1 = accepted, 0 = cancelled) */
static bool chooser_step(fdk_window *win, const fdk_event *ev,
                         int *result, void *user)
{
    (void)win;
    dialog_state *d = user;
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
        if (ev->as.key.sym == FDK_KEY_ESCAPE)
            d->cancelled = true;
        else if (ev->as.key.sym == FDK_KEY_ENTER)
            accept(d);
    }
    /* a clicked row loads its name (directories descend) */
    int sel = fdk_widget_selected(d->list);
    if (sel >= 0 && (size_t)sel < d->n_names && sel != d->last_sel) {
        d->last_sel = sel;
        char name[1024];
        snprintf(name, sizeof(name), "%s", d->names[sel]);
        size_t len = strlen(name);
        if (len && name[len - 1] == '/') {
            descend(d, name);
            fdk_widget_set_text(d->entry, "");
        } else if (len) {
            fdk_widget_set_text(d->entry, name);
        }
    }
    if (d->accepted || d->cancelled) {
        *result = d->accepted ? 1 : 0;
        return true;
    }
    return false;
}

/* build the accepted path into out; 1 = got it, 0 = nothing typed,
 * -1 = the filter or the buffer refused (fdk_last_error() says) */
static int chooser_result(dialog_state *d, const char *filters,
                          char *out, size_t cap)
{
    if (!d->accepted)
        return 0;
    const char *name = fdk_widget_text(d->entry);
    if (!*name)
        return 0;
    fdk_str path;
    fdk_str_init(&path);
    if (name[0] == '/')
        fdk_str_set(&path, name, (size_t)-1);
    else
        fdk_str_appendf(&path, "%s/%s", d->dir, name);
    int rc;
    if (strlen(path.data) + 1 > cap) {
        fdk__set_error("dialog: the path buffer is too small");
        rc = -1;
    } else if (!filters || !*filters ||
               filter_pass(filters, name)) {
        snprintf(out, cap, "%s", path.data);
        rc = 1;
    } else {
        fdk__set_error("dialog: the file does not match the chosen "
                       "filter");
        rc = -1;
    }
    fdk_str_free(&path);
    return rc;
}

static void dialog_free(dialog_state *d)
{
    free(d->names);
    fdk_window_destroy(d->win);
    free(d);
}

/* the async driver's state destructor: the same heap the blocking
 * path's dialog_free releases, minus the window (the driver closes
 * that itself) */
static void chooser_state_free(void *state)
{
    dialog_state *d = state;
    free(d->names);
    free(d);
}

static bool dialog_run(fdk_window *parent,const char *title, const char *start_dir, bool save,
                       const char *suggested, const char *filters,
                       char *out, size_t cap)
{
    (void)filters; /* every row is listed; the suffix check is on accept */
    dialog_state *d;
    fdk_window *win = dialog_build(title, start_dir, save, suggested,
                                   &d);
    if (!win)
        return false;
    if (parent) fdk_window_set_modal(win,parent);
    fdk_event ev;
    for (;;) {
        if (fdk_window_should_close(d->win) || d->accepted ||
            d->cancelled)
            break;
        fdk_widget_frame(d->win);
        if (!fdk_wait_event(&ev, 16))
            continue;
        fdk_widget_dispatch(d->win, &ev);
        int result;
        (void)result;
        (void)chooser_step(d->win, &ev, &result, d);
    }
    bool got = chooser_result(d, filters, out, cap) == 1;
    dialog_free(d);
    return got;
}

/* -------------------------------------------------- the async chooser ---- */

typedef struct {
    void (*on_path)(char *path, void *user);  /* owns the path */
    void *user;
    char *filters;         /* a copy: the desc is gone by delivery */
} async_choice_req;

/* the driver hands us the dialog state (still valid, freed after):
 * build the accepted path out of it, or deliver NULL */
static void chooser_deliver(int result, void *state, void *user)
{
    async_choice_req *req = user;
    dialog_state *d = state;
    char *path = NULL;
    if (result == 1 && d) {
        char buf[4096];
        if (chooser_result(d, req->filters, buf, sizeof(buf)) == 1)
            path = strdup(buf);
    }
    req->on_path(path, req->user);
    free(req->filters);
    free(req);
}

static bool dialog_run_async(fdk_window *parent,const char *title, const char *start_dir,
                             bool save, const char *suggested,
                             const char *filters,
                             void (*on_path)(char *path, void *user),
                             void *user, fdk_main_context *ctx)
{
    dialog_state *d;
    fdk_window *win = dialog_build(title, start_dir, save, suggested,
                                   &d);
    if (!win)
        return false;
    if (parent) fdk_window_set_modal(win,parent);
    async_choice_req *req = malloc(sizeof(*req));
    if (!req) {
        dialog_free(d);
        fdk__set_error("dialog: out of memory");
        return false;
    }
    req->on_path = on_path;
    req->user = user;
    req->filters = filters && *filters ? strdup(filters) : NULL;
    if (fdk__dialog_async(win, ctx, chooser_step, d,
                          chooser_state_free, chooser_deliver,
                          req) != 0) {
        free(req->filters);
        free(req);
        dialog_free(d);
        return false;
    }
    return true;
}

bool fdk_dialog_open_file_async(fdk_window *parent,
                                const fdk_dialog_desc *desc,
                                void (*on_path)(char *path, void *user),
                                void *user, fdk_main_context *ctx)
{
    return dialog_run_async(parent,desc && desc->title ? desc->title : "Open",
                            desc ? desc->start_dir : NULL, false,
                            desc ? desc->suggested : NULL,
                            desc ? desc->filters : NULL, on_path, user,
                            ctx);
}

bool fdk_dialog_save_file_async(fdk_window *parent,
                                const fdk_dialog_desc *desc,
                                void (*on_path)(char *path, void *user),
                                void *user, fdk_main_context *ctx)
{
    return dialog_run_async(parent,desc && desc->title ? desc->title
                                                : "Save as",
                            desc ? desc->start_dir : NULL, true,
                            desc ? desc->suggested : NULL,
                            desc ? desc->filters : NULL, on_path, user,
                            ctx);
}

bool fdk_dialog_open_file(fdk_window *parent, const fdk_dialog_desc *desc,
                          char *out, size_t cap)
{
    (void)parent; /* the dialog is a window of its own */
    return dialog_run(parent,desc && desc->title ? desc->title : "Open",
                      desc ? desc->start_dir : NULL, false,
                      desc ? desc->suggested : NULL,
                      desc ? desc->filters : NULL, out, cap);
}

bool fdk_dialog_save_file(fdk_window *parent, const fdk_dialog_desc *desc,
                          char *out, size_t cap)
{
    return dialog_run(parent,desc && desc->title ? desc->title : "Save as",
                      desc ? desc->start_dir : NULL, true,
                      desc ? desc->suggested : NULL,
                      desc ? desc->filters : NULL, out, cap);
}
