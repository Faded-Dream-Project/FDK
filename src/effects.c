/* Coverage is the area of a unit pixel intersected with a shape.
 * The rounded clip applies to a whole group, including text and images. */
#include "fdk_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    fdk_round_box shape;
    fdk_rect previous, bounds;
    fdk_color *saved;
    /* coverage of a transformed clip (device pixels over bounds);
     * NULL for the analytic axis-aligned shape */
    uint8_t *mask;
    int layers;         /* open compositing layers at the push */
} clip_layer;

/* Local coordinates include the subpixel origin. Whole-pixel moves
 * reuse the mask. Neither colour nor the destination clip is baked in. */
typedef struct {
    fdk_round_box shape;
    double stroke;
    int blur, w, h;
    uint8_t *alpha;
    uint64_t stamp;
} mask;

typedef struct fdk_effects {
    mask masks[8];
    uint64_t clock;
    double linear[256];
    uint8_t srgb[4100];   /* read four bytes at an index by the avx2 gradient span */
    bool tables_ready;
    clip_layer stack[16];
    int depth;
} effects;

static effects *state(fdk_canvas *cv)
{
    if (!cv->effects)
        cv->effects = calloc(1, sizeof(effects));
    return cv->effects;
}

void fdk__effects_free(fdk_canvas *cv)
{
    effects *e = cv->effects;
    if (e) {
        for (int i = 0; i < 8; i++)
            free(e->masks[i].alpha);
        while (e->depth) {
            free(e->stack[--e->depth].saved);
            free(e->stack[e->depth].mask);
        }
        free(e);
        cv->effects = NULL;
    }
}

static bool normalize(fdk_round_box *b)
{
    if (!isfinite(b->x) || !isfinite(b->y) || !(b->w > 0) || !(b->h > 0)
        || b->w > 1e7 || b->h > 1e7)
        return false;
    double limit = fmin(b->w, b->h) * .5;
    for (int i = 0; i < 4; i++)
        b->radius[i] = fmin(limit, fmax(0, b->radius[i]));
    return true;
}

static fdk_rect bounds(fdk_canvas *cv, fdk_round_box b)
{
    double x = fmax(floor(b.x), cv->clip_x);
    double y = fmax(floor(b.y), cv->clip_y);
    double right = fmin(ceil(b.x+b.w), cv->clip_x + cv->clip_w);
    double bottom = fmin(ceil(b.y+b.h), cv->clip_y + cv->clip_h);
    if (right <= x || bottom <= y)
        return (fdk_rect){0};
    return (fdk_rect){(int)x, (int)y, (int)(right-x), (int)(bottom-y)};
}

bool fdk_box_contains(fdk_round_box b, double x, double y)
{
    if (!normalize(&b) || !(x >= b.x && x < b.x+b.w && y >= b.y && y < b.y+b.h))
        return false;
    x -= b.x;
    y -= b.y;
    bool right = x > b.w * .5, bottom = y > b.h * .5;
    double r = b.radius[bottom ? (right ? 2 : 3) : (right ? 1 : 0)];
    double dx = fmax(0, r - (right ? b.w-x : x));
    double dy = fmax(0, r - (bottom ? b.h-y : y));
    return dx*dx + dy*dy <= r*r;
}

/* Integral of sqrt(r² - x²) from 0 to x in the positive quadrant. */
static double segment(double x, double r)
{
    return .5 * (x * sqrt(fmax(0, r*r - x*x)) + r*r * asin(fmin(1, x/r)));
}

/* Area outside the disc in the corner's portion of this pixel. */
static double cut(double x0, double y0, double x1, double y1, double r)
{
    if (x1 <= 0 || y1 <= 0)
        return 0;
    x0 = fmax(0, x0);
    y0 = fmax(0, y0);
    if (x1*x1 + y1*y1 <= r*r)
        return 0;
    if (x0*x0 + y0*y0 >= r*r)
        return (x1-x0)*(y1-y0);
    double lo = fmax(x0, sqrt(fmax(0, r*r - y1*y1)));
    double hi = fmin(x1, sqrt(fmax(0, r*r - y0*y0)));
    return y1*(hi-lo) - (segment(hi,r)-segment(lo,r)) + (x1-hi)*(y1-y0);
}

