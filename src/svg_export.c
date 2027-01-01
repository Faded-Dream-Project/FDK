/*
 * svg_export.c — a record as an SVG document: the vector export.
 *
 * fdk_record_export_svg writes what a canvas recorded — the shapes,
 * paths with their stroke styles, gradients, images, text, the
 * transform, the clip, masks, layers with their compositing — as SVG
 * 1.1 that other programs draw as FDK drew the record. The commands
 * become elements in their order. A change of the transform, a clip,
 * a mask or a layer opens a group (<g>) carrying it, nested as the
 * canvas's state was: a restore, a clip's or a mask's pop and a
 * layer's pop close the groups opened since. The opacity and the blend
 * mode are per paint (fill-opacity, stroke-opacity, mix-blend-mode), as
 * the canvas applies them to every pixel it draws.
 *
 * Images are embedded as PNG data (FDK's encoder); text names the
 * font's family, style and weight, its pixel height and the baseline,
 * where FDK puts the pen. A shadow is a Gaussian filter: FDK's three
 * box passes of radius r have the standard deviation sqrt(r^2 + r).
 * Gradients are defined in the user space of the group that uses them,
 * and the document asks for linear sRGB colour interpolation
 * (color-interpolation), the space FDK interpolates and composites in;
 * a renderer without the property (cairo, FDK's icon renderer) draws
 * the gradients in sRGB and the mid-tones differ. What SVG cannot say:
 * FDK interpolates gradient stops in premultiplied linear sRGB, so a
 * gradient whose stops differ in colour and alpha still differs; a
 * Porter-Duff blend mode (clear, copy, in, out, atop, xor) has no SVG
 * equivalent and is named in a data-fdk-blend attribute while the
 * element blends normally; a clear, which ignores the clip and the
 * transform, ends every open group and opens them again after it (a
 * layer is drawn as two groups with one compositing each).
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- a growing byte string -------------------------------------------- */
typedef struct {
    char *p;
    size_t n, cap;
    bool fail;
} sb;

static void sb_write(sb *s, const char *text, size_t n)
{
    if (s->fail || !n)
        return;
    if (s->n + n + 1 > s->cap) {
        size_t cap = s->cap ? s->cap : 1024;
        while (cap < s->n + n + 1)
            cap *= 2;
        char *p = realloc(s->p, cap);
        if (!p) {
            s->fail = true;
            return;
        }
        s->p = p;
        s->cap = cap;
    }
    memcpy(s->p + s->n, text, n);
    s->n += n;
    s->p[s->n] = 0;
}

static void sb_puts(sb *s, const char *text)
{
    sb_write(s, text, strlen(text));
}

static void sb_fmt(sb *s, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) {
        s->fail = true;
        return;
    }
    sb_write(s, tmp, (size_t)n < sizeof tmp ? (size_t)n : sizeof tmp - 1);
}

static void sb_free(sb *s)
{
    free(s->p);
    s->p = NULL;
    s->n = s->cap = 0;
}

/* a coordinate or a length: six significant digits */
static void num(sb *s, double v)
{
    if (!isfinite(v) || fabs(v) < 1e-6)
        v = 0;
    char tmp[40];
    snprintf(tmp, sizeof tmp, "%.6g", v);
    sb_puts(s, tmp);
}

static void matrix_attr(sb *s, const char *name, fdk_matrix m)
{
    sb_fmt(s, " %s=\"matrix(", name);
    num(s, m.a);
    sb_puts(s, " ");
    num(s, m.b);
    sb_puts(s, " ");
    num(s, m.c);
    sb_puts(s, " ");
    num(s, m.d);
    sb_puts(s, " ");
    num(s, m.e);
    sb_puts(s, " ");
    num(s, m.f);
    sb_puts(s, ")\"");
}

/* ---- colours, blend modes --------------------------------------------- */

/* "rgb(r,g,b)" and, when the colour's alpha or the canvas opacity makes
 * the paint translucent, the paint's opacity attribute */
static void paint(sb *s, const char *attr, fdk_color c, double opacity)
{
    sb_fmt(s, " %s=\"rgb(%u,%u,%u)\"", attr, (unsigned)((c >> 16) & 255), (unsigned)((c >> 8) & 255),
           (unsigned)(c & 255));
    double a = fdk_color_a(c) / 255.0 * opacity;
    if (a < 0.9999)
        sb_fmt(s, " %s-opacity=\"%.4f\"", attr, a > 0 ? a : 0);
}

static const char *blend_css(fdk_blend_mode mode)
{
    switch (mode) {
    case FDK_BLEND_MULTIPLY: return "multiply";
    case FDK_BLEND_SCREEN: return "screen";
    case FDK_BLEND_OVERLAY: return "overlay";
    case FDK_BLEND_DARKEN: return "darken";
    case FDK_BLEND_LIGHTEN: return "lighten";
    case FDK_BLEND_COLOR_DODGE: return "color-dodge";
    case FDK_BLEND_COLOR_BURN: return "color-burn";
    case FDK_BLEND_HARD_LIGHT: return "hard-light";
    case FDK_BLEND_SOFT_LIGHT: return "soft-light";
    case FDK_BLEND_DIFFERENCE: return "difference";
    case FDK_BLEND_EXCLUSION: return "exclusion";
    case FDK_BLEND_PLUS: return "plus-lighter";
    case FDK_BLEND_HUE: return "hue";
    case FDK_BLEND_SATURATION: return "saturation";
    case FDK_BLEND_COLOR: return "color";
    case FDK_BLEND_LUMINOSITY: return "luminosity";
    default: return NULL;
    }
}

