/*
 * FDK — async: worker pool, jobs, timers, main-thread callbacks.
 *
 * Jobs (fdk_job_run) run on a small pool of C11 threads created lazily
 * by the first job. A finished job moves to a completion list; its done
 * callback runs from fdk_async_poll() on the calling thread, in
 * completion order. Timers sit in a list sorted by due time and run from
 * the same poll, earliest first. One mutex guards the three lists and the
 * counters; user code (job functions, callbacks) is never run under it.
 * Without <threads.h> a job runs inside fdk_job_run() and only the
 * callback still comes from the poll, so the contract is the same.
 */
#include "fdk_internal.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef FDK_HAVE_THREADS
#include <threads.h>
#endif

enum { QUEUED, RUNNING, FINISHED, CALLING };

struct fdk_job {
    fdk_job_fn fn;
    fdk_job_done_fn done;
    void *user;
    fdk_job_done_fn release; /* a posted payload FDK discards without
                              * running it (shutdown): release(user) */
    struct fdk_job *qnext; /* queue, FIFO */
    struct fdk_job *cnext; /* completion list, FIFO */
    int state;
#ifdef FDK_HAVE_THREADS
    thrd_t worker;         /* the thread running it (RUNNING only) */
#endif
};

typedef struct timer {
    struct timer *next;    /* due-time order, FIFO among equal due times */
    uint64_t due;
    int interval_ms;       /* 0 = one-shot */
    int id;                /* >= 1 (FDK_TIMER_NONE is 0) */
    bool firing;           /* inside its callback right now */
    bool dead;             /* cancelled while firing: unlink afterwards */
    void (*fn)(void *user);
    void *user;
} timer;

#ifdef FDK_HAVE_THREADS
enum { MAX_WORKERS = 4 };
#endif

static struct {
    struct fdk_job *queue_head, *queue_tail;
    struct fdk_job *done_head, *done_tail;
    timer *timers;
    int queued, running;
    int next_timer_id;
    _Atomic int wake_fd;   /* write end of core's wake pipe, -1 = none */
#ifdef FDK_HAVE_THREADS
    mtx_t lock;
    cnd_t work_cnd;        /* workers: a job arrived, or the pool stops */
    cnd_t done_cnd;        /* main thread: a job finished, or a job was
                            * cancelled/finished and the lists changed */
    thrd_t workers[MAX_WORKERS];
    int nworkers;
    bool stopping;
#endif
} async = { .wake_fd = -1 };

/* ------------------------------------------------------------------ locks */

#ifdef FDK_HAVE_THREADS

static once_flag async_once = ONCE_FLAG_INIT;

static void async_init(void)
{
    mtx_init(&async.lock, mtx_plain);
    cnd_init(&async.work_cnd);
    cnd_init(&async.done_cnd);
}

static void async_enter(void)
{
    call_once(&async_once, async_init);
}

static void lock(void)
{
    mtx_lock(&async.lock);
}

static void unlock(void)
{
    mtx_unlock(&async.lock);
}

#else /* no threads: everything runs on the calling thread */

static void async_enter(void)
{
}

static void lock(void)
{
}

static void unlock(void)
{
}

#endif

/* ------------------------------------------------------------- job lists */

/* enqueue is the pool's: without <threads.h> jobs run inline in
 * fdk_job_run() and never sit in the queue, so the no-threads build
 * (Makefile.mingw without threads.h) would warn it unused under -Werror */
#ifdef FDK_HAVE_THREADS
static void enqueue(struct fdk_job *job) /* lock held */
{
    job->qnext = NULL;
    if (async.queue_tail)
        async.queue_tail->qnext = job;
    else
        async.queue_head = job;
    async.queue_tail = job;
}
#endif

static bool dequeue(struct fdk_job *job) /* lock held; false when absent */
{
    struct fdk_job *prev = NULL;
    for (struct fdk_job *j = async.queue_head; j; prev = j, j = j->qnext) {
        if (j != job)
            continue;
        if (prev)
            prev->qnext = j->qnext;
        else
            async.queue_head = j->qnext;
        if (!j->qnext)
            async.queue_tail = prev;
        return true;
    }
    return false;
}

static void complete(struct fdk_job *job) /* lock held */
{
    job->cnext = NULL;
    if (async.done_tail)
        async.done_tail->cnext = job;
    else
        async.done_head = job;
    async.done_tail = job;
}

