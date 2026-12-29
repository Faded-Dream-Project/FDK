/* Asynchronous image loading: the decoded image equals the synchronous
 * decode, the progress fractions increase to 1 for a format that reports
 * them, a missing file reports an error, a cancelled load never reports
 * and leaks nothing, and concurrent loads — among them PNGs whose deflate
 * blocks use the fixed Huffman trees the decoder builds lazily — decode
 * independently. Meant to run under the thread sanitizer as well as the
 * address sanitizer. */
#include <fdk/fdk.h>

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#ifdef FDK_HAVE_THREADS
#include <threads.h>
#define REQUEST_HANDLE(req) assert(req)
#else
/* without threads the decode runs before the call returns and there is
 * no handle to cancel */
#define REQUEST_HANDLE(req) assert((req) == NULL)
#endif

#define W 64
#define H 48

typedef struct {
    fdk_image image;
    char error[512];
    double fractions[256];
    int n_fractions, calls;
} result;

static void on_progress(void *user, double fraction)
{
    result *r = user;
    if (r->n_fractions < 256)
        r->fractions[r->n_fractions++] = fraction;
}

static void on_loaded(void *user, fdk_image *image, const char *error)
{
    result *r = user;
    r->calls++;
    if (image) {
        r->image = *image; /* keep it: the request then frees nothing */
        image->pixels = NULL;
    } else {
        snprintf(r->error, sizeof r->error, "%s", error ? error : "");
    }
}

/* let the worker finish and its reports arrive */
static void settle(result *r)
{
    for (int i = 0; i < 5000 && !r->calls; i++) {
        fdk_async_poll();
        struct timespec ts = { 0, 2000000 };
        nanosleep(&ts, NULL);
    }
    for (int i = 0; i < 20; i++)
        fdk_async_poll();
    assert(r->calls == 1);
}

static uint32_t crc32_of(const unsigned char *p, size_t n)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++)
        c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* bits of a code into a stream written least significant bit first;
 * Huffman codes arrive most significant bit first */
static size_t put_bits(unsigned char *out, size_t bit, uint32_t code, int n, bool msb)
{
    for (int i = 0; i < n; i++, bit++) {
        int v = msb ? (int)((code >> (n - 1 - i)) & 1) : (int)((code >> i) & 1);
        if (v)
            out[bit / 8] |= (unsigned char)(1u << (bit % 8));
    }
    return bit;
}

static void put_chunk(unsigned char *out, size_t *o, const char *type, const unsigned char *data, size_t n)
{
    unsigned char *p = out + *o;
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
    memcpy(p + 4, type, 4);
    if (n)
        memcpy(p + 8, data, n);
    uint32_t crc = crc32_of(p + 4, 4 + n);
    p[8 + n] = (unsigned char)(crc >> 24);
    p[9 + n] = (unsigned char)(crc >> 16);
    p[10 + n] = (unsigned char)(crc >> 8);
    p[11 + n] = (unsigned char)crc;
    *o += 12 + n;
}

/* a w x h RGB PNG of one colour whose deflate block is a fixed-Huffman
 * block of literals (RFC 1951 3.2.6): the decoder builds its fixed trees
 * at first use, from several threads at once in this test */
