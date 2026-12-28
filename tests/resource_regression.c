/* Embedded resources: every generated image decodes from memory exactly
 * as it decodes from its file (the pixels and the errors), animated GIF
 * and WebP files load from memory as the same frames, a font loads from
 * memory with the same metrics as from its file, the resource lookup
 * finds names, and bad arguments are refused. The image directory and
 * the font come from the build (FDK_REGRESS_DIR, FDK_REGRESS_FONT). */
#include <fdk/fdk.h>

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *read_all(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *buf = malloc(size > 0 ? (size_t)size : 1);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *n = (size_t)size;
    return buf;
}

static int compared, refused_both;

static void compare_file(const char *dir, const char *name)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    size_t n = 0;
    void *data = read_all(path, &n);
    if (!data)
        return;
    fdk_image from_file, from_mem;
    int rc_file = fdk_image_load(path, &from_file);
    int rc_mem = fdk_image_load_mem(data, n, &from_mem);
    if (rc_file != rc_mem) {
        fprintf(stderr, "%s: file %d, memory %d (%s)\n", name, rc_file, rc_mem, fdk_last_error());
        assert(0);
    }
    if (rc_file == 0) {
        assert(from_file.w == from_mem.w && from_file.h == from_mem.h);
        assert(memcmp(from_file.pixels, from_mem.pixels, (size_t)from_file.w * from_file.h * 4) == 0);
        compared++;
        fdk_image_free(&from_file);
        fdk_image_free(&from_mem);
    } else {
        assert(fdk_last_error() && *fdk_last_error());
        refused_both++;
    }
    /* the animated loader agrees with itself too */
    fdk_anim_image *anim_file = fdk_anim_image_load(path), *anim_mem = fdk_anim_image_load_mem(data, n);
    assert((anim_file != NULL) == (anim_mem != NULL));
    if (anim_file) {
        int frames = fdk_anim_image_frame_count(anim_file);
        assert(frames == fdk_anim_image_frame_count(anim_mem) && frames > 0);
        for (int i = 0; i < frames; i++) {
            const fdk_image *a = fdk_anim_image_render(anim_file, i);
            uint32_t *copy = malloc((size_t)a->w * a->h * 4);
            memcpy(copy, a->pixels, (size_t)a->w * a->h * 4);
            const fdk_image *b = fdk_anim_image_render(anim_mem, i);
            assert(a->w == b->w && a->h == b->h && memcmp(copy, b->pixels, (size_t)a->w * a->h * 4) == 0);
            free(copy);
        }
        compared++;
    } else {
        assert(fdk_last_error() && *fdk_last_error());
    }
    fdk_anim_image_free(anim_file);
    fdk_anim_image_free(anim_mem);
    free(data);
}

int main(void)
{
    const char *dir = FDK_REGRESS_DIR, *font_path = FDK_REGRESS_FONT;
    DIR *d = opendir(dir);
    if (!dir) {
        fprintf(stderr, "cannot open %s\n", dir);
        return 1;
    }
    struct dirent *e;
    while ((e = readdir(d)))
        if (e->d_name[0] != '.')
            compare_file(dir, e->d_name);
    closedir(d);
    assert(compared > 20);

    /* the resource lookup */
    fdk_resource table[] = {
        { "logo.png", "abc", 3 },
        { "font.ttf", "defg", 4 },
        { NULL, "x", 1 },
    };
    assert(fdk_resource_find(table, 3, "logo.png") == &table[0]);
    assert(fdk_resource_find(table, 3, "font.ttf") == &table[1]);
    assert(fdk_resource_find(table, 3, "missing") == NULL);
    assert(fdk_resource_find(table, 3, NULL) == NULL);
    assert(fdk_resource_find(table, 0, "logo.png") == NULL);
    assert(fdk_resource_find(NULL, 3, "logo.png") == NULL);

    /* a font from memory: the same metrics as from its file */
    size_t n = 0;
    void *data = read_all(font_path, &n);
    assert(data && n > 0);
    fdk_font *from_file = fdk_font_load_px(font_path, 0, 20);
    fdk_font *from_mem = fdk_font_load_mem(data, n, 0, 20);
    assert(from_file && from_mem);
    fdk_font_info a, b;
    fdk_font_get_info(from_file, &a);
    fdk_font_get_info(from_mem, &b);
    assert(!strcmp(a.family, b.family) && !strcmp(a.style, b.style));
    assert(fdk_font_ascent(from_file) == fdk_font_ascent(from_mem));
    assert(fdk_font_descent(from_file) == fdk_font_descent(from_mem));
    assert(fdk_font_line_height(from_file) == fdk_font_line_height(from_mem));
    unsigned long long ha = 0, hb = 0;
    for (int c = 'A'; c <= 'z'; c++) {
        char text[2] = { (char)c, 0 };
        fdk_shaped_glyph glyphs[2];
        size_t na = fdk_font_shape(from_file, text, 1, glyphs, 2, 0);
        size_t nb = fdk_font_shape(from_mem, text, 1, glyphs, 2, 0);
        assert(na == nb && na <= 2);
        ha += (unsigned long long)na;
        hb += (unsigned long long)nb;
    }
    assert(ha == hb && ha > 0);
    /* the raster of a glyph is the same from both */
    fdk_canvas *ca = fdk_canvas_create(64, 64), *cb = fdk_canvas_create(64, 64);
    assert(ca && cb);
    memset(fdk_canvas_pixels(ca), 0, 64 * 64 * 4);
    memset(fdk_canvas_pixels(cb), 0, 64 * 64 * 4);
    fdk_text_span sa = { from_file, "A", 0xffffffff, 0, false, false }, sb = { from_mem, "A", 0xffffffff, 0, false, false };
    assert(fdk_canvas_draw_spans(ca, 4, 40, &sa, 1) == fdk_canvas_draw_spans(cb, 4, 40, &sb, 1));
    assert(memcmp(fdk_canvas_pixels(ca), fdk_canvas_pixels(cb), 64 * 64 * 4) == 0);
    fdk_canvas_destroy(ca);
    fdk_canvas_destroy(cb);
    fdk_font_destroy(from_file);
    fdk_font_destroy(from_mem);
    free(data);

    /* bad arguments */
    fdk_image img;
    assert(fdk_image_load_mem(NULL, 10, &img) == -1);
    assert(fdk_image_load_mem("x", 0, &img) == -1);
    assert(fdk_image_load_mem(NULL, 0, NULL) == -1);
    assert(fdk_image_load_mem("not an image at all", 18, &img) == -1);
    assert(fdk_last_error() && *fdk_last_error());
    assert(fdk_anim_image_load_mem(NULL, 1) == NULL);
    assert(fdk_anim_image_load_mem("GIF89a", 6) == NULL);
    assert(fdk_font_load_mem(NULL, 1, 0, 12) == NULL);
    assert(fdk_font_load_mem("junk", 4, 0, 12) == NULL);
    assert(fdk_last_error() && *fdk_last_error());
    printf("resource_regression: OK (%d compared, %d refused by both loaders)\n", compared, refused_both);
    return 0;
}
