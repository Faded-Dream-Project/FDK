/*
 * fdk_image_load_async — decode an image on a thread of its own and hand
 * it to the application on the main thread.
 *
 * The request owns the path, the decoded pixels and the error text. The
 * worker decodes with the decoders' progress hook installed, which posts
 * the fractions to the main thread (fdk_post); when the decode ends the
 * worker posts the delivery, which calls the application's callback and
 * then frees whatever the callback did not take. Cancelling only marks
 * the request: a delivery of a cancelled request frees it without a
 * callback, so a decode that already runs is never interrupted and never
 * leaks. Without threads (FDK_HAVE_THREADS unset) the decode runs
 * inline and the callbacks run before the call returns.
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
};

typedef struct {
    void (*deliver)(void *);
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

/* the main thread: a progress fraction, unless the request was cancelled */
static void progress_deliver(void *p)
{
    image_post *post = p;
    fdk_image_request *r = post->request;
    if (!atomic_load(&r->cancelled))
        r->progress(r->user, post->fraction);
    request_release(r);
    free(post);
}

/* the worker: the decoders' hook */
static void progress_report(void *user, double fraction)
{
    fdk_image_request *r = user;
    image_post *post = malloc(sizeof *post);
    if (!post)
        return;
    post->deliver = progress_deliver;
    post->request = r;
    post->fraction = fraction;
    atomic_fetch_add(&r->refs, 1);
    if (!fdk_post(post->deliver, post))
        request_release(r), free(post);
}

/* the main thread: the decoded image, then the request */
static void loaded_deliver(void *p)
{
    fdk_image_request *r = p;
    if (!atomic_load(&r->cancelled))
        r->done(r->user, r->image.pixels ? &r->image : NULL,
                r->image.pixels ? NULL : r->error);
    request_release(r);
}

static void decode(fdk_image_request *r)
{
    fdk__image_progress_begin(r->progress ? progress_report : NULL, r);
    int rc = fdk_image_load(r->path, &r->image);
    fdk__image_progress_end();
    if (rc != 0)
        snprintf(r->error, sizeof r->error, "%s", fdk_last_error());
}

#ifdef FDK_HAVE_THREADS
static int worker(void *p)
{
    fdk_image_request *r = p;
    decode(r);
    if (!fdk_post(loaded_deliver, r))
        request_release(r);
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
    atomic_init(&r->cancelled, false);
    atomic_init(&r->refs, 1);
#ifdef FDK_HAVE_THREADS
    thrd_t thread;
    if (thrd_create(&thread, worker, r) != thrd_success) {
        free(r->path);
        free(r);
        fdk__set_error("image: cannot start a decode thread");
        return NULL;
    }
    thrd_detach(thread);
    return r;
#else
    /* inline: progress is reported directly, the image before returning */
    decode(r);
    if (r->progress && r->image.pixels)
        r->progress(user, 1.0);
    loaded_deliver(r);
    return NULL;
#endif
}

void fdk_image_load_cancel(fdk_image_request *r)
{
    if (r)
        atomic_store(&r->cancelled, true);
}
