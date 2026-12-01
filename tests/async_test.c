/*
 * FDK async test — jobs, timers and the event-loop wake path.
 *
 * Compiled and run by tests/selftest.py against libfdk.a, once under
 * Xvfb (X11 backend) and once against the mock Wayland compositor: the
 * backend comes from the environment (DISPLAY / WAYLAND_DISPLAY), as
 * fdk_wait_event() needs one. A window is created but never presented
 * so both backends run the very same code; every event that arrives is
 * drained before a timed wait. Jobs' handles are never touched after
 * their callback ran (FDK freed them), as fdk_job_run() documents.
 * Callbacks that queue no event of their own make the wait return a
 * tick: that is what keeps a drawing loop alive on a timer.
 */
#include <fdk/fdk.h>
#include <stdatomic.h>
#include <stdio.h>
#include <threads.h>
#include <time.h>

static int fails;
static thrd_t main_tid;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("async: FAILED at %s:%d: %s\n", __FILE__, __LINE__,    \
                   #cond);                                                \
            fails++;                                                      \
            return;                                                       \
        }                                                                 \
    } while (0)

static uint64_t now_ms(void)
{
    return fdk_time_ms();
}

static void sleep_ms(int ms)
{
    struct timespec ts = { .tv_sec = ms / 1000,
                           .tv_nsec = (long)(ms % 1000) * 1000000L };
    thrd_sleep(&ts, NULL);
}

static void drain_events(void)
{
    fdk_event ev;
    while (fdk_next_event(&ev)) {
    }
}

/* Waits for the tick that reports the callbacks of one wait; whatever
 * else arrives on the way is ignored. Returns how long it took, or
 * UINT64_MAX when none came within the budget. */
static uint64_t wait_tick(int ms)
{
    uint64_t t0 = now_ms();
    for (;;) {
        fdk_event ev;
        uint64_t left = t0 + (uint64_t)ms - now_ms();
        if (!fdk_wait_event(&ev, left > INT32_MAX ? INT32_MAX : (int)left))
            return UINT64_MAX;
        if (ev.type == FDK_EVENT_TICK)
            return now_ms() - t0;
    }
}

/* ------------------------------------------------------------- 200 jobs */

enum { N = 200 };

struct J {
    int idx;
    thrd_t worker;
};

static struct J jobs[N];
static fdk_job *handles[N];
static _Atomic int counter, gate[N], wrong_thread, same_thread, cb_count;
static int cb_order[N];

/* The work finishes only once the main thread let it: the completion
 * order is then exactly 0..N-1 on any number of workers. */
static void work(void *user)
{
    struct J *j = user;
    j->worker = thrd_current();
    while (!atomic_load(&gate[j->idx]))
        thrd_yield();
    atomic_fetch_add(&counter, 1);
}

static void done(void *user)
{
    struct J *j = user;
    thrd_t me = thrd_current();
    if (!thrd_equal(me, main_tid))
        atomic_fetch_add(&wrong_thread, 1);
    if (thrd_equal(me, j->worker))
        atomic_fetch_add(&same_thread, 1);
    cb_order[atomic_fetch_add(&cb_count, 1)] = j->idx;
}

static void test_jobs(void)
{
    atomic_store(&gate[0], 1);
    for (int i = 0; i < N; i++) {
        jobs[i].idx = i;
        handles[i] = fdk_job_run(work, done, &jobs[i]);
        CHECK(handles[i]);
    }
    for (int i = 0; i < N; i++) {
        while (!fdk_job_finished(handles[i]))
            thrd_yield();
        if (i + 1 < N)
            atomic_store(&gate[i + 1], 1);
    }
    CHECK(atomic_load(&counter) == N);
    CHECK(atomic_load(&cb_count) == 0); /* finished, callback not run yet */
    CHECK(fdk_async_poll() == N);
    for (int i = 0; i < N; i++)
        CHECK(cb_order[i] == i); /* completion order */
    CHECK(atomic_load(&wrong_thread) == 0);
    CHECK(atomic_load(&same_thread) == 0);
    CHECK(fdk_async_poll() == 0);
    /* FDK freed every handle when its callback ran: not one is used
     * from here on */
}

/* --------------------------------------------------- sleeping jobs */

struct S {
    int ms;
    uint64_t cb_time; /* when done ran (main thread only) */
    _Atomic int started, ran, cb;
};

static void sleep_work(void *user)
{
    struct S *s = user;
    atomic_store(&s->started, 1);
    sleep_ms(s->ms);
    atomic_store(&s->ran, 1);
}

