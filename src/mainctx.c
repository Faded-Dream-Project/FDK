/* mainctx.c — the main context (Phase 1): priorities, custom event
 * sources, fd watches, idle handlers, monotonic timeouts, nested
 * dispatch, a thread-safe post queue with a self-pipe wakeup, and
 * thread affinity. Foundation: no fdk_init, no backend, no window.
 *
 * Structure: the context owns a doubly-linked source list kept
 * sorted by (priority, registration seq). Sources are attached and
 * destroyed by the OWNING thread only; the posts queue and the
 * wake pipe are the cross-thread surface. iterate() never walks
 * the list across a user callback — after every dispatch it
 * re-picks the lowest (priority, seq) ready thing, post or source,
 * which makes nested iterate/attach/destroy inside a dispatch
 * safe. POSIX gets a real poll(); the Win32 build compiles and
 * links with a bounded-tick fallback and no wake fd (the same
 * honest deal as core.c's wake pipe).
 */

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <poll.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

#include "fdk_internal.h"

#ifdef FDK_HAVE_THREADS
#include <threads.h>
static mtx_t ctx_default_lock;  /* guards the default singleton */
static bool ctx_default_ready;
static void default_lock(void)
{
    if (!ctx_default_ready) {
        mtx_init(&ctx_default_lock, mtx_plain);
        ctx_default_ready = true;
    }
    mtx_lock(&ctx_default_lock);
}
static void default_unlock(void) { mtx_unlock(&ctx_default_lock); }
#else
static void default_lock(void) {}
static void default_unlock(void) {}
#endif

/* the monotonic clock in microseconds: CLOCK_MONOTONIC on POSIX,
 * the wall clock on Windows (mingw's <time.h> hides timespec_get
 * under the stdio feature macros, so use the Win32 clock directly;
 * the deadlines still work, they are just not NTP-proof there) */
static int64_t now_us(void)
{
#ifndef _WIN32
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#else
    /* FILETIME: 100 ns ticks since 1601-01-01 */
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) |
                     ft.dwLowDateTime;
    return (int64_t)(ticks / 10) - 11644473600000000LL;
#endif
}

/* ------------------------------------------------------------- sources */

enum {
    SRC_CUSTOM = 0,
    SRC_FD,
    SRC_IDLE,
    SRC_TIMEOUT,
};

struct fdk_main_source {
    /* common */
    int kind;
    int priority;
    uint64_t seq;            /* registration order; ties break here */
    bool attached;
    bool ready;              /* this cycle: check/poll said ready */
    bool dispatching;        /* its callback is on the stack: a
                              * nested iterate must not re-fire it */
    bool dead;               /* destroyed from inside its own
                              * dispatch: the context's epilogue
                              * frees it (never write it after) */
    fdk_main_context *ctx;   /* NULL when detached */
    fdk_source_destroy_fn destroy;
    void *user;
    union {
        struct {
            fdk_source_prepare_fn prepare;
            fdk_source_check_fn check;
            fdk_source_dispatch_fn dispatch;
        } custom;
        struct {
            int fd;
            unsigned mask;      /* the requested conditions */
            unsigned reported;  /* what the poll of THIS cycle saw */
            fdk_watch_fn fn;
        } fd;
        struct {
            fdk_idle_fn fn;
        } idle;
        struct {
            int64_t deadline_us;  /* monotonic, absolute */
            int interval_ms;      /* 0 = one shot */
            fdk_timeout_fn fn;
        } timer;
    } u;
    struct fdk_main_source *prev, *next;
};

struct fdk_main_context {
    _Atomic unsigned refs;
    /* owner-thread state (sources, run/quit) */
    fdk_main_source *head;   /* sorted by (priority, seq) */
    uint64_t next_seq;
    bool has_owner;
#ifdef FDK_HAVE_THREADS
    thrd_t owner;
#endif
    int run_depth;           /* nesting of fdk_main_context_run */
    bool quit;
    int quit_code;
    /* cross-thread state under lock: the post queue */
#ifdef FDK_HAVE_THREADS
    mtx_t lock;
#endif
    struct post {
        uint64_t id;
        int priority;
        uint64_t seq;
        fdk_dispatch_fn fn;
        void *user;
        bool cancelled;
        struct post *next;   /* the list is (priority, seq) sorted */
    } *posts;
    uint64_t next_post_seq, next_post_id;
    int wake_rd, wake_wr;    /* the self-pipe; -1 without one */
};

