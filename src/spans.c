#include "fdk/fdk.h"
#include <limits.h>
int fdk_canvas_draw_spans(fdk_canvas *cv, int x, int baseline,
                          const fdk_text_span *spans, size_t count)
{
    if (!cv || !spans || x < INT_MIN/64 || x > INT_MAX/64) return x;
    int pen = x * 64;
    for (size_t i = 0; i < count; i++) {
        const fdk_text_span *s = spans + i;
        if (!s->font || !s->text) continue;
        int advance = fdk_text_width_266(s->font,s->text,-1);
        int64_t end = (int64_t)pen + advance;
        if (end > INT_MAX-32 || end < INT_MIN) break;
        int width = (int)((end+32)>>6) - x;
        int ascent = fdk_font_ascent(s->font);
        int height = ascent + fdk_font_descent(s->font);
        if (s->background)
            fdk_canvas_fill_rect(cv,x,baseline-ascent,width,height,s->background);
        pen = fdk_canvas_draw_text_266(cv,s->font,pen,baseline,s->text,-1,s->foreground);
        if (s->underline)
            fdk_canvas_fill_rect(cv,x,baseline+1,width,1,s->foreground);
        if (s->strike)
            fdk_canvas_fill_rect(cv,x,baseline-ascent/3,width,1,s->foreground);
        x = (int)(((int64_t)pen+32)>>6);
    }
    return x;
}
