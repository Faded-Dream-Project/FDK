/*
 * perf_flood — the renderer stress (Phase 5): throughput of the fill,
 * line and glyph-blend paths with whatever kernel the CPU dispatch
 * picked (fdk_cpu_features; FDK_SIMD=<name> pins one).
 *
 * Each stage floods the canvas for ~1 second, then reports megapixels
 * per second on stdout. The frames are all-presented: the damage list
 * is the whole canvas in the flood stages, so the present cost is in
 * the numbers too. --frames short-circuits the run for the self-test.
 */
#include "args.h"

#include <stdio.h>
#include <string.h>

static double now_s(void)
{
    return (double)fdk_time_ms() / 1000.0;
}

/* run `body(n)` (n = rows already drawn this stage) until t seconds
 * passed; returns rows per second */
static uint64_t bench(int (*body)(void *, int), void *ud, double t,
                      int *rows_out)
{
    uint64_t rows = 0;
    double t0 = now_s();
    for (;;) {
        for (int i = 0; i < 64; i++) {
            body(ud, (int)(rows % 480));
            rows++;
        }
        double dt = now_s() - t0;
        if (dt >= t)
            break;
    }
    if (rows_out)
        *rows_out = (int)(rows % 480);
    return rows;
}

static fdk_canvas *g_cv;
static fdk_font *g_font;

static int body_fill(void *ud, int row)
{
    (void)ud;
    (void)row;
    fdk_canvas_fill_rect(g_cv, 0, 0, fdk_canvas_width(g_cv),
                         fdk_canvas_height(g_cv), FDK_RGB(40, 44, 52));
    return 0;
}

static int body_text(void *ud, int row)
{
    (void)row;
    (void)ud;
    /* the text pipeline end to end: rasterize + coverage blend, the
     * same load a busy UI puts on the renderer */
    fdk_canvas_draw_text(g_cv, g_font, 40, 200,
                         "The quick brown fox jumps over the lazy dog", -1,
                         FDK_RGB(220, 90, 60));
    fdk_canvas_draw_text(g_cv, g_font, 40, 400,
                         "PACK MY BOX WITH FIVE DOZEN LIQUOR JUGS 0123", -1,
                         FDK_RGB(90, 120, 220));
    return 0;
}

static int body_lines(void *ud, int row)
{
    (void)ud;
    int y = row % fdk_canvas_height(g_cv);
    fdk_canvas_draw_line(g_cv, 0, y, fdk_canvas_width(g_cv) - 1, y,
                         FDK_RGB(80, 200, 120));
    return 0;
}

static void draw_intro(void)
{
    fdk_canvas_clear(g_cv, FDK_RGB(20, 20, 28));
    fdk_canvas_draw_text(g_cv, g_font, 40, 180, "FDK perf flood", -1,
                         FDK_RGB(220, 220, 230));
    fdk_canvas_draw_text(g_cv, g_font, 40, 280, "measuring...", -1,
                         FDK_RGB(120, 200, 160));
}

static void draw_results(double fill_mps, double text_kps, double line_mps)
{
    char line[96];
    fdk_canvas_clear(g_cv, FDK_RGB(20, 20, 28));
    fdk_canvas_draw_text(g_cv, g_font, 40, 100, "FDK perf flood", -1,
                         FDK_RGB(220, 220, 230));
    snprintf(line, sizeof(line), "fill %.0f Mpix/s", fill_mps);
    fdk_canvas_draw_text(g_cv, g_font, 40, 200, line, -1,
                         FDK_RGB(220, 120, 90));
    snprintf(line, sizeof(line), "text %.0f kstr/s", text_kps);
    fdk_canvas_draw_text(g_cv, g_font, 40, 300, line, -1,
                         FDK_RGB(110, 160, 230));
    snprintf(line, sizeof(line), "line %.1f Mpix/s", line_mps);
    fdk_canvas_draw_text(g_cv, g_font, 40, 400, line, -1,
                         FDK_RGB(90, 200, 120));
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;

    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    if (args.threads > 0)
        printf("perf: threads=%d (was %d)\n", args.threads,
               fdk_set_render_threads(args.threads));
    g_font = args.font ? fdk_font_load(args.font, 0, 64)
                       : fdk_font_load_default_px(64);
    if (!g_font) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_window_desc desc = {
        .width = 800,
        .height = 600,
        .title = "FDK perf flood",
        .app_id = "org.fadeddream.fdk.perf_flood",
        .resizable = false,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    g_cv = fdk_window_canvas(win);

    /* --frames is the self-test's short run; the interactive window
     * stays open with the results instead of vanishing mid-benchmark */
    bool interactive = args.frames <= 0;
    const double t = interactive ? 0.25 : 0.05;
    double dt = t;

    /* the window is already on screen before the first benchmark;
     * show what it is doing instead of an empty rectangle */
    draw_intro();
    fdk_window_present(win);

    int rows;
    uint64_t r = bench(body_fill, NULL, t, &rows);
    double fill_mps = (double)r * (800.0 * 600.0) / dt / 1e6;
    printf("perf: cpu=%s fill=%.0f Mpix/s\n", fdk_cpu_features(), fill_mps);

    r = bench(body_text, NULL, t, &rows);
    double text_kps = (double)r / dt; /* two 43-char strings per row */
    printf("perf: text=%.0f kstrings/s\n", text_kps);

    r = bench(body_lines, NULL, t, &rows);
    double line_mps = (double)r * (800.0 * 1.0) / dt / 1e6;
    printf("perf: line=%.1f Mpix/s\n", line_mps);

    /* one quiet frame: the canvas already holds the last flood, so the
     * next present sends the whole canvas once and then nothing — the
     * damage tracker's zero case (last_present_pixels stays what the
     * first present sent) */
    draw_results(fill_mps, text_kps, line_mps);
    fdk_window_present(win);
    unsigned long sent = fdk_window_last_present_pixels(win);
    fdk_window_present(win); /* nothing drawn since: sends nothing */
    unsigned long sent_quiet = fdk_window_last_present_pixels(win);
    printf("perf: last_present_pixels=%lu quiet=%lu frame_pending=%d\n",
           sent, sent_quiet, fdk_window_frame_pending(win) ? 1 : 0);
    fflush(stdout);

    if (interactive) {
        fdk_event ev;
        while (!fdk_window_should_close(win)) {
            if (!fdk_wait_event(&ev, -1))
                break;
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
                ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            if (ev.type == FDK_EVENT_WINDOW_EXPOSE ||
                ev.type == FDK_EVENT_WINDOW_RESIZE) {
                draw_results(fill_mps, text_kps, line_mps);
                fdk_window_present(win);
            }
        }
    }

    fdk_font_destroy(g_font);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