static double coverage(const fdk_round_box *b, int x, int y)
{
    double x0 = fmax(0, x-b->x), x1 = fmin(b->w, x+1-b->x);
    double y0 = fmax(0, y-b->y), y1 = fmin(b->h, y+1-b->y);
    if (x0 >= x1 || y0 >= y1)
        return 0;
    double a = (x1-x0)*(y1-y0);
    const double *r = b->radius;
    if (x0 < r[0] && y0 < r[0])
        a -= cut(r[0]-x1,r[0]-y1,r[0]-x0,r[0]-y0,r[0]);
    if (x1 > b->w-r[1] && y0 < r[1])
        a -= cut(x0-b->w+r[1],r[1]-y1,x1-b->w+r[1],r[1]-y0,r[1]);
    if (x1 > b->w-r[2] && y1 > b->h-r[2])
        a -= cut(x0-b->w+r[2],y0-b->h+r[2],x1-b->w+r[2],y1-b->h+r[2],r[2]);
    if (x0 < r[3] && y1 > b->h-r[3])
        a -= cut(r[3]-x1,y0-b->h+r[3],r[3]-x0,y1-b->h+r[3],r[3]);
    return fmin(1, fmax(0, a));
}

/* Sliding sums with zero outside the padded mask. Each pass reads
 * one axis and transposes, so two passes restore the original layout. */
static void pass(const float *src, float *dst, int w, int h, int r)
{
    for (int y = 0; y < h; y++) {
        const float *row = src + (size_t)y*w;
        double sum = 0;
        for (int k = 0; k < r; k++)
            sum += row[k];
        for (int x = 0; x < w; x++) {
            if (x + r < w)
                sum += row[x+r];
            if (x > r)
                sum -= row[x-r-1];
            dst[(size_t)x*h+y] = (float)(sum / (2*r+1));
        }
    }
}

bool fdk__soften(uint8_t *alpha, int w, int h, int blur)
{
    size_t n = (size_t)w*h;
    float *data = fdk__mem_alloc(n, 2*sizeof(float));
    if (!data)
        return false;
    for (size_t i = 0; i < n; i++)
        data[i] = alpha[i];
    for (int j = 0; j < 3; j++) {
        int r = (blur+j)/3;
        if (r) {
            pass(data, data+n, w, h, r);
            pass(data+n, data, h, w, r);
        }
    }
    for (size_t i = 0; i < n; i++)
        alpha[i] = (uint8_t)(data[i]+.5f);
    free(data);
    return true;
}

static mask *cached(fdk_canvas *cv, fdk_round_box b, double stroke, int blur)
{
    b.x = b.x - floor(b.x) + blur;
    b.y = b.y - floor(b.y) + blur;
    int w = (int)ceil(b.x+b.w) + blur;
    int h = (int)ceil(b.y+b.h) + blur;
    if ((uint64_t)w*h > 4u*1024*1024)
        return NULL;
    effects *e = state(cv);
    if (!e)
        return NULL;
    mask *slot = &e->masks[0];
    for (int i = 0; i < 8; i++) {
        mask *m = &e->masks[i];
        if (m->alpha && m->stroke == stroke && m->blur == blur
            && !memcmp(&m->shape, &b, sizeof b)) {
            m->stamp = ++e->clock;
            return m;
        }
        if (m->stamp < slot->stamp)
            slot = m;
    }
    uint8_t *alpha = malloc((size_t)w*h);
    if (!alpha)
        return NULL;
    fdk_round_box hole = b;
    hole.x += stroke;
    hole.y += stroke;
    hole.w -= 2*stroke;
    hole.h -= 2*stroke;
    for (int i = 0; i < 4; i++)
        hole.radius[i] -= stroke;
    bool ring = stroke > 0 && normalize(&hole);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double a = coverage(&b, x, y);
            if (ring)
                a = fmax(0, a-coverage(&hole,x,y));
            alpha[(size_t)y*w+x] = (uint8_t)(255*a+.5);
        }
    if (blur && !fdk__soften(alpha, w, h, blur)) {
        free(alpha);
        return NULL;
    }
    free(slot->alpha);
    *slot = (mask){b,stroke,blur,w,h,alpha,++e->clock};
    return slot;
}

