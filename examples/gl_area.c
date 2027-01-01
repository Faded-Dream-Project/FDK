/*
 * gl_area.c — OpenGL content inside a widget window. A GL area sits
 * between ordinary widgets (a label and a button) and draws a
 * depth-tested, rotating triangle; the button pauses and resumes it.
 * The window itself presents on the CPU (the usual widget path): the
 * area's pixels are composited into the canvas like any widget's.
 *
 * Without a GL context (no EGL on the display) the example says so and
 * draws the same picture with the canvas instead — the fallback an
 * application can offer.
 *
 *   --frames N     animate N frames and exit        --dump FILE.ppm
 *   --backend x11|wayland
 * FDK_GPU=1 in the environment presents the window through GL; the
 * area draws the same way on either present path.
 */
#include "args.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the GL entry points the drawing uses, through the area */
typedef void (*fn_clear_color)(float, float, float, float);
typedef void (*fn_clear)(unsigned);
typedef void (*fn_begin)(unsigned);
typedef void (*fn_end)(void);
typedef void (*fn_vertex3f)(float, float, float);
typedef void (*fn_color3f)(float, float, float);
typedef void (*fn_enable)(unsigned);
typedef void (*fn_depth_func)(unsigned);
typedef void (*fn_matrix_mode)(unsigned);
typedef void (*fn_load_identity)(void);
typedef void (*fn_ortho)(double, double, double, double, double, double);
typedef void (*fn_rotatef)(float, float, float, float);
typedef void (*fn_translatef)(float, float, float);
typedef const unsigned char *(*fn_get_string)(unsigned);

static struct {
    fn_clear_color ClearColor;
    fn_clear Clear;
    fn_begin Begin;
    fn_end End;
    fn_vertex3f Vertex3f;
    fn_color3f Color3f;
    fn_enable Enable;
    fn_depth_func DepthFunc;
    fn_matrix_mode MatrixMode;
    fn_load_identity LoadIdentity;
    fn_ortho Ortho;
    fn_rotatef Rotatef;
    fn_translatef Translatef;
    fn_get_string GetString;
} G;

static bool load_gl(fdk_widget *area)
{
    struct { const char *name; void **slot; } tab[] = {
        { "glClearColor", (void **)&G.ClearColor },   { "glClear", (void **)&G.Clear },
        { "glBegin", (void **)&G.Begin },             { "glEnd", (void **)&G.End },
        { "glVertex3f", (void **)&G.Vertex3f },       { "glColor3f", (void **)&G.Color3f },
        { "glEnable", (void **)&G.Enable },           { "glDepthFunc", (void **)&G.DepthFunc },
        { "glMatrixMode", (void **)&G.MatrixMode },   { "glLoadIdentity", (void **)&G.LoadIdentity },
        { "glOrtho", (void **)&G.Ortho },             { "glRotatef", (void **)&G.Rotatef },
        { "glTranslatef", (void **)&G.Translatef },   { "glGetString", (void **)&G.GetString },
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        fdk_gl_proc p = fdk_gl_area_proc(area, tab[i].name);
        if (!p)
            return false;
        memcpy(tab[i].slot, &p, sizeof p);
    }
    return true;
}

enum { GL_DEPTH_TEST = 0x0B71, GL_LEQUAL = 0x0203, GL_QUADS = 0x0007, GL_TRIANGLES = 0x0004,
       GL_PROJECTION = 0x1701, GL_MODELVIEW = 0x1700, GL_RENDERER = 0x1F01,
       GL_COLOR_BUFFER_BIT = 0x4000, GL_DEPTH_BUFFER_BIT = 0x0100 };

static double angle;
static fdk_widget *label;

/* the label follows the animation: a widget next to the area updates
 * from inside the render callback */
static void note_frames(void)
{
    char text[64];
    snprintf(text, sizeof text, "angle %.0f degrees", angle * 180.0 / 3.141592653589793);
    fdk_widget_set_text(label, text);
}

