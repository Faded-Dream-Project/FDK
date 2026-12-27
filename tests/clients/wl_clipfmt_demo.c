/*
 * wl_clipfmt_demo — the Wayland multi-format clipboard against the
 * mock compositor (and any real compositor with wl_data_device):
 * offers text + image/png + text/uri-list + a custom mime through one
 * provider, then reads the mock's multi-mime selection back per mime.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "fdk/fdk.h"

static size_t provider(const char *mime, void *user,
                       unsigned char **out)
{
    (void)user;
    if (strcmp(mime, "text/plain;charset=utf-8") == 0) {
        *out = (unsigned char *)strdup("wl formats");
        return *out ? 10 : 0;
    }
    if (strcmp(mime, "application/x-fdk-probe") == 0) {
        *out = (unsigned char *)strdup("probe-bytes");
        return *out ? 11 : 0;
    }
    if (strcmp(mime, "image/png") == 0) {
        fdk_image img = { .w = 4, .h = 4 };
        img.pixels = malloc(16 * sizeof(uint32_t));
        for (int i = 0; i < 16; i++)
            img.pixels[i] = FDK_RGB(i, i * 3, 200);
        size_t n = fdk_png_encode(&img, out);
        free(img.pixels);
        return n;
    }
    if (strcmp(mime, "text/uri-list") == 0) {
        *out = (unsigned char *)strdup("file:///x/y.txt\r\n");
        return *out ? 19 : 0;
    }
    return 0;
}

/* the cancel self-test: a thread waits for formats, the main thread
 * aborts it; the wait must return within a second of the cancel */
#include <pthread.h>
static void *cancel_waiter(void *arg)
{
    char *buf = arg;
    int rc = fdk_clipboard_formats(buf, 512, 8000);
    return (void *)(intptr_t)rc;
}
int fdk__cancel_thread_demo(void)
{
    static char buf[512];
    pthread_t t;
    if (pthread_create(&t, NULL, cancel_waiter, buf) != 0)
        return -1;
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 300000000 };
    nanosleep(&ts, NULL);
    uint64_t t0 = fdk_time_ms();
    fdk_clipboard_cancel();
    void *ret;
    pthread_join(t, &ret);
    uint64_t dt = fdk_time_ms() - t0;
    if ((intptr_t)ret != -1 || dt > 1500)
        return -1; /* not cancelled, or far too slow */
    return 0;
}

static int async_result;
static void check_async(const unsigned char *bytes,size_t n,void *user)
{
    (void)user;
    async_result=bytes && n==11 && !memcmp(bytes,"probe-bytes",11) ? 1 : -1;
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 120, .height = 80, .title = "wlclip" };
    fdk_window *win = fdk_window_create(&d);

    /* B9: an in-flight formats wait aborts from another thread. No
     * selection exists yet (nothing offered a paste), so the formats
     * call really waits for one */
    {
        extern int fdk__cancel_thread_demo(void);
        if (fdk__cancel_thread_demo() != 0) {
            printf("cancel FAILED\n");
            return 1;
        }
        printf("cancel ok\n");
        fflush(stdout);
    }

    const char *mimes[] = { "text/plain;charset=utf-8", "image/png",
                            "text/uri-list", "application/x-fdk-probe" };
    if (fdk_clipboard_set_formats(mimes, 4, provider, NULL) != 0) {
        printf("set_formats FAILED: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    printf("formats offered\n");
    fflush(stdout);

    /* read the mock's multi-mime selection back, per format */
    int failures = 0;
    size_t n = 0;
    unsigned char *data = fdk_clipboard_get_format(
        "application/x-fdk-probe", &n, 3000);
    if (!data || n != 11 || memcmp(data, "probe-bytes", 11) != 0) {
        printf("custom FAILED (n=%zu)\n", n);
        failures++;
    } else {
        printf("custom 11 bytes exact\n");
        free(data);
    }
    data = fdk_clipboard_get_format("image/png", &n, 3000);
    if (!data || n != 768) {
        printf("png FAILED (n=%zu want 768)\n", n);
        failures++;
    } else {
        printf("png 768 bytes exact\n");
        free(data);
    }
    char **paths = NULL;
    int np = 0;
    if (!fdk_clipboard_get_file_list(&paths, &np, 3000)) {
        printf("uri-list FAILED\n");
        failures++;
    } else {
        bool ok = np == 1 && strcmp(paths[0], "/mock/a.txt") == 0;
        printf("uri-list %d paths %s\n", np, ok ? "exact" : "WRONG");
        if (!ok)
            failures++;
        for (int i = 0; i < np; i++)
            free(paths[i]);
        free(paths);
    }
    /* B9: the mock took over the selection (the source got
     * cancelled): the loss must be reported, and the offered formats
     * must list the mock's takeover offer */
    bool lost = false;
    char list[512];
    fdk_event ev;
    for (int i = 0; i < 40; i++) {
        if (!fdk_wait_event(&ev, 250))
            continue;
        if (ev.type == FDK_EVENT_CLIPBOARD_LOST) {
            lost = true;
            break;
        }
    }
    printf("clipboard-lost %d\n", lost ? 1 : 0);
    fflush(stdout);
    int nf = fdk_clipboard_formats(list, sizeof list, 3000);
    if (nf < 0) {
        printf("formats list FAILED: %s\n", fdk_last_error());
        failures++;
    } else {
        printf("formats list (%d):", nf);
        for (const char *p = list; *p; p += strlen(p) + 1)
            printf(" %s", p);
        printf("\n");
        /* strstr stops at the first NUL: walk the NUL-separated list */
        bool has_png = false, has_probe = false;
        for (const char *p = list; *p; p += strlen(p) + 1) {
            if (!strcmp(p, "image/png"))
                has_png = true;
            if (!strcmp(p, "application/x-fdk-probe"))
                has_probe = true;
        }
        if (nf != 4 || !has_png || !has_probe) {
            printf("formats list WRONG\n");
            failures++;
        }
    }
    fflush(stdout);

    if (fdk_clipboard_get_async("application/x-fdk-probe",2000,check_async,NULL))
        failures++;
    for (int i=0;i<200 && !async_result;i++) fdk_wait_event(&ev,20);
    if (async_result!=1) failures++;
    printf("async bytes: %d\n",async_result);
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
