/*
 * scene_gallery — a retained scene graph. The nodes are built once; the
 * animation loop only changes them (a rotating group, a bouncing ball,
 * a pulsing glow), and the window redraws the places that changed,
 * through GL when the window has a context (FDK_RENDER=gpu, or the
 * automatic choice on a direct-rendering X server) and through the
 * canvas otherwise. The program prints which path drew it and what the
 * window's GL can do for a scene.
 *
 * The picture: rounded rectangles, circles, a stroked star, an image
 * with transparent pixels (generated here), a layer at half opacity, a
 * clip, a group with a blend mode, and the animated group. With
 * --dump the window's final picture is written as a PPM (read back from
 * GL after a GPU frame, taken from the canvas after a CPU one).
 *
 * At the end the window's GL statistics are printed (fdk_scene_get_stats:
 * the frames by path, the shape batches, the textures, the atlas of
 * small path rasters — the turning star is drawn into its atlas slot
 * every frame — and the texture batches). A GL context the
 * display loses is reported by FDK_EVENT_GL_CONTEXT_LOST and made again
 * by the window on its own (FDK_EVENT_GL_CONTEXT_REGAINED); the loop
 * prints both. FDK_GL_SIMULATE_LOSS=n makes the n-th context current
 * fail, to see it.
 */
#include "args.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BG 0xff14141eu
#define PANEL 0xff232332u

static const fdk_color palette[] = {
    0xffe0533fu, 0xff3fd068u, 0xff4f9deau, 0xffc8a44du, 0xffb06adbu, 0xff6ad4c8u
};

/* a picture with transparent pixels: a radial glow */
static fdk_image make_glow(int size)
{
    fdk_image img = { size, size, malloc((size_t)size * size * sizeof *img.pixels) };
    if (!img.pixels) {
        img.w = img.h = 0;
        return img;
    }
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            double dx = (x + 0.5 - size / 2.) / (size / 2.), dy = (y + 0.5 - size / 2.) / (size / 2.);
            double d = sqrt(dx * dx + dy * dy);
            unsigned a = d >= 1 ? 0 : (unsigned)((1 - d) * (1 - d) * 255);
            img.pixels[y * size + x] = FDK_RGBA(0xff, 0xd0, 0x70, a);
        }
    return img;
}

/* an ARGB8888 picture as a PPM */
static int write_ppm(const char *path, const fdk_image *img)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fprintf(f, "P6\n%d %d\n255\n", img->w, img->h);
    for (int i = 0; i < img->w * img->h; i++) {
        unsigned char rgb[3] = { (unsigned char)(img->pixels[i] >> 16),
                                 (unsigned char)(img->pixels[i] >> 8), (unsigned char)img->pixels[i] };
        fwrite(rgb, 1, 3, f);
    }
    return fclose(f);
}

typedef struct {
    fdk_scene *sc;
    fdk_node *star, *orbit, *ball, *glow, *cluster, *pill, *panel;
    fdk_node *row_a[6], *row_b[6];
    int width, height;
    double ball_x, ball_y, ball_vx, ball_vy;
} gallery;

/* place everything for a content area of this size */
static void layout(gallery *g, int w, int h)
{
    g->width = w;
    g->height = h;
    int cell = w / 6;
    for (int i = 0; i < 6; i++) {
        fdk_node_set_rect(g->row_a[i], i * cell + 12, 16, cell - 24, 56, 14, palette[i]);
        fdk_node_set_circle(g->row_b[i], i * cell + cell / 2, 120, 18 + i * 2, palette[5 - i]);
    }
    fdk_node_set_transform(g->star, fdk_matrix_translation(w * 0.78, h * 0.30));
    fdk_node_set_rect(g->glow, w * 0.10 - 70, h * 0.55 - 70, 140, 140, 0, 0);
    fdk_node_set_transform(g->cluster, fdk_matrix_translation(w * 0.32, h * 0.62));
    fdk_node_set_transform(g->pill, fdk_matrix_translation(w * 0.55, h * 0.62));
    fdk_node_set_transform(g->orbit, fdk_matrix_translation(w * 0.80, h * 0.68));
    if (g->ball_x > w - 30 || g->ball_y > h - 30) {
        g->ball_x = w * 0.5;
        g->ball_y = h * 0.85;
    }
}

