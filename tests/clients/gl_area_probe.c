/*
 * gl_area_probe — OpenGL content inside a widget window: a GL area on
 * a CPU-presented window (its own context), on a GL-presented window
 * (a context sharing objects with the presentation context), what the
 * canvas and the X server show, animation, idle frames, a size change,
 * transparency, error reporting, two areas, the input hook, and the
 * release in either order. Needs a display and a GL context (software
 * rendering under Xvfb is fine): when none comes up the probe reports
 * itself as skipped, honestly, and exits 0. Prints RESULT lines.
 */
#include "args.h"
#include "../src/fdk_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

static void check(const char *what, int ok)
{
    printf("RESULT: %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        fails++;
}

#define RED 0xffff0000u
#define GREEN 0xff00ff00u
#define CYAN 0xff00ffffu

static fdk_color cpx(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels((fdk_canvas *)cv)[y * (int)fdk_canvas_stride(cv) + x];
}

/* the GL entry points the probe's render callbacks draw with */
typedef void (*fn_clear_color)(float, float, float, float);
typedef void (*fn_clear)(unsigned);
typedef void (*fn_begin)(unsigned);
typedef void (*fn_end)(void);
typedef void (*fn_vertex3f)(float, float, float);
typedef void (*fn_color4f)(float, float, float, float);
typedef void (*fn_enable)(unsigned);
typedef void (*fn_disable)(unsigned);
typedef void (*fn_matrix_mode)(unsigned);
typedef void (*fn_load_identity)(void);
typedef void (*fn_ortho)(double, double, double, double, double, double);
typedef unsigned (*fn_get_error)(void);
typedef const unsigned char *(*fn_get_string)(unsigned);

static struct {
    fn_clear_color ClearColor;
    fn_clear Clear;
    fn_begin Begin;
    fn_end End;
    fn_vertex3f Vertex3f;
    fn_color4f Color4f;
    fn_enable Enable;
    fn_disable Disable;
    fn_matrix_mode MatrixMode;
    fn_load_identity LoadIdentity;
    fn_ortho Ortho;
    fn_get_error GetError;
    fn_get_string GetString;
} G;

static bool load_gl(fdk_widget *area)
{
    struct { const char *name; void **slot; } tab[] = {
        { "glClearColor", (void **)&G.ClearColor },
        { "glClear", (void **)&G.Clear },
        { "glBegin", (void **)&G.Begin },
        { "glEnd", (void **)&G.End },
        { "glVertex3f", (void **)&G.Vertex3f },
        { "glColor4f", (void **)&G.Color4f },
        { "glEnable", (void **)&G.Enable },
        { "glDisable", (void **)&G.Disable },
        { "glMatrixMode", (void **)&G.MatrixMode },
        { "glLoadIdentity", (void **)&G.LoadIdentity },
        { "glOrtho", (void **)&G.Ortho },
        { "glGetError", (void **)&G.GetError },
        { "glGetString", (void **)&G.GetString },
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        fdk_gl_proc p = fdk_gl_area_proc(area, tab[i].name);
        if (!p)
            return false;
        memcpy(tab[i].slot, &p, sizeof p);
    }
    return true;
}

/* the pattern: the left half red, the right half in a colour that
 * changes with the frame counter (animation); a depth-tested square
 * in the middle that must stay behind the half it loses to */
static int renders, last_w, last_h;
static int input_calls;
static bool input_seen_down;

static void pattern(fdk_widget *area, int w, int h, void *user)
{
    (void)area;
    const float *right = user;
    renders++;
    last_w = w;
    last_h = h;
    G.Disable(0x0B71 /* GL_DEPTH_TEST */);
    G.MatrixMode(0x1701 /* GL_PROJECTION */);
    G.LoadIdentity();
    G.Ortho(0.0, w, h, 0.0, -1.0, 1.0); /* pixel coordinates, y down */
    G.MatrixMode(0x1700 /* GL_MODELVIEW */);
    G.LoadIdentity();
    G.ClearColor(right[0], right[1], right[2], 1.f);
    G.Clear(0x4000u | 0x0100u | 0x0400u);
    G.Color4f(1.f, 0.f, 0.f, 1.f);
    G.Begin(0x0007 /* GL_QUADS */);
    G.Vertex3f(0.f, 0.f, 0.f);
    G.Vertex3f(w / 2.f, 0.f, 0.f);
    G.Vertex3f(w / 2.f, (float)h, 0.f);
    G.Vertex3f(0.f, (float)h, 0.f);
    G.End();
}

static void transparent(fdk_widget *area, int w, int h, void *user)
{
    (void)area; (void)w; (void)h; (void)user;
    renders++;
    G.ClearColor(0.5f, 0.f, 0.f, 0.5f);
    G.Clear(0x4000u);
}

static void broken(fdk_widget *area, int w, int h, void *user)
{
    (void)area; (void)w; (void)h; (void)user;
    renders++;
    G.ClearColor(0.f, 0.f, 1.f, 1.f);
    G.Clear(0x4000u);
    G.Enable(0x7fff); /* not a capability: GL_INVALID_ENUM */
}

static bool on_input(fdk_widget *area, const fdk_event *ev, void *user)
{
    (void)area; (void)user;
    input_calls++;
    if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down)
        input_seen_down = true;
    return true;
}

