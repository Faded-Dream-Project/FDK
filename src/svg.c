/* A deliberately small SVG grammar for static icons. No external
 * references, CSS, entities, scripting or recursive descent. Validate
 * the complete document before changing the canvas. */
#include "fdk/fdk.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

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

static bool render(fdk_canvas *cv, int x, int y, int size, const char *p, fdk_color ink)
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
        if (path) {
            svg_path shape={.n=0};
            const char *rule=get(&e,"fill-rule");
            if (rule && strcmp(rule,"nonzero") && strcmp(rule,"evenodd")) return false;
            if (get(&e,"stroke") || get(&e,"transform") ||
                !path_parse(&shape,get(&e,"d"),scale)) return false;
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
        if (line) fdk_canvas_stroke_line(cv,ox+v[0],oy+v[1],ox+v[2],oy+v[3],v[4],fg);
        else if (rect) fdk_canvas_fill_round_rect(cv,ox+v[0],oy+v[1],v[2],v[3],v[4],fg);
        else fdk_canvas_fill_disc(cv,ox+v[0],oy+v[1],v[2],fg);
    }
}

bool fdk_canvas_draw_svg(fdk_canvas *cv, int x, int y, int size,
                         const char *svg, fdk_color current_color)
{
    if (!cv || !svg || size <= 0 || size > 4096 ||
        x < -4096 || y < -4096 || x > fdk_canvas_width(cv) || y > fdk_canvas_height(cv) ||
        !render(NULL,x,y,size,svg,current_color)) return false;
    int l,t,w,h;
    fdk_canvas_get_clip(cv,&l,&t,&w,&h);
    int x0 = x>l ? x : l, y0 = y>t ? y : t;
    int x1 = x+size<l+w ? x+size : l+w, y1 = y+size<t+h ? y+size : t+h;
    if (x0>=x1 || y0>=y1) return true;
    fdk_canvas_set_clip(cv,x0,y0,x1-x0,y1-y0);
    bool ok = render(cv,x,y,size,svg,current_color);
    fdk_canvas_set_clip(cv,l,t,w,h);
    return ok;
}
