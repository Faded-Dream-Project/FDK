/*
 * display_widgets_test — the display widgets of the second batch on a
 * window under Xvfb: the image widget's fit modes, the level bar, the
 * seven-segment number, the info bar and the rich text label. Every
 * check reads pixels back from the window's canvas after
 * fdk_widget_frame, or fires the widget's handlers through
 * fdk_widget_dispatch with fabricated pointer and key events.
 *
 * The rich text label's bold and italic faces come from the font
 * directory: tests/display_check.py writes a Regular, a Bold and an
 * Italic face of one family there and points FDK_FONT_PATH at it.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fails++;                                                         \
            printf("display_widgets_test: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

static fdk_canvas *cv;
static fdk_widget *root;
static fdk_color px(int x, int y)
{
    return fdk_canvas_pixels(cv)[y * fdk_canvas_width(cv) + x];
}

static void frame(fdk_window *win)
{
    fdk_widget_frame(win);
    cv = fdk_window_canvas(win);
}

/* the window's background colour, read from a corner */
static fdk_color bg_colour;

static fdk_widget *place(fdk_widget *parent, fdk_widget_type type, int x, int y, int w,
                         int h)
{
    fdk_widget *widget = fdk_widget_add(parent, type);
    if (!widget)
        return NULL;
    fdk_widget_set_pos(widget, x, y);
    fdk_widget_set_size(widget, w, h);
    return widget;
}

/* the pixels of a widget's rect that differ from the background */
static int ink(fdk_widget *widget, int *out_x0, int *out_y0, int *out_x1, int *out_y1)
{
    int x, y, w, h, n = 0;
    fdk_widget_rect(widget, &x, &y, &w, &h);
    *out_x0 = *out_y0 = 99999;
    *out_x1 = *out_y1 = -1;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) {
            if (px(i, j) == bg_colour)
                continue;
            n++;
            if (i < *out_x0)
                *out_x0 = i;
            if (i > *out_x1)
                *out_x1 = i;
            if (j < *out_y0)
                *out_y0 = j;
            if (j > *out_y1)
                *out_y1 = j;
        }
    return n;
}

