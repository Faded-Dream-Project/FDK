/*
 * oom_regression — failure-injection coverage for the allocation
 * paths the GCC -fanalyzer triage flagged as real bugs:
 *
 *  - the unchecked fdopen in dnd.c's PNG drop (fwrite through NULL)
 *  - the unchecked sel_set realloc growth in widget_list.c's
 *    multi-select toggle (write through NULL, and cap corruption
 *    that leaks the set)
 *  - fdk_future_after with zero live deps and an on_done: the future
 *    frees itself inside future_finish, so reading manual afterwards
 *    is a use-after-free (the sanitizer suite is the oracle)
 *
 * (clipboard_formats.c's fdopen path gets the identical fix; feeding
 * it would need a clipboard owner, so its regression is the dnd twin
 * here plus the sanitizer run.)
 *
 * Interposition happens at link time from this binary (the gate is
 * armed only around the call under test), the same pattern as
 * table_oom_regression.
 */
#include "widget_internal.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------- allocation gate --- */

static int oom_at, armed_seen;
static bool armed, oom_inject_realloc;

static void *(*real_malloc)(size_t);
static void *(*real_realloc)(void *, size_t);

__attribute__((constructor)) static void oom_init(void)
{
    real_malloc = dlsym(RTLD_NEXT, "malloc");
    real_realloc = dlsym(RTLD_NEXT, "realloc");
}

static bool oom_fail(void)
{
    if (!armed || ++armed_seen != oom_at)
        return false;
    armed = false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n)
{
    if (!real_malloc)
        _Exit(3);
    if (oom_fail())
        return NULL;
    return real_malloc(n);
}

void *realloc(void *p, size_t n)
{
    if (!real_realloc)
        _Exit(3);
    if (oom_inject_realloc && oom_fail())
        return NULL;
    return real_realloc(p, n);
}

static void arm(int nth, bool inject_realloc)
{
    oom_at = nth;
    armed_seen = 0;
    oom_inject_realloc = inject_realloc;
    armed = true;
}

/* ------------------------------------------------------ fdopen gate ---- */

static int fdopen_fail_at, fdopen_seen;
static bool fdopen_armed;

FILE *fdopen(int fd, const char *mode);
FILE *fdopen(int fd, const char *mode)
{
    static FILE *(*real_fdopen)(int, const char *);
    if (!real_fdopen)
        real_fdopen = dlsym(RTLD_NEXT, "fdopen");
    if (fdopen_armed && ++fdopen_seen == fdopen_fail_at) {
        fdopen_armed = false;
        errno = ENOMEM;
        return NULL;
    }
    return real_fdopen(fd, mode);
}

/* -------------------------------------------------------------- tests --- */

extern void fdk__dnd_deliver(fdk_widget *w, const char *mime,
                             const unsigned char *data, size_t len, int x,
                             int y);
extern void fdk__list_activate_or_multi(fdk_widget *w, int row,
                                        int click_count, uint32_t mods);

static int failures;
static void check(const char *what, bool ok)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static int done_calls;
static void on_done(fdk_future *f, void *user)
{
    (void)f;
    (void)user;
    done_calls++;
}

int main(void)
{
    /* A. the dnd PNG drop with fdopen failing: no fwrite through
     * NULL, clean return (pre-fix: crash) */
    {
        fdk_window win;
        memset(&win, 0, sizeof(win));
        fdk_widget *root = fdk_widget_create(&win);
        fdk_widget *img = fdk_widget_add(root, FDK_W_IMAGE);
        fdopen_fail_at = 1;
        fdopen_seen = 0;
        fdopen_armed = true;
        fdk__dnd_deliver(img, "image/png",
                         (const unsigned char *)"\x89PNG\r\n\x1a\n", 8, 0, 0);
        check("dnd png drop survives fdopen failure", true);
        fdk_widget_destroy(root);
    }

    /* B. the multi-select growth realloc fails: clean return, the
     * selection set stays at its old capacity (pre-fix: write
     * through NULL) */
    {
        fdk_window win;
        memset(&win, 0, sizeof(win));
        fdk_widget *root = fdk_widget_create(&win);
        fdk_widget *list = fdk_widget_add(root, FDK_W_LIST);
        for (int i = 0; i < 12; i++)
            fdk_widget_list_add(list, "row");
        fdk_widget_set_multiselect(list, true);
        for (int i = 0; i < 8; i++) /* fill the initial capacity of 8 */
            fdk__list_activate_or_multi(list, i, 1, FDK_MOD_CTRL);
        check("eight rows selected before the growth",
              fdk_widget_selected_count(list) == 8);
        arm(1, true); /* the 9th toggle must grow: make realloc fail */
        fdk__list_activate_or_multi(list, 8, 1, FDK_MOD_CTRL);
        check("list toggle survives the growth realloc failure",
              fdk_widget_selected_count(list) == 8);
        arm(0, false);
        fdk__list_activate_or_multi(list, 8, 1, FDK_MOD_CTRL);
        check("retry after the failure selects the ninth row",
              fdk_widget_selected_count(list) == 9);
        fdk_widget_destroy(root);
    }

    /* C. fdk_future_after with nothing to wait for and an on_done:
     * the future completes and frees itself; the return contract
     * holds (pre-fix: reading manual afterwards is a use-after-free
     * the sanitizer run catches) */
    {
        fdk_future *deps[1] = { NULL };
        done_calls = 0;
        fdk_future *f = fdk_future_after(deps, 0, on_done, NULL);
        check("after() with no live deps returns NULL (FDK-owned)",
              f == NULL && done_calls == 1);
    }

    printf("%s: %d failure(s)\n",
           failures ? "OOM REGRESSION FAILED" : "oom: OK", failures);
    return failures ? 1 : 0;
}
