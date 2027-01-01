/*
 * stream_regression — incremental decoding: an image fed in pieces.
 *
 * A 200x150 picture with every pixel different is encoded as a PNG (FDK's
 * encoder: stored blocks, so the file is as long as the pixels) and
 * pushed through an fdk_image_stream in pieces of a thousand bytes:
 * the status passes through FDK_STREAM_ROWS, the rows decoded so far
 * never shrink, every decoded row equals the source row, and the
 * complete picture equals the source. The generated files of
 * tests/gen_test_images.py are pushed byte by byte: an oriented PNG, an
 * interlaced one and a large one, a JPEG (complete at its EOI marker), a
 * GIF (at its trailer), a WebP (at its RIFF length), a BMP and a TIFF
 * (at the finish) each end in the picture fdk_image_load gives. A PNG
 * cut in half keeps the rows it decoded and reports an error; a corrupt
 * one, a stream pushed after its completion and an empty stream fail.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_STREAM_DIR
#define FDK_STREAM_DIR "build/regress"
#endif

#define W 200
#define H 150

static int fails;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fails++;                                                       \
            printf("stream_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

static unsigned char *read_file(const char *name, size_t *n)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", FDK_STREAM_DIR, name);
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)size + 1);
    if (!buf || fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *n = (size_t)size;
    return buf;
}

static bool same_image(const fdk_image *a, const fdk_image *b)
{
    return a->w == b->w && a->h == b->h &&
           !memcmp(a->pixels, b->pixels, (size_t)a->w * a->h * sizeof *a->pixels);
}

static fdk_image source(void)
{
    static uint32_t pixels[W * H];
    fdk_image img = { W, H, pixels };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            pixels[y * W + x] = ((uint32_t)((x * 7 + y * 3) % 256) << 24) | ((uint32_t)(x * 255 / W) << 16) |
                                ((uint32_t)(y * 255 / H) << 8) | ((x * 13 + y * 29) % 256);
    return img;
}

/* the rows decoded so far equal the source's; returns their count */
static int check_rows(const fdk_image_stream *st, const fdk_image *src, int *prev)
{
    const fdk_image *img = fdk_image_stream_image(st);
    if (!img)
        return *prev;
    int rows = img->h;
    CHECK(img->w == W, "the preview is %d wide", img->w);
    CHECK(rows >= *prev && rows <= H, "the rows go from %d to %d", *prev, rows);
    for (int y = *prev; y < rows && y < H; y++)
        CHECK(!memcmp(img->pixels + (size_t)y * W, src->pixels + (size_t)y * W, W * 4), "preview row %d differs", y);
    *prev = rows;
    return rows;
}

/* push a file byte by byte: the status after every byte is in [NEED_DATA,
 * DONE]; returns the final status */
static fdk_stream_status push_file(fdk_image_stream *st, const unsigned char *data, size_t n, bool finish)
{
    fdk_stream_status status = FDK_STREAM_NEED_DATA;
    for (size_t i = 0; i < n; i++) {
        bool ok = fdk_image_stream_push(st, data + i, 1);
        status = fdk_image_stream_status(st);
        if (!ok || status == FDK_STREAM_ERROR) {
            CHECK(false, "byte %zu: status %d (%s)", i, status, fdk_last_error());
            break;
        }
        CHECK(status == FDK_STREAM_NEED_DATA || status == FDK_STREAM_ROWS || status == FDK_STREAM_DONE,
              "byte %zu: status %d", i, status);
    }
    if (finish)
        CHECK(fdk_image_stream_finish(st), "the stream finishes: %s", fdk_last_error());
    return fdk_image_stream_status(st);
}

static void check_file(const char *name, bool finish)
{
    size_t n = 0;
    unsigned char *data = read_file(name, &n);
    CHECK(data != NULL, "%s reads", name);
    if (!data)
        return;
    fdk_image expected;
    CHECK(fdk_image_load_mem(data, n, &expected) == 0, "%s loads whole: %s", name, fdk_last_error());
    fdk_image_stream *st = fdk_image_stream_create();
    fdk_stream_status status = push_file(st, data, n, finish);
    CHECK(status == FDK_STREAM_DONE, "%s: the stream ends in status %d (%s)", name, status, fdk_last_error());
    const fdk_image *got = fdk_image_stream_image(st);
    CHECK(got && same_image(got, &expected), "%s: the streamed picture equals the loaded one", name);
    CHECK(fdk_image_stream_finish(st), "%s: finishing a complete stream succeeds", name);
    CHECK(!fdk_image_stream_push(st, data, 1) && fdk_image_stream_status(st) == FDK_STREAM_DONE,
          "%s: a push after completion is refused", name);
    fdk_image_stream_destroy(st);
    fdk_image_free(&expected);
    free(data);
}

