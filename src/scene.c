/*
 * fdk_scene — a retained scene graph (see the header for the contract).
 *
 * A scene owns a tree of nodes. Every node keeps its own state (a
 * transform to its parent's coordinates, an opacity, a blend mode, a
 * clip, visibility and a layer flag) and, unless it is a group, one
 * piece of content: a rectangle, a circle, a path or an image, copied
 * into the node.
 *
 * Bounds: a node's bounds are the box its content and its children
 * cover, in the node's own coordinates; a child's bounds are mapped by
 * the child's transform. They are computed on demand and forgotten
 * (with those of every ancestor) whenever a node changes.
 *
 * Changes and damage: changing a node puts it on the scene's changed
 * list. The frame that comes next compares where the node was at the
 * previous frame with where it is now (both in the root's coordinates,
 * mapped to the window) and redraws those two boxes; a window shows
 * the scene through fdk_window_present, which feeds them to the canvas
 * damage list (CPU path) or to the GL renderer (GPU path). The first
 * frame, and anything after fdk_scene_invalidate_all, is whole.
 *
 * Drawing: fdk_scene_draw renders the graph through the immediate-mode
 * canvas — the reference rendering, and the fallback for every window
 * without a GL context. src/scene_gl.c renders it through GL.
 */
#include "fdk_internal.h"
#include "scene.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ lifetime */

static uint64_t node_serials; /* the last serial handed to a node */

static void node_init(fdk_scene *sc, fdk_node *n, fdk_node_kind kind)
{
    memset(n, 0, sizeof *n);
    n->serial = ++node_serials;
    n->scene = sc;
    n->kind = kind;
    n->transform = fdk_matrix_identity();
    n->opacity = 1;
    n->blend = -1;
    n->visible = true;
}

fdk_scene *fdk_scene_create(void)
{
    fdk_scene *sc = calloc(1, sizeof *sc);
    if (!sc) {
        fdk__set_error("scene: out of memory");
        return NULL;
    }
    sc->root = calloc(1, sizeof *sc->root);
    if (!sc->root) {
        free(sc);
        fdk__set_error("scene: out of memory");
        return NULL;
    }
    node_init(sc, sc->root, FDK_NODE_GROUP);
    sc->background = 0xffffffff;
    sc->all_changed = true;
    return sc;
}

/* a node about to go leaves the scene's list of changed nodes */
static void unmark(fdk_scene *sc, fdk_node *n)
{
    if (!n->changed)
        return;
    for (fdk_node **p = &sc->changed; *p; p = &(*p)->changed_next) {
        if (*p == n) {
            *p = n->changed_next;
            break;
        }
    }
    n->changed = false;
    n->changed_next = NULL;
}

static void node_free(fdk_node *n)
{
    for (fdk_node *c = n->first, *next; c; c = next) {
        next = c->next;
        node_free(c);
    }
    unmark(n->scene, n);
    /* its GPU caches go with it: no window keeps a texture of a node
     * that no longer exists */
    for (fdk_window *w = n->scene->windows; w; w = w->scene_next)
        fdk__scene_gl_forget_node(w, n->serial);
    if (n->path)
        fdk_path_destroy(n->path);
    fdk_image_free(&n->image);
    free(n);
}

void fdk_scene_destroy(fdk_scene *sc)
{
    if (!sc)
        return;
    while (sc->windows)
        fdk_window_set_scene(sc->windows, NULL);
    node_free(sc->root);
    free(sc);
}

fdk_node *fdk_scene_root(fdk_scene *sc)
{
    return sc ? sc->root : NULL;
}

fdk_node *fdk_node_create(fdk_scene *sc, fdk_node_kind kind)
{
    if (!sc || kind < FDK_NODE_GROUP || kind > FDK_NODE_IMAGE) {
        fdk__set_error("scene: no scene or unknown node kind");
        return NULL;
    }
    fdk_node *n = calloc(1, sizeof *n);
    if (!n) {
        fdk__set_error("scene: out of memory");
        return NULL;
    }
    node_init(sc, n, kind);
    if (!fdk_node_add(sc->root, n)) {
        free(n);
        return NULL;
    }
    return n;
}

fdk_node *fdk_node_create_child(fdk_node *parent, fdk_node_kind kind)
{
    if (!parent || kind < FDK_NODE_GROUP || kind > FDK_NODE_IMAGE) {
        fdk__set_error("scene: no parent or unknown node kind");
        return NULL;
    }
    fdk_node *n = calloc(1, sizeof *n);
    if (!n) {
        fdk__set_error("scene: out of memory");
        return NULL;
    }
    node_init(parent->scene, n, kind);
    if (!fdk_node_add(parent, n)) {
        free(n);
        return NULL;
    }
    return n;
}

