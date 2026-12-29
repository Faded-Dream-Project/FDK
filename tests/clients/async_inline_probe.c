/*
 * async_inline_probe — the asynchronous loader's branch for builds
 * without thread support. The Makefile compiles src/image_async.c for
 * this probe without FDK_HAVE_THREADS and links it with the normal
 * library: the decode then runs before the call returns, the progress
 * reports run directly during it (none after the picture arrived) and
 * the picture is delivered exactly once. Exit status 0: pass.
 */
#include <stdio.h>
#include <stdlib.h>

#include "fdk/fdk.h"
#include "probe_path.h"

static int finished, late, progress, bad_fraction, images;
static fdk_image kept;

static void done(void *user, fdk_image *image, const char *error)
{
    (void)user;
    (void)error;
    finished++;
    if (image) {
        images++;
        kept = *image; /* kept by the callback */
        image->pixels = NULL;
    }
}

static void tick(void *user, double fraction)
{
    (void)user;
    progress++;
    if (finished)
        late++;
    if (fraction < 0 || fraction > 1)
        bad_fraction++;
}

int main(void)
{
    const char *path = probe_path("fdk-async-inline.ppm");
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "cannot write %s\n", path);
        return 1;
    }
    fprintf(f, "P6\n10 100\n255\n");
    for (int i = 0; i < 3000; i++)
        fputc(i & 0xff, f);
    fclose(f);
    fdk_image_request *r = fdk_image_load_async(path, done, tick, NULL);
    int at_return = finished;
    for (int i = 0; i < 5; i++)
        fdk_async_poll();
    int ok = at_return == 1 && finished == 1 && images == 1 && progress >= 1 && late == 0 && bad_fraction == 0
             && kept.w == 10 && kept.h == 100 && kept.pixels != NULL && r == NULL;
    printf("inline: at return finished=%d, progress=%d, after polls finished=%d late=%d, picture %dx%d\n",
           at_return, progress, finished, late, kept.w, kept.h);
    free(kept.pixels);
    remove(path);
    /* a failed load reports before returning, once */
    finished = 0;
    fdk_image_load_async(path, done, NULL, NULL);
    ok = ok && finished == 1 && images == 1; /* an error, no second picture */
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
