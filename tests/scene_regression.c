/*
 * scene_regression — the retained scene graph: the tree and its
 * ownership, bounds, change tracking and damage, and the reference
 * drawing through the immediate-mode canvas (background, every node
 * kind, transforms, opacity, blend, clips, layers, visibility). The GL
 * drawing of the same scenes is compared with this drawing by
 * tests/clients/scene_gpu_probe.c, which needs a display.
 */
#include <fdk/fdk.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (!(cond)) {                                                \
            fails++;                                                  \
            printf("scene_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                      \
            printf("\n");                                             \
        }                                                             \
    } while (0)

#define WHITE 0xffffffffu
#define BLACK 0xff000000u
#define RED 0xffff0000u
#define GREEN 0xff00ff00u
#define BLUE 0xff0000ffu

static fdk_color px(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels((fdk_canvas *)cv)[y * fdk_canvas_stride(cv) + x];
}

static bool near(fdk_color c, fdk_color want, unsigned tol)
{
    for (int shift = 0; shift <= 24; shift += 8) {
        int d = (int)((c >> shift) & 255) - (int)((want >> shift) & 255);
        if (d < 0)
            d = -d;
        if ((unsigned)d > tol)
            return false;
    }
    return true;
}

static void test_tree(void)
{
    fdk_scene *sc = fdk_scene_create();
    CHECK(sc != NULL, "create");
    fdk_scene *other = fdk_scene_create();
    fdk_node *root = fdk_scene_root(sc);
    CHECK(root && fdk_node_kind_of(root) == FDK_NODE_GROUP && !fdk_node_parent(root), "root");
    CHECK(fdk_node_child_count(root) == 0, "empty root");

    /* nodes are created in the root and under a parent */
    fdk_node *a = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node *b = fdk_node_create_child(a, FDK_NODE_RECT);
    fdk_node *c = fdk_node_create_child(a, FDK_NODE_CIRCLE);
    CHECK(a && b && c, "nodes");
    CHECK(fdk_node_parent(a) == root && fdk_node_parent(b) == a && fdk_node_parent(c) == a,
          "parents");
    CHECK(fdk_node_child_count(root) == 1 && fdk_node_child_count(a) == 2, "counts");
    CHECK(fdk_node_first_child(root) == a && fdk_node_first_child(a) == b &&
          fdk_node_next(b) == c && fdk_node_previous(c) == b && fdk_node_next(c) == NULL,
          "order");
    CHECK(fdk_node_scene(b) == sc && fdk_node_kind_of(b) == FDK_NODE_RECT, "scene and kind");
    CHECK(fdk_node_create(NULL, FDK_NODE_RECT) == NULL, "no scene");
    CHECK(fdk_node_create(sc, (fdk_node_kind)99) == NULL, "unknown kind");
    CHECK(fdk_node_create_child(NULL, FDK_NODE_RECT) == NULL, "no parent");

    /* a node cannot go under itself or a descendant, nor into another
     * scene; a move keeps the node */
    CHECK(!fdk_node_add(b, a), "under a descendant");
    CHECK(!fdk_node_add(b, b), "under itself");
    CHECK(!fdk_node_add(fdk_scene_root(other), b), "another scene");
    fdk_node *d = fdk_node_create_child(c, FDK_NODE_IMAGE);
    CHECK(fdk_node_add(b, d), "move");
    CHECK(fdk_node_parent(d) == b && fdk_node_child_count(c) == 0 && fdk_node_child_count(b) == 1,
          "moved");
    CHECK(fdk_node_add(b, d) && fdk_node_parent(d) == b, "re-add to the same parent");
    fdk_node_remove(d);
    CHECK(fdk_node_parent(d) == NULL && fdk_node_child_count(b) == 0, "removed");
    CHECK(fdk_node_add(root, d) && fdk_node_parent(d) == root, "added back");
    fdk_node_remove(d);
    fdk_node_remove(NULL);
    fdk_node_destroy(d); /* an unattached node is destroyed by its owner */

    /* destroying a node takes its subtree; the root is destroyed with
     * the scene */
    fdk_node *e = fdk_node_create_child(c, FDK_NODE_GROUP);
    fdk_node *f = fdk_node_create_child(e, FDK_NODE_PATH);
    (void)f;
    fdk_node_destroy(c);
    CHECK(fdk_node_child_count(a) == 1 && fdk_node_first_child(a) == b, "destroyed with subtree");
    fdk_node_destroy(NULL);
    fdk_node_destroy(root); /* nothing */
    CHECK(fdk_scene_root(sc) == root, "root survives");
    fdk_scene_destroy(other);
    fdk_scene_destroy(sc);
    fdk_scene_destroy(NULL);
}

static void test_state(void)
{
    fdk_scene *sc = fdk_scene_create();
    fdk_node *n = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_matrix id = fdk_matrix_identity();
    CHECK(fdk_matrix_is_identity(fdk_node_get_transform(n)), "identity at first");
    CHECK(fdk_node_get_opacity(n) == 1, "opacity 1 at first");
    CHECK(fdk_node_get_blend(n) == FDK_BLEND_SOURCE_OVER, "source-over at first");
    CHECK(fdk_node_is_visible(n) && !fdk_node_is_layer(n), "visible, not a layer");
    double x, y, w, h;
    CHECK(!fdk_node_get_clip(n, &x, &y, &w, &h), "no clip at first");

    CHECK(fdk_node_set_transform(n, fdk_matrix_translation(3, 4)), "set transform");
    CHECK(fdk_node_get_transform(n).e == 3 && fdk_node_get_transform(n).f == 4, "transform kept");
    fdk_matrix bad = id;
    bad.a = NAN;
    CHECK(!fdk_node_set_transform(n, bad) && fdk_node_get_transform(n).e == 3, "NaN refused");
    CHECK(fdk_node_set_opacity(n, 0.25) && fdk_node_get_opacity(n) == 0.25, "opacity");
    CHECK(fdk_node_set_opacity(n, 7) && fdk_node_get_opacity(n) == 1, "opacity clamped");
    CHECK(fdk_node_set_opacity(n, -1) && fdk_node_get_opacity(n) == 0, "opacity clamped low");
    CHECK(!fdk_node_set_opacity(n, NAN), "NaN opacity refused");
    CHECK(fdk_node_set_blend(n, FDK_BLEND_MULTIPLY) && fdk_node_get_blend(n) == FDK_BLEND_MULTIPLY,
          "blend");
    CHECK(!fdk_node_set_blend(n, (fdk_blend_mode)77) && fdk_node_get_blend(n) == FDK_BLEND_MULTIPLY,
          "unknown blend refused");
    CHECK(fdk_node_set_blend(n, (fdk_blend_mode)-1) && fdk_node_get_blend(n) == FDK_BLEND_SOURCE_OVER,
          "inherit again");
    CHECK(fdk_node_set_clip(n, 1, 2, 30, 40) && fdk_node_get_clip(n, &x, &y, &w, &h) &&
          x == 1 && y == 2 && w == 30 && h == 40, "clip");
    CHECK(fdk_node_set_clip(n, 0, 0, 0, 5) && !fdk_node_get_clip(n, &x, &y, &w, &h), "clip off");
    CHECK(!fdk_node_set_clip(n, NAN, 0, 1, 1), "NaN clip refused");
    CHECK(fdk_node_set_visible(n, false) && !fdk_node_is_visible(n), "invisible");
    CHECK(fdk_node_set_layer(n, true) && fdk_node_is_layer(n), "layer");
    CHECK(!fdk_node_set_visible(NULL, true) && !fdk_node_set_layer(NULL, true) &&
          !fdk_node_set_transform(NULL, id) && !fdk_node_set_opacity(NULL, 1) &&
          !fdk_node_set_blend(NULL, FDK_BLEND_PLUS) && !fdk_node_set_clip(NULL, 0, 0, 1, 1),
          "NULL nodes");

    /* content setters check the kind and the values */
    fdk_node *r = fdk_node_create(sc, FDK_NODE_RECT);
    CHECK(!fdk_node_set_circle(r, 0, 0, 1, RED), "a rect is not a circle");
    CHECK(fdk_node_set_rect(r, 2, 3, 10, 20, 2, RED), "rect");
    CHECK(!fdk_node_set_rect(r, NAN, 3, 10, 20, 2, RED), "NaN rect refused");
    CHECK(!fdk_node_set_rect(n, 0, 0, 1, 1, 0, RED), "a group is not a rect");
    CHECK(fdk_node_bounds(r, &x, &y, &w, &h) && x == 2 && y == 3 && w == 10 && h == 20, "rect bounds");
    fdk_node_set_rect(r, 2, 3, -1, 20, 2, RED);
    CHECK(!fdk_node_bounds(r, &x, &y, &w, &h), "an empty rect has no bounds");
    fdk_node_set_rect(r, 2, 3, 10, 20, 2, 0);
    CHECK(!fdk_node_bounds(r, &x, &y, &w, &h), "a transparent rect has no bounds");
    fdk_node_set_rect(r, 2, 3, 10, 20, 2, RED);

    /* a path is copied: the node keeps what it was given */
    fdk_node *p = fdk_node_create(sc, FDK_NODE_PATH);
    fdk_path *path = fdk_path_create();
    fdk_path_move_to(path, 0, 0);
    fdk_path_line_to(path, 8, 0);
    fdk_path_line_to(path, 8, 8);
    fdk_path_close(path);
    CHECK(fdk_node_set_path(p, path, BLUE, 0, 0), "path");
    fdk_path_reset(path);
    fdk_path_move_to(path, 0, 0);
    fdk_path_line_to(path, 100, 100);
    fdk_path_line_to(path, 100, 100);
    fdk_path_close(path);
    CHECK(fdk_node_bounds(p, &x, &y, &w, &h) && w == 8 && h == 8, "the copy stays at 8x8");
    fdk_path_destroy(path);
    CHECK(fdk_node_set_path(p, NULL, BLUE, 0, 0) && !fdk_node_bounds(p, &x, &y, &w, &h), "cleared");
    CHECK(!fdk_node_set_path(r, NULL, BLUE, 0, 0), "a rect is not a path");
    CHECK(!fdk_node_set_path(p, NULL, BLUE, 0, NAN), "NaN stroke refused");

    /* an image is copied too */
    fdk_node *im = fdk_node_create(sc, FDK_NODE_IMAGE);
    uint32_t pixels[4] = { RED, RED, RED, RED };
    fdk_image img = { 2, 2, pixels };
    CHECK(fdk_node_set_image(im, &img, 5, 5, 4, 4), "image");
    pixels[0] = BLUE;
    CHECK(fdk_node_bounds(im, &x, &y, &w, &h) && x == 5 && y == 5 && w == 4 && h == 4, "image bounds");
    CHECK(fdk_node_set_image(im, NULL, 0, 0, 0, 0) && !fdk_node_bounds(im, &x, &y, &w, &h),
          "image cleared");
    CHECK(!fdk_node_set_image(r, &img, 0, 0, 1, 1), "a rect is not an image");
    fdk_node *k = fdk_node_create(sc, FDK_NODE_CIRCLE);
    CHECK(fdk_node_set_circle(k, 10, 10, 5, GREEN) && !fdk_node_set_rect(k, 0, 0, 1, 1, 0, GREEN),
          "circle");
    CHECK(fdk_node_bounds(k, &x, &y, &w, &h) && x == 5 && y == 5 && w == 10 && h == 10,
          "circle bounds");

    /* bounds follow the tree: a child's box through its transform, a
     * parent's box around its children */
    fdk_node_set_transform(r, fdk_matrix_translation(100, 50));
    /* (the group itself sits at (3, 4)) */
    bool okb = fdk_node_add(n, r) && fdk_node_bounds(n, &x, &y, &w, &h);
    CHECK(okb && x == 105 && y == 57 && w == 10 && h == 20,
          "a group's bounds hold its children: %f %f %f %f", x, y, w, h);
    fdk_node_set_transform(r, fdk_matrix_scaling(2, 2));
    okb = fdk_node_bounds(r, &x, &y, &w, &h);
    CHECK(okb && x == 7 && y == 10 && w == 20 && h == 40, "scaled bounds: %f %f %f %f", x, y, w, h);
    CHECK(!fdk_node_bounds(NULL, &x, &y, &w, &h), "NULL bounds");
    fdk_scene_destroy(sc);
}

/* a picture with every kind of node: a red rectangle, a green circle
 * over it, a blue triangle and a half-transparent white image */
static fdk_scene *picture(void)
{
    fdk_scene *sc = fdk_scene_create();
    fdk_node *r = fdk_node_create(sc, FDK_NODE_RECT);
    fdk_node_set_rect(r, 10, 10, 30, 20, 0, RED);
    fdk_node *c = fdk_node_create(sc, FDK_NODE_CIRCLE);
    fdk_node_set_circle(c, 20, 20, 8, GREEN);
    fdk_node *p = fdk_node_create(sc, FDK_NODE_PATH);
    fdk_path *path = fdk_path_create();
    fdk_path_move_to(path, 40, 40);
    fdk_path_line_to(path, 60, 40);
    fdk_path_line_to(path, 40, 60);
    fdk_path_close(path);
    fdk_node_set_path(p, path, BLUE, 0, 0);
    fdk_path_destroy(path);
    fdk_node *im = fdk_node_create(sc, FDK_NODE_IMAGE);
    uint32_t pixels[4] = { 0x80ff0000u, 0x80ff0000u, 0x80ff0000u, 0x80ff0000u };
    fdk_image img = { 2, 2, pixels };
    fdk_node_set_image(im, &img, 60, 10, 20, 20);
    return sc;
}

static void test_draw(void)
{
    fdk_scene *sc = picture();
    fdk_canvas *cv = fdk_canvas_create(80, 60);
    CHECK(cv && fdk_scene_draw(sc, cv), "draw");
    CHECK(px(cv, 0, 0) == WHITE && px(cv, 79, 59) == WHITE, "the background");
    CHECK(px(cv, 12, 12) == RED, "rect: %08x", px(cv, 12, 12));
    CHECK(px(cv, 20, 20) == GREEN, "circle over rect: %08x", px(cv, 20, 20));
    CHECK(px(cv, 45, 45) == BLUE, "triangle: %08x", px(cv, 45, 45));
    CHECK(near(px(cv, 70, 20), 0xffff8080u, 2), "half-transparent image: %08x", px(cv, 70, 20));
    /* anti-aliased edges: between the two colours */
    fdk_color edge = px(cv, 20, 12); /* the circle's top rim */
    CHECK(fdk_color_g(edge) > 0 && fdk_color_g(edge) < 255, "edge coverage: %08x", edge);
    fdk_canvas_destroy(cv);

    /* transforms: a translation moves, a rotation turns, a scale
     * enlarges; a group's transform moves its children with it */
    fdk_node *group = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node *box = fdk_node_create_child(group, FDK_NODE_RECT);
    fdk_node_set_rect(box, 0, 0, 10, 10, 0, BLACK);
    fdk_node_set_transform(group, fdk_matrix_translation(5, 5));
    cv = fdk_canvas_create(40, 40);
    CHECK(fdk_scene_draw(sc, cv) && px(cv, 8, 8) == BLACK && px(cv, 2, 2) == WHITE, "translated");
    fdk_node_set_transform(group, fdk_matrix_multiply(fdk_matrix_translation(20, 5),
                                                      fdk_matrix_rotation(M_PI / 4)));
    CHECK(fdk_scene_draw(sc, cv), "rotated draw");
    /* the box's corner (10, 10) local lands at the rotation centre of
     * (20, 5): (20, 5) + R(45) (10, 10) */
    double cx = 20 + (10 * cos(M_PI / 4) - 10 * sin(M_PI / 4)), cy = 5 + (10 * sin(M_PI / 4) + 10 * cos(M_PI / 4));
    CHECK(fdk_color_a(px(cv, (int)lround(cx - 1), (int)lround(cy - 1))) == 255, "rotated box");
    fdk_node_set_transform(group, fdk_matrix_scaling(2, 2));
    /* the picture's own nodes start at y = 10: (15, 3) is the box's,
     * (24, 4) is outside it */
    bool okd = fdk_scene_draw(sc, cv);
    CHECK(okd && px(cv, 15, 3) == BLACK && px(cv, 24, 4) == WHITE, "scaled: %08x %08x",
          px(cv, 15, 3), px(cv, 24, 4));
    fdk_node_set_visible(group, false);
    okd = fdk_scene_draw(sc, cv);
    CHECK(okd && px(cv, 15, 3) == WHITE, "invisible: %08x", px(cv, 15, 3));
    fdk_node_set_visible(group, true);
    fdk_node_destroy(group);
    CHECK(fdk_scene_draw(sc, cv), "after destroy");
    fdk_canvas_destroy(cv);
    fdk_scene_destroy(sc);

    /* opacity: per drawing without a layer, as a unit with one */
    sc = fdk_scene_create();
    fdk_node *a = fdk_node_create(sc, FDK_NODE_RECT);
    fdk_node_set_rect(a, 0, 0, 20, 20, 0, RED);
    fdk_node *b = fdk_node_create(sc, FDK_NODE_RECT);
    fdk_node_set_rect(b, 10, 0, 20, 20, 0, BLUE);
    fdk_node *g = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_opacity(g, 0.5);
    fdk_node_add(g, a);
    fdk_node_add(g, b);
    cv = fdk_canvas_create(40, 20);
    CHECK(fdk_scene_draw(sc, cv), "opacity draw");
    /* per drawing: red half over white, blue half over white, and
     * where they meet blue half over (red half over white) */
    CHECK(near(px(cv, 5, 10), 0xffff8080u, 2) && near(px(cv, 25, 10), 0xff8080ffu, 2),
          "half over white: %08x %08x", px(cv, 5, 10), px(cv, 25, 10));
    CHECK(near(px(cv, 15, 10), 0xff8040c0u, 2), "two half drawings: %08x", px(cv, 15, 10));
    /* as a layer: the two rectangles compose first (blue over red),
     * then the result goes half over white: the overlap is blue */
    fdk_node_set_layer(g, true);
    CHECK(fdk_scene_draw(sc, cv), "layer draw");
    CHECK(near(px(cv, 5, 10), 0xffff8080u, 2) && near(px(cv, 25, 10), 0xff8080ffu, 2),
          "layer halves: %08x %08x", px(cv, 5, 10), px(cv, 25, 10));
    CHECK(near(px(cv, 15, 10), 0xff8080ffu, 2), "layer over: %08x", px(cv, 15, 10));
    /* a clip keeps a drawing to its rectangle */
    fdk_node_set_layer(g, false);
    fdk_node_set_opacity(g, 1);
    fdk_node_set_clip(g, 5, 5, 10, 10);
    CHECK(fdk_scene_draw(sc, cv) && px(cv, 5, 5) == RED && px(cv, 14, 14) == BLUE &&
          px(cv, 16, 5) == WHITE && px(cv, 5, 16) == WHITE, "clip");
    /* plus adds */
    fdk_node_set_clip(g, 0, 0, 0, 0);
    fdk_node_set_blend(b, FDK_BLEND_PLUS);
    CHECK(fdk_scene_draw(sc, cv), "plus draw");
    CHECK(near(px(cv, 15, 10), 0xffff00ffu, 2), "red plus blue: %08x", px(cv, 15, 10));
    /* a background of the scene's own */
    CHECK(fdk_scene_set_background(sc, BLACK) && fdk_scene_get_background(sc) == BLACK,
          "background");
    CHECK(fdk_scene_draw(sc, cv) && px(cv, 39, 19) == BLACK, "black background");
    fdk_canvas_destroy(cv);
    fdk_scene_destroy(sc);
    CHECK(!fdk_scene_draw(NULL, cv) && !fdk_scene_set_background(NULL, 0), "NULL scene");
}

static void test_damage(void)
{
    fdk_scene *sc = picture();
    fdk_canvas *cv = fdk_canvas_create(80, 60);
    fdk_rect rects[16];
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) < 0, "everything before the first frame");
    CHECK(fdk_scene_draw(sc, cv), "first frame");
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) == 0, "nothing changed");
    /* moving one node marks where it was and where it is */
    fdk_node *r = fdk_node_first_child(fdk_scene_root(sc));
    fdk_node_set_transform(r, fdk_matrix_translation(40, 30));
    int n = fdk_scene_damage(sc, 80, 60, rects, 16);
    CHECK(n == 2, "two places after a move: %d", n);
    if (n == 2) {
        bool old_place = false, new_place = false;
        for (int i = 0; i < 2; i++) {
            if (rects[i].x <= 10 && rects[i].y <= 10 && rects[i].x + rects[i].w >= 40 &&
                rects[i].y + rects[i].h >= 30)
                old_place = true;
            if (rects[i].x <= 50 && rects[i].y <= 40 && rects[i].x + rects[i].w >= 70 &&
                rects[i].y + rects[i].h >= 50)
                new_place = true;
        }
        CHECK(old_place && new_place, "the old and the new place");
    }
    /* the list stays until a frame uses it, then the node is where it is */
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) == 2, "still two");
    CHECK(fdk_scene_draw(sc, cv) && fdk_scene_damage(sc, 80, 60, rects, 16) == 0, "used");
    CHECK(px(cv, 70, 45) == RED && px(cv, 12, 12) == WHITE, "moved on the canvas");
    /* a change in place: the same place twice (or merged) */
    fdk_node_set_opacity(r, 0.5);
    n = fdk_scene_damage(sc, 80, 60, rects, 16);
    CHECK(n >= 1 && n <= 2, "a change in place: %d", n);
    fdk_scene_draw(sc, cv);
    /* a hidden node's change is still a change of its place */
    fdk_node_set_visible(r, false);
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) >= 1, "hidden");
    CHECK(fdk_scene_draw(sc, cv) && px(cv, 70, 45) == WHITE, "hidden on the canvas");
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) == 0, "nothing after hiding");
    /* too few rectangles mean everything */
    fdk_node_set_visible(r, true);
    fdk_node *c = fdk_node_next(r);
    fdk_node_set_opacity(c, 0.5);
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 1) < 0, "overflow is everything");
    fdk_scene_draw(sc, cv);
    /* a smaller window clips the rectangles to itself */
    fdk_node_set_transform(r, fdk_matrix_translation(-5, -5));
    n = fdk_scene_damage(sc, 20, 20, rects, 16);
    CHECK(n >= 1, "small window: %d", n);
    /* the node's box (5, 5, 15, 15) and a pixel around it for the
     * anti-aliased fringe, clipped to the window */
    for (int i = 0; i < n; i++)
        CHECK(rects[i].x == 4 && rects[i].y == 4 && rects[i].w == 16 && rects[i].h == 16,
              "the new place clipped: %d %d %d %d", rects[i].x, rects[i].y, rects[i].w, rects[i].h);
    for (int i = 0; i < n; i++)
        CHECK(rects[i].x >= 0 && rects[i].y >= 0 && rects[i].x + rects[i].w <= 20 &&
              rects[i].y + rects[i].h <= 20, "inside the window");
    fdk_scene_invalidate_all(sc);
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) < 0, "everything after invalidate_all");
    fdk_scene_draw(sc, cv);
    CHECK(fdk_scene_damage(sc, 80, 60, rects, 16) == 0, "and nothing after the frame");
    fdk_scene_invalidate_all(NULL);
    CHECK(fdk_scene_damage(NULL, 80, 60, rects, 16) < 0, "NULL scene");
    fdk_canvas_destroy(cv);
    fdk_scene_destroy(sc);
}