void fdk_canvas_paint_box(fdk_canvas *cv, fdk_round_box b, double stroke,
                          fdk_color color)
{
    if (!cv || !normalize(&b) || !(stroke >= 0))
        return;
    if (!fdk_color_a(color) && fdk__skips_transparent(cv))
        return;
    if (!fdk__ctm_identity(cv) && !fdk__shift_doubles(cv, &b.x, &b.y)) {
        fdk__xform_paint_box(cv, b, stroke, color);
        return;
    }
    fdk_rect area = bounds(cv, b);
    if (!area.w)
        return;
    mask *m = cached(cv, b, stroke, 0);
    int ox = (int)floor(b.x), oy = (int)floor(b.y);
    fdk_round_box hole = b;
    hole.x += stroke;
    hole.y += stroke;
    hole.w -= 2*stroke;
    hole.h -= 2*stroke;
    for (int i = 0; i < 4; i++)
        hole.radius[i] -= stroke;
    bool ring = stroke > 0 && normalize(&hole);
    bool fast = !fdk__compositing(cv);
    bool skip = fdk__skips_transparent(cv);
    for (int y = area.y; y < area.y + area.h; y++) {
        fdk_color *row = cv->pixels + (size_t)y * (cv->stride/4);
        int start = -1;
        for (int x = area.x; x < area.x + area.w; x++) {
            unsigned alpha;
            if (m) {
                unsigned v = m->alpha[(size_t)(y-oy)*m->w + (x-ox)];
                alpha = (v*fdk_color_a(color)+127)/255;
            } else {
                double a = coverage(&b, x, y);
                if (ring)
                    a = fmax(0, a - coverage(&hole, x, y));
                alpha = ((unsigned)(a*255+.5)*fdk_color_a(color)+127)/255;
            }
            if (alpha == 255 && fast) {
                if (start < 0)
                    start = x;
                continue;
            }
            if (start >= 0) {
                fdk__fill_span(row+start, color, x-start);
                start = -1;
            }
            if (alpha || !skip)
                row[x] = fdk__composite_pixel(cv, row[x],
                                              (color & 0xffffff) | (alpha << 24));
        }
        if (start >= 0)
            fdk__fill_span(row+start, color, area.x + area.w - start);
    }
    fdk__canvas_damage(cv, area.x, area.y, area.w, area.h);
}

void fdk_canvas_fill_round_rect(fdk_canvas *cv, double x, double y,
                                double w, double h, double r, fdk_color color)
{
    fdk_canvas_paint_box(cv, (fdk_round_box){x,y,w,h,{r,r,r,r}}, 0, color);
}

void fdk_canvas_draw_round_rect(fdk_canvas *cv, double x, double y,
                                double w, double h, double r, double stroke,
                                fdk_color color)
{
    if (stroke > 0)
        fdk_canvas_paint_box(cv, (fdk_round_box){x,y,w,h,{r,r,r,r}}, stroke, color);
}

void fdk_canvas_fill_disc(fdk_canvas *cv, double x, double y, double r, fdk_color color)
{
    fdk_canvas_fill_round_rect(cv, x-r, y-r, 2*r, 2*r, r, color);
}

void fdk_canvas_draw_ring(fdk_canvas *cv, double x, double y, double r,
                          double stroke, fdk_color color)
{
    if (r > 0) {
        double outer = r + .5*stroke;
        fdk_canvas_draw_round_rect(cv, x-outer, y-outer, 2*outer, 2*outer,
                                   outer, stroke, color);
    }
}

static void set_clip(fdk_canvas *cv, fdk_rect r)
{
    cv->clip_x = r.x;
    cv->clip_y = r.y;
    cv->clip_w = r.w;
    cv->clip_h = r.h;
}

int fdk__clip_depth(const fdk_canvas *cv)
{
    return cv->effects ? cv->effects->depth : 0;
}

void fdk__clip_limit(fdk_canvas *cv)
{
    effects *e = cv->effects;
    if (e && e->depth) {
        fdk_rect r = e->stack[e->depth-1].bounds;
        set_clip(cv, bounds(cv, (fdk_round_box){r.x,r.y,r.w,r.h,{0}}));
    }
}

