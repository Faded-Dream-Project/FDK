/*
 * widget_data.c — C: the tree view, the table and the calendar. The
 * three data widgets share one file (they share the row/column
 * model helpers); the implementation lands with their probe.
 */
#include "widget_internal.h"

void fdk__data_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh);
void fdk__data_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh)
{
    (void)w; (void)t;
    *mw = 120;
    *mh = 80; /* refined with the implementations below */
}

void fdk__data_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                     fdk_font *f);
void fdk__data_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                     fdk_font *f)
{
    (void)cv; (void)f;
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
    fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
}

bool fdk__data_dispatch(fdk_widget *w, const fdk_event *ev, fdk_font *f);
bool fdk__data_dispatch(fdk_widget *w, const fdk_event *ev, fdk_font *f)
{
    (void)w; (void)ev; (void)f;
    return false;
}
