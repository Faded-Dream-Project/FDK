/*
 * export_regression — the vector export: a recorded scene as SVG.
 *
 * A scene with every recorded command is drawn on a canvas with a
 * record attached and exported (build/export_scene.svg): the document
 * is checked for its well-formedness (balanced tags, the declarations,
 * the viewBox) and for every element the scene needs — the shapes, the
 * paths with their fill rule and stroke style, the two gradients, the
 * shadow's filter, the clip paths, the mask, the layer with its opacity
 * and blend mode, the per-paint opacity and blend mode, the image as a
 * PNG data URL that decodes to the image, and the text with the font's
 * family, size and colour. A clear inside groups is checked to close
 * and reopen them.
 *
 * A second scene, made of what cairo draws through cairosvg (shapes,
 * paths, gradients, transforms, a clip, a mask, an image, an opacity
 * and a layer), is exported with the canvas's own rendering as a PNG
 * (build/export_reference.svg, build/export_reference.png);
 * tests/export_reference.py renders the SVG with cairosvg, when it is
 * installed, and compares the two. (FDK's own SVG support is an icon
 * renderer — rect, circle, line and filled paths — and does not draw
 * documents with groups, definitions or rgb() colours.)
 */
#include <fdk/fdk.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_EXPORT_DIR
#define FDK_EXPORT_DIR "build"
#endif

#define W 64
#define H 64

static int fails;

#define CHECK(cond, ...)                                                  \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fails++;                                                      \
            printf("export_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                          \
            printf("\n");                                                 \
        }                                                                 \
    } while (0)

static char *read_file(const char *name, size_t *len)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", FDK_EXPORT_DIR, name);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    buf[n] = 0;
    if (len)
        *len = (size_t)n;
    return buf;
}

static int count(const char *text, const char *needle)
{
    int n = 0;
    for (const char *p = strstr(text, needle); p; p = strstr(p + 1, needle))
        n++;
    return n;
}

/* every opening tag closed in order, no stray closing tag (enough for
 * documents this exporter writes: no comments, CDATA or processing
 * instructions beyond the declaration) */
static bool balanced(const char *svg)
{
    char *stack[256];
    int depth = 0;
    for (const char *p = svg; *p;) {
        const char *open = strchr(p, '<');
        if (!open)
            break;
        const char *end = strchr(open, '>');
        if (!end)
            break;
        size_t len = (size_t)(end - open - 1);
        if (open[1] == '?') {
            p = end + 1;
            continue;
        }
        if (open[1] == '/') {
            if (!depth || strlen(stack[depth - 1]) != len - 1 || strncmp(stack[depth - 1], open + 2, len - 1))
                break;
            free(stack[--depth]);
        } else if (end[-1] != '/') {
            if (depth == 256)
                break;
            char *name = malloc(len + 1);
            if (!name)
                break;
            memcpy(name, open + 1, len);
            name[len] = 0;
            char *space = strchr(name, ' ');
            if (space)
                *space = 0;
            stack[depth++] = name;
        }
        p = end + 1;
    }
    bool ok = depth == 0;
    for (int i = 0; i < depth; i++)
        free(stack[i]);
    return ok;
}