/* what the X server shows in the window (X11 only). A Wayland window has
 * no X window: its native id is 0, and the compositor keeps the window's
 * pixels to itself (no screen capture protocol in this build), so the
 * shown frame of a GL window cannot be read there — the probe says so
 * instead of asking X for a window that is not one. */
#ifdef FDK_HAVE_XCB
#include <X11/Xlib.h>
#include <X11/Xutil.h>
static bool window_pixel(fdk_window *win, int x, int y, uint32_t *out)
{
    if (!fdk_window_native_id(win))
        return false; /* not an X11 window */
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return false;
    int w, h;
    fdk_window_get_size(win, &w, &h);
    XSync(dpy, False);
    XImage *image = XGetImage(dpy, (Window)fdk_window_native_id(win), 0, 0, (unsigned)w,
                             (unsigned)h, AllPlanes, ZPixmap);
    bool ok = image != NULL;
    if (ok)
        *out = 0xff000000u | (uint32_t)(XGetPixel(image, x, y) & 0xffffff);
    if (image)
        XDestroyImage(image);
    XCloseDisplay(dpy);
    return ok;
}
#else
static bool window_pixel(fdk_window *win, int x, int y, uint32_t *out)
{
    (void)win; (void)x; (void)y; (void)out;
    return false;
}
#endif

static fdk_window *make_window(int gpu, int w, int h, const char *title)
{
    fdk_set_gpu(gpu);
    fdk_window_desc desc = { .width = w, .height = h, .title = title, .csd = FDK_CSD_OFF };
    return fdk_window_create(&desc);
}

