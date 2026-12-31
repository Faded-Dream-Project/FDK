/*
 * exif_regression — the EXIF orientation of stored images: a PNG with an
 * eXIf chunk, a JPEG with an APP1 segment and a TIFF whose first IFD
 * has the tag, each in the eight orientations (tests/gen_test_images.py,
 * the exif_* files). A loaded image is upright: its corners come from
 * the corners the EXIF descriptions name (a mirror and a turn), checked
 * against the source picture (exif_src.png, every pixel different) for
 * the lossless files and by size and a sample for the JPEG, and a
 * lossless WebP with an EXIF chunk. A big-endian structure is read; a
 * damaged or bogus orientation leaves the image as stored. The self
 * test compares the PNG, TIFF and JPEG files with Pillow when it is
 * installed.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_EXIF_DIR
#define FDK_EXIF_DIR "build/exif-fixtures"
#endif

static int fails;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fails++;                                                       \
            printf("exif_regression: FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* the source pixel shown at (x, y) of the upright image, from the EXIF
 * descriptions: 2 mirrors left to right, 3 turns 180, 4 mirrors top to
 * bottom, 5 mirrors left to right and turns 270 clockwise, 6 turns 90
 * clockwise, 7 mirrors left to right and turns 90 clockwise, 8 turns
 * 270 clockwise. A mirror maps (x, y) to (w-1-x, y); a turn of 90
 * clockwise about the centre maps the stored (sx, sy) of a w x h picture
 * to the upright (h-1-sy, sx) of an h x w one. */
static void source_pixel(int o, int x, int y, int w, int h, int *sx, int *sy)
{
    switch (o) {
    case 1: *sx = x; *sy = y; break;
    case 2: *sx = w - 1 - x; *sy = y; break;
    case 3: *sx = w - 1 - x; *sy = h - 1 - y; break;
    case 4: *sx = x; *sy = h - 1 - y; break;
    case 5: *sx = y; *sy = x; break;                /* mirror, then 270 cw: the transpose */
    case 6: *sx = y; *sy = h - 1 - x; break;        /* 90 cw */
    case 7: *sx = w - 1 - y; *sy = h - 1 - x; break; /* mirror, then 90 cw */
    case 8: *sx = w - 1 - y; *sy = x; break;        /* 270 cw */
    default: *sx = x; *sy = y;
    }
}

static fdk_color at(const fdk_image *img, int x, int y)
{
    return img->pixels[(size_t)y * img->w + x];
}