static void s_done(void *user)
{
    struct S *s = user;
    s->cb_time = now_ms();
    atomic_fetch_add(&s->cb, 1);
}

static void wait_started(struct S *s)
{
    while (!atomic_load(&s->started))
        thrd_yield();
}

static void test_cancel(void)
{
    /* a running job: waited for, never cancelled, callback dropped */
    static struct S run = { .ms = 80 };
    fdk_job *h = fdk_job_run(sleep_work, s_done, &run);
    CHECK(h);
    wait_started(&run);
    uint64_t t0 = now_ms();
    CHECK(fdk_job_free(h) == false);
    CHECK(now_ms() - t0 >= 50); /* it did wait for the work */
    sleep_ms(100);
    CHECK(fdk_async_poll() == 0);
    CHECK(atomic_load(&run.cb) == 0);

    /* 64 sleeping jobs: all but the running one are still queued */
    static struct S q[64];
    fdk_job *qh[64];
    for (int i = 0; i < 64; i++) {
        q[i].ms = 5;
        qh[i] = fdk_job_run(sleep_work, s_done, &q[i]);
        CHECK(qh[i]);
    }
    CHECK(fdk_job_free(qh[63]) == true); /* queued: cancelled */
    CHECK(fdk_job_free(qh[40]) == true);
    fdk_async_wait_all(3000);
    int ran = 0, cb = 0;
    for (int i = 0; i < 64; i++) {
        ran += atomic_load(&q[i].ran);
        cb += atomic_load(&q[i].cb);
    }
    CHECK(ran == 62 && cb == 62);
    CHECK(atomic_load(&q[63].ran) == 0 && atomic_load(&q[63].cb) == 0);
    CHECK(atomic_load(&q[40].ran) == 0 && atomic_load(&q[40].cb) == 0);
    CHECK(fdk_async_poll() == 0);
}

static void test_finished(void)
{
    static struct S s = { .ms = 60 };
    fdk_job *h = fdk_job_run(sleep_work, s_done, &s);
    CHECK(h);
    wait_started(&s);
    CHECK(fdk_job_finished(h) == false);
    while (!fdk_job_finished(h))
        thrd_yield();
    CHECK(atomic_load(&s.cb) == 0); /* finished says nothing about done */
    CHECK(fdk_async_poll() == 1);
    CHECK(atomic_load(&s.cb) == 1);
    /* h is gone: FDK freed it after the callback */

    /* no callback: the handle stays until the caller frees it */
    static struct S s2 = { .ms = 20 };
    fdk_job *h2 = fdk_job_run(sleep_work, NULL, &s2);
    CHECK(h2);
    while (!fdk_job_finished(h2))
        thrd_yield();
    CHECK(fdk_async_poll() == 0);
    CHECK(fdk_job_finished(h2));
    CHECK(fdk_job_free(h2) == false);

    CHECK(fdk_job_run(NULL, s_done, &s) == NULL);
}

/* --------------------------------------------------------------- chain */

static atomic_int chain_seq;
static int chain_idx[6], chain_order[6];

static void chain_step(void *user)
{
    (void)user;
    sleep_ms(1);
}

static void chain_done(void *user);

static void chain_done(void *user)
{
    int k = *(int *)user;
    chain_order[atomic_fetch_add(&chain_seq, 1)] = k;
    if (k < 5)
        CHECK(fdk_job_run(chain_step, chain_done, &chain_idx[k + 1]));
}

static void test_chain(void)
{
    for (int i = 0; i < 6; i++)
        chain_idx[i] = i;
    CHECK(fdk_job_run(chain_step, chain_done, &chain_idx[0]));
    uint64_t deadline = now_ms() + 2000;
    while (atomic_load(&chain_seq) < 6 && now_ms() < deadline) {
        fdk_async_poll();
        sleep_ms(1);
    }
    CHECK(atomic_load(&chain_seq) == 6);
    for (int i = 0; i < 6; i++)
        CHECK(chain_order[i] == i);
    fdk_async_wait_all(1000);
    CHECK(fdk_async_poll() == 0);
}

/* -------------------------------------------------------------- timers */

static atomic_int fires;
static uint64_t fire_t[16];
static int fire_order[16];
static char log_order[16];
static int log_seq;
static fdk_timer repeat_id;

static void on_fire(void *user)
{
    int k = *(int *)user;
    int n = atomic_fetch_add(&fires, 1);
    if (n < 16) {
        fire_t[n] = now_ms();
        fire_order[n] = k;
    }
}

