/*
 * composite_gallery — blend modes, layers, masks and blur on one canvas.
 *
 * Top row: the same orange disc drawn over a blue-and-white backdrop
 * with eight blend modes (source-over, multiply, screen, overlay,
 * darken, lighten, difference, plus), each labelled by a caption bar.
 *
 * Middle: three compositing layers. A group of two overlapping shapes
 * popped at half opacity; the same group popped with multiply; and the
 * group popped through an alpha mask that fades from left to right.
 *
 * Bottom: a path mask group showing stripes through a ring, a picture
 * softened by the standalone blur (the left half sharp, the right half
 * blurred with a region blur), and text drawn additively with a blend
 * mode and opacity.
 */
#include "args.h"
#include <math.h>
#include <stdio.h>

#define BG      FDK_RGB(0x10, 0x12, 0x18)
#define INK_A   FDK_RGB(0x53, 0xE0, 0xD3)
#define INK_B   FDK_RGB(0xE0, 0xA5, 0x3F)
#define INK_C   FDK_RGB(0x9D, 0x4F, 0xEA)
#define INK_D   FDK_RGB(0xE0, 0x6C, 0x6C)
#define INK_E   FDK_RGB(0x8A, 0xB4, 0xF8)
#define WHITE   FDK_RGB(0xFF, 0xFF, 0xFF)

static fdk_path *ring_mask(void);

/* the backdrop: blue on the left half, white on the right half */
static void backdrop(fdk_canvas *cv, double x, double y, double w, double h)
{
    fdk_canvas_fill_rect(cv, (int)x, (int)y, (int)(w / 2), (int)h, FDK_RGB(0x30, 0x60, 0xE0));
    fdk_canvas_fill_rect(cv, (int)(x + w / 2), (int)y, (int)(w - (int)(w / 2)), (int)h, WHITE);
}

/* every coordinate below is content-relative; `ox, oy` is the client
 * origin inside the CSD window canvas (fdk_window_content_rect) */
static void draw(fdk_canvas *cv, int ox, int oy, fdk_font *font)
{
    fdk_canvas_clear(cv, BG);
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, ox, oy);

    /* ---- top row: one disc, eight blend modes ---- */
    static const struct {
        fdk_blend_mode mode;
        const char *name;
    } modes[] = {
        { FDK_BLEND_SOURCE_OVER, "over" },   { FDK_BLEND_MULTIPLY, "multiply" },
        { FDK_BLEND_SCREEN, "screen" },      { FDK_BLEND_OVERLAY, "overlay" },
        { FDK_BLEND_DARKEN, "darken" },      { FDK_BLEND_LIGHTEN, "lighten" },
        { FDK_BLEND_DIFFERENCE, "difference" }, { FDK_BLEND_PLUS, "plus" },
    };
    for (int i = 0; i < 8; i++) {
        double x = 12 + i * 78, y = 12;
        fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
        backdrop(cv, x, y, 66, 56);
        fdk_canvas_set_blend(cv, modes[i].mode);
        fdk_canvas_fill_disc(cv, x + 33, y + 28, 22, FDK_RGB(0xE0, 0x80, 0x30));
        fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
        if (font)
            fdk_canvas_draw_text(cv, font, (int)x, (int)(y + 56 + 14), modes[i].name, -1, INK_E);
    }

    /* ---- middle: layers ---- */
    /* two overlapping shapes inside every layer */
    for (int i = 0; i < 3; i++) {
        double x = 12 + i * 210, y = 92;
        backdrop(cv, x, y, 180, 70);
        if (!fdk_canvas_push_layer(cv, x, y, 180, 70))
            continue;
        fdk_canvas_fill_rect(cv, x + 20, y + 12, 70, 46, INK_C);
        fdk_canvas_fill_disc(cv, x + 110, y + 35, 30, INK_B);
        /* the mask image must outlive the pop: the composite borrows it */
        static uint32_t mask[180 * 70];
        fdk_image fading = { 180, 70, mask };
        fdk_composite how = FDK_COMPOSITE_INIT;
        if (i == 0) {
            how.opacity = 0.5;
        } else if (i == 1) {
            how.blend = FDK_BLEND_MULTIPLY;
        } else {
            /* an alpha mask fading from opaque to clear, left to right */
            for (int yy = 0; yy < 70; yy++)
                for (int xx = 0; xx < 180; xx++)
                    mask[yy * 180 + xx] = 0xffffffu | (unsigned)(255 - xx * 255 / 179) << 24;
            how.mask = &fading;
            how.mask_x = x;
            how.mask_y = y;
        }
        fdk_canvas_pop_layer_ex(cv, &how);
        if (font) {
            const char *label = i == 0 ? "layer, opacity 0.5"
                             : i == 1 ? "layer, multiply"
                                      : "layer, alpha mask";
            fdk_canvas_draw_text(cv, font, (int)x, (int)(y + 70 + 14), label, -1, INK_E);
        }
    }

    /* ---- bottom: a path mask, blur and blended text ---- */
    double y = 190;
    /* stripes seen through a ring-shaped mask (even-odd) */
    if (fdk_canvas_push_mask(cv, ring_mask(), FDK_FILL_EVEN_ODD)) {
        for (int i = 0; i < 9; i++)
            fdk_canvas_fill_rect(cv, 12, (int)y + i * 7, 100, 4, i % 2 ? INK_D : INK_A);
        fdk_canvas_pop_mask(cv);
    }
    /* a picture: sharp on the left, blurred on the right */
    for (int i = 0; i < 9; i++)
        fdk_canvas_fill_rect(cv, 130, (int)y + i * 7, 80, 4, i % 2 ? INK_B : INK_C);
    /* the blur rectangle is in canvas pixels: add the content origin */
    fdk_canvas_blur(cv, 170 + ox, (int)y + oy, 40, 62, 3);
    /* text: additive over the dark background */
    fdk_canvas_set_blend(cv, FDK_BLEND_PLUS);
    fdk_canvas_set_opacity(cv, 0.8);
    if (font)
        fdk_canvas_draw_text(cv, font, 230, (int)y + 30, "Plus", -1, INK_E);
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    fdk_canvas_set_opacity(cv, 1);

    fdk_canvas_restore(cv);
}

/* a ring: an outer square contour and an inner disc contour */
static fdk_path *ring_mask(void)
{
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, 62, 190 + 31);
    for (int k = 1; k <= 48; k++) {
        double a = (double)k / 48 * 2 * M_PI;
        fdk_path_line_to(p, 62 + 30 * cos(a), 221 + 30 * sin(a));
    }
    fdk_path_close(p);
    fdk_path_move_to(p, 62, 221);
    for (int k = 1; k <= 48; k++) {
        double a = (double)k / 48 * 2 * M_PI;
        fdk_path_line_to(p, 62 + 16 * cos(a), 221 + 16 * sin(a));
    }
    fdk_path_close(p);
    return p;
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

    fdk_font *font = fdk_font_load_default(12);
    fdk_window_desc desc = {
        .width = 640,
        .height = 270,
        .title = "FDK composite gallery",
        .app_id = "org.fadeddream.fdk.composite",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        int ox, oy;
        fdk_window_content_rect(win, &ox, &oy, NULL, NULL);
        draw(fdk_window_canvas(win), ox, oy, font);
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
        fdk_font_destroy(font);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_shutdown();
    return 0;
}