void fdk_node_destroy(fdk_node *n)
{
    if (!n || !n->scene || n == n->scene->root)
        return;
    fdk_node_remove(n);
    node_free(n);
}

/* ------------------------------------------------------------ the tree */

static bool is_descendant(const fdk_node *node, const fdk_node *maybe)
{
    for (const fdk_node *p = maybe; p; p = p->parent)
        if (p == node)
            return true;
    return false;
}

/* the deepest tree there is: the drawing walks the tree recursively,
 * on the CPU and through GL */
#define FDK_SCENE_MAX_DEPTH 256

/* the node and its ancestors (the root counts) */
static int node_depth(const fdk_node *n)
{
    int d = 0;
    for (; n; n = n->parent)
        d++;
    return d;
}

/* the node and its deepest descendant */
static int subtree_height(const fdk_node *n)
{
    int h = 0;
    for (const fdk_node *c = n->first; c; c = c->next) {
        int ch = subtree_height(c);
        if (ch > h)
            h = ch;
    }
    return h + 1;
}

bool fdk_node_add(fdk_node *parent, fdk_node *child)
{
    if (!parent || !child) {
        fdk__set_error("scene: a parent and a child are required");
        return false;
    }
    if (parent->scene != child->scene || !child->scene) {
        fdk__set_error("scene: the nodes belong to different scenes");
        return false;
    }
    if (child == child->scene->root || is_descendant(child, parent)) {
        fdk__set_error("scene: a node cannot be under its own descendant");
        return false;
    }
    if (node_depth(parent) + subtree_height(child) > FDK_SCENE_MAX_DEPTH) {
        fdk__set_error("scene: a tree may be nested at most %d levels deep", FDK_SCENE_MAX_DEPTH);
        return false;
    }
    if (child->parent == parent) {
        if (parent->last == child)
            return true; /* already the last child */
        fdk_node_remove(child);
    } else {
        fdk_node_remove(child);
    }
    child->parent = parent;
    child->prev = parent->last;
    child->next = NULL;
    if (parent->last)
        parent->last->next = child;
    else
        parent->first = child;
    parent->last = child;
    fdk__node_changed(child);
    return true;
}

void fdk_node_remove(fdk_node *n)
{
    if (!n || !n->parent)
        return;
    if (n->prev)
        n->prev->next = n->next;
    else
        n->parent->first = n->next;
    if (n->next)
        n->next->prev = n->prev;
    else
        n->parent->last = n->prev;
    fdk_node *parent = n->parent;
    n->parent = n->prev = n->next = NULL;
    fdk__node_changed(parent);
}

fdk_node *fdk_node_parent(const fdk_node *n)
{
    return n ? n->parent : NULL;
}

fdk_node *fdk_node_first_child(const fdk_node *n)
{
    return n ? n->first : NULL;
}

fdk_node *fdk_node_next(const fdk_node *n)
{
    return n ? n->next : NULL;
}

fdk_node *fdk_node_previous(const fdk_node *n)
{
    return n ? n->prev : NULL;
}

int fdk_node_child_count(const fdk_node *n)
{
    int count = 0;
    for (const fdk_node *c = n ? n->first : NULL; c; c = c->next)
        count++;
    return count;
}

fdk_node_kind fdk_node_kind_of(const fdk_node *n)
{
    return n ? n->kind : FDK_NODE_GROUP;
}

fdk_scene *fdk_node_scene(const fdk_node *n)
{
    return n ? n->scene : NULL;
}

/* ------------------------------------------------------------- state */

/* a node changed: its caches and those of its ancestors are void, and
 * the next frame must look at it */
void fdk__node_changed(fdk_node *n)
{
    for (fdk_node *p = n; p; p = p->parent)
        p->bounds_valid = false;
    if (!n->changed) {
        n->changed = true;
        n->changed_next = n->scene->changed;
        n->scene->changed = n;
    }
    n->version++;
}

static bool finite6(double a, double b, double c, double d, double e, double f)
{
    return isfinite(a) && isfinite(b) && isfinite(c) && isfinite(d) && isfinite(e) && isfinite(f);
}

bool fdk_node_set_transform(fdk_node *n, fdk_matrix m)
{
    if (!n)
        return false;
    if (!finite6(m.a, m.b, m.c, m.d, m.e, m.f)) {
        fdk__set_error("scene: the transform is not finite");
        return false;
    }
    n->transform = m;
    fdk__node_changed(n);
    return true;
}

fdk_matrix fdk_node_get_transform(const fdk_node *n)
{
    return n ? n->transform : fdk_matrix_identity();
}

bool fdk_node_set_opacity(fdk_node *n, double opacity)
{
    if (!n)
        return false;
    if (!isfinite(opacity)) {
        fdk__set_error("scene: the opacity is not finite");
        return false;
    }
    n->opacity = opacity < 0 ? 0 : opacity > 1 ? 1 : opacity;
    fdk__node_changed(n);
    return true;
}

