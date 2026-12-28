/*
 * gif_regression — the GIF decoder, the animated picture compositor and
 * the image widget's playback against known pixels.
 *
 * The test writes its own GIFs (a clear code before every literal keeps
 * the LZW stream trivial) so every frame is known: full and partial
 * frames, each disposal method, transparency, interlacing, a frame
 * hanging over the screen edge, loop counts and the delay rule. Then
 * the rejections, a truncated file, fdk_image_load on a GIF, and the
 * widget playing a two-frame picture on its timer.
 */
#include <fdk/fdk.h>
#include "../src/fdk_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fails++;                                                         \
            printf("gif_regression: FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

/* ------------------------------------------------------------ the writer */

enum { RED = 0, GREEN = 1, BLUE = 2, WHITE = 3, CLEAR_IDX = 4 };
#define A_RED 0xffff0000u
#define A_GREEN 0xff00ff00u
#define A_BLUE 0xff0000ffu
#define A_WHITE 0xffffffffu
#define A_NONE 0x00000000u

typedef struct {
    unsigned char buf[8192];
    size_t n;
} gw;

static void gb(gw *w, unsigned b)
{
    if (w->n < sizeof w->buf)
        w->buf[w->n++] = (unsigned char)b;
}

static void g16(gw *w, unsigned v)
{
    gb(w, v & 0xff);
    gb(w, (v >> 8) & 0xff);
}

/* the palette: red, green, blue, white, and a colour the transparent
 * index would otherwise show (magenta), so a transparent pixel drawn
 * as magenta is caught */
static const unsigned char palette[5 * 3] = {
    255, 0, 0,  0, 255, 0,  0, 0, 255,  255, 255, 255,  255, 0, 255
};

static void gif_header(gw *w, int sw, int sh)
{
    memcpy(w->buf + w->n, "GIF89a", 6);
    w->n += 6;
    g16(w, sw);
    g16(w, sh);
    gb(w, 0x80 | 0x02); /* global table, four entries (rounded to eight) */
    gb(w, 2);           /* background colour index */
    gb(w, 0);
    for (int i = 0; i < 8; i++)
        for (int c = 0; c < 3; c++)
            gb(w, i < 5 ? palette[i * 3 + c] : 0);
}

static void gif_loop(gw *w, int loop)
{
    gb(w, 0x21);
    gb(w, 0xff);
    gb(w, 11);
    memcpy(w->buf + w->n, "NETSCAPE2.0", 11);
    w->n += 11;
    gb(w, 3);
    gb(w, 1);
    g16(w, loop);
    gb(w, 0);
}

/* disposal: 0 none, 1 leave, 2 clear, 3 restore previous; transparent:
 * the index with no alpha, -1 for none; delay in hundredths */
static void gif_control(gw *w, int disposal, int delay, int transparent)
{
    gb(w, 0x21);
    gb(w, 0xf9);
    gb(w, 4);
    gb(w, (disposal & 7) << 2 | (transparent >= 0 ? 1 : 0));
    g16(w, delay);
    gb(w, transparent >= 0 ? transparent : 0);
    gb(w, 0);
}

/* one image: `idx` holds its pixel indices in storage order (raster, or
 * the four interlace passes when `interlace`) */
static void gif_image(gw *w, int x, int y, int iw, int ih, const unsigned char *idx,
                      bool interlace)
{
    gb(w, 0x2c);
    g16(w, x);
    g16(w, y);
    g16(w, iw);
    g16(w, ih);
    gb(w, interlace ? 0x40 : 0);
    /* LZW with a three-bit minimum code size (the palette has five
     * entries): clear, literal, clear, ... keeps the code size fixed */
    unsigned char data[16384];
    size_t n = 0;
    unsigned acc = 0;
    int nb = 0;
    int size = 4; /* min size + 1 */
    unsigned codes[2 * 4096 + 2];
    size_t nc = 0;
    codes[nc++] = 8; /* clear */
    for (int i = 0; i < iw * ih; i++) {
        codes[nc++] = idx[i];
        codes[nc++] = 8;
    }
    codes[nc++] = 9; /* end */
    for (size_t i = 0; i < nc; i++) {
        acc |= codes[i] << nb;
        nb += size;
        while (nb >= 8 && n < sizeof data) {
            data[n++] = (unsigned char)(acc & 0xff);
            acc >>= 8;
            nb -= 8;
        }
    }
    if (nb && n < sizeof data)
        data[n++] = (unsigned char)(acc & 0xff);
    gb(w, 3); /* minimum code size */
    for (size_t i = 0; i < n; i += 255) {
        size_t len = n - i < 255 ? n - i : 255;
        gb(w, len);
        memcpy(w->buf + w->n, data + i, len);
        w->n += len;
    }
    gb(w, 0);
}

static void gif_end(gw *w)
{
    gb(w, 0x3b);
}

/* ------------------------------------------------------------- helpers */

static fdk_color px(const fdk_image *img, int x, int y)
{
    return img->pixels[(size_t)y * img->w + x];
}

static void msleep(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* --------------------------------------------------------------- decoding */

static void test_disposal(void)
{
    /* screen 4x2; frame A covers it, frame B is a 2x2 patch at (1,0)
     * with transparent corners, frame C is a single pixel at (0,0) */
    static const unsigned char a[8] = { 0, 1, 2, 3, 3, 2, 1, 0 };
    static const unsigned char b[4] = { CLEAR_IDX, 1, 2, CLEAR_IDX };
    static const unsigned char c[1] = { 1 };
    for (int disposal = 0; disposal <= 3; disposal++) {
        gw w = { 0 };
        gif_header(&w, 4, 2);
        gif_loop(&w, 3);
        gif_control(&w, 0, 20, -1);
        gif_image(&w, 0, 0, 4, 2, a, false);
        gif_control(&w, disposal, 5, CLEAR_IDX);
        gif_image(&w, 1, 0, 2, 2, b, false);
        gif_control(&w, 0, 1, -1);
        gif_image(&w, 0, 0, 1, 1, c, false);
        gif_end(&w);
        fdk_anim_image *anim = fdk__gif_decode(w.buf, w.n);
        CHECK(anim, "disposal %d: decode failed: %s", disposal, fdk_last_error());
        if (!anim)
            continue;
        CHECK(fdk_anim_image_width(anim) == 4 && fdk_anim_image_height(anim) == 2,
              "disposal %d: %dx%d", disposal, fdk_anim_image_width(anim),
              fdk_anim_image_height(anim));
        CHECK(fdk_anim_image_frame_count(anim) == 3, "disposal %d: %d frames", disposal,
              fdk_anim_image_frame_count(anim));
        CHECK(fdk_anim_image_loop_count(anim) == 3, "disposal %d: loop %d", disposal,
              fdk_anim_image_loop_count(anim));
        CHECK(fdk_anim_image_frame_delay_ms(anim, 0) == 200, "disposal %d: delay %d", disposal,
              fdk_anim_image_frame_delay_ms(anim, 0));
        CHECK(fdk_anim_image_frame_delay_ms(anim, 1) == 50, "disposal %d: delay %d", disposal,
              fdk_anim_image_frame_delay_ms(anim, 1));
        CHECK(fdk_anim_image_frame_delay_ms(anim, 2) == 100, "disposal %d: delay %d", disposal,
              fdk_anim_image_frame_delay_ms(anim, 2));
        const fdk_image *f0 = fdk_anim_image_render(anim, 0);
        CHECK(f0 && px(f0, 0, 0) == A_RED && px(f0, 1, 0) == A_GREEN && px(f0, 3, 1) == A_RED &&
                  px(f0, 0, 1) == A_WHITE,
              "disposal %d: frame 0 pixels", disposal);
        const fdk_image *f1 = fdk_anim_image_render(anim, 1);
        CHECK(f1 && px(f1, 0, 0) == A_RED && px(f1, 1, 0) == A_GREEN && px(f1, 2, 0) == A_GREEN &&
                  px(f1, 1, 1) == A_BLUE && px(f1, 2, 1) == A_GREEN && px(f1, 3, 0) == A_WHITE,
              "disposal %d: frame 1 pixels %08x %08x %08x %08x", disposal,
              f1 ? (unsigned)px(f1, 1, 0) : 0, f1 ? (unsigned)px(f1, 2, 0) : 0,
              f1 ? (unsigned)px(f1, 1, 1) : 0, f1 ? (unsigned)px(f1, 2, 1) : 0);
        const fdk_image *f2 = fdk_anim_image_render(anim, 2);
        CHECK(f2 && px(f2, 0, 0) == A_GREEN, "disposal %d: frame 2 pixel (0,0)", disposal);
        fdk_color at20 = f2 ? px(f2, 2, 0) : 0, at21 = f2 ? px(f2, 2, 1) : 0;
        fdk_color want20 = disposal == 2 ? A_NONE : disposal == 3 ? A_BLUE : A_GREEN;
        fdk_color want21 = disposal == 2 ? A_NONE : A_GREEN;
        CHECK(at20 == want20 && at21 == want21,
              "disposal %d: frame 2 (2,0) %08x want %08x, (2,1) %08x want %08x", disposal,
              (unsigned)at20, (unsigned)want20, (unsigned)at21, (unsigned)want21);
        /* (1,1) was transparent in B: untouched by every disposal but clear */
        fdk_color want11 = disposal == 2 ? A_NONE : A_BLUE;
        CHECK(f2 && px(f2, 1, 1) == want11, "disposal %d: frame 2 (1,1) %08x want %08x",
              disposal, f2 ? (unsigned)px(f2, 1, 1) : 0, (unsigned)want11);
        /* random access: every frame reached on its own matches */
        fdk_color again[3][8];
        for (int f = 0; f < 3; f++) {
            const fdk_image *img = fdk_anim_image_render(anim, f);
            for (int i = 0; i < 8; i++)
                again[f][i] = img ? img->pixels[i] : 0;
        }
        const fdk_image *back = fdk_anim_image_render(anim, 1);
        CHECK(back && back->pixels[0] == again[1][0] && back->pixels[5] == again[1][5],
              "disposal %d: rendering frame 1 after frame 2 differs", disposal);
        fdk_anim_image_free(anim);
    }
}

static void test_interlace_clip_and_transparency(void)
{
    /* interlaced 4x4: the stored rows arrive as 0, 2, 1, 3 */
    gw w = { 0 };
    static const unsigned char raster[16] = { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 };
    static const unsigned char stored[16] = { 0, 0, 0, 0, 2, 2, 2, 2, 1, 1, 1, 1, 3, 3, 3, 3 };
    gif_header(&w, 4, 4);
    gif_image(&w, 0, 0, 4, 4, stored, true);
    gif_end(&w);
    fdk_anim_image *anim = fdk__gif_decode(w.buf, w.n);
    CHECK(anim, "interlace: decode failed: %s", fdk_last_error());
    if (anim) {
        const fdk_image *img = fdk_anim_image_render(anim, 0);
        static const fdk_color rowcol[4] = { A_RED, A_GREEN, A_BLUE, A_WHITE };
        bool ok = img;
        for (int y = 0; y < 4 && ok; y++)
            for (int x = 0; x < 4 && ok; x++)
                ok = px(img, x, y) == rowcol[y];
        CHECK(ok, "interlace: rows are not in raster order");
        fdk_anim_image_free(anim);
    }
    /* the same picture stored in raster order without the flag */
    w.n = 0;
    gif_header(&w, 4, 4);
    gif_image(&w, 0, 0, 4, 4, raster, false);
    gif_end(&w);
    anim = fdk__gif_decode(w.buf, w.n);
    CHECK(anim && fdk_anim_image_frame_count(anim) == 1 &&
              fdk_anim_image_loop_count(anim) == 0,
          "still GIF: one frame, no loop block");
    fdk_anim_image_free(anim);

    /* a frame hanging over the screen edge: only the on-screen part is
     * drawn; a transparent index shows nothing, not its palette colour */
    w.n = 0;
    static const unsigned char over[9] = { WHITE, CLEAR_IDX, CLEAR_IDX,
                                           CLEAR_IDX, CLEAR_IDX, CLEAR_IDX,
                                           CLEAR_IDX, CLEAR_IDX, CLEAR_IDX };
    gif_header(&w, 2, 2);
    gif_control(&w, 1, 0, CLEAR_IDX);
    gif_image(&w, 1, 1, 3, 3, over, false);
    gif_end(&w);
    anim = fdk__gif_decode(w.buf, w.n);
    CHECK(anim, "overhang: decode failed: %s", fdk_last_error());
    if (anim) {
        const fdk_image *img = fdk_anim_image_render(anim, 0);
        CHECK(img && px(img, 0, 0) == A_NONE && px(img, 1, 0) == A_NONE && px(img, 0, 1) == A_NONE &&
                  px(img, 1, 1) == A_WHITE, /* the one on-screen pixel */
              "overhang: pixels %08x %08x %08x %08x", img ? (unsigned)px(img, 0, 0) : 0,
              img ? (unsigned)px(img, 1, 0) : 0, img ? (unsigned)px(img, 0, 1) : 0,
              img ? (unsigned)px(img, 1, 1) : 0);
        CHECK(fdk_anim_image_frame_delay_ms(anim, 0) == 100, "overhang: a zero delay plays as 100 ms");
        fdk_anim_image_free(anim);
    }
}

static void test_rejections(void)
{
    gw w = { 0 };
    static const unsigned char one[1] = { WHITE };
    fdk_anim_image *a;

    /* not a GIF */
    const unsigned char pngish[16] = "GIF87x         ";
    a = fdk__gif_decode(pngish, sizeof pngish);
    CHECK(!a, "bad signature accepted");
    /* no image */
    w.n = 0;
    gif_header(&w, 4, 4);
    gif_end(&w);
    a = fdk__gif_decode(w.buf, w.n);
    CHECK(!a && !strcmp(fdk_last_error(), "gif: no image"), "no image: %s", fdk_last_error());
    /* empty logical screen */
    w.n = 0;
    memcpy(w.buf, "GIF89a", 6);
    w.n = 6;
    g16(&w, 0);
    g16(&w, 0);
    gb(&w, 0x80);
    gb(&w, 0);
    gb(&w, 0);
    a = fdk__gif_decode(w.buf, w.n);
    CHECK(!a, "empty screen accepted");
    /* oversized logical screen (65535 x 65535) */
    w.n = 0;
    memcpy(w.buf, "GIF89a", 6);
    w.n = 6;
    g16(&w, 65535);
    g16(&w, 65535);
    gb(&w, 0x80);
    gb(&w, 0);
    gb(&w, 0);
    a = fdk__gif_decode(w.buf, w.n);
    CHECK(!a, "oversized screen accepted");
    /* unknown block */
    w.n = 0;
    gif_header(&w, 4, 4);
    gb(&w, 0x55);
    gif_end(&w);
    a = fdk__gif_decode(w.buf, w.n);
    CHECK(!a && !strcmp(fdk_last_error(), "gif: unknown block"), "unknown block: %s",
          fdk_last_error());
    /* truncated inside the colour table */
    w.n = 0;
    gif_header(&w, 4, 4);
    a = fdk__gif_decode(w.buf, 20);
    CHECK(!a, "truncated header accepted");
    /* truncated inside the second frame: the first frame and the part
     * of the second decoded before the cut are kept */
    w.n = 0;
    static const unsigned char first[4] = { RED, RED, RED, RED };
    static const unsigned char second[4] = { GREEN, GREEN, GREEN, GREEN };
    gif_header(&w, 2, 2);
    gif_image(&w, 0, 0, 2, 2, first, false);
    size_t cut = w.n + 14; /* inside the second image's LZW data */
    gif_image(&w, 0, 0, 2, 2, second, false);
    gif_end(&w);
    a = fdk__gif_decode(w.buf, cut);
    CHECK(a && fdk_anim_image_frame_count(a) == 2, "truncated: %s, %d frames", fdk_last_error(),
          a ? fdk_anim_image_frame_count(a) : -1);
    if (a) {
        const fdk_image *img = fdk_anim_image_render(a, 1);
        CHECK(img && px(img, 0, 0) == A_GREEN, "truncated: the partial frame's first pixel");
        fdk_anim_image_free(a);
    }
    /* a zero-size image descriptor */
    w.n = 0;
    gif_header(&w, 2, 2);
    gb(&w, 0x2c);
    g16(&w, 0);
    g16(&w, 0);
    g16(&w, 0);
    g16(&w, 0);
    gb(&w, 0);
    gb(&w, 3);
    gb(&w, 0);
    gif_end(&w);
    a = fdk__gif_decode(w.buf, w.n);
    CHECK(!a, "zero-size image accepted");
    (void)one;
    /* bad indices on the public API */
    CHECK(!fdk_anim_image_render(NULL, 0), "render on NULL");
    CHECK(fdk_anim_image_frame_delay_ms(NULL, 0) == 0, "delay on NULL");
    CHECK(fdk_anim_image_width(NULL) == 0 && fdk_anim_image_frame_count(NULL) == 0,
          "dimensions on NULL");
    fdk_anim_image_free(NULL);
}

static void test_image_load(void)
{
    gw w = { 0 };
    static const unsigned char a[4] = { RED, GREEN, BLUE, WHITE };
    static const unsigned char b[1] = { WHITE };
    gif_header(&w, 2, 2);
    gif_image(&w, 0, 0, 2, 2, a, false);
    gif_control(&w, 1, 10, -1);
    gif_image(&w, 0, 0, 1, 1, b, false);
    gif_end(&w);
    char path[] = "/tmp/fdk_gif_regression_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0, "mkstemp");
    if (fd < 0)
        return;
    FILE *f = fdopen(fd, "wb");
    fwrite(w.buf, 1, w.n, f);
    fclose(f);
    fdk_image img;
    int rc = fdk_image_load(path, &img);
    CHECK(rc == 0, "fdk_image_load(gif): %s", fdk_last_error());
    if (rc == 0) {
        CHECK(img.w == 2 && img.h == 2, "load: %dx%d", img.w, img.h);
        CHECK(img.pixels[0] == A_RED && img.pixels[3] == A_WHITE, "load: first frame pixels");
        fdk_image_free(&img);
    }
    fdk_anim_image *anim = fdk_anim_image_load(path);
    CHECK(anim && fdk_anim_image_frame_count(anim) == 2, "fdk_anim_image_load: %s", fdk_last_error());
    if (anim) {
        /* the copy plays the same frames */
        fdk_anim_image *copy = fdk__anim_copy(anim);
        CHECK(copy && fdk_anim_image_frame_count(copy) == 2, "copy");
        if (copy) {
            const fdk_image *one = fdk_anim_image_render(copy, 1);
            CHECK(one && px(one, 0, 0) == A_WHITE, "copy: frame 1");
            fdk_anim_image_free(copy);
        }
        fdk_anim_image_free(anim);
    }
    /* a file that is not a GIF */
    FILE *bad = fopen(path, "wb");
    fwrite("not a gif at all", 1, 16, bad);
    fclose(bad);
    CHECK(!fdk_anim_image_load(path), "load: garbage accepted");
    remove(path);
}

/* the image widget plays a two-frame picture on its timer; the widget
 * tree works without a backend (the fake-window pattern) */
static void test_widget_playback(void)
{
    gw w = { 0 };
    static const unsigned char a[1] = { RED };
    static const unsigned char b[1] = { GREEN };
    gif_header(&w, 1, 1);
    gif_loop(&w, 0);
    gif_control(&w, 1, 1, -1); /* a delay of one hundredth: 100 ms */
    gif_image(&w, 0, 0, 1, 1, a, false);
    gif_control(&w, 1, 1, -1);
    gif_image(&w, 0, 0, 1, 1, b, false);
    gif_end(&w);
    fdk_anim_image *anim = fdk__gif_decode(w.buf, w.n);
    CHECK(anim, "playback: decode failed: %s", fdk_last_error());
    if (!anim)
        return;

    fdk_window win = { 0 };
    fdk_widget *root = fdk_widget_create(&win);
    CHECK(root, "playback: root widget");
    fdk_widget *img_w = fdk_widget_add(root, FDK_W_IMAGE);
    CHECK(img_w && fdk_widget_set_anim_image(img_w, anim) == 0, "playback: set: %s",
          fdk_last_error());
    const fdk_image *shown = fdk_widget_image(img_w);
    CHECK(shown && shown->w == 1 && shown->pixels[0] == A_RED, "playback: frame 0 shown first");
    /* the widget copied the picture: the original can go */
    fdk_anim_image_free(anim);
    anim = NULL;

    fdk_design design;
    fdk_design_current(&design);
    if (design.reduce_motion) {
        /* reduced motion rests on the first frame */
        msleep(250);
        fdk_async_poll();
        shown = fdk_widget_image(img_w);
        CHECK(shown && shown->pixels[0] == A_RED, "playback: reduced motion advanced the frame");
    } else {
        msleep(160);
        fdk_async_poll();
        shown = fdk_widget_image(img_w);
        CHECK(shown && shown->pixels[0] == A_GREEN, "playback: frame 1 did not arrive");
        msleep(160);
        fdk_async_poll();
        shown = fdk_widget_image(img_w);
        CHECK(shown && shown->pixels[0] == A_RED, "playback: the loop did not restart");
    }
    /* a still picture replaces the playback and clears the picture */
    CHECK(fdk_widget_set_image(img_w, NULL) == 0 && !fdk_widget_image(img_w), "playback: clear");
    msleep(160);
    fdk_async_poll();
    CHECK(!fdk_widget_image(img_w), "playback: a tick after clearing");
    /* a picture without frames is refused */
    fdk_anim_image *empty = fdk__anim_new(2, 2);
    CHECK(empty && fdk_widget_set_anim_image(img_w, empty) == -1, "playback: empty accepted");
    fdk_anim_image_free(empty);
    CHECK(fdk_widget_set_anim_image(root, NULL) == -1, "playback: a non-image widget accepted");
    fdk_widget_destroy(root);

    /* the loop count: one play rests on the last frame */
    w.n = 0;
    gif_header(&w, 1, 1);
    gif_loop(&w, 1);
    gif_control(&w, 1, 1, -1);
    gif_image(&w, 0, 0, 1, 1, a, false);
    gif_image(&w, 0, 0, 1, 1, b, false);
    gif_end(&w);
    anim = fdk__gif_decode(w.buf, w.n);
    root = fdk_widget_create(&win);
    img_w = fdk_widget_add(root, FDK_W_IMAGE);
    CHECK(anim && fdk_widget_set_anim_image(img_w, anim) == 0, "playback: loop 1 set");
    if (!design.reduce_motion) {
        for (int i = 0; i < 6; i++) {
            msleep(120);
            fdk_async_poll();
        }
        shown = fdk_widget_image(img_w);
        CHECK(shown && shown->pixels[0] == A_GREEN, "playback: loop 1 did not rest on the last frame");
    }
    fdk_anim_image_free(anim);
    fdk_widget_destroy(root);
}

int main(void)
{
    test_disposal();
    test_interlace_clip_and_transparency();
    test_rejections();
    test_image_load();
    test_widget_playback();
    if (fails) {
        printf("gif_regression: %d failure(s)\n", fails);
        return 1;
    }
    printf("gif_regression: all checks passed\n");
    return 0;
}