static size_t fixed_png(unsigned char *out, int w, int h, uint32_t colour)
{
    unsigned char raw[4096], z[8192];
    size_t raw_n = 0;
    for (int y = 0; y < h; y++) {
        raw[raw_n++] = 0; /* no filter */
        for (int x = 0; x < w; x++) {
            raw[raw_n++] = (unsigned char)(colour >> 16);
            raw[raw_n++] = (unsigned char)(colour >> 8);
            raw[raw_n++] = (unsigned char)colour;
        }
    }
    memset(z, 0, sizeof z);
    size_t n = 0, bit = 0;
    z[n++] = 0x78; /* zlib: no compression, no dictionary */
    z[n++] = 0x01;
    bit = put_bits(z + n, bit, 1, 1, false); /* BFINAL */
    bit = put_bits(z + n, bit, 1, 2, false); /* BTYPE 01: fixed trees */
    for (size_t i = 0; i < raw_n; i++) {
        unsigned b = raw[i];
        if (b < 144)
            bit = put_bits(z + n, bit, 0x30 + b, 8, true);
        else
            bit = put_bits(z + n, bit, 0x190 + b - 144, 9, true);
    }
    bit = put_bits(z + n, bit, 0, 7, true); /* end of block */
    n += (bit + 7) / 8;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) {
        a = (a + raw[i]) % 65521;
        b = (b + a) % 65521;
    }
    z[n++] = (unsigned char)(b >> 8);
    z[n++] = (unsigned char)b;
    z[n++] = (unsigned char)(a >> 8);
    z[n++] = (unsigned char)a;

    memcpy(out, "\x89PNG\r\n\x1a\n", 8);
    size_t o = 8;
    unsigned char ihdr[13] = { 0, 0, 0, (unsigned char)w, 0, 0, 0, (unsigned char)h, 8, 2, 0, 0, 0 };
    put_chunk(out, &o, "IHDR", ihdr, 13);
    put_chunk(out, &o, "IDAT", z, n);
    put_chunk(out, &o, "IEND", NULL, 0);
    return o;
}

static char tmpdir[64];

static void path_of(char *path, size_t cap, const char *name)
{
    snprintf(path, cap, "%s/%s", tmpdir, name);
}

static void write_file(const char *name, const void *data, size_t n)
{
    char path[128];
    path_of(path, sizeof path, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "cannot write %s\\n", path);
        assert(0);
    }
    assert(fwrite(data, 1, n, f) == n);
    fclose(f);
}

static uint32_t pattern(int x, int y)
{
    return 0xff000000u | (unsigned)((x * 7 + y * 13) & 0xff) << 16 | (unsigned)((x * y) & 0xff) << 8
           | (unsigned)((y * 3 + x) & 0xff);
}

#ifdef FDK_HAVE_THREADS
static int decode_many(void *p)
{
    (void)p;
    for (int i = 0; i < 60; i++)
        for (int k = 0; k < 3; k++) {
            fdk_image img;
            char path[128], name[32];
            snprintf(name, sizeof name, "fixed%d.png", k);
            path_of(path, sizeof path, name);
            assert(fdk_image_load(path, &img) == 0);
            assert(img.w == 8 + k && img.h == 8);
            assert(img.pixels[0] == (0xff000000u | (0x102030u * (unsigned)(k + 1))));
            fdk_image_free(&img);
        }
    return 0;
}
#endif

