/*
 * display_widgets — the display widgets of the widget set's second
 * batch: a spinner and an indeterminate progress bar animated by the
 * frame clock, a level bar filling (continuous and in blocks, one
 * upright), a seven-segment number counting, info bars of every kind
 * whose buttons and close boxes fire handlers, and a rich text label
 * whose links react to the pointer and the keyboard.
 *
 * The frame clock drives the spinner and the progress bar on its own;
 * the level bar and the number follow a frame callback of their own.
 * With reduced motion (FDK_REDUCE_MOTION=1) the spinner rests and the
 * numbers still update.
 */
#include "args.h"

#include <math.h>

static fdk_widget *level, *blocks, *upright, *lcd, *status;
static int64_t start_us;

static bool tick(fdk_window *win, const fdk_frame_times *times, void *user)
{
    (void)win;
    (void)times;
    (void)user;
    double t = (double)(fdk_time_us() - start_us) / 1e6;
    double wave = 0.5 + 0.5 * sin(t * 1.5);
    fdk_widget_level_set_value(level, wave);
    fdk_widget_level_set_value(blocks, wave);
    fdk_widget_level_set_value(upright, 1.0 - wave);
    fdk_widget_lcd_set_value(lcd, 1000.0 + t * 123.0);
    return true;
}

static void on_menu(fdk_widget *w, int item, void *user)
{
    (void)user;
    char msg[128];
    snprintf(msg, sizeof msg, "%s: response %d", fdk_widget_text(w), item);
    fdk_widget_set_text(status, msg);
}

static void on_close(fdk_widget *w, int item, void *user)
{
    (void)item;
    (void)user;
    fdk_widget_infobar_set_revealed(w, false);
    fdk_widget_set_text(status, "The info bar was closed (on_close).");
}

static void on_link(fdk_widget *w, int item, void *user)
{
    (void)user;
    const char *uri = fdk_widget_richtext_link_uri(w, item);
    char msg[160];
    snprintf(msg, sizeof msg, "Link %d: %s", item, uri ? uri : "?");
    fdk_widget_set_text(status, msg);
}

static fdk_widget *label(fdk_widget *root, const char *text)
{
    fdk_widget *l = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(l, text);
    return l;
}

static fdk_widget *infobar(fdk_widget *root, fdk_infobar_kind kind, const char *text,
                           const char *button, int response, bool close_box)
{
    fdk_widget *bar = fdk_widget_add(root, FDK_W_INFOBAR);
    fdk_widget_set_text(bar, text);
    fdk_widget_infobar_set_kind(bar, kind);
    if (button)
        fdk_widget_infobar_add_button(bar, button, response);
    fdk_widget_infobar_set_show_close_button(bar, close_box);
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_menu;
    h.on_close = on_close;
    fdk_widget_set_handlers(bar, &h, NULL);
    return bar;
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
        .width = 560,
        .height = 760,
        .title = "FDK display widgets",
        .app_id = "org.fadeddream.fdk.display",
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

    /* busy indicators: the frame clock animates them */
    label(root, "Spinner and indeterminate progress (animated by the frame clock):");
    fdk_widget *row = fdk_widget_add(root, FDK_W_FLOW);
    fdk_widget *spinner = fdk_widget_add(row, FDK_W_SPINNER);
    fdk_widget_set_indeterminate(spinner, true);
    fdk_widget_set_size(spinner, 28, 28);
    fdk_widget *busy = fdk_widget_add(row, FDK_W_PROGRESS);
    fdk_widget_set_indeterminate(busy, true);
    fdk_widget_set_size(busy, 220, 14);
    fdk_widget *still = fdk_widget_add(row, FDK_W_SPINNER);
    fdk_widget_set_size(still, 28, 28); /* not indeterminate: nothing drawn */

    label(root, "Level bars: continuous, four blocks, upright and inverted:");
    level = fdk_widget_add(root, FDK_W_LEVELBAR);
    blocks = fdk_widget_add(root, FDK_W_LEVELBAR);
    fdk_widget_level_set_blocks(blocks, 4);
    fdk_widget *columns = fdk_widget_add(root, FDK_W_FLOW);
    upright = fdk_widget_add(columns, FDK_W_LEVELBAR);
    fdk_widget_set_vertical(upright, true);
    fdk_widget_set_size(upright, 10, 80);
    fdk_widget *inverted = fdk_widget_add(columns, FDK_W_LEVELBAR);
    fdk_widget_level_set_inverted(inverted, true);
    fdk_widget_level_set_value(inverted, 0.7);
    fdk_widget_set_size(inverted, 160, 10);

    label(root, "Seven-segment number (six digits, one decimal):");
    lcd = fdk_widget_add(root, FDK_W_LCD);
    fdk_widget_lcd_set_digits(lcd, 6, 1);

    label(root, "Info bars:");
    infobar(root, FDK_INFOBAR_INFO, "The file was saved.", "Open", 1, true);
    infobar(root, FDK_INFOBAR_WARNING, "The battery is low.", NULL, 0, false);
    infobar(root, FDK_INFOBAR_ERROR, "The connection was lost.", "Retry", 7, true);
    infobar(root, FDK_INFOBAR_QUESTION, "Save the changes before closing?", "Save", 10, true);
    infobar(root, FDK_INFOBAR_OTHER, "A plain message.", NULL, 0, false);

    label(root, "Rich text with links (hover, click, or Tab to it and use the arrows):");
    fdk_widget *rich = fdk_widget_add(root, FDK_W_RICHTEXT);
    fdk_widget_richtext_set_markup(rich,
        "<big>Rich text</big> has <b>bold</b>, <i>italic</i>, <u>underline</u>, "
        "<s>strike</s> and <span foreground=\"#c0392b\">coloured</span> runs. "
        "Links: <a href=\"https://example.org/one\">first</a> and "
        "<a href=\"https://example.org/two\">second</a>.");
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_link;
    fdk_widget_set_handlers(rich, &h, NULL);
    fdk_widget_set_label_wrap(rich, true);

    status = fdk_widget_add(root, FDK_W_STATUSBAR);
    fdk_widget_set_text(status, "Choose a button, a close box or a link.");

    start_us = (int64_t)fdk_time_us();
    fdk_window_add_frame_callback(win, tick, NULL);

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
