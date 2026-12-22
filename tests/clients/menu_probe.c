/* Press Ctrl+N, Ctrl+O or Ctrl+Q with the File menu closed. */
/*
 * menu_probe — a scripted driver for the FDK menu tests: it builds a
 * menu bar (File with separator + submenu, View with a check item) and
 * a standalone context menu, applies --do actions (presses, motion,
 * keys), and prints what fired. The suite asserts the printed state:
 * click-open, hover, keyboard walk, Enter fire, Escape close, Alt+F
 * mnemonic, item letter jump, check toggling, on_menu payloads.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

static fdk_window *probe_win;
static fdk_widget *file_menu, *view_menu, *sub_menu, *ctx_menu;
static int file_fired[8], view_fired[8], sub_fired[8], ctx_fired[8];
static int file_n, view_n, sub_n, ctx_n;

static void press(int x, int y, bool down)
{
    fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON, .window = probe_win };
    ev.as.button.x = x;
    ev.as.button.y = y;
    ev.as.button.button = 1;
    ev.as.button.down = down;
    fdk_widget_dispatch(probe_win, &ev);
}

static void move(int x, int y)
{
    fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION, .window = probe_win };
    ev.as.motion.x = x;
    ev.as.motion.y = y;
    fdk_widget_dispatch(probe_win, &ev);
}

static void key(uint32_t codepoint, uint32_t sym, uint32_t mods)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
    ev.as.key.down = true;
    ev.as.key.codepoint = codepoint;
    ev.as.key.sym = (fdk_key)sym;
    ev.as.key.mods = mods;
    fdk_widget_dispatch(probe_win, &ev);
}

static void on_file(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    if (file_n < 8)
        file_fired[file_n++] = item;
}

static void on_view(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    if (view_n < 8)
        view_fired[view_n++] = item;
}

static void on_sub(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    if (sub_n < 8)
        sub_fired[sub_n++] = item;
}

static void on_ctx(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    if (ctx_n < 8)
        ctx_fired[ctx_n++] = item;
}

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    /* CSD off: the probe clicks absolute window pixels, and FDK's own
     * title bar would swallow the top 34 px of them */
    fdk_window_desc desc = { .width = 500, .height = 300,
                             .title = "menu probe", .csd = FDK_CSD_OFF };
    probe_win = fdk_window_create(&desc);
    if (!probe_win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    fdk_widget *root = fdk_widget_create(probe_win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    fdk_widget *bar = fdk_widget_add(root, FDK_W_MENUBAR);

    file_menu = fdk_widget_menu_add(bar, "&File");
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_file;
    fdk_widget_set_handlers(file_menu, &h, NULL);
    fdk_widget_menu_item(file_menu, "&New", "Ctrl+N");   /* 0 */
    fdk_widget_menu_item(file_menu, "&Open", "Ctrl+O");  /* 1 */
    fdk_widget_menu_item_separator(file_menu);           /* 2 */
    fdk_widget_menu_item(file_menu, "&Quit", "Ctrl+Q");  /* 3 */

    view_menu = fdk_widget_menu_add(bar, "&View");
    h.on_menu = on_view;
    fdk_widget_set_handlers(view_menu, &h, NULL);
    fdk_widget_menu_item_check(view_menu, "&Wrap", NULL, true); /* 0 */
    fdk_widget_menu_item_radio(view_menu, "&One", NULL);        /* 1 */
    fdk_widget_menu_item_radio(view_menu, "T&wo", NULL);        /* 2 */

    /* submenu under File (a standalone menu attached as an item) */
    sub_menu = fdk_widget_menu_add(bar, "Rec&ent");
    h.on_menu = on_sub;
    fdk_widget_set_handlers(sub_menu, &h, NULL);
    fdk_widget_menu_item(sub_menu, "&First", NULL);
    fdk_widget_menu_item(sub_menu, "&Second", NULL);
    fdk_widget_menu_item_submenu(file_menu, "Rec&ent", sub_menu); /* 4 */

    ctx_menu = fdk_menu_create(probe_win);
    h.on_menu = on_ctx;
    fdk_widget_set_handlers(ctx_menu, &h, NULL);
    fdk_widget_menu_item(ctx_menu, "Select &all", NULL);   /* 0 */
    fdk_widget_menu_item_separator(ctx_menu);             /* 1 */
    fdk_widget_menu_item(ctx_menu, "&About", NULL);       /* 2 */

    /* layout + paint once so the bar's geometry is real */
    fdk_widget_frame(probe_win);
    fdk_widget_frame(probe_win);

    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--dump") == 0 && i + 1 < argc) {
            dump = argv[++i];
        } else if (strcmp(a, "--open-file") == 0) {
            press(20, 10, true);
            press(20, 10, false);
            move(20, 10);
        } else if (strcmp(a, "--hover-quit") == 0) {
            /* popup rows are 29px: New 27..52, Open 52..81, sep, Quit
             * 86..115, Rec&ent 115..144 (window y); 100 lands on Quit */
            move(24, 100);
        } else if (strcmp(a, "--enter") == 0) {
            key(0, FDK_KEY_ENTER, 0);
        } else if (strcmp(a, "--escape") == 0) {
            key(0, FDK_KEY_ESCAPE, 0);
        } else if (strcmp(a, "--alt-f") == 0) {
            key('f', FDK_KEY_NONE, FDK_MOD_ALT);
        } else if (strcmp(a, "--down") == 0) {
            key(0, FDK_KEY_DOWN, 0);
        } else if (strcmp(a, "--up") == 0) {
            key(0, FDK_KEY_UP, 0);
        } else if (strcmp(a, "--open-view") == 0) {
            press(70, 10, true);
            press(70, 10, false);
        } else if (strcmp(a, "--toggle-check") == 0) {
            /* open View via its mnemonic, walk to item 0, fire it */
            key('v', FDK_KEY_NONE, FDK_MOD_ALT);
            key(0, FDK_KEY_DOWN, 0);
            key(0, FDK_KEY_ENTER, 0);
        } else if (strcmp(a, "--hover-sub") == 0) {
            /* File popup rows: New 27..52, Open 52..77, sep, Quit
             * 82..107, Rec&ent 107..132 (window coords) */
            move(24, 130);
        } else if (strcmp(a, "--enter-sub") == 0) {
            /* submenu opened on hover: Down + Enter fires First */
            key(0, FDK_KEY_DOWN, 0);
            key(0, FDK_KEY_ENTER, 0);
        } else if (strcmp(a, "--letter-n") == 0) {
            /* with File open, plain 'n' fires &New (index 0) */
            key('f', FDK_KEY_NONE, FDK_MOD_ALT);
            key('n', FDK_KEY_NONE, 0);
        } else if (strcmp(a, "--ctx") == 0) {
            fdk_menu_context(probe_win, 100, 100, ctx_menu);
        } else if (strcmp(a, "--ctx-click-about") == 0) {
            press(20, 60, true);
            press(20, 60, false);
        }
    }
    (void)dump;

    fdk_widget_frame(probe_win);
    fdk_widget_frame(probe_win);

    printf("file_fired=");
    for (int i = 0; i < file_n; i++)
        printf("%d,", file_fired[i]);
    printf("\nview_fired=");
    for (int i = 0; i < view_n; i++)
        printf("%d,", view_fired[i]);
    printf("\nsub_fired=");
    for (int i = 0; i < sub_n; i++)
        printf("%d,", sub_fired[i]);
    printf("\nctx_fired=");
    for (int i = 0; i < ctx_n; i++)
        printf("%d,", ctx_fired[i]);
    printf("\nwrap_checked=%d radio2=%d\n",
           fdk_widget_menu_item_checked(view_menu, 0) ? 1 : 0,
           fdk_widget_menu_item_checked(view_menu, 2) ? 1 : 0);

    if (dump)
        fdk_canvas_write_ppm(fdk_window_canvas(probe_win), dump);

    fdk_window_destroy(probe_win);
    fdk_shutdown();
    return 0;
}
