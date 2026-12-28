/*
 * FDK — animated pictures: the frames a multi-image format decodes to
 * (GIF and WebP), their placement, timing and disposal, and the canvas
 * they composite onto.
 *
 * A frame holds the straight ARGB pixels of its rectangle and the way
 * they combine with the canvas when the frame is drawn: transparent
 * pixels leave the canvas untouched (GIF), every pixel replaces the
 * canvas (WebP without blending), or the pixels alpha-blend over the
 * canvas (WebP with blending). Drawing order is the frame order. After
 * a frame's display time its disposal method decides what happens to its
 * rectangle before the next frame: nothing (leave it), restore to
 * background (clear it) or restore to previous (put back what the
 * rectangle held before the frame was drawn). Rendering frames in order
 * does the work of one frame; any other frame is reached by replaying
 * from the first.
 *
 * WebP frames composite as libwebp's animation decoder composes them:
 * key frames are copied without blending, and after a frame restored its
 * rectangle to background the next blending frame is copied there.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

struct fdk_anim_frame {
    int x, y, w, h;     /* the rectangle inside the logical screen */
    int disposal;       /* 0 none, 1 leave, 2 clear, 3 restore previous */
    int compose;        /* FDK_ANIM_KEEP_TRANSPARENT, _REPLACE or _BLEND */
    bool alpha;         /* the frame carries an alpha channel (VP8L hint or ALPH) */
    int delay_ms;
    uint32_t *pixels;   /* w by h straight ARGB, alpha 0 for transparent */
};

/* a new picture of `w` by `h` pixels, holding no frames yet */
fdk_anim_image *fdk__anim_new(int w, int h)
{
    if (w <= 0 || h <= 0 || (uint64_t)w * h > FDK_ANIM_MAX_PIXELS)
        return NULL;
    fdk_anim_image *a = calloc(1, sizeof *a);
    if (!a)
        return NULL;
    a->w = w;
    a->h = h;
    a->rendered = -1;
    a->canvas = fdk__mem_alloc((size_t)w * h, sizeof *a->canvas);
    if (!a->canvas) {
        free(a);
        return NULL;
    }
    /* the canvas starts transparent: a first frame may cover part of it */
    memset(a->canvas, 0, (size_t)w * h * sizeof *a->canvas);
    a->view.w = w;
    a->view.h = h;
    a->view.pixels = a->canvas;
    return a;
}

void fdk__anim_set_loop(fdk_anim_image *a, int loop)
{
    a->loop = loop;
}

/* append a frame taking ownership of `pixels` (w by h); false when the
 * frame cannot be added (the pixels are freed then) */
bool fdk__anim_add_frame(fdk_anim_image *a, int x, int y, int w, int h,
                         int disposal, int compose, bool alpha, int delay_ms, uint32_t *pixels)
{
    if (w <= 0 || h <= 0 || !pixels || (uint64_t)w * h > FDK_ANIM_MAX_PIXELS ||
        a->n >= FDK_ANIM_MAX_FRAMES) {
        free(pixels);
        return false;
    }
    if (a->n == a->cap) {
        int cap = a->cap ? a->cap * 2 : 8;
        struct fdk_anim_frame *f = realloc(a->frames, (size_t)cap * sizeof *f);
        if (!f) {
            free(pixels);
            return false;
        }
        a->frames = f;
        a->cap = cap;
    }
    struct fdk_anim_frame *f = &a->frames[a->n++];
    f->x = x;
    f->y = y;
    f->w = w;
    f->h = h;
    f->disposal = disposal;
    f->compose = compose == FDK_ANIM_REPLACE || compose == FDK_ANIM_BLEND ? compose : 0;
    f->alpha = alpha;
    f->delay_ms = delay_ms;
    f->pixels = pixels;
    return true;
}

/* the part of the frame's rectangle that lies on the canvas */
static bool clip(const fdk_anim_image *a, const struct fdk_anim_frame *f,
                 int *x0, int *y0, int *x1, int *y1)
{
    *x0 = f->x > 0 ? f->x : 0;
    *y0 = f->y > 0 ? f->y : 0;
    *x1 = f->x + f->w < a->w ? f->x + f->w : a->w;
    *y1 = f->y + f->h < a->h ? f->y + f->h : a->h;
    return *x0 < *x1 && *y0 < *y1;
}