static void repeat_fire(void *user)
{
    (void)user;
    int n = atomic_fetch_add(&fires, 1);
    if (n < 16)
        fire_t[n] = now_ms();
    if (atomic_load(&fires) == 3)
        fdk_timer_cancel(repeat_id); /* from its own callback */
}

static void slow_fire(void *user)
{
    (void)user;
    atomic_fetch_add(&fires, 1);
    sleep_ms(25); /* longer than the 5 ms interval */
}

static void log_t(void *user)
{
    (void)user;
    log_order[log_seq++] = 'T';
}

static void log_j(void *user)
{
    (void)user;
    log_order[log_seq++] = 'J';
}

static void test_timers(void)
{
    CHECK(fdk_async_poll() == 0);
    fdk_timer_cancel(FDK_TIMER_NONE);
    fdk_timer_cancel(12345); /* unknown: ignored */
    CHECK(fdk_timer_after(10, NULL, NULL) == FDK_TIMER_NONE);

    /* one-shot: once, about 20 ms later */
    int k0 = 0;
    atomic_store(&fires, 0);
    fdk_timer id = fdk_timer_after(20, on_fire, &k0);
    CHECK(id >= 1);
    CHECK(fdk_async_poll() == 0);
    uint64_t t0 = now_ms();
    while (atomic_load(&fires) == 0 && now_ms() - t0 < 1000) {
        fdk_async_poll();
        sleep_ms(1);
    }
    CHECK(atomic_load(&fires) == 1);
    CHECK(fire_t[0] - t0 >= 18 && fire_t[0] - t0 <= 500);
    fdk_timer_cancel(id); /* expired: ignored */
    sleep_ms(30);
    CHECK(fdk_async_poll() == 0);
    CHECK(atomic_load(&fires) == 1);

    /* earliest first, whichever was created first */
    int k1 = 1, k2 = 2, k3 = 3;
    atomic_store(&fires, 0);
    fdk_timer a = fdk_timer_after(30, on_fire, &k1);
    fdk_timer b = fdk_timer_after(10, on_fire, &k2);
    fdk_timer c = fdk_timer_after(20, on_fire, &k3);
    CHECK(a >= 1 && b >= 1 && c >= 1 && a != b && b != c && a != c);
    sleep_ms(40);
    CHECK(fdk_async_poll() == 3);
    CHECK(atomic_load(&fires) == 3);
    CHECK(fire_order[0] == 2 && fire_order[1] == 3 && fire_order[2] == 1);

    /* repeating every 10 ms, cancelled by itself after 3 fires */
    atomic_store(&fires, 0);
    repeat_id = fdk_timer_every(10, repeat_fire, NULL);
    CHECK(repeat_id >= 1);
    t0 = now_ms();
    while (atomic_load(&fires) < 3 && now_ms() - t0 < 1000) {
        fdk_async_poll();
        sleep_ms(1);
    }
    CHECK(atomic_load(&fires) == 3);
    CHECK(fire_t[1] - fire_t[0] >= 8 && fire_t[2] - fire_t[1] >= 8);
    sleep_ms(50);
    CHECK(fdk_async_poll() == 0);
    CHECK(atomic_load(&fires) == 3);

    /* a callback slower than the interval: missed beats are skipped,
     * never replayed in a burst (every poll runs it at most once) */
    atomic_store(&fires, 0);
    fdk_timer slow = fdk_timer_every(5, slow_fire, NULL);
    t0 = now_ms();
    while (now_ms() - t0 < 100) {
        CHECK(fdk_async_poll() <= 1);
        if (atomic_load(&fires) == 0)
            sleep_ms(1);
    }
    fdk_timer_cancel(slow);
    CHECK(atomic_load(&fires) >= 3 && atomic_load(&fires) <= 8);

    /* timers run before the finished jobs' callbacks */
    static struct S s = { .ms = 10 };
    fdk_job *h = fdk_job_run(sleep_work, log_j, &s);
    CHECK(h);
    while (!fdk_job_finished(h))
        thrd_yield();
    log_seq = 0;
    CHECK(fdk_timer_after(0, log_t, NULL) >= 1);
    CHECK(fdk_async_poll() == 2);
    CHECK(log_seq == 2 && log_order[0] == 'T' && log_order[1] == 'J');
}

/* ------------------------------------------------------------ wait_all */

