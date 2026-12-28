/*
 * FDK — animated pictures: the frames a multi-image format decodes to
 * (GIF today), their placement, timing and disposal, and the canvas
 * they composite onto.
 *
 * A frame holds the straight ARGB pixels of its rectangle; pixels with
 * no alpha leave the canvas untouched when the frame is drawn. Drawing
 * order is the frame order. After a frame's display time its disposal
 * method decides what happens to its rectangle before the next frame:
 * nothing (leave it), restore to background (clear it) or restore to
 * previous (put back what the rectangle held before the frame was
 * drawn). Rendering frames in order does the work of one frame; any
 * other frame is reached by replaying from the first.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

struct fdk_anim_frame {
    int x, y, w, h;     /* the rectangle inside the logical screen */
    int disposal;       /* 0 none, 1 leave, 2 clear, 3 restore previous */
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
                         int disposal, int delay_ms, uint32_t *pixels)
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

static void draw(fdk_anim_image *a, const struct fdk_anim_frame *f)
{
    int x0, y0, x1, y1;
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
        for (int x = x0; x < x1; x++, src++, dst++)
            if (*src >> 24)
                *dst = *src;
    }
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
    for (int i = a->rendered + 1; i <= frame; i++) {
        draw(a, &a->frames[i]);
        if (i < frame)
            dispose(a, &a->frames[i]);
    }
    a->rendered = frame;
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
        if (!fdk__anim_add_frame(a, f->x, f->y, f->w, f->h, f->disposal,
                                 f->delay_ms, pixels)) {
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
