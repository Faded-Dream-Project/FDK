/*
 * draw_primitives — every Phase 1 renderer primitive on one canvas.
 *
 * Checkerboard, line fan, concentric circle outlines, filled circle, a
 * blending panel (translucent red over translucent blue over black) and a
 * clipped fill. The layout is deterministic: the self-tests sample it
 * point by point.
 */
#include "args.h"

#define CHECK_A   FDK_RGB(0x1A, 0x1A, 0x24)
#define CHECK_B   FDK_RGB(0x24, 0x24, 0x2E)
#define FAN       FDK_RGB(0x53, 0xE0, 0xD3)
#define CIRCLES   FDK_RGB(0xE0, 0xA5, 0x3F)
#define FILLED    FDK_RGB(0x9D, 0x4F, 0xEA)
#define PANEL_BG  FDK_RGB(0x00, 0x00, 0x00)
#define BLEND_R   FDK_RGBA(255, 0, 0, 160)
#define BLEND_B   FDK_RGBA(0, 0, 255, 160)
#define OUTLINE   FDK_RGB(0x8A, 0x8A, 0x9A)
#define CLIP_FILL FDK_RGB(0x33, 0x33, 0x44)

/* endpoints of the 24 fan lines, precomputed (no libm needed) */
static const int fan_pts[24][2] = {
    { 200, 0 },    { 193, 39 },  { 173, 75 },  { 141, 106 },
    { 100, 130 },  { 52, 145 },  { 0, 150 },   { -52, 145 },
    { -100, 130 }, { -141, 106 }, { -173, 75 }, { -193, 39 },
    { -200, 0 },   { -193, -39 }, { -173, -75 }, { -141, -106 },
    { -100, -130 }, { -52, -145 }, { 0, -150 }, { 52, -145 },
    { 100, -130 }, { 141, -106 }, { 173, -75 }, { 193, -39 },
};

static void draw(fdk_canvas *cv)
{
    int w = fdk_canvas_width(cv);
    int h = fdk_canvas_height(cv);

    /* checkerboard: 8px cells */
    for (int cy = 0; cy < h; cy += 8)
        for (int cx = 0; cx < w; cx += 8)
            fdk_canvas_fill_rect(cv, cx, cy, 8, 8,
                                ((cx / 8 + cy / 8) & 1) ? CHECK_B : CHECK_A);

    /* line fan from the center */
    for (int i = 0; i < 24; i++)
        fdk_canvas_draw_line(cv, w / 2, h / 2, w / 2 + fan_pts[i][0],
                            h / 2 + fan_pts[i][1], FAN);

    /* concentric circle outlines */
    for (int r = 12; r <= 48; r += 12)
        fdk_canvas_draw_circle(cv, 160, 120, r, CIRCLES);

    /* a filled circle */
    fdk_canvas_fill_circle(cv, 480, 120, 40, FILLED);

    /* blending panel: black base, translucent red, translucent blue on top */
    fdk_canvas_fill_rect(cv, 220, 300, 200, 140, PANEL_BG);
    fdk_canvas_draw_rect(cv, 220, 300, 200, 140, OUTLINE);
    fdk_canvas_fill_rect(cv, 240, 320, 90, 90, BLEND_R);
    fdk_canvas_fill_rect(cv, 290, 350, 90, 90, BLEND_B);

    /* clipping: only the clip rectangle receives the fill */
    fdk_canvas_set_clip(cv, 60, 380, 60, 40);
    fdk_canvas_fill_rect(cv, 50, 370, 100, 60, CLIP_FILL);
    fdk_canvas_set_clip(cv, 0, 0, 0, 0); /* reset */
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

    fdk_window_desc desc = {
        .width = 640,
        .height = 480,
        .title = "FDK primitives",
        .app_id = "org.fadeddream.fdk.primitives",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(fdk_window_canvas(win));
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    if (args.dump &&
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