double fdk_node_get_opacity(const fdk_node *n)
{
    return n ? n->opacity : 1;
}

bool fdk_node_set_blend(fdk_node *n, fdk_blend_mode mode)
{
    if (!n)
        return false;
    if ((int)mode != -1 && !fdk_blend_mode_is_valid(mode)) {
        fdk__set_error("scene: unknown blend mode %d", (int)mode);
        return false;
    }
    n->blend = (int)mode;
    fdk__node_changed(n);
    return true;
}

fdk_blend_mode fdk_node_get_blend(const fdk_node *n)
{
    return n && n->blend >= 0 ? (fdk_blend_mode)n->blend : FDK_BLEND_SOURCE_OVER;
}

bool fdk_node_set_clip(fdk_node *n, double x, double y, double w, double h)
{
    if (!n)
        return false;
    if (!finite6(x, y, w, h, 0, 0)) {
        fdk__set_error("scene: the clip is not finite");
        return false;
    }
    if (w <= 0 || h <= 0) {
        n->clip = false;
    } else {
        n->clip = true;
        n->clip_x = x;
        n->clip_y = y;
        n->clip_w = w;
        n->clip_h = h;
    }
    fdk__node_changed(n);
    return true;
}

bool fdk_node_get_clip(const fdk_node *n, double *x, double *y, double *w, double *h)
{
    if (!n || !n->clip)
        return false;
    if (x)
        *x = n->clip_x;
    if (y)
        *y = n->clip_y;
    if (w)
        *w = n->clip_w;
    if (h)
        *h = n->clip_h;
    return true;
}

bool fdk_node_set_visible(fdk_node *n, bool visible)
{
    if (!n)
        return false;
    n->visible = visible;
    fdk__node_changed(n);
    return true;
}

bool fdk_node_is_visible(const fdk_node *n)
{
    return n && n->visible;
}

bool fdk_node_set_layer(fdk_node *n, bool layer)
{
    if (!n)
        return false;
    n->layer = layer;
    fdk__node_changed(n);
    return true;
}

bool fdk_node_is_layer(const fdk_node *n)
{
    return n && n->layer;
}

/* ----------------------------------------------------------- content */

bool fdk_node_set_rect(fdk_node *n, double x, double y, double w, double h,
                       double radius, fdk_color fill)
{
    if (!n || n->kind != FDK_NODE_RECT) {
        fdk__set_error("scene: not a rectangle node");
        return false;
    }
    if (!finite6(x, y, w, h, radius, 0)) {
        fdk__set_error("scene: the rectangle is not finite");
        return false;
    }
    n->x = x;
    n->y = y;
    n->w = w < 0 ? 0 : w;
    n->h = h < 0 ? 0 : h;
    n->radius = radius < 0 ? 0 : radius;
    n->fill = fill;
    fdk__node_changed(n);
    n->content_version++;
    n->content_version++;
    return true;
}

bool fdk_node_set_circle(fdk_node *n, double cx, double cy, double radius,
                         fdk_color fill)
{
    if (!n || n->kind != FDK_NODE_CIRCLE) {
        fdk__set_error("scene: not a circle node");
        return false;
    }
    if (!finite6(cx, cy, radius, 0, 0, 0)) {
        fdk__set_error("scene: the circle is not finite");
        return false;
    }
    n->x = cx;
    n->y = cy;
    n->radius = radius < 0 ? 0 : radius;
    n->fill = fill;
    fdk__node_changed(n);
    return true;
}

bool fdk_node_set_path(fdk_node *n, const fdk_path *path, fdk_color fill,
                       fdk_color stroke, double stroke_width)
{
    if (!n || n->kind != FDK_NODE_PATH) {
        fdk__set_error("scene: not a path node");
        return false;
    }
    if (!isfinite(stroke_width)) {
        fdk__set_error("scene: the stroke width is not finite");
        return false;
    }
    if (!path) {
        fdk_path_destroy(n->path);
        n->path = NULL;
    } else {
        fdk_path *copy = fdk_path_create();
        if (!copy || !fdk__path_copy(copy, path)) {
            fdk_path_destroy(copy);
            return false;
        }
        fdk_path_destroy(n->path);
        n->path = copy;
    }
    n->fill = fill;
    n->stroke = stroke;
    n->stroke_width = stroke_width < 0 ? 0 : stroke_width;
    fdk__node_changed(n);
    n->content_version++;
    return true;
}

