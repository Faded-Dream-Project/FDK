/*
 * input_widgets — the input widgets of the widget set's second batch: a
 * search field, an entry with completions, one with a validator, date
 * and time entries, a dial, a range slider and a key sequence editor.
 * The status line shows what the widgets reported.
 */
#include "args.h"

#include <string.h>

static fdk_widget *status;

static void report(const char *what, const char *value)
{
    char msg[256];
    snprintf(msg, sizeof msg, "%s: %s", what, value);
    fdk_widget_set_text(status, msg);
}

static void edited(fdk_widget *w, void *user)
{
    (void)user;
    report("Edited", fdk_widget_text(w));
}

static void changed(fdk_widget *w, void *user)
{
    (void)user;
    report("Changed", fdk_widget_text(w));
}

static void range_changed(fdk_widget *w, void *user)
{
    (void)user;
    double lo, hi;
    fdk_widget_range_get(w, &lo, &hi);
    char msg[64];
    snprintf(msg, sizeof msg, "%.2f .. %.2f", lo, hi);
    report("Range", msg);
}

static bool three_letters(fdk_widget *entry, const char *text, void *user)
{
    (void)entry;
    (void)user;
    return strlen(text) % 3 == 0; /* a playful rule: a length divisible by 3 */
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
        .height = 560,
        .title = "FDK input widgets",
        .app_id = "org.fadeddream.fdk.inputs",
        .resizable = true,
        .min_width = 400,
        .min_height = 400,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_widget *root = fdk_widget_create(win);

    fdk_widget *l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "Search field (type, then Clear):");
    fdk_widget *search = fdk_widget_search_field_new(root, NULL);
    fdk_widget_handlers h = { 0 };
    h.on_edit = edited;
    fdk_widget_set_handlers(search, &h, NULL);

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "Completions (type 'bl' or 'gr'):");
    fdk_widget *comp = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(comp, 220, 0);
    static const char *const fruits[] = { "apple", "apricot", "banana", "blackberry",
                                          "blueberry", "cherry", "grape", "grapefruit" };
    fdk_widget_entry_set_completions(comp, fruits, 8);
    fdk_widget_set_handlers(comp, &h, NULL);

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "Validator (a length divisible by 3 is valid):");
    fdk_widget *valid = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(valid, 220, 0);
    fdk_widget_entry_set_validator(valid, three_letters, NULL);
    fdk_widget_set_handlers(valid, &h, NULL);

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "Date and time entries (masked):");
    fdk_widget *when = fdk_widget_add(root, FDK_W_FLOW);
    fdk_widget *date = fdk_widget_date_entry_new(when);
    fdk_widget *time = fdk_widget_time_entry_new(when);
    fdk_widget_set_handlers(date, &h, NULL);
    fdk_widget_set_handlers(time, &h, NULL);

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "Dial (drag up and down) and range slider:");
    fdk_widget *row = fdk_widget_add(root, FDK_W_FLOW);
    fdk_widget *dial = fdk_widget_add(row, FDK_W_DIAL);
    fdk_widget_dial_set_value(dial, 0.4);
    fdk_widget_handlers hc = { 0 };
    hc.on_change = changed;
    fdk_widget_set_handlers(dial, &hc, NULL);
    fdk_widget *range = fdk_widget_add(row, FDK_W_RANGESLIDER);
    fdk_widget_set_size(range, 240, 0);
    fdk_widget_range_set(range, 0.2, 0.6);
    fdk_widget_handlers hr = { 0 };
    hr.on_change = range_changed;
    fdk_widget_set_handlers(range, &hr, NULL);

    l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, "Key sequence (click, then press a key combination):");
    fdk_widget *seq = fdk_widget_add(root, FDK_W_KEYSEQ);
    fdk_widget_keyseq_set(seq, FDK_MOD_CTRL, FDK_KEY_NONE, 'S');
    fdk_widget_set_handlers(seq, &hc, NULL);

    status = fdk_widget_add(root, FDK_W_STATUSBAR);
    fdk_widget_set_text(status, "Edit something.");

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