/* the area's rect as the layout assigned it */
static bool area_rect(fdk_widget *area, int *x, int *y, int *w, int *h)
{
    fdk_widget_rect(area, x, y, w, h);
    return *w > 8 && *h > 8;
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    fdk_example_parse(&args, argc, argv);
    if (fdk_init(args.platform) != 0) {
        printf("RESULT: FAIL: fdk_init: %s\n", fdk_last_error());
        return 1;
    }

    /* ------------------------------------------------ a CPU-presented window */
    fdk_window *win = make_window(0, 300, 260, "FDK GL area probe, CPU window");
    check("a CPU-presented window", win != NULL);
    if (!win) {
        fdk_shutdown();
        return 1;
    }
    /* the environment may request GL presentation for every window
     * (FDK_RENDER=gpu): the invariant is that the area changes nothing */
    bool gpu0 = fdk_gpu_active(win);
    printf("INFO: the first window presents by %s\n", gpu0 ? "GL" : "the CPU");
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget *area = fdk_gl_area_create(root, 200, 120);
    if (!area) {
        printf("RESULT: SKIPPED: no GL context for an area here (%s)\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 0;
    }
    check("the area is a custom widget", fdk_widget_get_type(area) == FDK_W_CUSTOM);
    check("the area does not change how the window presents", fdk_gpu_active(win) == gpu0);
    check("GL entry points through the area", load_gl(area));
    check("the area reports itself available", fdk_gl_area_available(area));
    if (G.GetString)
        printf("INFO: GL renderer %s\n", (const char *)G.GetString(0x1F01 /* GL_RENDERER */));
    static const float cyan[3] = { 0.f, 1.f, 1.f }, green[3] = { 0.f, 1.f, 0.f };
    check("a render callback", fdk_gl_area_set_render(area, pattern, (void *)cyan));
    fdk_widget *button = fdk_widget_add(root, FDK_W_BUTTON);
    fdk_widget_set_text(button, "below");
    fdk_widget_frame(win);
    fdk_canvas *cv = fdk_window_canvas(win);
    int x, y, w, h;
    if (area_rect(area, &x, &y, &w, &h)) {
        check("the area got its preferred size", w == 200 && h == 120);
        check("the canvas shows the GL pixels: left red", cpx(cv, x + w / 4, y + h / 2) == RED);
        check("the canvas shows the GL pixels: right cyan", cpx(cv, x + w * 3 / 4, y + h / 2) == CYAN);
        check("the top and bottom rows are drawn (no flipped readback)",
              cpx(cv, x + w / 4, y + 2) == RED && cpx(cv, x + w * 3 / 4, y + h - 3) == CYAN);
        check("the pixels stop at the area's rectangle",
              cpx(cv, x + w / 4, y - 3) != RED && cpx(cv, x + w / 4, y + h + 3) != RED);
        int bx, by, bw, bh;
        fdk_widget_rect(button, &bx, &by, &bw, &bh);
        check("the widget below the area is drawn where it belongs",
              by >= y + h && cpx(cv, bx + bw / 2, by + bh / 2) != RED && cpx(cv, bx + bw / 2, by + bh / 2) != CYAN);
    } else {
        check("the area was laid out", false);
    }
    check("the render callback saw the rectangle", last_w == w && last_h == h && renders == 1);

    /* an idle frame does not render; a request does */
    fdk_widget_frame(win);
    check("an idle frame does not render the area", renders == 1);
    fdk_gl_area_render(area);
    fdk_widget_frame(win);
    check("a render request renders once", renders == 2);

    /* animation: the right half turns green */
    fdk_gl_area_set_render(area, pattern, (void *)green);
    fdk_widget_frame(win);
    check("a changed callback renders with the new drawing",
          renders == 3 && cpx(cv, x + w * 3 / 4, y + h / 2) == GREEN && cpx(cv, x + w / 4, y + h / 2) == RED);

    /* a size change reallocates the framebuffer */
    fdk_widget_set_size(area, 120, 80);
    fdk_widget_frame(win);
    int nx, ny, nw, nh;
    if (area_rect(area, &nx, &ny, &nw, &nh)) {
        check("a size change reaches the layout", nw == 120 && nh == 80);
        check("the framebuffer follows the size",
              last_w == 120 && last_h == 80 && cpx(cv, nx + nw / 4, ny + nh / 2) == RED &&
              cpx(cv, nx + nw * 3 / 4, ny + nh / 2) == GREEN);
    } else {
        check("the resized area was laid out", false);
    }
    x = nx; y = ny; w = nw; h = nh;

    /* the input hook */
    check("an input callback", fdk_gl_area_set_input(area, on_input, NULL));
    fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    ev.as.button.x = x + 5;
    ev.as.button.y = y + 5;
    ev.as.button.button = 1;
    ev.as.button.down = true;
    ev.as.button.count = 1;
    check("the area's input callback consumes a press on it",
          fdk_widget_dispatch(win, &ev) && input_calls == 1 && input_seen_down);

    /* transparency: a half-red clear composited over the background */
    fdk_gl_area_set_render(area, transparent, NULL);
    fdk_widget_frame(win);
    fdk_color bg = cpx(cv, x + w / 4, y - 3);
    fdk_color got = cpx(cv, x + w / 4, y + h / 2);
    unsigned er = (unsigned)(((bg >> 16 & 255) * 127 + 255 * 128) / 255);
    unsigned eg = (unsigned)((bg >> 8 & 255) * 127 / 255);
    unsigned eb = (unsigned)((bg & 255) * 127 / 255);
    int close = (got >> 24) == 0xff && abs((int)(got >> 16 & 255) - (int)er) <= 2 &&
                abs((int)(got >> 8 & 255) - (int)eg) <= 2 && abs((int)(got & 255) - (int)eb) <= 2;
    check("half-transparent GL pixels composite un-premultiplied", close);
    if (!close)
        printf("INFO: transparent pixel %08x, background %08x\n", got, bg);

    /* error reporting */
    fdk_gl_area_set_render(area, broken, NULL);
    fdk_widget_frame(win);
    check("a GL error in the render is reported", fdk_gl_area_last_error(area) == 0x0500);
    check("the rest of the frame is drawn despite the error", cpx(cv, x + w / 2, y + h / 2) == 0xff0000ffu);
    fdk_gl_area_set_render(area, pattern, (void *)cyan);
    fdk_widget_frame(win);
    check("a clean render clears the error", fdk_gl_area_last_error(area) == 0);
    if (G.GetError)
        check("the area's GL errors do not leak into later calls", G.GetError() == 0);

    /* a second area in the same window shares the context */
    fdk_widget *area2 = fdk_gl_area_create(root, 60, 40);
    check("a second area in the window", area2 != NULL);
    if (area2) {
        fdk_gl_area_set_render(area2, pattern, (void *)green);
        fdk_widget_frame(win);
        int x2, y2, w2, h2;
        if (area_rect(area2, &x2, &y2, &w2, &h2))
            check("both areas draw", cpx(cv, x2 + w2 / 4, y2 + h2 / 2) == RED &&
                                       cpx(cv, x2 + w2 * 3 / 4, y2 + h2 / 2) == GREEN);
        else
            check("the second area was laid out", false);
        /* destroying one area leaves the other and the window intact */
        fdk_widget_destroy(area2);
        fdk_widget_frame(win);
        check("the first area survives the second's destruction", fdk_gl_area_available(area) &&
                                                                    cpx(cv, x + w / 4, y + h / 2) == RED);
    }
    fdk_gl_area_set_render(area, pattern, (void *)cyan);
    fdk_widget_frame(win);
    {
        /* the fence on the area's context, and a lost context: the
         * area's framebuffer is gone with it, the loss and the recovery
         * are reported, and the picture is drawn again on the new one */
        fdk_color before = cpx(cv, x + w / 4, y + h / 2);
        check("the area's fence is signalled", fdk_gl_area_sync(area, 0) && !fdk_gl_area_sync(NULL, 0));
        fdk__gl_simulate_loss_at(1);
        fdk_gl_area_render(area);
        fdk_widget_frame(win);
        bool lost = false, regained = false;
        fdk_event ev;
        /* a window with a presentation context recovers it at its next
         * present already; one without, when the area draws again */
        while (fdk_next_event(&ev)) {
            if (ev.window == win && ev.type == FDK_EVENT_GL_CONTEXT_LOST && ev.as.gl.areas)
                lost = true;
            if (ev.window == win && ev.type == FDK_EVENT_GL_CONTEXT_REGAINED && ev.as.gl.areas)
                regained = true;
        }
        check("the loss of the area's context is reported, with the area named", lost);
        check("the area is unavailable until the context is back", !fdk_gl_area_available(area));
        fdk_gl_area_render(area);
        fdk_widget_frame(win);
        while (fdk_next_event(&ev)) {
            if (ev.window == win && ev.type == FDK_EVENT_GL_CONTEXT_REGAINED && ev.as.gl.areas)
                regained = true;
        }
        check("the recovery of the area's context is reported", regained);
        check("the area draws the same picture on the recovered context",
              fdk_gl_area_available(area) && cpx(cv, x + w / 4, y + h / 2) == before);
    }

    {
        /* texture import and export: a picture as a texture, read back
         * as a picture; opaque and transparent pixels exact, the others
         * within the premultiplied quantization */
        fdk_image img = { 7, 5, NULL };
        uint32_t pixels[35];
        for (int i = 0; i < 35; i++) {
            unsigned a = (unsigned)(i * 37 % 256), c = (unsigned)(i * 29 % 256);
            if (i % 3 == 0)
                a = 255;
            if (i % 5 == 0)
                a = 0;
            pixels[i] = (a << 24) | (c << 16) | ((255 - c) << 8) | ((c * 3) & 255);
        }
        img.pixels = pixels;
        unsigned tex = 0;
        check("a picture becomes a texture", fdk_gl_area_texture_from_image(area, &img, &tex) && tex != 0);
        fdk_image back;
        check("the texture becomes a picture", fdk_gl_area_image_from_texture(area, tex, 7, 5, &back) &&
                                                 back.w == 7 && back.h == 5);
        if (back.pixels) {
            int exact = 0, within = 0, off = 0, opaque = 0, transparent = 0;
            for (int i = 0; i < 35; i++)
                opaque += (pixels[i] >> 24) == 255, transparent += (pixels[i] >> 24) == 0;
            for (int i = 0; i < 35; i++) {
                uint32_t want = pixels[i], got = back.pixels[i];
                if (got == want) {
                    exact++;
                    continue;
                }
                unsigned a = want >> 24;
                if (a == 0) {
                    /* a transparent pixel loses its colour, as the area's own do */
                    if (got == 0)
                        exact++;
                    else
                        off++;
                    continue;
                }
                unsigned prem[3];
                unsigned ch[3] = { want >> 16 & 255, want >> 8 & 255, want & 255 };
                for (int k = 0; k < 3; k++)
                    prem[k] = (ch[k] * a + 127) / 255;
                uint32_t expect = a << 24;
                for (int k = 0; k < 3; k++) {
                    unsigned v = (prem[k] * 255u + a / 2) / a;
                    expect |= (v > 255 ? 255u : v) << (16 - 8 * k);
                }
                if (got == expect)
                    within++;
                else
                    off++;
            }
            /* the translucent ones that happen to survive the premultiplication
             * come back exact as well; none may miss the quantization */
            check("opaque and transparent pixels come back exact", exact >= opaque + transparent);
            check("the others within the premultiplied quantization", within + exact == 35 && off == 0);
            if (off)
                printf("RESULT: %d pixels off\n", off);
        }
        fdk_image_free(&back);
        void (*delete_textures)(int, const unsigned *) = (void *)fdk_gl_area_proc(area, "glDeleteTextures");
        if (delete_textures)
            delete_textures(1, &tex);
        check("NULL arguments are refused", !fdk_gl_area_texture_from_image(NULL, &img, &tex) &&
                                              !fdk_gl_area_texture_from_image(area, NULL, &tex) &&
                                              !fdk_gl_area_texture_from_image(area, &img, NULL) &&
                                              !fdk_gl_area_image_from_texture(NULL, tex, 7, 5, &back) &&
                                              !fdk_gl_area_image_from_texture(area, 0, 7, 5, &back) &&
                                              !fdk_gl_area_image_from_texture(area, tex, 7, 5, NULL));
    }

    /* bad arguments */
    check("a NULL parent is refused", fdk_gl_area_create(NULL, 10, 10) == NULL);
    check("a zero size is refused", fdk_gl_area_create(root, 0, 10) == NULL);
    check("NULL is not an area", !fdk_gl_area_available(NULL) && !fdk_gl_area_set_render(NULL, pattern, NULL) &&
                                 !fdk_gl_area_set_input(NULL, on_input, NULL) && !fdk_gl_area_make_current(NULL) &&
                                 fdk_gl_area_proc(NULL, "glClear") == NULL && fdk_gl_area_last_error(NULL) == 0);

    /* the window goes first, with an area alive */
    fdk_window_destroy(win);

    /* ------------------------------------------------ a GL-presented window */
    fdk_window *gwin = make_window(1, 300, 260, "FDK GL area probe, GL window");
    check("a second window", gwin != NULL);
    if (gwin) {
        int gpu = fdk_gpu_active(gwin);
        fdk_widget *groot = fdk_widget_create(gwin);
        fdk_widget *garea = fdk_gl_area_create(groot, 200, 120);
        check("an area on the GL window", garea != NULL);
        if (garea) {
            check("the GL window's presentation path is unchanged", fdk_gpu_active(gwin) == gpu);
            fdk_gl_area_set_render(garea, pattern, (void *)cyan);
            fdk_widget_frame(gwin);
            fdk_canvas *gcv = fdk_window_canvas(gwin);
            int gx, gy, gw, gh;
            if (area_rect(garea, &gx, &gy, &gw, &gh)) {
                check("the GL window's canvas holds the area", cpx(gcv, gx + gw / 4, gy + gh / 2) == RED);
                uint32_t shown = 0;
                if (gpu && fdk_window_native_id(gwin) && window_pixel(gwin, gx + gw / 4, gy + gh / 2, &shown))
                    check("the X server shows the area on the GL window", shown == RED);
                else if (gpu && fdk_window_native_id(gwin))
                    check("the GL window could be captured", false);
                else if (gpu)
                    printf("RESULT: SKIPPED: the compositor's copy of the GL window cannot be read on "
                           "%s (no screen capture protocol there); the canvas holds the area, which is "
                           "checked above\n",
                           fdk_backend_name());
                else
                    printf("INFO: the GL window presents on the CPU here; its GPU present path is not verified\n");
            } else {
                check("the GL window's area was laid out", false);
            }
            fdk_widget_destroy(garea);
            fdk_widget_frame(gwin);
            check("the window draws on after the area is gone", fdk_gpu_active(gwin) == gpu);
        }
        fdk_window_destroy(gwin);
    }

    fdk_shutdown();
    printf("RESULT: %s: %d failure(s)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