int main(void)
{
    snprintf(tmpdir, sizeof tmpdir, "/tmp/fdk-image-async-%d", (int)getpid());
    assert(mkdir(tmpdir, 0700) == 0 || errno == EEXIST);

    /* a PNG with a pattern, the same picture as a PPM, and three
     * fixed-tree PNGs */
    fdk_image src;
    src.w = W;
    src.h = H;
    src.pixels = malloc((size_t)W * H * sizeof *src.pixels);
    assert(src.pixels);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            src.pixels[y * W + x] = pattern(x, y);
    char png_path[128], ppm_path[128];
    path_of(png_path, sizeof png_path, "pic.png");
    path_of(ppm_path, sizeof ppm_path, "pic.ppm");
    assert(fdk_image_save(&src, png_path) == 0);
    {
        unsigned char *ppm = malloc(64 + (size_t)W * H * 3);
        assert(ppm);
        int n = snprintf((char *)ppm, 64, "P6\n%d %d\n255\n", W, H);
        for (int i = 0; i < W * H; i++) {
            ppm[n++] = (unsigned char)(src.pixels[i] >> 16);
            ppm[n++] = (unsigned char)(src.pixels[i] >> 8);
            ppm[n++] = (unsigned char)src.pixels[i];
        }
        write_file("pic.ppm", ppm, (size_t)n);
        free(ppm);
    }
    for (int k = 0; k < 3; k++) {
        unsigned char png[16384];
        size_t n = fixed_png(png, 8 + k, 8, 0x102030u * (unsigned)(k + 1));
        char name[32];
        snprintf(name, sizeof name, "fixed%d.png", k);
        write_file(name, png, n);
    }
    fdk_image check;
    char path[128];
    path_of(path, sizeof path, "fixed0.png");
    assert(fdk_image_load(path, &check) == 0 && check.w == 8 && check.h == 8);
    assert(check.pixels[0] == (0xff000000u | 0x102030u));
    fdk_image_free(&check);

    /* the asynchronous decode equals the synchronous one, and the
     * progress fractions grow to 1 */
    result r;
    memset(&r, 0, sizeof r);
    fdk_image_request *req = fdk_image_load_async(png_path, on_loaded, on_progress, &r);
    REQUEST_HANDLE(req);
    settle(&r);
    assert(r.image.w == W && r.image.h == H);
    assert(memcmp(r.image.pixels, src.pixels, (size_t)W * H * 4) == 0);
    assert(r.n_fractions >= 1 && r.fractions[r.n_fractions - 1] == 1.0);
    for (int i = 1; i < r.n_fractions; i++)
        assert(r.fractions[i] > r.fractions[i - 1]);
    fdk_image_free(&r.image);

    /* a PPM reports its rows */
    memset(&r, 0, sizeof r);
    req = fdk_image_load_async(ppm_path, on_loaded, on_progress, &r);
    REQUEST_HANDLE(req);
    settle(&r);
    assert(r.image.w == W && r.image.h == H && r.n_fractions >= 1);
    assert(r.fractions[r.n_fractions - 1] == 1.0);
    fdk_image_free(&r.image);

    /* a missing file: no image, an error */
    memset(&r, 0, sizeof r);
    req = fdk_image_load_async("/nonexistent-fdk-async/x.png", on_loaded, NULL, &r);
    REQUEST_HANDLE(req);
    settle(&r);
    assert(r.image.pixels == NULL && r.error[0]);
    /* without a progress callback nothing is reported */
    memset(&r, 0, sizeof r);
    req = fdk_image_load_async(png_path, on_loaded, NULL, &r);
    REQUEST_HANDLE(req);
    settle(&r);
    assert(r.image.w == W && r.n_fractions == 0);
    fdk_image_free(&r.image);
    /* bad arguments */
    assert(fdk_image_load_async(NULL, on_loaded, NULL, &r) == NULL);
    assert(fdk_image_load_async(png_path, NULL, NULL, &r) == NULL);
    assert(fdk_last_error() && *fdk_last_error());
    fdk_image_load_cancel(NULL);

#ifdef FDK_HAVE_THREADS
    /* a cancelled load never reports, and leaks nothing (the sanitizer
     * checks the latter) */
    memset(&r, 0, sizeof r);
    fdk_image_request *cancelled = fdk_image_load_async(png_path, on_loaded, on_progress, &r);
    fdk_image_load_cancel(cancelled);
    struct timespec ts = { 0, 300000000 };
    nanosleep(&ts, NULL);
    for (int i = 0; i < 50; i++)
        fdk_async_poll();
    assert(r.calls == 0 && r.n_fractions == 0);
    /* many loads at once: every one reports its own picture */
    result results[8];
    memset(results, 0, sizeof results);
    for (int i = 0; i < 8; i++) {
        path_of(path, sizeof path, i % 2 ? "pic.png" : "pic.ppm");
        assert(fdk_image_load_async(path, on_loaded, NULL, &results[i]));
    }
    for (int i = 0; i < 8; i++) {
        settle(&results[i]);
        assert(results[i].image.w == W);
        assert(memcmp(results[i].image.pixels, src.pixels, (size_t)W * H * 4) == 0);
        fdk_image_free(&results[i].image);
    }
    /* the decoders' lazily built tables, from four threads at once */
    thrd_t threads[4];
    for (int i = 0; i < 4; i++)
        assert(thrd_create(&threads[i], decode_many, NULL) == thrd_success);
    for (int i = 0; i < 4; i++)
        thrd_join(threads[i], NULL);
#endif

    free(src.pixels);
    remove(png_path);
    remove(ppm_path);
    for (int k = 0; k < 3; k++) {
        char name[32];
        snprintf(name, sizeof name, "fixed%d.png", k);
        path_of(path, sizeof path, name);
        remove(path);
    }
    assert(rmdir(tmpdir) == 0);
    printf("image_async_regression: OK\n");
    return 0;
}
