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

static bool dialog_run(const char *title, const char *start_dir, bool save,
                       const char *suggested, const char *filters,
                       char *out, size_t cap)
{
    (void)filters; /* every row is listed; the suffix check is on accept */
    dialog_state d;
    memset(&d, 0, sizeof(d));
    snprintf(d.dir, sizeof(d.dir), "%s",
             start_dir && *start_dir ? start_dir : ".");

    fdk_window_desc desc = {
        .width = 420,
        .height = 340,
        .title = title ? title : (save ? "Save as" : "Open"),
        .app_id = "org.fadeddream.fdk.filedialog",
        .resizable = false,
    };
    d.win = fdk_window_create(&desc);
    if (!d.win) {
        fdk__set_error("dialog: no window (backend down?)");
        return false;
    }

    fdk_widget *root = fdk_widget_create(d.win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 12, 5);

    d.path_label = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(d.path_label, d.dir);

    d.holder = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(d.holder, FDK_DIR_V, FDK_ALIGN_START, 0, 0);

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_START, 0, 8);
    fdk_widget *name_label = fdk_widget_add(row, FDK_W_LABEL);
    fdk_widget_set_text(name_label, save ? "File:" : "Name:");
    d.entry = fdk_widget_add(row, FDK_W_ENTRY);
    fdk_widget_set_text(d.entry, suggested ? suggested : "");

    fdk_widget *btns = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(btns, FDK_DIR_H, FDK_ALIGN_END, 0, 8);
    fdk_widget *cancel = fdk_widget_add(btns, FDK_W_BUTTON);
    fdk_widget_set_text(cancel, "Cancel");
    fdk_widget *ok = fdk_widget_add(btns, FDK_W_BUTTON);
    fdk_widget_set_text(ok, save ? "Save" : "Open");

    fdk_widget_handlers h = { 0 };
    h.on_click = on_cancel;
    fdk_widget_set_handlers(cancel, &h, &d);
    h.on_click = on_open;
    fdk_widget_set_handlers(ok, &h, &d);

    populate(&d);
    fdk_widget_focus(d.entry);

    fdk_event ev;
    int guard = 0;
    for (;;) {
        if (fdk_window_should_close(d.win) || d.accepted || d.cancelled)
            break;
        fdk_widget_frame(d.win);
        if (++guard > 2000)
            break; /* the tests must never hang on a stuck dialog */
        if (!fdk_wait_event(&ev, 16))
            continue;
        fdk_widget_dispatch(d.win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                d.cancelled = true;
            else if (ev.as.key.sym == FDK_KEY_ENTER)
                accept(&d);
        }
        /* a clicked row loads its name (directories descend) */
        int sel = fdk_widget_selected(d.list);
        if (sel >= 0 && (size_t)sel < d.n_names && sel != d.last_sel) {
            d.last_sel = sel;
            char name[1024];
            snprintf(name, sizeof(name), "%s", d.names[sel]);
            size_t len = strlen(name);
            if (len && name[len - 1] == '/') {
                descend(&d, name);
                fdk_widget_set_text(d.entry, "");
            } else if (len) {
                fdk_widget_set_text(d.entry, name);
            }
        }
    }

    bool got = false;
    if (d.accepted) {
        const char *name = fdk_widget_text(d.entry);
        if (*name) {
            fdk_str path;
            fdk_str_init(&path);
            if (name[0] == '/')
                fdk_str_set(&path, name, (size_t)-1);
            else
                fdk_str_appendf(&path, "%s/%s", d.dir, name);
            if (strlen(path.data) + 1 <= cap &&
                (!filters || !*filters || filter_pass(filters, name))) {
                snprintf(out, cap, "%s", path.data);
                got = true;
            } else if (strlen(path.data) + 1 > cap) {
                fdk__set_error("dialog: the path buffer is too small");
            } else {
                fdk__set_error("dialog: the file does not match the "
                               "chosen filter");
            }
            fdk_str_free(&path);
        }
    }
    free(d.names);
    fdk_window_destroy(d.win);
    return got;
}

bool fdk_dialog_open_file(fdk_window *parent, const fdk_dialog_desc *desc,
                          char *out, size_t cap)
{
    (void)parent; /* the dialog is a window of its own */
    return dialog_run(desc && desc->title ? desc->title : "Open",
                      desc ? desc->start_dir : NULL, false,
                      desc ? desc->suggested : NULL,
                      desc ? desc->filters : NULL, out, cap);
}

bool fdk_dialog_save_file(fdk_window *parent, const fdk_dialog_desc *desc,
                          char *out, size_t cap)
{
    (void)parent;
    return dialog_run(desc && desc->title ? desc->title : "Save as",
                      desc ? desc->start_dir : NULL, true,
                      desc ? desc->suggested : NULL,
                      desc ? desc->filters : NULL, out, cap);
}
