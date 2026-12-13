/*
 * wl_clipfmt_demo — the Wayland multi-format clipboard against the
 * mock compositor (and any real compositor with wl_data_device):
 * offers text + image/png + text/uri-list + a custom mime through one
 * provider, then reads the mock's multi-mime selection back per mime.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 120, .height = 80, .title = "wlclip" };
    fdk_window *win = fdk_window_create(&d);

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
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