static bool build(gallery *g, int w, int h)
{
    g->sc = fdk_scene_create();
    if (!g->sc)
        return false;
    fdk_scene *sc = g->sc;
    fdk_scene_set_background(sc, BG);
    g->panel = fdk_node_create(sc, FDK_NODE_RECT);
    fdk_node_set_rect(g->panel, 0, 0, 100, 96, 0, PANEL);
    for (int i = 0; i < 6; i++) {
        g->row_a[i] = fdk_node_create(sc, FDK_NODE_RECT);
        g->row_b[i] = fdk_node_create(sc, FDK_NODE_CIRCLE);
    }
    /* a star: filled and stroked, in a group of its own that turns */
    g->star = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node *star = fdk_node_create_child(g->star, FDK_NODE_PATH);
    fdk_path *path = fdk_path_create();
    for (int i = 0; i < 10; i++) {
        double r = i % 2 ? 26 : 60, a = -M_PI / 2 + i * M_PI / 5;
        double x = cos(a) * r, y = sin(a) * r;
        if (i == 0)
            fdk_path_move_to(path, x, y);
        else
            fdk_path_line_to(path, x, y);
    }
    fdk_path_close(path);
    bool ok = fdk_node_set_path(star, path, 0xffc8a44du, 0xffffffffu, 3);
    fdk_path_destroy(path);
    if (!ok)
        return false;
    /* the glow: an image with transparent pixels, pulsing */
    fdk_image glow = make_glow(128);
    if (!glow.pixels)
        return false;
    g->glow = fdk_node_create(sc, FDK_NODE_IMAGE);
    ok = fdk_node_set_image(g->glow, &glow, 0, 0, 140, 140);
    free(glow.pixels);
    if (!ok)
        return false;
    fdk_node_set_opacity(g->glow, 0.8);
    /* two overlapping circles composed as a unit at half opacity */
    g->cluster = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_layer(g->cluster, true);
    fdk_node_set_opacity(g->cluster, 0.5);
    fdk_node *c1 = fdk_node_create_child(g->cluster, FDK_NODE_CIRCLE);
    fdk_node *c2 = fdk_node_create_child(g->cluster, FDK_NODE_CIRCLE);
    fdk_node_set_circle(c1, -20, 0, 44, 0xffe0533fu);
    fdk_node_set_circle(c2, 20, 0, 44, 0xff4f9deau);
    /* a big circle clipped to a rectangle: a pill */
    g->pill = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_clip(g->pill, -90, -24, 180, 48);
    fdk_node *big = fdk_node_create_child(g->pill, FDK_NODE_CIRCLE);
    fdk_node_set_circle(big, 0, 0, 80, 0xff3fd068u);
    /* a blend mode of a node's own: the star's group adds to what is
     * under it */
    fdk_node_set_blend(g->star, FDK_BLEND_PLUS);
    /* the animated group: a bar with a circle at each end, turning */
    g->orbit = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node *bar = fdk_node_create_child(g->orbit, FDK_NODE_RECT);
    fdk_node_set_rect(bar, -70, -8, 140, 16, 8, 0xffb06adbu);
    fdk_node *e1 = fdk_node_create_child(g->orbit, FDK_NODE_CIRCLE);
    fdk_node *e2 = fdk_node_create_child(g->orbit, FDK_NODE_CIRCLE);
    fdk_node_set_circle(e1, -70, 0, 16, 0xffffffffu);
    fdk_node_set_circle(e2, 70, 0, 16, 0xffffffffu);
    g->ball = fdk_node_create(sc, FDK_NODE_CIRCLE);
    fdk_node_set_circle(g->ball, 0, 0, 22, 0xff6ad4c8u);
    g->ball_x = w * 0.5;
    g->ball_y = h * 0.85;
    g->ball_vx = 6;
    g->ball_vy = -5;
    layout(g, w, h);
    return true;
}

