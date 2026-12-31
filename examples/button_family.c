/*
 * button_family — the button family of the widget set's second batch: a
 * toggle button, a menu button, a split button, a button box (placed at
 * the end, filling, or stacked) and the colour, font and file picker
 * buttons. The status line shows what each widget reported.
 */
#include "args.h"

static fdk_widget *status;

static void note(const char *what, int value)
{
    char msg[160];
    snprintf(msg, sizeof msg, "%s: %d", what, value);
    fdk_widget_set_text(status, msg);
}

static void toggled(fdk_widget *w, void *user)
{
    (void)user;
    note(fdk_widget_checked(w) ? "Toggle on" : "Toggle off", fdk_widget_checked(w));
}

static void chosen(fdk_widget *w, int item, void *user)
{
    (void)user;
    char what[32];
    snprintf(what, sizeof what, "%s chose", fdk_widget_text(w));
    note(what, item);
}

static void clicked(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    note("Split button's main part", 0);
}

static void box_chosen(fdk_widget *w, int response, void *user)
{
    (void)user;
    (void)w;
    note("Button box response", response);
}

static void colour_changed(fdk_widget *w, void *user)
{
    (void)user;
    char msg[64];
    snprintf(msg, sizeof msg, "Colour %s", fdk_widget_text(w));
    fdk_widget_set_text(status, msg);
}

static void font_changed(fdk_widget *w, void *user)
{
    (void)user;
    char msg[128];
    snprintf(msg, sizeof msg, "Font %s", fdk_widget_text(w));
    fdk_widget_set_text(status, msg);
}

static void file_changed(fdk_widget *w, void *user)
{
    (void)user;
    char msg[512];
    snprintf(msg, sizeof msg, "File %s", fdk_widget_file_button_path(w));
    fdk_widget_set_text(status, msg);
}

static fdk_widget *label(fdk_widget *root, const char *text)
{
    fdk_widget *l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, text);
    return l;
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
        .width = 520,
        .height = 520,
        .title = "FDK button family",
        .app_id = "org.fadeddream.fdk.buttons",
        .resizable = true,
        .min_width = 380,
        .min_height = 360,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);

    label(root, "Toggle, menu button and split button:");
    fdk_widget *row = fdk_widget_add(root, FDK_W_FLOW);
    fdk_widget *toggle = fdk_widget_add(row, FDK_W_TOGGLE);
    fdk_widget_set_text(toggle, "Bold");
    fdk_widget_set_handlers(toggle, &((fdk_widget_handlers){ .on_change = toggled }), NULL);

    fdk_widget *menu = fdk_widget_add(row, FDK_W_MENUBUTTON);
    fdk_widget_set_text(menu, "Options");
    fdk_widget_menu_button_add(menu, "First");
    fdk_widget_menu_button_add(menu, "Second");
    fdk_widget_menu_button_add(menu, "Third");
    fdk_widget_set_handlers(menu, &((fdk_widget_handlers){ .on_menu = chosen }), NULL);

    fdk_widget *split = fdk_widget_add(row, FDK_W_SPLITBUTTON);
    fdk_widget_set_text(split, "Save");
    fdk_widget_split_button_add(split, "Save now");
    fdk_widget_split_button_add(split, "Save a copy");
    fdk_widget_set_handlers(split, &(fdk_widget_handlers){ .on_menu = chosen,
                                                           .on_click = clicked },
                            NULL);

    label(root, "Button boxes: at the start, filling, stacked:");
    fdk_widget *box = fdk_widget_add(root, FDK_W_BUTTONBOX);
    fdk_widget_button_box_add(box, "Apply", 1);
    fdk_widget_button_box_add(box, "Cancel", 2);
    fdk_widget_button_box_add(box, "Help", 3);
    fdk_widget_set_handlers(box, &((fdk_widget_handlers){ .on_menu = box_chosen }), NULL);
    fdk_widget *fill = fdk_widget_add(root, FDK_W_BUTTONBOX);
    fdk_widget_button_box_add(fill, "Left", 10);
    fdk_widget_button_box_add(fill, "Right", 20);
    fdk_widget_set_size(fill, 480, 0); /* a fixed width lets the fill show */
    fdk_widget_set_label_align(fill, FDK_ALIGN_FILL);
    fdk_widget_set_handlers(fill, &((fdk_widget_handlers){ .on_menu = box_chosen }), NULL);
    fdk_widget *stack = fdk_widget_add(root, FDK_W_BUTTONBOX);
    fdk_widget_button_box_add(stack, "Up", 100);
    fdk_widget_button_box_add(stack, "Down", 200);
    fdk_widget_set_vertical(stack, true);
    fdk_widget_set_label_align(stack, FDK_ALIGN_CENTER);
    fdk_widget_set_handlers(stack, &((fdk_widget_handlers){ .on_menu = box_chosen }), NULL);

    label(root, "Picker buttons (the dialogs block until you decide):");
    fdk_widget *pickers = fdk_widget_add(root, FDK_W_FLOW);
    fdk_widget *colour = fdk_widget_add(pickers, FDK_W_COLORBUTTON);
    fdk_widget_color_button_set_color(colour, FDK_RGB(0x53, 0xE0, 0xD3));
    fdk_widget_set_handlers(colour, &((fdk_widget_handlers){ .on_change = colour_changed }),
                            NULL);
    fdk_widget *font = fdk_widget_add(pickers, FDK_W_FONTBUTTON);
    fdk_widget_font_button_set_font(font, "DejaVu Sans", 14);
    fdk_widget_set_handlers(font, &((fdk_widget_handlers){ .on_change = font_changed }),
                            NULL);
    fdk_widget *file = fdk_widget_add(pickers, FDK_W_FILEBUTTON);
    fdk_widget_file_button_set_filters(file, "Text\t*.txt\0All files\t*\0\0");
    fdk_widget_set_handlers(file, &((fdk_widget_handlers){ .on_change = file_changed }),
                            NULL);

    status = fdk_widget_add(root, FDK_W_STATUSBAR);
    fdk_widget_set_text(status, "Click a button.");

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        presented++;
        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;
        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        bool handled = fdk_widget_dispatch(win, &ev);
        if (!handled && ev.type == FDK_EVENT_KEY && ev.as.key.down
            && ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }
    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