static int unbase64(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

/* the bytes of the first data URL in the document (malloc'd) */
static unsigned char *data_url(const char *svg, size_t *n)
{
    const char *at = strstr(svg, "base64,");
    if (!at)
        return NULL;
    at += 7;
    unsigned char *out = NULL;
    size_t cap = 0;
    *n = 0;
    for (const char *p = at; *p && *p != '"';) {
        while (*p == '\n' || *p == '\r')
            p++;
        int v[4], k = 0;
        for (; k < 4 && *p && *p != '"'; k++) {
            v[k] = unbase64(*p);
            p++;
        }
        if (k < 2)
            break;
        if (*n + 3 > cap) {
            cap = cap ? cap * 2 : 4096;
            out = realloc(out, cap);
            if (!out)
                return NULL;
        }
        out[(*n)++] = (unsigned char)((v[0] << 2) | (v[1] >> 4));
        if (k > 2 && v[2] >= 0)
            out[(*n)++] = (unsigned char)((v[1] << 4) | (v[2] >> 2));
        if (k > 3 && v[3] >= 0)
            out[(*n)++] = (unsigned char)((v[2] << 6) | v[3]);
    }
    return out;
}

static void canvas_image(fdk_canvas *cv, fdk_image *img)
{
    img->w = fdk_canvas_width(cv);
    img->h = fdk_canvas_height(cv);
    img->pixels = malloc((size_t)img->w * img->h * sizeof *img->pixels);
    memcpy(img->pixels, fdk_canvas_pixels(cv), (size_t)img->w * img->h * sizeof *img->pixels);
}

static void write_text(const char *name, const char *text)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", FDK_EXPORT_DIR, name);
    FILE *fp = fopen(path, "wb");
    if (fp) {
        fwrite(text, 1, strlen(text), fp);
        fclose(fp);
    }
}

/* a star with a hole (even-odd): the mask and the stroked path */
static fdk_path *star(double cx, double cy, double r)
{
    fdk_path *p = fdk_path_create();
    for (int i = 0; i < 10; i++) {
        double a = -M_PI / 2 + i * M_PI / 5, rr = i % 2 ? r * 0.45 : r;
        double x = cx + rr * cos(a), y = cy + rr * sin(a);
        if (i)
            fdk_path_line_to(p, x, y);
        else
            fdk_path_move_to(p, x, y);
    }
    fdk_path_close(p);
    return p;
}

/* a triangle, for the transformed fill and the mask */
static fdk_path *triangle(void)
{
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, 12, 28);
    fdk_path_line_to(p, 24, 14);
    fdk_path_line_to(p, 36, 28);
    fdk_path_close(p);
    return p;
}

/* the full scene: every recorded command */
static void scene_full(fdk_canvas *cv, const fdk_image *img, fdk_font *font)
{
    fdk_path *p = star(50, 50, 9);
    fdk_canvas_clear(cv, 0xFFFFFFFF);
    fdk_canvas_fill_rect(cv, 2, 2, 12, 8, 0xFF0000FF);
    fdk_canvas_draw_rect(cv, 16, 2, 12, 8, 0xFF00FF00);
    fdk_canvas_draw_line(cv, 30, 2, 41, 2, 0xFFFF0000);
    fdk_canvas_stroke_line(cv, 30, 6, 41, 12, 2, 0xFF00FFFF);
    fdk_canvas_draw_circle(cv, 48, 7, 5, 0xFF804000);
    fdk_canvas_fill_circle(cv, 58, 7, 4, 0xFF0080FF);
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 10, 20);
    fdk_canvas_scale(cv, 1.5, 1.0);
    fdk_canvas_rotate(cv, 0.2);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, 0xFF800080);
    fdk_canvas_restore(cv);
    fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
    style.width = 2;
    style.cap = FDK_CAP_ROUND;
    style.join = FDK_JOIN_BEVEL;
    double dash[2] = { 3, 2 };
    style.dash = dash;
    style.dash_count = 2;
    fdk_canvas_stroke_path(cv, p, &style, 0xFF00FF00);
    fdk_gradient lin = { 0, 32, 64, 32, 0xFFFF0000, 0xFF0000FF, false };
    fdk_round_box box = { 1, 30, 30, 10, { 3, 3, 3, 3 } };
    fdk_canvas_gradient(cv, box, lin);
    fdk_gradient rad = { 48, 35, 48, 45, 0xFFFFFFFF, 0xFF000000, true };
    fdk_round_box rbox = { 34, 30, 28, 10, { 0, 0, 0, 0 } };
    fdk_canvas_gradient(cv, rbox, rad);
    fdk_canvas_shadow(cv, box, 2, 2, 3, false, 0x80000000);
    fdk_canvas_set_clip(cv, 0, 42, 64, 22);
    fdk_canvas_fill_rect(cv, 0, 42, 64, 22, 0xFFC0C0C0);
    fdk_round_box clipbox = { 4, 44, 20, 16, { 8, 8, 8, 8 } };
    fdk_canvas_push_clip(cv, clipbox);
    fdk_canvas_fill_rect(cv, 4, 44, 20, 16, 0xFF0000FF);
    fdk_canvas_pop_clip(cv);
    fdk_canvas_push_mask(cv, p, FDK_FILL_EVEN_ODD);
    fdk_canvas_fill_rect(cv, 26, 42, 20, 22, 0xFF00AA00);
    fdk_canvas_pop_mask(cv);
    fdk_canvas_set_opacity(cv, 0.5);
    fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);
    fdk_canvas_fill_rect(cv, 26, 42, 20, 22, 0xFFFF00FF);
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    fdk_canvas_push_layer(cv, 0, 0, 64, 64);
    fdk_canvas_fill_rect(cv, 50, 44, 12, 8, 0xFFFF0000);
    fdk_canvas_set_opacity(cv, 1);
    fdk_canvas_fill_rect(cv, 54, 48, 12, 8, 0xFF00FF00);
    fdk_composite how = FDK_COMPOSITE_INIT;
    how.opacity = 0.6;
    how.blend = FDK_BLEND_SCREEN;
    fdk_canvas_pop_layer_ex(cv, &how);
    fdk_canvas_draw_image_at(cv, img, 2, 56, 8, 4);
    if (font)
        fdk_canvas_draw_text(cv, font, 14, 60, "A<b&\"c\"", -1, 0xFF102030);
    fdk_canvas_clear(cv, 0xFFFFFFFF); /* inside the clip: out of every group */
    fdk_canvas_fill_rect(cv, 40, 56, 20, 6, 0xFF000000);
    fdk_path_destroy(p);
}