bool fdk_node_set_image(fdk_node *n, const fdk_image *image, double x, double y,
                        double w, double h)
{
    if (!n || n->kind != FDK_NODE_IMAGE) {
        fdk__set_error("scene: not an image node");
        return false;
    }
    if (!finite6(x, y, w, h, 0, 0)) {
        fdk__set_error("scene: the image rectangle is not finite");
        return false;
    }
    if (!image || !image->pixels || image->w <= 0 || image->h <= 0) {
        fdk_image_free(&n->image);
    } else {
        if (n->image.w != image->w || n->image.h != image->h ||
            memcmp(n->image.pixels, image->pixels,
                   (size_t)image->w * (size_t)image->h * sizeof *image->pixels) != 0) {
            size_t bytes = (size_t)image->w * (size_t)image->h * sizeof *image->pixels;
            uint32_t *pixels = malloc(bytes);
            if (!pixels) {
                fdk__set_error("scene: out of memory for the image");
                return false;
            }
            memcpy(pixels, image->pixels, bytes);
            free(n->image.pixels);
            n->image.pixels = pixels;
            n->image.w = image->w;
            n->image.h = image->h;
        }
    }
    n->x = x;
    n->y = y;
    n->w = w < 0 ? 0 : w;
    n->h = h < 0 ? 0 : h;
    fdk__node_changed(n);
    n->content_version++;
    return true;
}

/* ------------------------------------------------------------ bounds */

static void box_add(box *b, double x, double y)
{
    if (x < b->x0)
        b->x0 = x;
    if (y < b->y0)
        b->y0 = y;
    if (x > b->x1)
        b->x1 = x;
    if (y > b->y1)
        b->y1 = y;
}

static void box_map(box *b, const fdk_matrix *m, double x, double y, double x1,
                    double y1)
{
    double pts[8] = { x, y, x1, y, x, y1, x1, y1 };
    for (int i = 0; i < 4; i++) {
        double px = pts[2 * i], py = pts[2 * i + 1];
        fdk__matrix_map(m, &px, &py);
        if (isfinite(px) && isfinite(py))
            box_add(b, px, py);
    }
}

static const box EMPTY = { INFINITY, INFINITY, -INFINITY, -INFINITY };

/* the content's box in the node's own coordinates */
static box content_box(const fdk_node *n)
{
    box b = EMPTY;
    switch (n->kind) {
    case FDK_NODE_RECT:
        if (n->w > 0 && n->h > 0 && fdk_color_a(n->fill))
            box_add(&b, n->x, n->y), box_add(&b, n->x + n->w, n->y + n->h);
        break;
    case FDK_NODE_CIRCLE:
        if (n->radius > 0 && fdk_color_a(n->fill))
            box_add(&b, n->x - n->radius, n->y - n->radius),
                box_add(&b, n->x + n->radius, n->y + n->radius);
        break;
    case FDK_NODE_PATH:
        if (n->path && fdk_path_command_count(n->path) > 0 &&
            (fdk_color_a(n->fill) || (fdk_color_a(n->stroke) && n->stroke_width > 0))) {
            double x, y, w, h;
            fdk_path_bounds(n->path, &x, &y, &w, &h);
            double grow = fdk_color_a(n->stroke) && n->stroke_width > 0 ? n->stroke_width / 2 : 0;
            box_add(&b, x - grow, y - grow);
            box_add(&b, x + w + grow, y + h + grow);
        }
        break;
    case FDK_NODE_IMAGE:
        if (n->image.pixels && n->w > 0 && n->h > 0)
            box_add(&b, n->x, n->y), box_add(&b, n->x + n->w, n->y + n->h);
        break;
    case FDK_NODE_GROUP:
        break;
    }
    return b;
}

static const box *node_bounds(fdk_node *n)
{
    if (!n->bounds_valid) {
        box b = content_box(n);
        for (fdk_node *c = n->first; c; c = c->next) {
            const box *cb = node_bounds(c);
            if (cb->x0 > cb->x1)
                continue;
            box_map(&b, &c->transform, cb->x0, cb->y0, cb->x1, cb->y1);
        }
        n->bounds = b;
        n->bounds_valid = true;
    }
    return &n->bounds;
}

/* the subtree's box in the root's coordinates: the node's own box under
 * every transform up to the root */
static box root_box(fdk_node *n)
{
    const box *b = node_bounds(n);
    if (b->x0 > b->x1)
        return *b;
    /* the chain of transforms, applied from the node up */
    const fdk_node *chain[256];
    int depth = 0;
    for (const fdk_node *p = n; p && p->parent && depth < 256; p = p->parent)
        chain[depth++] = p;
    box out = *b;
    for (int i = 0; i < depth; i++) {
        box mapped = EMPTY;
        box_map(&mapped, &chain[i]->transform, out.x0, out.y0, out.x1, out.y1);
        out = mapped;
    }
    return out;
}