static fdk_image *make_image(int w, int h, fdk_color left, fdk_color right)
{
    fdk_image *img = malloc(sizeof *img);
    if (!img)
        return NULL;
    img->w = w;
    img->h = h;
    img->pixels = malloc(sizeof(fdk_color) * (size_t)w * h);
    if (!img->pixels) {
        free(img);
        return NULL;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            img->pixels[y * w + x] = x < w / 2 ? left : right;
    return img;
}

static void test_image_fit(fdk_window *win)
{
    fdk_image *img = make_image(20, 10, 0xFFFF0000u, 0xFF0000FFu);
    CHECK(img, "the test image");
    if (!img)
        return;
    fdk_widget *w = place(root, FDK_W_IMAGE, 10, 10, 100, 100);
    CHECK(w && fdk_widget_set_image(w, img) == 0, "the image widget takes the image");
    fdk_image_free(img);
    free(img);
    if (!w)
        return;
    int x, y, rw, rh;
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    CHECK(rw == 100 && rh == 100, "the image widget keeps its fixed size (%dx%d)", rw, rh);
    frame(win);
    /* the default: the picture stretches over the whole rect (FILL) */
    CHECK(fdk_widget_image_fit(w) == FDK_IMAGE_FIT_FILL, "the default fit is FILL");
    CHECK(px(x + 10, y + 5) == 0xFFFF0000u && px(x + 90, y + 5) == 0xFF0000FFu
              && px(x + 10, y + 95) == 0xFFFF0000u && px(x + 90, y + 95) == 0xFF0000FFu,
          "FILL stretches the picture over the rect (%08x %08x %08x %08x)", px(x + 10, y + 5),
          px(x + 90, y + 5), px(x + 10, y + 95), px(x + 90, y + 95));

    CHECK(fdk_widget_image_set_fit(w, FDK_IMAGE_FIT_CONTAIN) == 0, "CONTAIN is set");
    frame(win);
    /* 20x10 into 100x100: 100 wide, 50 tall, rows 25..74 */
    CHECK(px(x + 10, y + 10) == bg_colour && px(x + 10, y + 90) == bg_colour,
          "CONTAIN leaves the rect's top and bottom rows empty (%08x)", px(x + 10, y + 10));
    CHECK(px(x + 10, y + 50) == 0xFFFF0000u && px(x + 90, y + 50) == 0xFF0000FFu
              && px(x + 10, y + 26) == 0xFFFF0000u && px(x + 10, y + 73) == 0xFFFF0000u,
          "CONTAIN draws the whole picture, aspect kept, centred");
    CHECK(px(x + 10, y + 24) == bg_colour && px(x + 10, y + 76) == bg_colour,
          "CONTAIN centres vertically (rows 24 and 76 are empty: %08x %08x)",
          px(x + 10, y + 24), px(x + 10, y + 76));

    CHECK(fdk_widget_image_set_fit(w, FDK_IMAGE_FIT_COVER) == 0, "COVER is set");
    frame(win);
    /* 20x10 into 100x100: scaled 10x, 200 wide, clipped to the rect */
    CHECK(px(x + 5, y + 5) == 0xFFFF0000u && px(x + 94, y + 95) == 0xFF0000FFu
              && px(x + 60, y + 50) == 0xFF0000FFu && px(x + 40, y + 50) == 0xFFFF0000u,
          "COVER fills the rect, the overflow clipped (%08x %08x %08x %08x)", px(x + 5, y + 5),
          px(x + 94, y + 95), px(x + 60, y + 50), px(x + 40, y + 50));

    CHECK(fdk_widget_image_set_fit(w, FDK_IMAGE_FIT_SCALE_DOWN) == 0, "SCALE_DOWN is set");
    frame(win);
    /* larger than the picture: the natural size, centred (rows 45..54) */
    CHECK(px(x + 50, y + 50) == 0xFF0000FFu && px(x + 50, y + 40) == bg_colour
              && px(x + 30, y + 50) == bg_colour && px(x + 41, y + 50) == 0xFFFF0000u,
          "SCALE_DOWN shows a smaller picture at its natural size, centred (%08x %08x)",
          px(x + 30, y + 50), px(x + 41, y + 50));

    CHECK(fdk_widget_image_set_fit(w, FDK_IMAGE_FIT_CENTER) == 0, "CENTER is set");
    frame(win);
    CHECK(px(x + 50, y + 50) == 0xFF0000FFu && px(x + 30, y + 50) == bg_colour,
          "CENTRE shows the natural size, centred");

    CHECK(fdk_widget_image_set_fit(w, (fdk_image_fit)99) == -1
              && fdk_widget_image_fit(w) == FDK_IMAGE_FIT_CENTER,
          "an unknown fit is refused and changes nothing");
    CHECK(fdk_widget_image_set_fit(root, FDK_IMAGE_FIT_FILL) == -1,
          "the fit needs an image widget");

    fdk_widget_set_size(w, 10, 10);
    fdk_widget_image_set_fit(w, FDK_IMAGE_FIT_SCALE_DOWN);
    frame(win);
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    /* 20x10 into 10x10: contained to 10x5, rows 2..6 */
    CHECK(rw == 10 && rh == 10, "the small rect is %dx%d", rw, rh);
    CHECK(px(x + 2, y + 5) == 0xFFFF0000u && px(x + 7, y + 5) == 0xFF0000FFu
              && px(x + 2, y + 1) == bg_colour && px(x + 2, y + 8) == bg_colour,
          "SCALE_DOWN contains a picture larger than the rect (%08x %08x %08x)",
          px(x + 2, y + 5), px(x + 2, y + 1), px(x + 2, y + 8));

    fdk_widget_set_size(w, 40, 40);
    fdk_widget_image_set_fit(w, FDK_IMAGE_FIT_CENTER);
    frame(win);
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    /* the natural 20x10 centred in 40x40: columns 10..29, rows 15..24 */
    CHECK(px(x + 20, y + 20) == 0xFF0000FFu && px(x + 5, y + 20) == bg_colour
              && px(x + 12, y + 20) == 0xFFFF0000u && px(x + 20, y + 10) == bg_colour,
          "CENTER centres the natural size in a larger rect");
    fdk_widget_set_image_scaled(w, true);
    CHECK(fdk_widget_image_fit(w) == FDK_IMAGE_FIT_FILL, "set_image_scaled(true) is FILL");
    fdk_widget_set_image_scaled(w, false);
    CHECK(fdk_widget_image_fit(w) == FDK_IMAGE_FIT_CENTER,
          "set_image_scaled(false) is CENTER");
    fdk_widget_destroy(w);
}

static void test_level_bar(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *w = place(root, FDK_W_LEVELBAR, 10, 120, 100, 10);
    CHECK(w, "the level bar");
    if (!w)
        return;
    fdk_widget_level_set_value(w, 0.5);
    frame(win);
    int x, y, rw, rh;
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    CHECK(fdk_widget_level_value(w) == 0.5, "the value is kept");
    CHECK(px(x + 10, y + 5) == t.accent && px(x + 60, y + 5) == t.widget_bg
              && px(x + 90, y + 5) == t.widget_bg,
          "half the bar is lit (%08x %08x, accent %08x trough %08x)", px(x + 10, y + 5),
          px(x + 60, y + 5), t.accent, t.widget_bg);
    CHECK(px(x, y) == t.border, "the trough has a border (%08x)", px(x, y));
    fdk_widget_level_set_value(w, 1.5);
    CHECK(fdk_widget_level_value(w) == 1.0, "the value clamps to the range");
    fdk_widget_level_set_value(w, -1);
    CHECK(fdk_widget_level_value(w) == 0.0, "the value clamps at the minimum");
    fdk_widget_level_set_range(w, 0, 200);
    fdk_widget_level_set_value(w, 100);
    frame(win);
    CHECK(px(x + 10, y + 5) == t.accent && px(x + 90, y + 5) == t.widget_bg,
          "a range of 0..200 at 100 lights half");

    /* blocks: 4 blocks, 50 % lights two */
    fdk_widget_level_set_range(w, 0, 1);
    fdk_widget_level_set_blocks(w, 4);
    fdk_widget_level_set_value(w, 0.5);
    frame(win);
    CHECK(fdk_widget_level_blocks(w) == 4, "four blocks");
    CHECK(px(x + 5, y + 5) == t.accent && px(x + 30, y + 5) == t.accent
              && px(x + 70, y + 5) == t.widget_bg && px(x + 95, y + 5) == t.widget_bg,
          "two of four blocks are lit (%08x %08x %08x)", px(x + 5, y + 5), px(x + 30, y + 5),
          px(x + 70, y + 5));
    CHECK(px(x + 24, y + 5) == t.widget_bg && px(x + 25, y + 5) == t.widget_bg,
          "the gap between blocks stays empty (%08x %08x)", px(x + 24, y + 5), px(x + 25, y + 5));
    fdk_widget_level_set_value(w, 0.4);
    frame(win);
    CHECK(px(x + 5, y + 5) == t.accent && px(x + 30, y + 5) == t.widget_bg,
          "40 %% lights one block (a block lights at its end)");
    fdk_widget_level_set_inverted(w, true);
    fdk_widget_level_set_value(w, 0.5);
    frame(win);
    CHECK(px(x + 95, y + 5) == t.accent && px(x + 70, y + 5) == t.accent
              && px(x + 5, y + 5) == t.widget_bg,
          "an inverted bar lights from the end");
    CHECK(fdk_widget_level_inverted(w), "the inverted flag reads back");
    fdk_widget_level_set_inverted(w, false);

    /* vertical: lit from the bottom */
    fdk_widget *v = place(root, FDK_W_LEVELBAR, 120, 120, 10, 100);
    fdk_widget_set_vertical(v, true);
    fdk_widget_level_set_value(v, 0.5);
    frame(win);
    int vx, vy, vw, vh;
    fdk_widget_rect(v, &vx, &vy, &vw, &vh);
    CHECK(vh == 100 && vw == 10, "the vertical bar is %dx%d", vw, vh);
    CHECK(px(vx + 5, vy + 90) == t.accent && px(vx + 5, vy + 10) == t.widget_bg,
          "a vertical bar lights from the bottom (%08x %08x)", px(vx + 5, vy + 90),
          px(vx + 5, vy + 10));
    fdk_widget_destroy(v);
    fdk_widget_destroy(w);
}

static void test_lcd(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *w = place(root, FDK_W_LCD, 10, 140, 200, 60);
    CHECK(w, "the LCD number");
    if (!w)
        return;
    int decimals = -1;
    CHECK(fdk_widget_lcd_digits(w, &decimals) == 4 && decimals == 0,
          "four digits and no decimals by default");
    CHECK(fdk_widget_lcd_set_digits(w, 0, 0) == -1 && fdk_widget_lcd_set_digits(w, 3, 3) == -1
              && fdk_widget_lcd_set_digits(w, 2, 1) == 0,
          "the digits are validated (1..16, fewer decimals)");
    CHECK(fdk_widget_lcd_digits(w, &decimals) == 2 && decimals == 1, "two digits, one decimal");
    fdk_widget_lcd_set_value(w, 7.5);
    frame(win);
    int x, y, rw, rh;
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    CHECK(fdk_widget_lcd_value(w) == 7.5, "the value reads back");
    /* the glass is dark and the lit segments are the accent */
    int lit = 0, glass = 0;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++) {
            if (px(i, j) == t.accent)
                lit++;
            else if (px(i, j) != bg_colour && px(i, j) != t.border)
                glass++;
        }
    CHECK(lit > 20 && glass > 100, "7.5 lights segments (%d lit px) over the glass (%d px)",
          lit, glass);
    /* '7' lights a, b, c: the top segment row at the left cell's top is
     * lit, and the bottom-left (e) is not: the pixel under the left
     * column's lower half is dim */
    CHECK(fdk_widget_lcd_set_digits(w, 1, 0) == 0, "one digit");
    fdk_widget_lcd_set_value(w, 1);
    frame(win);
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    /* with one cell the widget is narrow: the cell is the whole width
     * minus the padding; '1' lights only b and c (the right column) */
    lit = 0;
    int lx0 = 99999, lx1 = -1;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (px(i, j) == t.accent) {
                lit++;
                if (i < lx0)
                    lx0 = i;
                if (i > lx1)
                    lx1 = i;
            }
    int width_one = lx1 - lx0 + 1;
    CHECK(lit > 5 && width_one <= 6, "'1' lights only the right column (%d lit, %d wide)",
          lit, width_one);
    int lit_one = lit;
    fdk_widget_lcd_set_value(w, 8);
    frame(win);
    lit = 0;
    lx0 = 99999, lx1 = -1;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (px(i, j) == t.accent) {
                lit++;
                if (i < lx0)
                    lx0 = i;
                if (i > lx1)
                    lx1 = i;
            }
    CHECK(lit > lit_one * 3 && lx1 - lx0 + 1 > width_one * 3, "'8' lights every segment (%d lit against %d, %d wide against %d)",
          lit, lit_one, lx1 - lx0 + 1, width_one);
    fdk_widget_lcd_set_value(w, -8);
    frame(win);
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    CHECK(rw > 0, "the minus cell widens the number (%d)", rw);
    fdk_widget_set_enabled(w, false);
    frame(win);
    lit = 0;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (px(i, j) == t.accent)
                lit++;
    CHECK(lit == 0, "a disabled number has no full-accent segment (%d)", lit);
    fdk_widget_destroy(w);
}