/* what cairosvg draws: shapes, paths, a gradient, a transform, a clip,
 * a mask, an image, an opacity and a layer, laid out without overlaps */
static void scene_reference(fdk_canvas *cv, const fdk_image *img)
{
    fdk_path *p = star(50, 44, 8), *t = triangle();
    fdk_canvas_clear(cv, 0xFFFFFFFF);
    fdk_canvas_fill_rect(cv, 2, 2, 12, 8, 0xFF0000FF);
    fdk_canvas_draw_rect(cv, 16, 2, 12, 8, 0xFF00FF00);
    fdk_canvas_draw_line(cv, 30, 2, 41, 2, 0xFFFF0000);
    fdk_canvas_draw_line(cv, 30, 6, 41, 18, 0xFF808080);
    fdk_canvas_fill_circle(cv, 48, 7, 5, 0xFF0080FF);
    fdk_canvas_draw_circle(cv, 58, 7, 5, 0xFF00AA00);
    fdk_canvas_fill_path(cv, t, FDK_FILL_EVEN_ODD, 0xFF800080);
    fdk_canvas_save(cv);
    fdk_canvas_translate(cv, 20, 0);
    fdk_canvas_scale(cv, 1.0, 1.0);
    fdk_canvas_rotate(cv, 0);
    fdk_canvas_fill_path(cv, t, FDK_FILL_EVEN_ODD, 0xFF008080);
    fdk_canvas_restore(cv);
    fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
    style.width = 2;
    style.cap = FDK_CAP_ROUND;
    style.join = FDK_JOIN_BEVEL;
    double dash[2] = { 3, 2 };
    style.dash = dash;
    style.dash_count = 2;
    fdk_canvas_stroke_path(cv, p, &style, 0xFF00FF00);
    fdk_gradient lin = { 0, 34, 30, 34, 0xFFFF0000, 0xFF0000FF, false };
    fdk_round_box box = { 2, 30, 28, 8, { 3, 3, 3, 3 } };
    fdk_canvas_gradient(cv, box, lin);
    fdk_canvas_set_opacity(cv, 0.5);
    fdk_canvas_fill_rect(cv, 34, 30, 28, 8, 0xFF00AA00);
    fdk_canvas_set_opacity(cv, 1);
    fdk_canvas_set_clip(cv, 0, 54, 64, 10);
    fdk_canvas_fill_rect(cv, 0, 54, 64, 10, 0xFFC0C0C0);
    fdk_round_box clipbox = { 2, 52, 16, 12, { 6, 6, 6, 6 } };
    fdk_canvas_push_clip(cv, clipbox);
    fdk_canvas_fill_rect(cv, 2, 52, 16, 12, 0xFF0000FF);
    fdk_canvas_pop_clip(cv);
    fdk_path *m = star(26, 59, 6);
    fdk_canvas_push_mask(cv, m, FDK_FILL_EVEN_ODD);
    fdk_canvas_fill_rect(cv, 20, 53, 12, 11, 0xFF00AA00);
    fdk_canvas_pop_mask(cv);
    fdk_path_destroy(m);
    fdk_canvas_draw_image_at(cv, img, 36, 56, 12, 6);
    fdk_canvas_push_layer(cv, 0, 0, 64, 64);
    fdk_canvas_fill_rect(cv, 50, 52, 12, 6, 0xFFFF0000);
    fdk_canvas_fill_rect(cv, 54, 57, 12, 6, 0xFF0000FF);
    fdk_composite how = FDK_COMPOSITE_INIT;
    how.opacity = 0.6;
    fdk_canvas_pop_layer_ex(cv, &how);
    fdk_path_destroy(p);
    fdk_path_destroy(t);
}

