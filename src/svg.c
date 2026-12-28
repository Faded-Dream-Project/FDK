/* A deliberately small SVG grammar for static icons. No external
 * references, CSS, entities, scripting or recursive descent. Validate
 * the complete document before changing the canvas. */
#include "fdk_internal.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>

typedef struct {
    char name[24];
    char value[128];
} attribute;
typedef struct {
    char tag[24];
    attribute attrs[16];
    int count;
    char path[4096];
} element;

/* A symbolic icon (the freedesktop.org convention): every shape takes
 * the foreground colour whatever its own fill, and a shape of the class
 * success, warning or error takes that colour instead (0 keeps the
 * shape's own fill). NULL draws the document's colours. */
typedef struct {
    fdk_color fg, success, warning, error;
} svg_symbolic;

static const char *space(const char *p)
{
    return p + strspn(p," \r\n\t");
}

static const char *read_name(const char *p, char *out, size_t cap)
{
    size_t n = strspn(p,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-");
    if (!n || n >= cap) return NULL;
    memcpy(out,p,n);
    out[n] = 0;
    return p+n;
}

static const char *get(const element *e, const char *key)
{
    for (int i = 0; i < e->count; i++)
        if (!strcmp(e->attrs[i].name,key)) return !strcmp(key,"d") ? e->path : e->attrs[i].value;
    return NULL;
}

/* `empty` tells whether the tag closed with "/>" (a shape without
 * children); otherwise the element's children follow until its end tag */
static const char *parse(const char *p, element *e, bool root, bool *empty)
{
    *empty = false;
    if (*p != '<') return NULL;
    p = read_name(p+1,e->tag,sizeof e->tag);
    e->count = 0;
    while (p) {
        p = space(p);
        if (root && *p == '>') return p+1;
        if (!root && !strncmp(p,"/>",2)) { *empty = true; return p+2; }
        if (!root && *p == '>') return p+1;
        if (e->count == 16) return NULL;
        attribute *a = e->attrs + e->count;
        p = read_name(p,a->name,sizeof a->name);
        if (!p || get(e,a->name)) return NULL;
        p = space(p);
        if (*p != '=') return NULL;
        p = space(p+1);
        if (*p != '\'' && *p != '"') return NULL;
        const char *end = strchr(p+1,*p);
        bool path=!strcmp(a->name,"d");
        char *dest=path ? e->path : a->value;
        if (!end || (size_t)(end-p-1) >= (path ? sizeof e->path : sizeof a->value)) return NULL;
        memcpy(dest,p+1,end-p-1);
        dest[end-p-1] = 0;
        e->count++;
        p = end+1;
    }
    return NULL;
}

static bool number(const char **p, double *out)
{
    char *end;
    double v = strtod(*p,&end);
    if (end == *p || !isfinite(v) || fabs(v)>65536) return false;
    *out = v;
    *p = space(end);
    return true;
}

#include "svg_path.inc"

/* The transform attribute: name(arguments) lists, applied left to
 * right (matrix, translate, scale, rotate about a point, skewX, skewY). */
static bool transform_parse(const char *s,fdk_matrix *out)
{
    fdk_matrix m=fdk_matrix_identity();
    if (!s) { *out=m; return true; }
    s=space(s);
    while (*s) {
        char name[16];
        s=read_name(s,name,sizeof name);
        s=space(s);
        if (!s || *s!='(') return false;
        s=space(s+1);
        double v[6];
        int n=0;
        for (;;) { /* arguments separated by whitespace and/or commas */
            if (n==6) return false;
            if (*s==',') s++;
            if (!number(&s,&v[n])) return false;
            n++;
            if (*s==',') { s=space(s+1); continue; }
            if (isdigit((unsigned char)*s) || *s=='-' || *s=='+' || *s=='.') continue;
            break;
        }
        s=space(s);
        if (*s!=')') return false;
        s=space(s+1);
        fdk_matrix t;
        bool ok=true;
        if (!strcmp(name,"matrix") && n==6) t=(fdk_matrix){v[0],v[1],v[2],v[3],v[4],v[5]};
        else if (!strcmp(name,"translate") && (n==1 || n==2)) t=fdk_matrix_translation(v[0],n==2 ? v[1] : 0);
        else if (!strcmp(name,"scale") && (n==1 || n==2)) t=fdk_matrix_scaling(v[0],n==2 ? v[1] : v[0]);
        else if (!strcmp(name,"rotate") && (n==1 || n==3)) {
            double cx=n==3 ? v[1] : 0,cy=n==3 ? v[2] : 0;
            t=fdk_matrix_multiply(fdk_matrix_translation(cx,cy),
                                  fdk_matrix_multiply(fdk_matrix_rotation(v[0]*3.14159265358979323846/180),
                                                      fdk_matrix_translation(-cx,-cy)));
        } else if (!strcmp(name,"skewX") && n==1) t=(fdk_matrix){1,0,tan(v[0]*3.14159265358979323846/180),1,0,0};
        else if (!strcmp(name,"skewY") && n==1) t=(fdk_matrix){1,tan(v[0]*3.14159265358979323846/180),0,1,0,0};
        else ok=false;
        if (!ok || !isfinite(t.a) || !isfinite(t.b) || !isfinite(t.c) || !isfinite(t.d) ||
            !isfinite(t.e) || !isfinite(t.f)) return false;
        m=fdk_matrix_multiply(m,t);
    }
    *out=m;
    return true;
}

/* the element's transform in device pixels: the base mapping of the
 * picture (user units to pixels) around the user-space matrix */
static fdk_matrix device_matrix(fdk_matrix m,double scale,double ox,double oy)
{
    fdk_matrix base={scale,0,0,scale,ox,oy},inverse;
    if (!fdk_matrix_invert(base,&inverse)) return m;
    return fdk_matrix_multiply(base,fdk_matrix_multiply(m,inverse));
}

/* is `name` one of the blank separated words of a class attribute? */
static bool has_class(const char *classes, const char *name)
{
    if (!classes)
        return false;
    size_t n = strlen(name);
    while (*classes) {
        const char *end = classes + strcspn(classes, " \t\r\n");
        if ((size_t)(end - classes) == n && !strncmp(classes, name, n))
            return true;
        classes = end + strspn(end, " \t\r\n");
    }
    return false;
}

/* ---------------------------------------------------------- animation ---
 * A subset of SMIL: animate, animateTransform and set as children of a
 * shape. Timing: begin (seconds, default 0), dur (seconds, required),
 * repeatCount (a number, or "indefinite"), fill (freeze or remove) and
 * calcMode (linear or discrete). Values: from/to, or a values list of
 * numbers (or colours for fill and stroke) interpolated linearly between
 * the entries. Animatable: x y width height rx cx cy r x1 y1 x2 y2
 * stroke-width (numbers), fill stroke (colours), opacity and transform
 * (translate scale rotate skewX skewY; additive="sum" multiplies the
 * shape's own transform). An animation acts while it runs and, with
 * fill="freeze", for ever after; otherwise the shape's own value is
 * used. Several animations of one attribute: the last one acting wins. */

#define SVG_ANIM_NUMBERS 3
#define SVG_ANIM_VALUES 32

typedef struct {
    char attribute[24];  /* the animated attribute ("transform" for animateTransform) */
    char type[16];       /* animateTransform's type */
    int numbers;         /* numbers per value: 1, or 1 or 3 for rotate */
    double from[SVG_ANIM_NUMBERS], to[SVG_ANIM_NUMBERS];
    double values[SVG_ANIM_VALUES][SVG_ANIM_NUMBERS];
    int n_values;        /* 0: from/to */
    bool is_color, from_current, to_current;
    fdk_color from_color, to_color;
    fdk_color colors[SVG_ANIM_VALUES]; /* a values list of colours */
    bool colors_current[SVG_ANIM_VALUES];
    double begin, dur, repeat; /* repeat: -1 for indefinite */
    bool freeze, discrete, additive, transform;
} svg_anim;

typedef struct {
    double duration;    /* the end of the last finite animation */
    double infinite;    /* the longest repeat of the indefinite ones */
    bool loops;         /* some animation repeats indefinitely */
} svg_timeline;

/* a hit test in progress: the point (canvas pixels), the shapes seen so
 * far, the topmost one containing the point and, when a shape is looked
 * up by index, its id */
typedef struct {
    double x, y;
    int index, best, wanted;
    char id[128];
} svg_hit;

typedef struct {
    double v[5];        /* the shape's numbers in device pixels */
    fdk_color fill, stroke;
    double opacity;
    fdk_matrix m;
    bool m_animated;
} svg_shape;

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) *--end = 0;
    return s;
}