/* link keeping the (priority, seq) order */
static void source_link(fdk_main_context *ctx, fdk_main_source *s)
{
    fdk_main_source **pp = &ctx->head, *prev = NULL;
    while (*pp && ((*pp)->priority < s->priority ||
                   ((*pp)->priority == s->priority &&
                    (*pp)->seq < s->seq))) {
        prev = *pp;
        pp = &(*pp)->next;
    }
    s->prev = prev;
    s->next = *pp;
    if (*pp)
        (*pp)->prev = s;
    *pp = s;
}

static void source_unlink(fdk_main_context *ctx, fdk_main_source *s)
{
    if (s->ctx != ctx)
        return;
    if (s->prev)
        s->prev->next = s->next;
    else
        ctx->head = s->next;
    if (s->next)
        s->next->prev = s->prev;
    s->prev = s->next = NULL;
    s->ctx = NULL;
    s->attached = false;
}

static void source_destroy(fdk_main_source *s)
{
    if (!s)
        return;
    if (s->attached && s->ctx)
        source_unlink(s->ctx, s);
    if (s->destroy)
        s->destroy(s->user);
    free(s);
}

fdk_main_source *fdk_source_new(fdk_source_prepare_fn prepare,
                                fdk_source_check_fn check,
                                fdk_source_dispatch_fn dispatch,
                                fdk_source_destroy_fn destroy, void *user)
{
    if (!prepare || !check || !dispatch) {
        fdk__set_error("fdk_source_new: prepare, check and dispatch "
                       "are all required");
        return NULL;
    }
    fdk_main_source *s = calloc(1, sizeof(*s));
    if (!s) {
        fdk__set_error("fdk_source_new: out of memory");
        return NULL;
    }
    s->kind = SRC_CUSTOM;
    s->u.custom.prepare = prepare;
    s->u.custom.check = check;
    s->u.custom.dispatch = dispatch;
    s->destroy = destroy;
    s->user = user;
    return s;
}

int fdk_source_attach(fdk_main_context *ctx, fdk_main_source *source,
                      int priority)
{
    if (!ctx || !source) {
        fdk__set_error("fdk_source_attach: bad argument");
        return -1;
    }
    if (source->attached) {
        fdk__set_error("fdk_source_attach: the source is already "
                       "attached");
        return -1;
    }
    source->priority = priority;
    source->seq = ctx->next_seq++;
    source_link(ctx, source);
    source->ctx = ctx;
    source->attached = true;
    return 0;
}

void fdk_source_destroy(fdk_main_source *source)
{
    if (!source)
        return;
    if (source->dispatching) {
        /* the source's own dispatch is running: the context frees
         * it right after the callback returns (touching it here
         * would be a post-free write) */
        source->dead = true;
        return;
    }
    source_destroy(source);
}

fdk_main_source *fdk_main_watch_fd(fdk_main_context *ctx, int fd,
                                   unsigned mask, fdk_watch_fn fn,
                                   void *user)
{
    if (!ctx || !fn) {
        fdk__set_error("fdk_main_watch_fd: bad argument");
        return NULL;
    }
#ifdef _WIN32
    (void)fd;
    (void)mask;
    (void)fn;
    (void)user;
    fdk__set_error("fdk_main_watch_fd: fd watches need poll(), which "
                   "Windows does not have");
    return NULL;
#else
    fdk_main_source *s = calloc(1, sizeof(*s));
    if (!s) {
        fdk__set_error("fdk_main_watch_fd: out of memory");
        return NULL;
    }
    s->kind = SRC_FD;
    s->u.fd.fd = fd;
    s->u.fd.mask = mask;
    s->u.fd.fn = fn;
    s->user = user;
    if (fdk_source_attach(ctx, s, FDK_PRIORITY_DEFAULT) != 0) {
        free(s);
        return NULL;
    }
    return s;
#endif
}

fdk_main_source *fdk_main_idle_add(fdk_main_context *ctx, int priority,
                                   fdk_idle_fn fn, void *user)
{
    if (!ctx || !fn) {
        fdk__set_error("fdk_main_idle_add: bad argument");
        return NULL;
    }
    fdk_main_source *s = calloc(1, sizeof(*s));
    if (!s) {
        fdk__set_error("fdk_main_idle_add: out of memory");
        return NULL;
    }
    s->kind = SRC_IDLE;
    s->u.idle.fn = fn;
    s->user = user;
    if (fdk_source_attach(ctx, s, priority) != 0) {
        free(s);
        return NULL;
    }
    return s;
}