bool fdk_canvas_push_clip(fdk_canvas *cv, fdk_round_box box)
{
    if (cv && cv->rec) {
        fdk_rec_item it;
        memset(&it, 0, sizeof it);
        it.u.box.box = box;
        (void)fdk__record(cv, FDK_REC_PUSH_CLIP, &it);
    }
    if (!cv || !normalize(&box))
        return false;
    effects *e = state(cv);
    if (!e || e->depth == 16)
        return false;
    bool transformed = !fdk__ctm_identity(cv);
    fdk_rect r = transformed ? fdk__xform_box_area(cv, box) : bounds(cv, box);
    clip_layer layer = {box, {cv->clip_x,cv->clip_y,cv->clip_w,cv->clip_h},
                        r, NULL, NULL, cv->layer_n};
    if (r.w && (transformed || box.radius[0] || box.radius[1]
        || box.radius[2] || box.radius[3]
        || floor(box.x) != box.x || floor(box.y) != box.y
        || floor(box.w) != box.w || floor(box.h) != box.h)) {
        layer.saved = fdk__mem_alloc((size_t)r.w*r.h, sizeof(fdk_color));
        if (!layer.saved)
            return false;
        if (transformed) {
            layer.mask = fdk__xform_clip_mask(cv, box, r);
            if (!layer.mask) {
                free(layer.saved);
                fdk__set_error("push_clip: out of memory");
                return false;
            }
        }
        for (int y = 0; y < r.h; y++)
            memcpy(layer.saved + (size_t)y*r.w,
                   cv->pixels + (size_t)(r.y+y)*(cv->stride/4)+r.x,
                   (size_t)r.w*sizeof(fdk_color));
    }
    e->stack[e->depth++] = layer;
    set_clip(cv, r);
    return true;
}

static fdk_color mask_mix(fdk_color old, fdk_color now, double a)
{
    double left = (1-a)*fdk_color_a(old), right = a*fdk_color_a(now);
    double sum = left + right;
    if (sum < .5)
        return 0;
    fdk_color result = (unsigned)(sum+.5) << 24;
    for (int i = 0; i < 24; i += 8) {
        double v = left*((old >> i)&255) + right*((now >> i)&255);
        result |= (unsigned)(v/sum+.5) << i;
    }
    return result;
}

bool fdk_canvas_pop_clip(fdk_canvas *cv)
{
    FDK_REC(cv, FDK_REC_POP_CLIP, i, 0);
    if (!cv || !cv->effects || !cv->effects->depth)
        return false;
    if (cv->effects->stack[cv->effects->depth - 1].layers != cv->layer_n) {
        fdk__set_error("pop_clip: a layer opened after this clip group "
                       "is still open");
        return false;
    }
    clip_layer layer = cv->effects->stack[--cv->effects->depth];
    fdk_rect r = layer.bounds;
    if (layer.saved) {
        for (int y = 0; y < r.h; y++) {
            fdk_color *row = cv->pixels + (size_t)(r.y+y)*(cv->stride/4)+r.x;
            for (int x = 0; x < r.w; x++) {
                fdk_color old = layer.saved[(size_t)y*r.w+x];
                if (row[x] == old)
                    continue;
                double a = layer.mask
                    ? layer.mask[(size_t)y*r.w+x]/255.
                    : coverage(&layer.shape,r.x+x,r.y+y);
                row[x] = mask_mix(old, row[x], a);
            }
        }
        free(layer.saved);
        free(layer.mask);
    }
    set_clip(cv, layer.previous);
    return true;
}

/* Straight, encoded ARGB at the public canvas boundary. The compositor
 * weights each linear channel by alpha before interpolation and over. */
static effects *tables(fdk_canvas *cv)
{
    effects *e = state(cv);
    if (!e || e->tables_ready)
        return e;
    for (int i = 0; i < 256; i++) {
        double x = i / 255.;
        e->linear[i] = x <= .04045 ? x/12.92 : pow((x+.055)/1.055, 2.4);
    }
    for (int i = 0; i <= 4096; i++) {
        double x = i / 4096.;
        double s = x <= .0031308 ? 12.92*x : 1.055*pow(x, 1/2.4)-.055;
        e->srgb[i] = (uint8_t)(s*255+.5);
    }
    e->tables_ready = true;
    return e;
}

static fdk_color over(effects *e, fdk_color dst, fdk_color a, fdk_color b,
                      double t, double amount)
{
    double wa = fdk_color_a(a)*(1-t)*amount;
    double wb = fdk_color_a(b)*t*amount;
    if (wa+wb <= 0)
        return dst;
    double wd = fdk_color_a(dst)*(1-(wa+wb)/255);
    double sum = wa+wb+wd;
    if (sum < .5)
        return 0;
    fdk_color out = (unsigned)(sum+.5) << 24;
    for (int k = 0; k <= 16; k += 8) {
        double v = e->linear[(a >> k)&255]*wa + e->linear[(b >> k)&255]*wb
                   + e->linear[(dst >> k)&255]*wd;
        unsigned level = (unsigned)(4096*v/sum+.5);
        out |= (unsigned)e->srgb[level] << k;
    }
    return out;
}

