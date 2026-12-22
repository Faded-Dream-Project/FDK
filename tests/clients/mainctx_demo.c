/* mainctx_demo — the Phase 1 main context, threading primitives and
 * futures as a runnable program, headless (no window, no fdk_init:
 * foundation). It checks its own invariants and exits non-zero on
 * any failure: priority order, idle removal, one-shot and repeating
 * timeouts, an fd watch, a post from a worker thread with wakeup,
 * nested dispatch, run/quit, future map/reduce with progress,
 * cooperative cancellation and dependency completion. Run it and
 * read the trace.
 */
#include "fdk/fdk.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

/* a small portable sleep (the worker's cooperative loop) */
static void demo_sleep_ms(int ms)
{
#ifndef _WIN32
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#else
    Sleep((DWORD)ms);
#endif
}

static char log_buf[512];
static size_t log_len;

static void log_evt(const char *tag)
{
    size_t n = strlen(tag);
    if (log_len + n + 1 >= sizeof(log_buf))
        return;
    memcpy(log_buf + log_len, tag, n);
    log_len += n;
    log_buf[log_len] = '\0';
}

static void reset_log(void)
{
    log_len = 0;
    log_buf[0] = '\0';
}

static int failures;

static void check(bool ok, const char *what)
{
    printf("  %-52s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok)
        failures++;
}

/* ---------------------------------------------------------- callbacks */

static bool idle_hi(void *user)
{
    (void)user;
    log_evt("hi");
    return true;  /* stays until quit */
}

static bool idle_once(void *user)
{
    (void)user;
    log_evt("once");
    return false;  /* run once, self-remove */
}

static bool idle_lo(void *user)
{
    (void)user;
    log_evt("lo");
    return true;
}

static int tick_count;
static bool on_tick(void *user)
{
    (void)user;
    tick_count++;
    log_evt("t");
    return tick_count < 3;  /* stops after the third fire */
}

static bool on_quit(void *user)
{
    fdk_main_context *ctx = user;
    log_evt("q");
    fdk_main_quit(ctx, 7);
    return false;
}

static void on_posted(void *user)
{
    (void)user;
    log_evt("p");
}

/* nested: a dispatch that runs one inner iteration itself */
static bool on_nested(void *user)
{
    fdk_main_context *ctx = user;
    log_evt("n[");
    fdk_main_post(ctx, on_posted, NULL);
    fdk_main_context_iterate(ctx, false);  /* nested, non-blocking */
    log_evt("]");
    return false;
}

#ifndef _WIN32
static void on_wake_pipe(int fd, fdk_watch_cond cond, void *user)
{
    (void)user;
    char b;
    while (read(fd, &b, 1) > 0)
        ;
    if (cond & FDK_WATCH_IN)
        log_evt("w");
}
#endif

static void worker_post(void *user)
{
    fdk_main_context *ctx = user;
    fdk_main_post(ctx, on_posted, NULL);  /* cross-thread */
}

/* ------------------------------------------------------------ futures */

static void *map_double(void *item, int index, void *user)
{
    (void)index; (void)user;
    int *v = item;
    return (void *)(intptr_t)(*v * 2);
}

static void *reduce_sum(void *acc, void *item, int index, void *user)
{
    (void)index; (void)user;
    return (void *)((intptr_t)acc + (intptr_t)item);
}

static void on_map_done(fdk_future *f, void *user)
{
    (void)user;
    /* a map+reduce future's result is the reduced value; the map
     * array belongs to the reduction */
    intptr_t sum = (intptr_t)fdk_future_take_result(f);
    printf("  map/reduce: sum %lld, progress %.2f\n",
           (long long)sum, fdk_future_progress(f));
    check(sum == 2 + 4 + 6 + 8 + 10 + 12, "map/reduce computes the "
          "right sum (42)");
}

static void *slow_work(void *user, fdk_future *f)
{
    (void)user;
    for (int i = 0; i < 200; i++) {
        if (fdk_future_cancelled(f))
            return NULL;  /* cooperative bail-out */
        fdk_future_set_progress(f, i / 200.0);
        demo_sleep_ms(2);
    }
    return (void *)(intptr_t)1;
}

static bool cancel_seen;
static void on_cancel_done(fdk_future *f, void *user)
{
    (void)user;
    cancel_seen = fdk_future_cancelled(f) &&
                  fdk_future_take_result(f) == NULL;
}

static int dep_done_count;
static void on_dep_done(fdk_future *f, void *user)
{
    (void)f; (void)user;
    dep_done_count++;
}

static void on_after_done(fdk_future *f, void *user)
{
    (void)user;
    check(dep_done_count == 2 && fdk_future_take_result(f) == NULL,
          "fdk_future_after fires after both deps");
    log_evt("A");
}

int main(void)
{
    fdk_main_context *ctx = fdk_main_context_default();
    printf("main context demo (the default context, headless)\n");

    /* --- priorities and idle removal ----------------------------- */
    printf("priorities: a HIGH_IDLE one-shot among long-lived "
           "idles\n");
    reset_log();
    fdk_main_source *lo = fdk_main_idle_add(ctx, FDK_PRIORITY_LOW,
                                            idle_lo, NULL);
    fdk_main_idle_add(ctx, FDK_PRIORITY_HIGH_IDLE, idle_once, NULL);
    fdk_main_source *hi = fdk_main_idle_add(ctx, FDK_PRIORITY_HIGH_IDLE,
                                            idle_hi, NULL);
    for (int i = 0; i < 3; i++)
        fdk_main_context_iterate(ctx, false);
    check(strcmp(log_buf, "oncehilohilohilo") == 0,
          "the once idle removes itself; the order is by priority");
    fdk_source_destroy(lo);
    fdk_source_destroy(hi);  /* the default context stays clean */

    /* --- posts ----------------------------------------------------- */
    printf("posts: from this thread and from a worker\n");
    reset_log();
    fdk_main_post(ctx, on_posted, NULL);
    fdk_main_post_priority(ctx, FDK_PRIORITY_HIGH, on_posted, NULL);
    fdk_main_context_iterate(ctx, false);
    check(strcmp(log_buf, "pp") == 0, "both posts ran in one "
          "iteration");
    uint64_t id = fdk_main_post(ctx, on_posted, NULL);
    fdk_main_post_cancel(ctx, id);
    reset_log();
    fdk_main_context_iterate(ctx, false);
    check(log_len == 0, "a cancelled post never runs");

    /* --- timeouts, nested dispatch, fd watch, run/quit ------------- */
    printf("timeouts: 3 ticks, a nested dispatch, a watched pipe, "
           "run + quit\n");
    reset_log();
    tick_count = 0;
    /* a one shot (fires once, removes itself)... */
    fdk_main_timeout_add(ctx, FDK_PRIORITY_DEFAULT, 0, 0, on_tick,
                         NULL);
    /* ...and a repeating 1 ms timeout that stops itself at 3 */
    fdk_main_timeout_add(ctx, FDK_PRIORITY_DEFAULT, 1, 1, on_tick,
                         NULL);
    /* the nested-dispatch probe: fires immediately once */
    fdk_main_timeout_add(ctx, FDK_PRIORITY_DEFAULT, 0, 0, on_nested,
                         ctx);
#ifndef _WIN32
    /* an fd watch on a pipe we write below (fd watches are
     * POSIX-only: they need poll(), which Windows does not have) */
    int fds[2];
    int have_pipe = pipe(fds) == 0;
    if (have_pipe) {
        /* non-blocking: the drain loop in on_wake_pipe must stop
         * when the pipe is empty, not block for the next writer */
        fcntl(fds[0], F_SETFL, O_NONBLOCK);
        fcntl(fds[1], F_SETFL, O_NONBLOCK);
    }
    if (have_pipe)
        fdk_main_watch_fd(ctx, fds[0], FDK_WATCH_IN, on_wake_pipe,
                          NULL);
    fdk_main_timeout_add(ctx, FDK_PRIORITY_DEFAULT, 5, 0, on_quit,
                         ctx);
    if (have_pipe)
        if (write(fds[1], "x", 1) != 1)
            have_pipe = 0;
    int code = fdk_main_context_run(ctx);
    check(code == 7, "run returns the quit code (7)");
    check(tick_count == 3, "one shot (1) + repeater until stop (2) "
          "ticks");
    if (have_pipe) {
        check(strstr(log_buf, "w") != NULL, "the fd watch saw the "
              "byte on the pipe");
        close(fds[0]);
        close(fds[1]);
    }
#else
    /* Windows: no fd watches — the run/quit cadence still verified */
    fdk_main_timeout_add(ctx, FDK_PRIORITY_DEFAULT, 5, 0, on_quit,
                         ctx);
    int code = fdk_main_context_run(ctx);
    check(code == 7, "run returns the quit code (7)");
    check(tick_count == 3, "one shot (1) + repeater until stop (2) "
          "ticks");
#endif
    /* Other ready sources (such as the pipe) may also run inside. */
    const char *nested = strstr(log_buf, "n[");
    const char *posted = nested ? strchr(nested, 'p') : NULL;
    const char *end = nested ? strchr(nested, ']') : NULL;
    check(posted && end && posted < end, "the nested iteration dispatched its post");
    check(strstr(log_buf, "q") != NULL, "the quit timeout ended the "
          "run");

    /* --- a post from a worker thread (wakeup) --------------------- */
    printf("cross-thread: a job posts back into the context\n");
    reset_log();
    fdk_job *post_job = fdk_job_run(worker_post, NULL, ctx);
    fdk_async_wait_all(2000);
    fdk_job_free(post_job);  /* a done==NULL job is app-owned */
    fdk_main_context_iterate(ctx, false);
    check(strcmp(log_buf, "p") == 0, "the worker's post woke the "
          "context and ran");

    /* --- thread affinity ------------------------------------------- */
    printf("affinity: acquire/is_owner/release\n");
    check(fdk_main_context_acquire(ctx), "the first acquire "
          "succeeds");
    check(fdk_main_context_is_owner(ctx), "the owner is this thread");
    fdk_main_context_release(ctx);
    check(!fdk_main_context_is_owner(ctx), "release lets go");

    /* --- futures --------------------------------------------------- */
    printf("futures: map/reduce over six items\n");
    int vals[6] = { 1, 2, 3, 4, 5, 6 };
    void *items[6];
    for (int i = 0; i < 6; i++)
        items[i] = &vals[i];
    fdk_future *fm = fdk_future_map_reduce(items, 6, map_double,
                                           reduce_sum, NULL, NULL,
                                           on_map_done, NULL);
    fdk_future_wait(fm);
    fdk_async_poll();

    printf("futures: cooperative cancellation\n");
    cancel_seen = false;
    fdk_future *fc = fdk_future_run(slow_work, NULL, on_cancel_done,
                                     NULL);
    fdk_future_request_cancel(fc);  /* before it can finish: wait()
                                     * drives the completion and the
                                     * free, so no touch afterwards */
    fdk_future_wait(fc);
    fdk_async_poll();
    check(cancel_seen, "a cancelled future completes with no result");

    printf("futures: dependencies\n");
    dep_done_count = 0;
    reset_log();
    fdk_future *d1 = fdk_future_run(slow_work, NULL, on_dep_done,
                                    NULL);
    fdk_future *d2 = fdk_future_run(slow_work, NULL, on_dep_done,
                                    NULL);
    fdk_future *after = fdk_future_after((fdk_future *[]){ d1, d2 },
                                         2, on_after_done, NULL);
    fdk_future_wait(after);
    fdk_async_wait_all(3000);
    fdk_async_poll();

    printf("done (%d failures) — the main context, threading and "
           "futures are foundation: no fdk_init, no backend.\n",
           failures);
    return failures ? 1 : 0;
}
