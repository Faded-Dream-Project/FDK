/* threading.c — the roadmap's threading primitives (Phase 1):
 * mutexes, condition variables, once, and thread-local storage
 * slots, wrapped over C11 threads. In non-threaded builds (no
 * FDK_HAVE_THREADS) contention cannot exist: the wrappers succeed
 * immediately, once still runs exactly one time, and TLS is a
 * single global slot per key — the semantics hold, the parallelism
 * does not. Foundation: no fdk_init, no backend.
 */

#include <stdlib.h>
#include <string.h>

#include "fdk_internal.h"

#ifdef FDK_HAVE_THREADS
#include <threads.h>
#endif

/* --------------------------------------------------------------- mutex */

struct fdk_mutex {
#ifdef FDK_HAVE_THREADS
    mtx_t m;
#endif
};

fdk_mutex *fdk_mutex_new(void)
{
    fdk_mutex *m = calloc(1, sizeof(*m));
    if (!m) {
        fdk__set_error("fdk_mutex_new: out of memory");
        return NULL;
    }
#ifdef FDK_HAVE_THREADS
    if (mtx_init(&m->m, mtx_plain) != thrd_success) {
        free(m);
        fdk__set_error("fdk_mutex_new: mutex init failed");
        return NULL;
    }
#endif
    return m;
}

void fdk_mutex_lock(fdk_mutex *m)
{
#ifdef FDK_HAVE_THREADS
    if (m)
        mtx_lock(&m->m);
#else
    (void)m;
#endif
}

bool fdk_mutex_try_lock(fdk_mutex *m)
{
#ifdef FDK_HAVE_THREADS
    return m && mtx_trylock(&m->m) == thrd_success;
#else
    return m != NULL;
#endif
}

void fdk_mutex_unlock(fdk_mutex *m)
{
#ifdef FDK_HAVE_THREADS
    if (m)
        mtx_unlock(&m->m);
#else
    (void)m;
#endif
}

void fdk_mutex_free(fdk_mutex *m)
{
    if (!m)
        return;
#ifdef FDK_HAVE_THREADS
    mtx_destroy(&m->m);
#endif
    free(m);
}

/* ---------------------------------------------------------------- cond */

struct fdk_cond {
#ifdef FDK_HAVE_THREADS
    cnd_t c;
#endif
};

fdk_cond *fdk_cond_new(void)
{
    fdk_cond *c = calloc(1, sizeof(*c));
    if (!c) {
        fdk__set_error("fdk_cond_new: out of memory");
        return NULL;
    }
#ifdef FDK_HAVE_THREADS
    if (cnd_init(&c->c) != thrd_success) {
        free(c);
        fdk__set_error("fdk_cond_new: cond init failed");
        return NULL;
    }
#endif
    return c;
}

int fdk_cond_wait(fdk_cond *c, fdk_mutex *m, int timeout_ms)
{
    if (!c || !m) {
        fdk__set_error("fdk_cond_wait: bad argument");
        return -1;
    }
#ifdef FDK_HAVE_THREADS
    int rc;
    if (timeout_ms < 0) {
        rc = cnd_wait(&c->c, &m->m);
        return rc == thrd_success ? 0 : -1;
    }
    /* cnd_timedwait takes an absolute time on the SYSTEM clock */
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    rc = cnd_timedwait(&c->c, &m->m, &ts);
    return rc == thrd_success ? 0 : -1;  /* timeout maps to -1 */
#else
    (void)timeout_ms;
    return 0;  /* single-threaded: nothing to wait for */
#endif
}

void fdk_cond_signal(fdk_cond *c)
{
#ifdef FDK_HAVE_THREADS
    if (c)
        cnd_signal(&c->c);
#else
    (void)c;
#endif
}

void fdk_cond_broadcast(fdk_cond *c)
{
#ifdef FDK_HAVE_THREADS
    if (c)
        cnd_broadcast(&c->c);
#else
    (void)c;
#endif
}

void fdk_cond_free(fdk_cond *c)
{
    if (!c)
        return;
#ifdef FDK_HAVE_THREADS
    cnd_destroy(&c->c);
#endif
    free(c);
}

/* ---------------------------------------------------------------- once */

/* the state convention: 0 = never run, 1 = running/ran. The int is
 * manipulated under the global once lock; fn itself runs unlocked
 * (it may call fdk_once for OTHER states). */
#ifdef FDK_HAVE_THREADS
static mtx_t once_lock;
static bool once_ready;
#endif

void fdk_once(int *state, void (*fn)(void *user), void *user)
{
    if (!state || !fn)
        return;
    bool run = false;
#ifdef FDK_HAVE_THREADS
    if (!once_ready) {
        mtx_init(&once_lock, mtx_plain);
        once_ready = true;
    }
    mtx_lock(&once_lock);
    if (*state == 0) {
        *state = 1;
        run = true;
    }
    mtx_unlock(&once_lock);
#else
    if (*state == 0) {
        *state = 1;
        run = true;
    }
#endif
    if (run)
        fn(user);
}

/* ----------------------------------------------------------------- tls */

struct fdk_tls {
    void (*destructor)(void *value);
#ifdef FDK_HAVE_THREADS
    tss_t key;
#else
    void *value;  /* one thread only: one slot is enough */
#endif
};

fdk_tls *fdk_tls_new(void (*destructor)(void *value))
{
    fdk_tls *slot = calloc(1, sizeof(*slot));
    if (!slot) {
        fdk__set_error("fdk_tls_new: out of memory");
        return NULL;
    }
    slot->destructor = destructor;
#ifdef FDK_HAVE_THREADS
    if (tss_create(&slot->key, destructor) != thrd_success) {
        free(slot);
        fdk__set_error("fdk_tls_new: tss_create failed");
        return NULL;
    }
#endif
    return slot;
}

void *fdk_tls_get(const fdk_tls *slot)
{
    if (!slot)
        return NULL;
#ifdef FDK_HAVE_THREADS
    return tss_get(slot->key);
#else
    return slot->value;
#endif
}

int fdk_tls_set(fdk_tls *slot, void *value)
{
    if (!slot)
        return -1;
#ifdef FDK_HAVE_THREADS
    return tss_set(slot->key, value) == thrd_success ? 0 : -1;
#else
    if (slot->value && slot->value != value && slot->destructor)
        slot->destructor(slot->value);
    slot->value = value;
    return 0;
#endif
}

void fdk_tls_free(fdk_tls *slot)
{
    if (!slot)
        return;
#ifdef FDK_HAVE_THREADS
    tss_delete(slot->key);
#else
    if (slot->value && slot->destructor)
        slot->destructor(slot->value);
#endif
    free(slot);
}
