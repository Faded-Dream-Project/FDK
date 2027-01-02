/*
 * color_probe — the colour management protocol of Wayland through FDK,
 * on the mock compositor (tests/mock_compositor.py --scenario color).
 *
 * A window created in Display P3 gets a canvas whose samples are in that
 * space when the compositor takes it: fdk_window_color_space says so,
 * the canvas stores 16 bits, and the compositor is told the surface is
 * Display P3. The picture: the P3 red (255, 0, 0 in P3, a colour sRGB
 * clips), the sRGB red drawn as an sRGB source (converted: 234, 51, 35
 * in P3), and an sRGB grey (unchanged: both spaces share the curve and
 * the grey axis). The mock checks the committed buffer's bytes.
 *
 * The outputs' colour spaces are read from the compositor (output 0:
 * Display P3, SDR; output 1: BT.2020 with PQ, HDR), an ordinary window's
 * surface is described as sRGB, and a window asked for a space this
 * compositor does not name stays sRGB. The program prints RESULT: PASS
 * when its own checks hold.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                     \
    do {                                     \
        if (!(cond)) {                       \
            fails++;                         \
            printf("color_probe: FAIL: ");   \
            printf(__VA_ARGS__);             \
            printf("\n");                    \
        }                                    \
    } while (0)

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    /* the window in Display P3 */
    fdk_window_desc d = {
        .width = 100, .height = 60, .title = "colour",
        .color_space = FDK_COLOR_DISPLAY_P3,
    };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    /* the outputs, as the compositor describes them */
    int n = fdk_window_output_count(win);
    printf("outputs: %d\n", n);
    CHECK(n == 2, "two outputs on the mock, got %d", n);
    for (int i = 0; i < (n > 2 ? 2 : n); i++) {
        fdk_output_color oc = { .size = sizeof oc };
        if (fdk_window_output_color(win, i, &oc) != 0) {
            /* the descriptions may still be on their way: one round of
             * events and again */
            fdk_event ev;
            fdk_wait_event(&ev, 50);
            CHECK(fdk_window_output_color(win, i, &oc) == 0, "output %d: %s", i, fdk_last_error());
        }
        printf("output %d: space %d primaries %u transfer %u min %.4f max %.0f cd/m2 hdr %d\n",
               i, (int)oc.space, oc.primaries, oc.transfer, oc.min_luminance,
               oc.max_luminance, (int)oc.hdr);
        if (i == 0) {
            CHECK(oc.space == FDK_COLOR_DISPLAY_P3 && oc.primaries == 9 && oc.transfer == 9,
                  "output 0 is Display P3: space %d primaries %u transfer %u",
                  (int)oc.space, oc.primaries, oc.transfer);
            CHECK(!oc.hdr && oc.max_luminance == 600 && oc.min_luminance > 0.4 && oc.min_luminance < 0.6,
                  "output 0 is SDR, 0.5..600 cd/m2: hdr %d min %.4f max %.0f",
                  (int)oc.hdr, oc.min_luminance, oc.max_luminance);
        } else if (i == 1) {
            CHECK(oc.space == FDK_COLOR_REC2100_PQ && oc.primaries == 6 && oc.transfer == 11 && oc.hdr,
                  "output 1 is Rec. 2100 PQ: space %d primaries %u transfer %u hdr %d",
                  (int)oc.space, oc.primaries, oc.transfer, (int)oc.hdr);
            CHECK(oc.max_luminance == 1000, "output 1 peaks at 1,000 cd/m2: %.0f", oc.max_luminance);
        }
    }
    fdk_output_color bad = { .size = 1 };
    CHECK(fdk_window_output_color(win, 0, &bad) != 0, "a smaller struct is refused");
    CHECK(fdk_window_output_color(win, 7, &bad) != 0, "no output 7");

    fdk_color_space space = fdk_window_color_space(win);
    printf("window: colour space %d\n", (int)space);
    CHECK(space == FDK_COLOR_DISPLAY_P3, "the window's canvas is in Display P3, got %d", (int)space);
    fdk_canvas *cv = fdk_window_canvas(win);
    CHECK(fdk_canvas_get_color_space(cv) == FDK_COLOR_DISPLAY_P3, "the canvas says Display P3");
    CHECK(fdk_canvas_get_depth(cv) == FDK_CANVAS_16, "the canvas stores 16 bits per channel");
    int x, y, w, h;
    fdk_window_content_rect(win, &x, &y, &w, &h);
    printf("content: %d,%d %dx%d\n", x, y, w, h);
    CHECK(fdk_canvas_fill16(cv, x + 5, y + 5, 20, 20, FDK_COLOR_DISPLAY_P3, 1.0, 0.0, 0.0, 1.0),
          "the P3 red");
    fdk_canvas_fill_rect(cv, x + 35, y + 5, 20, 20, FDK_RGB(255, 0, 0));
    fdk_canvas_fill_rect(cv, x + 65, y + 5, 20, 20, FDK_RGB(128, 128, 128));
    /* the samples: the P3 red itself, the sRGB red converted, the grey */
    const uint16_t *s = fdk_canvas_pixels16(cv);
    int cw = fdk_canvas_width(cv);
    const uint16_t *p3 = s + ((size_t)(y + 10) * cw + x + 10) * 4;
    const uint16_t *sr = s + ((size_t)(y + 10) * cw + x + 45) * 4;
    const uint16_t *gr = s + ((size_t)(y + 10) * cw + x + 75) * 4;
    printf("samples: P3 red %u %u %u; sRGB red %u %u %u; grey %u %u %u\n",
           p3[0], p3[1], p3[2], sr[0], sr[1], sr[2], gr[0], gr[1], gr[2]);
    CHECK(p3[0] == 65535 && p3[1] == 0 && p3[2] == 0, "the P3 red as samples");
    CHECK(sr[0] == 60128 && sr[1] == 13126 && sr[2] == 9081, "the sRGB red converted into P3");
    CHECK(gr[0] == 32896 && gr[1] == 32896 && gr[2] == 32896, "the grey unchanged");
    /* the sRGB view of the window's canvas: the P3 red clips to red */
    const fdk_color *view = fdk_canvas_pixels(cv);
    fdk_color v = view[(size_t)(y + 10) * cw + x + 10];
    CHECK(v == FDK_RGB(255, 0, 0), "the sRGB view clips the P3 red: %08x", v);
    fdk_window_present(win);

    /* an sRGB window: its surface is described as sRGB */
    fdk_window_desc plain = { .width = 40, .height = 30, .title = "sRGB" };
    fdk_window *p = fdk_window_create(&plain);
    CHECK(p && fdk_window_color_space(p) == FDK_COLOR_SRGB, "an ordinary window is sRGB");
    fdk_window_destroy(p);
    /* a space the compositor does not name (its manager advertises no
     * BT.1886 curve, so Rec. 2020 cannot be described): the window stays
     * sRGB */
    fdk_window_desc rec = { .width = 40, .height = 30, .title = "2020",
                            .color_space = FDK_COLOR_REC2020 };
    fdk_window *r = fdk_window_create(&rec);
    CHECK(r && fdk_window_color_space(r) == FDK_COLOR_SRGB,
          "a window in a space the compositor does not name stays sRGB: %d",
          r ? (int)fdk_window_color_space(r) : -1);
    if (r)
        fdk_window_destroy(r);

    /* the frames: the mock closes the window after the first */
    fdk_event ev;
    for (int i = 0; i < 100 && !fdk_window_should_close(win); i++)
        fdk_wait_event(&ev, 50);
    fdk_window_destroy(win);
    fdk_shutdown();
    if (!fails)
        printf("RESULT: PASS\n");
    else
        printf("RESULT: FAIL (%d)\n", fails);
    return fails ? 1 : 0;
}
