/*
 * scene.h — the scene graph's private structures (src/scene.c draws
 * them through the canvas, src/scene_gl.c through GL). Not public.
 */
#ifndef FDK_SCENE_H
#define FDK_SCENE_H

#include "fdk_internal.h"

typedef struct {
    double x0, y0, x1, y1;
} box;

struct fdk_node {
    fdk_scene *scene;
    fdk_node *parent, *first, *last, *prev, *next;
    fdk_node_kind kind;
    /* content (in the node's own coordinates) */
    fdk_color fill, stroke;
    double stroke_width, radius, x, y, w, h;
    fdk_path *path;
    fdk_image image;
    /* state */
    fdk_matrix transform;
    double opacity;
    int blend; /* an fdk_blend_mode, or -1 to inherit the parent's */
    bool clip;
    double clip_x, clip_y, clip_w, clip_h;
    bool visible, layer;
    /* derived */
    uint64_t serial;          /* unique per node while the library lives: a
                              * GPU cache keyed on it cannot mistake a new
                              * node for a destroyed one at its address */
    uint64_t version;         /* counts every change: caches keyed on it */
    uint64_t content_version; /* counts content changes only (a texture
                               * cache keyed on it survives a move) */
    bool bounds_valid;
    box bounds;
    box last_box;       /* the root-space bounds at the previous frame */
    bool placed;       /* last is known */
    bool changed;      /* on the scene's changed list */
    fdk_node *changed_next;
};

struct fdk_scene {
    fdk_node *root;
    fdk_color background; /* what an empty place of the frame shows */
    fdk_node *changed;
    bool all_changed;
    fdk_window *windows; /* attached, through win->scene_next */
    fdk_scene_path last_path;
    uint64_t frames_cpu; /* frames drawn by the canvas since the last fdk_scene_stats */
};

#endif