static const char *blend_porter_duff(fdk_blend_mode mode)
{
    switch (mode) {
    case FDK_BLEND_CLEAR: return "clear";
    case FDK_BLEND_SOURCE: return "copy";
    case FDK_BLEND_DESTINATION: return "destination";
    case FDK_BLEND_DESTINATION_OVER: return "destination-over";
    case FDK_BLEND_SOURCE_IN: return "source-in";
    case FDK_BLEND_DESTINATION_IN: return "destination-in";
    case FDK_BLEND_SOURCE_OUT: return "source-out";
    case FDK_BLEND_DESTINATION_OUT: return "destination-out";
    case FDK_BLEND_SOURCE_ATOP: return "source-atop";
    case FDK_BLEND_DESTINATION_ATOP: return "destination-atop";
    case FDK_BLEND_XOR: return "xor";
    default: return NULL;
    }
}

static void blend_attr(sb *s, fdk_blend_mode mode)
{
    const char *css = blend_css(mode), *pd = blend_porter_duff(mode);
    if (css)
        sb_fmt(s, " style=\"mix-blend-mode:%s\"", css);
    else if (pd)
        sb_fmt(s, " data-fdk-blend=\"%s\"", pd);
}

static double opacity_number(double v)
{
    return isfinite(v) && v > 0 ? (v < 1 ? v : 1) : 0;
}

/* ---- text and paths ---------------------------------------------------- */

static void esc_text(sb *s, const char *text, int len)
{
    for (int i = 0; i < len; i++) {
        switch (text[i]) {
        case '&': sb_puts(s, "&amp;"); break;
        case '<': sb_puts(s, "&lt;"); break;
        case '>': sb_puts(s, "&gt;"); break;
        default: sb_write(s, text + i, 1);
        }
    }
}

static void esc_attr(sb *s, const char *text)
{
    for (; *text; text++) {
        switch (*text) {
        case '&': sb_puts(s, "&amp;"); break;
        case '<': sb_puts(s, "&lt;"); break;
        case '>': sb_puts(s, "&gt;"); break;
        case '"': sb_puts(s, "&quot;"); break;
        default: sb_write(s, text, 1);
        }
    }
}

static void point(sb *s, double x, double y)
{
    sb_puts(s, " ");
    num(s, x);
    sb_puts(s, " ");
    num(s, y);
}

/* the path data of a path: M, L, Q, C and Z in SVG syntax */
static void path_d(sb *s, const fdk_path *p)
{
    int n = fdk_path_command_count(p);
    double pt[6];
    for (int i = 0; i < n; i++) {
        int kind;
        fdk__path_command(p, i, &kind, pt);
        switch (kind) {
        case 0:
            sb_puts(s, "M");
            point(s, pt[0], pt[1]);
            break;
        case 1:
            sb_puts(s, "L");
            point(s, pt[0], pt[1]);
            break;
        case 2:
            sb_puts(s, "Q");
            point(s, pt[0], pt[1]);
            point(s, pt[2], pt[3]);
            break;
        case 3:
            sb_puts(s, "C");
            point(s, pt[0], pt[1]);
            point(s, pt[2], pt[3]);
            point(s, pt[4], pt[5]);
            break;
        default: sb_puts(s, "Z");
        }
    }
}

/* a rounded box as path data (the radii clamped as the canvas clamps
 * them); false on allocation failure */
static bool box_d(sb *s, fdk_round_box box)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return false;
    bool ok = fdk__path_round_box(p, box);
    if (ok)
        path_d(s, p);
    fdk_path_destroy(p);
    return ok;
}

static void base64(sb *s, const unsigned char *data, size_t n)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        size_t left = n - i;
        unsigned v = (unsigned)data[i] << 16;
        if (left > 1)
            v |= (unsigned)data[i + 1] << 8;
        if (left > 2)
            v |= data[i + 2];
        char chunk[4] = { digits[(v >> 18) & 63], digits[(v >> 12) & 63],
                          left > 1 ? digits[(v >> 6) & 63] : '=',
                          left > 2 ? digits[v & 63] : '=' };
        sb_write(s, chunk, 4);
    }
}

/* ---- the export -------------------------------------------------------- */

typedef enum { FR_SAVE, FR_GROUP, FR_CLIP, FR_MASK, FR_LAYER } frame_kind;

typedef struct {
    frame_kind kind;
    fdk_matrix ctm;       /* user -> canvas pixels for the frame's children */
    fdk_blend_mode blend; /* the state a save frame restores */
    double opacity;
    char *tag;            /* a group's opening tag (owned) */
    fdk_composite comp;   /* a layer's compositing, known at its pop */
    bool has_comp;
    int mask_id;          /* the <mask> of a layer's mask image */
    sb buf;               /* what the frame holds; goes to its parent when closed */
    bool open;
} frame;

