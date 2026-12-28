/* SVG animation (a SMIL subset): the value of an animated attribute at
 * a time, repeats, freeze and remove, begin offsets, values lists,
 * discrete steps, transforms (replacing and added), colours, opacity,
 * set, the document duration and loops, frames for the image widget,
 * and the documents the grammar refuses. */
#include <fdk/fdk.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLACK 0xff000000
#define WHITE 0xffffffff

static fdk_canvas *cv;

static uint32_t px(int unit_x, int unit_y)
{
    return fdk_canvas_pixels(cv)[(unit_y * 2) * 48 + unit_x * 2];
}

/* a 24x24 document with one animated 6x6 rect at (0,0), in a buffer
 * of its own so later documents do not overwrite it */
#define RECT_DOC(name, anim) \
    static char name[512]; \
    snprintf(name, sizeof name, \
             "<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='6'>%s</rect></svg>", anim)
static char shared_doc[512];
/* the same document in a shared buffer, valid until the next call */
static const char *rect_doc(const char *anim)
{
    snprintf(shared_doc, sizeof shared_doc,
             "<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='6'>%s</rect></svg>", anim);
    return shared_doc;
}

static fdk_svg_animation *load(const char *svg)
{
    fdk_svg_animation *a = fdk_svg_animation_load(svg);
    if (!a) {
        fprintf(stderr, "load failed: %s\n  %s\n", fdk_last_error(), svg);
        assert(0);
    }
    return a;
}

/* draw at time t on a transparent canvas (clear blends, so reset it) */
static void show(const char *svg, double t, fdk_color ink)
{
    memset(fdk_canvas_pixels(cv), 0, 48 * 48 * 4);
    fdk_svg_animation *a = load(svg);
    assert(fdk_svg_animation_draw(a, cv, 0, 0, 48, ink, t));
    fdk_svg_animation_free(a);
}