static bool uncomplete(struct fdk_job *job) /* lock held; false when absent */
{
    struct fdk_job *prev = NULL;
    for (struct fdk_job *j = async.done_head; j; prev = j, j = j->cnext) {
        if (j != job)
            continue;
        if (prev)
            prev->cnext = j->cnext;
        else
            async.done_head = j->cnext;
        if (!j->cnext)
            async.done_tail = prev;
        return true;
    }
    return false;
}

static void free_queue(struct fdk_job *list)
{
    while (list) {
        struct fdk_job *next = list->qnext;
        free(list);
        list = next;
    }
}

/* One byte tells the backend's poll that a completion is waiting; the
 * pipe is non-blocking, and EAGAIN only means a wake is pending already.
 * Only the workers call it — the no-threads build (Makefile.mingw)
 * would warn it unused under -Werror. */
#ifdef FDK_HAVE_THREADS
static void wake(void)
{
    int fd = atomic_load(&async.wake_fd);
    if (fd < 0)
        return;
    char b = 0;
    if (write(fd, &b, 1) < 0) {
        /* nothing to do: the reader is either about to drain the pipe
         * or will poll again on its own */
    }
}
#endif

/* --------------------------------------------------------------- the pool */

#ifdef FDK_HAVE_THREADS

static int worker_main(void *arg)
{
    (void)arg;
    lock();
    for (;;) {
        while (!async.queue_head && !async.stopping)
            cnd_wait(&async.work_cnd, &async.lock);
        if (!async.queue_head)
            break; /* stopping with an empty queue: exit */
        struct fdk_job *job = async.queue_head;
        dequeue(job);
        async.queued--;
        async.running++;
        job->state = RUNNING;
        job->worker = thrd_current();
        unlock();

        job->fn(job->user);

        lock();
        async.running--;
        job->state = FINISHED;
        complete(job);
        cnd_broadcast(&async.done_cnd);
        unlock();
        wake();
        lock();
    }
    unlock();
    return 0;
}

/* Start the pool with max(1, min(4, CPUs - 1)) workers; one is kept
 * free for the main thread. Called with the lock held; false (error
 * set) when not a single worker could be created. */
static bool pool_start(void)
{
    if (async.nworkers > 0)
        return true;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    int n = (cpus > 0 ? (int)cpus - 1 : 0);
    if (n > MAX_WORKERS)
        n = MAX_WORKERS;
    if (n < 1)
        n = 1;
    while (async.nworkers < n) {
        thrd_t t;
        if (thrd_create(&t, worker_main, NULL) != thrd_success)
            break;
        async.workers[async.nworkers++] = t;
    }
    if (async.nworkers == 0) {
        fdk__set_error("fdk_job_run: cannot create a worker thread (%s)",
                       strerror(errno));
        return false;
    }
    return true;
}

#endif

/* ------------------------------------------------------------------ jobs */

/*
 * Queue fn(user) for a worker thread. Once the work finished, done (when
 * not NULL) runs on the thread that calls fdk_async_poll() — the main
 * thread of an event loop, because fdk_wait_event() and fdk_next_event()
 * poll before they touch the platform.
 *
 * Ownership: FDK frees the job right after its done callback returned, so
 * the handle must not be used afterwards (and a callback must not call
 * fdk_job_free() on itself). A job with done == NULL is never freed by
 * FDK: release it with fdk_job_free() once fdk_job_finished() is true.
 * Returns NULL when nothing could be queued (see fdk_last_error()).
 */
fdk_job *fdk_job_run(fdk_job_fn fn, fdk_job_done_fn done, void *user)
{
    if (!fn) {
        fdk__set_error("fdk_job_run: fn is required");
        return NULL;
    }
    struct fdk_job *job = calloc(1, sizeof(*job));
    if (!job) {
        fdk__set_error("fdk_job_run: out of memory");
        return NULL;
    }
    job->fn = fn;
    job->done = done;
    job->user = user;

    async_enter();
#ifdef FDK_HAVE_THREADS
    lock();
    if (!pool_start()) {
        unlock();
        free(job);
        return NULL;
    }
    job->state = QUEUED;
    enqueue(job);
    async.queued++;
    cnd_signal(&async.work_cnd);
    unlock();
#else
    /* no threads: the work runs here and now, the callback still comes
     * from fdk_async_poll() so the callback contract is unchanged */
    job->state = RUNNING;
    fn(user);
    lock();
    job->state = FINISHED;
    complete(job);
    unlock();
#endif
    return job;
}

/* Whether the work finished — not whether its callback ran: that is
 * fdk_async_poll()'s job. */