static uint32_t blend(uint32_t src, uint32_t dst);

/* `n` pixels over the canvas; fully opaque pixels are kept as they are */
static void blend_range(const uint32_t *src, uint32_t *dst, int n)
{
    for (int x = 0; x < n; x++, src++, dst++)
        *dst = *src >> 24 == 255 ? *src : blend(*src, *dst);
}

/* A WebP frame is a key frame when nothing of the canvas can show
 * through: the first frame, an opaque or non-blending frame that covers
 * the canvas, or any frame after a full-canvas frame (or chain of key
 * frames) that was disposed to background. libwebp copies key frames
 * without blending, which keeps their colours exact. */
static bool is_key_frame(const fdk_anim_image *a, int i, bool prev_key)
{
    const struct fdk_anim_frame *f = &a->frames[i];
    if (f->compose == FDK_ANIM_KEEP_TRANSPARENT)
        return false;
    bool full = f->w == a->w && f->h == a->h;
    if (i == 0)
        return true;
    if ((!f->alpha || f->compose == FDK_ANIM_REPLACE) && full)
        return true;
    return a->frames[i - 1].disposal == 2 &&
           ((a->frames[i - 1].w == a->w && a->frames[i - 1].h == a->h) || prev_key);
}

/* `key`: the frame starts a new picture (the canvas is cleared first);
 * `prev`: the frame drawn before this one, NULL for the first frame */
static void draw(fdk_anim_image *a, const struct fdk_anim_frame *f, bool key,
                 const struct fdk_anim_frame *prev)
{
    int x0, y0, x1, y1;
    if (key)
        memset(a->canvas, 0, (size_t)a->w * a->h * sizeof *a->canvas);
    if (!clip(a, f, &x0, &y0, &x1, &y1))
        return;
    if (f->disposal == 3) {
        /* remember the rectangle as it is before the frame is drawn */
        if (!a->saved)
            a->saved = fdk__mem_alloc((size_t)a->w * a->h, sizeof *a->saved);
        if (!a->saved)
            return;
        for (int y = y0; y < y1; y++)
            memcpy(a->saved + (size_t)y * a->w + x0, a->canvas + (size_t)y * a->w + x0,
                   (size_t)(x1 - x0) * sizeof *a->canvas);
    }
    for (int y = y0; y < y1; y++) {
        const uint32_t *src = f->pixels + (size_t)(y - f->y) * f->w + (x0 - f->x);
        uint32_t *dst = a->canvas + (size_t)y * a->w + x0;
        if (f->compose == FDK_ANIM_REPLACE || (f->compose == FDK_ANIM_BLEND && key)) {
            memcpy(dst, src, (size_t)(x1 - x0) * sizeof *dst);
        } else if (f->compose == FDK_ANIM_BLEND) {
            /* A rectangle the previous frame restored to background is
             * transparent again, so the frame's pixels there need no blending
             * (which would darken them); only the rest of the row is. */
            int width = x1 - x0, s = 0, e = 0;
            if (prev && prev->disposal == 2 && y >= prev->y && y < prev->y + prev->h) {
                s = prev->x - x0;
                e = prev->x + prev->w - x0;
                if (s < 0)
                    s = 0;
                if (s > width)
                    s = width;
                if (e < 0)
                    e = 0;
                if (e > width)
                    e = width;
            }
            blend_range(src, dst, s);
            memcpy(dst + s, src + s, (size_t)(e - s) * sizeof *dst);
            blend_range(src + e, dst + e, width - e);
        } else {
            for (int x = x0; x < x1; x++, src++, dst++)
                if (*src >> 24)
                    *dst = *src;
        }
    }
}

