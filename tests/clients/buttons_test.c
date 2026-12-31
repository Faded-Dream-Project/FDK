/*
 * buttons_test — the button family of the second batch on a window
 * under Xvfb: the toggle, menu and split buttons, the button box and
 * the colour, font and file picker buttons. The handlers are fired
 * through fdk_widget_dispatch with fabricated events; the pickers'
 * modal dialogs are answered by a forked watchdog that sends Return
 * or Escape to the dialog's window through Xlib once it is mapped.
 */
#include <fdk/fdk.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fails++;                                                         \
            printf("buttons_test: FAIL %s:%d: ", __FILE__, __LINE__);       \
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

static void key(fdk_window *win, fdk_key sym, uint32_t codepoint)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.sym = sym;
    ev.as.key.codepoint = codepoint;
    fdk_widget_dispatch(win, &ev);
}

/* the watchdog: after ms, send a key to the window with the title */
static Window find_by_title(Display *d, const char *title)
{
    Window stack[128];
    int sp = 0;
    stack[sp++] = DefaultRootWindow(d);
    while (sp > 0) {
        Window w = stack[--sp];
        char *name = NULL;
        if (XFetchName(d, w, &name) && name) {
            if (strcmp(name, title) == 0) {
                XFree(name);
                return w;
            }
            XFree(name);
        }
        Window rootq, parent, *kids = NULL;
        unsigned n = 0;
        if (XQueryTree(d, w, &rootq, &parent, &kids, &n) && kids) {
            for (unsigned i = 0; i < n && sp < 126; i++)
                stack[sp++] = kids[i];
            XFree(kids);
        }
    }
    return None;
}

static void arm_key(const char *title, long ms, int keycode)
{
    pid_t pid = fork();
    if (pid != 0)
        return;
    usleep((useconds_t)ms * 1000);
    Display *d = XOpenDisplay(NULL);
    if (!d)
        _exit(0);
    /* wait for the dialog to be mapped (up to 3 s) */
    for (int i = 0; i < 30; i++) {
        Window w = find_by_title(d, title);
        if (w != None) {
            XEvent ev;
            memset(&ev, 0, sizeof ev);
            ev.xkey.type = KeyPress;
            ev.xkey.window = w;
            ev.xkey.keycode = keycode;
            ev.xkey.display = d;
            XSendEvent(d, w, True, KeyPressMask, &ev);
            XFlush(d);
            break;
        }
        usleep(100000);
    }
    XCloseDisplay(d);
    _exit(0);
}

static void arm_click(const char *title, long ms, int y)
{
    pid_t pid = fork();
    if (pid != 0)
        return;
    usleep((useconds_t)ms * 1000);
    Display *d = XOpenDisplay(NULL);
    if (!d)
        _exit(0);
    for (int i = 0; i < 30; i++) {
        Window w = find_by_title(d, title);
        if (w != None) {
            XEvent ev;
            memset(&ev, 0, sizeof ev);
            ev.xbutton.type = ButtonPress;
            ev.xbutton.window = w;
            ev.xbutton.x = 60;
            ev.xbutton.y = y;
            ev.xbutton.button = 1;
            ev.xbutton.display = d;
            XSendEvent(d, w, True, ButtonPressMask, &ev);
            ev.xbutton.type = ButtonRelease;
            XSendEvent(d, w, True, ButtonReleaseMask, &ev);
            XFlush(d);
            break;
        }
        usleep(100000);
    }
    XCloseDisplay(d);
    _exit(0);
}

static int change_count, menu_item = -1, menu_count, click_count;

static void on_change(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    change_count++;
}
static void on_menu(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    menu_item = item;
    menu_count++;
}
static void on_click(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    click_count++;
}

static void test_toggle(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *tg = place(root, FDK_W_TOGGLE, 10, 10, 90, 28);
    CHECK(tg, "the toggle button");
    if (!tg)
        return;
    fdk_widget_set_text(tg, "Bold");
    fdk_widget_handlers h = { 0 };
    h.on_change = on_change;
    fdk_widget_set_handlers(tg, &h, NULL);
    change_count = 0;
    frame(win);
    CHECK(!fdk_widget_checked(tg), "a toggle starts off");
    CHECK(px(10, 10) == t.border, "an off toggle has the plain border (%08x)", px(10, 10));
    click(win, 55, 24);
    CHECK(fdk_widget_checked(tg) && change_count == 1, "a click turns it on (%d changes)",
          change_count);
    frame(win);
    CHECK(px(10, 10) == t.accent, "an on toggle has the accent border (%08x)", px(10, 10));
    click(win, 55, 24);
    CHECK(!fdk_widget_checked(tg) && change_count == 2, "a second click turns it off");
    fdk_widget_focus(tg);
    key(win, FDK_KEY_NONE, 0x20); /* Space arrives as the codepoint */
    CHECK(fdk_widget_checked(tg) && change_count == 3, "Space with the focus toggles (%d)",
          change_count);
    key(win, FDK_KEY_ENTER, 0);
    CHECK(!fdk_widget_checked(tg) && change_count == 4, "Enter with the focus toggles");
    fdk_widget_set_checked(tg, true);
    CHECK(fdk_widget_checked(tg) && change_count == 5, "set_checked sets and fires (%d)",
          change_count);
    fdk_widget_destroy(tg);
}