/* a node with a blend mode of its own composites its subtree as a unit:
 * the canvas's own layer, composited with the same mode, is the
 * reference; and one half-transparent source in the clamped range of
 * plus has a value of its own */
static void test_blend_isolation(void)
{
    fdk_scene *sc = fdk_scene_create();
    fdk_node *g = fdk_node_create(sc, FDK_NODE_GROUP);
    CHECK(fdk_node_set_blend(g, FDK_BLEND_PLUS), "group plus");
    fdk_node *a = fdk_node_create_child(g, FDK_NODE_RECT);
    fdk_node_set_rect(a, 0, 0, 20, 20, 0, 0x80ff0000u);
    fdk_node *b = fdk_node_create_child(g, FDK_NODE_RECT);
    fdk_node_set_rect(b, 10, 0, 20, 20, 0, 0x800000ffu);
    CHECK(fdk_scene_set_background(sc, 0xff404040u), "background");
    fdk_canvas *cv = fdk_canvas_create(40, 20);
    CHECK(fdk_scene_draw(sc, cv), "blend draw");
    fdk_canvas *ref = fdk_canvas_create(40, 20);
    fdk_canvas_fill_rect(ref, 0, 0, 40, 20, 0xff404040u);
    CHECK(fdk_canvas_push_layer(ref, 0, 0, 30, 20), "layer");
    fdk_canvas_fill_rect(ref, 0, 0, 20, 20, 0x80ff0000u);
    fdk_canvas_fill_rect(ref, 10, 0, 20, 20, 0x800000ffu);
    fdk_canvas_set_blend(ref, FDK_BLEND_PLUS);
    CHECK(fdk_canvas_pop_layer(ref), "pop");
    int differ = 0;
    for (int i = 0; i < 40 * 20; i++)
        if (fdk_canvas_pixels(cv)[i] != fdk_canvas_pixels(ref)[i])
            differ++;
    CHECK(differ == 0, "a blended group is a layer: %d pixels differ", differ);
    /* the overlap of the two rectangles: red and blue composed first,
     * then added once */
    fdk_color overlap = px(cv, 15, 10);
    CHECK(overlap == px(ref, 15, 10), "overlap %08x", overlap);
    /* half-intensity blue added to cyan, where the sum clamps */
    fdk_scene *s2 = fdk_scene_create();
    CHECK(fdk_scene_set_background(s2, 0xff00ccccu), "cyan");
    fdk_node *r = fdk_node_create(s2, FDK_NODE_RECT);
    fdk_node_set_rect(r, 5, 5, 30, 10, 0, 0x800000ffu);
    fdk_node_set_blend(r, FDK_BLEND_PLUS);
    CHECK(fdk_scene_draw(s2, cv), "plus draw");
    CHECK(px(cv, 15, 10) == 0xff00cce6u, "plus, clamped: %08x", px(cv, 15, 10));
    /* a layer's own blend composites the buffer: multiply over white
     * keeps the colour, over black gives black */
    fdk_scene *s3 = fdk_scene_create();
    fdk_node *l = fdk_node_create(s3, FDK_NODE_GROUP);
    fdk_node_set_layer(l, true);
    fdk_node_set_blend(l, FDK_BLEND_MULTIPLY);
    fdk_node *lr = fdk_node_create_child(l, FDK_NODE_RECT);
    fdk_node_set_rect(lr, 2, 2, 16, 16, 0, GREEN);
    fdk_canvas *w = fdk_canvas_create(20, 20);
    CHECK(fdk_scene_draw(s3, w) && px(w, 10, 10) == GREEN, "multiply over white: %08x", px(w, 10, 10));
    CHECK(fdk_scene_set_background(s3, BLACK) && fdk_scene_draw(s3, w) && px(w, 10, 10) == BLACK,
          "multiply over black: %08x", px(w, 10, 10));
    fdk_canvas_destroy(w);
    fdk_scene_destroy(s3);
    fdk_scene_destroy(s2);
    fdk_canvas_destroy(ref);
    fdk_canvas_destroy(cv);
    fdk_scene_destroy(sc);
}

