/*
 * i18n_sample — Phase 4 message catalogs: text from a .fdkmo file,
 * plural forms picked by the language's rule, {n} substituted, and
 * (with a Hebrew-capable font) the RTL render from the Unicode slice.
 *
 * Loads examples/messages-ru.fdkmo by default (run from the repo
 * root), or $FDK_CATALOG. Prints every line it draws.
 */
#include <stdio.h>
#include <stdlib.h>

#include "args.h"
#include "fdk/fdk_i18n.h"

#define BG      FDK_RGB(0x14, 0x14, 0x20)
#define FG      FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT  FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM     FDK_RGB(0x50, 0x50, 0x64)

static void draw(fdk_canvas *cv, fdk_font *font, fdk_catalog *ru)
{
    fdk_canvas_clear(cv, BG);
    int lh = fdk_font_line_height(font);
    int y = 40 + fdk_font_ascent(font);
    char buf[256];

    fdk_canvas_draw_text(cv, font, 24, y, "FDK message catalogs", -1,
                         ACCENT);
    y += lh + 10;

    fdk_canvas_draw_text(cv, font, 24, y, "en: Hello, world", -1, FG);
    printf("en: Hello, world\n");
    y += lh;
    snprintf(buf, sizeof(buf), "ru: %s", fdk_catalog_get(ru, "hello"));
    fdk_canvas_draw_text(cv, font, 24, y, buf, -1, FG);
    printf("%s\n", buf);
    y += lh + 10;

    fdk_canvas_draw_text(cv, font, 24, y, "plural forms:", -1, DIM);
    y += lh;
    int counts[] = { 1, 3, 11, 101 };
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        fdk_catalog_getn(ru, "apples", counts[i], buf, sizeof(buf));
        fdk_canvas_draw_text(cv, font, 24, y, buf, -1, FG);
        printf("ru n=%d: %s\n", counts[i], buf);
        y += lh;
    }
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (args.font_size <= 0)
        args.font_size = 28;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    const char *cat_path = getenv("FDK_CATALOG");
    if (!cat_path || !*cat_path)
        cat_path = "examples/messages-ru.fdkmo";
    fdk_catalog *ru = fdk_catalog_load(cat_path);
    if (!ru) {
        fprintf(stderr, "fdk: %s (run from the repo root, or set "
                         "FDK_CATALOG)\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_font *font = args.font ? fdk_font_load(args.font, 0, args.font_size)
                               : fdk_font_load_default(args.font_size);
    if (!font) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_catalog_destroy(ru);
        fdk_shutdown();
        return 1;
    }
    fdk_font_info info;
    fdk_font_get_info(font, &info);
    printf("font: %s %s\n", info.family, info.style);

    fdk_window_desc desc = {
        .width = 520,
        .height = 400,
        .title = "FDK i18n sample",
        .app_id = "org.fadeddream.fdk.i18n",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_font_destroy(font);
        fdk_catalog_destroy(ru);
        fdk_shutdown();
        return 1;
    }

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(fdk_window_canvas(win), font, ru);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close
            && presented >= args.frames)
            break;
        if (args.dump && args.dump[0] && presented == 1) {
            fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump);
            break;
        }
        if (!fdk_wait_event(&ev, -1))
            continue;
        (void)ev;
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_catalog_destroy(ru);
    fdk_shutdown();
    return 0;
}
