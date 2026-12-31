/*
 * widget_image.c — the FDK_W_IMAGE widget: an fdk_image on screen, or
 * an animated picture playing. The image is copied into the widget (the
 * caller's fdk_image can be freed immediately); painting uses
 * fdk_canvas_draw_image for the natural size and the bilinear scaled
 * draw when the widget is stretched (image_viewer zooms through it).
 *
 * An animated picture keeps its own copy and a timer: each frame is
 * rendered into the widget's image buffer and shown for its duration;
 * when the loop count is used up the last frame stays. Reduced motion
 * shows the first frame only.
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct fdk_anim_playback {
    fdk_anim_image *a;  /* the widget's copy of the picture */
    int frame;          /* the frame on screen */
    int plays;          /* complete plays so far */
    fdk_timer timer;
} fdk_anim_playback;

/* the widget's image storage: w->pages holds the fdk_image copy */
static fdk_image *img_of(const fdk_widget *w)
{
    if (!w || w->type != FDK_W_IMAGE)
        return NULL;
    return (fdk_image *)w->pages;
}

const fdk_image *fdk_widget_get_image(const fdk_widget *w)
{
    return img_of(w);
}

void fdk__image_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                        int *mh);
void fdk__image_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                        int *mh)
{
    (void)t;
    fdk_image *img = img_of(w);
    *mw = img ? img->w : 0;
    *mh = img ? img->h : 0;
}

static bool fit_rect(const fdk_image *img, const fdk_widget *w, double *x, double *y,
                     double *dw, double *dh);

void fdk__image_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                      fdk_font *f);
void fdk__image_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                      fdk_font *f)
{
    (void)t;
    (void)f;
    fdk_image *img = img_of(w);
    if (!img || !img->pixels)
        return;
    double dx, dy, dw, dh;
    bool clip = fit_rect(img, w, &dx, &dy, &dw, &dh);
    bool pushed = false;
    if (clip) {
        fdk_round_box box = { .x = w->x, .y = w->y, .w = w->w, .h = w->h,
                              .radius = { 0, 0, 0, 0 } };
        pushed = fdk_canvas_push_clip(cv, box);
        if (!pushed)
            return; /* the overflow must not leak: nothing is drawn */
    }
    if (dw == img->w && dh == img->h && dx == (int)dx && dy == (int)dy)
        fdk_canvas_draw_image(cv, img, (int)dx, (int)dy);
    else
        fdk_canvas_draw_image_at(cv, img, dx, dy, dw, dh);
    if (pushed)
        fdk_canvas_pop_clip(cv);
}

/* the picture's place in the widget's rect under its fit; true when
 * the draw must be clipped to the rect (COVER and a larger CENTER) */
static bool fit_rect(const fdk_image *img, const fdk_widget *w, double *x,
                     double *y, double *dw, double *dh)
{
    fdk_image_fit fit = w->img_fit < 0 ? FDK_IMAGE_FIT_FILL
                                       : (fdk_image_fit)w->img_fit;
    *x = w->x;
    *y = w->y;
    *dw = w->w;
    *dh = w->h;
    if (fit == FDK_IMAGE_FIT_FILL || img->w <= 0 || img->h <= 0 || w->w <= 0
        || w->h <= 0)
        return false;
    if (fit == FDK_IMAGE_FIT_SCALE_DOWN && img->w <= w->w && img->h <= w->h)
        fit = FDK_IMAGE_FIT_CENTER;
    if (fit == FDK_IMAGE_FIT_CENTER) {
        *dw = img->w;
        *dh = img->h;
    } else {
        double sx = (double)w->w / img->w, sy = (double)w->h / img->h;
        double s = fit == FDK_IMAGE_FIT_COVER ? (sx > sy ? sx : sy)
                                              : (sx < sy ? sx : sy);
        *dw = img->w * s;
        *dh = img->h * s;
    }
    *x = w->x + (w->w - *dw) / 2;
    *y = w->y + (w->h - *dh) / 2;
    return fit == FDK_IMAGE_FIT_COVER || fit == FDK_IMAGE_FIT_CENTER;
}

void fdk__image_destroy(fdk_widget *w);
void fdk__image_destroy(fdk_widget *w)
{
    fdk_anim_playback *pb = w->anim;
    if (pb) {
        fdk_timer_cancel(pb->timer);
        fdk_anim_image_free(pb->a);
        free(pb);
        w->anim = NULL;
    }
    fdk_image *img = img_of(w);
    if (img) {
        fdk_image_free(img);
        free(img);
        w->pages = NULL;
    }
}

