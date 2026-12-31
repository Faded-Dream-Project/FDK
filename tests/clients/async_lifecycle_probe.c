/*
 * async_lifecycle_probe — asynchronous image loading across the FDK
 * lifecycle: a delivery or a progress report that waits in the queue
 * through fdk_shutdown never runs in the next session and leaks nothing;
 * a cancellation before the decode ends and one after it (before the
 * delivery) both silence the callbacks; a shutdown during a decode
 * blocked in file I/O returns at once and the decode's result is dropped,
 * whether the reader is released and polled before the next session
 * starts or only after it has started; loads of the new session are
 * delivered normally; a failed load is an
 * error, not a crash. Needs a display (fdk_init). Prints RESULT lines.
 *
 * Synchronization is by the library's count of running decodes: when it
 * drops to zero every worker has queued its delivery. Every wait has a
 * deadline, so a defect fails the probe instead of hanging it.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fdk/fdk.h"

extern unsigned fdk__image_async_decoding(void);

static int fails;

static void check(const char *what, int ok)
{
    printf("RESULT: %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        fails++;
}

static void spin_until(unsigned (*count)(void), unsigned want, const char *why)
{
    for (int i = 0; i < 5000 && count() != want; i++) {
        struct timespec ts = { 0, 2000000 };
        nanosleep(&ts, NULL);
    }
    if (count() != want) {
        printf("RESULT: FAIL: %s (decodes running: %u)\n", why, count());
        fails++;
    }
}

typedef struct {
    int done_calls, progress_calls;
    fdk_image image;
    char error[512];
} seen;

static void on_progress(void *user, double fraction)
{
    seen *s = user;
    s->progress_calls++;
    if (fraction < 0 || fraction > 1) {
        printf("RESULT: FAIL: progress fraction %g\n", fraction);
        fails++;
    }
}

static void on_loaded(void *user, fdk_image *image, const char *error)
{
    seen *s = user;
    s->done_calls++;
    if (image)
        s->image = *image, image->pixels = NULL;
    else
        snprintf(s->error, sizeof s->error, "%s", error ? error : "(no error text)");
}

static void poll_some(void)
{
    for (int i = 0; i < 10; i++)
        fdk_async_poll();
}

/* a PNG with a pattern, and the same picture as a PPM of many rows */
static void write_pictures(const char *png, const char *ppm)
{
    fdk_image img;
    img.w = 64;
    img.h = 64;
    img.pixels = malloc(64 * 64 * 4);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            img.pixels[y * 64 + x] = 0xff000000u | (unsigned)(x * 4) << 16 | (unsigned)(y * 4) << 8;
    if (fdk_image_save(&img, png) != 0) {
        printf("RESULT: FAIL: cannot write %s: %s\n", png, fdk_last_error());
        fails++;
    }
    FILE *f = fopen(ppm, "wb");
    if (!f) {
        printf("RESULT: FAIL: cannot write %s\n", ppm);
        fails++;
    } else {
        fprintf(f, "P6\n64 400\n255\n");
        for (int y = 0; y < 400; y++)
            for (int x = 0; x < 64; x++)
                fputc(x * 4, f), fputc(y * 3, f), fputc(0x80, f);
        fclose(f);
    }
    free(img.pixels);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    /* a directory of this run's own: the files are never shared with a
     * probe of another user (a picture or pipe left in /tmp by another
     * account would be refused or reused) */
    const char *tmp = getenv("TMPDIR");
    char dir[4096];
    snprintf(dir, sizeof dir, "%s/fdk-async-lifecycle-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) {
        printf("RESULT: FAIL: mkdtemp %s: %s\n", dir, strerror(errno));
        return 1;
    }
    char png[4128], ppm[4128], fifo[4128], missing[4128];
    snprintf(png, sizeof png, "%s/picture.png", dir);
    snprintf(ppm, sizeof ppm, "%s/picture.ppm", dir);
    snprintf(fifo, sizeof fifo, "%s/blocked.pipe", dir);
    snprintf(missing, sizeof missing, "%s/missing.png", dir);
    write_pictures(png, ppm);

    /* ---- a delivery queued through a shutdown, then a new session ---- */
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        printf("RESULT: FAIL: fdk_init: %s\n", fdk_last_error());
        return 1;
    }
    seen a;
    memset(&a, 0, sizeof a);
    fdk_image_request *r = fdk_image_load_async(ppm, on_loaded, on_progress, &a);
    check("load queued", r != NULL);
    spin_until(fdk__image_async_decoding, 0, "the decode did not finish");
    check("nothing is delivered before a poll", a.done_calls == 0);
    fdk_shutdown();
    check("reinitialization after shutdown", fdk_init(FDK_PLATFORM_AUTO) == 0);
    poll_some();
    check("the old session's delivery never runs in the new one", a.done_calls == 0);
    check("the old session's progress reports never run either", a.progress_calls == 0);

    /* ---- the new session delivers its own loads ---- */
    seen b[4];
    memset(b, 0, sizeof b);
    for (int i = 0; i < 4; i++)
        check("load of the new session queued", fdk_image_load_async(i % 2 ? png : ppm, on_loaded, i < 2 ? on_progress : NULL, &b[i]) != NULL);
    spin_until(fdk__image_async_decoding, 0, "the new session's decodes did not finish");
    poll_some();
    for (int i = 0; i < 4; i++) {
        check("delivered once", b[i].done_calls == 1);
        check("the picture arrived", b[i].image.pixels != NULL && b[i].image.w == 64);
        if (b[i].image.pixels)
            free(b[i].image.pixels);
    }
    check("progress reported to the new session", b[0].progress_calls > 0 && b[2].progress_calls == 0);

    /* ---- cancellation before the decode ends ---- */
    seen c;
    memset(&c, 0, sizeof c);
    r = fdk_image_load_async(ppm, on_loaded, on_progress, &c);
    fdk_image_load_cancel(r);
    spin_until(fdk__image_async_decoding, 0, "a cancelled decode did not finish");
    poll_some();
    check("cancelled before completion: no callbacks", c.done_calls == 0 && c.progress_calls == 0);

    /* ---- cancellation after the decode, before the delivery ---- */
    seen d;
    memset(&d, 0, sizeof d);
    r = fdk_image_load_async(png, on_loaded, NULL, &d);
    spin_until(fdk__image_async_decoding, 0, "the decode did not finish");
    fdk_image_load_cancel(r);
    poll_some();
    check("cancelled after decoding, before delivery: no callback", d.done_calls == 0);

    /* ---- a failed load waits through a shutdown ---- */
    seen e;
    memset(&e, 0, sizeof e);
    r = fdk_image_load_async(missing, on_loaded, NULL, &e);
    spin_until(fdk__image_async_decoding, 0, "the failed decode did not finish");
    fdk_shutdown();
    poll_some();
    check("a failed load's delivery never runs after shutdown", e.done_calls == 0);
    check("reinitialization again", fdk_init(FDK_PLATFORM_AUTO) == 0);
    seen f;
    memset(&f, 0, sizeof f);
    fdk_image_load_async(missing, on_loaded, NULL, &f);
    spin_until(fdk__image_async_decoding, 0, "the failed decode did not finish");
    poll_some();
    if (!(f.done_calls == 1 && f.image.pixels == NULL && f.error[0] != 0))
        printf("  (calls %d, pixels %p, error \"%s\")\n", f.done_calls, (void *)f.image.pixels, f.error);
    check("a failed load reports an error and no image",
          f.done_calls == 1 && f.image.pixels == NULL && f.error[0] != 0);

    /* ---- a decode blocked in file I/O across a shutdown ---- */
    unlink(fifo);
    if (mkfifo(fifo, 0600) != 0) {
        printf("RESULT: FAIL: mkfifo: %s\n", strerror(errno));
        return 1;
    }
    seen g;
    memset(&g, 0, sizeof g);
    fdk_image_request *blocked = fdk_image_load_async(fifo, on_loaded, NULL, &g);
    check("load of a pipe queued", blocked != NULL);
    spin_until(fdk__image_async_decoding, 1, "the decode of the pipe did not start");
    uint64_t started = fdk_time_ms();
    fdk_shutdown();
    check("shutdown does not wait for the blocked decode", fdk_time_ms() - started < 2000);
    check("the blocked decode outlives the session, harmlessly", fdk__image_async_decoding() == 1);
    /* release the blocked reader while no session is alive, poll the queue
     * before initializing a new session (the delivery must be discarded,
     * not run by the shut-down session or the next one) */
    int fd = -1;
    for (int i = 0; i < 2000 && (fd = open(fifo, O_WRONLY | O_NONBLOCK)) < 0; i++) {
        struct timespec ts = { 0, 2000000 };
        nanosleep(&ts, NULL);
    }
    check("the blocked decode has the pipe open", fd >= 0);
    if (fd >= 0) {
        if (write(fd, "x", 1) < 0)
            printf("  (write: %s)\n", strerror(errno));
        close(fd);
    }
    spin_until(fdk__image_async_decoding, 0, "the unblocked decode did not finish");
    poll_some();
    check("the decode of the shut-down session never reports", g.done_calls == 0);
    check("a third session", fdk_init(FDK_PLATFORM_AUTO) == 0);
    seen h;
    memset(&h, 0, sizeof h);
    fdk_image_load_async(png, on_loaded, NULL, &h);
    spin_until(fdk__image_async_decoding, 0, "the decode did not finish");
    poll_some();
    check("the third session delivers its own load", h.done_calls == 1 && h.image.pixels != NULL);
    free(h.image.pixels);

    /* ---- the other order: a decode blocked in file I/O is released
     * only after the next session has started; its delivery must not
     * run there either ---- */
    unlink(fifo);
    if (mkfifo(fifo, 0600) != 0) {
        printf("RESULT: FAIL: mkfifo (second pipe): %s\n", strerror(errno));
        return 1;
    }
    seen g2;
    memset(&g2, 0, sizeof g2);
    fdk_image_request *blocked_again = fdk_image_load_async(fifo, on_loaded, NULL, &g2);
    check("load of a pipe queued for the other order", blocked_again != NULL);
    spin_until(fdk__image_async_decoding, 1, "the second decode of the pipe did not start");
    started = fdk_time_ms();
    fdk_shutdown();
    check("shutdown does not wait for the blocked decode, again", fdk_time_ms() - started < 2000);
    check("a fourth session starts while the decode is still blocked",
          fdk_init(FDK_PLATFORM_AUTO) == 0 && fdk__image_async_decoding() == 1);
    /* only now the reader is released, in the new session */
    fd = -1;
    for (int i = 0; i < 2000 && (fd = open(fifo, O_WRONLY | O_NONBLOCK)) < 0; i++) {
        struct timespec ts = { 0, 2000000 };
        nanosleep(&ts, NULL);
    }
    check("the blocked decode has the second pipe open", fd >= 0);
    if (fd >= 0) {
        if (write(fd, "x", 1) < 0)
            printf("  (write: %s)\n", strerror(errno));
        close(fd);
    }
    spin_until(fdk__image_async_decoding, 0, "the decode released in the new session did not finish");
    poll_some();
    check("the decode released after reinitialization never reports there", g2.done_calls == 0);
    seen i2;
    memset(&i2, 0, sizeof i2);
    fdk_image_load_async(png, on_loaded, NULL, &i2);
    spin_until(fdk__image_async_decoding, 0, "the decode did not finish in the fourth session");
    poll_some();
    check("the fourth session delivers its own load", i2.done_calls == 1 && i2.image.pixels != NULL);
    free(i2.image.pixels);
    fdk_shutdown();

    unlink(png);
    unlink(ppm);
    unlink(fifo);
    rmdir(dir);
    printf("RESULT: %s (%d failure(s))\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