static int menu_item = -1, menu_count, close_count;
static void on_menu(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    menu_item = item;
    menu_count++;
}
static void on_close(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)item;
    (void)user;
    close_count++;
}

static void click(fdk_window *win, int x, int y)
{
    fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    ev.as.button.x = x;
    ev.as.button.y = y;
    ev.as.button.button = 1;
    ev.as.button.down = true;
    fdk_widget_dispatch(win, &ev);
    ev.as.button.down = false;
    fdk_widget_dispatch(win, &ev);
}

static void test_infobar(fdk_window *win)
{
    fdk_design d;
    fdk_design_current(&d);
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *bar = place(root, FDK_W_INFOBAR, 10, 210, 300, 36);
    CHECK(bar, "the info bar");
    if (!bar)
        return;
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_menu;
    h.on_close = on_close;
    fdk_widget_set_handlers(bar, &h, NULL);
    fdk_widget_set_text(bar, "The file was saved.");
    fdk_widget_infobar_set_kind(bar, FDK_INFOBAR_WARNING);
    int b = fdk_widget_infobar_add_button(bar, "OK", 1);
    int c = fdk_widget_infobar_add_button(bar, "Retry", 7);
    CHECK(b == 0 && c == 1 && fdk_widget_infobar_response(bar, 1) == 7,
          "two buttons with responses (indices %d, %d)", b, c);
    fdk_widget_infobar_set_show_close_button(bar, true);
    frame(win);
    int x, y, rw, rh;
    fdk_widget_rect(bar, &x, &y, &rw, &rh);
    CHECK(fdk_widget_infobar_kind(bar) == FDK_INFOBAR_WARNING, "the kind reads back");
    CHECK(px(x + 1, y + rh / 2) == d.warning, "the edge takes the kind's colour (%08x)",
          px(x + 1, y + rh / 2));
    /* the buttons sit at the end, before the close box, and do not
     * overlap each other */
    int bx, by, bw, bh, cx, cy, cw, ch;
    fdk_widget *ok = fdk_widget_child_at(bar, 0), *retry = fdk_widget_child_at(bar, 1);
    CHECK(fdk_widget_child_count(bar) == 2 && ok && retry, "the bar has two buttons");
    fdk_widget_rect(ok ? ok : bar, &bx, &by, &bw, &bh);
    fdk_widget_rect(retry ? retry : bar, &cx, &cy, &cw, &ch);
    CHECK(bx + bw <= cx && cx + cw <= x + rw - 14, "the buttons are placed in a row");
    CHECK(by >= y && by + bh <= y + rh, "the buttons stay inside the bar");
    /* the message: ink between the icon and the first button */
    int text_ink = 0;
    for (int j = y; j < y + rh; j++)
        for (int i = x + 30; i < bx - 2 && i < x + rw; i++)
            if (px(i, j) == t.text)
                text_ink++;
    CHECK(text_ink > 10, "the message is drawn (%d px)", text_ink);
    /* choosing a button */
    click(win, cx + cw / 2, cy + ch / 2);
    CHECK(menu_item == 7 && menu_count == 1, "Retry fires on_menu with 7 (item %d, %d times)",
          menu_item, menu_count);
    click(win, bx + bw / 2, by + bh / 2);
    CHECK(menu_item == 1 && menu_count == 2, "OK fires on_menu with 1 (item %d)", menu_item);
    /* the close box: its X is drawn in the text colour */
    {
        int xink = 0;
        for (int j = y; j < y + rh; j++)
            for (int i = x + rw - 20; i < x + rw; i++)
                if (px(i, j) == t.text)
                    xink++;
        CHECK(xink >= 4, "the close box's X is drawn (%d px)", xink);
    }
    click(win, x + rw - 15, y + rh / 2);
    CHECK(close_count == 1 && menu_count == 2, "the close box fires on_close (%d)", close_count);
    /* hiding the bar */
    fdk_widget_infobar_set_revealed(bar, false);
    CHECK(!fdk_widget_infobar_revealed(bar), "the bar is hidden");
    frame(win);
    int x0, y0, x1, y1;
    CHECK(ink(bar, &x0, &y0, &x1, &y1) == 0, "a hidden bar paints nothing");
    fdk_widget_infobar_set_revealed(bar, true);
    /* the error kind colours the edge red-ish: the design's error colour */
    fdk_widget_infobar_set_kind(bar, FDK_INFOBAR_ERROR);
    frame(win);
    fdk_widget_rect(bar, &x, &y, &rw, &rh);
    CHECK(px(x + 1, y + rh / 2) == d.error, "the error kind takes the error colour");
    fdk_widget_destroy(bar);
}