bool fdk_job_finished(const fdk_job *job)
{
    if (!job)
        return false;
    async_enter();
    lock();
    bool finished = job->state >= FINISHED;
    unlock();
    return finished;
}

/*
 * Cancel a job that has not started (true when it did) and free the
 * handle. A running job is waited for; its callback never runs after
 * this. A job whose callback already ran was freed by FDK: passing such
 * a handle is use-after-free by contract.
 */
bool fdk_job_free(fdk_job *job)
{
    if (!job)
        return false;
    async_enter();
    lock();
#ifdef FDK_HAVE_THREADS
    if (job->state == RUNNING && thrd_equal(job->worker, thrd_current())) {
        unlock(); /* a job freeing itself could never be waited for */
        return false;
    }
    while (job->state == RUNNING)
        cnd_wait(&async.done_cnd, &async.lock);
#endif
    bool cancelled = false;
    if (job->state == QUEUED) {
        dequeue(job);
        async.queued--;
        cancelled = true;
    } else if (job->state == FINISHED) {
        uncomplete(job); /* drop the queued callback */
    } else {
        unlock(); /* CALLING: its callback is running, FDK frees it */
        return false;
    }
    unlock();
    free(job);
    return cancelled;
}

/* ---------------------------------------------------------------- timers */

/* Lock held: a free id >= 1, never one that is still in use (so a stale
 * id cannot cancel a new timer). */
static int timer_new_id(void)
{
    for (;;) {
        async.next_timer_id = (async.next_timer_id <= 0 ||
                               async.next_timer_id == INT_MAX)
                                  ? 1
                                  : async.next_timer_id + 1;
        bool used = false;
        for (const timer *t = async.timers; t; t = t->next)
            used = used || t->id == async.next_timer_id;
        if (!used)
            return async.next_timer_id;
    }
}

static void timer_insert(timer *t) /* lock held */
{
    timer **p = &async.timers;
    while (*p && (*p)->due <= t->due)
        p = &(*p)->next;
    t->next = *p;
    *p = t;
}

static fdk_timer timer_add(int delay_ms, int interval_ms, void (*fn)(void *user),
                           void *user)
{
    if (!fn) {
        fdk__set_error("fdk_timer: fn is required");
        return FDK_TIMER_NONE;
    }
    timer *t = calloc(1, sizeof(*t));
    if (!t) {
        fdk__set_error("fdk_timer: out of memory");
        return FDK_TIMER_NONE;
    }
    t->fn = fn;
    t->user = user;
    t->interval_ms = interval_ms;
    t->due = fdk_time_ms() + (uint64_t)(delay_ms < 0 ? 0 : delay_ms);
    async_enter();
    lock();
    t->id = timer_new_id();
    timer_insert(t);
    unlock();
    return t->id;
}

/* Fire once, delay_ms from now (0 = on the next poll). */
fdk_timer fdk_timer_after(int delay_ms, void (*fn)(void *user), void *user)
{
    return timer_add(delay_ms, 0, fn, user);
}

/* Fire every interval_ms (at least 1: the first fire is one interval
 * from now). Missed beats are skipped, never replayed in a burst. */
fdk_timer fdk_timer_every(int interval_ms, void (*fn)(void *user), void *user)
{
    int iv = interval_ms < 1 ? 1 : interval_ms;
    return timer_add(iv, iv, fn, user);
}

/* Unknown ids (an expired one-shot, FDK_TIMER_NONE) are ignored. A
 * timer may cancel itself from its own callback. */
void fdk_timer_cancel(fdk_timer id)
{
    if (id <= 0)
        return;
    async_enter();
    lock();
    for (timer **p = &async.timers; *p; p = &(*p)->next) {
        timer *t = *p;
        if (t->id != id)
            continue;
        if (t->firing)
            t->dead = true; /* fdk_async_poll() unlinks it afterwards */
        else {
            *p = t->next;
            free(t);
        }
        break;
    }
    unlock();
}

/* Lock held: the earliest due time of the list as a timeout. */
static int next_due(uint64_t now)
{
    timer *t = async.timers;
    if (!t)
        return -1;
    if (t->due <= now)
        return 0;
    uint64_t left = t->due - now;
    return left > INT32_MAX ? INT32_MAX : (int)left;
}

/* ----------------------------------------------------------------- poll */

/*
 * Run the due timers (earliest first) and then the finished jobs'
 * callbacks (completion order) on the calling thread; returns how many
 * ran. Nothing here blocks: this is what an event loop calls between
 * waits.
 */
