/*
 * theme_preview — every themed widget in one window: a menu (popup,
 * closes on outside click), a text view, a list paired with a
 * scrollbar, checkbox and radios, plus metric scaling.
 *
 * FDK_THEME=<file> loads a .fdktheme; FDK_WIDGET_SCALE=<x.xx> scales
 * the theme metrics (font, padding, spacing); the "bigger metrics"
 * checkbox toggles 1.5x at runtime. Prints every interaction for the
 * self-tests: "theme: ...", "select: ...", "scroll: 0.xx", "scale: ...".
 */
#include "args.h"

static fdk_widget *popup, *list, *sbar, *tview, *g_open, *g_cb;
static fdk_window *g_win;

static void dump_rect(const char *name, fdk_widget *w)
{
    int x, y, wd, ht;
    fdk_widget_rect(w, &x, &y, &wd, &ht);
    printf("rect %s %d,%d %dx%d\n", name, x, y, wd, ht);
}

static void on_menu(fdk_widget *w, void *user)
{
    (void)user;
    const char *name = fdk_widget_text(w);
    fdk_theme theme;
    fdk_theme_default(&theme);
    if (strcmp(name, "Ink (dark accent)") == 0) {
        theme.accent = FDK_RGB(0x8A, 0xB4, 0xF8);
        theme.widget_bg = FDK_RGB(0x24, 0x24, 0x30);
        theme.window_bg = FDK_RGB(0x0D, 0x0D, 0x14);
    } else if (strcmp(name, "Paper (light)") == 0) {
        theme.window_bg = FDK_RGB(0xF4, 0xF2, 0xEC);
        theme.widget_bg = FDK_RGB(0xE8, 0xE4, 0xDA);
        theme.widget_bg_hover = FDK_RGB(0xDD, 0xD8, 0xCC);
        theme.widget_bg_active = FDK_RGB(0xD2, 0xCC, 0xBE);
        theme.text = FDK_RGB(0x1A, 0x1A, 0x18);
        theme.text_dim = FDK_RGB(0x60, 0x60, 0x58);
        theme.border = FDK_RGB(0x9A, 0x94, 0x86);
        theme.accent = FDK_RGB(0x2F, 0x6B, 0x4F);
    }
    fdk_widget_set_theme(g_win, &theme);
    fdk_widget_set_visible(popup, false);
    printf("theme: %s\n", name);
    fflush(stdout);
}

static void on_open(fdk_widget *w, void *user)
{
    (void)user;
    int x, y, ww, hh;
    fdk_widget_rect(w, &x, &y, &ww, &hh);
    fdk_widget_set_pos(popup, x, y + hh + 2);
    fdk_widget_set_visible(popup, true);
}

static void on_select(fdk_widget *w, void *user)
{
    (void)user;
    /* the list widget reports the selected row; the rows are the
     * theme key names added in build() */
    static const char *rows[] = {
        "window_bg", "widget_bg", "widget_bg_hover",
        "widget_bg_active", "border", "text", "text_dim", "accent",
        "font_size", "pad", "spacing", "FDK widgets",
        "themeable", "damage-driven", "retained tree", "grid layout",
        "scrollbar grab", "list rows", "text view wrap", "menu popups",
        "metric scale", "UTF-8 entry", "radio groups", "checkboxes",
        /* RTL: the row renders its Hebrew right-to-left (Phase 4) */
        "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D",
    };
    int sel = fdk_widget_selected(w);
    printf("select: %s\n",
           sel >= 0 && sel < (int)(sizeof(rows) / sizeof(rows[0]))
               ? rows[sel]
               : "?");
    fflush(stdout);
}

static void on_scroll(fdk_widget *w, void *user)
{
    (void)user;
    /* map 0..1 over the list's real scrollable range (the library
     * measured it during the last paint) */
    int max = fdk_widget_scroll_max(list);
    fdk_widget_set_scroll(list, (int)(fdk_widget_value(w) * max + 0.5));
    printf("scroll: %.2f\n", fdk_widget_value(w));
    fflush(stdout);
}

