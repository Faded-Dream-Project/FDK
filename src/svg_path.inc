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

/* An elliptical arc from `from` to `to` (SVG 1.1 F.6.5): the radii grow
 * when the endpoints do not fit, the centre follows from the flags, and
 * the arc is flattened like the curves. Zero radii make a straight
 * line. */
static bool path_arc(svg_path *path,svg_point from,double rx,double ry,double rotation,
                     bool large,bool sweep,svg_point to,double scale)
{
    if (rx==0 && ry==0) return edge(path,from,to);
    rx=fabs(rx); ry=fabs(ry);
    double phi=rotation*3.14159265358979323846/180,cp=cos(phi),sp=sin(phi);
    double dx=(from.x-to.x)/2,dy=(from.y-to.y)/2;
    double xp=cp*dx+sp*dy,yp=-sp*dx+cp*dy;          /* the midpoint difference, unrotated */
    double lambda=xp*xp/(rx*rx)+yp*yp/(ry*ry);
    if (lambda>1) { double k=sqrt(lambda); rx*=k; ry*=k; }
    double num=rx*rx*ry*ry-rx*rx*yp*yp-ry*ry*xp*xp;
    double den=rx*rx*yp*yp+ry*ry*xp*xp;
    if (den==0) return true;                        /* the endpoints coincide */
    double coef=sqrt(fmax(0,num/den));
    if (large==sweep) coef=-coef;
    double cxp=coef*rx*yp/ry,cyp=-coef*ry*xp/rx;    /* the centre, unrotated, around the midpoint */
    double cx=cp*cxp-sp*cyp+(from.x+to.x)/2,cy=sp*cxp+cp*cyp+(from.y+to.y)/2;
    double ux=(xp-cxp)/rx,uy=(yp-cyp)/ry;            /* the start on the unit circle */
    double vx=(-xp-cxp)/rx,vy=(-yp-cyp)/ry;          /* the end */
    double theta=atan2(uy,ux);
    double sweep_angle=atan2(ux*vy-uy*vx,ux*vx+uy*vy);
    if (!sweep && sweep_angle>0) sweep_angle-=2*3.14159265358979323846;
    else if (sweep && sweep_angle<0) sweep_angle+=2*3.14159265358979323846;
    double length=fmax(rx,ry)*fabs(sweep_angle);
    int steps=(int)fmin(128,ceil(sqrt(4*scale*length))+1);
    svg_point prev=from;
    for (int j=1;j<=steps;j++) {
        double t=theta+sweep_angle*j/steps,px=rx*cos(t),py=ry*sin(t);
        svg_point next={cx+cp*px-sp*py,cy+sp*px+cp*py};
        if (j==steps) next=to;
        if (!edge(path,prev,next)) return false;
        prev=next;
    }
    return true;
}

/* Path data: every command of SVG 1.1 (M, L, H, V, C, S, Q, T, A, Z
 * and the lowercase relative forms), implicit repetitions of the last
 * command, and a moveto that keeps its subpaths open for line
 * segments. */
static bool path_parse(svg_path *path,const char *s,double scale)
{
    if (!s) return false;
    svg_point cur={0},start={0},ctrl={0};
    char command=0,last=0; /* last: the curve family before this segment */
    bool started=false;
    for (;;) {
        s=space(s);
        if (!*s) break;
        if (strchr("MmLlHhVvCcSsQqTtAaZz",*s)) command=*s++;
        else if (!command) return false;
        bool relative=command>='a';
        char op=relative ? command-'a'+'A' : command;
        if (!started && op!='M') return false;
        if (op=='Z') {
            if (!edge(path,cur,start)) return false;
            cur=start;
            command=0;
            last=0;
            continue;
        }
        int count=op=='C' ? 6 : op=='S' || op=='Q' ? 4 : op=='T' ? 2 : op=='A' ? 7 : op=='V' || op=='H' ? 1 : 2;
        double v[7];
        for (int i=0;i<count;i++) {
            s=space(s);
            if (*s==',') s++;
            if (op=='A' && (i==3 || i==4)) { /* the flags are one digit */
                if (*s!='0' && *s!='1') return false;
                v[i]=*s++-'0';
                s=space(s);
                continue;
            }
            if (!number(&s,&v[i])) return false;
            if (relative && op=='A') { /* only the endpoint is relative */
                if (i>=5) v[i]+=i==5 ? cur.x : cur.y;
            }
            else if (relative) v[i]+=(i%2 || op=='V') ? cur.y : cur.x;
            if (fabs(v[i])>65536) return false;
        }
        if (op=='A' && (v[0]<0 || v[1]<0)) return false;
        svg_point end=cur;
        if (op=='V') end.y=v[0];
        else if (op=='H') end.x=v[0];
        else end=(svg_point){v[count-2],v[count-1]};
        if (op=='M') {
            if (started && !edge(path,cur,start)) return false;
            started=true;
            start=end;
            command=relative ? 'l' : 'L';
            last=0;
        } else if (op=='C' || op=='S' || op=='Q' || op=='T') {
            bool cubic=op=='C' || op=='S';
            svg_point a,b=end; /* b: the second control point of a cubic */
            if (op=='C') a=(svg_point){v[0],v[1]},b=(svg_point){v[2],v[3]};
            else if (op=='S') {
                a=last=='C' ? (svg_point){2*cur.x-ctrl.x,2*cur.y-ctrl.y} : cur;
                b=(svg_point){v[0],v[1]};
            } else if (op=='Q') a=(svg_point){v[0],v[1]};
            else a=last=='Q' ? (svg_point){2*cur.x-ctrl.x,2*cur.y-ctrl.y} : cur;
            ctrl=cubic ? b : a;
            last=cubic ? 'C' : 'Q';
            svg_point prev=cur;
            double length=hypot(cur.x-a.x,cur.y-a.y)+(cubic ? hypot(a.x-b.x,a.y-b.y)+
                          hypot(b.x-end.x,b.y-end.y) : hypot(a.x-end.x,a.y-end.y));
            int steps=(int)fmin(128,ceil(sqrt(4*scale*length))+1);
            for (int j=1;j<=steps;j++) {
                double t=(double)j/steps;
                svg_point ab=mix(a,b,t),next=mix(mix(cur,a,t),ab,t);
                if (cubic) next=mix(next,mix(ab,mix(b,end,t),t),t);
                if (j==steps) next=end;
                if (!edge(path,prev,next)) return false;
                prev=next;
            }
        } else if (op=='A') {
            if (!path_arc(path,cur,v[0],v[1],v[2],v[3]!=0,v[4]!=0,end,scale)) return false;
            last=0;
        } else {
            if (!edge(path,cur,end)) return false;
            last=0;
        }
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