typedef struct {
    sb defs, body;
    frame *stack;
    int depth, cap;
    fdk_blend_mode blend;
    double opacity;
    int next_id;
    int width, height;
    bool fail;
} exporter;

static bool x_push(exporter *x, frame_kind kind, fdk_matrix ctm, char *tag)
{
    if (x->depth == x->cap) {
        int cap = x->cap ? x->cap * 2 : 32;
        frame *grown = realloc(x->stack, (size_t)cap * sizeof *grown);
        if (!grown) {
            free(tag);
            x->fail = true;
            return false;
        }
        x->stack = grown;
        x->cap = cap;
    }
    frame *f = &x->stack[x->depth++];
    memset(f, 0, sizeof *f);
    f->kind = kind;
    f->ctm = ctm;
    f->blend = x->blend;
    f->opacity = x->opacity;
    f->tag = tag;
    f->open = kind != FR_SAVE;
    return true;
}

/* where drawing goes now: the innermost frame's buffer */
static sb *current(exporter *x)
{
    return x->depth ? &x->stack[x->depth - 1].buf : &x->body;
}

/* close the innermost frame: its buffer goes into its parent between
 * its tags (a layer's compositing attributes are written now) */
static void x_close_top(exporter *x)
{
    if (!x->depth)
        return;
    frame *f = &x->stack[x->depth - 1];
    sb *parent = x->depth > 1 ? &x->stack[x->depth - 2].buf : &x->body;
    if (f->open) {
        /* the tag is "<g" + attributes + ">": a layer's compositing
         * attributes go in before the ">" */
        size_t n = strlen(f->tag);
        if (n && f->tag[n - 1] == '\n')
            n--;
        sb_puts(parent, "<g");
        if (n > 3)
            sb_write(parent, f->tag + 2, n - 3);
        if (f->kind == FR_LAYER && f->has_comp) {
            if (opacity_number(f->comp.opacity) < 0.9999)
                sb_fmt(parent, " opacity=\"%.4f\"", opacity_number(f->comp.opacity));
            if (f->comp.blend != FDK_BLEND_SOURCE_OVER)
                blend_attr(parent, f->comp.blend);
            if (f->comp.mask)
                sb_fmt(parent, " mask=\"url(#m%d)\"", f->mask_id);
        }
        sb_puts(parent, ">");
    }
    sb_write(parent, f->buf.p, f->buf.n);
    if (f->open)
        sb_puts(parent, "</g>\n");
    sb_free(&f->buf);
    free(f->tag);
    x->depth--;
}

static void x_close_all(exporter *x)
{
    while (x->depth)
        x_close_top(x);
}

/* close frames until the innermost is of a kind (or a save, which is
 * never crossed by a clip's, a mask's or a layer's pop when the record
 * is balanced) */
static void x_close_until(exporter *x, frame_kind kind)
{
    while (x->depth && x->stack[x->depth - 1].kind != kind && x->stack[x->depth - 1].kind != FR_SAVE)
        x_close_top(x);
}

static fdk_matrix top_ctm(exporter *x)
{
    return x->depth ? x->stack[x->depth - 1].ctm : fdk_matrix_identity();
}

/* open a group for a new user space; `extra` holds the attributes that
 * follow the transform (a clip path, a mask). A collapsed parent space
 * hides the group: nothing drawn in it can show. */
static void open_space(exporter *x, fdk_matrix ctm, const sb *extra)
{
    fdk_matrix inv, rel;
    bool ok = fdk_matrix_invert(top_ctm(x), &inv);
    if (ok)
        rel = fdk_matrix_multiply(inv, ctm);
    sb tag = { 0 };
    sb_puts(&tag, "<g");
    if (ok && !fdk_matrix_is_identity(rel))
        matrix_attr(&tag, "transform", rel);
    if (extra)
        sb_write(&tag, extra->p, extra->n);
    if (!ok)
        sb_puts(&tag, " display=\"none\"");
    sb_puts(&tag, ">\n");
    (void)x_push(x, FR_GROUP, ctm, tag.p);
}

/* the canvas rectangle in user space: the bounding box of the mapped
 * corners (false when the space is collapsed) */
static bool canvas_in_user(fdk_matrix ctm, int width, int height, double *x, double *y, double *w,
                           double *h)
{
    fdk_matrix inv;
    if (!fdk_matrix_invert(ctm, &inv))
        return false;
    double xs[4] = { 0, width, width, 0 }, ys[4] = { 0, 0, height, height };
    double x0 = HUGE_VAL, y0 = HUGE_VAL, x1 = -HUGE_VAL, y1 = -HUGE_VAL;
    for (int i = 0; i < 4; i++) {
        fdk_matrix_transform_point(inv, &xs[i], &ys[i]);
        if (xs[i] < x0) x0 = xs[i];
        if (xs[i] > x1) x1 = xs[i];
        if (ys[i] < y0) y0 = ys[i];
        if (ys[i] > y1) y1 = ys[i];
    }
    *x = x0;
    *y = y0;
    *w = x1 - x0;
    *h = y1 - y0;
    return true;
}

/* a clip rectangle in canvas pixels as a clip path in the user space
 * `ctm`; the group attribute is appended to `extra`. A width or height
 * at or below zero is the whole canvas. */