bool fdk_node_bounds(const fdk_node *n, double *x, double *y, double *w, double *h)
{
    if (!n)
        return false;
    box b = root_box((fdk_node *)n);
    if (b.x0 > b.x1)
        return false;
    if (x)
        *x = b.x0;
    if (y)
        *y = b.y0;
    if (w)
        *w = b.x1 - b.x0;
    if (h)
        *h = b.y1 - b.y0;
    return true;
}

/* ------------------------------------------------------------- damage */

/* the root's box mapped to a window of the given size */
static bool root_to_window(fdk_scene *sc, box b, int width, int height, fdk_rect *out)
{
    if (b.x0 > b.x1 || width <= 0 || height <= 0)
        return false;
    box m = EMPTY;
    box_map(&m, &sc->root->transform, b.x0, b.y0, b.x1, b.y1);
    if (m.x0 > m.x1)
        return false;
    /* the box, rounded outward and grown by a pixel for the anti-aliased
     * fringe (a pixel centre up to half a pixel outside the box still
     * gets some coverage), clipped to the window */
    double x0 = floor(m.x0) - 1, y0 = floor(m.y0) - 1, x1 = ceil(m.x1) + 1, y1 = ceil(m.y1) + 1;
    if (x1 <= 0 || y1 <= 0 || x0 >= width || y0 >= height)
        return false;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > width)
        x1 = width;
    if (y1 > height)
        y1 = height;
    if (x1 <= x0 || y1 <= y0)
        return false;
    *out = (fdk_rect){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
    return true;
}

uint64_t fdk__node_content_version(const fdk_node *n)
{
    return n ? n->content_version : 0;
}

bool fdk__node_device_box(const fdk_scene *sc, const fdk_node *n, int width, int height,
                          fdk_rect *out)
{
    return root_to_window((fdk_scene *)sc, root_box((fdk_node *)n), width, height, out);
}

fdk_color fdk__scene_background(const fdk_scene *sc)
{
    return sc ? sc->background : 0;
}

int fdk_scene_damage(fdk_scene *sc, int width, int height, fdk_rect *rects, int n)
{
    if (!sc || !rects || n <= 0)
        return -1;
    if (sc->all_changed)
        return -1;
    int count = 0;
    bool overflow = false;
    for (fdk_node *c = sc->changed; c && !overflow; c = c->changed_next) {
        box now = root_box(c);
        fdk_rect r;
        if (c->placed && root_to_window(sc, c->last_box, width, height, &r)) {
            if (count < n)
                rects[count++] = r;
            else
                overflow = true;
        }
        if (root_to_window(sc, now, width, height, &r)) {
            if (count < n)
                rects[count++] = r;
            else
                overflow = true;
        }
    }
    return overflow ? -1 : count;
}

void fdk_node_invalidate(fdk_node *n)
{
    if (n && n->scene && n != n->scene->root)
        fdk__node_changed(n);
}

void fdk_scene_invalidate_all(fdk_scene *sc)
{
    if (!sc)
        return;
    sc->all_changed = true;
}

/* the frame used the changes: where every changed node is now is where
 * it was */
void fdk__scene_frame_done(fdk_scene *sc)
{
    for (fdk_node *c = sc->changed; c; c = c->changed_next) {
        c->last_box = root_box(c);
        c->placed = true;
        c->changed = false;
    }
    sc->changed = NULL;
    sc->all_changed = false;
}

/* ---------------------------------------------------------- CPU drawing */

/* a clip or a layer bounds the subtree with a mask, exact under any
 * transform */
static bool push_clip(fdk_canvas *cv, const fdk_node *n)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return false;
    bool ok = fdk_path_move_to(p, n->clip_x, n->clip_y) &&
              fdk_path_line_to(p, n->clip_x + n->clip_w, n->clip_y) &&
              fdk_path_line_to(p, n->clip_x + n->clip_w, n->clip_y + n->clip_h) &&
              fdk_path_line_to(p, n->clip_x, n->clip_y + n->clip_h) &&
              fdk_path_close(p) && fdk_canvas_push_mask(cv, p, FDK_FILL_NONZERO);
    fdk_path_destroy(p);
    return ok;
}