/* "1.5", "1.5s" or "1500ms" */
static bool time_value(const char *s, double *out)
{
    if (!s || !number(&s,out)) return false;
    if (!strncmp(s,"ms",2)) *out /= 1000, s += 2;
    else if (*s=='s') s++;
    return !*s;
}

static bool color_value(const char *s, fdk_color *out, bool *current)
{
    *current = false;
    if (!strcmp(s,"currentColor")) { *current = true; return true; }
    if (*s=='#' && strlen(s)==7 && strspn(s+1,"0123456789abcdefABCDEF")==6) {
        *out = 0xff000000 | (unsigned)strtoul(s+1,NULL,16);
        return true;
    }
    return false;
}

/* one to three numbers separated by blanks and/or commas */
static int numbers_value(const char *s, double *out, int max)
{
    int n = 0;
    while (n < max) {
        if (!number(&s,&out[n])) return -1;
        n++;
        if (*s==',') s++;
        if (!*s) return n;
        s = space(s);
        if (!*s) return n;
    }
    return *s ? -1 : n;
}

/* the attribute an animation may drive, by shape: -1 unknown */
static int animatable(const char *a, bool line, bool rect, bool circle)
{
    static const char *rect_keys[] = {"x","y","width","height","rx",NULL};
    static const char *circle_keys[] = {"cx","cy","r",NULL};
    static const char *line_keys[] = {"x1","y1","x2","y2","stroke-width",NULL};
    const char **keys = rect ? rect_keys : circle ? circle_keys : line ? line_keys : NULL;
    if (!a) return -1;
    if (keys)
        for (int i = 0; keys[i]; i++)
            if (!strcmp(a,keys[i])) return i;
    return -1;
}