static fdk_image test_image(void)
{
    static uint32_t pixels[8 * 4];
    fdk_image img = { 8, 4, pixels };
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 8; x++)
            pixels[y * 8 + x] = ((uint32_t)(255 - y * 60) << 24) | ((uint32_t)(x * 30) << 16) |
                                ((uint32_t)(255 - x * 30) << 8) | 0x80u;
    return img;
}

int main(void)
{
    fdk_image img = test_image();
    fdk_font *font = fdk_font_load_px("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 0, 10);
    CHECK(font != NULL, "the test font loads: %s", fdk_last_error());

    /* ---- the full scene ---- */
    fdk_record *rec = fdk_record_create();
    fdk_canvas *a = fdk_canvas_create(W, H);
    fdk_canvas_attach_record(a, rec);
    scene_full(a, &img, font);
    fdk_canvas_detach_record(a);
    CHECK(fdk_record_count(rec) >= 30, "the scene recorded %d commands", fdk_record_count(rec));
    char *svg = fdk_record_to_svg(rec, W, H);
    CHECK(svg != NULL, "the scene exports: %s", fdk_last_error());
    if (!svg)
        return 1;
    write_text("export_scene.svg", svg);
    CHECK(!strncmp(svg, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\"",
                   70),
           "the document starts with its declaration and root");
    CHECK(strstr(svg, "width=\"64\" height=\"64\" viewBox=\"0 0 64 64\"") != NULL, "the canvas size is the viewBox");
    CHECK(balanced(svg), "every tag is closed in order");
    CHECK(count(svg, "<rect") >= 5 && count(svg, "<circle") == 2 && count(svg, "<path") >= 8,
          "the shapes are elements: %d rects, %d circles, %d paths", count(svg, "<rect"), count(svg, "<circle"),
          count(svg, "<path"));
    CHECK(count(svg, "fill-rule=\"evenodd\"") == 2, "the even-odd fill rule is on the path and the mask");
    CHECK(strstr(svg, "stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"bevel\" "
                      "stroke-dasharray=\"3 2\"") != NULL,
          "the stroke style is exported");
    CHECK(strstr(svg, "<linearGradient") != NULL && strstr(svg, "<radialGradient") != NULL,
          "both gradients are defined");
    CHECK(strstr(svg, "x1=\"0\" y1=\"32\" x2=\"64\" y2=\"32\"") != NULL, "the linear gradient's endpoints");
    CHECK(strstr(svg, "cx=\"48\" cy=\"35\" r=\"10\"") != NULL, "the radial gradient's centre and radius");
    CHECK(count(svg, "<filter") == 1 && strstr(svg, "feGaussianBlur") && strstr(svg, "feOffset in=\"b\" dx=\"2\" dy=\"2\""),
          "the shadow is a filter");
    CHECK(strstr(svg, "stdDeviation=\"3.4641\"") != NULL, "the box blur's standard deviation");
    CHECK(count(svg, "clip-path=\"url(#c") >= 3, "the clip, the rounded clip and the layer clip");
    CHECK(count(svg, " mask=\"url(#m") >= 1 && count(svg, "<mask") == 1, "the mask");
    CHECK(strstr(svg, "<g clip-path=\"url(#c8)\" opacity=\"0.6000\" style=\"mix-blend-mode:screen\">") != NULL,
          "the layer composites with its opacity and blend mode");
    CHECK(strstr(svg, "fill-opacity=\"0.5000\" style=\"mix-blend-mode:multiply\"") != NULL,
          "the canvas opacity and blend mode are per paint");
    CHECK(count(svg, "data-fdk-clear=\"true\"") == 2 && balanced(svg), "both clears are full-canvas rects");
    CHECK(strstr(svg, "<text x=\"14\" y=\"60\" font-family=\"DejaVu Sans\" font-size=\"10\" fill=\"rgb(16,32,48)\""
                      ">A&lt;b&amp;\"c\"</text>") != NULL,
          "the text names the font, the size, the baseline and escapes its content");
    CHECK(count(svg, "<image") == 1 && strstr(svg, "xlink:href=\"data:image/png;base64,") != NULL,
          "the image is a PNG data URL");
    size_t n = 0;
    unsigned char *png = data_url(svg, &n);
    unsigned char *expected = NULL;
    size_t expected_n = fdk_png_encode(&img, &expected);
    CHECK(png && n == expected_n && !memcmp(png, expected, n), "the data URL decodes to the image's PNG (%zu bytes)",
          n);
    free(png);
    free(expected);
    bool written = fdk_record_export_svg(rec, W, H, FDK_EXPORT_DIR "/export_scene_file.svg");
    char *file = written ? read_file("export_scene_file.svg", NULL) : NULL;
    CHECK(written && file && !strcmp(file, svg), "the file holds the document");
    free(file);
    CHECK(fdk_record_to_svg(NULL, W, H) == NULL && fdk_record_to_svg(rec, 0, H) == NULL &&
              fdk_record_export_svg(rec, W, H, "/nonexistent-dir/x.svg") == false,
          "no record, no size and an unwritable path fail");
    free(svg);
    fdk_record_destroy(rec);
    fdk_canvas_destroy(a);

    /* ---- the reference scene, for cairosvg ---- */
    rec = fdk_record_create();
    a = fdk_canvas_create(W, H);
    fdk_canvas_attach_record(a, rec);
    scene_reference(a, &img);
    fdk_canvas_detach_record(a);
    svg = fdk_record_to_svg(rec, W, H);
    CHECK(svg != NULL, "the reference scene exports: %s", fdk_last_error());
    write_text("export_reference.svg", svg);
    fdk_canvas *replayed = fdk_canvas_create(W, H);
    CHECK(fdk_canvas_replay(replayed, rec), "the record replays");
    CHECK(!memcmp(fdk_canvas_pixels(a), fdk_canvas_pixels(replayed), (size_t)W * H * 4),
          "the replay reproduces the canvas");
    fdk_canvas_destroy(replayed);
    fdk_image shot;
    canvas_image(a, &shot);
    char png_path[4096];
    snprintf(png_path, sizeof png_path, "%s/export_reference.png", FDK_EXPORT_DIR);
    CHECK(fdk_image_save(&shot, png_path) == 0, "the canvas's rendering is saved: %s", fdk_last_error());
    free(shot.pixels);
    free(svg);
    fdk_canvas_destroy(a);
    fdk_record_destroy(rec);
    fdk_font_destroy(font);

    if (fails) {
        printf("export_regression: FAILED\n");
        return 1;
    }
    printf("export_regression: all checks passed\n");
    return 0;
}