static bool draw_content(fdk_canvas *cv, const fdk_node *n)
{
    switch (n->kind) {
    case FDK_NODE_RECT:
        if (n->w > 0 && n->h > 0 && fdk_color_a(n->fill))
            fdk_canvas_fill_round_rect(cv, n->x, n->y, n->w, n->h, n->radius, n->fill);
        break;
    case FDK_NODE_CIRCLE:
        if (n->radius > 0 && fdk_color_a(n->fill))
            fdk_canvas_fill_disc(cv, n->x, n->y, n->radius, n->fill);
        break;
    case FDK_NODE_PATH:
        if (n->path && fdk_path_command_count(n->path) > 0) {
            if (fdk_color_a(n->fill))
                fdk_canvas_fill_path(cv, n->path, FDK_FILL_NONZERO, n->fill);
            if (fdk_color_a(n->stroke) && n->stroke_width > 0) {
                fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
                style.width = n->stroke_width;
                fdk_canvas_stroke_path(cv, n->path, &style, n->stroke);
            }
        }
        break;
    case FDK_NODE_IMAGE:
        if (n->image.pixels && n->w > 0 && n->h > 0)
            fdk_canvas_draw_image_at(cv, &n->image, n->x, n->y, n->w, n->h);
        break;
    case FDK_NODE_GROUP:
        break;
    }
    return true;
}

/* whether the node's subtree shows within a rectangle of the canvas
 * (the place being redrawn), with the scene's origin at (ox, oy) */
static bool shows_in(fdk_canvas *cv, fdk_node *n, int ox, int oy, const fdk_rect *area)
{
    fdk_rect box;
    if (!fdk__node_device_box(n->scene, n, fdk_canvas_width(cv), fdk_canvas_height(cv), &box))
        return false;
    box.x += ox;
    box.y += oy;
    return box.x < area->x + area->w && box.y < area->y + area->h && box.x + box.w > area->x &&
           box.y + box.h > area->y;
}

/* `area` is the place being redrawn, in canvas pixels, or NULL: inside
 * a layer's buffer the canvas's own clip is the buffer's, so the nodes
 * of a layer are not culled again (the layer was, as a unit) */
static bool draw_node(fdk_canvas *cv, fdk_node *n, double opacity, int blend, int ox, int oy,
                      const fdk_rect *area)
{
    if (!n->visible)
        return true;
    if (area && !shows_in(cv, n, ox, oy, area))
        return true;
    /* the transform is restored explicitly: a canvas save per node
     * would bound the tree by the canvas's 64 nested saves */
    fdk_matrix ctm = fdk_canvas_get_matrix(cv);
    if (!fdk_canvas_transform(cv, n->transform))
        return false;
    double op = opacity * n->opacity;
    int mode = n->blend >= 0 ? n->blend : blend;
    /* a layer, or a node with a blend mode of its own, composes as a unit */
    bool layered = n->layer || (n->blend >= 0 && n->blend != FDK_BLEND_SOURCE_OVER);
    bool pushed_clip = false, pushed_layer = false;
    bool ok = true;
    if (layered) {
        /* the subtree composes as a unit: an offscreen buffer the size
         * of its box (or of the clip), in the node's own coordinates
         * (the canvas transform already holds the node's), then drawn
         * with the node's own opacity and blend. Inside, the node's
         * state is the default: it applies at the pop. The GL renderer
         * composites such a node the same way */
        const box *b = node_bounds(n);
        double x0 = b->x0, y0 = b->y0, x1 = b->x1, y1 = b->y1;
        if (n->clip) {
            x0 = fmax(x0, n->clip_x);
            y0 = fmax(y0, n->clip_y);
            x1 = fmin(x1, n->clip_x + n->clip_w);
            y1 = fmin(y1, n->clip_y + n->clip_h);
        }
        if (x1 > x0 && y1 > y0)
            pushed_layer = fdk_canvas_push_layer(cv, x0, y0, x1 - x0, y1 - y0);
        ok = pushed_layer;
        if (ok && n->clip)
            pushed_clip = push_clip(cv, n);
        /* inside, the node's state is the default: it applies at the pop */
        op = 1;
        mode = FDK_BLEND_SOURCE_OVER;
    } else if (n->clip) {
        pushed_clip = push_clip(cv, n);
        ok = pushed_clip;
    }
    if (ok) {
        fdk_canvas_set_opacity(cv, op);
        fdk_canvas_set_blend(cv, (fdk_blend_mode)mode);
        ok = draw_content(cv, n);
        for (fdk_node *c = n->first; c && ok; c = c->next)
            ok = draw_node(cv, c, op, mode, ox, oy, pushed_layer ? NULL : area);
    }
    if (pushed_clip) {
        /* the mask only clips: it composites plainly */
        fdk_canvas_set_opacity(cv, 1);
        fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
        ok = fdk_canvas_pop_mask(cv) && ok;
    }
    if (pushed_layer) {
        fdk_canvas_set_opacity(cv, opacity * n->opacity);
        fdk_canvas_set_blend(cv, (fdk_blend_mode)(n->blend >= 0 ? n->blend : blend));
        ok = fdk_canvas_pop_layer(cv) && ok;
    }
    fdk_canvas_set_matrix(cv, ctm);
    return ok;
}

/* the deepest nesting of layers (and of nodes composited like one):
 * the canvas holds 16 nested buffers, so more is refused before
 * anything is drawn, by the CPU and by GL alike */