static void test_richtext(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *w = place(root, FDK_W_RICHTEXT, 10, 260, 300, 120);
    CHECK(w, "the rich text label");
    if (!w)
        return;
    menu_item = -1;
    menu_count = 0;
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_menu;
    fdk_widget_set_handlers(w, &h, NULL);
    CHECK(fdk_widget_richtext_set_markup(w, "Hello <b>bold</b> <a href=\"https://fdk.example/\">link</a> tail") == 0,
          "the markup parses");
    CHECK(strcmp(fdk_widget_text(w), "Hello bold link tail") == 0,
          "the text is the markup's (%s)", fdk_widget_text(w));
    CHECK(fdk_widget_richtext_link_count(w) == 1, "one link");
    CHECK(fdk_widget_richtext_link_uri(w, 0)
              && !strcmp(fdk_widget_richtext_link_uri(w, 0), "https://fdk.example/"),
          "the link's uri");
    CHECK(fdk_widget_richtext_link_uri(w, 1) == NULL, "no second link");
    int ls = -1, le = -1;
    CHECK(fdk_widget_richtext_link_range(w, 0, &ls, &le) && ls == 11 && le == 15,
          "the link covers bytes %d..%d", ls, le);
    CHECK(!fdk_widget_richtext_link_range(w, 5, &ls, &le), "a bad link index");
    frame(win);
    int x, y, rw, rh;
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    /* the link is drawn in the accent colour */
    int accent_ink = 0;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (px(i, j) == t.accent)
                accent_ink++;
    CHECK(accent_ink > 10, "the link is drawn in the accent colour (%d px)", accent_ink);
    /* a click on the link: find the accent ink's centre */
    int ax0 = 99999, ax1 = -1, ay0 = 99999, ay1 = -1;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (px(i, j) == t.accent) {
                if (i < ax0)
                    ax0 = i;
                if (i > ax1)
                    ax1 = i;
                if (j < ay0)
                    ay0 = j;
                if (j > ay1)
                    ay1 = j;
            }
    click(win, (ax0 + ax1) / 2, (ay0 + ay1) / 2);
    CHECK(menu_item == 0 && menu_count == 1, "a click on the link fires on_menu(0) (item %d)",
          menu_item);
    /* a click on the plain text does not */
    click(win, x + 4, (ay0 + ay1) / 2);
    CHECK(menu_count == 1, "a click beside the link fires nothing");
    /* the keyboard: focus, End, Enter */
    menu_item = -1;
    fdk_widget_focus(w);
    fdk_event key = { .type = FDK_EVENT_KEY, .window = win };
    key.as.key.down = true;
    key.as.key.sym = FDK_KEY_END;
    fdk_widget_dispatch(win, &key);
    key.as.key.sym = FDK_KEY_ENTER;
    fdk_widget_dispatch(win, &key);
    CHECK(menu_item == 0 && menu_count == 2, "Enter activates the keyboard's link (item %d)",
          menu_item);
    /* the hover highlight: the pixels under the link change */
    fdk_color before = px((ax0 + ax1) / 2, ay1 + 2);
    fdk_event motion = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
    motion.as.motion.x = (ax0 + ax1) / 2;
    motion.as.motion.y = (ay0 + ay1) / 2;
    fdk_widget_dispatch(win, &motion);
    frame(win);
    int changed = 0;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (i >= ax0 - 2 && i <= ax1 + 2 && j >= ay0 - 1 && j <= ay1 + 1
                && px(i, j) != before && px(i, j) != t.accent)
                changed++;
    CHECK(changed > 10 || before != px((ax0 + ax1) / 2, ay1 + 2),
          "hovering a link highlights it (%d px)", changed);
    (void)before;

    /* malformed markup changes nothing */
    CHECK(fdk_widget_richtext_set_markup(w, "<b>unclosed") == -1
              && strcmp(fdk_widget_text(w), "Hello bold link tail") == 0,
          "an unclosed tag is refused");
    CHECK(fdk_widget_richtext_set_markup(w, "<a>no href</a>") == -1, "a link without href");
    CHECK(fdk_widget_richtext_set_markup(w, "<b>x</i>") == -1, "a mismatched closing tag");
    CHECK(fdk_widget_richtext_set_markup(w, "&bogus;") == -1, "an unknown entity");
    CHECK(fdk_widget_richtext_set_markup(w, "<em>x</em>") == -1, "an unknown tag");

    /* entities, colours, underline and a bigger size */
    CHECK(fdk_widget_richtext_set_markup(w, "A &amp; B &lt;C&gt; <span foreground=\"#ff0000\">red</span> <u>under</u> <big>big</big>") == 0,
          "the entities and spans parse");
    CHECK(strcmp(fdk_widget_text(w), "A & B <C> red under big") == 0, "the entities decode (%s)",
          fdk_widget_text(w));
    CHECK(fdk_widget_richtext_link_count(w) == 0, "no links, no markup modes left over");
    frame(win);
    int red = 0;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++)
            if (px(i, j) == 0xFFFF0000u)
                red++;
    CHECK(red > 5, "the span's colour is drawn (%d px)", red);
    /* the underline: a row of text-coloured pixels below the baseline
     * of "under" */
    int under_rows = 0;
    for (int j = y; j < y + rh; j++) {
        int run = 0, best = 0;
        for (int i = x; i < x + rw; i++)
            run = px(i, j) == t.text ? run + 1 : 0, best = run > best ? run : best;
        if (best >= 20)
            under_rows++;
    }
    CHECK(under_rows >= 1, "the underline draws a line (%d rows)", under_rows);

    /* plain text after markup */
    fdk_widget_set_text(w, "plain <b>text</b>");
    frame(win);
    CHECK(strcmp(fdk_widget_text(w), "plain <b>text</b>") == 0
              && fdk_widget_richtext_link_count(w) == 0,
          "set_text shows plain text");
    fdk_widget_destroy(w);
}