int fdk_async_poll(void)
{
    int ran = 0;
    async_enter();

    /* The loop measures against the time the poll started: a repeating
     * timer always lands after it, so the loop ends even when the
     * callbacks took longer than the interval. */
    uint64_t now = fdk_time_ms();
    for (;;) {
        timer *t;
        lock();
        /* a timer that is firing belongs to an outer poll (a callback
         * called us): leave it alone */
        for (t = async.timers; t && t->due <= now; t = t->next)
            if (!t->firing)
                break;
        if (!t || t->due > now) {
            unlock();
            break;
        }
        t->firing = true;
        unlock();

        t->fn(t->user);
        ran++;

        lock();
        t->firing = false;
        if (t->dead) {
            /* cancelled from its own callback: fall through to free */
        } else if (t->interval_ms > 0) {
            /* reschedule from the due time, skipping every beat missed
             * while the main thread was busy */
            while (t->due <= now)
                t->due += (uint64_t)t->interval_ms;
            for (timer **p = &async.timers; *p; p = &(*p)->next) {
                if (*p == t) {
                    *p = t->next;
                    break;
                }
            }
            timer_insert(t);
            unlock();
            continue;
        }
        for (timer **p = &async.timers; *p; p = &(*p)->next) {
            if (*p == t) {
                *p = t->next;
                break;
            }
        }
        unlock();
        free(t);
    }

    /* Detach the completions first: the callbacks may queue jobs (a
     * chain) or cancel timers, none of which may see a half-run list. */
    lock();
    struct fdk_job *list = async.done_head;
    async.done_head = async.done_tail = NULL;
    unlock();
    while (list) {
        struct fdk_job *job = list;
        list = job->cnext;
        if (!job->done)
            continue; /* the caller frees it (see fdk_job_run) */
        job->state = CALLING;
        job->done(job->user);
        free(job);
        ran++;
    }
    return ran;
}

/*
 * Block until no job is queued or running, at most timeout_ms (< 0: no
 * limit). Polls on the way, so due timers and finished callbacks run
 * here too; a wait ends early whenever a job finishes.
 */