static void clip_attr(exporter *x, fdk_matrix ctm, int cx, int cy, int cw, int ch, sb *extra)
{
    if (cw <= 0 || ch <= 0) {
        cx = cy = 0;
        cw = x->width;
        ch = x->height;
    }
    int id = ++x->next_id;
    sb_fmt(extra, " clip-path=\"url(#c%d)\"", id);
    sb_fmt(&x->defs, "<clipPath id=\"c%d\">", id);
    fdk_matrix inv;
    if (fdk_matrix_invert(ctm, &inv)) {
        double xs[4] = { cx, cx + cw, cx + cw, cx }, ys[4] = { cy, cy, cy + ch, cy + ch };
        sb_puts(&x->defs, "<path d=\"");
        for (int i = 0; i < 4; i++) {
            fdk_matrix_transform_point(inv, &xs[i], &ys[i]);
            sb_puts(&x->defs, i ? "L" : "M");
            point(&x->defs, xs[i], ys[i]);
        }
        sb_puts(&x->defs, "Z\"/>\n");
    } else {
        sb_puts(&x->defs, "<path d=\"\"/>\n");
    }
    sb_puts(&x->defs, "</clipPath>\n");
}

static void draw_style(exporter *x, sb *out)
{
    if (x->blend != FDK_BLEND_SOURCE_OVER)
        blend_attr(out, x->blend);
}

/* an image of the record as a data URL */
static void image_href(sb *out, const fdk_image *img)
{
    unsigned char *png = NULL;
    size_t n = fdk_png_encode(img, &png);
    if (!n || !png) {
        sb_puts(out, "\"\"");
        free(png);
        return;
    }
    sb_puts(out, "data:image/png;base64,");
    base64(out, png, n);
    sb_puts(out, "\"");
    free(png);
}

static void stroke_attrs(sb *out, const fdk_stroke_style *st)
{
    static const char *const caps[] = { "butt", "round", "square" };
    static const char *const joins[] = { "miter", "round", "bevel" };
    sb_puts(out, " stroke-width=\"");
    num(out, st->width);
    sb_puts(out, "\"");
    if (st->cap != FDK_CAP_BUTT)
        sb_fmt(out, " stroke-linecap=\"%s\"", caps[st->cap]);
    if (st->join != FDK_JOIN_MITER)
        sb_fmt(out, " stroke-linejoin=\"%s\"", joins[st->join]);
    if (st->miter_limit != 4.0) {
        sb_puts(out, " stroke-miterlimit=\"");
        num(out, st->miter_limit);
        sb_puts(out, "\"");
    }
    bool dashed = false;
    for (int i = 0; i < st->dash_count; i++)
        if (st->dash && st->dash[i] != 0)
            dashed = true;
    if (dashed && st->dash && st->dash_count > 0) {
        sb_puts(out, " stroke-dasharray=\"");
        for (int i = 0; i < st->dash_count; i++) {
            if (i)
                sb_puts(out, " ");
            num(out, st->dash[i] > 0 ? st->dash[i] : 0);
        }
        sb_puts(out, "\"");
        if (st->dash_offset != 0) {
            sb_puts(out, " stroke-dashoffset=\"");
            num(out, st->dash_offset);
            sb_puts(out, "\"");
        }
    }
}

