/*
 * widget_layoutmgr.c — Phase 1's public custom layout managers: an
 * opaque handle wrapping a copy of the caller's vtable, installed on a
 * container with fdk_widget_set_layout_manager. The built-in
 * stack/box/grid layouts stay the default; a manager takes over the
 * container's measure and assign.
 *
 * The ABI rules are in docs/abi.md §5: the vtable is append-only, all
 * hooks optional, hooks run on the main thread during a layout pass,
 * and hooks must not mutate the tree (an in_layout_hook guard turns a
 * violation into an honest -1 instead of memory corruption).
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

struct fdk_layout_manager {
    fdk_layout_vtable vt;
    void *user;
};

fdk_layout_manager *fdk_layout_custom_new(const fdk_layout_vtable *vt,
                                           void *user)
{
    if (!vt || !vt->assign) {
        /* assign is the point of a layout: without it the container's
         * children would keep whatever rectangle they had */
        fdk__set_error("layout: a custom layout needs an assign hook");
        return NULL;
    }
    fdk_layout_manager *m = calloc(1, sizeof *m);
    if (!m) {
        fdk__set_error("layout: out of memory");
        return NULL;
    }
    m->vt = *vt;
    m->user = user;
    return m;
}

void fdk_layout_manager_unref(fdk_layout_manager *m)
{
    free(m);
}

/* ------------------------------------------------------------- hooks ---
 * The container-owning measure/assign dispatch. Called from
 * container_measure / layout_assign in widget.c when the flag is set.
 */

void fdk__lm_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    fdk_layout_manager *m = w->layout_manager;
    *mw = 0;
    *mh = 0;
    if (m && m->vt.measure) {
        w->in_layout_hook = true;
        m->vt.measure(w, t, mw, mh, m->user);
        w->in_layout_hook = false;
    }
    /* padding stays the built-in convention: the manager sizes the
     * content, the container adds its own frame */
    *mw += w->pad * 2;
    *mh += w->pad * 2;
    if (*mw < 0)
        *mw = 0;
    if (*mh < 0)
        *mh = 0;
}

void fdk__lm_assign(fdk_widget *w)
{
    fdk_layout_manager *m = w->layout_manager;
    if (!m)
        return;
    /* the manager places the content; the container's padding frames
     * it (the same inner rectangle the built-in layouts fill) */
    w->in_layout_hook = true;
    m->vt.assign(w, w->x + w->pad, w->y + w->pad,
                 w->w - w->pad * 2, w->h - w->pad * 2, m->user);
    w->in_layout_hook = false;
}

/* ------------------------------------------------- public child calls ---
 * Only valid while a hook runs — the guard is what makes the rect the
 * hook computes meaningful (no tree mutation mid-pass) and what stops
 * an app from assigning widgets outside any layout pass.
 */

int fdk_layout_child(fdk_widget *child, int x, int y, int width, int height)
{
    if (!child) {
        fdk__set_error("layout: no child");
        return -1;
    }
    /* find the owner: the widget whose hook is running */
    fdk_widget *owner = child;
    while (owner && !owner->in_layout_hook)
        owner = owner->parent;
    if (!owner) {
        fdk__set_error("layout: fdk_layout_child outside an assign hook");
        return -1;
    }
    if (width < 0)
        width = 0;
    if (height < 0)
        height = 0;
    fdk__w_layout_child(child, x, y, width, height);
    return 0;
}

void fdk_layout_measure_child(fdk_widget *child, int *width, int *height)
{
    if (!child || !width || !height)
        return;
    fdk_widget *owner = child;
    while (owner && !owner->in_layout_hook)
        owner = owner->parent;
    if (!owner) {
        fdk__set_error("layout: fdk_layout_measure_child outside a hook");
        *width = 0;
        *height = 0;
        return;
    }
    int mw = 0, mh = 0;
    const fdk_theme *t = fdk__w_layout_theme(child);
    fdk__w_widget_measure(child, t, &mw, &mh);
    double s = 1.0;
    {
        widget_win *ws = fdk__w_wstate(child->win);
        if (ws)
            s = ws->scale;
    }
    if (child->fixed_w > 0)
        mw = fdk__w_fix_px(child->fixed_w, s);
    if (child->fixed_h > 0)
        mh = fdk__w_fix_px(child->fixed_h, s);
    *width = mw;
    *height = mh;
}

fdk_layout_manager *fdk_layout_builtin_new(void)
{
    /* the built-in stack/box/grid algorithms as a manager: the
     * direction (V/H/GRID) comes from the container's layout
     * settings, exactly like the default path. Installing it
     * switches the container to the manager dispatch (inner-rect
     * semantics, the library adds the padding frame) with IDENTICAL
     * results — the default path calls the same hooks. */
    return fdk_layout_custom_new(&fdk__builtin_layout_vt, NULL);
}

/* --------------------------------------------------------- installer --- */

int fdk_widget_set_layout_manager(fdk_widget *container,
                                  fdk_layout_manager *m)
{
    if (!container || container->type != FDK_W_CONTAINER) {
        fdk__set_error("layout: not a container");
        return -1;
    }
    /* the previous manager was owned by the container (installed =
     * ownership transferred); replacing or detaching releases it —
     * the documented "unref only what you have NOT installed" */
    if (container->layout_manager) {
        fdk_layout_manager_unref(container->layout_manager);
        container->layout_manager = NULL;
    }
    container->layout_manager = m;
    if (container->win) {
        fdk__w_mark_dirty(container);
        fdk__w_layout_root(container->win);
    }
    return 0;
}
