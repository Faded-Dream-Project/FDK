# FDK API guide — the ten common tasks

Raw C17, one header per topic: `fdk/fdk.h` (everything core), plus
`fdk/fdk_unicode.h`, `fdk/fdk_compose.h`, `fdk/fdk_i18n.h`. All code
below compiles with `-lfdk -lm` (see `fdk.pc`). Everything is
pull-based: you draw into a canvas, then present it.

## 1. Window

```c
#include <fdk/fdk.h>
fdk_init(FDK_PLATFORM_AUTO);            /* tries Wayland, then X11    */
fdk_window_desc d = { .width = 640, .height = 480, .title = "Hi" };
fdk_window *win = fdk_window_create(&d);
/* ... main loop (see 2) ... */
fdk_window_destroy(win);
fdk_shutdown();
```

`fdk_window_canvas(win)` is the framebuffer you draw into;
`fdk_window_present(win)` pushes it to the screen. `fdk_last_error()`
explains every NULL/−1. Sizes: `fdk_window_get_size`, fullscreen,
icon, position and per-output APIs are in `fdk.h` ("window
management").

## 2. Events

```c
fdk_event ev;
while (!fdk_window_should_close(win)) {
    /* draw, then present, then wait */
    fdk_window_present(win);
    if (!fdk_wait_event(&ev, 16))      /* ms; -1 blocks */
        continue;
    switch (ev.type) {
    case FDK_EVENT_KEY:        /* ev.as.key.sym / .codepoint / .down */
    case FDK_EVENT_POINTER_MOTION:
    case FDK_EVENT_POINTER_BUTTON:
    case FDK_EVENT_POINTER_WHEEL:
    case FDK_EVENT_IME:        /* check as.ime.kind for preedit or commit */
    case FDK_EVENT_WINDOW_CLOSE:      /* fdk_window_set_should_close(win) */
        break;
    default: break;
    }
}
```

## 3. Widgets

```c
fdk_widget *root = fdk_widget_create(win);      /* the tree root */
fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 8, 4);
fdk_widget *label = fdk_widget_add(root, FDK_W_LABEL);
fdk_widget_set_text(label, "Hello");
fdk_widget *btn = fdk_widget_add(root, FDK_W_BUTTON);
fdk_widget_set_text(btn, "Click me");
fdk_widget_handlers h = { .on_click = my_click_cb };
fdk_widget_set_handlers(btn, &h, my_user_ptr);
/* one frame lays out, paints and delivers events: */
fdk_widget_frame(win);
```

Types: LABEL, BUTTON, ENTRY, TEXTVIEW, LIST, TREE, TABLE, CONTAINER,
CHECK, RADIO, SLIDER, PROGRESS, SPIN, COMBO, MENU, SPLIT, STATUSBAR,
TOOLBAR, GROUPBOX, EXPANDER, LINK, IMAGE, SCROLLED, CALENDAR.

## 4. Layout

```c
fdk_widget_set_layout(box, FDK_DIR_H, FDK_ALIGN_START, 4, 2);
fdk_widget_set_size(child, 120, 30);       /* fixed wins over layout */
fdk_widget_set_expand_weight(child, 2);         /* shares the free space  */
fdk_widget_set_margin(child, 6);
fdk_widget_set_min_size(child, 40, 20);
fdk_widget_set_max_size(child, 200, 40);
```

Use `FDK_DIR_V` or `FDK_DIR_H` to stack children. Enable scrolling
with `fdk_widget_set_scrolled(container, true)` and change the pixel
offset with `fdk_widget_set_scroll`.

## 5. Text

```c
fdk_font *font = fdk_font_load("/path/app.ttf", 0, 16);
if (!font) font = fdk_font_load_default(16);
fdk_canvas_draw_text(cv, font, x, y, "héllo", -1, FDK_RGB(0,0,0));
fdk_canvas_draw_text(cv, font, x, y, sub, n_bytes, color); /* prefix */
int w = fdk_text_width(font, s, -1);
```

Unicode helpers (fdk_unicode.h): `fdk_utf8_next/upper/lower/width`,
full UAX#9 bidi (`fdk_bidi_reorder`, `fdk_bidi_reorder_ex`) and
Arabic shaping (`fdk_shape_arabic`). Long single-line labels:
`fdk_widget_set_label_ellipsize` (prefix + "...", whole code points);
`fdk_widget_set_label_wrap` for wrapping.

## 6. Images

```c
fdk_image img;
if (fdk_image_load("pic.png", &img) == 0) {   /* PNG/BMP/TGA/PPM/PGM */
    fdk_canvas_draw_image(cv, &img, x, y);
    unsigned char *png = NULL;
    size_t n = fdk_png_encode(&img, &png);
    if (n) free(png);
    fdk_image_free(&img);
}
fdk_canvas_write_ppm(cv, "dump.ppm");          /* screenshots */
```

The decoders are in-tree (own inflate; PNG all colour types/depths +
Adam7). Malformed input is rejected, never trusted (see tests/
gen_test_images.py for the fixture set).

## 7. Clipboard

```c
fdk_clipboard_set_text("copied text");
char *text = fdk_clipboard_read_text(2000);
if (text) {
    fdk_widget_set_text(entry, text);
    free(text);
}
```

Include `<stdlib.h>` for free. Keep the owner running and pumping events
while another process reads the selection. For fixed buffers
`fdk_clipboard_get_text(buf, sizeof buf, 2000)` returns bytes copied.
For multiple representations use `fdk_clipboard_set_formats`.

## 8. Drag and drop

```c
const char *types[] = {"text/plain;charset=utf-8"};
fdk_widget_set_drop_mimes(entry, types, 1, my_drop_cb, user);
fdk_widget_set_drag_source(source, types, 1, my_provider_cb, user);
```

See [the X11 widget probe](../examples/dnd_widgets_probe.c) for text,
images and URI lists. The Wayland test exercises the receiving side.

## 9. Dialogs and system integration

```c
char path[1024];
fdk_dialog_desc d = { .title = "Open", .start_dir = "." };
if (fdk_dialog_open_file(win, &d, path, sizeof path)) { /* use path */ }
fdk_dialog_message(win, "Hi", "Body", FDK_ICON_INFO);
bool ok = fdk_dialog_confirm(win, "Delete", "Really?");
fdk_notify(win, "Done", "It finished", 4000);
fdk_open_uri("https://example.com");       /* xdg-open, detached */
fdk_tray_icon *tray = fdk_tray_icon_create(icon_canvas, "tip",
                                           on_tray_click, user);
```

## 10. Async work off the main thread

```c
fdk_job *job = fdk_job_run(my_thread_fn, my_mainthread_cb, ctx);
fdk_timer timer = fdk_timer_every(500, my_tick_cb, user);
```

Check for a null job or a zero timer. The completion callback runs when
the UI loop polls. FDK releases a job with a completion callback when
that callback returns. Cancel the timer with `fdk_timer_cancel(timer)`.
An existing worker can submit a callback with `fdk_post(fn, user)`.
Join producers and drain posted work before destroying its UI context.

See the [public API reference](api-reference.md) for signatures and
the [project template](../templates/desktop/main.c) for a complete loop.
