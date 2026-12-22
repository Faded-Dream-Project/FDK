/*
 * events_probe — print every event FDK delivers, live.
 *
 * The best tool for debugging a platform backend: move the mouse, click,
 * type, resize and close the window, and watch the unified event stream
 * scroll by. `--frames N` exits after N events, `--wait-close` runs until
 * the close button is used (the self-test drives this one with the X11
 * helper: resize + WM_DELETE_WINDOW).
 */
#include "args.h"

static const char *type_name(fdk_event_type t)
{
    switch (t) {
    case FDK_EVENT_WINDOW_CLOSE: return "WINDOW_CLOSE";
    case FDK_EVENT_WINDOW_RESIZE: return "WINDOW_RESIZE";
    case FDK_EVENT_WINDOW_EXPOSE: return "WINDOW_EXPOSE";
    case FDK_EVENT_POINTER_MOTION: return "POINTER_MOTION";
    case FDK_EVENT_POINTER_BUTTON: return "POINTER_BUTTON";
    case FDK_EVENT_KEY: return "KEY";
    case FDK_EVENT_POINTER_WHEEL: return "POINTER_WHEEL";
    case FDK_EVENT_IME: return "IME";
    case FDK_EVENT_TICK: return "TICK";
    case FDK_EVENT_TOUCH: return "TOUCH";
    case FDK_EVENT_SCROLL: return "SCROLL";
    case FDK_EVENT_GESTURE: return "GESTURE";
    case FDK_EVENT_TABLET: return "TABLET";
    default: return "?";
    }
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
        .width = 640,
        .height = 480,
        .title = "FDK events",
        .app_id = "org.fadeddream.fdk.events",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    printf("backend: %s\n", fdk_backend_name());
    fflush(stdout);

    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        /* repaint on expose so the window is not stale */
        fdk_canvas *cv = fdk_window_canvas(win);
        fdk_canvas_clear(cv, FDK_RGB(0x18, 0x18, 0x22));
        fdk_canvas_fill_rect(cv, 0, 0, fdk_canvas_width(cv), 4,
                             FDK_RGB(0x53, 0xE0, 0xD3));
        fdk_window_present(win);

        if (!fdk_wait_event(&ev, -1))
            break;

        printf("event=%s", type_name(ev.type));
        switch (ev.type) {
        case FDK_EVENT_TOUCH:
            printf(" id=%d phase=%d x=%g y=%g",ev.as.touch.id,ev.as.touch.phase,ev.as.touch.x,ev.as.touch.y); break;
        case FDK_EVENT_SCROLL:
            printf(" dx=%g dy=%g",ev.as.scroll.dx,ev.as.scroll.dy); break;
        case FDK_EVENT_GESTURE:
            printf(" scale=%g rotation=%g",ev.as.gesture.scale,ev.as.gesture.rotation); break;
        case FDK_EVENT_TABLET:
            printf(" x=%g y=%g pressure=%g",ev.as.tablet.x,ev.as.tablet.y,ev.as.tablet.pressure); break;
        case FDK_EVENT_WINDOW_RESIZE:
            printf(" width=%d height=%d", ev.as.resize.width,
                   ev.as.resize.height);
            break;
        case FDK_EVENT_POINTER_MOTION:
            printf(" x=%d y=%d", ev.as.motion.x, ev.as.motion.y);
            break;
        case FDK_EVENT_POINTER_BUTTON:
            printf(" button=%d down=%d x=%d y=%d", ev.as.button.button,
                   ev.as.button.down ? 1 : 0, ev.as.button.x, ev.as.button.y);
            break;
        case FDK_EVENT_KEY:
            printf(" sym=%u codepoint=%u down=%d mods=%u repeat=%d", ev.as.key.sym,
                   ev.as.key.codepoint, ev.as.key.down ? 1 : 0, ev.as.key.mods, ev.as.key.repeat);
            break;
        default:
            break;
        }
        putchar('\n');
        fflush(stdout);

        if (args.frames > 0) {
            if (--args.frames == 0)
                break;
        }
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
