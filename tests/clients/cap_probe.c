/*
 * B10: the capability audit, per backend. Asserts that
 * fdk_backend_supports() reports exactly the documented matrix for
 * the running backend, that an out-of-range capability fails
 * honestly, and that one unsupported operation's failure names the
 * backend (the same answer supports() gives, so apps can branch
 * without trying first).
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *name;
    bool caps[FDK_CAP_COUNT_];
} matrix;

int main(int argc, char **argv)
{
    /* accept both the mock's "--backend wayland" and a bare name */
    bool wl = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "wayland") == 0
            || (strcmp(argv[i], "--backend") == 0 && i + 1 < argc
                && strcmp(argv[i + 1], "wayland") == 0))
            wl = true;
    }
    if (fdk_init(wl ? FDK_PLATFORM_WAYLAND : FDK_PLATFORM_X11) != 0) {
        printf("init failed: %s\n", fdk_last_error());
        return 2;
    }
    const matrix x11 = {
        .name = "x11",
        .caps = {
            [FDK_CAP_NATIVE_WRAP] = true,
            [FDK_CAP_NATIVE_EMBED] = true,
            [FDK_CAP_ACTIVATION] = true,
            [FDK_CAP_PRIMARY_SELECTION] = true,
            [FDK_CAP_DND] = true,
            [FDK_CAP_DND_ACTIONS] = true,
#ifdef FDK_HAVE_RANDR
            [FDK_CAP_PER_MONITOR_SCALE] = true,
#endif
            [FDK_CAP_FILE_PROMISES] = true,
            [FDK_CAP_DRAG_PREVIEW] = true,
            [FDK_CAP_CLIPBOARD_MANAGER] = true,
            [FDK_CAP_OCCLUSION_EVENTS] = true,
            [FDK_CAP_DISPLAY_RECONNECT] = true,
            [FDK_CAP_STACKING] = true,
            [FDK_CAP_WINDOW_GROUPING] = true,
            [FDK_CAP_WORK_AREAS] = true,
        },
    };
    const matrix wayland = {
        .name = "wayland",
        .caps = {
            [FDK_CAP_NATIVE_WRAP] = true,
            [FDK_CAP_ACTIVATION] = true,
            [FDK_CAP_PRIMARY_SELECTION] = true,
            [FDK_CAP_DND] = true,
            [FDK_CAP_DND_ACTIONS] = true,
            [FDK_CAP_DRAG_PREVIEW] = true,
            [FDK_CAP_OCCLUSION_EVENTS] = true,
            [FDK_CAP_PER_MONITOR_SCALE] = true,
        },
    };
    const matrix *m = strcmp(fdk_backend_name(), "wayland") == 0
                          ? &wayland : &x11;

    int failures = 0;
    for (int c = 0; c < FDK_CAP_COUNT_; c++) {
        bool got = fdk_backend_supports((fdk_capability)c);
        if (got != m->caps[c]) {
            printf("WRONG: capability %d reported %d on %s\n",
                   c, got, m->name);
            failures++;
        }
    }
    /* the range check fails honestly */
    if (fdk_backend_supports(FDK_CAP_COUNT_)) {
        printf("WRONG: out-of-range capability answered true\n");
        failures++;
    }
    /* an unsupported operation's failure names the backend: the
     * same answer supports() gives. On wl the clipboard manager is
     * the compositor's job. */
    if (!fdk_backend_supports(FDK_CAP_CLIPBOARD_MANAGER)) {
        if (fdk_clipboard_offer_manager(100) != -1
            || !strstr(fdk_last_error(), fdk_backend_name())) {
            printf("WRONG: the clipboard-manager failure is not "
                   "honest\n");
            failures++;
        }
    }
    /* B9 file promises: supported on X11 (XDS), an honest refusal
     * naming the backend on Wayland (no XDS equivalent there) */
    {
        bool xds_cap = fdk_backend_supports(FDK_CAP_FILE_PROMISES);
        int fnrc = fdk_drag_set_filename("cap-probe.txt");
        bool fn_ok = xds_cap ? fnrc == 0
                             : fnrc == -1
                               && strstr(fdk_last_error(),
                                         fdk_backend_name()) != NULL;
        int sdrc = fdk_drop_set_save_dir("/tmp");
        bool sd_ok = xds_cap ? sdrc == 0
                             : sdrc == -1
                               && strstr(fdk_last_error(),
                                         fdk_backend_name()) != NULL;
        printf("xds: filename %d save-dir %d %s\n", fnrc, sdrc,
               (fn_ok && sd_ok) ? "honest" : "WRONG");
        if (!fn_ok || !sd_ok)
            failures++;
        if (xds_cap) {
            fdk_drag_set_filename(NULL);
            fdk_drop_set_save_dir(NULL);
        }
    }
    /* the grab: 0 on X11, an honest -1 naming the backend on
     * Wayland (the compositor owns grabs) */
    {
        fdk_window_desc d = { .width = 40, .height = 30,
                              .title = "capgrab" };
        fdk_window *gw = fdk_window_create(&d);
        int grc = fdk_pointer_grab(gw, true);
        const char *err = fdk_last_error();
        printf("grab: %d %s\n", grc,
               grc == 0 ? "" : (strstr(err, fdk_backend_name())
                                   ? "honest" : "WRONG"));
        if (grc != 0 && !strstr(err, fdk_backend_name()))
            failures++;
        if (grc == 0)
            fdk_pointer_grab(gw, false);
        fdk_window_destroy(gw);
    }
    /* X11 has no constraint protocol: the call must fail honestly
     * (naming the backend), never pretend */
    if (strcmp(fdk_backend_name(), "x11") == 0) {
        fdk_window_desc d2 = { .width = 30, .height = 20,
                               .title = "capc" };
        fdk_window *cw = fdk_window_create(&d2);
        int crc = fdk_pointer_constraint(cw, FDK_CONSTRAINT_LOCK);
        const char *cerr = fdk_last_error();
        printf("constraint: %d %s\n", crc,
               crc != 0 && strstr(cerr, fdk_backend_name())
                          ? "honest" : "WRONG");
        if (crc == 0 || !strstr(cerr, fdk_backend_name()))
            failures++;
        fdk_window_destroy(cw);
        fdk_window_desc d3 = { .width = 30, .height = 20,
                               .title = "capr" };
        fdk_window *rw = fdk_window_create(&d3);
        int rrc = fdk_pointer_relative(rw, true);
        const char *rerr = fdk_last_error();
        printf("relative: %d %s\n", rrc,
               rrc != 0 && strstr(rerr, fdk_backend_name())
                          ? "honest" : "WRONG");
        if (rrc == 0 || !strstr(rerr, fdk_backend_name()))
            failures++;
        fdk_window_destroy(rw);
    }
    /* the button map on wayland is the compositor's business: get
     * reports none, set fails honestly */
    {
        unsigned char bm[8];
        int bn = fdk_pointer_button_map(bm, sizeof bm);
        int src = fdk_pointer_set_button_map(
            (const unsigned char *)"", 1);
        const char *serr = fdk_last_error();
        printf("buttonmap: get %d set %d\n", bn, src);
        if (strcmp(fdk_backend_name(), "wayland") == 0
            && (bn != 0 || src != -1
                || !strstr(serr, "wayland")))
            failures++;
    }
    printf("audit: %s %s\n", m->name, failures ? "FAIL" : "PASS");
    fdk_shutdown();
    return failures ? 1 : 0;
}