/* the gradient colour at t (premultiplied linear light, encoded back)
 * as a straight source pixel whose alpha is the coverage */
fdk_color fdk__gradient_source(fdk_canvas *cv, fdk_color from, fdk_color to,
                               double t, double amount)
{
    effects *e = tables(cv);
    if (!e)
        return 0;
    double wa = fdk_color_a(from) * (1 - t) * amount;
    double wb = fdk_color_a(to) * t * amount;
    if (wa + wb <= 0)
        return 0;
    fdk_color out = (unsigned)(wa + wb + .5) << 24;
    for (int k = 0; k <= 16; k += 8) {
        double v = (e->linear[(from >> k) & 255] * wa +
                    e->linear[(to >> k) & 255] * wb) / (wa + wb);
        out |= (unsigned)e->srgb[(unsigned)(4096 * v + .5)] << k;
    }
    return out;
}

fdk_color fdk__gradient_over(fdk_canvas *cv, fdk_color dst, fdk_color from,
                             fdk_color to, double t, double amount)
{
    effects *e = tables(cv);
    if (!e)
        return dst;
    if (fdk__compositing(cv))
        return fdk__composite_pixel(cv, dst,
                                    fdk__gradient_source(cv, from, to, t, amount));
    return over(e, dst, from, to, t, amount);
}

/* The blend of a gradient's or a shadow's edge at (x, y): the colour of
 * the gradient at t, linear-light blended onto the pixel with the
 * coverage `amount` (fdk__gradient_over). A 16-bit canvas gets it
 * written onto its samples directly (canvas16.c: the same blend at 16
 * bits, or the source through the operator), and `dst` is returned as
 * it is — the rasterizer's pixel is not the one that changed. */
fdk_color fdk__gradient_over_at(fdk_canvas *cv, fdk_color *dst, int x, int y,
                                fdk_color from, fdk_color to, double t,
                                double amount)
{
    effects *e = tables(cv);
    if (!e)
        return dst ? *dst : 0;
    if (cv->deep) {
        fdk__deep_gradient_edge(cv, x, y,
                                fdk__gradient_source(cv, from, to, t, 1.0),
                                amount);
        return dst ? *dst : 0;
    }
    return fdk__gradient_over(cv, dst ? *dst : 0, from, to, t, amount);
}