void fdk_async_wait_all(int timeout_ms)
{
    async_enter();
    /* the deadline is the pool's: without threads jobs run inline and
     * nothing is ever pending here (the branch below returns), so the
     * no-threads build would warn the variable unused under -Werror */
#ifdef FDK_HAVE_THREADS
    uint64_t deadline = timeout_ms < 0
                            ? UINT64_MAX
                            : fdk_time_ms() + (uint64_t)timeout_ms;
#endif
    for (;;) {
        fdk_async_poll();
        lock();
        /* A worker can finish between poll and lock. Its callback
         * still needs dispatch, and may itself enqueue more work. */
        if (async.done_head) {
            unlock();
            continue;
        }
        if (async.queued == 0 && async.running == 0) {
            unlock();
            return;
        }
#ifdef FDK_HAVE_THREADS
        uint64_t now = fdk_time_ms();
        if (now >= deadline) {
            unlock();
            return;
        }
        /* Wait for the next completion, but never past the next timer
         * (the poll above has to run it) and never long: cnd_timedwait
         * takes wall-clock time, which may jump. */
        uint64_t wait = deadline - now;
        int due = next_due(now);
        if (due >= 0 && (uint64_t)due < wait)
            wait = (uint64_t)due;
        if (wait > 20)
            wait = 20;
        struct timespec ts = { 0, 0 };
        if (timespec_get(&ts, TIME_UTC) == TIME_UTC) {
            ts.tv_sec += (time_t)(wait / 1000);
            ts.tv_nsec += (long)(wait % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            cnd_timedwait(&async.done_cnd, &async.lock, &ts);
            unlock();
        } else {
            unlock();
            thrd_sleep(&(struct timespec){ .tv_nsec = (long)wait * 1000000L },
                       NULL);
        }
#else
        /* jobs run inside fdk_job_run(): nothing is ever pending here,
         * and no worker will ever be waited on for timeout_ms */
        (void)timeout_ms;
        unlock();
        return;
#endif
    }
}

/* ------------------------------------------------------- core's queries */

int fdk__async_next_due(void)
{
    async_enter();
    lock();
    int due = async.timers ? next_due(fdk_time_ms()) : -1;
    unlock();
    return due;
}

bool fdk__async_busy(void)
{
    async_enter();
    lock();
    bool busy = async.queued > 0 || async.running > 0;
    unlock();
    return busy;
}

void fdk__async_set_wake_fd(int fd)
{
    atomic_store(&async.wake_fd, fd);
}

void fdk__async_shutdown(void)
{
    async_enter();
    lock();
    /* queued jobs are dropped, never run */
    struct fdk_job *queued = async.queue_head;
    async.queue_head = async.queue_tail = NULL;
    async.queued = 0;
    while (async.timers) {
        timer *t = async.timers;
        async.timers = t->next;
        free(t);
    }
#ifdef FDK_HAVE_THREADS
    async.stopping = true;
    cnd_broadcast(&async.work_cnd);
    int n = async.nworkers;
    unlock();
    for (int i = 0; i < n; i++)
        thrd_join(async.workers[i], NULL);
    lock();
    async.nworkers = 0;
    async.stopping = false; /* a later fdk_job_run() starts a new pool */
#endif
    /* whatever finished meanwhile (or was waiting) never runs; this
     * list is chained through cnext, the queue through qnext. A posted
     * payload with a release function is given back, so nothing that
     * was waiting for the main thread is leaked. */
    while (async.done_head) {
        struct fdk_job *next = async.done_head->cnext;
        if (async.done_head->release)
            async.done_head->release(async.done_head->user);
        free(async.done_head);
        async.done_head = next;
    }
    async.done_tail = NULL;
    async.running = 0;
    atomic_store(&async.wake_fd, -1);
    unlock();
    free_queue(queued);
}

bool fdk__post_release(void (*fn)(void *), void (*release)(void *), void *user)
{
    if (!fn) return false;
    struct fdk_job *job = calloc(1, sizeof *job);
    if (!job) return false;
    job->done = fn;
    job->user = user;
    job->release = release;
    job->state = FINISHED;
    async_enter();
    lock();
    complete(job);
#ifdef FDK_HAVE_THREADS
    cnd_broadcast(&async.done_cnd);
    wake();
#endif
    unlock();
    return true;
}

bool fdk__post_session_release(unsigned long session, void (*fn)(void *),
                               void (*release)(void *), void *user)
{
    if (!fn) return false;
    struct fdk_job *job = calloc(1, sizeof *job);
    if (!job) return false;
    job->done = fn;
    job->user = user;
    job->release = release;
    job->state = FINISHED;
    async_enter();
    lock();
    /* fdk_shutdown() advances the session id before it takes this lock
     * to drain the completion list, so a post that passes this check is
     * either drained by that shutdown or belongs to a live session. */
    if (fdk__session_id() != session) {
        unlock();
        free(job);
        return false;
    }
    complete(job);
#ifdef FDK_HAVE_THREADS
    cnd_broadcast(&async.done_cnd);
    wake();
#endif
    unlock();
    return true;
}

bool fdk_post(void (*fn)(void *), void *user)
{
    return fdk__post_release(fn, NULL, user);
}


/* -------------------------------------------------------------- futures */

/* The completion handshake lives in a separately refcounted block
 * so a waiting thread never reads flags of a future the polling
 * thread just freed: the future holds one sync reference, each
 * waiter one more, and the block frees itself at zero. */
typedef struct future_sync {
    _Atomic int refs;
    _Atomic bool work_done;   /* the work returned (or was skipped) */
    _Atomic bool finished;    /* the completion callback ran */
#ifdef FDK_HAVE_THREADS
    mtx_t m;
    cnd_t c;
#endif
} future_sync;

static future_sync *sync_new(void)
{
    future_sync *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    atomic_init(&s->refs, 1);
    atomic_init(&s->work_done, false);
    atomic_init(&s->finished, false);
#ifdef FDK_HAVE_THREADS
    mtx_init(&s->m, mtx_plain);
    cnd_init(&s->c);
#endif
    return s;
}

static void sync_ref(future_sync *s)
{
    atomic_fetch_add(&s->refs, 1);
}

static void sync_unref(future_sync *s)
{
    if (atomic_fetch_sub(&s->refs, 1) == 1) {
#ifdef FDK_HAVE_THREADS
        mtx_destroy(&s->m);
        cnd_destroy(&s->c);
#endif
        free(s);
    }
}

static void sync_set(future_sync *s, _Atomic bool *flag)
{
    atomic_store(flag, true);
#ifdef FDK_HAVE_THREADS
    mtx_lock(&s->m);
    cnd_broadcast(&s->c);
    mtx_unlock(&s->m);
#else
    (void)s;  /* no waiters can exist without threads */
#endif
}

typedef struct future_listener {
    void (*fn)(void *user);
    void *user;
    struct future_listener *next;
} future_listener;

struct fdk_future {
    fdk_future_work_fn work;
    void *work_user;
    fdk_future_done_fn on_done;
    void *done_user;
    bool free_result;         /* FDK frees an untaken result (maps) */
    bool manual;              /* no on_done: fdk_future_free owns it */
    _Atomic bool cancel;
    _Atomic double progress;
    _Atomic void *result;
    future_sync *sync;
    struct fdk_job *job;      /* run futures; NULL for map/after */
    future_listener *listeners; /* fdk_future_after; polling thread */
};

static void future_finish(fdk_future *f);  /* below */

/* the pool's done callback for a run future: the polling thread */
static void future_done(void *user)
{
    future_finish((fdk_future *)user);
}

/* the pool's worker function for a run future */
static void future_work(void *user)
{
    fdk_future *f = user;
    if (!atomic_load(&f->cancel)) {
        void *r = f->work(f->work_user, f);
        atomic_store(&f->result, r);
    }
    sync_set(f->sync, &f->sync->work_done);
}

fdk_future *fdk_future_run(fdk_future_work_fn work, void *user,
                           fdk_future_done_fn on_done, void *done_user)
{
    if (!work) {
        fdk__set_error("fdk_future_run: work is required");
        return NULL;
    }
    fdk_future *f = calloc(1, sizeof(*f));
    if (!f) {
        fdk__set_error("fdk_future_run: out of memory");
        return NULL;
    }
    f->sync = sync_new();
    if (!f->sync) {
        free(f);
        fdk__set_error("fdk_future_run: out of memory");
        return NULL;
    }
    f->work = work;
    f->work_user = user;
    f->on_done = on_done;
    f->done_user = done_user;
    f->manual = on_done == NULL;
    atomic_init(&f->cancel, false);
    atomic_init(&f->progress, 0.0);
    atomic_init(&f->result, NULL);
    f->job = fdk_job_run(future_work, future_done, f);
    if (!f->job) {
        sync_unref(f->sync);
        free(f);
        return NULL;
    }
    return f;
}

void fdk_future_request_cancel(fdk_future *f)
{
    if (f)
        atomic_store(&f->cancel, true);
}

bool fdk_future_cancelled(const fdk_future *f)
{
    return f && atomic_load(&f->cancel);
}

void fdk_future_set_progress(fdk_future *f, double progress)
{
    if (!f)
        return;
    if (progress < 0.0)
        progress = 0.0;
    if (progress > 1.0)
        progress = 1.0;
    atomic_store(&f->progress, progress);
}

double fdk_future_progress(const fdk_future *f)
{
    return f ? atomic_load(&f->progress) : 0.0;
}

void *fdk_future_take_result(fdk_future *f)
{
    if (!f)
        return NULL;
    return atomic_exchange(&f->result, (void *)NULL);
}

int fdk_future_wait(fdk_future *f)
{
    if (!f) {
        fdk__set_error("fdk_future_wait: bad argument");
        return -1;
    }
    future_sync *s = f->sync;
    sync_ref(s);
    while (!atomic_load(&s->finished)) {
        /* drive the completions here (the polling thread); another
         * thread's finish broadcasts below */
        fdk_async_poll();
        if (atomic_load(&s->finished))
            break;
#ifdef FDK_HAVE_THREADS
        mtx_lock(&s->m);
        if (!atomic_load(&s->finished)) {
            struct timespec ts;
            timespec_get(&ts, TIME_UTC);
            ts.tv_nsec += 20 * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            cnd_timedwait(&s->c, &s->m, &ts);
        }
        mtx_unlock(&s->m);
#else
        break;  /* inline work: the poll above finished it */
#endif
    }
    sync_unref(s);
    return 0;
}

/* the completion: on_done, then the fdk_future_after listeners,
 * then the result policy and the release. Polling thread only. */
static void future_finish(fdk_future *f)
{
    sync_set(f->sync, &f->sync->work_done);
    sync_set(f->sync, &f->sync->finished);
    if (f->on_done)
        f->on_done(f, f->done_user);
    future_listener *l = f->listeners;
    f->listeners = NULL;
    while (l) {
        future_listener *next = l->next;
        void (*fn)(void *) = l->fn;
        void *user = l->user;
        free(l);
        if (fn)
            fn(user);
        l = next;
    }
    if (f->free_result) {
        void *r = atomic_exchange(&f->result, (void *)NULL);
        free(r);  /* the array FDK allocated; the contents are the
                   * app's */
    }
    sync_unref(f->sync);
    if (!f->manual)
        free(f);  /* the on_done path: FDK owns the handle */
}

void fdk_future_free(fdk_future *f)
{
    if (!f)
        return;
    /* only manual futures (on_done == NULL) are app-owned */
    future_sync *s = f->sync;
    sync_ref(s);
    while (!atomic_load(&s->finished)) {
        fdk_async_poll();
        if (atomic_load(&s->finished))
            break;
#ifdef FDK_HAVE_THREADS
        mtx_lock(&s->m);
        if (!atomic_load(&s->finished)) {
            struct timespec ts;
            timespec_get(&ts, TIME_UTC);
            ts.tv_nsec += 20 * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            cnd_timedwait(&s->c, &s->m, &ts);
        }
        mtx_unlock(&s->m);
#else
        break;
#endif
    }
    sync_unref(s);
    sync_unref(f->sync);  /* the future's own reference */
    free(f);
}

/* --------------------------------------------------- dependent futures */

typedef struct {
    fdk_future *outer;
    _Atomic int remaining;
} after_state;

static void after_dep_done(void *user)
{
    after_state *st = user;
    if (atomic_fetch_sub(&st->remaining, 1) == 1) {
        future_finish(st->outer);
        free(st);
    }
}

fdk_future *fdk_future_after(fdk_future **deps, int n_deps,
                             fdk_future_done_fn on_done, void *done_user)
{
    if (!deps || n_deps < 0 || (n_deps > 0 && !deps[0] && false)) {
        fdk__set_error("fdk_future_after: bad argument");
        return NULL;
    }
    after_state *st = calloc(1, sizeof(*st));
    if (!st) {
        fdk__set_error("fdk_future_after: out of memory");
        return NULL;
    }
    fdk_future *outer = calloc(1, sizeof(*outer));
    if (!outer) {
        free(st);
        fdk__set_error("fdk_future_after: out of memory");
        return NULL;
    }
    outer->sync = sync_new();
    if (!outer->sync) {
        free(st);
        free(outer);
        fdk__set_error("fdk_future_after: out of memory");
        return NULL;
    }
    atomic_init(&outer->cancel, false);
    atomic_init(&outer->progress, 0.0);
    atomic_init(&outer->result, NULL);
    outer->on_done = on_done;
    outer->done_user = done_user;
    outer->manual = on_done == NULL;
    atomic_init(&st->remaining, 0);
    st->outer = outer;

    int live = 0;
    for (int i = 0; i < n_deps; i++) {
        fdk_future *dep = deps[i];
        if (!dep)
            continue;
        if (atomic_load(&dep->sync->finished)) {
            fdk__set_error("fdk_future_after: every dep must still "
                           "be pending");
            free(st);
            sync_unref(outer->sync);
            free(outer);
            return NULL;
        }
        future_listener *l = calloc(1, sizeof(*l));
        if (!l)
            continue;  /* counted below only when linked */
        l->fn = after_dep_done;
        l->user = st;
        l->next = dep->listeners;
        dep->listeners = l;
        live++;
    }
    atomic_store(&st->remaining, live);
    if (live == 0) {
        /* nothing to wait for: complete right away (the poll or a
         * later wait will notice) — finish now, on this thread. A
         * future with an on_done is not manual, so future_finish
         * FREES it: read manual first, never after the finish */
        bool manual = outer->manual;
        future_finish(outer);
        free(st);
        return manual ? outer : NULL;
    }
    return outer;
}

/* ----------------------------------------------------- map and reduce */

typedef struct {
    fdk_future *outer;
    void **items;
    int n;
    fdk_map_fn map_fn;
    fdk_reduce_fn reduce_fn;  /* NULL = map only */
    void *seed;
    void *user;
    void **results;
    _Atomic int next_index;   /* the work-stealing cursor */
    _Atomic int jobs_left;    /* polled completions still expected */
} map_state;

static void map_job(void *user)  /* a worker */
{
    map_state *m = user;
    for (;;) {
        int i = atomic_fetch_add(&m->next_index, 1);
        if (i >= m->n)
            break;
        if (atomic_load(&m->outer->cancel)) {
            /* cancellation drops the un-started items: the slot
             * stays NULL, reduce still runs over the array */
            continue;
        }
        m->results[i] = m->map_fn(m->items[i], i, m->user);
        fdk_future_set_progress(m->outer, 0.0);  /* recompute below */
    }
}

static void map_progress(map_state *m)
{
    int done = 0;
    for (int i = 0; i < m->n; i++)
        done += m->results[i] != NULL;
    fdk_future_set_progress(m->outer, m->n ? (double)done / m->n : 1.0);
}

static void map_finish(map_state *m)  /* the polling thread, once */
{
    /* reduce (a map-only future keeps the array as its result) */
    if (m->reduce_fn) {
        void *acc = m->seed;
        for (int i = 0; i < m->n; i++)
            acc = m->reduce_fn(acc, m->results[i], i, m->user);
        atomic_store(&m->outer->result, acc);
        for (int i = 0; i < m->n; i++)
            m->results[i] = NULL;  /* contents are the app's */
        free(m->results);
        m->results = NULL;
    } else {
        atomic_store(&m->outer->result, (void *)m->results);
        m->outer->free_result = true;
    }
    future_finish(m->outer);
    free(m);
}

static void map_job_done(void *user)  /* the polling thread */
{
    map_state *m = user;
    map_progress(m);
    if (atomic_fetch_sub(&m->jobs_left, 1) == 1)
        map_finish(m);
}

/* the creation slot's release, posted so it can only run after
 * map_common returned the handle: the workers may have finished
 * every job while the creation loop was still running */
static void map_release(void *user)
{
    map_state *m = user;
    if (atomic_fetch_sub(&m->jobs_left, 1) == 1)
        map_finish(m);
}

static fdk_future *map_common(void **items, int n, fdk_map_fn map_fn,
                              fdk_reduce_fn reduce_fn, void *seed,
                              void *user, fdk_future_done_fn on_done,
                              void *done_user)
{
    if ((!items && n > 0) || (n > 0 && !map_fn) || n < 0 ||
        (n > 0 && !reduce_fn && false)) {
        fdk__set_error("fdk_future_map: bad argument");
        return NULL;
    }
    map_state *m = calloc(1, sizeof(*m));
    if (!m) {
        fdk__set_error("fdk_future_map: out of memory");
        return NULL;
    }
    fdk_future *outer = calloc(1, sizeof(*outer));
    if (!outer) {
        free(m);
        fdk__set_error("fdk_future_map: out of memory");
        return NULL;
    }
    outer->sync = sync_new();
    if (!outer->sync) {
        free(m);
        free(outer);
        fdk__set_error("fdk_future_map: out of memory");
        return NULL;
    }
    atomic_init(&outer->cancel, false);
    atomic_init(&outer->progress, 0.0);
    atomic_init(&outer->result, NULL);
    outer->on_done = on_done;
    outer->done_user = done_user;
    outer->manual = on_done == NULL;
    m->outer = outer;
    m->items = items;
    m->n = n;
    m->map_fn = map_fn;
    m->reduce_fn = reduce_fn;
    m->seed = seed;
    m->user = user;
    m->results = calloc(n > 0 ? (size_t)n : 1, sizeof(void *));
    if (!m->results) {
        sync_unref(outer->sync);
        free(outer);
        free(m);
        fdk__set_error("fdk_future_map: out of memory");
        return NULL;
    }
    atomic_init(&m->next_index, 0);
    /* a few steal-jobs, not one per item: the pool is small and
     * the cursor shares the items out. One EXTRA slot belongs to
     * the creation itself: a worker can run and complete every
     * job while the loop below is still enqueueing them, so m may
     * only die after the release below — which fdk_post() defers
     * past the return. */
    int n_jobs = n < 1 ? 1 : (n < 8 ? n : 8);
    atomic_init(&m->jobs_left, n_jobs + 1);
    for (int i = 0; i < n_jobs; i++) {
        if (!fdk_job_run(map_job, map_job_done, m))
            atomic_fetch_sub(&m->jobs_left, 1);  /* it never runs */
    }
    if (!fdk_post(map_release, m)) {
        /* OOM: finish honestly, then fail the creation. The
         * outstanding jobs' callbacks still reference m, so it is
         * leaked, not freed — valid memory, no use-after-free.
         * future_finish frees a non-manual future: read manual
         * first, never after the finish */
        bool manual = outer->manual;
        future_finish(outer);
        return manual ? outer : NULL;
    }
    return outer;
}

fdk_future *fdk_future_map_reduce(void **items, int n, fdk_map_fn map_fn,
                                  fdk_reduce_fn reduce_fn, void *seed,
                                  void *user, fdk_future_done_fn on_done,
                                  void *done_user)
{
    return map_common(items, n, map_fn, reduce_fn, seed, user, on_done,
                      done_user);
}

fdk_future *fdk_future_map(void **items, int n, fdk_map_fn map_fn,
                           void *user, fdk_future_done_fn on_done,
                           void *done_user)
{
    return map_common(items, n, map_fn, NULL, NULL, user, on_done,
                      done_user);
}