static bool anim_timing(const element *e, svg_anim *a);
static bool anim_numbers_check(const svg_anim *a);

/* an animation element's attributes; the shape's kind checks the attribute */
static bool anim_parse(const element *e, svg_anim *a, bool line, bool rect, bool circle, bool path)
{
    memset(a,0,sizeof *a);
    a->repeat = 1;
    bool set = !strcmp(e->tag,"set");
    a->transform = !strcmp(e->tag,"animateTransform");
    if (!set && !a->transform && strcmp(e->tag,"animate")) return false;
    const char *name = get(e,"attributeName");
    if (!name || strlen(name) >= sizeof a->attribute) return false;
    snprintf(a->attribute,sizeof a->attribute,"%s",name);
    a->is_color = !strcmp(name,"fill") || !strcmp(name,"stroke");
    if (a->transform) {
        if (strcmp(name,"transform")) return false;
        const char *type = get(e,"type");
        if (!type || strlen(type) >= sizeof a->type) return false;
        snprintf(a->type,sizeof a->type,"%s",type);
        if (strcmp(type,"translate") && strcmp(type,"scale") && strcmp(type,"rotate") &&
            strcmp(type,"skewX") && strcmp(type,"skewY")) return false;
    } else if (!a->is_color && strcmp(name,"opacity") &&
               (path || animatable(name,line,rect,circle) < 0)) return false;
    /* the values */
    const char *from = get(e,"from"), *to = get(e,"to"), *values = get(e,"values"), *key = get(e,"keyTimes");
    if (key) return false; /* an evenly spaced values list only */
    if (set) {
        if (from || values || !to) return false;
        from = to;
    }
    if (values) {
        if (from || to) return false;
        /* a values list: entries separated by ';' */
        const char *s = values;
        while (*s && a->n_values < SVG_ANIM_VALUES) {
            const char *end = strchr(s,';');
            char entry[128];
            size_t len = end ? (size_t)(end - s) : strlen(s);
            if (len >= sizeof entry) return false;
            memcpy(entry,s,len);
            entry[len] = 0;
            if (a->is_color) {
                fdk_color c; bool current;
                if (!color_value(trim(entry),&c,&current)) return false;
                a->colors[a->n_values] = c;
                a->colors_current[a->n_values] = current;
            } else {
                int n = numbers_value(trim(entry),a->values[a->n_values],SVG_ANIM_NUMBERS);
                if (n <= 0 || (a->n_values && n != a->numbers)) return false;
                a->numbers = n;
            }
            a->n_values++;
            s = end ? end+1 : s+len;
            s = space(s);
        }
        if (!a->n_values || *s) return false;
        if (a->is_color) a->numbers = 1;
        return time_value(get(e,"dur"),&a->dur) && a->dur > 0 &&
               anim_timing(e,a) && anim_numbers_check(a);
    }
    if (!a->is_color) {
        if (from && (a->numbers = numbers_value(from,a->from,SVG_ANIM_NUMBERS)) <= 0) return false;
        if (to) {
            int n = numbers_value(to,a->to,SVG_ANIM_NUMBERS);
            if (n <= 0 || (from && n != a->numbers)) return false;
            a->numbers = n;
        }
        if (!a->numbers) return false;
        if (!from) a->from[0] = 0; /* a to-animation starts from the shape's value: not supported, so from 0 */
        if (!to) a->to[0] = 0;
    } else {
        if (!from || !color_value(from,&a->from_color,&a->from_current)) return false;
        if (!to || !color_value(to,&a->to_color,&a->to_current)) return false;
        a->numbers = 1;
    }
    return time_value(get(e,"dur"),&a->dur) && a->dur > 0 && anim_timing(e,a) && anim_numbers_check(a);
}