int main(void)
{
    cv = fdk_canvas_create(48, 48);

    /* position: from at the start, halfway in the middle, frozen at the end */
    RECT_DOC(move, "<animate attributeName='x' from='0' to='18' dur='1s' fill='freeze'/>");
    show(move, 0, 0);
    assert(px(1, 1) == BLACK && px(20, 1) == 0);
    show(move, 0.5, 0);
    assert(px(1, 1) == 0 && px(10, 1) == BLACK && px(20, 1) == 0);
    show(move, 1, 0);
    assert(px(1, 1) == 0 && px(20, 1) == BLACK);
    show(move, 5, 0);
    assert(px(20, 1) == BLACK);
    fdk_svg_animation *a = load(move);
    assert(fabs(fdk_svg_animation_duration(a) - 1) < 1e-9 && !fdk_svg_animation_loops(a));
    fdk_svg_animation_free(a);
    /* without freeze the shape's own value returns after the end */
    show(rect_doc("<animate attributeName='x' from='0' to='18' dur='1'/>"), 2, 0);
    assert(px(1, 1) == BLACK && px(20, 1) == 0);
    /* a second repeat, frozen after the last */
    RECT_DOC(twice, "<animate attributeName='x' from='0' to='18' dur='1' repeatCount='2' fill='freeze'/>");
    show(twice, 1.5, 0);
    assert(px(10, 1) == BLACK && px(1, 1) == 0);
    show(twice, 2.5, 0);
    assert(px(20, 1) == BLACK);
    a = load(twice);
    assert(fabs(fdk_svg_animation_duration(a) - 2) < 1e-9 && !fdk_svg_animation_loops(a));
    fdk_svg_animation_free(a);
    /* an indefinite repeat: the document loops and has no end */
    RECT_DOC(forever, "<animate attributeName='x' from='0' to='18' dur='1' repeatCount='indefinite'/>");
    show(forever, 1.25, 0);
    assert(px(5, 1) == BLACK && px(1, 1) == 0);
    show(forever, 3.75, 0);
    assert(px(16, 1) == BLACK);
    a = load(forever);
    assert(fdk_svg_animation_loops(a) && fdk_svg_animation_duration(a) == 0);
    fdk_svg_animation_free(a);
    /* a begin offset: the shape's own value until the animation starts */
    RECT_DOC(late, "<animate attributeName='x' from='0' to='18' dur='1' begin='1' fill='freeze'/>");
    show(late, 0.5, 0);
    assert(px(1, 1) == BLACK && px(20, 1) == 0);
    show(late, 1.5, 0);
    assert(px(10, 1) == BLACK && px(1, 1) == 0);
    a = load(late);
    assert(fabs(fdk_svg_animation_duration(a) - 2) < 1e-9);
    fdk_svg_animation_free(a);
    /* a values list: the entries are evenly spaced over the duration */
    RECT_DOC(list, "<animate attributeName='x' values='0;18;0' dur='1' fill='freeze'/>");
    show(list, 0.25, 0);
    assert(px(10, 1) == BLACK);
    show(list, 0.5, 0);
    assert(px(20, 1) == BLACK);
    show(list, 1, 0);
    assert(px(1, 1) == BLACK);
    /* discrete steps: from for the first half, to for the second; a
     * values list steps through its entries */
    show(rect_doc("<animate attributeName='x' from='0' to='18' dur='1' calcMode='discrete' fill='freeze'/>"), 0.25, 0);
    assert(px(1, 1) == BLACK && px(20, 1) == 0);
    show(rect_doc("<animate attributeName='x' from='0' to='18' dur='1' calcMode='discrete' fill='freeze'/>"), 0.75, 0);
    assert(px(1, 1) == 0 && px(20, 1) == BLACK);
    show(rect_doc("<animate attributeName='x' values='0;9;18' dur='1' calcMode='discrete' fill='freeze'/>"), 0.5, 0);
    assert(px(1, 1) == 0 && px(10, 1) == BLACK && px(20, 1) == 0);
    show(rect_doc("<animate attributeName='x' values='0;9;18' dur='1' calcMode='discrete' fill='freeze'/>"), 1, 0);
    assert(px(20, 1) == BLACK);
    /* set: the value during the interval only, or frozen */
    show(rect_doc("<set attributeName='x' to='12' begin='0.5' dur='0.5'/>"), 0.25, 0);
    assert(px(1, 1) == BLACK && px(13, 1) == 0);
    show(rect_doc("<set attributeName='x' to='12' begin='0.5' dur='0.5'/>"), 0.75, 0);
    assert(px(1, 1) == 0 && px(13, 1) == BLACK);
    show(rect_doc("<set attributeName='x' to='12' begin='0.5' dur='0.5'/>"), 1.5, 0);
    assert(px(1, 1) == BLACK);
    show(rect_doc("<set attributeName='x' to='12' begin='0.5' dur='0.5' fill='freeze'/>"), 1.5, 0);
    assert(px(13, 1) == BLACK);
    /* of two animations of one attribute the later acting one wins */
    show(rect_doc("<animate attributeName='x' from='0' to='18' dur='1' fill='freeze'/>"
                  "<animate attributeName='x' from='0' to='6' begin='0.5' dur='0.5' fill='freeze'/>"), 0.75, 0);
    assert(px(4, 1) == BLACK && px(20, 1) == 0);
    /* the other numbers of a shape: a growing radius, a moving line end */
    show("<svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='2'><animate attributeName='r' from='2' to='8' dur='1' fill='freeze'/></circle></svg>", 1, 0);
    assert(px(12, 5) == BLACK && px(12, 3) == 0);
    show("<svg viewBox='0 0 24 24'><line x1='2' y1='2' x2='2' y2='22' stroke='#000000' stroke-width='3'>"
         "<animate attributeName='x1' from='2' to='18' dur='1' fill='freeze'/><animate attributeName='x2' from='2' to='18' dur='1' fill='freeze'/></line></svg>", 1, 0);
    assert(px(18, 12) == BLACK && px(1, 12) == 0);
    show("<svg viewBox='0 0 24 24'><rect x='2' y='2' width='6' height='6'><animate attributeName='width' from='6' to='20' dur='1' fill='freeze'/></rect></svg>", 1, 0);
    assert(px(21, 3) == BLACK);

    /* transforms: a translation replaces the shape's own transform
     * unless it is added to it; a rotation about a point turns a wide
     * rect into a tall one; a skew keeps the baseline */
    show("<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='6'>"
         "<animateTransform attributeName='transform' type='translate' from='0 0' to='18 0' dur='1' fill='freeze'/></rect></svg>", 1, 0);
    assert(px(1, 1) == 0 && px(20, 1) == BLACK);
    show("<svg viewBox='0 0 24 24'><rect x='1' y='1' width='4' height='4' transform='translate(2 0)'>"
         "<animateTransform attributeName='transform' type='scale' from='1' to='2' dur='1' additive='sum' fill='freeze'/></rect></svg>", 1, 0);
    assert(px(11, 5) == BLACK && px(3, 5) == 0);
    show("<svg viewBox='0 0 24 24'><rect x='1' y='1' width='4' height='4' transform='translate(2 0)'>"
         "<animateTransform attributeName='transform' type='scale' from='1' to='2' dur='1' fill='freeze'/></rect></svg>", 1, 0);
    assert(px(11, 5) == 0 && px(3, 5) == BLACK);
    show("<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='2'>"
         "<animateTransform attributeName='transform' type='rotate' from='0 3 3' to='90 3 3' dur='1' fill='freeze'/></rect></svg>", 1, 0);
    assert(px(1, 1) == 0 && px(5, 5) == BLACK);
    show("<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='6'>"
         "<animateTransform attributeName='transform' type='skewX' from='0' to='45' dur='1' fill='freeze'/></rect></svg>", 1, 0);
    assert(px(8, 5) == BLACK && px(2, 1) == BLACK && px(0, 5) == 0 && px(8, 1) == 0);
    /* a path under an animated transform */
    show("<svg viewBox='0 0 24 24'><path d='M0 0 h6 v6 h-6 z'>"
         "<animateTransform attributeName='transform' type='translate' from='0 0' to='18 0' dur='1' fill='freeze'/></path></svg>", 1, 0);
    assert(px(1, 1) == 0 && px(20, 1) == BLACK);

    /* colours: halfway between black and white, to currentColor; opacity
     * scales the alpha; a symbolic draw recolours the animated shape */
    show(rect_doc("<animate attributeName='fill' from='#000000' to='#ffffff' dur='1' fill='freeze'/>"), 0.5, 0);
    assert(px(1, 1) == 0xff808080);
    show(rect_doc("<animate attributeName='fill' from='#000000' to='#ffffff' dur='1' fill='freeze'/>"), 1, 0);
    assert(px(1, 1) == WHITE);
    show(rect_doc("<animate attributeName='fill' from='#000000' to='currentColor' dur='1' fill='freeze'/>"), 1, 0xff123456);
    assert(px(1, 1) == 0xff123456);
    show(rect_doc("<animate attributeName='fill' values='#000000;#ffffff' dur='1' fill='freeze'/>"), 0.5, 0);
    assert(px(1, 1) == 0xff808080);
    show(rect_doc("<animate attributeName='opacity' from='1' to='0' dur='1' fill='freeze'/>"), 0.5, 0);
    assert(px(1, 1) == 0x80000000);
    show(rect_doc("<animate attributeName='opacity' from='1' to='0' dur='1' fill='freeze'/>"), 1, 0);
    assert(px(1, 1) == 0);
    show("<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='6' opacity='0.5'/></svg>", 0, 0);
    assert(px(1, 1) == 0x80000000);
    memset(fdk_canvas_pixels(cv), 0, 48 * 48 * 4);
    a = load(rect_doc("<animate attributeName='x' from='0' to='18' dur='1' fill='freeze'/>"));
    assert(fdk_svg_animation_draw_symbolic(a, cv, 0, 0, 48, 0xffabcdef, 0, 0, 0, 1));
    assert(px(20, 1) == 0xffabcdef && px(1, 1) == 0);
    fdk_svg_animation_free(a);

    /* the static drawing of an animated document is its state at 0 */
    memset(fdk_canvas_pixels(cv), 0, 48 * 48 * 4);
    assert(fdk_canvas_draw_svg(cv, 0, 0, 48, move, 0));
    assert(px(1, 1) == BLACK && px(20, 1) == 0);
    /* a document without animation loads, has no duration and draws the
     * same at any time */
    a = load("<svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='5'/></svg>");
    assert(fdk_svg_animation_duration(a) == 0 && !fdk_svg_animation_loops(a));
    memset(fdk_canvas_pixels(cv), 0, 48 * 48 * 4);
    assert(fdk_svg_animation_draw(a, cv, 0, 0, 48, 0, 7.5));
    assert(px(12, 12) == BLACK);
    fdk_svg_animation_free(a);

    /* frames for the image widget: four per second of a one-second
     * animation, the last frame its frozen end; a looping document has
     * frames over its period and loops for ever; a bad rate is refused */
    a = load(move);
    fdk_anim_image *frames = fdk_svg_animation_frames(a, 48, 0, 4);
    assert(frames);
    assert(fdk_anim_image_frame_count(frames) == 4);
    assert(fdk_anim_image_frame_delay_ms(frames, 0) == 250);
    assert(fdk_anim_image_loop_count(frames) == 1);
    /* the rendered frame is a view of the picture's canvas: check it
     * before rendering another frame */
    const fdk_image *f1 = fdk_anim_image_render(frames, 1);
    assert(f1->pixels[1 * 48 + 10] == BLACK && f1->pixels[1 * 48 + 30] == 0);
    const fdk_image *f3 = fdk_anim_image_render(frames, 3);
    assert(f3->pixels[1 * 48 + 40] == BLACK && f3->pixels[1 * 48 + 20] == 0);
    fdk_anim_image_free(frames);
    fdk_svg_animation_free(a);
    a = load(forever);
    frames = fdk_svg_animation_frames(a, 48, 0, 2);
    assert(frames && fdk_anim_image_frame_count(frames) == 2 && fdk_anim_image_loop_count(frames) == 0);
    fdk_anim_image_free(frames);
    assert(fdk_svg_animation_frames(a, 48, 0, 0) == NULL);
    assert(fdk_svg_animation_frames(a, 48, 0, 121) == NULL);
    assert(fdk_svg_animation_frames(a, 0, 0, 10) == NULL);
    assert(fdk_last_error() && *fdk_last_error());
    fdk_svg_animation_free(a);
    /* too many frames for the memory limit */
    a = load(rect_doc("<animate attributeName='x' from='0' to='18' dur='400' fill='freeze'/>"));
    assert(fdk_svg_animation_frames(a, 2048, 0, 120) == NULL);
    fdk_svg_animation_free(a);

    /* refused documents: unknown or non-animatable attributes, missing
     * or indefinite durations, splines and key times, nested shapes, a
     * mismatched end tag, bad numbers and colours */
    static const char *bad[] = {
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='foo' from='0' to='1' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><path d='M0 0 h4 v4 h-4 z'><animate attributeName='x' from='0' to='1' dur='1'/></path></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='indefinite'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1' calcMode='spline'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' values='0;1' keyTimes='0;1' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><rect width='1' height='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1'/></circle></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='x' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1' begin='-1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1' repeatCount='-1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='fill' from='#000000' to='#ffffff' dur='1' additive='sum'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='fill' from='red' to='#ffffff' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animateTransform attributeName='x' type='translate' from='0' to='1' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animateTransform attributeName='transform' type='matrix' from='1' to='2' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animateTransform attributeName='transform' type='rotate' from='0 1' to='90 1' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animateTransform attributeName='transform' type='translate' from='0 1 2' to='1 1 2' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1' fill='hold'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><set attributeName='x' from='0' to='1' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1'/></rect>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' from='0' to='1' dur='1'/><circle r='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4' opacity='2'/></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' values='0;1;2' from='0' dur='1'/></rect></svg>",
        "<svg viewBox='0 0 24 24'><rect width='4' height='4'><animate attributeName='x' values='0;1 2' dur='1'/></rect></svg>",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        fdk_svg_animation *refused = fdk_svg_animation_load(bad[i]);
        if (refused) {
            fprintf(stderr, "accepted: %s\n", bad[i]);
            assert(0);
        }
        assert(fdk_last_error() && *fdk_last_error());
        memset(fdk_canvas_pixels(cv), 0, 48 * 48 * 4);
        assert(!fdk_canvas_draw_svg(cv, 0, 0, 48, bad[i], 0));
    }
    assert(fdk_svg_animation_load(NULL) == NULL);
    char *huge = malloc(300 * 1024 + 1);
    assert(huge);
    memset(huge, ' ', 300 * 1024);
    strcpy(huge + 300 * 1024 - 6, "<svg/");
    assert(fdk_svg_animation_load(huge) == NULL);
    free(huge);
    assert(!fdk_svg_animation_draw(NULL, cv, 0, 0, 48, 0, 0));
    assert(fdk_svg_animation_duration(NULL) == 0 && !fdk_svg_animation_loops(NULL));
    fdk_svg_animation_free(NULL);

    /* click targets: the topmost shape under a point by filled area,
     * stroke and fill rule, under a transform, at a time and at a drawn
     * position; the shape count and the ids */
    a = load("<svg viewBox='0 0 24 24'>"
             "<rect id='back' x='2' y='2' width='10' height='10'/>"
             "<circle id='dot' cx='16' cy='16' r='4'/>"
             "<path id='ring' d='M2 14 h8 v8 h-8 z M4 16 h4 v4 h-4 z' fill-rule='evenodd'/>"
             "<line id='bar' x1='14' y1='2' x2='22' y2='2' stroke='#000000' stroke-width='2'/>"
             "<rect x='0' y='0' width='4' height='2' transform='rotate(90 2 1)'/></svg>");
    assert(fdk_svg_shape_count(a) == 5);
    assert(fdk_svg_hit_test(a, 0, 0, 48, 8, 8, 0) == 0);      /* the rect */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 4, 4, 0) == 4);      /* its corner is under the rotated rect */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 32, 32, 0) == 1);    /* the disc */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 6, 30, 0) == 2);     /* the ring */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 12, 36, 0) == -1);   /* its even-odd hole */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 40, 4, 0) == 3);     /* the stroke */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 40, 10, 0) == -1);   /* beside the stroke */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 5, 5, 0) == 4);      /* the rotated rect */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 7, 1, 0) == -1);     /* outside its rotation */
    assert(fdk_svg_hit_test(a, 0, 0, 48, 1, 1, 0) == -1);
    assert(fdk_svg_hit_test(a, 0, 0, 48, 44, 44, 0) == -1);
    assert(fdk_svg_hit_test(a, 10, 20, 48, 18, 28, 0) == 0);  /* drawn at (10,20) */
    assert(fdk_svg_hit_test(a, 10, 20, 48, 4, 4, 0) == -1);
    char *id = fdk_svg_shape_id(a, 0);
    assert(id && !strcmp(id, "back"));
    free(id);
    id = fdk_svg_shape_id(a, 3);
    assert(id && !strcmp(id, "bar"));
    free(id);
    id = fdk_svg_shape_id(a, 4);
    assert(id && !*id); /* no id attribute: an empty string */
    free(id);
    assert(fdk_svg_shape_id(a, 5) == NULL && fdk_svg_shape_id(a, -1) == NULL);
    fdk_svg_animation_free(a);
    /* the topmost of overlapping shapes is the later one */
    a = load("<svg viewBox='0 0 24 24'><rect id='a' x='0' y='0' width='10' height='10'/>"
             "<rect id='b' x='5' y='5' width='10' height='10'/></svg>");
    assert(fdk_svg_hit_test(a, 0, 0, 48, 14, 14, 0) == 1 && fdk_svg_hit_test(a, 0, 0, 48, 2, 2, 0) == 0);
    fdk_svg_animation_free(a);
    /* an animated shape is hit where it is at the time */
    a = load(move);
    assert(fdk_svg_hit_test(a, 0, 0, 48, 40, 4, 1) == 0 && fdk_svg_hit_test(a, 0, 0, 48, 4, 4, 1) == -1);
    assert(fdk_svg_hit_test(a, 0, 0, 48, 4, 4, 0) == 0 && fdk_svg_hit_test(a, 0, 0, 48, 40, 4, 0) == -1);
    fdk_svg_animation_free(a);
    assert(fdk_svg_hit_test(NULL, 0, 0, 48, 4, 4, 0) == -1 && fdk_svg_shape_count(NULL) == 0);
    assert(fdk_svg_shape_id(NULL, 0) == NULL);

    fdk_canvas_destroy(cv);
    printf("svg_anim_regression: OK\n");
    return 0;
}