static void test_menu_button(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *mb = place(root, FDK_W_MENUBUTTON, 110, 10, 110, 28);
    CHECK(mb, "the menu button");
    if (!mb)
        return;
    fdk_widget_set_text(mb, "Options");
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_menu;
    fdk_widget_set_handlers(mb, &h, NULL);
    CHECK(fdk_widget_menu_button_add(mb, "One") == 0
              && fdk_widget_menu_button_add(mb, "Two") == 1,
          "two menu items");
    menu_count = 0;
    menu_item = -1;
    int x, y, w, hh;
    fdk_widget_rect(mb, &x, &y, &w, &hh);
    frame(win);
    /* the arrow is drawn at the right: ink there */
    int arrow_ink = 0;
    for (int j = y; j < y + hh; j++)
        for (int i = x + w - 22; i < x + w - 2; i++)
            if (px(i, j) == t.text)
                arrow_ink++;
    CHECK(arrow_ink > 0, "the menu button draws an arrow (%d px)", arrow_ink);
    click(win, x + w / 2, y + hh / 2);
    /* the menu is one of the root's children: the one with a popup */
    fdk_widget *popup = NULL;
    for (int i = 0; i < fdk_widget_child_count(root) && !popup; i++)
        popup = fdk_widget_menu_popup(fdk_widget_child_at(root, i));
    CHECK(popup != NULL, "a click opens the menu");
    if (popup) {
        int px0, py0, pw, ph;
        fdk_widget_rect(popup, &px0, &py0, &pw, &ph);
        CHECK(py0 >= y + hh, "the popup opens under the button (%d >= %d)", py0, y + hh);
        frame(win);
        /* choose the second row */
        click(win, px0 + pw / 2, py0 + ph * 3 / 4);
        CHECK(menu_item == 1 && menu_count == 1, "choosing an item fires on_menu(1) (item %d)",
              menu_item);
        popup = NULL;
        for (int i = 0; i < fdk_widget_child_count(root); i++)
            popup = popup ? popup : fdk_widget_menu_popup(fdk_widget_child_at(root, i));
        CHECK(popup == NULL, "the choice closes the menu");
    }
    click(win, x + w / 2, y + hh / 2);
    popup = NULL;
    for (int i = 0; i < fdk_widget_child_count(root); i++)
        popup = popup ? popup : fdk_widget_menu_popup(fdk_widget_child_at(root, i));
    CHECK(popup != NULL, "the menu opens again");
    click(win, x + w / 2, y + hh / 2);
    popup = NULL;
    for (int i = 0; i < fdk_widget_child_count(root); i++)
        popup = popup ? popup : fdk_widget_menu_popup(fdk_widget_child_at(root, i));
    CHECK(popup == NULL, "a click on the button closes its open menu");
    fdk_widget_destroy(mb);
}

static void test_split_button(fdk_window *win)
{
    fdk_widget *sb = place(root, FDK_W_SPLITBUTTON, 230, 10, 120, 28);
    CHECK(sb, "the split button");
    if (!sb)
        return;
    fdk_widget_set_text(sb, "Save");
    fdk_widget_handlers h = { 0 };
    h.on_click = on_click;
    h.on_menu = on_menu;
    fdk_widget_set_handlers(sb, &h, NULL);
    CHECK(fdk_widget_split_button_add(sb, "Save now") == 0, "a split menu item");
    click_count = 0;
    menu_count = 0;
    int x, y, w, hh;
    fdk_widget_rect(sb, &x, &y, &w, &hh);
    click(win, x + 30, y + hh / 2);
    CHECK(click_count == 1 && menu_count == 0, "the label part fires on_click");
    fdk_widget *popup = NULL;
    for (int i = 0; i < fdk_widget_child_count(root); i++)
        popup = popup ? popup : fdk_widget_menu_popup(fdk_widget_child_at(root, i));
    CHECK(popup == NULL, "the label part opens no menu");
    click(win, x + w - 10, y + hh / 2);
    popup = NULL;
    for (int i = 0; i < fdk_widget_child_count(root); i++)
        popup = popup ? popup : fdk_widget_menu_popup(fdk_widget_child_at(root, i));
    CHECK(popup != NULL && click_count == 1, "the arrow part opens the menu without a click");
    if (popup) {
        int px0, py0, pw, ph;
        fdk_widget_rect(popup, &px0, &py0, &pw, &ph);
        click(win, px0 + pw / 2, py0 + ph / 2);
        CHECK(menu_item == 0 && menu_count == 1, "the split menu's choice fires on_menu(0)");
    }
    fdk_widget_destroy(sb);
}