static void render(fdk_widget *area, int w, int h, void *user)
{
    (void)area;
    (void)user;
    G.MatrixMode(GL_PROJECTION);
    G.LoadIdentity();
    G.Ortho(0.0, w, h, 0.0, -1.0, 1.0); /* pixel coordinates, y down */
    G.MatrixMode(GL_MODELVIEW);
    G.LoadIdentity();
    G.Enable(GL_DEPTH_TEST);
    G.DepthFunc(GL_LEQUAL);
    G.ClearColor(0.08f, 0.09f, 0.14f, 1.f);
    G.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    /* a square behind the triangle: depth decides what covers what */
    G.Color3f(0.25f, 0.30f, 0.42f);
    G.Begin(GL_QUADS);
    G.Vertex3f(w * 0.2f, h * 0.15f, -0.5f);
    G.Vertex3f(w * 0.8f, h * 0.15f, -0.5f);
    G.Vertex3f(w * 0.8f, h * 0.85f, -0.5f);
    G.Vertex3f(w * 0.2f, h * 0.85f, -0.5f);
    G.End();

    /* the rotating triangle, each corner its own colour */
    G.Translatef(w * 0.5f, h * 0.5f, 0.f);
    G.Rotatef((float)(angle * 180.0 / 3.141592653589793), 0.f, 0.f, 1.f);
    float r = (float)(w < h ? w : h) * 0.3f;
    G.Begin(GL_TRIANGLES);
    G.Color3f(0.95f, 0.30f, 0.35f);
    G.Vertex3f(0.f, -r, 0.f);
    G.Color3f(0.35f, 0.85f, 0.95f);
    G.Vertex3f(r * 0.866f, r * 0.5f, 0.f);
    G.Color3f(0.98f, 0.85f, 0.35f);
    G.Vertex3f(-r * 0.866f, r * 0.5f, 0.f);
    G.End();
    note_frames();
}

/* the same picture without GL: the canvas fallback */
static void fallback_draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    (void)focused;
    (void)user;
    int x, y, width, height;
    fdk_widget_rect(w, &x, &y, &width, &height);
    fdk_canvas_fill_rect(cv, x, y, width, height, 0xff161720u);
    fdk_canvas_fill_rect(cv, x + width / 5, y + height * 3 / 20, width * 3 / 5, height * 7 / 10,
                         0xff404d6bu);
    double a = angle;
    double cx = x + width / 2.0, cy = y + height / 2.0;
    double r = (width < height ? width : height) * 0.3;
    fdk_path *tri = fdk_path_create();
    if (!tri)
        return;
    fdk_path_move_to(tri, cx + r * sin(a), cy - r * cos(a));
    fdk_path_line_to(tri, cx + r * sin(a + 2.0944), cy - r * cos(a + 2.0944));
    fdk_path_line_to(tri, cx + r * sin(a + 4.1888), cy - r * cos(a + 4.1888));
    fdk_path_close(tri);
    fdk_canvas_fill_path(cv, tri, FDK_FILL_NONZERO, 0xfff25661u);
    fdk_path_destroy(tri);
}

static bool paused;

static void on_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    paused = !paused;
    printf("gl area: %s\n", paused ? "paused" : "resumed");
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
        .title = "FDK GL area",
        .width = 560,
        .height = 420,
        .app_id = "org.fadeddream.fdk.gl_area",
        .resizable = true,
        .min_width = 320,
        .min_height = 240,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget *area = fdk_gl_area_create(root, 400, 280);
    bool gl = area != NULL;
    if (gl) {
        fdk_widget_set_expand(area, true);
        fdk_gl_area_set_render(area, render, NULL);
        if (load_gl(area) && G.GetString)
            printf("gl area: GL renderer %s\n", (const char *)G.GetString(GL_RENDERER));
        printf("gl area: drawing through OpenGL, window presented by %s\n",
               fdk_gpu_active(win) ? "GL" : "the CPU");
    } else {
        printf("gl area: no GL context here (%s): the canvas fallback draws the picture\n",
               fdk_last_error());
        area = fdk_widget_add(root, FDK_W_CUSTOM);
        fdk_custom_hooks hooks = { .draw = fallback_draw };
        fdk_widget_set_custom(area, &hooks, NULL);
        fdk_widget_set_expand(area, true);
    }
    label = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(label, "angle 0 degrees");
    fdk_widget *button = fdk_widget_add(root, FDK_W_BUTTON);
    fdk_widget_set_text(button, "pause / resume");
    fdk_widget_handlers handlers = { .on_click = on_click };
    fdk_widget_set_handlers(button, &handlers, NULL);
    fdk_widget_frame(win);
    if (getenv("FDK_WIDGET_DEBUG")) {
        int bx, by, bw, bh;
        fdk_widget_rect(button, &bx, &by, &bw, &bh);
        printf("widget: button at (%d, %d) %dx%d\n", bx, by, bw, bh);
    }

    fdk_event ev;
    unsigned errors = 0;
    while (!fdk_window_should_close(win)) {
        if (!paused)
            angle += 0.02;
        if (gl) {
            fdk_gl_area_render(area);
            if (fdk_gl_area_last_error(area) != errors) {
                errors = fdk_gl_area_last_error(area);
                if (errors)
                    fprintf(stderr, "gl area: GL error 0x%x in the render\n", errors);
            }
        } else {
            fdk_widget_invalidate(area);
        }
        fdk_widget_frame(win);
        if (args.frames > 0 && !args.wait_close && --args.frames == 0)
            break;
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            /* every event reaches the widgets: the button's click pauses
             * and resumes the animation (its handler runs here) */
            fdk_widget_dispatch(win, &ev);
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
                fdk_window_request_close(win);
        } while (fdk_next_event(&ev));
    }
    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0)
        fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