static fdk_color rgb(int r, int g, int b)
{
    return 0xFF000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* the design's pixel (x, y) of the source picture */
static fdk_color design(int x, int y)
{
    return rgb(20 + x * 30, 10 + y * 45, 200 - x * 20 - y * 5);
}

static char path[512];

static bool load(const char *name, fdk_image *img)
{
    snprintf(path, sizeof path, "%s/%s", FDK_EXIF_DIR, name);
    return fdk_image_load(path, img) == 0;
}

int main(void)
{
    fdk_image src;
    CHECK(load("exif_src.png", &src) && src.w == 7 && src.h == 5, "the source picture loads: %s",
          fdk_last_error());
    if (src.w != 7)
        return 1;
    bool design_ok = true;
    for (int y = 0; y < 5; y++)
        for (int x = 0; x < 7; x++)
            design_ok &= at(&src, x, y) == design(x, y);
    CHECK(design_ok, "the source picture is the design's");
    fdk_image_free(&src);

    /* the corners and the centre of the upright image against the
     * source corners the descriptions name */
    for (int o = 1; o <= 8; o++) {
        static const char *exts[] = { "png", "tif" };
        for (int e = 0; e < 2; e++) {
            fdk_image img;
            char name[32];
            snprintf(name, sizeof name, "exif_%d.%s", o, exts[e]);
            if (!load(name, &img)) {
                CHECK(false, "%s loads: %s", name, fdk_last_error());
                continue;
            }
            bool turned = o >= 5;
            int w = turned ? 5 : 7, h = turned ? 7 : 5;
            CHECK(img.w == w && img.h == h, "%s is %dx%d (%dx%d expected)", name, img.w, img.h,
                  w, h);
            bool same = true;
            int bad = 0;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int sx, sy;
                    source_pixel(o, x, y, 7, 5, &sx, &sy);
                    if (at(&img, x, y) != design(sx, sy)) {
                        same = false;
                        if (!bad)
                            bad = 1, printf("exif_regression: %s (%d,%d) is %08x, the design's "
                                            "(%d,%d) %08x\n",
                                            name, x, y, at(&img, x, y), sx, sy, design(sx, sy));
                    }
                }
            CHECK(same, "%s shows every pixel upright (orientation %d)", name, o);
            fdk_image_free(&img);
        }
        /* the JPEG: two flat blocks, dark on the left, turned the same */
        fdk_image img;
        char name[32];
        snprintf(name, sizeof name, "exif_%d.jpg", o);
        if (load(name, &img)) {
            int w = o >= 5 ? 8 : 16, h = o >= 5 ? 16 : 8;
            CHECK(img.w == w && img.h == h, "%s is %dx%d (%dx%d expected)", name, img.w, img.h,
                  w, h);
            /* the stored (4, 4) is dark and (12, 4) light: they move as
             * the pixels of a 16x8 picture do */
            int sx, sy;
            int x = 4, y = 4;
            /* where the stored dark block shows: invert the mapping by
             * scanning for it */
            int found = 0;
            for (int uy = 0; uy < h && !found; uy++)
                for (int ux = 0; ux < w; ux++) {
                    source_pixel(o, ux, uy, 16, 8, &sx, &sy);
                    if (sx == x && sy == y) {
                        uint32_t dark = at(&img, ux, uy);
                        found = 1;
                        CHECK(((dark >> 16) & 255) < 100 && ((dark >> 8) & 255) < 100,
                              "%s: the dark block shows at (%d,%d): %08x", name, ux, uy, dark);
                        break;
                    }
                }
            CHECK(found, "%s: the dark block is placed", name);
            fdk_image_free(&img);
        } else {
            CHECK(false, "%s loads: %s", name, fdk_last_error());
        }
    }
    /* the WebP: dark green on the left third, light on the rest; the
     * metadata chunk follows the picture chunk (no reference library
     * reads it here: the positions follow the same descriptions) */
    static const int webp_o[] = { 1, 2, 6, 8 };
    for (int i = 0; i < 4; i++) {
        int o = webp_o[i];
        fdk_image img;
        char name[32];
        snprintf(name, sizeof name, "exif_%d.webp", o);
        if (!load(name, &img)) {
            CHECK(false, "%s loads: %s", name, fdk_last_error());
            continue;
        }
        bool turned = o >= 5;
        CHECK(img.w == (turned ? 5 : 7) && img.h == (turned ? 7 : 5), "%s is %dx%d", name,
              img.w, img.h);
        /* the stored (0, 2) is dark and (6, 2) light: find where each
         * shows and read the green there */
        int dark_g = -1, light_g = -1;
        for (int y = 0; y < img.h; y++)
            for (int x = 0; x < img.w; x++) {
                int sx, sy;
                source_pixel(o, x, y, 7, 5, &sx, &sy);
                if (sx == 0 && sy == 2)
                    dark_g = (int)((at(&img, x, y) >> 8) & 255);
                if (sx == 6 && sy == 2)
                    light_g = (int)((at(&img, x, y) >> 8) & 255);
            }
        CHECK(dark_g >= 30 && dark_g <= 50 && light_g >= 210 && light_g <= 230,
              "%s: the dark third and the light rest are where the turn puts them "
              "(%d, %d)", name, dark_g, light_g);
        fdk_image_free(&img);
    }
    /* a damaged orientation (0) leaves the picture as stored; a
     * big-endian structure (3) turns it */
    fdk_image img;
    CHECK(load("exif_bad.png", &img), "exif_bad.png loads: %s", fdk_last_error());
    if (img.w) {
        CHECK(img.w == 7 && img.h == 5 && at(&img, 0, 0) == design(0, 0),
              "an orientation of 0 leaves the picture as stored (%dx%d)", img.w, img.h);
        fdk_image_free(&img);
    }
    CHECK(load("exif_mm.png", &img), "exif_mm.png loads: %s", fdk_last_error());
    if (img.w) {
        CHECK(img.w == 7 && img.h == 5 && at(&img, 0, 0) == design(6, 4),
              "a big-endian structure is read: the top left is the design's bottom right (%08x)",
              at(&img, 0, 0));
        fdk_image_free(&img);
    }
    CHECK(load("exif_bogus.png", &img), "exif_bogus.png loads: %s", fdk_last_error());
    if (img.w) {
        CHECK(at(&img, 0, 0) == design(0, 0), "a structure that is not a TIFF leaves the "
                                              "picture as stored");
        fdk_image_free(&img);
    }
    /* the images without orientation are as before */
    CHECK(load("exif_1.png", &img) && img.w == 7 && at(&img, 3, 2) == design(3, 2),
          "orientation 1 is the stored picture");
    if (img.w)
        fdk_image_free(&img);
    printf(fails ? "exif_regression: %d failure(s)\n" : "exif_regression: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