static void test_button_box(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *box = place(root, FDK_W_BUTTONBOX, 10, 50, 300, 44);
    CHECK(box, "the button box");
    if (!box)
        return;
    menu_count = 0;
    fdk_widget_handlers h = { 0 };
    h.on_menu = on_menu;
    fdk_widget_set_handlers(box, &h, NULL);
    CHECK(fdk_widget_button_box_add(box, "OK", 1) == 0
              && fdk_widget_button_box_add(box, "Cancel", 2) == 1,
          "two buttons in the box");
    fdk_widget_set_label_align(box, FDK_ALIGN_END);
    frame(win);
    int x, y, w, hh, ax, ay, aw, ah, bx, by, bw, bh;
    fdk_widget_rect(box, &x, &y, &w, &hh);
    fdk_widget_rect(fdk_widget_child_at(box, 0), &ax, &ay, &aw, &ah);
    fdk_widget_rect(fdk_widget_child_at(box, 1), &bx, &by, &bw, &bh);
    CHECK(ax + aw <= bx && bx + bw <= x + w - t.pad + 1, "the buttons sit in a row at the end");
    CHECK(bx + bw >= x + w - t.pad - 2, "END puts the last button at the end edge (%d, %d)",
          bx + bw, x + w - t.pad);
    CHECK(ay >= y && ay + ah <= y + hh, "the buttons stay inside the box");
    click(win, ax + aw / 2, ay + ah / 2);
    CHECK(menu_item == 1 && menu_count == 1, "OK fires on_menu(1)");
    click(win, bx + bw / 2, by + bh / 2);
    CHECK(menu_item == 2 && menu_count == 2, "Cancel fires on_menu(2)");
    /* FILL: the buttons share the width */
    fdk_widget_set_label_align(box, FDK_ALIGN_FILL);
    frame(win);
    fdk_widget_rect(fdk_widget_child_at(box, 0), &ax, &ay, &aw, &ah);
    fdk_widget_rect(fdk_widget_child_at(box, 1), &bx, &by, &bw, &bh);
    CHECK(aw > 30 && bw > 30 && bx + bw >= x + w - t.pad - 2,
          "FILL stretches the buttons over the box (%d and %d wide)", aw, bw);
    /* a vertical box stacks them */
    fdk_widget_set_vertical(box, true);
    fdk_widget_set_label_align(box, FDK_ALIGN_CENTER);
    fdk_widget_set_size(box, 120, 100);
    frame(win);
    fdk_widget_rect(box, &x, &y, &w, &hh);
    fdk_widget_rect(fdk_widget_child_at(box, 0), &ax, &ay, &aw, &ah);
    fdk_widget_rect(fdk_widget_child_at(box, 1), &bx, &by, &bw, &bh);
    CHECK(ay + ah <= by, "a vertical box stacks the buttons");
    fdk_widget_destroy(box);
}

