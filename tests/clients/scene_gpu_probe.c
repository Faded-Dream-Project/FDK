/*
 * scene_gpu_probe — a scene drawn through GL and through the canvas,
 * compared pixel by pixel. Needs a display and a GL context (software
 * rendering under Xvfb is fine): when no context comes up the GL part
 * is reported as skipped, honestly, and only the CPU path is checked.
 * Prints RESULT lines.
 *
 * Scenes: a rectangle, a circle and a stroked path in a rotated group,
 * a rounded rectangle, a scaled-up image with transparent pixels, a
 * layer at half opacity, a clipped circle, a circle under a
 * non-uniform scale and a plus-blended rectangle over it. Then a
 * partial frame (one node moved), the CPU fallback (a blend mode the
 * GPU path does not draw), a second window sharing the scene, and the
 * release of everything.
 */
#include "args.h"
#include "../src/fdk_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the main window and its reference picture */
#define PW 240
#define PH 480

static int fails;

static void check(const char *what, int ok)
{
    printf("RESULT: %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        fails++;
}

#define WHITE 0xffffffffu
#define BLACK 0xff000000u
#define RED 0xffff0000u
#define GREEN 0xff00ff00u
#define BLUE 0xff0000ffu

static fdk_color px(const fdk_image *im, int x, int y)
{
    return im->pixels[y * im->w + x];
}

static fdk_color cpx(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels((fdk_canvas *)cv)[y * (int)fdk_canvas_stride(cv) + x];
}

/* an ARGB8888 picture as a PPM (the dump flag) */
static void write_ppm(const char *path, const uint32_t *pixels, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char rgb[3] = { (unsigned char)(pixels[i] >> 16), (unsigned char)(pixels[i] >> 8),
                                 (unsigned char)pixels[i] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* what the X server shows in the window (X11 only), as an image: the
 * final copy of a GPU frame is verified here, which the frame's own
 * readback cannot see */
#ifdef FDK_HAVE_XCB
#include <X11/Xlib.h>
#include <X11/Xutil.h>
static bool window_picture(fdk_window *win, fdk_image *out)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
        return false;
    int w, h;
    fdk_window_get_size(win, &w, &h);
    XSync(dpy, False);
    XImage *image = XGetImage(dpy, (Window)fdk_window_native_id(win), 0, 0, (unsigned)w,
                             (unsigned)h, AllPlanes, ZPixmap);
    bool ok = image != NULL;
    uint32_t *pixels = malloc((size_t)w * h * sizeof *pixels);
    if (ok && pixels) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                pixels[y * w + x] = 0xff000000u | (uint32_t)(XGetPixel(image, x, y) & 0xffffff);
        out->w = w;
        out->h = h;
        out->pixels = pixels;
    } else {
        free(pixels);
        ok = false;
    }
    if (image)
        XDestroyImage(image);
    XCloseDisplay(dpy);
    return ok;
}
#else
static bool window_picture(fdk_window *win, fdk_image *out)
{
    (void)win;
    (void)out;
    return false;
}
#endif

/* Present, then let the frame reach the screen before it is read back.
 * Wayland shows a window's first frame only after the compositor's
 * configure (a present made before it is kept and committed on it) and
 * paces the commits: a frame presented while the compositor still owes
 * the previous one waits for the answer. The probe has no event loop of
 * its own, so after a present it waits, without presenting again, until
 * nothing is pending: the frame has then been drawn and committed. On
 * X11 nothing is ever pending and this returns at once. */
static void present(fdk_window *win)
{
    fdk_window_present(win);
    fdk_event ev;
    for (int waited = 0; fdk_window_frame_pending(win) && waited < 5000; waited += 50)
        fdk_wait_event(&ev, 50);
}

/* a window with the toolkit's own title bar: the scene lies in the
 * content area, the chrome (which the canvas holds) over the frame */
static void decorated_window(fdk_scene *sc, const char *dump)
{
    fdk_window_desc desc = { .width = 240, .height = 200, .title = "FDK scene GPU probe, decorated",
                             .csd = FDK_CSD_ON };
    fdk_window *win = fdk_window_create(&desc);
    check("a decorated window", win != NULL);
    if (!win)
        return;
    check("attached to the decorated window", fdk_window_set_scene(win, sc));
    present(win);
    fdk_image shot;
    check("readback of the decorated window", fdk_scene_readback(sc, win, &shot));
    int x, y, w, h;
    fdk_window_content_rect(win, &x, &y, &w, &h);
    if (dump) {
        char path[4096];
        snprintf(path, sizeof path, "%s.deco.ppm", dump);
        write_ppm(path, shot.pixels, shot.w, shot.h);
    }
    printf("RESULT: %s: the content area is (%d, %d) %dx%d in a %dx%d window\n",
           x > 0 || y > 0 ? "PASS" : "FAIL", x, y, w, h, shot.w, shot.h);
    if (x <= 0 && y <= 0)
        fails++;
    if (fails == 0) {
        fdk_color *canvas = fdk_canvas_pixels(fdk_window_canvas(win));
        int chrome_ok = 1, content_ok = 1;
        /* the title bar and the edges: the canvas's own pixels, row for row */
        for (int j = 0; j < shot.h; j++)
            for (int i = 0; i < shot.w; i++)
                if ((j < y || i < x || i >= x + w || j >= y + h) &&
                    shot.pixels[j * shot.w + i] != canvas[j * shot.w + i])
                    chrome_ok = 0;
        /* the scene's origin is the content area's: the rectangle, the
         * rounded rectangle and the ellipse, shifted by (x, y) */
        /* (the rectangle moved by 10 in the partial-frame step) */
        content_ok = px(&shot, x + 36, y + 40) == RED && px(&shot, x + 160, y + 40) == 0xff2020ffu &&
                     px(&shot, x + 35, y + 172) == 0xff00ccccu &&
                     px(&shot, x + 105, y + 105) == 0xff00aaaau /* the clip, under the offset */;
        check("the chrome around the content area is the canvas's own picture", chrome_ok);
        check("the scene starts at the content area's origin", content_ok);
        printf("RESULT: title bar (5, 5): frame %08x canvas %08x; content (%d, %d): frame %08x\n",
               px(&shot, 5, 5), canvas[5 * shot.w + 5], x + 36, y + 40, px(&shot, x + 36, y + 40));
#ifdef FDK_HAVE_XCB
        fdk_image shown;
        if (fdk_window_native_id(win) && window_picture(win, &shown)) {
            int differ = 0;
            for (int i = 0; i < shot.w * shot.h; i++)
                if ((shown.pixels[i] & 0xffffff) != (shot.pixels[i] & 0xffffff))
                    differ++;
            check("the decorated window shows its frame", differ == 0);
            fdk_image_free(&shown);
        }
#endif
    }
    fdk_image_free(&shot);
    fdk_window_destroy(win);
}

/* windows and the scenes they show: destruction in either order,
 * detaching, sharing, and frames with nothing to do */
static void window_lifecycle(void)
{
    /* a scene destroyed while a window shows it */
    fdk_scene *s1 = fdk_scene_create();
    fdk_node *r1 = fdk_node_create(s1, FDK_NODE_RECT);
    fdk_node_set_rect(r1, 0, 0, 40, 30, 0, RED);
    fdk_window_desc d1 = { .width = 40, .height = 30, .title = "FDK scene lifecycle 1",
                           .csd = FDK_CSD_OFF };
    fdk_window *w1 = fdk_window_create(&d1);
    check("lifecycle: a window with a scene", w1 && fdk_window_set_scene(w1, s1));
    present(w1);
    printf("INFO: lifecycle window 1 drew by %s\n", fdk_scene_last_path(s1) == FDK_SCENE_GPU ? "GL" : "the CPU");
    check("the first frame is whole", fdk_window_last_present_pixels(w1) == 40 * 30);
    fdk_scene_destroy(s1);
    check("a destroyed scene leaves its window without one", fdk_window_get_scene(w1) == NULL);
    /* the counter reports the last present that sent something (it
     * stays after a quiet one, as perf_flood checks), so a quiet frame
     * is shown by the canvas having no damage left to send */
    present(w1);
    check("a quiet frame leaves no damage", fdk_canvas_damage_count(fdk_window_canvas(w1)) == 0);
    fdk_canvas_fill_rect(fdk_window_canvas(w1), 0, 0, 40, 30, GREEN);
    present(w1);
    check("immediate-mode drawing works on the window again",
          fdk_window_last_present_pixels(w1) == 40 * 30);
    fdk_window_destroy(w1);

    /* a window destroyed while it shows a scene */
    fdk_scene *s2 = fdk_scene_create();
    fdk_node *r2 = fdk_node_create(s2, FDK_NODE_RECT);
    fdk_node_set_rect(r2, 0, 0, 40, 30, 0, RED);
    fdk_window *w2 = fdk_window_create(&d1);
    check("lifecycle: a second window", w2 && fdk_window_set_scene(w2, s2));
    present(w2);
    fdk_window_destroy(w2);
    fdk_canvas *cv = fdk_canvas_create(40, 30);
    check("the scene draws after its window went", fdk_scene_draw(s2, cv) && cpx(cv, 10, 10) == RED);
    fdk_canvas_destroy(cv);
    fdk_scene_destroy(s2);

    /* a scene shared by two windows, then detached from one */
    fdk_scene *s3 = fdk_scene_create();
    fdk_node *r3 = fdk_node_create(s3, FDK_NODE_RECT);
    fdk_node_set_rect(r3, 0, 0, 40, 30, 0, BLUE);
    fdk_window *w3 = fdk_window_create(&d1), *w4 = fdk_window_create(&d1);
    check("lifecycle: two more windows", w3 && w4);
    check("attached to the first", fdk_window_set_scene(w3, s3));
    present(w3);
    check("attached to the second as well", fdk_window_set_scene(w4, s3));
    present(w4);
    check("both windows show it", fdk_window_get_scene(w3) == s3 && fdk_window_get_scene(w4) == s3);
    fdk_node_set_rect(r3, 5, 5, 40, 30, 0, BLUE);
    present(w3);
    check("the first window redraws the change", fdk_window_last_present_pixels(w3) > 0);
    check("detached from the first", fdk_window_set_scene(w3, NULL) && fdk_window_get_scene(w3) == NULL);
    present(w4);
    check("the second keeps it", fdk_window_get_scene(w4) == s3);
    check("detached from the second by hand", fdk_window_set_scene(w4, NULL) &&
                                                  fdk_window_get_scene(w4) == NULL);
    fdk_window_destroy(w3);
    fdk_window_destroy(w4);
    fdk_scene_destroy(s3);

    /* idle frames, then a change */
    fdk_scene *s4 = fdk_scene_create();
    fdk_node *r4 = fdk_node_create(s4, FDK_NODE_RECT);
    fdk_node_set_rect(r4, 0, 0, 20, 20, 0, RED);
    fdk_window *w5 = fdk_window_create(&d1);
    check("lifecycle: a window for idle frames", w5 && fdk_window_set_scene(w5, s4));
    present(w5);
    unsigned long whole = fdk_window_last_present_pixels(w5);
    printf("INFO: lifecycle window 5 drew by %s (gpu window %d)\n",
           fdk_scene_last_path(s4) == FDK_SCENE_GPU ? "GL" : "the CPU", fdk_gpu_active(w5));
    present(w5);
    present(w5);
    check("two quiet frames leave no damage", fdk_canvas_damage_count(fdk_window_canvas(w5)) == 0);
    fdk_node_set_rect(r4, 30, 20, 20, 20, 0, RED);
    fdk_rect dr[4];
    int dn = fdk_scene_damage(s4, 40, 30, dr, 4);
    printf("INFO: the move's damage: %d rectangles (%d,%d %dx%d", dn, dn > 0 ? dr[0].x : -1,
           dn > 0 ? dr[0].y : -1, dn > 0 ? dr[0].w : -1, dn > 0 ? dr[0].h : -1);
    for (int i = 1; i < dn && i < 4; i++)
        printf(", (%d,%d %dx%d)", dr[i].x, dr[i].y, dr[i].w, dr[i].h);
    printf(")\n");
    present(w5);
    unsigned long moved = fdk_window_last_present_pixels(w5);
    printf("INFO: after the move, window 5 drew by %s\n",
           fdk_scene_last_path(s4) == FDK_SCENE_GPU ? "GL" : "the CPU");
    printf("INFO: the whole frame sent %lu pixels, the move %lu\n", whole, moved);
    check("a moved node redraws its two places only", moved > 0 && moved < whole);
    /* an image node destroyed and a new one made at once (often at the
     * same address): the new one's picture, never the old one's */
    uint32_t red[4] = { RED, RED, RED, RED }, blue[4] = { BLUE, BLUE, BLUE, BLUE };
    fdk_image red_image = { 2, 2, red }, blue_image = { 2, 2, blue };
    fdk_node *i1 = fdk_node_create(s4, FDK_NODE_IMAGE);
    check("a red image node", fdk_node_set_image(i1, &red_image, 0, 0, 10, 10));
    present(w5);
    fdk_image shot;
    bool red_shown = fdk_scene_readback(s4, w5, &shot) && px(&shot, 2, 2) == RED;
    fdk_image_free(&shot);
    fdk_node_destroy(i1);
    fdk_node *i2 = fdk_node_create(s4, FDK_NODE_IMAGE);
    check("a blue image node in its place", fdk_node_set_image(i2, &blue_image, 0, 0, 10, 10));
    present(w5);
    bool blue_shown = fdk_scene_readback(s4, w5, &shot) && px(&shot, 2, 2) == BLUE;
    fdk_image_free(&shot);
    check("the destroyed image's texture is not reused", red_shown && blue_shown);
    fdk_window_destroy(w5);
    fdk_scene_destroy(s4);
}

/* the scenes of the probe, built the same way into two scenes: one for
 * the canvas (the reference) and one for the window */
static void build(fdk_scene *sc)
{
    fdk_node *g = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_transform(g, fdk_matrix_multiply(fdk_matrix_translation(20, 30),
                                                  fdk_matrix_rotation(0.2)));
    fdk_node *r = fdk_node_create_child(g, FDK_NODE_RECT);
    fdk_node_set_rect(r, 0, 0, 60, 30, 0, RED);
    fdk_node *c = fdk_node_create_child(g, FDK_NODE_CIRCLE);
    fdk_node_set_circle(c, 30, 15, 12, GREEN);
    fdk_node *p = fdk_node_create_child(g, FDK_NODE_PATH);
    fdk_path *path = fdk_path_create();
    fdk_path_move_to(path, 70, 0);
    fdk_path_line_to(path, 100, 0);
    fdk_path_line_to(path, 70, 30);
    fdk_path_close(path);
    fdk_node_set_path(p, path, BLUE, BLACK, 2);
    fdk_path_destroy(path);
    /* a rounded rectangle */
    fdk_node *rr = fdk_node_create(sc, FDK_NODE_RECT);
    fdk_node_set_rect(rr, 120, 20, 80, 40, 12, 0xff2020ffu);
    /* six small paths (rasters for the atlas's smallest slots, their
     * quads drawn together) and one larger than an atlas slot (a
     * texture of its own) */
    for (int i = 0; i < 6; i++) {
        fdk_node *t = fdk_node_create(sc, FDK_NODE_PATH);
        fdk_path *tri = fdk_path_create();
        fdk_path_move_to(tri, 0, 10);
        fdk_path_line_to(tri, 10, 0);
        fdk_path_line_to(tri, 20, 10);
        fdk_path_close(tri);
        fdk_node_set_path(t, tri, i % 2 ? GREEN : RED, BLACK, 1);
        fdk_path_destroy(tri);
        fdk_node_set_transform(t, fdk_matrix_translation(150 + i * 14, 140 + (i % 3) * 8));
    }
    fdk_node *huge = fdk_node_create(sc, FDK_NODE_PATH);
    fdk_path *big_path = fdk_path_create();
    fdk_path_move_to(big_path, 0, 0);
    fdk_path_line_to(big_path, 230, 0);
    fdk_path_line_to(big_path, 0, 300);
    fdk_path_close(big_path);
    fdk_node_set_path(huge, big_path, 0x80000000u, 0xff00ff00u, 1);
    fdk_path_destroy(big_path);
    fdk_node_set_transform(huge, fdk_matrix_translation(5, 200));
    /* an image with transparent pixels, scaled up */
    fdk_node *im = fdk_node_create(sc, FDK_NODE_IMAGE);
    uint32_t pixels[4] = { RED, 0x00000000u, 0x00000000u, RED };
    fdk_image img = { 2, 2, pixels };
    fdk_node_set_image(im, &img, 130, 80, 40, 40);
    /* a layer of two overlapping rectangles at half opacity */
    fdk_node *layer = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_layer(layer, true);
    fdk_node_set_opacity(layer, 0.5);
    fdk_node *a = fdk_node_create_child(layer, FDK_NODE_RECT);
    fdk_node_set_rect(a, 20, 90, 40, 30, 0, RED);
    fdk_node *b = fdk_node_create_child(layer, FDK_NODE_RECT);
    fdk_node_set_rect(b, 40, 90, 40, 30, 0, BLUE);
    /* a clip around a circle that would stick out */
    fdk_node *clipped = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_clip(clipped, 100, 100, 30, 20);
    fdk_node *big = fdk_node_create_child(clipped, FDK_NODE_CIRCLE);
    fdk_node_set_circle(big, 115, 110, 20, 0xff00aaaau);
    /* a circle under a non-uniform scale: an ellipse */
    fdk_node *ell = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_transform(ell, fdk_matrix_scaling(1.5, 0.75));
    fdk_node *c2 = fdk_node_create_child(ell, FDK_NODE_CIRCLE);
    fdk_node_set_circle(c2, 40, 230, 20, 0xff00ccccu);
    /* half-intensity blue added over the ellipse's middle */
    fdk_node *plus = fdk_node_create(sc, FDK_NODE_RECT);
    fdk_node_set_blend(plus, FDK_BLEND_PLUS);
    fdk_node_set_rect(plus, 50, 165, 40, 15, 0, 0x800000ffu);
}

/* compare the GPU frame with the reference (the canvas's picture):
 * interior pixels agree within a few levels, the anti-aliased rims may
 * differ more but are few */
static int compare(const fdk_image *gpu, const fdk_image *ref, const char *what)
{
    int w = gpu->w, h = gpu->h, worse = 0, far = 0;
    int worst = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            fdk_color A = gpu->pixels[y * w + x];
            fdk_color B = ref->pixels[y * w + x];
            int d = 0;
            for (int shift = 0; shift <= 24; shift += 8) {
                int dd = (int)((A >> shift) & 255) - (int)((B >> shift) & 255);
                if (dd < 0)
                    dd = -dd;
                if (dd > d)
                    d = dd;
            }
            if (d > worst)
                worst = d;
            if (d > 8)
                worse++;
            if (d > 48)
                far++;
        }
    /* the rims: the canvas quantises edge coverage to 16 levels and the
     * GPU computes the exact area, so rim pixels differ a little. At
     * most 0.5% of the window may differ by more than 8 levels, and no
     * pixel by more than 48. */
    printf("RESULT: %s: %s: %d of %d pixels differ by more than 8 (%d by more than 48), worst %d\n",
           worse * 200 <= w * h && far == 0 ? "PASS" : "FAIL", what, worse, w * h, far, worst);
    if (worse * 200 > w * h || far)
        fails++;
    return worse;
}