static void on_scale(fdk_widget *w, void *user)
{
    (void)user;
    bool on = fdk_widget_checked(w);
    fdk_widget_set_scale(g_win, on ? 1.5 : 1.0);
    printf("scale: %s\n", on ? "1.5" : "1.0");
    fflush(stdout);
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

    fdk_window_desc desc = {
        .width = 480,
        .height = 600,
        .min_width = 360, .min_height = 590,
        .title = "FDK theme preview",
        .app_id = "org.fadeddream.fdk.themepreview",
        .resizable = true,
    };
    g_win = fdk_window_create(&desc);
    if (!g_win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    fdk_widget *root = fdk_widget_create(g_win);
    if (getenv("FDK_THEME")) {
        fdk_theme theme;
        fdk_theme_default(&theme);
        if (fdk_theme_load(&theme, getenv("FDK_THEME")) == 0)
            fdk_widget_set_theme(g_win, &theme);
    }

    /* FILL: bar, tview and rows stretch to the window width */
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 12, 10);

    fdk_widget *bar = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(bar, FDK_DIR_H, FDK_ALIGN_START, 0, 8);
    fdk_widget *label = fdk_widget_add(bar, FDK_W_LABEL);
    fdk_widget_set_text(label, "Theme:");
    g_open = fdk_widget_add(bar, FDK_W_BUTTON);
    fdk_widget_set_text(g_open, "Choose...");
    fdk_widget_handlers ho = { .on_click = on_open };
    fdk_widget_set_handlers(g_open, &ho, NULL);

    fdk_widget *title = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(title, "Every themed widget");

    /* the list + scrollbar pair: drag or click scrolls the list */
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_FILL, 0, 8);
    list = fdk_widget_add(row, FDK_W_LIST);
    const char *rows[] = {
        "window_bg", "widget_bg", "widget_bg_hover",
        "widget_bg_active", "border", "text", "text_dim", "accent",
        "font_size", "pad", "spacing", "FDK widgets",
        "themeable", "damage-driven", "retained tree", "grid layout",
        "scrollbar grab", "list rows", "text view wrap", "menu popups",
        "metric scale", "UTF-8 entry", "radio groups", "checkboxes",
        /* RTL: the row renders its Hebrew right-to-left (Phase 4) */
        "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D \xD7\xA2\xD7\x95\xD7\x9C\xD7\x9D",
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        fdk_widget_list_add(list, rows[i]);
    fdk_widget_set_size(list, 170, 140);
    fdk_widget_handlers hl = { .on_click = on_select };
    fdk_widget_set_handlers(list, &hl, NULL);
    sbar = fdk_widget_add(row, FDK_W_SCROLLBAR);
    fdk_widget_set_size(sbar, 14, 0);
    fdk_widget_set_thumb(sbar, 0.5);
    fdk_widget_handlers hs = { .on_change = on_scroll };
    fdk_widget_set_handlers(sbar, &hs, NULL);

    tview = fdk_widget_add(root, FDK_W_TEXTVIEW);
    fdk_widget_set_text(
        tview,
        "A .fdktheme file is key = #rrggbb or key = number lines "
        "loaded over the defaults: FDK_THEME=/path/to/theme.fdktheme. "
        "Metric scaling (fonts, padding, spacing) is fdk_widget_set_scale; "
        "FDK_WIDGET_SCALE=1.5 sets it here at startup, and the "
        "'bigger metrics' checkbox toggles it at runtime.");
    fdk_widget_set_built_in_scrollbar(tview, true);
    fdk_widget_set_size(tview, 0, 96); /* width stretches (FILL) */

    g_cb = fdk_widget_add(root, FDK_W_CHECKBOX);
    fdk_widget_set_text(g_cb, "bigger metrics (1.5x)");
    if (getenv("FDK_WIDGET_SCALE"))
        fdk_widget_set_checked(g_cb, atof(getenv("FDK_WIDGET_SCALE")) == 1.5);
    fdk_widget_handlers hc = { .on_change = on_scale };
    fdk_widget_set_handlers(g_cb, &hc, NULL);

    /* the popup menu: added to the root LAST so it paints on top */
    popup = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(popup, FDK_DIR_V, FDK_ALIGN_START, 4, 2);
    const char *themes[] = { "Default", "Ink (dark accent)",
                             "Paper (light)" };
    for (size_t i = 0; i < sizeof(themes) / sizeof(themes[0]); i++) {
        fdk_widget *item = fdk_widget_add(popup, FDK_W_BUTTON);
        fdk_widget_set_text(item, themes[i]);
        fdk_widget_handlers hm = { .on_click = on_menu };
        fdk_widget_set_handlers(item, &hm, NULL);
    }
    fdk_widget_set_popup(popup, true);
    fdk_widget_set_visible(popup, false);

    if (getenv("FDK_WIDGET_SCALE"))
        fdk_widget_set_scale(g_win, atof(getenv("FDK_WIDGET_SCALE")));

    fdk_event ev;
    int presented = 0;
    if (getenv("FDK_WIDGET_DEBUG")) {
        fdk_widget_frame(g_win);
        dump_rect("open", g_open);
        dump_rect("list", list);
        dump_rect("sbar", sbar);
        dump_rect("tview", tview);
        dump_rect("cb", g_cb);
    }
    while (!fdk_window_should_close(g_win)) {
        int height;
        fdk_widget_rect(list, NULL, NULL, NULL, &height);
        int max = fdk_widget_scroll_max(list);
        if (max > 0) {
            fdk_widget_set_value(sbar, (double)fdk_widget_scroll(list) / max);
            fdk_widget_set_thumb(sbar, (double)height / (height + max));
        }
        fdk_widget_frame(g_win);
        presented++;
        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;
        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        fdk_widget_dispatch(g_win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down
            && ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    if (args.dump
        && fdk_canvas_write_ppm(fdk_window_canvas(g_win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(g_win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(g_win);
    fdk_shutdown();
    return 0;
}
