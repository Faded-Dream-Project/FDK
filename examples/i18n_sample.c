/*
 * i18n_sample — Phase 4 message catalogs: text from a .fdkmo file,
 * plural forms picked by the language's rule, {n} substituted, and
 * (with a Hebrew-capable font) the RTL render from the Unicode slice.
 *
 * Loads examples/messages-ru.fdkmo by default (run from the repo
 * root), or $FDK_CATALOG. Prints every line it draws.
 *
 * Interactive keys: r Russian catalog, e built-in English, +/- shift
 * the four plural counts one step (the rule's boundaries show live:
 * 1 яблоко / 3 яблока / 11 яблок in Russian, 1 apple / 2 apples in
 * English). The deterministic test layout (ru, 1/3/11/101) is what
 * --frames/--dump render.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "args.h"
#include "fdk/fdk_i18n.h"

#define BG      FDK_RGB(0x14, 0x14, 0x20)
#define FG      FDK_RGB(0xE8, 0xE8, 0xF0)
#define ACCENT  FDK_RGB(0x53, 0xE0, 0xD3)
#define DIM     FDK_RGB(0x50, 0x50, 0x64)

/* the lab state: the deterministic default (ru, 1/3/11/101) is what
 * the tests render; the keys shift it live */
static int g_lang;         /* 0 = ru catalog, 1 = built-in English */
static int g_offset;       /* added to every plural count */

/* English plural: rule "n != 1"; no file needed — the built-in strings */
static void en_getn(int n, char *buf, size_t cap)
{
    snprintf(buf, cap, "%d apple%s", n, n == 1 ? "" : "s");
}

static bool readable(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    fclose(f);
    return true;
}

/* The catalog is a data file, so a double-click launch (cwd = the exe
 * directory) must find it next to the executable, not only under the
 * repository root. FDK_CATALOG still overrides everything. */
static const char *catalog_path(const char *argv0, char *buf, size_t cap)
{
    const char *env = getenv("FDK_CATALOG");
    if (env && *env)
        return env;

    static const char *relative[] = {
        "examples/messages-ru.fdkmo",
        "messages-ru.fdkmo",
        NULL,
    };
    for (int i = 0; relative[i]; i++)
        if (readable(relative[i]))
            return relative[i];

    if (argv0 && *argv0) {
        const char *slash = strrchr(argv0, '/');
        const char *bslash = strrchr(argv0, '\\');
        if (bslash && (!slash || bslash > slash))
            slash = bslash;
        if (slash) {
            size_t dir_len = (size_t)(slash - argv0);
            if (dir_len < cap) {
                snprintf(buf, cap, "%.*s/messages-ru.fdkmo", (int)dir_len,
                         argv0);
                if (readable(buf))
                    return buf;
                snprintf(buf, cap,
                         "%.*s/../../../examples/messages-ru.fdkmo",
                         (int)dir_len, argv0);
                if (readable(buf))
                    return buf;
            }
        }
    }
    return "examples/messages-ru.fdkmo";
}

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
    snprintf(buf, sizeof(buf), "ru: %s",
             g_lang == 0 ? fdk_catalog_get(ru, "hello") : "Hello, world");
    fdk_canvas_draw_text(cv, font, 24, y, buf, -1, FG);
    printf("%s\n", buf);
    y += lh + 10;

    fdk_canvas_draw_text(cv, font, 24, y, "plural forms:", -1, DIM);
    y += lh;
    int counts[] = { 1, 3, 11, 101 };
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        int n = counts[i] + g_offset;
        char row[280];
        if (g_lang == 0) {
            fdk_catalog_getn(ru, "apples", n, row, sizeof(row));
            fdk_canvas_draw_text(cv, font, 24, y, row, -1, FG);
            printf("ru n=%d: %s\n", n, row);
        } else {
            en_getn(n, row, sizeof(row));
            fdk_canvas_draw_text(cv, font, 24, y, row, -1, FG);
            printf("en n=%d: %s\n", n, row);
        }
        y += lh;
    }
    snprintf(buf, sizeof(buf),
             "keys: r ru · e en · +/- counts %+d", g_offset);
    fdk_canvas_draw_text(cv, font, 24, y + 10, buf, -1, DIM);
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
    char cat_buf[1024];
    const char *cat_path = catalog_path(argv[0], cat_buf, sizeof cat_buf);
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
        .height = 430,
        .title = "FDK i18n sample",
        .app_id = "org.fadeddream.fdk.i18n",
        .resizable = true,
        .csd = fdk_example_csd(&args),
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
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            uint32_t cp = ev.as.key.codepoint;
            bool redraw = false;
            if (cp == 'r') {
                g_lang = 0;
                redraw = true;
            } else if (cp == 'e') {
                g_lang = 1;
                redraw = true;
            } else if (cp == '+') {
                g_offset++;
                redraw = true;
            } else if (cp == '-' || cp == '_') {
                g_offset--;
                redraw = true;
            }
            if (redraw) {
                printf("-- lang %s offset %+d\n",
                       g_lang == 0 ? "ru" : "en", g_offset);
                fflush(stdout);
            }
        }
    }
    fdk_window_destroy(win);
    fdk_font_destroy(font);
    fdk_catalog_destroy(ru);
    fdk_shutdown();
    return 0;
}
