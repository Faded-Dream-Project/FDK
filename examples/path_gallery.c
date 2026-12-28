/*
 * path_gallery — the complete public canvas path API on one canvas.
 *
 * Left column: fills. Two overlapping circles under both fill rules
 * (nonzero keeps the lens, even-odd cuts it out), a quadratic arch and
 * a cubic heart shape.
 *
 * Middle column: the three stroke joins on a sharp star point (miter,
 * round, bevel) and the three caps on open lines (butt, round,
 * square).
 *
 * Right column: dashes with offsets on a ring, a dashed cubic spiral
 * with round caps, and a closed triangle stroked as a ring.
 *
 * Everything is built through fdk_path_* and drawn with
 * fdk_canvas_fill_path / fdk_canvas_stroke_path.
 */
#include "args.h"
#include <math.h>

#define BG      FDK_RGB(0x10, 0x12, 0x18)
#define INK_A   FDK_RGB(0x53, 0xE0, 0xD3)
#define INK_B   FDK_RGB(0xE0, 0xA5, 0x3F)
#define INK_C   FDK_RGB(0x9D, 0x4F, 0xEA)
#define INK_D   FDK_RGB(0xE0, 0x6C, 0x6C)
#define INK_E   FDK_RGB(0x8A, 0xB4, 0xF8)

/* a five-pointed star outline centred at (cx, cy) */
static fdk_path *star(double cx, double cy, double r, double ox, double oy)
{
    fdk_path *p = fdk_path_create();
    for (int i = 0; i < 10; i++) {
        double a = -M_PI / 2 + i * M_PI / 5;
        double rr = (i & 1) ? r * 0.45 : r;
        double x = ox + cx + rr * cos(a), y = oy + cy + rr * sin(a);
        if (i == 0)
            fdk_path_move_to(p, x + ox, y + oy);
        else
            fdk_path_line_to(p, x + ox, y + oy);
    }
    fdk_path_close(p);
    return p;
}

/* every coordinate below is content-relative; `ox, oy` is the client
 * origin inside the CSD window canvas (fdk_window_content_rect) */