int main(void)
{
    /* ---- a PNG in pieces: the rows as they decode ---- */
    fdk_image src = source();
    unsigned char *png = NULL;
    size_t png_n = fdk_png_encode(&src, &png);
    CHECK(png_n > 16 * 1024, "the PNG is %zu bytes", png_n);
    fdk_image_stream *st = fdk_image_stream_create();
    int prev = 0, saw_rows = 0;
    for (size_t at = 0; at < png_n; at += 1000) {
        size_t piece = png_n - at < 1000 ? png_n - at : 1000;
        bool ok = fdk_image_stream_push(st, png + at, piece);
        fdk_stream_status status = fdk_image_stream_status(st);
        if (!ok || status == FDK_STREAM_ERROR) {
            CHECK(false, "piece at %zu: status %d (%s)", at, status, fdk_last_error());
            break;
        }
        CHECK(status == FDK_STREAM_NEED_DATA || status == FDK_STREAM_ROWS ||
                  (status == FDK_STREAM_DONE && at + piece == png_n),
              "piece at %zu: status %d", at, status);
        int rows = check_rows(st, &src, &prev);
        if (status == FDK_STREAM_ROWS && rows > 0 && rows < H)
            saw_rows++;
    }
    CHECK(saw_rows >= 5, "the rows appeared progressively on %d pieces", saw_rows);
    CHECK(fdk_image_stream_status(st) == FDK_STREAM_DONE, "the stream is complete at its last byte");
    const fdk_image *got = fdk_image_stream_image(st);
    CHECK(got && same_image(got, &src), "the complete picture equals the source");
    fdk_image_stream_destroy(st);

    /* the same PNG cut in half: the rows stay, the finish fails */
    st = fdk_image_stream_create();
    prev = 0;
    CHECK(fdk_image_stream_push(st, png, png_n / 2), "half the PNG is pushed");
    int rows = check_rows(st, &src, &prev);
    CHECK(rows > 0 && rows < H, "half the PNG decodes %d rows", rows);
    CHECK(!fdk_image_stream_finish(st) && fdk_image_stream_status(st) == FDK_STREAM_ERROR,
          "a PNG cut short fails at the finish: %s", fdk_last_error());
    got = fdk_image_stream_image(st);
    CHECK(got && got->h == rows && !memcmp(got->pixels, src.pixels, (size_t)rows * W * 4),
          "the rows decoded before the cut stay readable");
    CHECK(!fdk_image_stream_push(st, png, 10), "a push after the cut is refused");
    fdk_image_stream_destroy(st);
    free(png);

    /* ---- the generated files, byte by byte ---- */
    check_file("exif_6.png", false); /* oriented: the complete picture is turned */
    check_file("adam7.png", false);  /* interlaced: no rows before the end */
    check_file("big.png", false);
    check_file("exif_6.jpg", false); /* complete at its EOI marker */
    check_file("g_two.gif", false);  /* complete at its trailer */
    check_file("a_alpha.webp", false); /* complete at its RIFF length */
    check_file("s1.bmp", true);      /* complete at the finish */
    check_file("exif_6.tif", true);

    /* ---- failures ---- */
    size_t n = 0;
    unsigned char *bad = read_file("bad_crc.png", &n);
    CHECK(bad != NULL, "bad_crc.png reads");
    if (bad) {
        st = fdk_image_stream_create();
        /* the file ends inside its image data chunk: the stream waits for
         * the rest until it is finished, then the regular decoder refuses */
        CHECK(push_file(st, bad, n, false) == FDK_STREAM_NEED_DATA, "a file ending inside a chunk waits");
        CHECK(!fdk_image_stream_finish(st) && fdk_image_stream_status(st) == FDK_STREAM_ERROR,
              "a corrupt chunk fails the stream at the finish: %s", fdk_last_error());
        CHECK(fdk_last_error()[0] != 0, "the failure says why");
        fdk_image_stream_destroy(st);
        free(bad);
    }
    st = fdk_image_stream_create();
    CHECK(fdk_image_stream_push(st, "", 0), "no bytes are pushed");
    CHECK(fdk_image_stream_status(st) == FDK_STREAM_NEED_DATA, "nothing decoded yet");
    CHECK(!fdk_image_stream_push(st, NULL, 4), "a NULL piece with a size is refused");
    CHECK(!fdk_image_stream_finish(st) && fdk_image_stream_status(st) == FDK_STREAM_ERROR,
          "an empty stream fails at the finish");
    CHECK(fdk_image_stream_image(st) == NULL, "an empty stream has no picture");
    fdk_image_stream_destroy(st);
    CHECK(fdk_image_stream_push(NULL, "x", 1) == false && fdk_image_stream_status(NULL) == FDK_STREAM_ERROR &&
              fdk_image_stream_image(NULL) == NULL && !fdk_image_stream_finish(NULL),
          "no stream fails cleanly");

    if (fails) {
        printf("stream_regression: FAILED\n");
        return 1;
    }
    printf("stream_regression: all checks passed\n");
    return 0;
}
