/* Filled icon paths, bounded to 1024 flattened edges. Sample four
 * scanlines per pixel and integrate horizontal coverage on each one. */
typedef struct { double x,y; } svg_point;
typedef struct { svg_point a,b; } svg_edge;
typedef struct { double x; int direction; } svg_crossing;
typedef struct { svg_edge edges[1024]; size_t n; } svg_path;

static bool edge(svg_path *path,svg_point a,svg_point b)
{
    if (a.y==b.y) return true;
    if (path->n==sizeof path->edges/sizeof *path->edges) return false;
    path->edges[path->n++]=(svg_edge){a,b};
    return true;
}

static svg_point mix(svg_point a,svg_point b,double t)
{
    return (svg_point){a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t};
}

static bool path_parse(svg_path *path,const char *s,double scale)
{
    if (!s) return false;
    svg_point cur={0},start={0};
    char command=0;
    bool started=false;
    for (;;) {
        s=space(s);
        if (!*s) break;
        if (strchr("MmLlHhVvCcQqZz",*s)) command=*s++;
        else if (!command) return false;
        bool relative=command>='a';
        char op=relative ? command-'a'+'A' : command;
        if (!started && op!='M') return false;
        if (op=='Z') {
            if (!edge(path,cur,start)) return false;
            cur=start;
            command=0;
            continue;
        }
        int count=op=='C' ? 6 : op=='Q' ? 4 : op=='V' || op=='H' ? 1 : 2;
        double v[6];
        for (int i=0;i<count;i++) {
            s=space(s);
            if (*s==',') s++;
            if (!number(&s,&v[i])) return false;
            if (relative) v[i]+=(i%2 || op=='V') ? cur.y : cur.x;
            if (fabs(v[i])>65536) return false;
        }
        svg_point end=cur;
        if (op=='V') end.y=v[0];
        else if (op=='H') end.x=v[0];
        else end=(svg_point){v[count-2],v[count-1]};
        if (op=='M') {
            if (started && !edge(path,cur,start)) return false;
            started=true;
            start=end;
            command=relative ? 'l' : 'L';
        } else if (op=='Q' || op=='C') {
            svg_point a={v[0],v[1]},b={v[2],v[3]},prev=cur;
            double length=hypot(cur.x-a.x,cur.y-a.y)+hypot(a.x-b.x,a.y-b.y)+
                          hypot(b.x-end.x,b.y-end.y);
            int steps=(int)fmin(128,ceil(sqrt(4*scale*length))+1);
            for (int j=1;j<=steps;j++) {
                double t=(double)j/steps;
                svg_point ab=mix(a,b,t),next=mix(mix(cur,a,t),ab,t);
                if (op=='C') next=mix(next,mix(ab,mix(b,end,t),t),t);
                if (j==steps) next=end;
                if (!edge(path,prev,next)) return false;
                prev=next;
            }
        } else if (!edge(path,cur,end)) return false;
        cur=end;
    }
    return started && edge(path,cur,start);
}

static int crossing_order(const void *a,const void *b)
{
    double x=((const svg_crossing *)a)->x,y=((const svg_crossing *)b)->x;
    return (x>y)-(x<y);
}

static void path_fill(fdk_canvas *cv,const svg_path *path,double ox,double oy,
                      double scale,fdk_color fg,bool even)
{
    int left,top,w,h;
    fdk_canvas_get_clip(cv,&left,&top,&w,&h);
    if (w<=0 || w>4096) return;
    svg_crossing crosses[1024];
    double coverage[4096];
    for (int y=top;y<top+h;y++) {
        memset(coverage,0,(size_t)w*sizeof *coverage);
        for (int sample=0;sample<4;sample++) {
            double row=(y+(sample+.5)/4-oy)/scale;
            int n=0;
            for (size_t i=0;i<path->n;i++) {
                svg_point a=path->edges[i].a,b=path->edges[i].b;
                if ((a.y>row)==(b.y>row)) continue;
                double x=ox+scale*(a.x+(row-a.y)*(b.x-a.x)/(b.y-a.y));
                crosses[n++]=(svg_crossing){x,b.y>a.y ? 1 : -1};
            }
            qsort(crosses,n,sizeof *crosses,crossing_order);
            int winding=0;
            for (int i=0;i+1<n;i++) {
                winding+=crosses[i].direction;
                if (even ? winding%2==0 : winding==0) continue;
                double a=fmax(0,crosses[i].x-left),b=fmin(w,crosses[i+1].x-left);
                if (b<=a) continue;
                for (int j=(int)a;j<b;j++)
                    coverage[j]+=(fmin(j+1,b)-fmax(j,a))*.25;
            }
        }
        for (int i=0;i<w;i++) {
            unsigned alpha=(unsigned)lround((fg>>24)*fmin(1,coverage[i]));
            if (alpha) fdk_canvas_fill_rect(cv,left+i,y,1,1,(fg&0xffffff)|(alpha<<24));
        }
    }
}