/* Straight alpha `src` over `dst`, with libwebp's rounding */
static uint32_t blend(uint32_t src, uint32_t dst)
{
    unsigned sa = src >> 24;
    if (sa == 0)
        return dst;
    unsigned da = dst >> 24;
    unsigned dfa = (da * (256 - sa)) >> 8;
    unsigned a = sa + dfa;
    unsigned scale = (1u << 24) / a;
    unsigned r = (((src >> 16 & 255) * sa + (dst >> 16 & 255) * dfa) * scale) >> 24;
    unsigned g = (((src >> 8 & 255) * sa + (dst >> 8 & 255) * dfa) * scale) >> 24;
    unsigned b = (((src & 255) * sa + (dst & 255) * dfa) * scale) >> 24;
    return a << 24 | r << 16 | g << 8 | b;
}

static void dispose(fdk_anim_image *a, const struct fdk_anim_frame *f)
{
    int x0, y0, x1, y1;
    if (f->disposal < 2 || !clip(a, f, &x0, &y0, &x1, &y1))
        return;
    if (f->disposal == 2) {
        /* restore to background: the rectangle becomes transparent */
        for (int y = y0; y < y1; y++)
            memset(a->canvas + (size_t)y * a->w + x0, 0,
                   (size_t)(x1 - x0) * sizeof *a->canvas);
    } else if (a->saved) {
        for (int y = y0; y < y1; y++)
            memcpy(a->canvas + (size_t)y * a->w + x0, a->saved + (size_t)y * a->w + x0,
                   (size_t)(x1 - x0) * sizeof *a->canvas);
    }
}

static void empty(fdk_anim_image *a)
{
    memset(a->canvas, 0, (size_t)a->w * a->h * sizeof *a->canvas);
    a->rendered = -1;
}

const fdk_image *fdk_anim_image_render(fdk_anim_image *a, int frame)
{
    if (!a || frame < 0 || frame >= a->n)
        return NULL;
    if (frame != a->rendered + 1)
        empty(a); /* a jump: replay from the first frame */
    if (a->rendered >= 0)
        dispose(a, &a->frames[a->rendered]);
    /* the frame on the canvas is a key frame or not; the next frame's
     * status depends on it, so it survives between render calls */
    bool prev_key = a->rendered >= 0 && a->rendered_key;
    for (int i = a->rendered + 1; i <= frame; i++) {
        prev_key = is_key_frame(a, i, prev_key);
        draw(a, &a->frames[i], prev_key, i > 0 ? &a->frames[i - 1] : NULL);
        if (i < frame)
            dispose(a, &a->frames[i]);
    }
    a->rendered = frame;
    a->rendered_key = prev_key;
    return &a->view;
}

fdk_anim_image *fdk__anim_copy(const fdk_anim_image *src)
{
    if (!src)
        return NULL;
    fdk_anim_image *a = fdk__anim_new(src->w, src->h);
    if (!a)
        return NULL;
    a->loop = src->loop;
    for (int i = 0; i < src->n; i++) {
        const struct fdk_anim_frame *f = &src->frames[i];
        size_t n = (size_t)f->w * f->h;
        uint32_t *pixels = fdk__mem_alloc(n, sizeof *pixels);
        if (!pixels) {
            fdk_anim_image_free(a);
            return NULL;
        }
        memcpy(pixels, f->pixels, n * sizeof *pixels);
        if (!fdk__anim_add_frame(a, f->x, f->y, f->w, f->h, f->disposal, f->compose,
                                 f->alpha, f->delay_ms, pixels)) {
            fdk_anim_image_free(a);
            return NULL;
        }
    }
    return a;
}

void fdk_anim_image_free(fdk_anim_image *a)
{
    if (!a)
        return;
    for (int i = 0; i < a->n; i++)
        free(a->frames[i].pixels);
    free(a->frames);
    free(a->canvas);
    free(a->saved);
    free(a);
}

int fdk_anim_image_width(const fdk_anim_image *a)
{
    return a ? a->w : 0;
}

int fdk_anim_image_height(const fdk_anim_image *a)
{
    return a ? a->h : 0;
}

int fdk_anim_image_frame_count(const fdk_anim_image *a)
{
    return a ? a->n : 0;
}

int fdk_anim_image_loop_count(const fdk_anim_image *a)
{
    return a ? a->loop : 0;
}

int fdk_anim_image_frame_delay_ms(const fdk_anim_image *a, int frame)
{
    if (!a || frame < 0 || frame >= a->n)
        return 0;
    return a->frames[frame].delay_ms;
}