fdk_main_source *fdk_main_timeout_add(fdk_main_context *ctx,
                                      int priority, int first_ms,
                                      int interval_ms,
                                      fdk_timeout_fn fn, void *user)
{
    if (!ctx || !fn || first_ms < 0 || interval_ms < 0) {
        fdk__set_error("fdk_main_timeout_add: bad argument");
        return NULL;
    }
    fdk_main_source *s = calloc(1, sizeof(*s));
    if (!s) {
        fdk__set_error("fdk_main_timeout_add: out of memory");
        return NULL;
    }
    s->kind = SRC_TIMEOUT;
    s->u.timer.deadline_us = now_us() + (int64_t)first_ms * 1000;
    s->u.timer.interval_ms = interval_ms;
    s->u.timer.fn = fn;
    s->user = user;
    if (fdk_source_attach(ctx, s, priority) != 0) {
        free(s);
        return NULL;
    }
    return s;
}

/* ---------------------------------------------------------------- posts */

static void posts_lock(fdk_main_context *ctx)
{
#ifdef FDK_HAVE_THREADS
    mtx_lock(&ctx->lock);
#else
    (void)ctx;
#endif
}

static void posts_unlock(fdk_main_context *ctx)
{
#ifdef FDK_HAVE_THREADS
    mtx_unlock(&ctx->lock);
#else
    (void)ctx;
#endif
}

static void wake_context(fdk_main_context *ctx)
{
#ifndef _WIN32
    if (ctx->wake_wr >= 0) {
        char byte = 1;
        ssize_t rc = write(ctx->wake_wr, &byte, 1);
        (void)rc;  /* EAGAIN: a wake is already pending */
    }
#else
    (void)ctx;
#endif
}

static uint64_t post_add(fdk_main_context *ctx, int priority,
                         fdk_dispatch_fn fn, void *user)
{
    if (!ctx || !fn) {
        fdk__set_error("fdk_main_post: bad argument");
        return 0;
    }
    struct post *p = calloc(1, sizeof(*p));
    if (!p) {
        fdk__set_error("fdk_main_post: out of memory");
        return 0;
    }
    posts_lock(ctx);
    p->id = ++ctx->next_post_id;
    p->priority = priority;
    p->seq = ctx->next_post_seq++;
    p->fn = fn;
    p->user = user;
    struct post **pp = &ctx->posts, *prev = NULL;
    while (*pp && ((*pp)->priority < p->priority ||
                   ((*pp)->priority == p->priority &&
                    (*pp)->seq < p->seq))) {
        prev = *pp;
        pp = &(*pp)->next;
    }
    p->next = *pp;
    if (prev)
        prev->next = p;
    else
        ctx->posts = p;
    posts_unlock(ctx);
    wake_context(ctx);
    return p->id;
}

uint64_t fdk_main_post(fdk_main_context *ctx, fdk_dispatch_fn fn,
                       void *user)
{
    return post_add(ctx, FDK_PRIORITY_DEFAULT, fn, user);
}

uint64_t fdk_main_post_priority(fdk_main_context *ctx, int priority,
                                fdk_dispatch_fn fn, void *user)
{
    return post_add(ctx, priority, fn, user);
}

void fdk_main_post_cancel(fdk_main_context *ctx, uint64_t id)
{
    if (!ctx || id == 0)
        return;
    posts_lock(ctx);
    for (struct post *p = ctx->posts; p; p = p->next)
        if (p->id == id)
            p->cancelled = true;
    posts_unlock(ctx);
}

/* drop the cancelled posts at the head; returns the first live one
 * (still linked) or NULL */
static struct post *post_front(fdk_main_context *ctx)
{
    posts_lock(ctx);
    struct post *p = ctx->posts;
    while (p && p->cancelled) {
        ctx->posts = p->next;
        free(p);
        p = ctx->posts;
    }
    posts_unlock(ctx);
    return p;
}

/* run the head post (the list is sorted; the callback runs without
 * the lock). Returns true when one ran. */
static bool run_one_post(fdk_main_context *ctx)
{
    posts_lock(ctx);
    struct post *p = ctx->posts;
    if (p && p->cancelled) {  /* the front may have died meanwhile */
        posts_unlock(ctx);
        post_front(ctx);
        return false;
    }
    if (!p) {
        posts_unlock(ctx);
        return false;
    }
    ctx->posts = p->next;
    fdk_dispatch_fn fn = p->fn;
    void *user = p->user;
    free(p);
    posts_unlock(ctx);
    fn(user);
    return true;
}