/* what the tree refuses, and that a refusal leaves everything usable */
static void test_lifecycle(void)
{
    /* the depth limit */
    fdk_scene *sc = fdk_scene_create();
    fdk_node *n = fdk_scene_root(sc);
    int made = 0;
    for (int i = 0; i < 2000; i++) {
        fdk_node *c = fdk_node_create_child(n, FDK_NODE_GROUP);
        if (!c)
            break;
        n = c;
        made++;
    }
    CHECK(made == 255, "levels below the root: %d", made);
    CHECK(fdk_last_error() && strstr(fdk_last_error(), "256"), "the error says why: %s",
          fdk_last_error());
    /* a subtree is not moved under a deeper parent either */
    fdk_node *other = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node *child = fdk_node_create_child(other, FDK_NODE_GROUP);
    CHECK(other && child && !fdk_node_add(n, other), "a two-level subtree under the deepest node");
    CHECK(fdk_node_parent(other) == fdk_scene_root(sc) && fdk_node_parent(child) == other,
          "the refusal changed nothing");
    fdk_canvas *cv = fdk_canvas_create(8, 8);
    bool deep_ok = fdk_scene_draw(sc, cv);
    CHECK(deep_ok, "the deep tree draws: %s", fdk_last_error());
    fdk_canvas_destroy(cv);
    fdk_scene_destroy(sc);

    /* layers nest as deep as the canvas holds buffers: 16, not 17 */
    fdk_scene *ls = fdk_scene_create();
    fdk_node *ln = fdk_scene_root(ls);
    for (int i = 0; i < 16; i++) {
        fdk_node *l = fdk_node_create_child(ln, FDK_NODE_GROUP);
        fdk_node_set_layer(l, true);
        ln = l;
    }
    fdk_node *inner = fdk_node_create_child(ln, FDK_NODE_RECT);
    fdk_node_set_rect(inner, 1, 1, 6, 6, 0, RED);
    fdk_canvas *lcv = fdk_canvas_create(10, 10);
    CHECK(fdk_scene_draw(ls, lcv) && px(lcv, 3, 3) == RED, "16 nested layers: %08x %s", px(lcv, 3, 3),
          fdk_last_error());
    fdk_node *more = fdk_node_create_child(ln, FDK_NODE_GROUP);
    fdk_node_set_layer(more, true);
    CHECK(!fdk_scene_draw(ls, lcv) && strstr(fdk_last_error(), "16"), "17 nested layers: %s",
          fdk_last_error());
    fdk_node_destroy(more);
    CHECK(fdk_scene_draw(ls, lcv) && px(lcv, 3, 3) == RED, "16 again after removing one");
    fdk_canvas_destroy(lcv);
    fdk_scene_destroy(ls);

    /* bad arguments */
    fdk_scene *s = fdk_scene_create();
    CHECK(!fdk_node_create(NULL, FDK_NODE_RECT) && !fdk_node_create_child(NULL, FDK_NODE_RECT),
          "no scene or parent");
    CHECK(!fdk_node_create(s, (fdk_node_kind)99) && !fdk_node_create_child(fdk_scene_root(s), (fdk_node_kind)-1),
          "unknown kind");
    fdk_node *img = fdk_node_create(s, FDK_NODE_IMAGE);
    fdk_image bad = { 0, 0, NULL };
    /* an image without pixels, or NULL, clears the node: nothing is
     * drawn where it was */
    CHECK(fdk_node_set_image(img, &bad, 0, 0, 10, 10) && fdk_node_set_image(img, NULL, 0, 0, 10, 10),
          "an image without pixels clears the node");
    fdk_image nan = { 2, 2, NULL };
    uint32_t pixels[4] = { RED, RED, RED, RED };
    nan.pixels = pixels;
    CHECK(!fdk_node_set_image(img, &nan, NAN, 0, 4, 4), "a non-finite place is refused");
    CHECK(fdk_node_set_image(img, &nan, 0, 0, 4, 4), "a good image");
    fdk_node *p = fdk_node_create(s, FDK_NODE_PATH);
    CHECK(!fdk_node_set_path(p, NULL, RED, 0, NAN) && p, "a non-finite stroke width is refused");
    CHECK(fdk_node_set_path(p, NULL, RED, 0, 0) && fdk_node_set_path(img, NULL, RED, 0, 0) == false,
          "a NULL path clears; an image node is not a path");
    /* opacity is clamped to 0..1; only a non-finite value is refused */
    CHECK(!fdk_node_set_opacity(p, NAN) && fdk_node_set_opacity(p, 1.5) && fdk_node_get_opacity(p) == 1 &&
              fdk_node_set_opacity(p, -0.1) && fdk_node_get_opacity(p) == 0,
          "opacity clamps to 0..1");
    fdk_matrix badm = FDK_MATRIX_IDENTITY;
    badm.a = NAN;
    CHECK(!fdk_node_set_transform(p, badm), "a non-finite transform");
    CHECK(!fdk_node_set_blend(p, (fdk_blend_mode)99), "an unknown blend mode");
    CHECK(!fdk_node_set_rect(p, 0, 0, 10, 10, 0, RED) && !fdk_node_set_circle(img, 0, 0, 5, RED),
          "content setters on the wrong kind");
    fdk_canvas *cv2 = fdk_canvas_create(8, 8);
    /* the good image is there, the cleared path draws nothing */
    CHECK(fdk_scene_draw(s, cv2) && px(cv2, 2, 2) == RED && px(cv2, 6, 2) == WHITE,
          "the scene draws after the refusals: %08x", px(cv2, 2, 2));
    fdk_canvas_destroy(cv2);
    fdk_scene_destroy(s);
    fdk_node_destroy(NULL);
    fdk_scene_destroy(NULL);
    CHECK(!fdk_scene_draw(NULL, NULL), "NULL handles do nothing");
    CHECK(!fdk_node_bounds(NULL, NULL, NULL, NULL, NULL) && !fdk_node_parent(NULL) &&
              !fdk_node_first_child(NULL) && !fdk_node_next(NULL) && !fdk_node_previous(NULL) &&
              fdk_node_child_count(NULL) == 0 && !fdk_node_kind_of(NULL) && !fdk_node_scene(NULL),
          "NULL queries");
    CHECK(!fdk_node_is_visible(NULL) && fdk_node_get_opacity(NULL) == 1 && !fdk_node_is_layer(NULL),
          "NULL state");
}

int main(void)
{
    test_tree();
    test_state();
    test_draw();
    test_damage();
    test_blend_isolation();
    test_lifecycle();
    if (fails) {
        printf("scene_regression: %d failure(s)\n", fails);
        return 1;
    }
    printf("scene_regression: all checks passed\n");
    return 0;
}
