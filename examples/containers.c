/*
 * containers — the containers of the widget set's second batch: a stack
 * whose page a button box chooses, a revealer a toggle button opens and
 * a form of labelled fields.
 */
#include "args.h"

static fdk_widget *stack, *revealer;

static void switch_page(fdk_widget *box, int response, void *user)
{
    (void)box;
    (void)user;
    fdk_widget_stack_set_current(stack, response);
}

static void toggled(fdk_widget *toggle, void *user)
{
    (void)user;
    fdk_widget_revealer_set_reveal_child(revealer, fdk_widget_checked(toggle));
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
        .height = 520,
        .title = "FDK containers",
        .app_id = "org.fadeddream.fdk.containers",
        .resizable = true,
        .min_width = 360,
        .min_height = 360,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);

    fdk_widget *l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "A stack with a button box as its switcher:");
    fdk_widget *switcher = fdk_widget_add(root, FDK_W_BUTTONBOX);
    fdk_widget_button_box_add(switcher, "First", 0);
    fdk_widget_button_box_add(switcher, "Second", 1);
    fdk_widget_button_box_add(switcher, "Third", 2);
    fdk_widget_handlers hs = { 0 };
    hs.on_menu = switch_page;
    fdk_widget_set_handlers(switcher, &hs, NULL);
    stack = fdk_widget_add(root, FDK_W_STACK);
    fdk_widget_set_size(stack, 0, 90);
    for (int i = 0; i < 3; i++) {
        char text[32];
        snprintf(text, sizeof text, "Page %d", i + 1);
        fdk_widget *page = fdk_widget_add(stack, FDK_W_LABEL);
        fdk_widget_set_text(page, text);
    }

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "A revealer behind a toggle button:");
    fdk_widget *toggle = fdk_widget_add(root, FDK_W_TOGGLE);
    fdk_widget_set_text(toggle, "Show details");
    fdk_widget_handlers ht = { 0 };
    ht.on_change = toggled;
    fdk_widget_set_handlers(toggle, &ht, NULL);
    revealer = fdk_widget_add(root, FDK_W_REVEALER);
    fdk_widget *details = fdk_widget_add(revealer, FDK_W_LABEL);
    fdk_widget_set_text(details, "These details appear and disappear.");

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "A form:");
    fdk_widget *form = fdk_widget_add(root, FDK_W_FORM);
    fdk_widget_form_add(form, "Name", fdk_widget_add(form, FDK_W_ENTRY));
    fdk_widget_form_add(form, "Email address", fdk_widget_add(form, FDK_W_ENTRY));
    fdk_widget *date = fdk_widget_date_entry_new(form);
    fdk_widget_form_add(form, "Born", date);
    fdk_widget_form_add_row(form, fdk_widget_add(form, FDK_W_BUTTON));
    fdk_widget_set_text(fdk_widget_child_at(form, fdk_widget_child_count(form) - 1), "Send");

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