static void test_wait_all(void)
{
    static struct S s[8];
    for (int i = 0; i < 8; i++) {
        s[i].ms = 20;
        CHECK(fdk_job_run(sleep_work, s_done, &s[i]));
    }
    uint64_t t0 = now_ms();
    fdk_async_wait_all(3000);
    CHECK(now_ms() - t0 < 2000);
    int cb = 0;
    for (int i = 0; i < 8; i++)
        cb += atomic_load(&s[i].cb);
    CHECK(cb == 8);

    /* bounded by the timeout: the callback is still pending */
    static struct S longjob = { .ms = 150 };
    CHECK(fdk_job_run(sleep_work, s_done, &longjob));
    t0 = now_ms();
    fdk_async_wait_all(10);
    CHECK(now_ms() - t0 < 100);
    CHECK(atomic_load(&longjob.cb) == 0);
    fdk_async_wait_all(2000);
    CHECK(atomic_load(&longjob.cb) == 1);
}

/* ------------------------------------------------------ the event loop */

static atomic_int wake_fires;
static uint64_t wake_fire_t;

static void wake_timer(void *user)
{
    (void)user;
    wake_fire_t = now_ms();
    atomic_fetch_add(&wake_fires, 1);
}

static void close_timer(void *user)
{
    fdk_window_request_close(user); /* an event of the callback's own */
}

static void test_wait_event(fdk_window *win)
{
    fdk_event ev;
    uint64_t t0, dt;

    /* A job finishing on a worker interrupts the blocked poll through
     * the wake pipe: its callback runs on the main thread long before
     * the wait's own deadline, and the wait returns a tick — the
     * callback queued no event — instead of waiting for input. */
    drain_events();
    static struct S s = { .ms = 30 };
    CHECK(fdk_job_run(sleep_work, s_done, &s));
    t0 = now_ms();
    dt = wait_tick(500);
    CHECK(dt >= 25 && dt < 400);
    CHECK(atomic_load(&s.cb) == 1);
    CHECK(s.cb_time - t0 >= 25 && s.cb_time - t0 < 300);
    printf("async: wake: callback %llu ms after the wait began\n",
           (unsigned long long)(s.cb_time - t0));
    /* nothing is due any more: the next wait runs to its timeout */
    CHECK(!fdk_wait_event(&ev, 80));

    /* a due timer wakes the wait the same way, about when it is due */
    atomic_store(&wake_fires, 0);
    CHECK(fdk_timer_after(20, wake_timer, NULL) >= 1);
    t0 = now_ms();
    dt = wait_tick(200);
    CHECK(dt >= 15 && dt < 150);
    CHECK(atomic_load(&wake_fires) == 1);
    CHECK(wake_fire_t - t0 >= 15 && wake_fire_t - t0 < 80);
    CHECK(!fdk_wait_event(&ev, 80));

    /* a repeating timer paces the loop: one tick per fire, each wait
     * blocking until the next beat (cancelled by itself after 3) */
    atomic_store(&fires, 0);
    repeat_id = fdk_timer_every(10, repeat_fire, NULL);
    CHECK(repeat_id >= 1);
    t0 = now_ms();
    for (int i = 0; i < 3; i++) {
        dt = wait_tick(500);
        CHECK(dt < 400);
    }
    CHECK(atomic_load(&fires) == 3);
    CHECK(now_ms() - t0 >= 20 && now_ms() - t0 < 300);
    CHECK(!fdk_wait_event(&ev, 80));

    /* a callback that queues an event of its own: that event, and no
     * tick behind it */
    CHECK(fdk_timer_after(0, close_timer, win) >= 1);
    t0 = now_ms();
    CHECK(fdk_wait_event(&ev, 500));
    CHECK(ev.type == FDK_EVENT_WINDOW_CLOSE && ev.window == win);
    CHECK(now_ms() - t0 < 200);
    CHECK(!fdk_wait_event(&ev, 80));

    /* the non-blocking path reports the tick as well */
    atomic_store(&wake_fires, 0);
    CHECK(fdk_timer_after(0, wake_timer, NULL) >= 1);
    CHECK(fdk_next_event(&ev) && ev.type == FDK_EVENT_TICK);
    CHECK(ev.window == NULL);
    CHECK(atomic_load(&wake_fires) == 1);
    CHECK(!fdk_next_event(&ev));
}

int main(void)
{
    main_tid = thrd_current();
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        printf("async: fdk_init failed: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = { .width = 120, .height = 90, .title = "FDK async" };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        printf("async: no window: %s\n", fdk_last_error());
        return 1;
    }
    printf("async: backend %s\n", fdk_backend_name());
    drain_events();

    test_jobs();
    test_cancel();
    test_finished();
    test_chain();
    test_timers();
    test_wait_all();
    test_wait_event(win);

    fdk_window_destroy(win);
    fdk_shutdown();
    if (fails) {
        printf("async: %d FAILURES\n", fails);
        return 1;
    }
    printf("async: ok\n");
    return 0;
}