/* begin, repeatCount, fill, calcMode, additive */
static bool anim_timing(const element *e, svg_anim *a)
{
    const char *begin = get(e,"begin");
    a->begin = 0;
    if (begin && (!time_value(begin,&a->begin) || a->begin < 0)) return false;
    const char *repeat = get(e,"repeatCount");
    if (repeat) {
        if (!strcmp(repeat,"indefinite")) a->repeat = -1;
        else if (!number(&repeat,&a->repeat) || *repeat || a->repeat < 0) return false;
    }
    const char *fill = get(e,"fill");
    a->freeze = fill && !strcmp(fill,"freeze");
    if (fill && !a->freeze && strcmp(fill,"remove")) return false;
    const char *calc = get(e,"calcMode");
    a->discrete = calc && !strcmp(calc,"discrete");
    if (calc && !a->discrete && strcmp(calc,"linear")) return false;
    const char *additive = get(e,"additive");
    a->additive = additive && !strcmp(additive,"sum");
    if (additive && !a->additive && strcmp(additive,"replace")) return false;
    if (a->additive && a->is_color) return false;
    if (!strcmp(e->tag,"set")) a->discrete = true;
    return true;
}

static bool anim_numbers_check(const svg_anim *a)
{
    if (a->transform) {
        if (!strcmp(a->type,"rotate")) return a->numbers == 1 || a->numbers == 3;
        if (!strcmp(a->type,"skewX") || !strcmp(a->type,"skewY")) return a->numbers == 1;
        return a->numbers == 1 || a->numbers == 2; /* translate and scale */
    }
    return a->numbers == 1;
}

/* the matrix of an animateTransform's value */
static fdk_matrix anim_matrix(const svg_anim *a, const double *v)
{
    double cx = a->numbers == 3 ? v[1] : 0, cy = a->numbers == 3 ? v[2] : 0;
    if (!strcmp(a->type,"translate")) return fdk_matrix_translation(v[0],a->numbers > 1 ? v[1] : 0);
    if (!strcmp(a->type,"scale")) return fdk_matrix_scaling(v[0],a->numbers > 1 ? v[1] : v[0]);
    if (!strcmp(a->type,"rotate"))
        return fdk_matrix_multiply(fdk_matrix_translation(cx,cy),
                                   fdk_matrix_multiply(fdk_matrix_rotation(v[0]*3.14159265358979323846/180),
                                                       fdk_matrix_translation(-cx,-cy)));
    if (!strcmp(a->type,"skewX")) return (fdk_matrix){1,0,tan(v[0]*3.14159265358979323846/180),1,0,0};
    return (fdk_matrix){1,tan(v[0]*3.14159265358979323846/180),0,1,0,0};
}

/* is the animation acting at `t`, and with which progress (0..1 of the
 * current repeat; 1 once a frozen animation has ended)? */
static bool anim_at(const svg_anim *a, double t, double *u)
{
    if (t < a->begin) return false;
    double local = t - a->begin;
    if (a->repeat >= 0 && local >= a->dur * a->repeat) {
        if (!a->freeze) return false;
        *u = 1;
        return true;
    }
    double in_repeat = fmod(local, a->dur);
    *u = in_repeat / a->dur;
    return true;
}

/* the numbers (or colour) of the animation at progress u */
static void anim_value(const svg_anim *a, double u, double *v, fdk_color ink, fdk_color *color)
{
    int last = a->n_values ? a->n_values - 1 : 1;
    double pos = u * last;
    int i = last ? (int)pos : 0;
    if (i >= last && last) i = last - 1;
    double f = pos - i;
    if (a->discrete) f = u >= 1 ? 1 : 0; /* the entry at i, the last one at the end */
    if (!a->n_values && a->discrete) { i = 0; f = u >= 0.5 ? 1 : 0; }
    for (int k = 0; k < a->numbers; k++) {
        double from = a->n_values ? a->values[i][k] : a->from[k];
        double to = a->n_values ? a->values[i+1][k] : a->to[k];
        v[k] = from + (to - from) * f;
    }
    if (color) {
        fdk_color from, to;
        if (a->n_values) {
            from = a->colors_current[i] ? ink : a->colors[i];
            to = a->colors_current[i+1] ? ink : a->colors[i+1];
        } else {
            from = a->from_current ? ink : a->from_color;
            to = a->to_current ? ink : a->to_color;
        }
        unsigned r = (unsigned)(fdk_color_r(from) + (fdk_color_r(to) - fdk_color_r(from)) * f + 0.5);
        unsigned g = (unsigned)(fdk_color_g(from) + (fdk_color_g(to) - fdk_color_g(from)) * f + 0.5);
        unsigned b = (unsigned)(fdk_color_b(from) + (fdk_color_b(to) - fdk_color_b(from)) * f + 0.5);
        *color = FDK_RGBA(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b, 255);
    }
}

