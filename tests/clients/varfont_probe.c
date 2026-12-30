/* varfont_probe — the variable font API against the static faces of
 * the same family: the axes, the named instances, the ink extents and
 * the advances of a glyph at the extreme and a middle coordinate. */
#include <fdk/fdk.h>
#include <stdio.h>
#include <string.h>
#define VAR "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-VariableFont_wght.ttf"
#define BLACK "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Black.ttf"
#define REGULAR "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Regular.ttf"
#define SEMI "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-SemiBold.ttf"
static void extents(fdk_canvas *cv, int *l, int *t, int *r, int *b, int *ink)
{
    const fdk_color *px = fdk_canvas_pixels(cv);
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
    *l = w; *t = h; *r = -1; *b = -1; *ink = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fdk_color_r(px[y * w + x]) < 200) {
        if (x < *l) *l = x;
        if (x > *r) *r = x;
        if (y < *t) *t = y;
        if (y > *b) *b = y;
        (*ink)++;
    }
}
static void draw(fdk_canvas *cv, fdk_font *f, const char *text)
{
    fdk_canvas_clear(cv, 0xffffffff);
    fdk_set_shaper(FDK_SHAPER_BUILTIN);
    fdk_canvas_draw_text(cv, f, 40, 120, text, -1, 0xff000000);
}
int main(void)
{
    fdk_font *var = fdk_font_load_px(VAR, 0, 80);
    fdk_font *black = fdk_font_load_px(BLACK, 0, 80);
    fdk_font *regular = fdk_font_load_px(REGULAR, 0, 80);
    fdk_font *semi = fdk_font_load_px(SEMI, 0, 80);
    if (!var || !black || !regular || !semi) { printf("missing font\n"); return 1; }
    fdk_variation_axis axes[8];
    int n = fdk_font_variation_axes(var, axes, 8);
    printf("axes %d:", n);
    for (int i = 0; i < n; i++) printf(" %c%c%c%c %.0f..%.0f default %.0f", axes[i].tag >> 24, axes[i].tag >> 16 & 255, axes[i].tag >> 8 & 255, axes[i].tag & 255, axes[i].minimum, axes[i].maximum, axes[i].def);
    printf("\n");
    fdk_named_instance inst[16];
    int ni = fdk_font_named_instances(var, inst, 16);
    printf("instances %d:", ni);
    for (int i = 0; i < ni; i++) printf(" [%s %.0f]", inst[i].name, inst[i].values[0]);
    printf("\n");
    printf("static font axes: %d; set on static: %d\n", fdk_font_variation_axes(regular, axes, 8), fdk_font_set_variation(regular, axes[0].tag, 700));
    fdk_canvas *cv = fdk_canvas_create(200, 160), *ref = fdk_canvas_create(200, 160);
    const char *texts[] = {"A", "o", "5", "\xe4\xb8\xad"};
    for (int pass = 0; pass < 3; pass++) {
        fdk_font *stat = pass == 0 ? regular : pass == 1 ? semi : black;
        double w = pass == 0 ? 400 : pass == 1 ? 600 : 900;
        if (pass == 0) fdk_font_set_named_instance(var, 2); else fdk_font_set_variation(var, axes[0].tag, w);
        printf("wght %.0f (instance %d, named \"%s\"):\n", fdk_font_variation(var, axes[0].tag), pass, pass == 0 ? inst[2].name : "-");
        for (int t = 0; t < 4; t++) {
            int l1, t1, r1, b1, k1, l2, t2, r2, b2, k2;
            draw(cv, var, texts[t]); draw(ref, stat, texts[t]);
            extents(cv, &l1, &t1, &r1, &b1, &k1); extents(ref, &l2, &t2, &r2, &b2, &k2);
            int adv_v = fdk_text_width_266(var, texts[t], -1), adv_s = fdk_text_width_266(stat, texts[t], -1);
            fdk_set_shaper(FDK_SHAPER_HARFBUZZ);
            int adv_hb = fdk_text_width_266(var, texts[t], -1);
            printf("  '%s' var ink x %d..%d y %d..%d (%d px) adv %.3f | static x %d..%d y %d..%d (%d px) adv %.3f | harfbuzz %.3f\n",
                   texts[t], l1, r1, t1, b1, k1, adv_v / 64.0, l2, r2, t2, b2, k2, adv_s / 64.0, adv_hb / 64.0);
        }
    }
    return 0;
}