/* The statistics, the fence and a lost context: a partial frame makes
 * and uploads no texture, the fence is signalled after a frame, a
 * context that fails to be made current sends the frame to the CPU and
 * the two events, and the frame after the recovery is the picture again
 * with its textures made anew. */
static void context_checks(fdk_window *win, fdk_scene *sc, const fdk_image *expect)
{
    fdk_scene_stats st;
    bool lost = false, regained = false;
    fdk_event ev;
    /* the small paths' rasters are in the atlas (a page texture of its
     * own, a sub-image upload each, their quads drawn per page); the
     * image and the big path's raster are textures uploaded once. With
     * FDK_SCENE_ATLAS=0 every raster is a texture of its own. */
    const char *atlas_env = getenv("FDK_SCENE_ATLAS");
    bool atlas = !atlas_env || strcmp(atlas_env, "0") != 0;
    check("the statistics read", fdk_scene_get_stats(win, &st) && st.frames_gl >= 2 && st.frames_cpu >= 1 &&
          st.batches >= st.frames_gl && st.quads >= st.batches &&
          st.textures_created == (atlas ? 3u : 9u) &&
          st.texture_uploads == (atlas ? 2u : 9u) && st.atlas_uploads == (atlas ? 7u : 0u) &&
          st.texture_batches >= (atlas ? 1u : 0u) &&
          st.texture_bytes > (atlas ? (uint64_t)1024 * 1024 * 4 : 0u));
    printf("INFO: frames %llu/%llu batches %llu quads %llu textures %llu uploads %llu bytes %llu offscreen %llu "
           "atlas uploads %llu texture batches %llu\n",
               (unsigned long long)st.frames_gl, (unsigned long long)st.frames_cpu, (unsigned long long)st.batches,
               (unsigned long long)st.quads, (unsigned long long)st.textures_created,
               (unsigned long long)st.texture_uploads, (unsigned long long)st.texture_bytes,
               (unsigned long long)st.offscreen_passes, (unsigned long long)st.atlas_uploads,
               (unsigned long long)st.texture_batches);
    check("the statistics refuse a NULL window or buffer",
          !fdk_scene_get_stats(NULL, &st) && !fdk_scene_get_stats(win, NULL));
    /* a partial frame: the first node is redrawn where it is; nothing
     * is made or uploaded again */
    fdk_node *first = fdk_node_first_child(fdk_scene_root(sc));
    fdk_scene_get_stats(win, &st);
    fdk_node_invalidate(first);
    present(win);
    check("a partial frame after the statistics were read", fdk_scene_get_stats(win, &st) && st.frames_gl == 1);
    if (st.frames_gl == 1)
        check("the partial frame made and uploaded no texture",
              st.textures_created == 0 && st.texture_uploads == 0 && st.atlas_uploads == 0 &&
              st.offscreen_passes <= 1);
    /* the fence: polled and waited, signalled after a frame */
    check("the fence is signalled after a frame",
          fdk_window_gl_sync(win, 0) && fdk_window_gl_sync(win, -1) && !fdk_window_gl_sync(NULL, 0));
    /* the loss: the next attempt to make the context current fails */
    fdk__gl_simulate_loss_at(1);
    fdk_node_invalidate(first); /* the frame is drawn, and its context fails */
    present(win);
    check("a lost context sends the frame to the CPU",
          fdk_scene_last_path(sc) == FDK_SCENE_CPU && !fdk_gpu_active(win));
    while (fdk_next_event(&ev))
        if (ev.window == win && ev.type == FDK_EVENT_GL_CONTEXT_LOST)
            lost = true;
        else if (ev.window == win && ev.type == FDK_EVENT_GL_CONTEXT_REGAINED)
            regained = true;
    check("the loss is reported once, the recovery not yet", lost && !regained);
    fdk_node_invalidate(first);
    present(win);
    check("the context is made again and the GPU draws", fdk_scene_last_path(sc) == FDK_SCENE_GPU &&
                                                             fdk_gpu_active(win));
    while (fdk_next_event(&ev))
        if (ev.window == win && ev.type == FDK_EVENT_GL_CONTEXT_REGAINED)
            regained = true;
    check("the recovery is reported", regained);
    fdk_image again;
    check("readback after the recovery", fdk_scene_readback(sc, win, &again));
    if (fails == 0)
        compare(&again, expect, "the frame after the recovery against the canvas");
    fdk_image_free(&again);
    check("the statistics count the textures made again",
          fdk_scene_get_stats(win, &st) && st.frames_gl == 1 &&
          st.textures_created == (atlas ? 3u : 9u) &&
          st.texture_uploads == (atlas ? 2u : 9u) && st.atlas_uploads == (atlas ? 7u : 0u));
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 2;
    if (fdk_init(args.platform) != 0) {
        printf("RESULT: FAIL: fdk_init: %s\n", fdk_last_error());
        return 1;
    }
    fdk_set_gpu(1);
    fdk_window_desc desc = { .width = PW, .height = PH, .title = "FDK scene GPU probe",
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        printf("RESULT: FAIL: no window: %s\n", fdk_last_error());
        return 1;
    }
    /* the reference: the same scene through the canvas */
    fdk_scene *ref = fdk_scene_create();
    build(ref);
    fdk_canvas *cv = fdk_canvas_create(PW, PH);
    check("the reference draws", fdk_scene_draw(ref, cv));
    fdk_scene_destroy(ref);

    fdk_scene *sc = fdk_scene_create();
    build(sc);
    check("scene attached", fdk_window_set_scene(win, sc) && fdk_window_get_scene(win) == sc);
    fdk_scene_caps caps;
    fdk_scene_capabilities(sc, win, &caps);
    if (!fdk_gpu_active(win) || !caps.gpu) {
        printf("RESULT: SKIPPED: no GL context here (fdk_gpu_active %d): the GPU path is not verified\n",
               fdk_gpu_active(win));
        /* the CPU path of a window with a scene */
        present(win);
        check("a window without GL draws the scene by the CPU",
              fdk_scene_last_path(sc) == FDK_SCENE_CPU);
        fdk_image shot;
        if (fdk_scene_readback(sc, win, &shot)) {
            int same = 1;
            for (int i = 0; i < PW * PH; i++)
                if (shot.pixels[i] != fdk_canvas_pixels(cv)[i])
                    same = 0;
            check("the window's canvas holds the reference picture", same);
            fdk_image_free(&shot);
        }
        decorated_window(sc, args.dump);
        fdk_window_destroy(win);
        fdk_scene_destroy(sc);
        fdk_canvas_destroy(cv);
        window_lifecycle();
        fdk_shutdown();
        printf("RESULT: %s (%d failure(s))\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }
    check("capabilities: shapes, images, layers, raster paths, blend modes",
          caps.shapes && caps.images && caps.layers && caps.raster_paths && caps.blend_modes &&
              !caps.clip_transformed);
    present(win);
    check("the frame went through the GPU", fdk_scene_last_path(sc) == FDK_SCENE_GPU);
    fdk_image shot;
    check("readback", fdk_scene_readback(sc, win, &shot) && shot.w == PW && shot.h == PH);
    if (fails == 0) {
        if (args.dump) {
            write_ppm(args.dump, shot.pixels, PW, PH);
            char cpu_path[4096];
            snprintf(cpu_path, sizeof cpu_path, "%s.cpu", args.dump);
            write_ppm(cpu_path, (const uint32_t *)fdk_canvas_pixels(cv), PW, PH);
        }
        fdk_image reference = { PW, PH, fdk_canvas_pixels(cv) };
        compare(&shot, &reference, "the GPU frame against the canvas");
        /* what the window shows: on X11 the server's copy of the window
         * must be the frame, row for row (the copy is 1:1) */
        fdk_image shown;
        if (fdk_window_native_id(win) && window_picture(win, &shown)) {
            int differ = 0;
            for (int i = 0; i < PW * PH; i++)
                if ((shown.pixels[i] & 0xffffff) != (shot.pixels[i] & 0xffffff))
                    differ++;
            check("the window shows the frame", differ == 0);
            if (differ) {
                printf("RESULT: %d window pixels differ from the frame\n", differ);
                if (args.dump) {
                    char path[4096];
                    snprintf(path, sizeof path, "%s.window", args.dump);
                    write_ppm(path, shown.pixels, shown.w, shown.h);
                }
            }
            fdk_image_free(&shown);
        } else {
            printf("RESULT: SKIPPED: the window's own pixels cannot be read on this backend\n");
        }
        /* interior points: exact up to rounding */
        struct { int x, y; fdk_color want; const char *what; } points[] = {
            { 24, 56, RED, "rotated rectangle" }, { 48, 42, GREEN, "circle" },
            { 96, 55, BLUE, "path fill" }, { 160, 40, 0xff2020ffu, "rounded rectangle" },
            { 135, 85, RED, "image pixel" }, { 30, 100, 0xffff8080u, "layer: red half" },
            { 105, 105, 0xff00aaaau, "clipped circle" }, { 135, 125, WHITE, "outside the clip" },
            { 35, 172, 0xff00ccccu, "ellipse" },
            { 70, 172, 0xff00cce6u, "plus blend over the ellipse (clamped)" },
            { 100, 172, WHITE, "plus blend over the background" },
        };
        for (size_t i = 0; i < sizeof points / sizeof points[0]; i++) {
            fdk_color got = px(&shot, points[i].x, points[i].y);
            int d = 0;
            for (int shift = 0; shift <= 24; shift += 8) {
                int dd = (int)((got >> shift) & 255) - (int)((points[i].want >> shift) & 255);
                if (dd < 0)
                    dd = -dd;
                if (dd > d)
                    d = dd;
            }
            printf("RESULT: %s: %s at (%d, %d): %08x, want %08x\n", d <= 3 ? "PASS" : "FAIL",
                   points[i].what, points[i].x, points[i].y, got, points[i].want);
            if (d > 3)
                fails++;
        }
    }
    /* a partial frame: one node moves; the rest stays as it was */
    fdk_node *moved = fdk_node_first_child(fdk_scene_root(sc));
    /* the first child is the transformed group: move its rectangle
     * instead, inside the group */
    fdk_node *rect = fdk_node_first_child(moved);
    fdk_image before;
    before.pixels = malloc(PW * PH * 4);
    memcpy(before.pixels, shot.pixels, PW * PH * 4);
    before.w = 240;
    before.h = PH;
    fdk_node_set_rect(rect, 10, 0, 60, 30, 0, RED);
    present(win);
    check("still through the GPU", fdk_scene_last_path(sc) == FDK_SCENE_GPU);
    fdk_image after;
    check("readback after the move", fdk_scene_readback(sc, win, &after));
    if (fails == 0) {
        int unchanged = 0, changed = 0, total = 0;
        for (int y = 0; y < PH; y++)
            for (int x = 0; x < 240; x++) {
                int diff = px(&after, x, y) != px(&before, x, y);
                total += diff;
                /* the right half of the window holds the rounded
                 * rectangle, the image, the layer and the clip: none
                 * of them moved */
                if (x >= 120) {
                    unchanged += !diff;
                    changed += diff;
                }
            }
        check("the move changed something", total > 0);
        check("nothing right of x = 120 changed", changed == 0);
    }
    /* `after` stays: the picture every later frame must show again */
    free(before.pixels);
    /* the CPU fallback: a blend mode the GPU path leaves to the CPU */
    /* a blend mode of a node's own, on the GPU: the circle multiplies
     * with the red rectangle under it */
    fdk_node *circle = fdk_node_next(rect);
    fdk_node_set_blend(circle, FDK_BLEND_MULTIPLY);
    present(win);
    check("a multiply blend stays on the GPU", fdk_scene_last_path(sc) == FDK_SCENE_GPU);
    fdk_image multiplied;
    check("readback of the multiply frame", fdk_scene_readback(sc, win, &multiplied));
    if (fails == 0) {
        check("green over red is black, by the GPU",
              px(&multiplied, 48, 42) == BLACK && px(&multiplied, 160, 40) == 0xff2020ffu);
        fdk_image_free(&multiplied);
    }
    fdk_node_set_blend(circle, (fdk_blend_mode)-1);
    /* the CPU fallback: a clip under the rotated group */
    fdk_node *group = fdk_node_first_child(fdk_scene_root(sc));
    fdk_node_set_clip(group, 0, 0, 60, 30);
    present(win);
    check("a clip under a rotation sends the frame to the CPU", fdk_scene_last_path(sc) == FDK_SCENE_CPU);
    fdk_image cpu;
    check("readback of the CPU frame", fdk_scene_readback(sc, win, &cpu));
    if (fails == 0) {
        /* the clip keeps the group to its rectangle: the path (x > 70)
         * is gone, the circle stays */
        /* the circle inside the clip stays, the path outside it is gone */
        printf("RESULT: %s: circle %08x (want %08x), path %08x (want %08x), rounded %08x (want %08x)\n",
               px(&cpu, 48, 42) == GREEN && px(&cpu, 96, 55) == WHITE &&
                       px(&cpu, 160, 40) == 0xff2020ffu
                   ? "PASS"
                   : "FAIL",
               px(&cpu, 48, 42), GREEN, px(&cpu, 96, 55), WHITE, px(&cpu, 160, 40), 0xff2020ffu);
        if (px(&cpu, 48, 42) != GREEN || px(&cpu, 96, 55) != WHITE || px(&cpu, 160, 40) != 0xff2020ffu)
            fails++;
        fdk_image_free(&cpu);
    }
    fdk_node_set_clip(group, 0, 0, 0, 0);
    present(win);
    check("the GPU again, with the whole picture redrawn",
          fdk_scene_last_path(sc) == FDK_SCENE_GPU);
    fdk_image back;
    check("readback after the fallback", fdk_scene_readback(sc, win, &back));
    if (fails == 0) {
        int differ = 0, x0 = 240, y0 = 200, x1 = -1, y1 = -1;
        for (int y = 0; y < PH; y++)
            for (int x = 0; x < 240; x++)
                if (back.pixels[y * 240 + x] != after.pixels[y * 240 + x]) {
                    differ++;
                    if (x < x0) x0 = x;
                    if (y < y0) y0 = y;
                    if (x > x1) x1 = x;
                    if (y > y1) y1 = y;
                }
        check("the frame after a CPU frame is whole again", differ == 0);
        if (differ) {
            printf("RESULT: %d pixels differ, within (%d, %d)..(%d, %d)\n", differ, x0, y0, x1, y1);
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++)
                    if (back.pixels[y * 240 + x] != after.pixels[y * 240 + x])
                        printf("RESULT: (%d, %d): after the move %08x, after the fallback %08x\n", x, y,
                               after.pixels[y * 240 + x], back.pixels[y * 240 + x]);
        }
        fdk_image_free(&back);
    }
    fdk_image_free(&shot);
    context_checks(win, sc, &after);

    /* a second window shares the scene: the same picture */
    fdk_window_desc desc2 = { .width = PW, .height = PH, .title = "FDK scene GPU probe 2",
                              .csd = FDK_CSD_OFF };
    fdk_window *win2 = fdk_window_create(&desc2);
    check("second window", win2 != NULL);
    if (win2) {
        check("attached to the second window", fdk_window_set_scene(win2, sc));
        present(win2);
        fdk_image shot2;
        check("second readback", fdk_scene_readback(sc, win2, &shot2));
        if (fails == 0) {
            /* the scene as it is now: the rectangle moved */
            compare(&shot2, &after, "the second window's frame against the canvas");
            fdk_image_free(&shot2);
        }
        /* the first window's scene pointer and the scene's windows */
        check("both windows attached", fdk_window_get_scene(win) == sc &&
                                           fdk_window_get_scene(win2) == sc);
        fdk_window_destroy(win2);
        present(win);
        check("the scene still draws after the second window went", fdk_scene_last_path(sc) == FDK_SCENE_GPU);
    }
    decorated_window(sc, args.dump);
    present(win);
    check("the scene still draws after the decorated window went", fdk_scene_last_path(sc) == FDK_SCENE_GPU);
    fdk_window_destroy(win);
    fdk_scene_destroy(sc);
    fdk_canvas_destroy(cv);
    fdk_image_free(&after);
    window_lifecycle();
    fdk_shutdown();
    printf("RESULT: %s (%d failure(s))\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