/* apply an acting animation to the shape */
static bool anim_apply(const svg_anim *a, double u, bool line, bool rect, bool path,
                       fdk_color ink, svg_shape *shape, double scale)
{
    double v[SVG_ANIM_NUMBERS];
    fdk_color color = 0;
    if (a->transform) {
        anim_value(a,u,v,ink,NULL);
        fdk_matrix m = anim_matrix(a,v);
        if (!isfinite(m.a) || !isfinite(m.b) || !isfinite(m.c) || !isfinite(m.d) || !isfinite(m.e) || !isfinite(m.f)) return false;
        shape->m = a->additive ? fdk_matrix_multiply(shape->m,m) : m;
        shape->m_animated = true;
    } else if (a->is_color) {
        anim_value(a,u,v,ink,&color);
        if (!strcmp(a->attribute,"fill")) shape->fill = color; else shape->stroke = color;
    } else if (!strcmp(a->attribute,"opacity")) {
        anim_value(a,u,v,ink,NULL);
        shape->opacity = v[0] < 0 ? 0 : v[0] > 1 ? 1 : v[0];
    } else {
        int index = animatable(a->attribute,line,rect,!line && !path);
        anim_value(a,u,v,ink,NULL);
        if (index < 0) return false; /* unreachable: validated */
        shape->v[index] = a->additive ? shape->v[index] + v[0] * scale : v[0] * scale;
    }
    return true;
}

/* the animation children of a shape element, applied at t */
static bool render_anims(const char **pp, const element *e, bool line, bool rect, bool path,
                         fdk_color ink, svg_shape *shape, double t, svg_timeline *time, double scale)
{
    const char *p = *pp;
    bool circle = !line && !rect && !path;
    for (;;) {
        p = space(p);
        if (!strncmp(p,"</",2)) {
            char tag[16];
            const char *q = read_name(p+2,tag,sizeof tag);
            if (!q || strcmp(tag,e->tag) || *q != '>') return false;
            *pp = q+1;
            return true;
        }
        element c;
        bool cempty;
        p = parse(p,&c,false,&cempty);
        if (!p || !cempty) return false;
        svg_anim a;
        if (!anim_parse(&c,&a,line,rect,circle,path)) return false;
        if (a.repeat < 0) {
            time->loops = true;
            if (a.dur > time->infinite) time->infinite = a.dur;
        } else if (a.begin + a.dur * a.repeat > time->duration) {
            time->duration = a.begin + a.dur * a.repeat;
        }
        double u;
        if (!anim_at(&a,t,&u)) continue;
        if (!anim_apply(&a,u,line,rect,path,ink,shape,scale)) return false;
    }
}

static double segment_distance(double px, double py, double x1, double y1, double x2, double y2)
{
    double dx = x2 - x1, dy = y2 - y1, len2 = dx * dx + dy * dy;
    double t = len2 > 0 ? ((px - x1) * dx + (py - y1) * dy) / len2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypot(px - (x1 + t * dx), py - (y1 + t * dy));
}

/* is the point inside the flattened path, by the nonzero or even-odd rule */
static bool point_in_path(const svg_path *path, double px, double py, bool even)
{
    int winding = 0, crossings = 0;
    for (size_t i = 0; i < path->n; i++) {
        svg_point a = path->edges[i].a, b = path->edges[i].b;
        if ((a.y > py) == (b.y > py)) continue;
        double x = a.x + (py - a.y) * (b.x - a.x) / (b.y - a.y);
        if (x > px) {
            winding += b.y > a.y ? 1 : -1;
            crossings++;
        }
    }
    return even ? crossings % 2 != 0 : winding != 0;
}

/* does the shape, in its state at this time, contain the hit point? */
static bool shape_hit(const svg_hit *hit, bool line, bool rect, bool path, const svg_shape *shape,
                      const svg_path *edges, bool even, double ox, double oy, double scale)
{
    if (path) /* the edges are in user units */
        return point_in_path(edges, (hit->x - ox) / scale, (hit->y - oy) / scale, even);
    /* into the shape's own device space, without its transform */
    fdk_matrix inverse;
    double px = hit->x, py = hit->y;
    if (!fdk_matrix_invert(device_matrix(shape->m, scale, ox, oy), &inverse)) return false;
    fdk_matrix_transform_point(inverse, &px, &py);
    if (line)
        return segment_distance(px, py, ox + shape->v[0], oy + shape->v[1], ox + shape->v[2], oy + shape->v[3])
               <= fmax(shape->v[4], 1) / 2;
    if (rect)
        return px >= ox + shape->v[0] && px < ox + shape->v[0] + shape->v[2]
            && py >= oy + shape->v[1] && py < oy + shape->v[1] + shape->v[3];
    return hypot(px - (ox + shape->v[0]), py - (oy + shape->v[1])) <= shape->v[2];
}

