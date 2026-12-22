/*
 * calculator — the Phase 3 grid example: a keypad laid out by the
 * grid engine, an entry for the display, and working arithmetic
 * (immediate-execution like a pocket calculator). Prints each result
 * ("= 15") so the self-test can drive it end to end.
 */
#include "args.h"

#define BG FDK_RGB(0x12, 0x12, 0x1A)

static fdk_widget *display;
static fdk_widget *kbtn[16];
static double acc;
static int pending; /* 0 none, '+', '-', '*', '/' */
static bool fresh;  /* display shows a result, next digit restarts */
static char buf[64];

static void apply_key(const char *k);

static void show(const char *s)
{
    snprintf(buf, sizeof(buf), "%s", s);
    fdk_widget_set_text(display, buf);
}

/* append to the display text in place (buf is authoritative) */
static void append(const char *s)
{
    size_t len = strcmp(buf, "0") == 0 ? 0 : strlen(buf);
    snprintf(buf + len, sizeof(buf) - len, "%s", s);
    fdk_widget_set_text(display, buf);
}

/* the keypad shows real UTF-8 operators; the state machine wants ASCII */
static int key_op(const char *k)
{
    if (k[0] == '+' && !k[1])
        return '+';
    if (k[0] == '=' && !k[1])
        return '=';
    /* the keyboard sends ASCII: the buttons send the UTF-8 shapes */
    if (k[0] == '-' && !k[1])
        return '-';
    if (k[0] == '*' && !k[1])
        return '*';
    if (k[0] == '/' && !k[1])
        return '/';
    if (strcmp(k, "\xC3\xB7") == 0)
        return '/'; /* ÷ */
    if (strcmp(k, "\xC3\x97") == 0)
        return '*'; /* × */
    if (strcmp(k, "\xE2\x88\x92") == 0)
        return '-'; /* − */
    return 0;
}

static void on_key(fdk_widget *w, void *user)
{
    (void)user;
    apply_key(fdk_widget_text(w));
}

/* Backspace edits the entry directly (not a state machine step) */
static void on_backspace(void)
{
    size_t len = strlen(buf);
    if (len > 0 && strcmp(buf, "0") != 0) {
        buf[len - 1] = '\0';
        fdk_widget_set_text(display, buf);
    }
}

static void on_keyboard(uint32_t codepoint, uint32_t sym)
{
    if (sym == FDK_KEY_ENTER) {
        apply_key("=");
    } else if (sym == FDK_KEY_ESCAPE) {
        apply_key("C");
    } else if (sym == FDK_KEY_BACKSPACE) {
        on_backspace();
    } else if (codepoint) {
        char k[2] = { (char)codepoint, '\0' };
        if ((codepoint >= '0' && codepoint <= '9') || codepoint == '.'
            || codepoint == '+' || codepoint == '-' || codepoint == '*'
            || codepoint == '/' || codepoint == '=')
            apply_key(k);
    }
}

static void apply_key(const char *k)
{

    if (k[0] >= '0' && k[0] <= '9') {
        if (fresh) {
            show(k);
            fresh = false;
        } else if (strlen(buf) < 24) {
            append(k);
        }
        return;
    }
    if (k[0] == '.' && !k[1]) {
        if (!strchr(buf, '.')) {
            if (fresh) {
                show("0.");
                fresh = false;
            } else if (strcmp(buf, "0") == 0) {
                show("0.");
            } else {
                append(".");
            }
        }
        return;
    }
    if (k[0] == 'C') {
        acc = 0;
        pending = 0;
        fresh = true;
        show("0");
        return;
    }

    int op = key_op(k);
    double v = atof(buf);
    if (pending) {
        switch (pending) {
        case '+': acc += v; break;
        case '-': acc -= v; break;
        case '*': acc *= v; break;
        case '/':
            if (v == 0) {
                acc = 0;
                show("err: /0");
                printf("= err\n");
                fflush(stdout);
                pending = 0;
                fresh = true;
                return;
            }
            acc /= v;
            break;
        }
    } else {
        acc = v;
    }
    char out[32];
    snprintf(out, sizeof(out), "%g", acc);
    show(out);
    if (op == '=') {
        printf("= %g\n", acc);
        fflush(stdout);
        pending = 0;
    } else {
        pending = op;
    }
    fresh = true;
}