static void test_pickers(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    /* the colour button: a swatch and the hex label */
    fdk_widget *cb = place(root, FDK_W_COLORBUTTON, 10, 100, 120, 28);
    CHECK(cb, "the colour button");
    if (cb) {
        fdk_widget_color_button_set_color(cb, 0xFF3366CCu);
        CHECK(fdk_widget_color_button_color(cb) == 0xFF3366CCu, "the colour reads back");
        CHECK(!strcmp(fdk_widget_text(cb), "#3366CC"), "the label is the hex (%s)",
              fdk_widget_text(cb));
        fdk_widget_handlers h = { 0 };
        h.on_change = on_change;
        fdk_widget_set_handlers(cb, &h, NULL);
        fdk_widget_picker_set_title(cb, "Pick a colour");
        frame(win);
        int x, y, w, hh, swatch = 0;
        fdk_widget_rect(cb, &x, &y, &w, &hh);
        for (int j = y; j < y + hh; j++)
            for (int i = x; i < x + w; i++)
                if (px(i, j) == 0xFF3366CCu)
                    swatch++;
        CHECK(swatch > 50, "the swatch shows the colour (%d px)", swatch);
        change_count = 0;
        /* the dialog opens and blocks; Return accepts the colour */
        arm_key("Pick a colour", 600, 36);
        click(win, x + w / 2, y + hh / 2);
        CHECK(change_count == 1 && fdk_widget_color_button_color(cb) == 0xFF3366CCu,
              "accepting the colour dialog fires on_change (%d)", change_count);
        /* Escape cancels */
        arm_key("Pick a colour", 600, 9);
        fdk_widget_color_button_set_color(cb, 0xFF112233u);
        change_count = 0;
        click(win, x + w / 2, y + hh / 2);
        CHECK(change_count == 0 && fdk_widget_color_button_color(cb) == 0xFF112233u,
              "cancelling the colour dialog changes nothing (%d)", change_count);
        fdk_widget_destroy(cb);
    }
    /* the font button */
    fdk_widget *fb = place(root, FDK_W_FONTBUTTON, 140, 100, 150, 28);
    CHECK(fb, "the font button");
    if (fb) {
        fdk_widget_font_button_set_font(fb, "FDK Sans", 14);
        char family[96] = "";
        int size = 0;
        CHECK(fdk_widget_font_button_font(fb, family, sizeof family, &size)
                  && !strcmp(family, "FDK Sans") && size == 14,
              "the font reads back (%s %d)", family, size);
        CHECK(!strcmp(fdk_widget_text(fb), "FDK Sans 14"), "the label is the family and size (%s)",
              fdk_widget_text(fb));
        fdk_widget_handlers h = { 0 };
        h.on_change = on_change;
        fdk_widget_set_handlers(fb, &h, NULL);
        fdk_widget_picker_set_title(fb, "Pick a font");
        int x, y, w, hh;
        fdk_widget_rect(fb, &x, &y, &w, &hh);
        change_count = 0;
        arm_click("Pick a font", 900, 130); /* the enumeration fills the table first */
        arm_key("Pick a font", 1400, 36);
        click(win, x + w / 2, y + hh / 2);
        CHECK(change_count == 1, "accepting the font dialog fires on_change (%d)", change_count);
        fdk_widget_destroy(fb);
    }
    /* the file button */
    fdk_widget *file = place(root, FDK_W_FILEBUTTON, 10, 140, 200, 28);
    CHECK(file, "the file button");
    if (file) {
        CHECK(!strcmp(fdk_widget_text(file), "Choose a file\xE2\x80\xA6")
                  && !*fdk_widget_file_button_path(file),
              "a file button starts empty (%s)", fdk_widget_text(file));
        fdk_widget_file_button_set_path(file, "/tmp/example.txt");
        CHECK(!strcmp(fdk_widget_file_button_path(file), "/tmp/example.txt")
                  && !strcmp(fdk_widget_text(file), "example.txt"),
              "the path is kept and the name is shown (%s)", fdk_widget_text(file));
        fdk_widget_handlers h = { 0 };
        h.on_change = on_change;
        fdk_widget_set_handlers(file, &h, NULL);
        fdk_widget_file_button_set_filters(file, "Text\t*.txt\0\0");
        fdk_widget_picker_set_title(file, "Pick a file");
        int x, y, w, hh;
        fdk_widget_rect(file, &x, &y, &w, &hh);
        change_count = 0;
        arm_key("Pick a file", 600, 9); /* Escape cancels */
        click(win, x + w / 2, y + hh / 2);
        CHECK(change_count == 0 && !strcmp(fdk_widget_file_button_path(file), "/tmp/example.txt"),
              "cancelling the file dialog keeps the path (%d)", change_count);
        fdk_widget_destroy(file);
    }
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("buttons_test: FDK did not start: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc desc = { .title = "Buttons", .width = 420, .height = 220,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win, "the window");
    if (!win || !(root = fdk_widget_create(win))) {
        fdk_shutdown();
        return 1;
    }
    frame(win);
    test_toggle(win);
    test_menu_button(win);
    test_split_button(win);
    test_button_box(win);
    test_pickers(win);
    while (wait(NULL) > 0) {
        /* reap the watchdogs */
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "buttons_test: %d failure(s)\n" : "buttons_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