static bool export_items(exporter *x, const fdk_record *rec)
{
    for (int i = 0; i < rec->n && !x->fail; i++) {
        const fdk_rec_item *it = &rec->items[i];
        sb extra = { 0 };
        sb *out;
        switch (it->cmd) {
        case FDK_REC_CLEAR:
            /* ignores the clip and the transform: out of every group */
            if (x->depth) {
                int depth = x->depth;
                frame *keep = malloc((size_t)depth * sizeof *keep);
                if (!keep) {
                    x->fail = true;
                    break;
                }
                memcpy(keep, x->stack, (size_t)depth * sizeof *keep);
                for (int k = 0; k < depth; k++)
                    keep[k].tag = keep[k].tag ? strdup(keep[k].tag) : NULL;
                fdk_blend_mode blend = x->blend;
                double opacity = x->opacity;
                x_close_all(x);
                sb_fmt(&x->body, "<rect width=\"%d\" height=\"%d\"", x->width, x->height);
                paint(&x->body, "fill", it->u.color, 1.0);
                draw_style(x, &x->body);
                sb_puts(&x->body, " data-fdk-clear=\"true\"/>\n");
                for (int k = 0; k < depth; k++) {
                    x_push(x, keep[k].kind, keep[k].ctm, keep[k].tag);
                    keep[k].tag = NULL;
                    if (x->fail)
                        break;
                }
                x->blend = blend;
                x->opacity = opacity;
                for (int k = 0; k < depth; k++)
                    free(keep[k].tag);
                free(keep);
            } else {
                sb_fmt(&x->body, "<rect width=\"%d\" height=\"%d\"", x->width, x->height);
                paint(&x->body, "fill", it->u.color, 1.0);
                draw_style(x, &x->body);
                sb_puts(&x->body, " data-fdk-clear=\"true\"/>\n");
            }
            break;
        case FDK_REC_FILL_RECT:
            out = current(x);
            sb_fmt(out, "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\"", it->u.rect.x, it->u.rect.y,
                   it->u.rect.w, it->u.rect.h);
            paint(out, "fill", it->u.rect.color, x->opacity);
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_DRAW_RECT: {
            /* the one-pixel outline runs through the centres of its pixels */
            out = current(x);
            double x0 = it->u.rect.x + 0.5, y0 = it->u.rect.y + 0.5;
            double x1 = it->u.rect.x + it->u.rect.w - 0.5, y1 = it->u.rect.y + it->u.rect.h - 0.5;
            sb_puts(out, "<path d=\"M");
            num(out, x0);
            sb_puts(out, " ");
            num(out, y0);
            sb_puts(out, "H");
            num(out, x1);
            sb_puts(out, "V");
            num(out, y1);
            sb_puts(out, "H");
            num(out, x0);
            sb_puts(out, "Z\" fill=\"none\" stroke-width=\"1\"");
            paint(out, "stroke", it->u.rect.color, x->opacity);
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        }
        case FDK_REC_DRAW_LINE:
            out = current(x);
            sb_puts(out, "<path d=\"M");
            num(out, it->u.line.x0 + 0.5);
            sb_puts(out, " ");
            num(out, it->u.line.y0 + 0.5);
            sb_puts(out, "L");
            num(out, it->u.line.x1 + 0.5);
            sb_puts(out, " ");
            num(out, it->u.line.y1 + 0.5);
            sb_puts(out, "\" fill=\"none\" stroke-width=\"1\"");
            paint(out, "stroke", it->u.line.color, x->opacity);
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_STROKE_LINE:
            out = current(x);
            sb_puts(out, "<path d=\"M");
            num(out, it->u.line.x0);
            sb_puts(out, " ");
            num(out, it->u.line.y0);
            sb_puts(out, "L");
            num(out, it->u.line.x1);
            sb_puts(out, " ");
            num(out, it->u.line.y1);
            sb_puts(out, "\" fill=\"none\" stroke-linecap=\"round\"");
            paint(out, "stroke", it->u.line.color, x->opacity);
            sb_puts(out, " stroke-width=\"");
            num(out, it->u.line.width);
            sb_puts(out, "\"");
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_DRAW_CIRCLE:
        case FDK_REC_FILL_CIRCLE:
            out = current(x);
            sb_fmt(out, "<circle cx=\"%d\" cy=\"%d\" r=\"%d\"", it->u.rect.x, it->u.rect.y, it->u.rect.w);
            if (it->cmd == FDK_REC_FILL_CIRCLE) {
                paint(out, "fill", it->u.rect.color, x->opacity);
            } else {
                sb_puts(out, " fill=\"none\" stroke-width=\"1\"");
                paint(out, "stroke", it->u.rect.color, x->opacity);
            }
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_SET_CLIP:
            clip_attr(x, top_ctm(x), it->u.rect.x, it->u.rect.y, it->u.rect.w, it->u.rect.h, &extra);
            open_space(x, top_ctm(x), &extra);
            break;
        case FDK_REC_FILL_PATH:
            out = current(x);
            sb_puts(out, "<path d=\"");
            path_d(out, it->u.path.path);
            sb_puts(out, "\"");
            paint(out, "fill", it->u.path.color, x->opacity);
            if (it->u.path.rule == FDK_FILL_EVEN_ODD)
                sb_puts(out, " fill-rule=\"evenodd\"");
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_STROKE_PATH:
            out = current(x);
            sb_puts(out, "<path d=\"");
            path_d(out, it->u.path.path);
            sb_puts(out, "\" fill=\"none\"");
            paint(out, "stroke", it->u.path.color, x->opacity);
            stroke_attrs(out, &it->u.path.style);
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_DRAW_IMAGE:
            out = current(x);
            sb_fmt(out, "<image x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" preserveAspectRatio=\"none\"",
                    it->u.image.x, it->u.image.y, it->u.image.w, it->u.image.h);
            if (opacity_number(x->opacity) < 0.9999)
                sb_fmt(out, " opacity=\"%.4f\"", opacity_number(x->opacity));
            draw_style(x, out);
            sb_puts(out, " xlink:href=\"");
            image_href(out, &it->u.image.img);
            sb_puts(out, "/>\n");
            break;
        case FDK_REC_SET_MATRIX:
            open_space(x, it->u.matrix, NULL);
            break;
        case FDK_REC_TRANSLATE:
            open_space(x, fdk_matrix_multiply(top_ctm(x), fdk_matrix_translation(it->u.pt.x, it->u.pt.y)), NULL);
            break;
        case FDK_REC_SCALE:
            open_space(x, fdk_matrix_multiply(top_ctm(x), fdk_matrix_scaling(it->u.pt.x, it->u.pt.y)), NULL);
            break;
        case FDK_REC_ROTATE:
            open_space(x, fdk_matrix_multiply(top_ctm(x), fdk_matrix_rotation(it->u.d)), NULL);
            break;
        case FDK_REC_TRANSFORM:
            open_space(x, fdk_matrix_multiply(top_ctm(x), it->u.matrix), NULL);
            break;
        case FDK_REC_RESET_MATRIX:
            open_space(x, fdk_matrix_identity(), NULL);
            break;
        case FDK_REC_SAVE:
            (void)x_push(x, FR_SAVE, top_ctm(x), NULL);
            break;
        case FDK_REC_RESTORE:
            x_close_until(x, FR_SAVE);
            if (x->depth) {
                x->blend = x->stack[x->depth - 1].blend;
                x->opacity = x->stack[x->depth - 1].opacity;
                x_close_top(x);
            }
            break;
        case FDK_REC_SET_BLEND:
            x->blend = (fdk_blend_mode)it->u.i;
            break;
        case FDK_REC_SET_OPACITY:
            x->opacity = it->u.d;
            break;
        case FDK_REC_PUSH_LAYER: {
            /* the layer clips to its box, in the user space of the push */
            int id = ++x->next_id;
            /* a box without extent (the mask layers push) clips nothing */
            if (it->u.box.box.w > 0 && it->u.box.box.h > 0) {
                sb_puts(&extra, " clip-path=\"url(#c");
                sb_fmt(&extra, "%d)\"", id);
                sb_fmt(&x->defs, "<clipPath id=\"c%d\"><path d=\"", id);
                bool ok = box_d(&x->defs, it->u.box.box);
                sb_puts(&x->defs, "\"/></clipPath>\n");
                if (!ok)
                    x->fail = true;
            }
            sb tag = { 0 };
            sb_puts(&tag, "<g");
            sb_write(&tag, extra.p, extra.n);
            sb_puts(&tag, ">\n");
            (void)x_push(x, FR_LAYER, top_ctm(x), tag.p);
            break;
        }
        case FDK_REC_POP_LAYER:
        case FDK_REC_POP_LAYER_EX: {
            x_close_until(x, FR_LAYER);
            if (x->depth) {
                frame *f = &x->stack[x->depth - 1];
                f->has_comp = true;
                f->comp = it->cmd == FDK_REC_POP_LAYER_EX ? it->u.comp
                                                          : (fdk_composite)FDK_COMPOSITE_INIT;
                if (f->comp.mask) {
                    /* the mask's pixels in canvas space, placed at the user point
                     * mapped through the transform at the pop */
                    f->mask_id = ++x->next_id;
                    fdk_matrix ctm = f->ctm;
                    double mx = f->comp.mask_x, my = f->comp.mask_y;
                    fdk_matrix_transform_point(ctm, &mx, &my);
                    fdk_matrix inv;
                    bool ok = fdk_matrix_invert(ctm, &inv);
                    sb_fmt(&x->defs, "<mask id=\"m%d\" maskUnits=\"userSpaceOnUse\" x=\"%d\" y=\"%d\" "
                                     "width=\"%d\" height=\"%d\"",
                           f->mask_id, -x->width, -x->height, 3 * x->width, 3 * x->height);
                    sb_puts(&x->defs, ">\n<g");
                    if (ok)
                        matrix_attr(&x->defs, "transform", inv);
                    sb_fmt(&x->defs, "><image x=\"");
                    num(&x->defs, mx);
                    sb_puts(&x->defs, "\" y=\"");
                    num(&x->defs, my);
                    sb_fmt(&x->defs, "\" width=\"%d\" height=\"%d\"", f->comp.mask->w, f->comp.mask->h);
                    int fid = 0;
                    if (f->comp.mask_kind == FDK_MASK_ALPHA) {
                        /* the mask's alpha as luminance */
                        fid = ++x->next_id;
                        sb_fmt(&x->defs, " filter=\"url(#f%d)\"", fid);
                    }
                    sb_puts(&x->defs, " xlink:href=");
                    image_href(&x->defs, f->comp.mask);
                    sb_puts(&x->defs, "/></g></mask>\n");
                    if (fid)
                        sb_fmt(&x->defs, "<filter id=\"f%d\"><feColorMatrix type=\"matrix\" "
                                         "values=\"0 0 0 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1 0\"/></filter>\n",
                               fid);
                }
                x_close_top(x);
            }
            break;
        }
        case FDK_REC_PUSH_MASK: {
            int id = ++x->next_id;
            sb_puts(&extra, " mask=\"url(#m");
            sb_fmt(&extra, "%d)\"", id);
            double bx, by, bw, bh;
            if (!canvas_in_user(top_ctm(x), x->width, x->height, &bx, &by, &bw, &bh)) {
                bx = by = bw = bh = 0;
            }
            sb_fmt(&x->defs, "<mask id=\"m%d\" maskUnits=\"userSpaceOnUse\" x=\"", id);
            num(&x->defs, bx);
            sb_puts(&x->defs, "\" y=\"");
            num(&x->defs, by);
            sb_puts(&x->defs, "\" width=\"");
            num(&x->defs, bw);
            sb_puts(&x->defs, "\" height=\"");
            num(&x->defs, bh);
            sb_puts(&x->defs, "\"><path d=\"");
            path_d(&x->defs, it->u.path.path);
            sb_puts(&x->defs, "\" fill=\"white\"");
            if (it->u.path.rule == FDK_FILL_EVEN_ODD)
                sb_puts(&x->defs, " fill-rule=\"evenodd\"");
            sb_puts(&x->defs, "/></mask>\n");
            open_space(x, top_ctm(x), &extra);
            x->stack[x->depth - 1].kind = FR_MASK;
            break;
        }
        case FDK_REC_POP_MASK:
            x_close_until(x, FR_MASK);
            if (x->depth && x->stack[x->depth - 1].kind == FR_MASK)
                x_close_top(x);
            break;
        case FDK_REC_PUSH_CLIP: {
            int id = ++x->next_id;
            sb_puts(&extra, " clip-path=\"url(#c");
            sb_fmt(&extra, "%d)\"", id);
            sb_fmt(&x->defs, "<clipPath id=\"c%d\"><path d=\"", id);
            /* a box without extent clips everything: an empty path */
            bool ok = it->u.box.box.w > 0 && it->u.box.box.h > 0 && box_d(&x->defs, it->u.box.box);
            sb_puts(&x->defs, "\"/></clipPath>\n");
            if (!ok && it->u.box.box.w > 0 && it->u.box.box.h > 0)
                x->fail = true;
            open_space(x, top_ctm(x), &extra);
            x->stack[x->depth - 1].kind = FR_CLIP;
            break;
        }
        case FDK_REC_POP_CLIP:
            x_close_until(x, FR_CLIP);
            if (x->depth && x->stack[x->depth - 1].kind == FR_CLIP)
                x_close_top(x);
            break;
        case FDK_REC_GRADIENT: {
            const fdk_gradient *g = &it->u.box.grad;
            int id = ++x->next_id;
            if (g->radial) {
                double r = hypot(g->x1 - g->x0, g->y1 - g->y0);
                sb_fmt(&x->defs, "<radialGradient id=\"g%d\" gradientUnits=\"userSpaceOnUse\" cx=\"", id);
                num(&x->defs, g->x0);
                sb_puts(&x->defs, "\" cy=\"");
                num(&x->defs, g->y0);
                sb_puts(&x->defs, "\" r=\"");
                num(&x->defs, r);
                sb_puts(&x->defs, "\">");
            } else {
                sb_fmt(&x->defs, "<linearGradient id=\"g%d\" gradientUnits=\"userSpaceOnUse\" x1=\"", id);
                num(&x->defs, g->x0);
                sb_puts(&x->defs, "\" y1=\"");
                num(&x->defs, g->y0);
                sb_puts(&x->defs, "\" x2=\"");
                num(&x->defs, g->x1);
                sb_puts(&x->defs, "\" y2=\"");
                num(&x->defs, g->y1);
                sb_puts(&x->defs, "\">");
            }
            for (int k = 0; k < 2; k++) {
                fdk_color c = k ? g->to : g->from;
                sb_fmt(&x->defs, "<stop offset=\"%d\" stop-color=\"rgb(%u,%u,%u)\"", k, (unsigned)((c >> 16) & 255),
                       (unsigned)((c >> 8) & 255), (unsigned)(c & 255));
                if (fdk_color_a(c) < 255)
                    sb_fmt(&x->defs, " stop-opacity=\"%.4f\"", fdk_color_a(c) / 255.0);
                sb_puts(&x->defs, "/>");
            }
            sb_puts(&x->defs, g->radial ? "</radialGradient>\n" : "</linearGradient>\n");
            out = current(x);
            if (!(it->u.box.box.w > 0 && it->u.box.box.h > 0))
                break; /* nothing to fill */
            sb_puts(out, "<path d=\"");
            if (!box_d(out, it->u.box.box))
                x->fail = true;
            sb_fmt(out, "\" fill=\"url(#g%d)\"", id);
            if (opacity_number(x->opacity) < 0.9999)
                sb_fmt(out, " fill-opacity=\"%.4f\"", opacity_number(x->opacity));
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        }
        case FDK_REC_SHADOW: {
            int id = ++x->next_id;
            double sigma = it->u.box.shadow.blur > 0 ? sqrt((double)it->u.box.shadow.blur * (it->u.box.shadow.blur + 1)) : 0;
            sb_fmt(&x->defs, "<filter id=\"s%d\" x=\"-100%%\" y=\"-100%%\" width=\"300%%\" height=\"300%%\">", id);
            if (it->u.box.shadow.inner) {
                sb_puts(&x->defs, "<feGaussianBlur in=\"SourceAlpha\" stdDeviation=\"");
                num(&x->defs, sigma);
                sb_fmt(&x->defs, "\" result=\"b\"/><feOffset in=\"b\" dx=\"%d\" dy=\"%d\" result=\"o\"/>", it->u.box.shadow.dx, it->u.box.shadow.dy);
                sb_puts(&x->defs, "<feComposite in=\"o\" in2=\"SourceAlpha\" operator=\"arithmetic\" k2=\"-1\" k3=\"1\" "
                                 "result=\"c\"/>");
                sb_fmt(&x->defs, "<feFlood flood-color=\"rgb(%u,%u,%u)\" flood-opacity=\"%.4f\"/>",
                       (unsigned)((it->u.box.color >> 16) & 255), (unsigned)((it->u.box.color >> 8) & 255),
                       (unsigned)(it->u.box.color & 255),
                       fdk_color_a(it->u.box.color) / 255.0 * opacity_number(x->opacity));
                sb_puts(&x->defs, "<feComposite in2=\"c\" operator=\"in\"/></filter>\n");
            } else {
                sb_puts(&x->defs, "<feGaussianBlur in=\"SourceAlpha\" stdDeviation=\"");
                num(&x->defs, sigma);
                sb_fmt(&x->defs, "\" result=\"b\"/><feOffset in=\"b\" dx=\"%d\" dy=\"%d\" result=\"o\"/>", it->u.box.shadow.dx, it->u.box.shadow.dy);
                sb_fmt(&x->defs, "<feFlood flood-color=\"rgb(%u,%u,%u)\" flood-opacity=\"%.4f\"/>",
                       (unsigned)((it->u.box.color >> 16) & 255), (unsigned)((it->u.box.color >> 8) & 255),
                       (unsigned)(it->u.box.color & 255),
                       fdk_color_a(it->u.box.color) / 255.0 * opacity_number(x->opacity));
                sb_puts(&x->defs, "<feComposite in2=\"o\" operator=\"in\"/></filter>\n");
            }
            out = current(x);
            if (!(it->u.box.box.w > 0 && it->u.box.box.h > 0))
                break; /* nothing to shade */
            sb_puts(out, "<path d=\"");
            if (!box_d(out, it->u.box.box))
                x->fail = true;
            sb_fmt(out, "\" fill=\"black\" filter=\"url(#s%d)\"", id);
            draw_style(x, out);
            sb_puts(out, "/>\n");
            break;
        }
        case FDK_REC_DRAW_TEXT: {
            fdk_font_info info;
            fdk_font_get_info(it->u.text.font, &info);
            out = current(x);
            sb_puts(out, "<text x=\"");
            num(out, it->u.text.x);
            sb_puts(out, "\" y=\"");
            num(out, it->u.text.y);
            sb_puts(out, "\" font-family=\"");
            esc_attr(out, info.family);
            sb_puts(out, "\" font-size=\"");
            num(out, fdk_font_pixel_height(it->u.text.font));
            sb_puts(out, "\"");
            if (info.weight >= 600)
                sb_puts(out, " font-weight=\"bold\"");
            if (info.italic_face)
                sb_puts(out, " font-style=\"italic\"");
            paint(out, "fill", it->u.text.color, x->opacity);
            draw_style(x, out);
            sb_puts(out, ">");
            esc_text(out, it->u.text.text, it->u.text.len);
            sb_puts(out, "</text>\n");
            break;
        }
        default:
            break;
        }
        sb_free(&extra);
    }
    return !x->fail;
}