/* one shape seen by a hit test: its index, its id when looked up, and
 * whether it contains the point */
static void hit_step(svg_hit *hit, const element *e, bool line, bool rect, bool path,
                     const svg_shape *shape, const svg_path *edges, bool even, double ox, double oy,
                     double scale)
{
    int index = hit->index++;
    if (index == hit->wanted) { /* the shape looked up by index */
        const char *id = get(e,"id");
        snprintf(hit->id,sizeof hit->id,"%s",id ? id : "");
    }
    if (shape_hit(hit,line,rect,path,shape,edges,even,ox,oy,scale)) hit->best = index;
}

static bool render(fdk_canvas *cv, int x, int y, int size, const char *p, fdk_color ink,
                   const svg_symbolic *sym, double t, svg_timeline *time, svg_hit *hit)
{
    element e;
    bool empty;
    p = parse(space(p),&e,true,&empty);
    if (!p || strcmp(e.tag,"svg")) return false;
    const char *box = get(&e,"viewBox");
    double left,top,w,h;
    if (!box || !number(&box,&left) || !number(&box,&top) ||
        !number(&box,&w) || !number(&box,&h) || *box || w < 1 || h < 1) return false;
    double scale = size/fmax(w,h);
    double ox = x + (size-w*scale)/2 - left*scale;
    double oy = y + (size-h*scale)/2 - top*scale;
    for (;;) {
        p = space(p);
        if (!strncmp(p,"</svg>",6)) return !*space(p+6);
        p = parse(p,&e,false,&empty);
        if (!p) return false;
        bool line = !strcmp(e.tag,"line");
        bool rect = !strcmp(e.tag,"rect");
        bool path = !strcmp(e.tag,"path");
        if (!line && !rect && !path && strcmp(e.tag,"circle")) return false;
        svg_shape shape;
        memset(&shape,0,sizeof shape);
        shape.opacity = 1;
        shape.m = fdk_matrix_identity();
        const char *color = get(&e,line ? "stroke" : "fill");
        fdk_color fg = 0xff000000;
        if (color && !strcmp(color,"currentColor")) fg = ink;
        else if (color && *color=='#' && strlen(color)==7 &&
                 strspn(color+1,"0123456789abcdefABCDEF")==6)
            fg |= (unsigned)strtoul(color+1,NULL,16);
        else if (color || line) return false;
        shape.fill = shape.stroke = fg;
        const char *opacity = get(&e,"opacity");
        if (opacity && (!number(&opacity,&shape.opacity) || *opacity || shape.opacity < 0 || shape.opacity > 1))
            return false;
        if (!transform_parse(get(&e,"transform"),&shape.m)) return false;
        /* the numbers of the shape, in device pixels */
        static const char *keys[][5] = {
            {"cx","cy","r"}, {"x","y","width","height","rx"},
            {"x1","y1","x2","y2","stroke-width"}
        };
        const char **shape_keys = keys[line ? 2 : rect ? 1 : 0];
        int n_keys = 0;
        while (n_keys < 5 && shape_keys[n_keys]) n_keys++;
        for (int i=0; i<n_keys; i++) {
            shape.v[i] = !strcmp(shape_keys[i],"stroke-width") ? scale : 0;
            const char *s = get(&e,shape_keys[i]);
            if (s) {
                if (!number(&s,&shape.v[i]) || *s) return false;
                shape.v[i] *= scale;
            }
        }
        /* the animation children */
        if (!empty && !render_anims(&p,&e,line,rect,path,ink,&shape,t,time,scale)) return false;
        svg_path edges={.n=0};
        const char *rule=NULL;
        if (path) {
            rule=get(&e,"fill-rule");
            if (rule && strcmp(rule,"nonzero") && strcmp(rule,"evenodd")) return false;
            if (get(&e,"stroke") || !path_parse(&edges,get(&e,"d"),scale)) return false;
        }
        if (sym) {
            const char *classes = get(&e,"class");
            fdk_color c = sym->fg;
            bool keep = false;
            if (has_class(classes,"error")) keep = !sym->error, c = sym->error;
            else if (has_class(classes,"warning")) keep = !sym->warning, c = sym->warning;
            else if (has_class(classes,"success")) keep = !sym->success, c = sym->success;
            if (!keep) shape.fill = shape.stroke = c;
        }
        if (shape.opacity < 1) {
            unsigned af = (unsigned)(fdk_color_a(shape.fill) * shape.opacity + 0.5);
            unsigned as = (unsigned)(fdk_color_a(shape.stroke) * shape.opacity + 0.5);
            shape.fill = (shape.fill & 0x00ffffff) | af << 24;
            shape.stroke = (shape.stroke & 0x00ffffff) | as << 24;
        }
        if (path) {
            for (size_t i=0;i<edges.n;i++) { /* the transform maps the flattened edges */
                fdk_matrix_transform_point(shape.m,&edges.edges[i].a.x,&edges.edges[i].a.y);
                fdk_matrix_transform_point(shape.m,&edges.edges[i].b.x,&edges.edges[i].b.y);
            }
            if (cv) path_fill(cv,&edges,ox,oy,scale,shape.fill,rule && !strcmp(rule,"evenodd"));
            if (hit) hit_step(hit,&e,false,false,true,&shape,&edges,rule && !strcmp(rule,"evenodd"),ox,oy,scale);
            continue;
        }
        if ((!line && (shape.v[2]<0 || shape.v[3]<0)) || shape.v[n_keys-1]<0) return false;
        if (hit) hit_step(hit,&e,line,rect,false,&shape,&edges,false,ox,oy,scale);
        if (!cv) continue;
        /* the shape helpers draw under the transform in device pixels */
        bool transformed=!fdk_matrix_is_identity(shape.m);
        if (transformed) {
            if (!fdk_canvas_save(cv)) return false;
            fdk_canvas_transform(cv,device_matrix(shape.m,scale,ox,oy));
        }
        if (line) fdk_canvas_stroke_line(cv,ox+shape.v[0],oy+shape.v[1],ox+shape.v[2],oy+shape.v[3],shape.v[4],shape.stroke);
        else if (rect) fdk_canvas_fill_round_rect(cv,ox+shape.v[0],oy+shape.v[1],shape.v[2],shape.v[3],shape.v[4],shape.fill);
        else fdk_canvas_fill_disc(cv,ox+shape.v[0],oy+shape.v[1],shape.v[2],shape.fill);
        if (transformed) fdk_canvas_restore(cv);
    }
}

