/*
 * fdk_image_load_async — decode an image on a thread of its own and hand
 * it to the application on the main thread.
 *
 * The request owns the path, the decoded pixels and the error text; it
 * is shared by the worker and by the posts it makes, and released by
 * whoever lets go of it last. The worker decodes with the decoders'
 * progress hook installed: the hook posts the fractions to the main
 * thread and stops the decode when the request is cancelled. When the
 * decode ends the worker posts the delivery, which calls the
 * application's callback and then frees whatever the callback did not
 * take.
 *
 * Lifecycle: a request belongs to the FDK session that started it
 * (fdk_init and fdk_shutdown both advance the session id). Cancelling,
 * a shutdown, a delivery that waited through a shutdown, or a result
 * that arrives after shutdown all mean the same to a request: dropped,
 * so neither callback runs and the result only releases it. Posts carry a release function, so a shutdown that drops
 * what still waits for the main thread gives the payload back instead of
 * leaking it. The worker thread is detached: shutdown never waits for a
 * decode, not even one blocked in file I/O (it ends when the read
 * returns, and its result is dropped). Without threads
 * (FDK_HAVE_THREADS unset) the decode runs inline and the callbacks run
 * before the call returns, the progress ones directly during the decode.
 */
#include "fdk_internal.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef FDK_HAVE_THREADS
#include <threads.h>
#endif

struct fdk_image_request {
    char *path;
    fdk_image image;
    char error[512];
    fdk_image_loaded_fn done;
    fdk_image_progress_fn progress;
    void *user;
    atomic_bool cancelled;
    atomic_int refs; /* the request and the posts in flight */
    unsigned long session;
};

typedef struct {
    fdk_image_request *request;
    double fraction;
} image_post;

static void request_release(fdk_image_request *r)
{
    if (atomic_fetch_sub(&r->refs, 1) == 1) {
        fdk_image_free(&r->image);
        free(r->path);
        free(r);
    }
}

/* the request is dropped without a callback when it was cancelled or
 * when it waited through a shutdown into another FDK session */
static bool request_dropped(fdk_image_request *r)
{
    return atomic_load(&r->cancelled) || r->session != fdk__session_id();
}

#ifdef FDK_HAVE_THREADS
/* the workers still decoding (and not yet having posted their delivery):
 * the tests wait for this to drop to know that a delivery is queued */
static atomic_int decoding;

unsigned fdk__image_async_decoding(void)
{
    return (unsigned)atomic_load(&decoding);
}

static void progress_deliver(void *p)
{
    image_post *post = p;
    if (!request_dropped(post->request))
        post->request->progress(post->request->user, post->fraction);
    request_release(post->request);
    free(post);
}

static void progress_discard(void *p)
{
    image_post *post = p;
    request_release(post->request);
    free(post);
}

static void loaded_deliver(void *p)
{
    fdk_image_request *r = p;
    if (!request_dropped(r))
        r->done(r->user, r->image.pixels ? &r->image : NULL,
                r->image.pixels ? NULL : r->error);
    request_release(r);
}

/* the decoders' hook on the worker: report, and stop when cancelled */
static bool worker_progress(void *user, double fraction)
{
    fdk_image_request *r = user;
    if (request_dropped(r))
        return false;
    if (!r->progress)
        return true;
    image_post *post = malloc(sizeof *post);
    if (!post)
        return true; /* a skipped report, not a reason to stop */
    post->request = r;
    post->fraction = fraction;
    atomic_fetch_add(&r->refs, 1);
    if (!fdk__post_session_release(r->session, progress_deliver,
                                   progress_discard, post))
        request_release(r), free(post);
    return true;
}

#endif

#ifndef FDK_HAVE_THREADS
/* nothing ever decodes in the background here */
unsigned fdk__image_async_decoding(void)
{
    return 0;
}

/* the decoders' hook on the calling thread (no threads): the
 * application's report runs directly */
static bool inline_progress(void *user, double fraction)
{
    fdk_image_request *r = user;
    if (request_dropped(r))
        return false;
    r->progress(r->user, fraction);
    return true;
}

#endif

static void decode(fdk_image_request *r, fdk_image_progress_hook hook)
{
    fdk__image_progress_begin(hook, r);
    int rc = fdk_image_load(r->path, &r->image);
    fdk__image_progress_end();
    if (rc != 0)
        snprintf(r->error, sizeof r->error, "%s", fdk_last_error());
}

#ifdef FDK_HAVE_THREADS
static int worker(void *p)
{
    fdk_image_request *r = p;
    decode(r, worker_progress);
    if (request_dropped(r) ||
        !fdk__post_session_release(r->session, loaded_deliver,
                                   (void (*)(void *))request_release, r))
        request_release(r);
    atomic_fetch_sub(&decoding, 1);
    return 0;
}
#endif

fdk_image_request *fdk_image_load_async(const char *path, fdk_image_loaded_fn done,
                                        fdk_image_progress_fn progress, void *user)
{
    if (!path || !done) {
        fdk__set_error("image: a path and a callback are required");
        return NULL;
    }
    fdk_image_request *r = calloc(1, sizeof *r);
    if (!r) {
        fdk__set_error("image: out of memory");
        return NULL;
    }
    r->path = strdup(path);
    if (!r->path) {
        free(r);
        fdk__set_error("image: out of memory");
        return NULL;
    }
    r->done = done;
    r->progress = progress;
    r->user = user;
    r->session = fdk__session_id();
    atomic_init(&r->cancelled, false);
    atomic_init(&r->refs, 1);
#ifdef FDK_HAVE_THREADS
    thrd_t thread;
    atomic_fetch_add(&decoding, 1);
    if (thrd_create(&thread, worker, r) != thrd_success) {
        atomic_fetch_sub(&decoding, 1);
        free(r->path);
        free(r);
        fdk__set_error("image: cannot start a decode thread");
        return NULL;
    }
    thrd_detach(thread);
    return r;
#else
    /* inline: the progress reports run directly during the decode and
     * the image is delivered before returning; nothing is posted */
    decode(r, r->progress ? inline_progress : NULL);
    if (!request_dropped(r))
        r->done(r->user, r->image.pixels ? &r->image : NULL, r->image.pixels ? NULL : r->error);
    request_release(r);
    return NULL;
#endif
}

void fdk_image_load_cancel(fdk_image_request *r)
{
    if (r)
        atomic_store(&r->cancelled, true);
}
