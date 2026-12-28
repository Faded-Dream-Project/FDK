#include <fdk/fdk.h>
#include <assert.h>
#include <stdlib.h>

/* pixels that differ from the white background, and a hash of the canvas */
static long count_ink(fdk_canvas *cv)
{
    long n=0;
    const uint32_t *px=fdk_canvas_pixels(cv);
    for (int i=0;i<128*96;i++) n+=px[i]!=0xffffffff;
    return n;
}

static unsigned long long hash_ink(fdk_canvas *cv)
{
    unsigned long long h=1469598103934665603ull;
    const unsigned char *b=(const unsigned char *)fdk_canvas_pixels(cv);
    for (size_t i=0;i<128*96*4;i++) { h^=b[i]; h*=1099511628211ull; }
    return h;
}

int main(void)
{
    fdk_canvas *cv = fdk_canvas_create(128,96);
    fdk_canvas_clear(cv,0);
    const char *icon = "<svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9' fill='currentColor'/></svg>";
    assert(fdk_canvas_draw_svg(cv,0,0,48,icon,0xff123456));
    assert(fdk_canvas_pixels(cv)[24*128+24]==0xff123456);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,"<svg viewBox='0 0 1 1'><script/></svg>",0));
    assert(!fdk_canvas_draw_svg(cv,0,0,48,"<svg viewBox='0 0 1 1'><rect width='nan'/></svg>",0));
    const char *path="<svg viewBox='0 0 24 24'><path fill='currentColor' fill-rule='evenodd' "
                     "d='M1,1 h22 v22 h-22 Z M8 8 L16 8 16 16 8 16z'/></svg>";
    assert(fdk_canvas_draw_svg(cv,52,0,48,path,0xff123456));
    assert(fdk_canvas_pixels(cv)[10*128+60]==0xff123456);
    assert(!fdk_canvas_pixels(cv)[24*128+76]);
    assert(fdk_canvas_draw_svg(cv,100,0,24,
        "<svg viewBox='0 0 24 24'><path d='M1 12 Q12 -6 23 12 C20 23 4 23 1 12Z'/></svg>",0));
    assert(fdk_canvas_pixels(cv)[12*128+112]==0xff000000);
    assert(!fdk_canvas_draw_svg(cv,0,0,24,
        "<svg viewBox='0 0 24 24'><path d='M1 1L0Z'/></svg>",0));
    /* the extended path commands: a semicircle through an arc, both sweep
     * directions; the small and the large arc between the same endpoints
     * split the disc between them */
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 12 A10 10 0 0 1 22 12 Z'/></svg>",0));
    assert(fdk_canvas_pixels(cv)[8*128+24]==0xff000000);
    assert(fdk_canvas_pixels(cv)[40*128+24]==0xffffffff);
    long upper=count_ink(cv);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M22 12 a10 10 0 0 1 -20 0 Z'/></svg>",0));
    assert(fdk_canvas_pixels(cv)[8*128+24]==0xffffffff);
    assert(fdk_canvas_pixels(cv)[40*128+24]==0xff000000);
    assert(count_ink(cv)==upper);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M6 12 A8 8 0 0 1 18 12 Z'/></svg>",0));
    long small_arc=count_ink(cv);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M6 12 A8 8 0 1 1 18 12 Z'/></svg>",0));
    long large_arc=count_ink(cv);
    assert(small_arc>100 && small_arc<300 && large_arc>500 && large_arc<800);
    assert(labs(small_arc+large_arc-805)<40);
    /* the arc of a zero radius is a line; a rotated ellipse closes */
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 2 A0 0 0 1 1 22 22 L2 22 Z'/></svg>",0));
    assert(fdk_canvas_pixels(cv)[16*128+8]==0xff000000);
    assert(fdk_canvas_pixels(cv)[8*128+16]==0xffffffff);
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 2 A-1 5 0 0 1 10 10'/></svg>",0));
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 2 A5 5 0 2 1 10 10'/></svg>",0));
    /* S and T continue the previous curve's control point: the same
     * picture as the curves written out */
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M1 12 C6 2 12 22 17 12 S23 2 23 12 Z'/></svg>",0));
    unsigned long long smooth=hash_ink(cv);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M1 12 C6 2 12 22 17 12 C22 2 23 2 23 12 Z'/></svg>",0));
    assert(hash_ink(cv)==smooth);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 12 Q7 2 12 12 T22 12 Z'/></svg>",0));
    smooth=hash_ink(cv);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 12 Q7 2 12 12 Q17 22 22 12 Z'/></svg>",0));
    assert(hash_ink(cv)==smooth);
    /* S and T without a curve before them are straight */
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M2 2 S10 2 22 2 L22 22 2 22 Z'/></svg>",0));
    assert(fdk_canvas_pixels(cv)[12*128+12]==0xff000000);
    assert(fdk_canvas_pixels(cv)[1*128+12]==0xffffffff);
    /* transforms: a translated rect is the rect elsewhere, matrix()
     * says the same, scale and rotation keep a disc a disc and turn a
     * tall rect into a wide one, a skew keeps the area */
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><rect x='2' y='2' width='8' height='8' fill='#ff0000'/></svg>",0));
    unsigned long long plain=hash_ink(cv);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><rect x='0' y='0' width='8' height='8' transform='translate(2 2)' "
        "fill='#ff0000'/></svg>",0));
    assert(hash_ink(cv)==plain);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><rect x='0' y='0' width='8' height='8' "
        "transform='matrix(1 0 0 1 2 2)' fill='#ff0000'/></svg>",0));
    assert(hash_ink(cv)==plain);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><circle cx='6' cy='6' r='5' transform='scale(2)'/></svg>",0));
    assert(labs(count_ink(cv)-1257)<130); /* a disc of radius 10 units: 314 unit squares, four pixels each */
    assert(fdk_canvas_pixels(cv)[24*128+24]==0xff000000);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><rect x='8' y='4' width='4' height='16' transform='rotate(90 10 12)'/></svg>",0));
    assert(fdk_canvas_pixels(cv)[24*128+16]==0xff000000 && fdk_canvas_pixels(cv)[24*128+6]==0xff000000);
    assert(fdk_canvas_pixels(cv)[24*128+2]==0xffffffff);
    assert(fdk_canvas_pixels(cv)[12*128+16]==0xffffffff);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><rect x='4' y='4' width='8' height='8' transform='skewX(45)'/></svg>",0));
    assert(labs(count_ink(cv)-256)<40);
    /* a path under a transform */
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 24 24'><path d='M0 0 h8 v8 h-8 Z' transform='translate(2 2)' fill='#ff0000'/></svg>",0));
    assert(hash_ink(cv)==plain);
    /* bad transforms and radii are refused */
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 1 1'><rect width='1' height='1' transform='rotate(90 4)'/></svg>",0));
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 1 1'><rect width='1' height='1' transform='scale()'/></svg>",0));
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 1 1'><rect width='1' height='1' transform='foo(1)'/></svg>",0));
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 1 1'><rect width='1' height='1' transform='matrix(1 2 3)'/></svg>",0));
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg(cv,0,0,48,
        "<svg viewBox='0 0 1 1'><path d='M0 0 L1 1' transform='skewX(nan)'/></svg>",0));
    /* a symbolic icon: every shape takes the foreground whatever its
     * own fill, the classes success, warning and error pick their
     * colours, a colour of 0 keeps the file's fill, an unknown class
     * changes nothing and a stroke is recoloured like a fill */
    const char *symbolic="<svg viewBox='0 0 24 24'>"
        "<rect x='1' y='1' width='6' height='6' fill='#00ff00'/>"
        "<rect x='9' y='1' width='6' height='6' fill='#00ff00' class='warning'/>"
        "<rect x='17' y='1' width='6' height='6' class='error symbolic'/>"
        "<rect x='1' y='9' width='6' height='6' fill='currentColor'/>"
        "<circle cx='18' cy='12' r='3' class='success'/>"
        "<path d='M1 17 h6 v6 h-6 z' fill='#0000ff'/>"
        "<line x1='9' y1='17' x2='15' y2='23' stroke='#00ff00' stroke-width='2'/></svg>";
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg(cv,0,0,48,symbolic,0xff123456));
    assert(fdk_canvas_pixels(cv)[4*128+4]==0xff00ff00);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg_symbolic(cv,0,0,48,symbolic,0xff123456,0xff00aa00,0xffaa8800,0xffcc0000));
    assert(fdk_canvas_pixels(cv)[4*128+4]==0xff123456);
    assert(fdk_canvas_pixels(cv)[4*128+24]==0xffaa8800);
    assert(fdk_canvas_pixels(cv)[4*128+40]==0xffcc0000);
    assert(fdk_canvas_pixels(cv)[24*128+4]==0xff123456);
    assert(fdk_canvas_pixels(cv)[24*128+36]==0xff00aa00);
    assert(fdk_canvas_pixels(cv)[40*128+4]==0xff123456);
    assert(fdk_canvas_pixels(cv)[40*128+24]==0xff123456);
    assert(fdk_canvas_pixels(cv)[40*128+40]==0xffffffff);
    fdk_canvas_clear(cv,0xffffffff);
    assert(fdk_canvas_draw_svg_symbolic(cv,0,0,48,symbolic,0xff123456,0,0,0));
    assert(fdk_canvas_pixels(cv)[4*128+24]==0xff00ff00); /* 0 keeps the file's fill */
    assert(fdk_canvas_pixels(cv)[4*128+40]==0xff000000);
    assert(fdk_canvas_pixels(cv)[24*128+36]==0xff000000); /* the default black fill, kept */
    fdk_canvas_clear(cv,0xffffffff);
    assert(!fdk_canvas_draw_svg_symbolic(cv,0,0,48,"<svg viewBox='0 0 1 1'><style/></svg>",0xff123456,0,0,0));
    assert(fdk_canvas_save_depth(cv)==0);
    fdk_font *f = fdk_font_load_default(16);
    assert(f);
    fdk_text_span spans[] = {{f,"I",0xffffffff,0xff213849,true,false},
                             {f,"II",0xff70dac4,0,false,true}};
    int end = fdk_canvas_draw_spans(cv,10,70,spans,2);
    assert(end>10 && fdk_canvas_pixels(cv)[71*128+10]==0xffffffff);
    fdk_font_destroy(f);
    fdk_canvas_destroy(cv);
}