static void build(fdk_window *win)
{
    fdk_widget *root = fdk_widget_create(win);
    /* FILL: the display and the keypad stretch to the window width */
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 10, 8);

    fdk_widget *top = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(top, FDK_DIR_H, FDK_ALIGN_FILL, 0, 8);
    /* a label, not an entry: the keyboard drives the state machine,
     * an entry would also edit the display text on every keypress */
    display = fdk_widget_add(top, FDK_W_LABEL);
    fdk_widget_set_text(display, "0");
    /* the row is content-sized on its main axis: give the display its
     * share explicitly (window is 300 wide, pad 10, C 48, gap 8) */
    fdk_widget_set_size(display, 224, 40);
    fdk_widget_set_label_ellipsize(display, true);
    fdk_widget *clear = fdk_widget_add(top, FDK_W_BUTTON);
    fdk_widget_set_text(clear, "C");
    fdk_widget_set_size(clear, 48, 40);
    fdk_widget_handlers hc = { .on_click = on_key };
    fdk_widget_set_handlers(clear, &hc, NULL);

    static const char *keys[] = {
        "7", "8", "9", "\xC3\xB7", /* ÷ */
        "4", "5", "6", "\xC3\x97", /* × */
        "1", "2", "3", "\xE2\x88\x92", /* − */
        "0", ".", "=", "+",
    };
    fdk_widget *grid = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_grid(grid, 4, 8, 8);
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        fdk_widget *b = fdk_widget_add(grid, FDK_W_BUTTON);
        fdk_widget_set_text(b, keys[i]);
        fdk_widget_set_size(b, 0, 40); /* cells set the width */
        fdk_widget_handlers h = { .on_click = on_key };
        fdk_widget_set_handlers(b, &h, NULL);
        kbtn[i] = b;
    }
}

static void dump_rect(const char *name, fdk_widget *w)
{
    int x, y, wd, ht;
    fdk_widget_rect(w, &x, &y, &wd, &ht);
    printf("rect %s %d,%d %dx%d\n", name, x, y, wd, ht);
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

    double scale = getenv("FDK_WIDGET_SCALE") ? atof(getenv("FDK_WIDGET_SCALE")) : 1;
    if (!(scale >= 1 && scale <= 4)) scale = 1;
    fdk_window_desc desc = {
        .width = (int)(300 * scale),
        .height = (int)(268 * scale),
        .title = "FDK calculator",
        .app_id = "org.fadeddream.fdk.calculator",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    build(win);
    if (getenv("FDK_THEME")) {
        fdk_theme theme;
        fdk_theme_default(&theme);
        if (fdk_theme_load(&theme, getenv("FDK_THEME")) == 0)
            fdk_widget_set_theme(win, &theme);
    }
    if (getenv("FDK_WIDGET_SCALE"))
        fdk_widget_set_scale(win, atof(getenv("FDK_WIDGET_SCALE")));

    fdk_event ev;
    int presented = 0;
    if (getenv("FDK_WIDGET_DEBUG")) {
        fdk_widget_frame(win); /* one frame lays the tree out */
        dump_rect("display", display);
        for (int i = 0; i < 16; i++) {
            char name[16];
            snprintf(name, sizeof(name), "key%d", i);
            dump_rect(name, kbtn[i]);
        }
    }
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        presented++;
        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;
        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            on_keyboard(ev.as.key.codepoint, ev.as.key.sym);
        }
    }

    if (args.dump
        && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