/* a hash of a widget's pixels */
static unsigned long long hash_rect(fdk_widget *w)
{
    int x, y, rw, rh;
    fdk_widget_rect(w, &x, &y, &rw, &rh);
    unsigned long long hsh = 1469598103934665603ull;
    for (int j = y; j < y + rh; j++)
        for (int i = x; i < x + rw; i++) {
            fdk_color c = px(i, j);
            for (int b = 0; b < 4; b++) {
                hsh ^= (unsigned char)(c >> (8 * b));
                hsh *= 1099511628213ull;
            }
        }
    return hsh;
}

/* the spinner and the indeterminate progress bar animate through the
 * frame clock: pumping events advances them, and the pixels change;
 * with reduced motion the spinner rests (display_check.py runs this
 * with --reduced under FDK_REDUCE_MOTION=1) */
static void test_spinner(fdk_window *win, bool reduced)
{
    fdk_widget *spinner = place(root, FDK_W_SPINNER, 330, 10, 28, 28);
    fdk_widget *busy = place(root, FDK_W_PROGRESS, 330, 44, 80, 14);
    CHECK(spinner && busy, "the spinner and the progress bar");
    fdk_widget_set_indeterminate(spinner, true);
    fdk_widget_set_indeterminate(busy, true);
    frame(win);
    unsigned long long s1 = hash_rect(spinner), b1 = hash_rect(busy);
    int changes = 0;
    fdk_event ev;
    /* pump events for half a second: the frame clock runs on this thread */
    for (uint64_t end = fdk_time_ms() + 500; fdk_time_ms() < end;) {
        fdk_wait_event(&ev, 40);
        frame(win);
        if (hash_rect(spinner) != s1)
            changes++;
    }
    unsigned long long s2 = hash_rect(spinner), b2 = hash_rect(busy);
    if (reduced) {
        CHECK(s1 == s2, "with reduced motion the spinner rests");
    } else {
        CHECK(s1 != s2 && changes >= 2, "the spinner turns through the frame clock (%d changes)",
              changes);
        CHECK(b1 != b2, "the indeterminate progress bar moves through the frame clock");
    }
    /* a still spinner draws nothing */
    fdk_widget_set_indeterminate(spinner, false);
    frame(win);
    int x0, y0, x1, y1;
    CHECK(ink(spinner, &x0, &y0, &x1, &y1) == 0, "a spinner that is not busy draws nothing");
    fdk_widget_destroy(spinner);
    fdk_widget_destroy(busy);
}

int main(int argc, char **argv)
{
    bool reduced = argc > 1 && !strcmp(argv[1], "--reduced");
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("display_widgets_test: FDK did not start: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc desc = { .title = "Display widgets", .width = 420, .height = 400,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win, "the window");
    if (!win || !(root = fdk_widget_create(win))) {
        fdk_shutdown();
        return 1;
    }
    frame(win);
    bg_colour = px(2, 398);
    test_image_fit(win);
    test_level_bar(win);
    test_lcd(win);
    test_infobar(win);
    test_richtext(win);
    test_spinner(win, reduced);
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "display_widgets_test: %d failure(s)\n"
                 : "display_widgets_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