#define FDK_SCENE_MAX_LAYERS 16

static int layer_depth(const fdk_node *n, int depth)
{
    int deepest = depth;
    for (const fdk_node *c = n->first; c; c = c->next) {
        int d = layer_depth(c, depth + (c->layer || (c->blend >= 0 && c->blend != FDK_BLEND_SOURCE_OVER)));
        if (d > deepest)
            deepest = d;
    }
    return deepest;
}

bool fdk__scene_layers_too_deep(fdk_scene *sc)
{
    if (layer_depth(sc->root, 0) > FDK_SCENE_MAX_LAYERS) {
        fdk__set_error("scene: layers are nested more than %d deep", FDK_SCENE_MAX_LAYERS);
        return true;
    }
    return false;
}

/* draw everything, limited to the canvas clip, with the root's origin
 * at (ox, oy) of the canvas (a window's content area) */
static bool draw_all(fdk_scene *sc, fdk_canvas *cv, int ox, int oy)
{
    fdk_canvas_reset_matrix(cv);
    if (ox || oy)
        fdk_canvas_translate(cv, ox, oy);
    fdk_canvas_set_opacity(cv, 1);
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    /* the background under the clip in force */
    int cx, cy, cw, ch;
    fdk_canvas_get_clip(cv, &cx, &cy, &cw, &ch);
    fdk_rect area = { cx, cy, cw, ch };
    fdk_canvas_fill_rect(cv, cx, cy, cw, ch, sc->background);
    bool ok = true;
    for (fdk_node *c = sc->root->first; c && ok; c = c->next)
        ok = draw_node(cv, c, 1, FDK_BLEND_SOURCE_OVER, ox, oy, &area);
    return ok;
}

bool fdk_scene_draw(fdk_scene *sc, fdk_canvas *cv)
{
    if (!sc || !cv || !cv->pixels) {
        fdk__set_error("scene: no scene or no canvas");
        return false;
    }
    /* everything: the canvas may be any canvas, not the one of the
     * previous frame (a window's own canvas is drawn by its present,
     * limited to the damage) */
    if (fdk__scene_layers_too_deep(sc))
        return false;
    bool ok = draw_all(sc, cv, 0, 0);
    fdk_canvas_reset_matrix(cv);
    if (ok)
        fdk__scene_frame_done(sc);
    else
        fdk__set_error("scene: the canvas refused a node's state");
    return ok;
}

/* -------------------------------------------------------- the window */

bool fdk_window_set_scene(fdk_window *win, fdk_scene *sc)
{
    if (!win)
        return false;
    if (win->scene == sc)
        return true;
    if (win->scene) {
        /* unlink */
        fdk_window **p = &win->scene->windows;
        while (*p && *p != win)
            p = &(*p)->scene_next;
        if (*p)
            *p = win->scene_next;
        win->scene_next = NULL;
        fdk__scene_gl_free(win);
        win->scene = NULL;
        win->scene_path = -1;
    }
    if (sc) {
        win->scene_next = sc->windows;
        sc->windows = win;
        win->scene = sc;
        win->scene_path = -1;
        fdk_scene_invalidate_all(sc);
        fdk_canvas_invalidate(&win->canvas, 0, 0, 0, 0);
    }
    return true;
}

fdk_scene *fdk_window_get_scene(const fdk_window *win)
{
    return win ? win->scene : NULL;
}

/* the rectangles of a frame drawn into the canvas (the CPU path, and
 * the fallback of a GL window): everything when the frame is whole */
bool fdk__scene_cpu_draw(fdk_window *win, fdk_scene *sc, const fdk_rect *rects, int n)
{
    fdk_canvas *cv = &win->canvas;
    int sx, sy, sw, sh;
    fdk_canvas_get_clip(cv, &sx, &sy, &sw, &sh);
    /* the scene's origin is the content area's; nothing is drawn over
     * the window's own chrome */
    fdk_rect content;
    fdk__deco_content_rect(win, &content.x, &content.y, &content.w, &content.h);
    /* the canvas holds the picture only after CPU frames: after GPU
     * frames (or before the first) everything is drawn again */
    bool whole = sc->all_changed || n <= 0 || win->scene_path != FDK_SCENE_CPU;
    if (content.w > 0 && content.h > 0) {
        if (whole) {
            fdk_canvas_set_clip(cv, content.x, content.y, content.w, content.h);
            draw_all(sc, cv, content.x, content.y);
        } else {
            for (int i = 0; i < n; i++) {
                fdk_rect r = rects[i];
                int x0 = fmax(r.x, content.x), y0 = fmax(r.y, content.y);
                int x1 = fmin(r.x + r.w, content.x + content.w),
                    y1 = fmin(r.y + r.h, content.y + content.h);
                if (x1 <= x0 || y1 <= y0)
                    continue;
                fdk_canvas_set_clip(cv, x0, y0, x1 - x0, y1 - y0);
                draw_all(sc, cv, content.x, content.y);
            }
        }
    }
    fdk_canvas_set_clip(cv, sx, sy, sw, sh);
    fdk_canvas_reset_matrix(cv);
    if (fdk__scene_layers_too_deep(sc)) {
        /* nothing was drawn: the whole scene stays to be drawn */
        fdk_scene_invalidate_all(sc);
        return true;
    }
    fdk__scene_frame_done(sc);
    win->scene_path = FDK_SCENE_CPU;
    fdk__scene_frame_path(sc, FDK_SCENE_CPU);
    return whole;
}