/* validate the complete document, then draw it at time t */
static bool draw(fdk_canvas *cv, int x, int y, int size, const char *svg, fdk_color current_color,
                  const svg_symbolic *sym, double t)
{
    svg_timeline time = {0, 0, false};
    if (!cv || !svg || size <= 0 || size > 4096 || !isfinite(t) || t < 0 ||
        x < -4096 || y < -4096 || x > fdk_canvas_width(cv) || y > fdk_canvas_height(cv) ||
        !render(NULL,x,y,size,svg,current_color,sym,t,&time,NULL)) return false;
    int l,t_,w,h;
    fdk_canvas_get_clip(cv,&l,&t_,&w,&h);
    int x0 = x>l ? x : l, y0 = y>t_ ? y : t_;
    int x1 = x+size<l+w ? x+size : l+w, y1 = y+size<t_+h ? y+size : t_+h;
    if (x0>=x1 || y0>=y1) return true;
    fdk_canvas_set_clip(cv,x0,y0,x1-x0,y1-y0);
    bool ok = render(cv,x,y,size,svg,current_color,sym,t,&time,NULL);
    fdk_canvas_set_clip(cv,l,t_,w,h);
    return ok;
}


bool fdk_canvas_draw_svg(fdk_canvas *cv, int x, int y, int size,
                         const char *svg, fdk_color current_color)
{
    return draw(cv,x,y,size,svg,current_color,NULL,0);
}

bool fdk_canvas_draw_svg_symbolic(fdk_canvas *cv, int x, int y, int size, const char *svg,
                                  fdk_color fg, fdk_color success, fdk_color warning, fdk_color error)
{
    svg_symbolic sym = { fg, success, warning, error };
    return draw(cv,x,y,size,svg,fg,&sym,0);
}

struct fdk_svg_animation {
    char *text;
    svg_timeline time;
};

fdk_svg_animation *fdk_svg_animation_load(const char *svg)
{
    if (!svg || strlen(svg) > 256 * 1024) {
        fdk__set_error("svg: no document, or a document over 256 KiB");
        return NULL;
    }
    svg_timeline time = {0, 0, false};
    if (!render(NULL,0,0,16,svg,0xff000000,NULL,0,&time,NULL)) {
        fdk__set_error("svg: not a document of the supported subset");
        return NULL;
    }
    fdk_svg_animation *a = malloc(sizeof *a);
    if (!a) return NULL;
    a->text = strdup(svg);
    if (!a->text) {
        free(a);
        return NULL;
    }
    a->time = time;
    return a;
}

void fdk_svg_animation_free(fdk_svg_animation *a)
{
    if (a) {
        free(a->text);
        free(a);
    }
}