static void animate(gallery *g, double t)
{
    /* the star turns slowly, the orbit group faster */
    fdk_node_set_transform(g->star, fdk_matrix_multiply(fdk_matrix_translation(g->width * 0.78, g->height * 0.30),
                                                        fdk_matrix_rotation(t * 0.6)));
    fdk_node_set_transform(g->orbit, fdk_matrix_multiply(fdk_matrix_translation(g->width * 0.80, g->height * 0.68),
                                                         fdk_matrix_rotation(t * 2.0)));
    fdk_node_set_opacity(g->glow, 0.65 + 0.35 * sin(t * 3.0));
    g->ball_x += g->ball_vx;
    g->ball_y += g->ball_vy;
    if (g->ball_x < 30 || g->ball_x > g->width - 30)
        g->ball_vx = -g->ball_vx;
    if (g->ball_y < 140 || g->ball_y > g->height - 30)
        g->ball_vy = -g->ball_vy;
    fdk_node_set_circle(g->ball, g->ball_x, g->ball_y, 22, 0xff6ad4c8u);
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
        .title = "FDK scene gallery",
        .width = 720,
        .height = 480,
        .app_id = "org.fadeddream.fdk.scene",
        .resizable = true,
        .min_width = 480,
        .min_height = 320,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    gallery g;
    memset(&g, 0, sizeof g);
    int x, y, w, h;
    fdk_window_content_rect(win, &x, &y, &w, &h);
    if (!build(&g, w, h)) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    /* the panel follows the content area's width */
    fdk_node_set_rect(g.panel, 0, 0, w, 96, 0, PANEL);
    fdk_window_set_scene(win, g.sc);

    fdk_scene_caps caps;
    fdk_scene_capabilities(g.sc, win, &caps);
    printf("scene: %s window, %d nodes; GL: shapes %d, images %d, layers %d, "
           "raster paths %d, blend modes %d, transformed clips %d\n",
           fdk_gpu_active(win) ? "GL" : "canvas", fdk_node_child_count(fdk_scene_root(g.sc)),
           caps.gpu, caps.images, caps.layers, caps.raster_paths, caps.blend_modes,
           caps.clip_transformed);

    double start = fdk_time_ms() / 1000.;
    fdk_event ev;
    int frames = 0;
    while (!fdk_window_should_close(win)) {
        animate(&g, fdk_time_ms() / 1000. - start);
        fdk_window_present(win);
        if (frames == 0)
            printf("scene: drawn by %s\n",
                   fdk_scene_last_path(g.sc) == FDK_SCENE_GPU ? "GL" : "the canvas");
        frames++;
        if (args.frames > 0 && !args.wait_close && --args.frames == 0)
            break;
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            if (ev.type == FDK_EVENT_WINDOW_RESIZE)
                layout(&g, ev.as.resize.width, ev.as.resize.height);
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
                fdk_window_request_close(win);
            if (ev.type == FDK_EVENT_GL_CONTEXT_LOST)
                printf("scene: the GL context was lost%s; the canvas draws until it is back\n",
                       ev.as.gl.areas ? " (with the window's GL areas)" : "");
            if (ev.type == FDK_EVENT_GL_CONTEXT_REGAINED)
                printf("scene: the GL context is back\n");
        } while (fdk_next_event(&ev));
    }
    fdk_scene_stats st;
    if (fdk_scene_get_stats(win, &st))
        printf("scene: %llu GL frames, %llu canvas frames; %llu batches of %llu quads; "
               "%llu textures (%llu uploads, %llu into the atlas, %llu bytes held); "
               "%llu offscreen passes; %llu texture batches\n",
               (unsigned long long)st.frames_gl, (unsigned long long)st.frames_cpu,
               (unsigned long long)st.batches, (unsigned long long)st.quads,
               (unsigned long long)st.textures_created, (unsigned long long)st.texture_uploads,
               (unsigned long long)st.atlas_uploads, (unsigned long long)st.texture_bytes,
               (unsigned long long)st.offscreen_passes, (unsigned long long)st.texture_batches);
    /* the final picture: the canvas after a CPU frame, the frame read
     * back from GL after a GPU one */
    if (args.dump) {
        if (fdk_scene_last_path(g.sc) == FDK_SCENE_GPU) {
            fdk_image shot;
            if (!fdk_scene_readback(g.sc, win, &shot) || write_ppm(args.dump, &shot) != 0)
                fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
            fdk_image_free(&shot);
        } else if (fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
            fprintf(stderr, "fdk: %s\n", fdk_last_error());
        }
    }
    fdk_window_destroy(win);
    fdk_scene_destroy(g.sc);
    fdk_shutdown();
    return 0;
}
