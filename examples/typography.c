/* Pass a CBDT/CBLC emoji font as argv[1] to include color glyphs. */
#include <fdk/fdk.h>
#include <stdio.h>
int main(int argc, char **argv)
{
    fdk_font *body = fdk_font_load_default(22);
    fdk_font *emoji = argc>1 ? fdk_font_load(argv[1],0,32) : NULL;
    fdk_canvas *cv = fdk_canvas_create(500,120);
    if (!cv || !body || (argc>1 && !emoji)) return 1;
    fdk_canvas_clear(cv,0xff152332);
    const char *icon = "<svg viewBox='0 0 24 24'>"
        "<rect x='1' y='1' width='22' height='22' rx='5' fill='currentColor'/>"
        "<path d='M4 8 L12 14 20 8 V17 H4 Z' fill='#152332'/></svg>";
    if (!fdk_canvas_draw_svg(cv,30,40,40,icon,0xff70dac4)) return 1;
    fdk_text_span run[] = {
        {body,"Inbox   ",0xffeeeeee,0,false,false},
        {body,"2 unread",0xff70dac4,0xff213849,true,false},
        {body,"    archived  ",0xffa3afbf,0,false,true},
        {emoji,"😀",0xffffffff,0,false,false}
    };
    fdk_canvas_draw_spans(cv,90,68,run,4);
    int status = fdk_canvas_write_ppm(cv,"typography.ppm");
    fdk_canvas_destroy(cv);
    fdk_font_destroy(body);
    if (emoji) fdk_font_destroy(emoji);
    return status;
}