/* --------------------------------------------------------------- context */

static fdk_main_context *ctx_alloc(void)
{
    fdk_main_context *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        fdk__set_error("fdk_main_context_new: out of memory");
        return NULL;
    }
    atomic_init(&ctx->refs, 1u);
    ctx->wake_rd = ctx->wake_wr = -1;
#ifdef FDK_HAVE_THREADS
    if (mtx_init(&ctx->lock, mtx_plain) != thrd_success) {
        free(ctx);
        fdk__set_error("fdk_main_context_new: mutex failed");
        return NULL;
    }
#endif
#ifndef _WIN32
    int fds[2];
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) == 0) {
        ctx->wake_rd = fds[0];
        ctx->wake_wr = fds[1];
    }
#endif
    return ctx;
}

fdk_main_context *fdk_main_context_new(void)
{
    return ctx_alloc();
}

fdk_main_context *fdk_main_context_default(void)
{
    default_lock();
    static fdk_main_context *def;
    if (!def)
        def = ctx_alloc();  /* the singleton ref keeps it at >= 1:
                             * it is never freed */
    default_unlock();
    return def;
}

fdk_main_context *fdk_main_context_ref(fdk_main_context *ctx)
{
    if (!ctx)
        return NULL;
    unsigned old;
    do {
        old = atomic_load(&ctx->refs);
        if (old == 0) {
            fdk__set_error("fdk_main_context_ref: the context is "
                           "being destroyed");
            return NULL;
        }
    } while (!atomic_compare_exchange_weak(&ctx->refs, &old, old + 1));
    return ctx;
}

void fdk_main_context_unref(fdk_main_context *ctx)
{
    if (!ctx)
        return;
    unsigned old = atomic_fetch_sub(&ctx->refs, 1);
    if (old == 0 || old > 1)
        return;  /* absorbed, or references remain (the default's
                  * singleton ref floors it at 1 forever) */
    while (ctx->head)
        source_destroy(ctx->head);
    posts_lock(ctx);
    while (ctx->posts) {
        struct post *p = ctx->posts;
        ctx->posts = p->next;
        free(p);
    }
    posts_unlock(ctx);
#ifndef _WIN32
    if (ctx->wake_rd >= 0)
        close(ctx->wake_rd);
    if (ctx->wake_wr >= 0)
        close(ctx->wake_wr);
#endif
#ifdef FDK_HAVE_THREADS
    mtx_destroy(&ctx->lock);
#endif
    free(ctx);
}

int fdk_main_context_wake_fd(const fdk_main_context *ctx)
{
    return ctx ? ctx->wake_rd : -1;
}

bool fdk_main_context_acquire(fdk_main_context *ctx)
{
    if (!ctx)
        return false;
#ifdef FDK_HAVE_THREADS
    if (ctx->has_owner && !thrd_equal(ctx->owner, thrd_current()))
        return false;
    ctx->owner = thrd_current();
#endif
    ctx->has_owner = true;
    return true;
}

bool fdk_main_context_is_owner(const fdk_main_context *ctx)
{
    if (!ctx || !ctx->has_owner)
        return false;
#ifdef FDK_HAVE_THREADS
    return thrd_equal(ctx->owner, thrd_current());
#else
    return true;
#endif
}

void fdk_main_context_release(fdk_main_context *ctx)
{
    if (!ctx)
        return;
    if (fdk_main_context_is_owner(ctx))
        ctx->has_owner = false;
}

/* ------------------------------------------------------------ iteration */

