/*
 * text_editor — the first real FDK application (Phase 7): multi-tab
 * editing on the FDK_W_TEXTEDIT widget, settings persisted through the
 * key-value store (window geometry, wrap preference), files opened and
 * saved through the FDK file dialog, notifications on the session bus
 * (or the FDK toast when no daemon is running).
 *
 * The whole app is FDK: widgets, chrome, dialogs, settings — no second
 * library anywhere.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

#define MAX_TABS 8

typedef struct {
    fdk_widget *tabs;
    fdk_widget *edit[MAX_TABS];
    fdk_widget *page[MAX_TABS];
    char path[MAX_TABS][1024];
    bool modified[MAX_TABS];
    int count;
    fdk_settings *cfg;
    bool wrap;
    char last_dir[1024];
} editor;

static editor ed;
static fdk_window *main_win;

static void set_title(void)
{
    fdk_str title;
    fdk_str_init(&title);
    fdk_str_appendf(&title, "FDK Editor");
    for (int i = 0; i < ed.count; i++) {
        if (!ed.modified[i])
            continue;
        fdk_str_clear(&title);
        fdk_str_appendf(&title, "FDK Editor — modified");
        break;
    }
    fdk_window_set_title(main_win, title.data);
    fdk_str_free(&title);
}

static void on_edit(fdk_widget *w, void *user)
{
    (void)w;
    int i = (int)(intptr_t)user;
    if (!ed.modified[i]) {
        ed.modified[i] = true;
        set_title();
    }
}

static int new_tab(const char *path, const char *content)
{
    if (ed.count >= MAX_TABS)
        return -1;
    int i = ed.count++;
    fdk_widget *page = fdk_widget_add(fdk_widget_parent(ed.tabs),
                                      FDK_W_CONTAINER);
    fdk_widget_set_layout(page, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *e = fdk_widget_add(page, FDK_W_TEXTEDIT);
    ed.edit[i] = e;
    ed.page[i] = page;
    fdk_widget_set_expand(page, true);
    fdk_widget_set_expand(e, true);
    fdk_widget_textedit_set_wrap(e, ed.wrap);
    fdk_widget_set_text(e, content ? content : "");
    fdk_widget_handlers h = { 0 };
    h.on_edit = on_edit;
    fdk_widget_set_handlers(e, &h, (void *)(intptr_t)i);

    fdk_str label;
    fdk_str_init(&label);
    if (path && *path) {
        const char *base = strrchr(path, '/');
        fdk_str_append(&label, base ? base + 1 : path, (size_t)-1);
        snprintf(ed.path[i], sizeof(ed.path[i]), "%s", path);
    } else {
        fdk_str_appendf(&label, "untitled %d", i + 1);
        ed.path[i][0] = '\0';
    }
    int idx = fdk_widget_tabs_add(ed.tabs, label.data, true);
    fdk_str_free(&label);
    fdk_widget_tabs_set_page(ed.tabs, idx, page);
    fdk_widget_tabs_select(ed.tabs, idx);
    return i;
}

static void do_open(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    fdk_dialog_desc desc = {
        .title = "Open file",
        .start_dir = ed.last_dir[0] ? ed.last_dir : NULL,
    };
    char path[1024];
    if (!fdk_dialog_open_file(NULL, &desc, path, sizeof(path)))
        return;
    FILE *f = fopen(path, "r");
    if (!f) {
        fdk_notify(NULL, "FDK Editor", "Cannot open the file", 4000);
        return;
    }
    static char buf[256 * 1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    int i = new_tab(path, buf);
    if (i >= 0) {
        snprintf(ed.last_dir, sizeof(ed.last_dir), "%s", path);
        char *slash = strrchr(ed.last_dir, '/');
        if (slash)
            *slash = '\0';
        set_title();
    }
}

static void do_save_as(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    int sel = fdk_widget_tabs_selected(ed.tabs);
    if (sel < 0)
        return;
    fdk_dialog_desc desc = {
        .title = "Save as",
        .start_dir = ed.last_dir[0] ? ed.last_dir : NULL,
        .suggested = "untitled.txt",
        .filters = "Text\t*.txt;*.md;*.c;*.h\0All files\t*\0\0",
    };
    char path[1024];
    if (!fdk_dialog_save_file(NULL, &desc, path, sizeof(path)))
        return;
    FILE *f = fopen(path, "w");
    if (!f) {
        fdk_notify(NULL, "FDK Editor", "Cannot write the file", 4000);
        return;
    }
    fputs(fdk_widget_text(ed.edit[sel]), f);
    fclose(f);
    snprintf(ed.path[sel], sizeof(ed.path[sel]), "%s", path);
    ed.modified[sel] = false;
    fdk_widget_textedit_set_modified(ed.edit[sel], false);
    set_title();
    fdk_notify(NULL, "FDK Editor", path, 4000);
}

static void toggle_wrap(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    ed.wrap = !ed.wrap;
    for (int i = 0; i < ed.count; i++)
        fdk_widget_textedit_set_wrap(ed.edit[i], ed.wrap);
    if (ed.cfg) {
        fdk_settings_set_bool(ed.cfg, "wrap", ed.wrap);
        fdk_settings_save(ed.cfg);
    }
}

static void on_open_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    do_open(NULL, NULL);
}

static void on_save_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    do_save_as(NULL, NULL);
}

static void on_wrap_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    toggle_wrap(NULL, NULL);
}

static void on_quit_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    fdk_window_set_should_close(main_win);
}

static void open_path(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    static char buf[256 * 1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    int i = new_tab(path, buf);
    if (i >= 0)
        set_title();
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    ed.wrap = true;
    ed.cfg = fdk_settings_open("fdk-editor");

    fdk_window_desc desc = {
        .width = fdk_settings_get_int(ed.cfg, "width", 720),
        .height = fdk_settings_get_int(ed.cfg, "height", 520),
        .title = "FDK Editor",
        .app_id = "org.fadeddream.fdk.editor",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    main_win = win;
    ed.wrap = fdk_settings_get_bool(ed.cfg, "wrap", true);

    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    /* the toolbar: buttons until the menubar widget lands (declared,
     * not yet implemented — see Roadmap.md) */
    fdk_widget *bar = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(bar, FDK_DIR_H, FDK_ALIGN_START, 0, 6);
    fdk_widget *b_open = fdk_widget_add(bar, FDK_W_BUTTON);
    fdk_widget_set_text(b_open, "Open...");
    fdk_widget *b_save = fdk_widget_add(bar, FDK_W_BUTTON);
    fdk_widget_set_text(b_save, "Save as...");
    fdk_widget *b_wrap = fdk_widget_add(bar, FDK_W_BUTTON);
    fdk_widget_set_text(b_wrap, "Toggle wrap");
    fdk_widget *b_quit = fdk_widget_add(bar, FDK_W_BUTTON);
    fdk_widget_set_text(b_quit, "Quit");

    fdk_widget_handlers bh = { 0 };
    bh.on_click = on_open_click;
    fdk_widget_set_handlers(b_open, &bh, NULL);
    bh.on_click = on_save_click;
    fdk_widget_set_handlers(b_save, &bh, NULL);
    bh.on_click = on_wrap_click;
    fdk_widget_set_handlers(b_wrap, &bh, NULL);
    bh.on_click = on_quit_click;
    fdk_widget_set_handlers(b_quit, &bh, NULL);

    /* the tab strip: its pages are siblings under the root, shown and
     * hidden by tabs_apply as the selection changes */
    ed.tabs = fdk_widget_add(root, FDK_W_TABS);

    new_tab(NULL, "");
    for (int a = 1; a < argc; a++)
        open_path(argv[a]);

    printf("editor: %d tab(s), wrap=%d, settings=%s\n", ed.count,
           ed.wrap ? 1 : 0,
           fdk_settings_get(ed.cfg, "wrap", NULL) ? "loaded" : "fresh");
    fflush(stdout);

    fdk_event ev;
    int frames = 0;
    while (!fdk_window_should_close(win) && frames < 3600) {
        fdk_widget_frame(win);
        /* the waited event is part of the loop: fdk_wait_event pops it
         * from the queue, so it must be dispatched here too (throwing it
         * away makes every click and keystroke that arrives while the
         * queue is empty disappear) */
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            fdk_widget_dispatch(win, &ev);
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
                ev.as.key.sym == FDK_KEY_ESCAPE)
                fdk_window_set_should_close(win);
        } while (fdk_next_event(&ev));
        frames++;
    }

    fdk_window_set_should_close(win);
    /* store the content size, not the canvas: the canvas also holds the
     * CSD title bar, and re-creating a window from it would add that
     * chrome again on every launch (the window grew each run) */
    int cx, cy, cw, ch;
    fdk_window_content_rect(win, &cx, &cy, &cw, &ch);
    fdk_settings_set_int(ed.cfg, "width", cw);
    fdk_settings_set_int(ed.cfg, "height", ch);
    fdk_settings_save(ed.cfg);
    fdk_settings_close(ed.cfg);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
