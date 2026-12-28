/*
 * FDK — GIF decoder (GIF87a and GIF89a).
 *
 * The file is parsed block by block: the logical screen and its global
 * colour table, extensions (graphic control with the delay, the
 * transparent index and the disposal method; the Netscape loop count;
 * comments and plain text, skipped) and the image descriptors with
 * their colour table and LZW data. Every image becomes one frame of an
 * fdk_anim_image holding the pixels of its rectangle (the transparent
 * index, and any index outside the colour table, has no alpha).
 *
 * Limits: the logical screen and every frame rectangle are bounded by
 * FDK_ANIM_MAX_PIXELS, a picture holds at most FDK_ANIM_MAX_FRAMES
 * frames, and the LZW code size never exceeds twelve bits. A file that
 * is cut inside an image keeps the pixels decoded so far and ends the
 * picture there; a file with no image at all is an error.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *p, *end;
    bool oom;      /* a read ran past the end of the file */
} gif;

static bool fail(const char *why)
{
    fdk__set_error("gif: %s", why);
    return false;
}

static unsigned byte(gif *g)
{
    if (g->p >= g->end) {
        g->oom = true;
        return 0;
    }
    return *g->p++;
}

static unsigned le16(gif *g)
{
    unsigned v = byte(g);
    return v | byte(g) << 8;
}

/* ------------------------------------------------------------- the LZW reader */

typedef struct {
    const uint8_t *p, *end; /* the concatenated data sub-blocks */
    uint32_t bits;
    int nbits;
    int size;              /* bits per code */
    int next;              /* the next free dictionary slot */
    uint16_t prefix[4096]; /* the code this entry extends */
    uint8_t suffix[4096];  /* its last byte */
} lzw;

/* the next code, -1 when the data ran out */
static int lzw_code(lzw *l)
{
    while (l->nbits < l->size) {
        if (l->p >= l->end)
            return -1;
        l->bits |= (uint32_t)*l->p++ << l->nbits;
        l->nbits += 8;
    }
    int code = (int)(l->bits & ((1u << l->size) - 1));
    l->bits >>= l->size;
    l->nbits -= l->size;
    return code;
}

/* Expand the LZW data into `out` (w by h pixel indices, raster order).
 * Returns the number of indices written. */
static size_t lzw_expand(const uint8_t *data, size_t n, int min_size,
                         uint8_t *out, size_t count)
{
    if (min_size < 2 || min_size > 11)
        return 0;
    lzw l;
    memset(&l, 0, sizeof l);
    l.p = data;
    l.end = data + n;
    int clear = 1 << min_size, end = clear + 1;
    l.size = min_size + 1;
    l.next = end + 1;
    for (int i = 0; i < clear; i++)
        l.suffix[i] = (uint8_t)i;
    size_t written = 0;
    int prev = -1;
    uint8_t stack[4097];
    for (;;) {
        int code = lzw_code(&l);
        if (code < 0)
            break; /* the data ended: keep what was written */
        if (code == clear) {
            l.size = min_size + 1;
            l.next = end + 1;
            prev = -1;
            continue;
        }
        if (code == end)
            break;
        int first;
        size_t n_stack = 0;
        if (code < clear && prev < 0) {
            /* the first code after a clear is a literal */
            stack[n_stack++] = l.suffix[code];
            first = code;
        } else if (code < l.next && prev >= 0) {
            /* walk the prefix chain of an existing entry */
            int c = code;
            while (c >= clear + 2) {
                if (n_stack >= sizeof stack)
                    return written; /* a cycle: damaged dictionary */
                stack[n_stack++] = l.suffix[c];
                c = l.prefix[c];
            }
            stack[n_stack++] = l.suffix[c];
            first = c;
            if (l.next < 4096) {
                l.prefix[l.next] = (uint16_t)prev;
                l.suffix[l.next] = (uint8_t)first;
                l.next++;
            }
        } else if (code == l.next && prev >= 0) {
            /* the KwKwK case: the previous string plus its own first byte */
            int c = prev;
            while (c >= clear + 2) {
                if (n_stack >= sizeof stack)
                    return written;
                stack[n_stack++] = l.suffix[c];
                c = l.prefix[c];
            }
            stack[n_stack++] = l.suffix[c];
            first = c;
            stack[n_stack++] = (uint8_t)first;
            if (l.next < 4096) {
                l.prefix[l.next] = (uint16_t)prev;
                l.suffix[l.next] = (uint8_t)first;
                l.next++;
            }
        } else {
            break; /* a code the dictionary cannot hold: damaged data */
        }
        /* the stack holds the string back to front */
        while (n_stack && written < count)
            out[written++] = stack[--n_stack];
        if (written >= count)
            break;
        if (l.next == (1 << l.size) && l.size < 12)
            l.size++;
        prev = code;
    }
    return written;
}

