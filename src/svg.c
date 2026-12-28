/* A deliberately small SVG grammar for static icons. No external
 * references, CSS, entities, scripting or recursive descent. Validate
 * the complete document before changing the canvas. */
#include "fdk/fdk.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>

typedef struct {
    char name[24];
    char value[128];
} attribute;
typedef struct {
    char tag[16];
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

static const char *get(element *e, const char *key)
{
    for (int i = 0; i < e->count; i++)
        if (!strcmp(e->attrs[i].name,key)) return !strcmp(key,"d") ? e->path : e->attrs[i].value;
    return NULL;
}

static const char *parse(const char *p, element *e, bool root)
{
    if (*p != '<') return NULL;
    p = read_name(p+1,e->tag,sizeof e->tag);
    e->count = 0;
    while (p) {
        p = space(p);
        if (root && *p == '>') return p+1;
        if (!root && !strncmp(p,"/>",2)) return p+2;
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

static bool render(fdk_canvas *cv, int x, int y, int size, const char *p, fdk_color ink,
                   const svg_symbolic *sym)
{
    element e;
    p = parse(space(p),&e,true);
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
        p = parse(p,&e,false);
        if (!p) return false;
        bool line = !strcmp(e.tag,"line");
        bool rect = !strcmp(e.tag,"rect");
        bool path = !strcmp(e.tag,"path");
        if (!line && !rect && !path && strcmp(e.tag,"circle")) return false;
        const char *color = get(&e,line ? "stroke" : "fill");
        fdk_color fg = 0xff000000;
        if (color && !strcmp(color,"currentColor")) fg = ink;
        else if (color && *color=='#' && strlen(color)==7 &&
                 strspn(color+1,"0123456789abcdefABCDEF")==6)
            fg |= (unsigned)strtoul(color+1,NULL,16);
        else if (color || line) return false;
        if (sym) {
            /* error before warning before success when a shape lists
             * several; a class whose colour is 0 keeps the file's fill */
            const char *classes = get(&e,"class");
            fdk_color c = sym->fg;
            bool keep = false;
            if (has_class(classes,"error")) keep = !sym->error, c = sym->error;
            else if (has_class(classes,"warning")) keep = !sym->warning, c = sym->warning;
            else if (has_class(classes,"success")) keep = !sym->success, c = sym->success;
            if (!keep) fg = c;
        }
        fdk_matrix m;
        if (!transform_parse(get(&e,"transform"),&m)) return false;
        if (path) {
            svg_path shape={.n=0};
            const char *rule=get(&e,"fill-rule");
            if (rule && strcmp(rule,"nonzero") && strcmp(rule,"evenodd")) return false;
            if (get(&e,"stroke") || !path_parse(&shape,get(&e,"d"),scale)) return false;
            for (size_t i=0;i<shape.n;i++) { /* the transform maps the flattened edges */
                fdk_matrix_transform_point(m,&shape.edges[i].a.x,&shape.edges[i].a.y);
                fdk_matrix_transform_point(m,&shape.edges[i].b.x,&shape.edges[i].b.y);
            }
            if (cv) path_fill(cv,&shape,ox,oy,scale,fg,rule && !strcmp(rule,"evenodd"));
            continue;
        }
        static const char *keys[][5] = {
            {"cx","cy","r"}, {"x","y","width","height","rx"},
            {"x1","y1","x2","y2","stroke-width"}
        };
        double v[5] = {0,0,0,0,line ? scale : 0};
        for (int i=0; i<5; i++) {
            const char *key = keys[line ? 2 : rect ? 1 : 0][i];
            if (!key) break;
            const char *s = get(&e,key);
            if (s) {
                if (!number(&s,&v[i]) || *s) return false;
                v[i] *= scale;
            }
        }
        if ((!line && (v[2]<0 || v[3]<0)) || v[4]<0) return false;
        if (!cv) continue;
        /* the shape helpers draw under the transform in device pixels */
        bool transformed=!fdk_matrix_is_identity(m);
        if (transformed) {
            if (!fdk_canvas_save(cv)) return false;
            fdk_canvas_transform(cv,device_matrix(m,scale,ox,oy));
        }
        if (line) fdk_canvas_stroke_line(cv,ox+v[0],oy+v[1],ox+v[2],oy+v[3],v[4],fg);
        else if (rect) fdk_canvas_fill_round_rect(cv,ox+v[0],oy+v[1],v[2],v[3],v[4],fg);
        else fdk_canvas_fill_disc(cv,ox+v[0],oy+v[1],v[2],fg);
        if (transformed) fdk_canvas_restore(cv);
    }
}

static bool draw(fdk_canvas *cv, int x, int y, int size, const char *svg, fdk_color current_color,
                  const svg_symbolic *sym)
{
    if (!cv || !svg || size <= 0 || size > 4096 ||
        x < -4096 || y < -4096 || x > fdk_canvas_width(cv) || y > fdk_canvas_height(cv) ||
        !render(NULL,x,y,size,svg,current_color,sym)) return false;
    int l,t,w,h;
    fdk_canvas_get_clip(cv,&l,&t,&w,&h);
    int x0 = x>l ? x : l, y0 = y>t ? y : t;
    int x1 = x+size<l+w ? x+size : l+w, y1 = y+size<t+h ? y+size : t+h;
    if (x0>=x1 || y0>=y1) return true;
    fdk_canvas_set_clip(cv,x0,y0,x1-x0,y1-y0);
    bool ok = render(cv,x,y,size,svg,current_color,sym);
    fdk_canvas_set_clip(cv,l,t,w,h);
    return ok;
}

bool fdk_canvas_draw_svg(fdk_canvas *cv, int x, int y, int size,
                         const char *svg, fdk_color current_color)
{
    return draw(cv,x,y,size,svg,current_color,NULL);
}

bool fdk_canvas_draw_svg_symbolic(fdk_canvas *cv, int x, int y, int size, const char *svg,
                                  fdk_color fg, fdk_color success, fdk_color warning, fdk_color error)
{
    svg_symbolic sym = { fg, success, warning, error };
    return draw(cv,x,y,size,svg,fg,&sym);
}