static void draw(fdk_canvas *cv, int ox, int oy)
{
    fdk_canvas_clear(cv, BG);

    /* ---- fills: both rules on overlapping circles ---- */
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, 70 + ox, 70 + oy);
    fdk_path_cubic_to(p, 70 - 45 + ox, 70 - 40 + oy, 70 + ox, 70 + 52 + oy, 70 + ox, 70 + 12 + oy);
    fdk_path_cubic_to(p, 70 + ox, 70 + 52 + oy, 70 + 45 + ox, 70 - 40 + oy, 70 + ox, 70 + oy);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, INK_C);
    fdk_path_destroy(p);

    for (int i = 0; i < 2; i++) {
        p = fdk_path_create();
        double cx = 26 + i * 22, cy = 155;
        for (int k = 0; k < 17; k++) {
            double a = (double)k / 16 * 2 * M_PI;
            double x = cx + 18 * cos(a), y = cy + 18 * sin(a);
            if (k == 0)
                fdk_path_move_to(p, x + ox, y + oy);
            else
                fdk_path_line_to(p, x + ox, y + oy);
        }
        fdk_path_close(p);
        fdk_canvas_fill_path(cv, p, i ? FDK_FILL_EVEN_ODD : FDK_FILL_NONZERO,
                             i ? INK_A : INK_B);
        fdk_path_destroy(p);
    }

    p = fdk_path_create();
    fdk_path_move_to(p, 14 + ox, 220 + oy);
    fdk_path_quadratic_to(p, 70 + ox, 168 + oy, 126 + ox, 220 + oy);
    fdk_path_close(p);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, INK_A);
    fdk_path_destroy(p);

    /* ---- joins: the same sharp star point, three ways ---- */
    fdk_stroke_style js = FDK_STROKE_STYLE_INIT;
    js.width = 5;
    static const fdk_stroke_join joins[3] = {
        FDK_JOIN_MITER, FDK_JOIN_ROUND, FDK_JOIN_BEVEL
    };
    static const fdk_color jcols[3] = { INK_B, INK_A, INK_D };
    for (int i = 0; i < 3; i++) {
        p = star(168 + i * 48, 82, 36, ox, oy);
        js.join = joins[i];
        js.miter_limit = 6;
        fdk_canvas_stroke_path(cv, p, &js, jcols[i]);
        fdk_path_destroy(p);
    }

    /* ---- caps: three open lines with the same start and end ---- */
    static const fdk_stroke_cap caps[3] = {
        FDK_CAP_BUTT, FDK_CAP_ROUND, FDK_CAP_SQUARE
    };
    static const fdk_color ccols[3] = { INK_E, INK_B, INK_C };
    for (int i = 0; i < 3; i++) {
        p = fdk_path_create();
        fdk_path_move_to(p, 142 + ox, 156 + i * 34 + oy);
        fdk_path_line_to(p, 232 + ox, 156 + i * 34 + oy);
        fdk_stroke_style cs = FDK_STROKE_STYLE_INIT;
        cs.width = 14;
        cs.cap = caps[i];
        fdk_canvas_stroke_path(cv, p, &cs, ccols[i]);
        fdk_path_destroy(p);
    }

    /* ---- dashes: one ring, three phases ---- */
    p = fdk_path_create();
    for (int k = 0; k < 25; k++) {
        double a = (double)k / 24 * 2 * M_PI;
        double x = 290 + 34 * cos(a), y = 82 + 34 * sin(a);
        if (k == 0)
            fdk_path_move_to(p, x + ox, y + oy);
        else
            fdk_path_line_to(p, x + ox, y + oy);
    }
    fdk_path_close(p);
    fdk_stroke_style ds = FDK_STROKE_STYLE_INIT;
    ds.width = 8;
    ds.cap = FDK_CAP_ROUND;
    double dash[2] = { 1, 9 };
    ds.dash = dash;
    ds.dash_count = 2;
    static const fdk_color dcols[3] = { INK_A, INK_B, INK_C };
    for (int i = 0; i < 3; i++) {
        ds.dash_offset = i * (10.0 / 3);
        fdk_path *q = fdk_path_create();
        fdk_path_move_to(q, 258 + i * 24 + ox, 46 + oy);
        fdk_path_line_to(q, 258 + i * 24 + ox, 120 + oy);
        fdk_canvas_stroke_path(cv, q, &ds, dcols[i]);
        fdk_path_destroy(q);
    }
    fdk_canvas_stroke_path(cv, p, &ds, INK_E);
    fdk_path_destroy(p);

    /* ---- a dashed spiral of cubics with round caps ---- */
    p = fdk_path_create();
    fdk_path_move_to(p, 396 + ox, 140 + oy);
    for (int i = 0; i < 6; i++) {
        double t = (double)i / 6 * M_PI;
        double r = 44 - i * 6;
        fdk_path_cubic_to(p, 396 + r * cos(t) + ox, 92 + r * sin(t) + oy, 396 - r * cos(t + 1) + ox, 92 - r * sin(t + 1) + oy, 396 + ox, 92 + oy);
    }
    fdk_stroke_style ss = FDK_STROKE_STYLE_INIT;
    ss.width = 4;
    ss.cap = FDK_CAP_ROUND;
    ss.join = FDK_JOIN_ROUND;
    double sd[2] = { 6, 4 };
    ss.dash = sd;
    ss.dash_count = 2;
    ss.dash_offset = 3;
    fdk_canvas_stroke_path(cv, p, &ss, INK_B);
    fdk_path_destroy(p);

    /* ---- a closed ring: joins everywhere, no caps ---- */
    p = fdk_path_create();
    fdk_path_move_to(p, 492 + ox, 56 + oy);
    fdk_path_line_to(p, 530 + ox, 56 + oy);
    fdk_path_line_to(p, 492 + ox, 96 + oy);
    fdk_path_close(p);
    fdk_stroke_style ts = FDK_STROKE_STYLE_INIT;
    ts.width = 7;
    ts.join = FDK_JOIN_ROUND;
    fdk_canvas_stroke_path(cv, p, &ts, INK_D);
    fdk_path_destroy(p);

    /* a filled star to close the gallery */
    p = star(552, 82, 30, ox, oy);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, INK_E);
    fdk_path_destroy(p);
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
        .height = 260,
        .title = "FDK path gallery",
        .app_id = "org.fadeddream.fdk.paths",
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
        int ox, oy;
        fdk_window_content_rect(win, &ox, &oy, NULL, NULL);
        draw(fdk_window_canvas(win), ox, oy);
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
