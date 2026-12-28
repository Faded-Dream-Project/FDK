/*
 * icon_browser — the freedesktop.org icon theme lookup in practice: a
 * grid of named icons at several sizes from a theme, each found with
 * fdk_icon_theme_lookup and decoded with fdk_icon_theme_load (a bitmap
 * from the directory nearest the size, an SVG rendered at the size with
 * the text colour for currentColor), plus the symbolic form of every
 * name (fdk_icon_theme_load_symbolic: the name or name-symbolic,
 * recoloured with the theme's text colour, a bitmap kept as it is).
 * The theme is the one named by FDK_ICON_THEME, or the first argument.
 *
 * "icon_browser --list [theme]" needs no display: it prints the file of
 * every name and size and whether it loads.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"
#include "args.h"

static const char *const names[] = {
    "folder", "document", "edit-copy", "edit-paste", "edit-find", "go-home",
    "applications-system", "preferences-system", "system-search", "user-home",
    "computer", "image-x-generic", "text-x-generic", "audio-x-generic",
    "video-x-generic", "package-x-generic", "help-about", "mail-message-new"
};
static const int sizes[] = { 16, 32, 48, 64 };
#define N_NAMES (sizeof names / sizeof *names)
#define N_SIZES (sizeof sizes / sizeof *sizes)

static int list(const char *theme, fdk_color color)
{
    int found = 0, loaded = 0;
    for (size_t i = 0; i < N_NAMES; i++) {
        for (size_t s = 0; s < N_SIZES; s++) {
            char *path = fdk_icon_theme_lookup(theme, names[i], sizes[s]);
            printf("%s %d %s", names[i], sizes[s], path ? path : "-");
            free(path);
            fdk_image img;
            if (fdk_icon_theme_load(theme, names[i], sizes[s], color, &img) == 0) {
                printf(" %dx%d", img.w, img.h);
                fdk_image_free(&img);
                loaded++;
            } else {
                printf(" -");
            }
            if (s == 1) { /* the symbolic form once per name */
                printf("   symbolic");
                if (fdk_icon_theme_load_symbolic(theme, names[i], sizes[s], color, color, color,
                                                 color, &img) == 0) {
                    printf(" %dx%d", img.w, img.h);
                    fdk_image_free(&img);
                } else {
                    printf(" -");
                }
            }
            printf("\n");
            if (path)
                found++;
        }
    }
    printf("theme %s: %d found, %d loaded\n", theme, found, loaded);
    return found || loaded ? 0 : 1;
}

/* the shared flags that take a value */
static bool takes_value(const char *flag)
{
    static const char *const with_value[] = { "--backend", "--frames", "--dump", "--font", "--size",
                                              "--rgba", "--csd", "--threads", "--theme", NULL };
    for (int i = 0; with_value[i]; i++)
        if (!strcmp(flag, with_value[i]))
            return true;
    return false;
}

int main(int argc, char **argv)
{
    /* the theme and --list are this example's own arguments */
    const char *theme = NULL;
    bool list_only = false;
    int n = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
            theme = argv[++i];
        } else if (!strcmp(argv[i], "--list")) {
            list_only = true;
        } else if (argv[i][0] != '-' && !theme && !takes_value(argv[i - 1])) {
            theme = argv[i]; /* a bare name: the theme */
        } else {
            argv[n++] = argv[i];
        }
    }
    argv[n] = NULL;
    fdk_example_args args;
    if (!fdk_example_parse(&args, n, argv))
        return 2;
    if (!theme)
        theme = getenv("FDK_ICON_THEME");
    if (!theme || !*theme)
        theme = "hicolor";

    /* the listing needs no display (and so no theme colour: black) */
    if (list_only)
        return list(theme, 0xff000000);
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_design design;
    fdk_design_current(&design);

    fdk_window_desc desc = {
        .width = 720, .height = 520,
        .min_width = 320, .min_height = 200,
        .title = "FDK icon browser",
        .resizable = true,
        .csd = fdk_example_csd(&args),
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    char heading[128];
    snprintf(heading, sizeof heading,
             "Theme %s: %zu names at %zu sizes, the last column symbolic in the error colour",
             theme, N_NAMES, N_SIZES);
    fdk_widget *title = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(title, heading);
    fdk_widget_set_margin(title, 8);
    /* a scrolled viewport with one content column, as the widget gallery */
    fdk_widget *grid = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(grid, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget_set_scrolled(grid, true);
    fdk_widget_set_expand(grid, true);
    fdk_widget_set_margin(grid, 8);
    fdk_widget *rows = fdk_widget_add(grid, FDK_W_CONTAINER);
    fdk_widget_set_layout(rows, FDK_DIR_V, FDK_ALIGN_START, 4, 4);

    double scale = fdk_window_scale(win);
    int shown = 0;
    for (size_t i = 0; i < N_NAMES; i++) {
        fdk_widget *row = fdk_widget_add(rows, FDK_W_CONTAINER);
        fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_FILL, 16, 0);
        fdk_widget_set_margin(row, 4);
        fdk_widget *label = fdk_widget_add(row, FDK_W_LABEL);
        fdk_widget_set_text(label, names[i]);
        fdk_widget_set_size(label, (int)(200 * scale), (int)(64 * scale));
        for (size_t s = 0; s < N_SIZES; s++) {
            fdk_image img;
            fdk_widget *cell = fdk_widget_add(row, FDK_W_CONTAINER);
            fdk_widget_set_layout(cell, FDK_DIR_H, FDK_ALIGN_CENTER, 0, 0);
            fdk_widget_set_size(cell, (int)((sizes[s] + 8) * scale), (int)(72 * scale));
            bool ok = s == N_SIZES - 1
                          /* the last cell: the symbolic form, in the error
                           * colour to tell it from the plain icon */
                          ? fdk_icon_theme_load_symbolic(theme, names[i], sizes[s], design.error,
                                                         design.success, design.warning, design.error,
                                                         &img) == 0
                          : fdk_icon_theme_load(theme, names[i], sizes[s], design.theme.text, &img) == 0;
            if (ok) {
                fdk_widget *icon = fdk_widget_add(cell, FDK_W_IMAGE);
                fdk_widget_set_image(icon, &img);
                /* shown inside the cell, keeping the aspect ratio */
                double k = sizes[s] / (double)(img.w > img.h ? img.w : img.h);
                fdk_widget_set_size(icon, (int)(img.w * k * scale), (int)(img.h * k * scale));
                fdk_widget_set_image_scaled(icon, true);
                fdk_image_free(&img);
                shown++;
            } else {
                fdk_widget *missing = fdk_widget_add(cell, FDK_W_LABEL);
                fdk_widget_set_text(missing, "-");
            }
        }
    }
    fdk_widget_set_scroll(grid, 0);
    printf("theme %s: %d icons shown\n", theme, shown);

    fdk_event ev;
    int frame = 0;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        if (args.frames > 0 && ++frame >= args.frames)
            break;
        if (!fdk_wait_event(&ev, args.frames > 0 ? 16 : -1))
            continue;
        if (ev.type == FDK_EVENT_WINDOW_CLOSE ||
            (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
             (ev.as.key.sym == FDK_KEY_ESCAPE || ev.as.key.codepoint == 'q')))
            break;
        fdk_widget_dispatch(win, &ev);
    }
    if (args.dump)
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