char *fdk_record_to_svg(const fdk_record *record, int width, int height)
{
    if (!record || width <= 0 || height <= 0 || width > 65536 || height > 65536) {
        fdk__set_error("svg export: %s", record ? "a canvas size of 1..65536 is needed" : "no record");
        return NULL;
    }
    exporter x;
    memset(&x, 0, sizeof x);
    x.width = width;
    x.height = height;
    x.blend = FDK_BLEND_SOURCE_OVER;
    x.opacity = 1.0;
    sb_puts(&x.body, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    /* colour-interpolation: FDK interpolates gradients and composites in
     * linear sRGB; SVG renderers that honour the property agree with it */
    sb_fmt(&x.body, "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
                    "width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\" color-interpolation=\"linearRGB\">\n",
           width, height, width, height);
    bool ok = export_items(&x, record);
    x_close_all(&x);
    sb_puts(&x.body, "</svg>\n");
    char *out = NULL;
    if (ok && !x.body.fail && !x.defs.fail && x.body.n) {
        /* the definitions go first, inside the document */
        static const char open[] = "<svg";
        const char *svg = strstr(x.body.p, open);
        const char *end = svg ? strchr(svg, '>') : NULL;
        if (end) {
            size_t head = (size_t)(end - x.body.p) + 1;
            size_t total = x.body.n + x.defs.n + 6 + 7 + 1;
            out = malloc(total);
            if (out) {
                memcpy(out, x.body.p, head);
                memcpy(out + head, "<defs>", 6);
                memcpy(out + head + 6, x.defs.p, x.defs.n);
                memcpy(out + head + 6 + x.defs.n, "</defs>", 7);
                memcpy(out + head + 6 + x.defs.n + 7, x.body.p + head, x.body.n - head);
                out[total - 1] = 0;
            }
        }
        if (!out)
            fdk__set_error("svg export: out of memory");
    } else {
        fdk__set_error("svg export: %s", x.fail ? "the record cannot be written" : "out of memory");
    }
    sb_free(&x.body);
    sb_free(&x.defs);
    free(x.stack);
    return out;
}

bool fdk_record_export_svg(const fdk_record *record, int width, int height, const char *path)
{
    if (!path) {
        fdk__set_error("svg export: no path");
        return false;
    }
    char *svg = fdk_record_to_svg(record, width, height);
    if (!svg)
        return false;
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        fdk__set_error("svg export: cannot write %s", path);
        free(svg);
        return false;
    }
    size_t n = strlen(svg);
    bool ok = fwrite(svg, 1, n, fp) == n;
    if (fclose(fp) != 0)
        ok = false;
    if (!ok) {
        fdk__set_error("svg export: cannot write %s", path);
        remove(path);
    }
    free(svg);
    return ok;
}
