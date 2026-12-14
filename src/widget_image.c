/*
 * widget_image.c — the FDK_W_IMAGE widget: an fdk_image on screen.
 * The image is copied into the widget (the caller's fdk_image can be
 * freed immediately); painting uses fdk_canvas_draw_image for the
 * natural size and the bilinear scaled draw when the widget is
 * stretched (image_viewer zooms through it).
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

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
    if (w->content_h > 0 || w->value > 0.5) { /* scaled flag via value */
        fdk_canvas_draw_image_scaled(cv, img, w->x, w->y, w->w, w->h);
    } else if (img->w == w->w && img->h == w->h) {
        fdk_canvas_draw_image(cv, img, w->x, w->y);
    } else {
        fdk_canvas_draw_image_scaled(cv, img, w->x, w->y, w->w, w->h);
    }
}

void fdk__image_destroy(fdk_widget *w);
void fdk__image_destroy(fdk_widget *w)
{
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
    w->value = scaled ? 1.0 : 0.0; /* reuse the scrollbar field */
    fdk__w_mark_dirty(w);
}

const fdk_image *fdk_widget_image(const fdk_widget *w)
{
    return (const fdk_image *)img_of(w);
}