/* the window presents: the scene's changes become canvas damage; a
 * window without a GL context has them drawn into its canvas here, a
 * window with one is drawn by the backend's present (through GL, or
 * into the canvas when the frame needs the CPU) */
void fdk__scene_present(fdk_window *win, fdk_scene *sc)
{
    fdk_canvas *cv = &win->canvas;
    /* a window drawn by the CPU whose canvas does not hold the scene's
     * picture yet (the first frame with it, or frames drawn through GL
     * before): everything is drawn again and presented. A window with a
     * context decides per frame, in its backend's present */
    if (!win->gpu && win->scene_path != FDK_SCENE_CPU) {
        fdk_canvas_invalidate(cv, 0, 0, 0, 0);
        if (!win->gpu)
            fdk__scene_cpu_draw(win, sc, NULL, 0);
        return;
    }
    fdk_rect rects[64];
    int cx, cy, cw, ch;
    fdk__deco_content_rect(win, &cx, &cy, &cw, &ch);
    int n = fdk_scene_damage(sc, cw, ch, rects, 64);
    if (n < 0) {
        fdk_canvas_invalidate(cv, cx, cy, cw, ch);
    } else {
        /* the scene's pixels are the content area's */
        for (int i = 0; i < n; i++)
            fdk_canvas_invalidate(cv, rects[i].x + cx, rects[i].y + cy, rects[i].w, rects[i].h);
    }
    /* n == 0: only an expose asked for this present, and the canvas
     * still holds the picture */
    if (!win->gpu && n != 0)
        fdk__scene_cpu_draw(win, sc, rects, n);
}

bool fdk_scene_draw_window(fdk_scene *sc, fdk_window *win)
{
    if (!sc || !win) {
        fdk__set_error("scene: no scene or no window");
        return false;
    }
    if (win->scene != sc && !fdk_window_set_scene(win, sc))
        return false;
    fdk_window_present(win);
    return true;
}

bool fdk_scene_readback(const fdk_scene *sc, fdk_window *win, fdk_image *out)
{
    if (!sc || !win || !out || win->scene != sc || win->canvas.w <= 0) {
        fdk__set_error("scene: no scene, no window, or the window shows another scene");
        return false;
    }
    if (win->scene_path == FDK_SCENE_GPU && win->scene_gl)
        return fdk__scene_gl_readback(win, out);
    fdk_canvas *cv = &win->canvas;
    size_t n = (size_t)cv->w * (size_t)cv->h;
    uint32_t *pixels = malloc(n * sizeof *pixels);
    if (!pixels) {
        fdk__set_error("scene: out of memory");
        return false;
    }
    for (int y = 0; y < cv->h; y++)
        memcpy(pixels + (size_t)y * cv->w, cv->pixels + (size_t)y * (cv->stride / 4),
               (size_t)cv->w * sizeof *pixels);
    out->w = cv->w;
    out->h = cv->h;
    out->pixels = pixels;
    return true;
}

fdk_scene_path fdk_scene_last_path(const fdk_scene *sc)
{
    return sc ? sc->last_path : FDK_SCENE_CPU;
}

void fdk_scene_capabilities(const fdk_scene *sc, fdk_window *win, fdk_scene_caps *caps)
{
    if (!caps)
        return;
    memset(caps, 0, sizeof *caps);
    if (!sc || !win || !win->gl_ctx)
        return;
    fdk__scene_gl_capabilities(win, caps);
}

bool fdk_scene_set_background(fdk_scene *sc, fdk_color color)
{
    if (!sc)
        return false;
    sc->background = color | 0xff000000u; /* opaque: it is the bottom */
    fdk_scene_invalidate_all(sc);
    return true;
}

fdk_color fdk_scene_get_background(const fdk_scene *sc)
{
    return sc ? sc->background : 0;
}

void fdk__scene_frame_path(fdk_scene *sc, fdk_scene_path path)
{
    if (path == FDK_SCENE_CPU)
        sc->frames_cpu++;
    if (sc)
        sc->last_path = path;
}