void fdk_canvas_gradient(fdk_canvas *cv, fdk_round_box b, fdk_gradient g)
{
    if (cv && cv->rec) {
        fdk_rec_item it;
        memset(&it, 0, sizeof it);
        it.u.box.box = b;
        it.u.box.grad = g;
        (void)fdk__record(cv, FDK_REC_GRADIENT, &it);
    }
    if (!cv || !normalize(&b))
        return;
    if (!fdk__ctm_identity(cv) &&
        !(fdk__shift_doubles(cv, &b.x, &b.y) && fdk__shift_doubles(cv, &g.x0, &g.y0) &&
          fdk__shift_doubles(cv, &g.x1, &g.y1))) {
        fdk__xform_gradient(cv, b, g);
        return;
    }
    fdk_rect r = bounds(cv,b);
    double dx = g.x1-g.x0, dy = g.y1-g.y0, length2 = dx*dx+dy*dy;
    if (!r.w || !isfinite(length2) || length2 <= 0)
        return;
    effects *e = tables(cv);
    if (!e)
        return;
    mask *m = cached(cv,b,0,0);
    int ox = (int)floor(b.x), oy = (int)floor(b.y);
    /* Opaque stops: the gradient's colour at t does not depend on the
     * coverage (the interpolation of the two colours in linear light,
     * encoded per pixel); a fully covered pixel takes it as it is, an
     * edge pixel blends it with its coverage as the alpha. Translucent
     * stops keep the general path. */
    bool opaque = fdk_color_a(g.from) == 255 && fdk_color_a(g.to) == 255;
    double lf[3], lt[3];
    if (opaque)
        for (int k = 0; k < 3; k++) {
            lf[k] = e->linear[(g.from >> (16 - 8 * k)) & 255];
            lt[k] = e->linear[(g.to >> (16 - 8 * k)) & 255];
        }
    const fdk_grad_kernel kernel = { e->srgb, lf, lt, g.x0, g.y0, dx, dy, length2, g.radial };
    bool spans = opaque && !fdk__compositing(cv);
    for (int y = r.y; y < r.y+r.h; y++) {
        fdk_color *row = cv->pixels+(size_t)y*(cv->stride/4);
        /* alpha[x] is the mask's coverage of (x, y) */
        const uint8_t *alpha = m ? m->alpha+(size_t)(y-oy)*m->w-ox : NULL;
        int x = r.x;
        while (x < r.x+r.w) {
            double amount = m ? alpha[x]/255. : coverage(&b,x,y);
            if (spans && amount >= 1) {
                /* the run of fully covered pixels from here through the
                 * kernel; a pixel of the rim (or a translucent stop, a
                 * compositing layer, a 16-bit canvas's edge) blends */
                int end = r.x+r.w, n = 1;
                if (m)
                    while (x+n < end && alpha[x+n] == 255)
                        n++;
                else
                    n = end-x;
                fdk__gradient_span(row+x, n, x, y, &kernel);
                x += n;
                continue;
            }
            if (spans) {
                double u = x+.5-g.x0, v = y+.5-g.y0;
                double t = g.radial ? sqrt((u*u+v*v)/length2) : (u*dx+v*dy)/length2;
                t = fmin(1, fmax(0, t));
                fdk_color c = 0xFF000000u;
                for (int k = 0; k < 3; k++) {
                    double w = lf[k]*(1-t)+lt[k]*t;
                    c |= (unsigned)e->srgb[(unsigned)(4096*w+.5)] << (16 - 8 * k);
                }
                if (cv->deep)
                    fdk__deep_gradient_edge(cv, x, y, c, amount);
                else
                    row[x] = over(e, row[x], c, c, 0, amount);
                x++;
                continue;
            }
            {
                double u = x+.5-g.x0, v = y+.5-g.y0;
                double t = g.radial ? sqrt((u*u+v*v)/length2) : (u*dx+v*dy)/length2;
                t = fmin(1, fmax(0, t));
                row[x] = fdk__gradient_over_at(cv, &row[x], x, y, g.from, g.to, t, amount);
            }
            x++;
        }
    }
    if (cv->deep)
        fdk__deep_view_dirty(cv, r.x, r.y, r.w, r.h);
    fdk__canvas_damage(cv,r.x,r.y,r.w,r.h);
}

bool fdk_canvas_shadow(fdk_canvas *cv, fdk_round_box b, int dx, int dy,
                       int blur, bool inner, fdk_color color)
{
    if (cv && cv->rec) {
        fdk_rec_item it;
        memset(&it, 0, sizeof it);
        it.u.box.box = b;
        it.u.box.color = color;
        it.u.box.shadow.dx = dx;
        it.u.box.shadow.dy = dy;
        it.u.box.shadow.blur = blur;
        it.u.box.shadow.inner = inner;
        (void)fdk__record(cv, FDK_REC_SHADOW, &it);
    }
    if (!cv || !normalize(&b) || blur < 0 || blur > 128)
        return false;
    if (!fdk__ctm_identity(cv) && !fdk__shift_doubles(cv, &b.x, &b.y))
        return fdk__xform_shadow(cv, b, dx, dy, blur, inner, color);
    fdk_round_box shifted = b;
    shifted.x += (double)dx-blur;
    shifted.y += (double)dy-blur;
    shifted.w += 2*blur;
    shifted.h += 2*blur;
    fdk_rect r = bounds(cv, inner ? b : shifted);
    if (!r.w)
        return true;
    effects *e = tables(cv);
    mask *m = cached(cv,b,0,blur);
    if (!e || !m)
        return false;
    double ox = floor(shifted.x), oy = floor(shifted.y);
    for (int y = r.y; y < r.y+r.h; y++) {
        fdk_color *row = cv->pixels+(size_t)y*(cv->stride/4);
        for (int x = r.x; x < r.x+r.w; x++) {
            double amount = 0;
            if (x >= ox && y >= oy && x < ox+m->w && y < oy+m->h)
                amount = m->alpha[(size_t)(y-oy)*m->w+(size_t)(x-ox)]/255.;
            if (inner)
                amount = (1-amount)*coverage(&b,x,y);
            if (amount > 0)
                row[x] = fdk__gradient_over_at(cv, &row[x], x, y, color, color, 0,
                                               amount);
        }
    }
    if (cv->deep)
        fdk__deep_view_dirty(cv, r.x, r.y, r.w, r.h);
    fdk__canvas_damage(cv,r.x,r.y,r.w,r.h);
    return true;
}