/* --------------------------------------------------------------- GIF parsing */

/* read every data sub-block into one buffer; NULL when out of memory or
 * when the blocks run past the end of the file */
static uint8_t *read_sub_blocks(gif *g, size_t *n_out, size_t cap)
{
    size_t n = 0, cap_alloc = 256;
    uint8_t *buf = malloc(cap_alloc);
    if (!buf)
        return NULL;
    for (;;) {
        size_t len = byte(g);
        if (g->oom)
            break;
        if (len == 0)
            break;
        if (n + len > cap || n + len < n) {
            free(buf);
            return NULL;
        }
        if (n + len > cap_alloc) {
            while (cap_alloc < n + len)
                cap_alloc *= 2;
            uint8_t *bigger = realloc(buf, cap_alloc);
            if (!bigger) {
                free(buf);
                return NULL;
            }
            buf = bigger;
        }
        if ((size_t)(g->end - g->p) < len) {
            /* the file ends inside the block: keep the bytes that exist */
            memcpy(buf + n, g->p, (size_t)(g->end - g->p));
            n += (size_t)(g->end - g->p);
            g->p = g->end;
            g->oom = true;
            break;
        }
        memcpy(buf + n, g->p, len);
        g->p += len;
        n += len;
    }
    *n_out = n;
    return buf;
}

/* skip every data sub-block of an extension */
static void skip_sub_blocks(gif *g)
{
    for (;;) {
        size_t len = byte(g);
        if (g->oom || len == 0)
            return;
        if ((size_t)(g->end - g->p) < len) {
            g->oom = true;
            return;
        }
        g->p += len;
    }
}

static uint32_t colour_at(const uint8_t *table, int table_size, int index)
{
    if (index < 0 || index >= table_size || !table)
        return 0; /* outside the table: transparent */
    return FDK_RGB(table[index * 3], table[index * 3 + 1], table[index * 3 + 2]);
}

/* one image descriptor: decode its pixels and append the frame */
static bool read_image(gif *g, fdk_anim_image *a, const uint8_t *gct,
                       int gct_size, int disposal, int delay_ms,
                       int transparent)
{
    int x = (int)le16(g), y = (int)le16(g);
    int w = (int)le16(g), h = (int)le16(g);
    unsigned flags = byte(g);
    if (g->oom)
        return fail("truncated image descriptor");
    if (w <= 0 || h <= 0)
        return fail("empty image");
    if ((uint64_t)w * h > FDK_ANIM_MAX_PIXELS)
        return fail("image too large");
    if (x + w > 65535 || y + h > 65535)
        return fail("image rectangle outside the screen");
    const uint8_t *ct = gct;
    int ct_size = gct_size;
    if (flags & 0x80) {
        int size = 2 << (flags & 7);
        if ((size_t)(g->end - g->p) < (size_t)size * 3)
            return fail("truncated local colour table");
        ct = g->p;
        ct_size = size;
        g->p += (size_t)size * 3;
    }
    int min_size = (int)byte(g);
    size_t data_n = 0;
    uint8_t *data = read_sub_blocks(g, &data_n, FDK_ANIM_MAX_PIXELS * 2);
    if (!data)
        return fail("image data too large");
    uint8_t *idx = malloc((size_t)w * h);
    uint32_t *pixels = fdk__mem_alloc((size_t)w * h, sizeof *pixels);
    if (!idx || !pixels) {
        free(idx);
        free(pixels);
        free(data);
        return fail("out of memory");
    }
    memset(idx, transparent >= 0 ? transparent : 0, (size_t)w * h);
    size_t written = lzw_expand(data, data_n, min_size, idx, (size_t)w * h);
    free(data);
    bool complete = written == (size_t)w * h;
    /* de-interlace: the rows arrive in four passes */
    if (flags & 0x40) {
        uint8_t *raster = malloc((size_t)w * h);
        if (!raster) {
            free(idx);
            free(pixels);
            return fail("out of memory");
        }
        memcpy(raster, idx, (size_t)w * h);
        static const int start[4] = { 0, 4, 2, 1 };
        static const int step[4] = { 8, 8, 4, 2 };
        size_t from = 0;
        for (int pass = 0; pass < 4; pass++)
            for (int row = start[pass]; row < h; row += step[pass]) {
                if (from + (size_t)w > written)
                    break;
                memcpy(idx + (size_t)row * w, raster + from, (size_t)w);
                from += (size_t)w;
            }
        free(raster);
    }
    for (size_t i = 0; i < (size_t)w * h; i++) {
        int index = idx[i];
        pixels[i] = index == transparent ? 0 : colour_at(ct, ct_size, index);
    }
    free(idx);
    if (!fdk__anim_add_frame(a, x, y, w, h, disposal, FDK_ANIM_KEEP_TRANSPARENT, true, delay_ms, pixels)) {
        return fail("too many frames");
    }
    /* an incomplete frame ends the picture: the data was cut or damaged */
    return complete && !g->oom;
}

