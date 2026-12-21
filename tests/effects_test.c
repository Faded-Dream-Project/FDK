#include "fdk_internal.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef FDK_TEST_XCB
static Display *fdk__x11_display(void) { return XOpenDisplay(NULL); }
#else
extern Display *fdk__x11_display(void);
#endif
extern Window fdk__x11_xid(const fdk_window *);
#define CHECK(t) do { if (!(t)) { fprintf(stderr, "effects:%d %s\n", __LINE__, #t); return 1; } } while (0)
#define WHITE FDK_RGB(255,255,255)
#define BLACK FDK_RGB(0,0,0)

static int scene(fdk_canvas *cv)
{
    fdk_canvas_clear(cv, BLACK);
    fdk_canvas_fill_disc(cv, 30.25, 28.75, 22.5, WHITE);
    fdk_round_box card = {70.25,4.5,52.5,49.75,{4,14,21,0}};
    CHECK(!fdk_box_contains(card, 70.3, 4.6));
    CHECK(fdk_box_contains(card, 70.3, 54));
    CHECK(!fdk_box_contains(card, 122.75, 30));
    fdk_canvas_paint_box(cv, card, 0, WHITE);
    card.x += 64;
    CHECK(fdk_canvas_push_clip(cv, card));
    fdk_canvas_fill_rect(cv, 0, 0, 320, 192, FDK_RGB(230,70,30));
    CHECK(fdk_canvas_push_clip(cv, (fdk_round_box){128,0,64,64,{0}}));
    fdk_canvas_set_clip(cv, 0, 0, 0, 0);
    fdk_canvas_fill_rect(cv, 0, 0, 320, 192, WHITE);
    CHECK(fdk_canvas_pop_clip(cv));
    CHECK(fdk_canvas_pop_clip(cv));
    CHECK(!fdk_canvas_pop_clip(cv));
    card.x += 64;
    fdk_canvas_paint_box(cv, card, 2.25, WHITE);
    fdk_canvas_draw_ring(cv, 286, 28, 20, 2, WHITE);
    fdk_canvas_gradient(cv, (fdk_round_box){0,64,101,32,{0}},
                        (fdk_gradient){.5,64.5,100.5,64.5,BLACK,WHITE,false});
    fdk_canvas_gradient(cv, (fdk_round_box){110,64,70,70,{0}},
                        (fdk_gradient){145.5,99.5,175.5,99.5,WHITE,BLACK,true});
    fdk_canvas_gradient(cv, (fdk_round_box){0,100,101,32,{0}},
                        (fdk_gradient){.5,100.5,100.5,100.5,0x00ff0000,0xff0000ff,false});
    fdk_color edge[] = {0x00ff0000, 0xff0000ff};
    fdk_image strip = {.w=2, .h=1, .pixels=edge};
    fdk_canvas_draw_image_scaled(cv, &strip, 0, 150, 3, 1);
    fdk_color stripe[] = {WHITE, BLACK, WHITE};
    strip = (fdk_image){.w=3, .h=1, .pixels=stripe};
    fdk_canvas_draw_image_scaled(cv, &strip, 0, 152, 1, 1);
    strip.w = 1;
    fdk_canvas_draw_image_at(cv, &strip, .25, 154, 1, 1);
    fdk_round_box b = {205,85,80,74,{16,12,10,8}};
    CHECK(fdk_canvas_shadow(cv, b, 0, 5, 14, false, 0xafffffff));
    fdk_canvas_paint_box(cv, b, 0, FDK_RGB(44,100,164));
    CHECK(fdk_canvas_shadow(cv, b, 0, 3, 9, true, 0xcc000000));
    return 0;
}

static int blur_test(void)
{
    fdk_canvas *cv = fdk_canvas_create(128, 128);
    CHECK(cv);
    fdk_round_box b = {32,32,64,64,{0}};
    CHECK(fdk_canvas_shadow(cv, b, 0, 0, 15, false, WHITE));
    unsigned long sum = 0;
    for (int i = 0; i < 128*128; i++) {
        unsigned a = fdk_color_a(fdk_canvas_pixels(cv)[i]);
        sum += a;
        CHECK(a == fdk_color_a(fdk_canvas_pixels(cv)[128*128-1-i]));
    }
    double energy = sum / (255.0 * 64 * 64);
    printf("blur energy %.7f\n", energy);
    CHECK(fabs(energy-1) < .001);
    CHECK(!fdk_canvas_shadow(cv,b,0,0,129,false,WHITE));
    for (int i = 0; i < 16; i++)
        CHECK(fdk_canvas_push_clip(cv,b));
    CHECK(!fdk_canvas_push_clip(cv,b));
    for (int i = 0; i < 16; i++)
        CHECK(fdk_canvas_pop_clip(cv));
    CHECK(!fdk_canvas_push_clip(cv,(fdk_round_box){NAN,0,1,1,{0}}));
    fdk_canvas_destroy(cv);
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc == 4 && blur_test() == 0);
    bool wl = strcmp(argv[1], "wayland") == 0;
    bool gl = strcmp(argv[1], "glx") == 0;
    CHECK(fdk_init(wl ? FDK_PLATFORM_WAYLAND : FDK_PLATFORM_X11) == 0);
    fdk_set_gpu(gl);
    fdk_window_desc desc = {.width=320, .height=192, .title="Effects"};
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win && fdk_gpu_active(win) == gl);
    if (wl) {
        /* xdg_surface.configure supplies the first drawable buffer. */
        fdk_event ev;
        uint64_t deadline = fdk_time_ms() + 5000;
        do {
            CHECK(fdk_time_ms() < deadline);
            CHECK(fdk_wait_event(&ev, 5000));
        } while (ev.type != FDK_EVENT_WINDOW_EXPOSE);
    }
    fdk_canvas *cv = fdk_window_canvas(win);
    CHECK(scene(cv) == 0);
    CHECK(fdk_canvas_write_ppm(cv, argv[2]) == 0);
    fdk_window_present(win);
    CHECK(fdk_canvas_damage_count(cv) == 0);
    for (int i = 0; i < 10; i++)
        fdk_window_present(win);
    if (wl) {
        uint64_t deadline = fdk_time_ms() + 5000;
        while (fdk_window_frame_pending(win)) {
            fdk_event ev;
            CHECK(fdk_time_ms() < deadline);
            fdk_wait_event(&ev, 25);
        }
    } else {
        Display *d = fdk__x11_display();
        Window xid = fdk__x11_xid(win);
        CHECK(d);
        XImage *image = NULL;
        uint64_t deadline = fdk_time_ms() + 3000;
        do {
            if (image)
                XDestroyImage(image);
            XSync(d, False);
            image = XGetImage(d,xid,0,0,320,192,AllPlanes,ZPixmap);
            CHECK(image);
        } while ((XGetPixel(image,30,28)&0xffffff) != 0xffffff && fdk_time_ms()<deadline);
        for (int y = 0; y < 192; y++)
            for (int x = 0; x < 320; x++)
                fdk_canvas_pixels(cv)[y*320+x] = (uint32_t)XGetPixel(image,x,y) | 0xff000000;
        XDestroyImage(image);
        CHECK(fdk_canvas_write_ppm(cv, argv[3]) == 0);
#ifdef FDK_TEST_XCB
        XCloseDisplay(d);
#endif
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
