/* Pass a Noto Color Emoji CBDT font path. The font is not redistributed. */
#include <fdk/fdk.h>
#include <stdio.h>
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    fdk_font *font = fdk_font_load(argv[1],0,48);
    if (!font) { fprintf(stderr,"%s\n",fdk_last_error()); return 1; }
    fdk_canvas *cv = fdk_canvas_create(128,96);
    fdk_canvas_clear(cv,0);
    int end = fdk_canvas_draw_text(cv,font,4,64,"😀",-1,0xffffffff);
    int count = 0;
    for (int i = 0; i < 128*96; i++) {
        unsigned c = fdk_canvas_pixels(cv)[i];
        if (fdk_color_r(c) > fdk_color_b(c)+50) count++;
    }
    printf("color pixels %d, advance %d\n",count,end-4);
    fdk_canvas_destroy(cv);
    fdk_font_destroy(font);
    return count < 300 || end<=4;
}
