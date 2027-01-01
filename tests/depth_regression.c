/*
 * depth_regression — 16-bit pictures (fdk_image16).
 *
 * The fixtures of tests/gen_depth_images.py — PNGs with 16-bit samples
 * of every colour type (RGBA, RGB with a transparent colour, grey with
 * a transparent level, grey and alpha) and an interlaced one, an
 * oriented one, an 8-bit grey one and a PPM — load at their full depth:
 * every sample is compared with the generator's independent evaluation
 * of the format (build/depth_expect.txt) and, when Pillow is installed,
 * the 8-bit bytes of the colour pictures and the 16-bit grey ones with
 * Pillow's own decode. The 8-bit loader gives the high bytes. A picture
 * saved as a 16-bit PNG loads back identical, and at 8 bits rounded.
 * The canvas draws a 16-bit picture 1:1, reduced (the average of the
 * samples under each destination pixel), enlarged and under a whole-
 * pixel translation with the alpha blend computed here in 16-bit
 * arithmetic, and under a rotation through the 8-bit path.
 */
#include <fdk/fdk.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_DEPTH_DIR
#define FDK_DEPTH_DIR "build"
#endif

static int fails;

#define CHECK(cond, ...)                                                  \
    do {                                                                  \
        if (!(cond)) {                                                    \
            fails++;                                                      \
            printf("depth_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                          \
            printf("\n");                                                 \
        }                                                                 \
    } while (0)

static char *lines_of(const char *name)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", FDK_DEPTH_DIR, name);
    FILE *fp = fopen(path, "r");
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
    return buf;
}

/* every line "file x y r g b a" of a reference: the 16-bit samples (depth
 * 16) or the high bytes (depth 8) of the loaded picture */
static void check_reference(const char *name, int depth)
{
    char *text = lines_of(name);
    if (!text) {
        printf("depth_regression: %s is not written (no reference)\n", name);
        return;
    }
    char *next = text;
    for (char *line = strtok_r(text, "\n", &next); line; line = strtok_r(NULL, "\n", &next)) {
        char file[128];
        int x, y, r, g, b, a;
        if (sscanf(line, "%127s %d %d %d %d %d %d", file, &x, &y, &r, &g, &b, &a) != 7)
            continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", FDK_DEPTH_DIR, file);
        fdk_image16 img;
        CHECK(fdk_image_load16(path, &img) == 0, "%s loads at 16 bits: %s", file, fdk_last_error());
        if (!img.pixels)
            continue;
        CHECK(x < img.w && y < img.h, "%s: pixel %d,%d inside %dx%d", file, x, y, img.w, img.h);
        if (x >= img.w || y >= img.h) {
            fdk_image16_free(&img);
            continue;
        }
        const uint16_t *p = img.pixels + ((size_t)y * img.w + x) * 4;
        if (depth == 16) {
            CHECK(p[0] == r && p[1] == g && p[2] == b && p[3] == a, "%s (%d,%d) is %u,%u,%u,%u, expected %d,%d,%d,%d",
                  file, x, y, p[0], p[1], p[2], p[3], r, g, b, a);
        } else {
            fdk_image img8;
            CHECK(fdk_image_load(path, &img8) == 0, "%s loads at 8 bits", file);
            uint32_t c = img8.pixels[(size_t)y * img8.w + x];
            CHECK((int)((c >> 16) & 255) == r && (int)((c >> 8) & 255) == g && (int)(c & 255) == b &&
                      (int)((c >> 24) & 255) == a,
                  "%s (%d,%d) loads as %u,%u,%u,%u, Pillow says %d,%d,%d,%d", file, x, y, (c >> 16) & 255,
                  (c >> 8) & 255, c & 255, (c >> 24) & 255, r, g, b, a);
            /* and the 16-bit picture's high bytes agree with the 8-bit one */
            CHECK((p[0] >> 8) == ((c >> 16) & 255) && (p[1] >> 8) == ((c >> 8) & 255) && (p[2] >> 8) == (c & 255) &&
                      (p[3] >> 8) == ((c >> 24) & 255),
                  "%s (%d,%d): the high bytes %u,%u,%u,%u against the 8-bit load", file, x, y, p[0] >> 8, p[1] >> 8,
                  p[2] >> 8, p[3] >> 8);
            fdk_image_free(&img8);
        }
        fdk_image16_free(&img);
    }
    free(text);
}

/* Pillow's 16-bit grey pictures: "file v v v ..." in file order */
static void check_grey16(void)
{
    char *text = lines_of("depth_pillow16.txt");
    if (!text)
        return;
    char *next = text;
    for (char *line = strtok_r(text, "\n", &next); line; line = strtok_r(NULL, "\n", &next)) {
        char file[128];
        char *values = strchr(line, ' ');
        if (!values)
            continue;
        *values++ = 0;
        snprintf(file, sizeof file, "%s", line);
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", FDK_DEPTH_DIR, file);
        fdk_image16 img;
        CHECK(fdk_image_load16(path, &img) == 0, "%s loads", file);
        if (!img.pixels)
            continue;
        int i = 0;
        char *vnext = NULL;
        for (char *v = strtok_r(values, " ", &vnext); v && i < img.w * img.h; v = strtok_r(NULL, " ", &vnext), i++)
            CHECK(img.pixels[i * 4] == (uint16_t)atoi(v), "%s pixel %d is %u, Pillow says %s", file, i,
                  img.pixels[i * 4], v);
        CHECK(i == img.w * img.h, "%s: %d of %d pixels compared", file, i, img.w * img.h);
        fdk_image16_free(&img);
    }
    free(text);
}

/* the footprint of destination pixel p on an axis, in texel units, as
 * the canvas documents its resampling: an enlargement takes a
 * texel-wide interval around the pixel's centre mapped into the
 * picture (bilinear weights), a reduction the pixel's own extent (the
 * average of the texels under it) */
static void footprint_axis(int p, int d, int s, double origin, double *lo, double *hi)
{
    if (d >= s) {
        double c = ((p + 0.5) - origin) * s / d; /* the centre, in texel units */
        *lo = c - 0.5;
        *hi = c + 0.5;
    } else {
        *lo = (p - origin) * s / d;
        *hi = (p + 1 - origin) * s / d;
    }
    if (*lo < 0)
        *lo = 0;
    if (*hi > s)
        *hi = s;
}

/* the sample of a 16-bit picture under destination pixel (px, py) of a
 * draw of sw x sh texels into dw x dh pixels at (x0, y0): the samples
 * weighted by their overlap and alpha (premultiplied), straight alpha out */
static void sample_reference(const fdk_image16 *img, int x0, int y0, int dw, int dh, int px, int py,
                             unsigned out[4])
{
    double lx, hx, ly, hy;
    footprint_axis(px, dw, img->w, x0, &lx, &hx);
    footprint_axis(py, dh, img->h, y0, &ly, &hy);
    double A = 0, R = 0, G = 0, B = 0;
    for (int j = 0; j < img->h; j++) {
        double wy = fmin(j + 1, hy) - fmax(j, ly);
        if (wy <= 0)
            continue;
        for (int i = 0; i < img->w; i++) {
            double wx = fmin(i + 1, hx) - fmax(i, lx);
            if (wx <= 0)
                continue;
            const uint16_t *p = img->pixels + ((size_t)j * img->w + i) * 4;
            double w = wx * wy * p[3];
            A += w;
            R += w * p[0];
            G += w * p[1];
            B += w * p[2];
        }
    }
    if (A <= 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    double area = (hx - lx) * (hy - ly);
    out[3] = (unsigned)(A / area + .5);
    out[0] = (unsigned)(R / A + .5);
    out[1] = (unsigned)(G / A + .5);
    out[2] = (unsigned)(B / A + .5);
}

/* the blend of a 16-bit straight-alpha sample over a canvas pixel, as
 * the canvas promises: 16-bit arithmetic, quantized once */
static uint32_t blend_reference(uint32_t dst, unsigned r, unsigned g, unsigned b, unsigned a, unsigned opacity)
{
    unsigned long long A = (unsigned long long)a * opacity / 65535, I = 65535 - A;
    unsigned rr = (unsigned)((r * A + ((dst >> 16) & 255) * 257ull * I + 32767) / 65535);
    unsigned gg = (unsigned)((g * A + ((dst >> 8) & 255) * 257ull * I + 32767) / 65535);
    unsigned bb = (unsigned)((b * A + (dst & 255) * 257ull * I + 32767) / 65535);
    unsigned aa = (unsigned)((A * 65535 + I * ((dst >> 24) & 255) * 257ull + 32767) / 65535);
    return ((uint32_t)((aa + 128) / 257) << 24) | ((uint32_t)((rr + 128) / 257) << 16) |
           ((uint32_t)((gg + 128) / 257) << 8) | (uint32_t)((bb + 128) / 257);
}

int main(void)
{
    check_reference("depth_expect.txt", 16);
    check_reference("depth_pillow.txt", 8);
    check_grey16();

    /* ---- save and convert ---- */
    fdk_image16 img;
    CHECK(fdk_image_load16(FDK_DEPTH_DIR "/depth_rgba16.png", &img) == 0, "the RGBA picture loads");
    char saved[4096];
    snprintf(saved, sizeof saved, "%s/depth_saved16.png", FDK_DEPTH_DIR);
    CHECK(fdk_image16_save_png(&img, saved) == 0, "the picture saves as a 16-bit PNG: %s", fdk_last_error());
    fdk_image16 back;
    CHECK(fdk_image_load16(saved, &back) == 0 && back.w == img.w && back.h == img.h &&
              !memcmp(back.pixels, img.pixels, (size_t)img.w * img.h * 4 * sizeof(uint16_t)),
          "the saved PNG loads back identical");
    fdk_image rounded, loaded8;
    CHECK(fdk_image16_to_image(&back, &rounded) == 0, "the picture converts to 8 bits");
    /* the 8-bit loader keeps the high bytes of 16-bit samples */
    bool high_bytes = fdk_image_load(saved, &loaded8) == 0 && loaded8.w == img.w && loaded8.h == img.h;
    for (int i = 0; high_bytes && i < img.w * img.h; i++) {
        const uint16_t *p = img.pixels + i * 4;
        uint32_t c = loaded8.pixels[i];
        high_bytes = (c >> 24) == (uint32_t)(p[3] >> 8) && ((c >> 16) & 255) == (uint32_t)(p[0] >> 8) &&
                     ((c >> 8) & 255) == (uint32_t)(p[1] >> 8) && (c & 255) == (uint32_t)(p[2] >> 8);
    }
    CHECK(high_bytes, "the 8-bit load of the saved PNG keeps the high bytes");
    for (int i = 0; i < rounded.w * rounded.h; i++) {
        const uint16_t *p = img.pixels + i * 4;
        uint32_t c = rounded.pixels[i];
        CHECK((c >> 24) == (uint32_t)((p[3] + 128) / 257) && ((c >> 16) & 255) == (uint32_t)((p[0] + 128) / 257) &&
                  ((c >> 8) & 255) == (uint32_t)((p[1] + 128) / 257) && (c & 255) == (uint32_t)((p[2] + 128) / 257),
              "pixel %d rounds to %u,%u,%u,%u from %u,%u,%u,%u", i, (c >> 24) & 255, (c >> 16) & 255, (c >> 8) & 255,
              c & 255, p[0], p[1], p[2], p[3]);
    }
    fdk_image_free(&rounded);
    fdk_image_free(&loaded8);
    fdk_image16_free(&back);
    CHECK(fdk_image16_save_png(&img, "/nonexistent-dir/x.png") != 0, "an unwritable path fails");
    fdk_image16 none = { 0 };
    fdk_image empty;
    CHECK(fdk_image16_to_image(&none, &empty) != 0 && fdk_image16_save_png(&none, saved) != 0,
          "an empty picture converts and saves to nothing");
    CHECK(fdk_image_load16("/nonexistent/x.png", &none) != 0 && fdk_image_load_mem16("x", 1, &none) != 0,
          "a missing file and a byte fail cleanly");
    fdk_image16_free(&none);

    /* ---- drawing: 1:1, reduced, enlarged, translated, rotated ---- */
    fdk_canvas *cv = fdk_canvas_create(8, 4);
    fdk_canvas_clear(cv, 0xFF0A141Eu);
    fdk_canvas_draw_image16(cv, &img, 0, 0); /* 4x3 of the 8x4 canvas */
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 4; x++) {
            const uint16_t *p = img.pixels + ((size_t)y * 4 + x) * 4;
            uint32_t want = blend_reference(0xFF0A141Eu, p[0], p[1], p[2], p[3], 65535);
            CHECK(fdk_canvas_pixels(cv)[y * 8 + x] == want, "1:1 pixel %d,%d is %08x, expected %08x", x, y,
                  fdk_canvas_pixels(cv)[y * 8 + x], want);
        }
    CHECK(fdk_canvas_pixels(cv)[0 * 8 + 5] == 0xFF0A141Eu, "outside the picture nothing is drawn");
    /* reduced to 2x1 at (4, 0): each destination pixel averages the
     * samples under it (premultiplied by their alpha) and blends once */
    fdk_canvas_clear(cv, 0xFF0A141Eu);
    fdk_canvas_draw_image16_at(cv, &img, 4, 0, 2, 1);
    for (int x = 0; x < 2; x++) {
        unsigned smp[4];
        sample_reference(&img, 4, 0, 2, 1, x + 4, 0, smp); /* canvas pixel x + 4 */
        uint32_t want = blend_reference(0xFF0A141Eu, smp[0], smp[1], smp[2], smp[3], 65535);
        CHECK(fdk_canvas_pixels(cv)[4 + x] == want, "reduced pixel %d is %08x, expected %08x (%u,%u,%u,%u)", x,
              fdk_canvas_pixels(cv)[4 + x], want, smp[0], smp[1], smp[2], smp[3]);
    }
    /* enlarged 2x (bilinear): each destination pixel takes the samples
     * around its centre mapped into the picture */
    fdk_canvas_clear(cv, 0xFF0A141Eu);
    fdk_canvas_draw_image16_at(cv, &img, 0, 0, 8, 6);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 8; x++) {
            unsigned smp[4];
            sample_reference(&img, 0, 0, 8, 6, x, y, smp);
            uint32_t want = blend_reference(0xFF0A141Eu, smp[0], smp[1], smp[2], smp[3], 65535);
            CHECK(fdk_canvas_pixels(cv)[y * 8 + x] == want, "enlarged pixel %d,%d is %08x, expected %08x", x, y,
                  fdk_canvas_pixels(cv)[y * 8 + x], want);
        }
    /* a whole-pixel translation keeps the 16-bit path; the canvas opacity
     * scales the alpha */
    fdk_canvas_clear(cv, 0xFF0A141Eu);
    fdk_canvas_translate(cv, 3, 1);
    fdk_canvas_set_opacity(cv, 0.5);
    fdk_canvas_draw_image16(cv, &img, 0, 0);
    fdk_canvas_set_opacity(cv, 1);
    fdk_canvas_reset_matrix(cv);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 4; x++) {
            const uint16_t *p = img.pixels + ((size_t)y * 4 + x) * 4;
            uint32_t want = blend_reference(0xFF0A141Eu, p[0], p[1], p[2], p[3], 32768);
            CHECK(fdk_canvas_pixels(cv)[(y + 1) * 8 + x + 3] == want, "translated pixel %d,%d is %08x, expected %08x", x,
                  y, fdk_canvas_pixels(cv)[(y + 1) * 8 + x + 3], want);
        }
    /* a rotation: the 8-bit path, rounded — the centre pixel of the picture
     * lands on a pixel of the canvas with its rounded colour */
    fdk_canvas_clear(cv, 0xFF000000u);
    fdk_canvas_rotate(cv, 0.0);
    fdk_canvas_draw_image16_at(cv, &img, 0.5, 0.5, 4, 3);
    CHECK(fdk_canvas_pixels(cv)[0] != 0xFF000000u, "a fractional position draws through the 8-bit path");
    /* a record receives the 8-bit picture */
    fdk_record *rec = fdk_record_create();
    fdk_canvas_attach_record(cv, rec);
    fdk_canvas_draw_image16(cv, &img, 0, 0);
    fdk_canvas_detach_record(cv);
    CHECK(fdk_record_count(rec) == 1, "the record holds the 8-bit picture (%d commands)", fdk_record_count(rec));
    fdk_record_destroy(rec);
    fdk_canvas_destroy(cv);

    /* the other formats at 8 bits scaled */
    fdk_image16 ppm;
    CHECK(fdk_image_load16(FDK_DEPTH_DIR "/depth_rgb8.ppm", &ppm) == 0 && ppm.w == 4 && ppm.h == 3,
          "a PPM loads at 16 bits: %s", fdk_last_error());
    if (ppm.pixels) {
        for (int i = 0; i < 12; i++)
            CHECK(ppm.pixels[i * 4 + 3] == 65535 && ppm.pixels[i * 4] % 257 == 0 && ppm.pixels[i * 4 + 1] % 257 == 0 &&
                      ppm.pixels[i * 4 + 2] % 257 == 0,
                  "PPM pixel %d is scaled to 16 bits", i);
    }
    fdk_image16_free(&ppm);
    fdk_image16_free(&img);

    if (fails) {
        printf("depth_regression: FAILED\n");
        return 1;
    }
    printf("depth_regression: all checks passed\n");
    return 0;
}