bool fdk_main_context_iterate(fdk_main_context *ctx, bool may_block)
{
    if (!ctx) {
        fdk__set_error("fdk_main_context_iterate: bad argument");
        return false;
    }
    bool dispatched = false;
    /* 1. prepare: is anything ready now, and how long may the
     * context sleep? Timers contribute their remaining time; a
     * custom source's prepare may cap the wait or report ready. */
    int timeout = -1;  /* nothing limits the wait */
    for (fdk_main_source *s = ctx->head; s; s = s->next) {
        s->ready = false;
        if (s->dispatching)
            continue;  /* its callback is running: not a candidate */
        switch (s->kind) {
        case SRC_CUSTOM: {
            int t = -1;
            if (s->u.custom.prepare(s->user, &t)) {
                s->ready = true;
                timeout = 0;
            } else if (t >= 0 && (timeout < 0 || t < timeout)) {
                timeout = t;
            }
            break;
        }
        case SRC_IDLE:
            s->ready = true;  /* priorities encode how idle */
            timeout = 0;
            break;
        case SRC_TIMEOUT: {
            int64_t remain =
                (s->u.timer.deadline_us - now_us()) / 1000;
            if (remain <= 0) {
                s->ready = true;
                timeout = 0;
            } else if ((int)remain < timeout || timeout < 0) {
                timeout = (int)remain;
            }
            break;
        }
        case SRC_FD:
            break;  /* readiness comes from the wait */
        }
    }
    if (!may_block)
        timeout = 0;  /* a non-blocking iteration never waits */

    /* 2. wait: poll the fd sources and the wake pipe */
#ifndef _WIN32
    if (timeout != 0) {
        int n_fds = 0;
        for (fdk_main_source *s = ctx->head; s; s = s->next)
            if (s->kind == SRC_FD)
                n_fds++;
        if (ctx->wake_rd >= 0)
            n_fds++;
        if (n_fds > 0) {
            struct pollfd *pfd = calloc((size_t)n_fds, sizeof(*pfd));
            if (pfd) {
                int i = 0;
                if (ctx->wake_rd >= 0) {
                    pfd[i].fd = ctx->wake_rd;
                    pfd[i].events = POLLIN;
                    i++;
                }
                for (fdk_main_source *s = ctx->head; s; s = s->next) {
                    if (s->kind != SRC_FD)
                        continue;
                    pfd[i].fd = s->u.fd.fd;
                    pfd[i].events =
                        (short)((s->u.fd.mask & FDK_WATCH_IN) ? POLLIN
                                                              : 0) |
                        (short)((s->u.fd.mask & FDK_WATCH_OUT)
                                    ? POLLOUT
                                    : 0) |
                        POLLERR | POLLHUP;
                    i++;
                }
                int rc = poll(pfd, (nfds_t)n_fds, timeout);
                if (rc > 0) {
                    i = 0;
                    if (ctx->wake_rd >= 0) {
                        if (pfd[i].revents & POLLIN) {
                            char drain[64];
                            while (read(ctx->wake_rd, drain,
                                        sizeof(drain)) > 0)
                                ;  /* posts live in the queue */
                        }
                        i++;
                    }
                    for (fdk_main_source *s = ctx->head; s;
                         s = s->next) {
                        if (s->kind != SRC_FD)
                            continue;
                        unsigned r = 0;
                        if (pfd[i].revents & (POLLIN | POLLERR | POLLHUP))
                            r |= FDK_WATCH_IN;
                        if (pfd[i].revents & POLLOUT)
                            r |= FDK_WATCH_OUT;
                        if (pfd[i].revents & POLLERR)
                            r |= FDK_WATCH_ERR;
                        if (pfd[i].revents & POLLHUP)
                            r |= FDK_WATCH_HUP;
                        /* IN/OUT only when asked; ERR/HUP always */
                        s->u.fd.reported =
                            (r & s->u.fd.mask) |
                            (r & (FDK_WATCH_ERR | FDK_WATCH_HUP));
                        s->ready = s->u.fd.reported != 0;
                        i++;
                    }
                }
                free(pfd);
            }
        }
    }
#else
    if (timeout > 0) {
        /* no poll(): tick at most 20 ms so the loop stays live */
        Sleep(timeout < 20 ? (DWORD)timeout : 20);
    }
#endif

    /* 3. check: custom sources decide after the wait */
    for (fdk_main_source *s = ctx->head; s; s = s->next)
        if (s->kind == SRC_CUSTOM && !s->ready &&
            s->u.custom.check(s->user))
            s->ready = true;

    /* 4. dispatch: repeatedly pick the lowest (priority, seq) of
     * the ready sources and the pending posts, run ONE, rescan.
     * A dispatch may attach, destroy, post, or iterate nested —
     * no cursor survives a callback. */
    for (;;) {
        fdk_main_source *best = NULL;
        for (fdk_main_source *s = ctx->head; s; s = s->next) {
            if (s->dispatching)
                continue;  /* nested dispatch must not re-enter it */
            if (s->kind == SRC_TIMEOUT && !s->ready)
                s->ready = now_us() >= s->u.timer.deadline_us;
            if (!s->ready)
                continue;
            if (!best || s->priority < best->priority ||
                (s->priority == best->priority && s->seq < best->seq))
                best = s;
        }
        struct post *front = post_front(ctx);
        if (front && (!best ||
                      front->priority < best->priority ||
                      (front->priority == best->priority &&
                       front->seq < best->seq))) {
            run_one_post(ctx);
            dispatched = true;
            continue;
        }
        if (!best)
            break;
        /* dispatch ONE source, then rescan from the head */
        bool keep = true;
        best->dispatching = true;
        switch (best->kind) {
        case SRC_CUSTOM:
            best->ready = false;
            keep = best->u.custom.dispatch(best->user);
            break;
        case SRC_FD: {
            unsigned r = best->u.fd.reported;
            best->ready = false;
            best->u.fd.fn(best->u.fd.fd, (fdk_watch_cond)r, best->user);
            break;
        }
        case SRC_IDLE:
            best->ready = false;
            keep = best->u.idle.fn(best->user);
            break;
        case SRC_TIMEOUT:
            best->ready = false;
            keep = best->u.timer.fn(best->user);
            if (best->u.timer.interval_ms > 0) {
                if (keep)
                    best->u.timer.deadline_us =
                        now_us() +
                        (int64_t)best->u.timer.interval_ms * 1000;
            } else {
                keep = false;  /* a one shot removes itself no
                                * matter what fn returned */
            }
            break;
        }
        best->dispatching = false;
        dispatched = true;
        if (best->dead || !keep)
            source_destroy(best);  /* a self-destroy is deferred to
                                    * exactly here; may free the node */
    }
    return dispatched;
}

