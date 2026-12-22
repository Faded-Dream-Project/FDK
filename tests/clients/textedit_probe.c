/*
 * textedit_probe — a scripted driver for the FDK_W_TEXTEDIT tests: it
 * builds one editor widget, applies the actions given with --do, and
 * prints the resulting state. The suite asserts the printed state
 * (typing, selection, undo/redo, clipboard, wrap) and dumps the canvas.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

static fdk_widget *edit;
static fdk_window *probe_win;

static void do_action(const char *a)
{
    char kind[32];
    const char *arg = strchr(a, ':');
    size_t kn = arg ? (size_t)(arg - a) : strlen(a);
    if (kn >= sizeof(kind))
        kn = sizeof(kind) - 1;
    memcpy(kind, a, kn);
    kind[kn] = '\0';
    if (arg)
        arg++;

    if (strcmp(kind, "type") == 0) {
        for (const char *p = arg; *p; p++) {
            fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
            ev.as.key.down = true;
            ev.as.key.codepoint = (unsigned char)*p;
            fdk_widget_dispatch(probe_win, &ev);
        }
    } else if (strcmp(kind, "enter") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.sym = FDK_KEY_ENTER;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "bs") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.sym = FDK_KEY_BACKSPACE;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "del") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.sym = FDK_KEY_DELETE;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "left") == 0 || strcmp(kind, "right") == 0 ||
               strcmp(kind, "up") == 0 || strcmp(kind, "down") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.sym = strcmp(kind, "left") == 0  ? FDK_KEY_LEFT
                        : strcmp(kind, "right") == 0 ? FDK_KEY_RIGHT
                        : strcmp(kind, "up") == 0    ? FDK_KEY_UP
                                                     : FDK_KEY_DOWN;
        ev.as.key.mods = strchr(a, 's') ? FDK_MOD_SHIFT : 0;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "home") == 0 || strcmp(kind, "end") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.sym = strcmp(kind, "home") == 0 ? FDK_KEY_HOME
                                                  : FDK_KEY_END;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "ctrl") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.codepoint = (unsigned char)arg[0];
        ev.as.key.mods = FDK_MOD_CTRL;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "shiftleft") == 0 ||
               strcmp(kind, "shiftright") == 0) {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = probe_win };
        ev.as.key.down = true;
        ev.as.key.sym = kind[5] == 'l' ? FDK_KEY_LEFT : FDK_KEY_RIGHT;
        ev.as.key.mods = FDK_MOD_SHIFT;
        fdk_widget_dispatch(probe_win, &ev);
    } else if (strcmp(kind, "select") == 0) {
        int s = 0, e = 0;
        sscanf(arg, "%d:%d", &s, &e);
        fdk_widget_textedit_select(edit, s, e);
    } else if (strcmp(kind, "wrap") == 0) {
        fdk_widget_textedit_set_wrap(edit, arg[0] == '1');
    } else if (strcmp(kind, "set") == 0) {
        fdk_widget_set_text(edit, arg);
    } else if (strcmp(kind, "caret_mark") == 0) {
        /* the set API moves the caret to the end: reset it */
        fdk_widget_textedit_select(edit, 0, 0);
    }
}

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = { .width = 400, .height = 200,
                             .title = "textedit probe" };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    probe_win = win;
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    edit = fdk_widget_add(root, FDK_W_TEXTEDIT);
    fdk_widget_set_size(edit, 396, 196);
    fdk_widget_textedit_set_wrap(edit, false);
    fdk_widget_focus(edit);

    const char *dump = NULL;
    bool interactive = true;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--do") == 0 && i + 1 < argc) {
            interactive = false; /* scripted self-test mode */
            do_action(argv[++i]);
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            interactive = false;
            dump = argv[++i];
        }
    }
    if (interactive)
        fdk_widget_set_text(edit,
                            "FDK text editor\n"
                            "\n"
                            "Type here. The command line drives the same "
                            "widget with --do actions.");

    /* two presents: the first lays out and paints, the second sends
     * the damage */
    fdk_widget_frame(win);
    fdk_window_present(win);
    fdk_widget_frame(win);
    fdk_window_present(win);

    int byte_pos = 0, line = 0, column = 0;
    fdk_widget_textedit_caret(edit, &byte_pos, &line, &column);
    printf("text=%s\n", fdk_widget_text(edit));
    printf("caret=%d line=%d column=%d\n", byte_pos, line, column);
    printf("modified=%d sel=%d\n",
           fdk_widget_textedit_modified(edit) ? 1 : 0,
           fdk_widget_selected(edit) >= 0);
    (void)fdk_widget_selected(edit);

    if (dump)
        fdk_canvas_write_ppm(fdk_window_canvas(win), dump);

    if (interactive) {
        fdk_event ev;
        while (!fdk_window_should_close(win)) {
            fdk_widget_frame(win);
            if (!fdk_wait_event(&ev, 16))
                continue;
            if (ev.type == FDK_EVENT_WINDOW_CLOSE)
                break;
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
                ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            fdk_widget_dispatch(win, &ev);
        }
    }

    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
