/*
 * bitmap_font.c — embedded bitmap strikes: a font that carries bitmaps
 * (EBLC/EBDT, here a generated fixture) draws a glyph from the strike
 * whose pixel size is the font's, as the desktop rasterizers do, and
 * its outlines at every other size. The rows show the same glyphs at
 * the strike's size (16 px), at a size with no strike (15 px), through
 * the scaled strike of EBSC (48 px, every pixel a 3 x 3 block), and at
 * the strike's size with the bitmaps switched off.
 *
 *   bitmap_font [--font FONT_WITH_STRIKES]
 *
 * Without --font the fixture the build generates (build/ebdt.ttf next
 * to this program's directory) is used; without either, the default
 * font draws its outlines in every row and a line says so.
 */
#include "args.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define W 640
#define H 380

#define BG FDK_RGB(0x14, 0x14, 0x20)
#define FG FDK_RGB(0xE8, 0xE8, 0xF0)
#define DIM FDK_RGB(0x9A, 0x9A, 0xB0)
#define ACCENT FDK_RGB(0x53, 0xE0, 0xD3)

/* the fixture's glyphs: U+E000.. carry the bitmaps, A..E only outlines
 * (every glyph of the fixture is a square outline as well) */
#define LETTERS "\xEE\x80\x80 \xEE\x80\x81 \xEE\x80\x82 \xEE\x80\x83 \xEE\x80\x84 " \
    "\xEE\x80\x85 \xEE\x80\x86 \xEE\x80\x87 \xEE\x80\x88 \xEE\x80\x89 " \
    "\xEE\x80\x8A \xEE\x80\x8B \xEE\x80\x8C \xEE\x80\x8D \xEE\x80\x8E"
#define PLAIN "ABCDE"

/* the fixture next to this program (build/ebdt.ttf when the program is
 * in build/examples), or NULL */
static const char *fixture_path(void)
{
    static char path[4096];
    long n = -1;
#ifdef _WIN32
    n = (long)GetModuleFileNameA(NULL, path, (DWORD)sizeof path);
    if (n <= 0 || n >= (long)sizeof path)
        return NULL;
#elif defined(__linux__)
    n = (long)readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0)
        return NULL;
    path[n] = 0;
#else
    return NULL;
#endif
    /* the directory of the program, then its own directory */
    for (int i = 0; i < 2; i++) {
        char *slash = strrchr(path, '/');
        char *back = strrchr(path, '\\');
        if (back && (!slash || back > slash))
            slash = back;
        if (!slash)
            return NULL;
        *slash = 0;
    }
    size_t at = strlen(path);
    snprintf(path + at, sizeof path - at, "/ebdt.ttf");
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fclose(fp);
    return path;
}

static void draw(fdk_window *win, fdk_font *caption, fdk_font *fonts[4], const char *note)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    int top;
    fdk_window_content_rect(win, NULL, &top, NULL, NULL);
    fdk_canvas_clear(cv, BG);
    static const char *const labels[4] = {
        "16 px: the strike's bitmaps (the bitmap advances)",
        "15 px: no strike at this size, the outlines",
        "48 px: the strike scaled three times (EBSC)",
        "16 px with fdk_font_set_embedded_bitmaps(false): the outlines",
    };
    int x = 24, y = top + 8;
    if (*note) {
        fdk_canvas_draw_text(cv, caption, x, y + 14, note, -1, DIM);
        y += 28;
    }
    for (int i = 0; i < 4; i++) {
        fdk_font *f = fonts[i];
        fdk_canvas_draw_text(cv, caption, x, y + 12, labels[i], -1, i == 0 ? ACCENT : DIM);
        y += 16;
        if (f) {
            int h = fdk_font_line_height(f);
            fdk_canvas_draw_text(cv, f, x, y + h, LETTERS, -1, FG);
            /* the plain letters after the bitmaps: the outline squares */
            fdk_canvas_draw_text(cv, f, x + 300, y + h, PLAIN, -1, DIM);
            y += h + 14;
        } else {
            y += 40;
        }
    }
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_font *caption = fdk_font_load_default(14);
    if (!caption) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    /* the font with strikes: --font, the build's fixture, or the default
     * font (which has none: the outlines draw in every row) */
    const char *path = args.font ? args.font : fixture_path();
    char note[4200];
    if (path) {
        /* the file's name is enough (the build's fixture is a long path) */
        const char *base = strrchr(path, '/');
        const char *back = strrchr(path, '\\');
        if (back && (!base || back > base))
            base = back;
        snprintf(note, sizeof note, "%s: %s", base ? base + 1 : path,
                 args.font ? "(--font)" : "(the build's fixture)");
    } else {
        note[0] = 0;
    }
    fdk_font *fonts[4] = { NULL, NULL, NULL, NULL };
    static const double sizes[4] = { 16, 15, 48, 16 };
    for (int i = 0; i < 4; i++) {
        if (path)
            fonts[i] = fdk_font_load_px(path, 0, sizes[i]);
        if (!fonts[i])
            fonts[i] = fdk_font_load_default(sizes[i]);
        if (!fonts[i]) {
            fprintf(stderr, "fdk: %s\n", fdk_last_error());
            return 1;
        }
    }
    fdk_font_set_embedded_bitmaps(fonts[3], false);

    fdk_window_desc desc = {
        .width = W,
        .height = H,
        .min_width = W,
        .min_height = H,
        .title = "FDK embedded bitmaps",
        .app_id = "org.fadeddream.fdk.bitmap_font",
        .resizable = false,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(win, caption, fonts, note);
        if (!path)
            fdk_canvas_draw_text(fdk_window_canvas(win), caption, 24, 24,
                                 "no font with embedded bitmaps: --font names one "
                                 "(build/ebdt.ttf of the source tree's build)",
                                 -1, DIM);
        fdk_window_present(win);
        presented++;
        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;
        if (!fdk_wait_event(&ev, args.frames > 0 && !args.wait_close ? 16 : -1))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down && ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }
    int failed = 0;
    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        failed = 1;
    }
    fdk_window_destroy(win);
    for (int i = 0; i < 4; i++)
        fdk_font_destroy(fonts[i]);
    fdk_font_destroy(caption);
    fdk_shutdown();
    return failed;
}
