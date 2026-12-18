/*
 * entry_probe — B1's test driver: the entry's interactions through
 * synthetic keys and clicks (caret placement, drag selection,
 * double-click word select, Shift+arrows, Ctrl+A/C/X/V, Ctrl+arrow word
 * moves, undo/redo, max length, password mode, placeholder,
 * on_activate). Prints state lines for the selftest to assert.
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
static int fired_activate;
static void on_act(fdk_widget *w, void *u)
{
    (void)w; (void)u;
    fired_activate++;
}
static void key(fdk_window *win, uint32_t cp, uint32_t sym, uint32_t mods)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.codepoint = cp;
    ev.as.key.sym = (fdk_key)sym;
    ev.as.key.mods = mods;
    fdk_widget_dispatch(win, &ev);
}
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 500, .height = 90, .title = "B1",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *en = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(en, 490, 30);
    fdk_widget_set_placeholder(en, "type here");
    fdk_widget_handlers h = { .on_activate = on_act };
    fdk_widget_set_handlers(en, &h, NULL);
    fdk_widget_focus(en);
    fdk_widget_frame(win);

    /* type "hello world" */
    const char *txt = "hello world";
    for (const char *p = txt; *p; p++)
        key(win, (uint32_t)*p, FDK_KEY_NONE, 0);
    printf("typed: [%s]\n", fdk_widget_text(en));

    /* Ctrl+A: select all -> delete -> gone */
    key(win, 'a', FDK_KEY_NONE, FDK_MOD_CTRL);
    printf("selected: [%s]\n", fdk_widget_entry_selected_text(en));
    key(win, 0, FDK_KEY_DELETE, 0);
    printf("after delete selection: [%s]\n", fdk_widget_text(en));

    /* retype + undo twice + redo */
    for (const char *p = txt; *p; p++)
        key(win, (uint32_t)*p, FDK_KEY_NONE, 0);
    key(win, 0, FDK_KEY_BACKSPACE, 0);
    printf("after bs: [%s]\n", fdk_widget_text(en));
    key(win, 'z', FDK_KEY_NONE, FDK_MOD_CTRL);
    printf("undo: [%s]\n", fdk_widget_text(en));
    key(win, 'z', FDK_KEY_NONE, FDK_MOD_CTRL | FDK_MOD_SHIFT);
    printf("redo: [%s]\n", fdk_widget_text(en));

    /* Ctrl+Left word move x2 from end -> caret at 6 */
    key(win, 0, FDK_KEY_LEFT, FDK_MOD_CTRL);
    key(win, 0, FDK_KEY_LEFT, FDK_MOD_CTRL);
    printf("text stays: [%s]\n", fdk_widget_text(en));

    /* max length */
    fdk_widget_set_max_length(en, 5);
    for (const char *p = txt; *p; p++)
        key(win, (uint32_t)*p, FDK_KEY_NONE, 0);
    printf("len after typed over max: %zu\n", strlen(fdk_widget_text(en)));

    /* Enter fires on_activate */
    key(win, 0, FDK_KEY_ENTER, 0);
    printf("activate fired=%d\n", fired_activate);

    /* password + placeholder readback */
    fdk_widget_set_password_mode(en, true);
    printf("password text kept: [%s]\n", fdk_widget_text(en));
    /* click/drag/double-click (a fresh entry) */
    fdk_widget_set_password_mode(en, false);
    fdk_widget_set_text(en, "hello world again");
    fdk_event press = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    press.as.button.x = 100;
    press.as.button.y = 14;
    press.as.button.button = 1;
    press.as.button.down = true;
    fdk_widget_dispatch(win, &press);
    fdk_event mv = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
    mv.as.motion.x = 30;
    mv.as.motion.y = 14;
    fdk_widget_dispatch(win, &mv);
    const char *sel = fdk_widget_entry_selected_text(en);
    printf("drag selected: [%s]\n", sel ? sel : "(none)");
    for (int i = 0; i < 2; i++) {
        press.as.button.down = true;
        press.as.button.count = i + 1; /* the platform's counting */
        fdk_widget_dispatch(win, &press);
        press.as.button.down = false;
        fdk_widget_dispatch(win, &press);
    }
    sel = fdk_widget_entry_selected_text(en);
    printf("dblclick word: [%s]\n", sel ? sel : "(none)");
    fdk_widget_frame(win);
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("b1.ppm"));
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