int fdk_widget_set_image(fdk_widget *w, const fdk_image *img)
{
    if (!w || w->type != FDK_W_IMAGE) {
        fdk__set_error("image widget: not an image widget");
        return -1;
    }
    fdk__image_destroy(w);
    if (!img)
        return 0; /* clearing */
    fdk_image *copy = malloc(sizeof *copy);
    if (!copy) {
        fdk__set_error("image widget: out of memory");
        return -1;
    }
    copy->w = img->w;
    copy->h = img->h;
    copy->pixels = NULL;
    if (img->w > 0 && img->h > 0 && img->pixels) {
        copy->pixels = malloc((size_t)img->w * img->h * 4);
        if (!copy->pixels) {
            fdk__set_error("image widget: out of memory");
            free(copy);
            return -1;
        }
        memcpy(copy->pixels, img->pixels,
               (size_t)img->w * img->h * 4);
    }
    w->pages = (fdk_widget **)copy;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

void fdk_widget_set_image_scaled(fdk_widget *w, bool scaled)
{
    if (!w || w->type != FDK_W_IMAGE)
        return;
    w->img_fit = scaled ? FDK_IMAGE_FIT_FILL : FDK_IMAGE_FIT_CENTER;
    fdk__w_mark_dirty(w);
}

int fdk_widget_image_set_fit(fdk_widget *w, fdk_image_fit fit)
{
    if (!w || w->type != FDK_W_IMAGE) {
        fdk__set_error("image widget: not an image widget");
        return -1;
    }
    if (fit < FDK_IMAGE_FIT_FILL || fit > FDK_IMAGE_FIT_CENTER) {
        fdk__set_error("image widget: unknown fit mode");
        return -1;
    }
    w->img_fit = (int)fit;
    fdk__w_mark_dirty(w);
    return 0;
}

fdk_image_fit fdk_widget_image_fit(const fdk_widget *w)
{
    if (!w || w->type != FDK_W_IMAGE)
        return FDK_IMAGE_FIT_FILL;
    return w->img_fit < 0 ? FDK_IMAGE_FIT_FILL : (fdk_image_fit)w->img_fit;
}

const fdk_image *fdk_widget_image(const fdk_widget *w)
{
    return (const fdk_image *)img_of(w);
}

/* ---------------------------------------------------- animated pictures */

static void playback_stop(fdk_widget *w)
{
    fdk_anim_playback *pb = w->anim;
    if (!pb)
        return;
    fdk_timer_cancel(pb->timer);
    fdk_anim_image_free(pb->a);
    free(pb);
    w->anim = NULL;
}

void playback_tick(void *user);

/* show the playback's frame in the widget's image buffer */
static void playback_show(fdk_widget *w, fdk_anim_playback *pb, int frame)
{
    const fdk_image *src = fdk_anim_image_render(pb->a, frame);
    fdk_image *img = img_of(w);
    if (src && img && img->pixels)
        memcpy(img->pixels, src->pixels, (size_t)src->w * src->h * sizeof *src->pixels);
    pb->frame = frame;
    fdk__w_mark_dirty(w);
}

static void playback_schedule(fdk_widget *w, fdk_anim_playback *pb)
{
    pb->timer = fdk_timer_after(fdk_anim_image_frame_delay_ms(pb->a, pb->frame),
                                playback_tick, w);
}

void playback_tick(void *user)
{
    fdk_widget *w = user;
    fdk_anim_playback *pb = w ? w->anim : NULL;
    if (!pb)
        return;
    int next = pb->frame + 1;
    int n = fdk_anim_image_frame_count(pb->a);
    if (next >= n) {
        /* a complete play: stop on the last frame when the count is used up */
        pb->plays++;
        int loop = fdk_anim_image_loop_count(pb->a);
        if (loop && pb->plays >= loop) {
            playback_show(w, pb, n - 1);
            return;
        }
        next = 0;
    }
    playback_show(w, pb, next);
    playback_schedule(w, pb);
}

int fdk_widget_set_anim_image(fdk_widget *w, const fdk_anim_image *a)
{
    if (!w || w->type != FDK_W_IMAGE) {
        fdk__set_error("image widget: not an image widget");
        return -1;
    }
    playback_stop(w);
    fdk__image_destroy(w);
    if (!a)
        return 0; /* clearing: stops the playback */
    if (fdk_anim_image_frame_count(a) == 0) {
        fdk__set_error("image widget: the picture has no frames");
        return -1;
    }
    fdk_anim_playback *pb = calloc(1, sizeof *pb);
    fdk_image *img = malloc(sizeof *img);
    if (!pb || !img) {
        free(pb);
        free(img);
        fdk__set_error("image widget: out of memory");
        return -1;
    }
    img->w = fdk_anim_image_width(a);
    img->h = fdk_anim_image_height(a);
    img->pixels = malloc((size_t)img->w * img->h * 4);
    pb->a = fdk__anim_copy(a);
    if (!img->pixels || !pb->a) {
        fdk__set_error("image widget: out of memory");
        free(img->pixels);
        free(img);
        fdk_anim_image_free(pb->a);
        free(pb);
        return -1;
    }
    pb->timer = FDK_TIMER_NONE;
    w->pages = (fdk_widget **)img;
    w->anim = pb;
    playback_show(w, pb, 0);
    fdk__w_layout_root(w->win);
    fdk_design design;
    fdk_design_current(&design);
    if (!design.reduce_motion && fdk_anim_image_frame_count(a) > 1)
        playback_schedule(w, pb);
    return 0;
}