int fdk_main_context_run(fdk_main_context *ctx)
{
    if (!ctx) {
        fdk__set_error("fdk_main_context_run: bad argument");
        return -1;
    }
    bool owned = fdk_main_context_acquire(ctx);
    if (ctx->run_depth == 0) {
        ctx->quit = false;
        ctx->quit_code = 0;
    }
    ctx->run_depth++;
    while (!ctx->quit)
        fdk_main_context_iterate(ctx, true);
    ctx->run_depth--;
    /* the quit was consumed by THIS level: an outer run continues
     * (the documented innermost-only semantics) */
    ctx->quit = false;
    if (owned)
        fdk_main_context_release(ctx);
    return ctx->quit_code;
}

void fdk_main_quit(fdk_main_context *ctx, int code)
{
    if (!ctx)
        return;
    ctx->quit = true;
    ctx->quit_code = code;
    wake_context(ctx);  /* a blocked poll() must notice */
}

/* ------------------------------------------------------ queued emissions */

typedef struct {
    fdk_object *obj;      /* a strong reference for the delivery */
    char *signal;
    void *event;          /* the byte-wise copy, or NULL */
} queued_emit;

static void queued_emit_deliver(void *user)
{
    queued_emit *q = user;
    fdk_signal_emit(q->obj, q->signal, q->event);
    fdk_object_unref(q->obj);  /* may run the destruction here */
    free(q->signal);
    free(q->event);
    free(q);
}

int fdk_signal_emit_queue(fdk_object *obj, const char *detailed_signal,
                          const void *event, size_t event_size,
                          fdk_main_context *ctx)
{
    if (!obj || !detailed_signal || (!event && event_size > 0) ||
        (event && event_size == 0)) {
        fdk__set_error("fdk_signal_emit_queue: bad argument");
        return -1;
    }
    if (!ctx) {
        ctx = fdk_main_context_default();
        if (!ctx) {
            fdk__set_error("fdk_signal_emit_queue: no default "
                           "context");
            return -1;
        }
    }
    queued_emit *q = calloc(1, sizeof(*q));
    if (!q) {
        fdk__set_error("fdk_signal_emit_queue: out of memory");
        return -1;
    }
    q->obj = fdk_object_ref(obj);
    q->signal = strdup(detailed_signal);
    if (!q->obj || !q->signal) {
        fdk__set_error("fdk_signal_emit_queue: out of memory");
        fdk_object_unref(q->obj);  /* absorbed when NULL */
        free(q->signal);
        free(q);
        return -1;
    }
    if (event) {
        q->event = malloc(event_size);
        if (!q->event) {
            fdk__set_error("fdk_signal_emit_queue: out of memory");
            fdk_object_unref(q->obj);
            free(q->signal);
            free(q);
            return -1;
        }
        memcpy(q->event, event, event_size);
    }
    if (fdk_main_post(ctx, queued_emit_deliver, q) == 0) {
        fdk__set_error("fdk_signal_emit_queue: the post failed");
        fdk_object_unref(q->obj);
        free(q->signal);
        free(q->event);
        free(q);
        return -1;
    }
    return 0;
}