/* Decode a GIF into a new animated picture. A still GIF yields one
 * frame. */
fdk_anim_image *fdk__gif_decode(const uint8_t *p, size_t n)
{
    if (!p || n < 13 || memcmp(p, "GIF8", 4) != 0 ||
        (p[4] != '7' && p[4] != '9') || p[5] != 'a') {
        fail("not a GIF image");
        return NULL;
    }
    gif g = { p + 6, p + n, false };
    int w = (int)le16(&g), h = (int)le16(&g);
    unsigned flags = byte(&g);
    byte(&g); /* background colour index: informational */
    byte(&g); /* pixel aspect ratio */
    if (w <= 0 || h <= 0) {
        fail("empty logical screen");
        return NULL;
    }
    if ((uint64_t)w * h > FDK_ANIM_MAX_PIXELS) {
        fail("logical screen too large");
        return NULL;
    }
    const uint8_t *gct = NULL;
    int gct_size = 0;
    if (flags & 0x80) {
        gct_size = 2 << (flags & 7);
        if ((size_t)(g.end - g.p) < (size_t)gct_size * 3) {
            fail("truncated global colour table");
            return NULL;
        }
        gct = g.p;
        g.p += (size_t)gct_size * 3;
    }
    fdk_anim_image *a = fdk__anim_new(w, h);
    if (!a) {
        fail("out of memory");
        return NULL;
    }
    int disposal = 0, delay_ms = 0, transparent = -1;
    bool done = false;
    while (!done && !g.oom) {
        unsigned block = byte(&g);
        switch (block) {
        case 0x3b: /* trailer */
            done = true;
            break;
        case 0x21: { /* extension */
            unsigned label = byte(&g);
            if (label == 0xf9) { /* graphic control */
                size_t len = byte(&g);
                if (g.oom || len < 4) {
                    skip_sub_blocks(&g);
                    break;
                }
                unsigned packed = byte(&g);
                int delay = (int)le16(&g); /* hundredths of a second */
                transparent = (packed & 1) ? (int)byte(&g) : -1;
                disposal = (packed >> 2) & 7;
                if (disposal > 3)
                    disposal = 0; /* undefined methods: leave the frame */
                /* browsers play a delay of a hundredth or less as 100 ms */
                delay_ms = delay <= 1 ? 100 : delay * 10;
                for (size_t i = 4; i < len; i++)
                    byte(&g);
                skip_sub_blocks(&g);
            } else if (label == 0xff) { /* application extension */
                size_t app_n = 0;
                uint8_t *app = read_sub_blocks(&g, &app_n, 64);
                if (app) {
                    /* NETSCAPE2.0: the loop count lives in a three-byte
                     * sub-block after the eleven-byte identifier */
                    if (app_n >= 14 && memcmp(app, "NETSCAPE2.0", 11) == 0 &&
                        app[11] == 1)
                        fdk__anim_set_loop(a, app[12] | app[13] << 8);
                    free(app);
                }
            } else {
                skip_sub_blocks(&g);
            }
            break;
        }
        case 0x2c: { /* image descriptor */
            if (!read_image(&g, a, gct, gct_size, disposal, delay_ms,
                            transparent))
                done = true;
            /* the control block applies to one image only */
            disposal = 0;
            delay_ms = 0;
            transparent = -1;
            if (g.oom)
                done = true;
            break;
        }
        case 0x00:
            break; /* a stray block terminator */
        default:
            fdk_anim_image_free(a);
            fail("unknown block");
            return NULL;
        }
    }
    if (a->n == 0) {
        fdk_anim_image_free(a);
        fail("no image");
        return NULL;
    }
    return a;
}
