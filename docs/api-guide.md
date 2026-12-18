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
    case FDK_EVENT_POINTER_SCROLL:
    case FDK_EVENT_TEXT:       /* committed UTF-8 (IME included) */
    case FDK_EVENT_CLOSE:      /* fdk_window_set_should_close(win) */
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
fdk_widget_set_weight(child, 2.0);         /* shares the free space  */
fdk_widget_set_margin(child, 6);
fdk_widget_set_min_size(child, 40, 20);
fdk_widget_set_max_size(child, 200, 40);
```

`FDK_DIR_V/H` stack children; `FDK_ALIGN_FILL|START|CENTER|END`;
overlay and flow layouts via `fdk_widget_set_overlay` /
`fdk_widget_set_flow`. A SCROLLED widget takes a child and scrolls it
(`fdk_widget_scroll_to`).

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
    fdk_image_free(&img);
}
fdk_canvas_write_ppm(cv, "dump.ppm");          /* screenshots */
uint8_t *png = fdk_canvas_encode_png(cv, &n);  /* in-memory encode */
```

The decoders are in-tree (own inflate; PNG all colour types/depths +
Adam7). Malformed input is rejected, never trusted (see tests/
gen_test_images.py for the fixture set).

## 7. Clipboard

```c
fdk_clipboard_set_text(win, "copied text");
char buf[256];
fdk_clipboard_get_text(win, buf, sizeof buf);
/* provider-style: offer bytes for a mime when the peer asks */
fdk_clipboard_set_provider(win, my_provider_cb, user);
```

Multi-format providers serve image/png, text/uri-list, custom bytes
(`fdk_clipboard_formats.c`).

## 8. Drag and drop

```c
fdk_drag_desc d = { .mimes = (const char*[]){ "text/plain" },
                   .n_mimes = 1, .provide = my_provide_cb, .user = p };
fdk_drag_start(win, &d);
/* the target side: */
fdk_widget_handlers h = { .on_drop = my_drop_cb };
fdk_widget_set_handlers(entry, &h, NULL);   /* built-in accept+insert */
```

Both directions run on X11 (XDND v5) and Wayland (wl_data_device);
Win32 uses OLE.

## 9. Dialogs and system integration

```c
char path[1024];
fdk_dialog_desc d = { .title = "Open", .start_dir = "." };
if (fdk_dialog_open_file(win, &d, path, sizeof path)) { /* use path */ }
fdk_dialog_message(win, "Hi", "Body", FDK_DIALOG_INFO);
bool ok = fdk_dialog_confirm(win, "Delete", "Really?");
fdk_notify(win, "Done", "It finished", 4000);
fdk_open_uri("https://example.com");       /* xdg-open, detached */
fdk_tray_icon *tray = fdk_tray_icon_create(icon_canvas, "tip",
                                           on_tray_click, user);
```

## 10. Async work off the main thread

```c
fdk_job j = { .work = my_thread_fn, .done = my_mainthread_cb,
              .user = ctx };
fdk_async_post(&j);              /* runs on a worker thread pool */
fdk_timer_add(500, my_tick_cb, user);   /* ms, main thread */
```

Timers and job completions are delivered through `fdk_wait_event`, so
everything stays on the app's main thread — the FDK rule.

---
Full surface: `include/fdk/fdk.h` (every function has a doc comment);
worked programs: `examples/` (one self-contained app per file).