double fdk_svg_animation_duration(const fdk_svg_animation *a)
{
    return a ? a->time.duration : 0;
}

bool fdk_svg_animation_loops(const fdk_svg_animation *a)
{
    return a && a->time.loops;
}

bool fdk_svg_animation_draw(const fdk_svg_animation *a, fdk_canvas *cv, int x, int y, int size,
                            fdk_color current_color, double seconds)
{
    if (!a) return false;
    return draw(cv,x,y,size,a->text,current_color,NULL,seconds);
}

bool fdk_svg_animation_draw_symbolic(const fdk_svg_animation *a, fdk_canvas *cv, int x, int y, int size,
                                     fdk_color fg, fdk_color success, fdk_color warning, fdk_color error,
                                     double seconds)
{
    if (!a) return false;
    svg_symbolic sym = { fg, success, warning, error };
    return draw(cv,x,y,size,a->text,fg,&sym,seconds);
}

/* the frames of the animation at `fps` per second: a looping document
 * covers its period (the longest repeat, or the end of the finite
 * animations when that is later), a finite one ends on its last state */
fdk_anim_image *fdk_svg_animation_frames(const fdk_svg_animation *a, int size, fdk_color current_color,
                                         int fps)
{
    if (!a || size <= 0 || size > 2048 || fps <= 0 || fps > 120) {
        fdk__set_error("svg animation: bad size or frame rate");
        return NULL;
    }
    double period = a->time.loops ? fmax(a->time.infinite, a->time.duration) : a->time.duration;
    if (period <= 0) period = 1.0 / fps;
    double frames = ceil(period * fps - 1e-9);
    if (frames > 3600 || frames * size * size * 4 > 128u * 1024 * 1024) {
        fdk__set_error("svg animation: too many frames for %d pixels at %d fps", size, fps);
        return NULL;
    }
    fdk_anim_image *out = fdk__anim_new(size, size);
    if (!out) return NULL;
    fdk_canvas *cv = fdk_canvas_create(size, size);
    if (!cv) {
        fdk_anim_image_free(out);
        return NULL;
    }
    bool ok = true;
    for (int i = 0; ok && i < (int)frames; i++) {
        /* a finite document ends on its last state at the end */
        double t = !a->time.loops && i == (int)frames - 1 && frames > 1 ? period : i / (double)fps;
        uint32_t *pixels = malloc((size_t)size * size * sizeof *pixels);
        memset(fdk_canvas_pixels(cv),0,(size_t)size * size * sizeof *pixels); /* a frame is a whole picture */
        ok = pixels && draw(cv,0,0,size,a->text,current_color,NULL,t);
        if (ok) {
            memcpy(pixels,fdk_canvas_pixels(cv),(size_t)size * size * sizeof *pixels);
            ok = fdk__anim_add_frame(out,0,0,size,size,0,FDK_ANIM_REPLACE,true,1000 / fps,pixels);
        } else
            free(pixels);
    }
    if (!ok) {
        fdk_canvas_destroy(cv);
        fdk_anim_image_free(out);
        return NULL;
    }
    fdk_canvas_destroy(cv);
    fdk__anim_set_loop(out, a->time.loops ? 0 : 1);
    return out;
}

/* the shapes of a document in order: their number, the one under a
 * point (its filled area, a line's stroke; rounded corners count as
 * square) and the id of one by index */
static void svg_shapes(const fdk_svg_animation *a, int x, int y, int size, double px, double py,
                       double seconds, int wanted, svg_hit *hit)
{
    hit->x = px;
    hit->y = py;
    hit->index = 0;
    hit->best = -1;
    hit->wanted = wanted;
    hit->id[0] = 0;
    svg_timeline time = a->time;
    render(NULL, x, y, size, a->text, 0xff000000, NULL, seconds, &time, hit);
}

int fdk_svg_hit_test(const fdk_svg_animation *a, int x, int y, int size, int px, int py, double seconds)
{
    if (!a || size <= 0 || size > 4096 || !isfinite(seconds) || seconds < 0) return -1;
    svg_hit hit;
    svg_shapes(a, x, y, size, px, py, seconds, -1, &hit);
    return hit.best;
}

int fdk_svg_shape_count(const fdk_svg_animation *a)
{
    if (!a) return 0;
    svg_hit hit;
    svg_shapes(a, 0, 0, 16, -1e9, -1e9, 0, -1, &hit);
    return hit.index;
}

char *fdk_svg_shape_id(const fdk_svg_animation *a, int index)
{
    if (!a || index < 0) return NULL;
    svg_hit hit;
    svg_shapes(a, 0, 0, 16, -1e9, -1e9, 0, index, &hit);
    if (index >= hit.index) return NULL;
    return strdup(hit.id);
}
