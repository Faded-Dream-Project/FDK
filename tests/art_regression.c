#include <fdk/fdk.h>
#include <assert.h>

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
    fdk_font *f = fdk_font_load_default(16);
    assert(f);
    fdk_text_span spans[] = {{f,"I",0xffffffff,0xff213849,true,false},
                             {f,"II",0xff70dac4,0,false,true}};
    int end = fdk_canvas_draw_spans(cv,10,70,spans,2);
    assert(end>10 && fdk_canvas_pixels(cv)[71*128+10]==0xffffffff);
    fdk_font_destroy(f);
    fdk_canvas_destroy(cv);
}
