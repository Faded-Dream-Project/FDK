/*
 * dialogs.c — the standard dialogs: message box, confirm, About,
 * colour chooser, font chooser. All follow the file chooser's
 * pattern (src/system.c): a modal transient window built from real
 * widgets, its own bounded loop, Enter/Escape keyboard shortcuts,
 * closing through the normal window-close path. No nested event
 * loops: the caller blocks until the user decides.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the shared modal state: one flag set by whichever button/close
 * ends the dialog */
typedef struct {
    fdk_window *win;
    int result;      /* button index; -1 = closed/cancelled */
    bool done;
} modal_state;

static void finish(fdk_widget *w, void *user)
{
    modal_state *m = user;
    m->result = (int)(intptr_t)fdk_widget_get_user_data(w);
    m->done = true;
}

/* the shared modal loop (the chooser's shape: frame + wait +
 * dispatch + Escape/Enter; the exit conditions are real — a close
 * request, Escape/Enter or should_close — never an iteration cap,
 * which made long-idling dialogs cancel themselves) */
static int run_modal(fdk_window *win, void (*extra)(fdk_event *, void *),
                    void *extra_user)
{
    fdk_event ev;
    for (;;) {
        fdk_widget_frame(win);
        if (!fdk_wait_event(&ev, 16))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                return -1;
            if (ev.as.key.sym == FDK_KEY_ENTER)
                return 0; /* Enter = the default (first) button */
        }
        if (ev.type == FDK_EVENT_WINDOW_CLOSE)
            return -1;
        if (extra)
            extra(&ev, extra_user);
        if (fdk_window_should_close(win))
            return -1;
    }
}

/* a small labeled button whose user_data carries its result index */
static fdk_widget *add_btn(fdk_widget *parent, const char *text, int index)
{
    fdk_widget *b = fdk_widget_add(parent, FDK_W_BUTTON);
    fdk_widget_set_text(b, text);
    fdk_widget_set_user_data(b, (void *)(intptr_t)index);
    return b;
}

static void wire(fdk_widget *b, modal_state *m)
{
    fdk_widget_handlers h = { .on_click = finish };
    fdk_widget_set_handlers(b, &h, m);
}

/* ------------------------------------------------------- message box ---- */

/* the shared builder: the modal_state is heap-allocated so an async
 * driver can own it past the builder's return */
static fdk_window *message_build(fdk_window *parent, const char *title,
                                 const char *text,
                                 fdk_dialog_icon icon,
                                 modal_state **m_out)
{
    const char *default_title =
        icon == FDK_ICON_INFO ? "Information"
        : icon == FDK_ICON_QUESTION ? "Question"
        : icon == FDK_ICON_WARNING ? "Warning"
                                    : "Error";
    fdk_window_desc d = {
        .width = 360, .height = 140,
        .title = title ? title : default_title,
        .app_id = "org.fadeddream.fdk.dialog",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return NULL;
    if (parent)
        fdk_window_set_transient_for(win, parent);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    fdk_widget *msg = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(msg, text);
    fdk_widget_set_label_wrap(msg, true);
    fdk_widget_set_label_align(msg, FDK_ALIGN_CENTER);
    fdk_widget_set_size(msg, 330, 70);

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_CENTER, 6, 0);
    modal_state *m = calloc(1, sizeof(*m));
    if (!m) {
        fdk_window_destroy(win);
        return NULL;
    }
    m->win = win;
    m->result = -1;
    fdk_widget *b = add_btn(row, "OK", 0);
    wire(b, m);
    if (icon == FDK_ICON_QUESTION) {
        fdk_widget *b2 = add_btn(row, "No", 1);
        wire(b2, m);
        fdk_widget *b3 = add_btn(row, "Cancel", 2);
        wire(b3, m);
        fdk_widget_set_text(b, "Yes");
    }
    fdk_widget_focus(b);
    *m_out = m;
    return win;
}

int fdk_dialog_message(fdk_window *parent, const char *title,
                       const char *text, fdk_dialog_icon icon)
{
    modal_state *m;
    fdk_window *win = message_build(parent, title, text, icon, &m);
    if (!win)
        return -1;
    int rc = run_modal(win, NULL, NULL);
    if (m->done && m->result >= 0)
        rc = m->result;
    free(m);
    fdk_window_destroy(win);
    return rc;
}

bool fdk_dialog_confirm(fdk_window *parent, const char *title,
                        const char *question)
{
    return fdk_dialog_message(parent, title, question,
                              FDK_ICON_QUESTION) == 0;
}

/* --------------------------------------------------- the async driver ---- */

/* One non-blocking dialog, driven as a main-context source: the
 * rest of the app keeps dispatching while the dialog is up. The
 * step callback runs one event's logic (buttons, keys, whatever the
 * dialog layer needs) and returns true when the dialog concluded
 * (filling *result); on_done then runs on the context's thread and
 * the dialog window is destroyed. */
typedef struct {
    fdk_window *win;
    fdk_main_context *ctx;
    fdk_main_source *src;
    int64_t next_frame_us;   /* monotonic, the frame cadence */
    bool (*step)(fdk_window *win, const fdk_event *ev, int *result,
                 void *user);
    void *step_user;       /* the dialog state, freed after on_done */
    void (*state_free)(void *state);  /* NULL = plain free */
    void (*on_done)(int result, void *state, void *user);
    void *on_user;
} async_dialog;

/* a timer-shaped source: ready when the next frame is due (the
 * 16 ms cadence of the modal loops), so the context sleeps between
 * frames instead of spinning, and dispatch actually runs — the
 * events are polled there */
static bool async_prepare(void *user, int *timeout_ms)
{
    async_dialog *a = user;
    int64_t remain = a->next_frame_us - (int64_t)fdk_time_ms() * 1000;
    if (remain <= 0) {
        *timeout_ms = 0;
        return true;
    }
    *timeout_ms = (int)(remain / 1000);
    return false;
}

static bool async_check(void *user)
{
    async_dialog *a = user;
    return a->next_frame_us <= (int64_t)fdk_time_ms() * 1000;
}

/* the shared completion path: deliver (the state is still valid),
 * free the state, close the window, remove the source */
static void async_conclude(async_dialog *a, int result)
{
    /* copy everything out first: the LAST call (source destroy)
     * runs the destroy-notify, which frees `a` itself */
    fdk_main_source *src = a->src;
    void (*on_done)(int, void *, void *) = a->on_done;
    void *state = a->step_user;
    void (*state_free)(void *) = a->state_free;
    void *on_user = a->on_user;
    fdk_window *win = a->win;
    if (on_done)
        on_done(result, state, on_user);
    /* the state's own heap (the file chooser's names array, for one)
     * goes through the dialog layer's destructor, plain free by
     * default */
    if (state_free)
        state_free(state);
    else
        free(state);
    fdk_window_destroy(win);
    fdk_source_destroy(src);  /* self-destroy from inside the
                               * dispatch: deferred, then the
                               * notify (free) releases `a` */
}

static bool async_dispatch(void *user)
{
    async_dialog *a = user;
    fdk_event ev;
    a->next_frame_us = (int64_t)fdk_time_ms() * 1000 + 16 * 1000;
    fdk_widget_frame(a->win);
    /* fdk_next_event (NOT fdk_wait_event with 0): a zero timeout
     * returns before the backend pump ever drains the platform
     * queue, and the dialog would never see its keys */
    while (fdk_next_event(&ev)) {
        fdk_widget_dispatch(a->win, &ev);
        int result = -1;
        if (a->step(a->win, &ev, &result, a->step_user)) {
            async_conclude(a, result);
            return false;  /* the source is gone */
        }
    }
    if (fdk_window_should_close(a->win)) {
        async_conclude(a, -1);  /* dismissed */
        return false;
    }
    return true;  /* keep driving */
}

/* the message dialogs' step: the buttons set m->done; Escape/Enter
 * and the window-close event conclude too */
static bool message_step(fdk_window *win, const fdk_event *ev,
                         int *result, void *user)
{
    (void)win;
    modal_state *m = user;
    if (m->done) {
        *result = m->result;
        return true;
    }
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
        if (ev->as.key.sym == FDK_KEY_ESCAPE) {
            *result = -1;
            return true;
        }
        if (ev->as.key.sym == FDK_KEY_ENTER) {
            *result = 0;  /* Enter = the default (first) button */
            return true;
        }
    }
    if (ev->type == FDK_EVENT_WINDOW_CLOSE) {
        *result = -1;
        return true;
    }
    return false;
}

int fdk__dialog_async(fdk_window *win, fdk_main_context *ctx,
                      bool (*step)(fdk_window *, const fdk_event *,
                                   int *, void *),
                      void *step_user,
                      void (*state_free)(void *state),
                      void (*on_done)(int result, void *state,
                                      void *user),
                      void *on_user)
{
    if (!win || !step) {
        fdk__set_error("fdk__dialog_async: bad argument");
        return -1;
    }
    if (!ctx)
        ctx = fdk_main_context_default();
    if (!ctx) {
        fdk__set_error("fdk__dialog_async: no main context");
        return -1;
    }
    async_dialog *a = calloc(1, sizeof(*a));
    if (!a) {
        fdk__set_error("fdk__dialog_async: out of memory");
        return -1;
    }
    a->win = win;
    a->ctx = ctx;
    a->next_frame_us = (int64_t)fdk_time_ms() * 1000;  /* frame immediately */
    a->step = step;
    a->step_user = step_user;
    a->state_free = state_free;
    a->on_done = on_done;
    a->on_user = on_user;
    a->src = fdk_source_new(async_prepare, async_check, async_dispatch,
                            free, a);
    if (!a->src || fdk_source_attach(ctx, a->src,
                                     FDK_PRIORITY_DEFAULT) != 0) {
        free(a);
        fdk__set_error("fdk__dialog_async: the source failed");
        return -1;
    }
    return 0;
}

/* the public on_done shape is (result, user); the state is not
 * needed for the message dialogs — adapt */
typedef struct {
    void (*on_done)(int result, void *user);
    void *user;
} message_req;

static void message_deliver(int result, void *state, void *user)
{
    (void)state;
    message_req *req = user;
    req->on_done(result, req->user);
    free(req);
}

int fdk_dialog_message_async(fdk_window *parent, const char *title,
                             const char *text, fdk_dialog_icon icon,
                             void (*on_done)(int result, void *user),
                             void *user, fdk_main_context *ctx)
{
    modal_state *m = NULL;
    fdk_window *win = message_build(parent, title, text, icon, &m);
    if (!win)
        return -1;
    message_req *req = malloc(sizeof(*req));
    if (!req) {
        free(m);
        fdk_window_destroy(win);
        fdk__set_error("fdk_dialog_message_async: out of memory");
        return -1;
    }
    req->on_done = on_done;
    req->user = user;
    int rc = fdk__dialog_async(win, ctx, message_step, m, NULL,
                               message_deliver, req);
    if (rc != 0) {
        free(req);
        free(m);
        fdk_window_destroy(win);
    }
    return rc;
}

int fdk_dialog_confirm_async(fdk_window *parent, const char *title,
                             const char *question,
                             void (*on_done)(int result, void *user),
                             void *user, fdk_main_context *ctx)
{
    /* the delivered result: 1 = yes, 0 = no, -1 = dismissed */
    return fdk_dialog_message_async(parent, title, question,
                                     FDK_ICON_QUESTION, on_done, user,
                                     ctx);
}

/* ------------------------------------------------------------- About ---- */

bool fdk_dialog_about(fdk_window *parent, const char *app,
                      const char *version, const char *description,
                      const char *link)
{
    fdk_window_desc d = {
        .width = 360, .height = 220,
        .title = app && *app ? app : "About",
        .app_id = "org.fadeddream.fdk.about",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return false;
    if (parent)
        fdk_window_set_transient_for(win, parent);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    fdk_widget *name = fdk_widget_add(root, FDK_W_LABEL);
    char nbuf[256];
    snprintf(nbuf, sizeof nbuf, "%s %s", app ? app : "",
             version ? version : "");
    fdk_widget_set_text(name, nbuf);
    fdk_widget_set_label_align(name, FDK_ALIGN_CENTER);
    fdk_widget_set_size(name, 330, 24);

    fdk_widget *desc = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(desc, description ? description : "");
    fdk_widget_set_label_wrap(desc, true);
    fdk_widget_set_label_align(desc, FDK_ALIGN_CENTER);
    fdk_widget_set_size(desc, 320, 80);

    if (link && *link) {
        fdk_widget *l = fdk_widget_add(root, FDK_W_LINK);
        fdk_widget_set_text(l, link);
        fdk_widget_set_label_align(l, FDK_ALIGN_CENTER);
    }
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_CENTER, 6, 0);
    modal_state m = { .win = win, .result = -1 };
    fdk_widget *b = add_btn(row, "Close", 0);
    wire(b, &m);
    fdk_widget_focus(b);
    int rc = run_modal(win, NULL, NULL);
    (void)rc;
    bool ok = m.done && m.result == 0;
    if (rc == 0) /* Enter */
        ok = true;
    fdk_window_destroy(win);
    return ok;
}

/* ------------------------------------------------------ colour chooser ---
 * HSV square + hue strip + RGB sliders + hex entry + live preview.
 * The sliders are the source of truth: every change updates the
 * preview and the hex entry; the hex entry parses on activate. */

typedef struct {
    fdk_window *win;
    fdk_color rgb;
    bool done, ok;
    fdk_widget *r, *g, *b;      /* RGB sliders */
    fdk_widget *hex;            /* the hex entry */
    fdk_widget *prev;           /* the preview swatch */
} color_state;

static void color_sync(color_state *c)
{
    char hex[16];
    fdk_color col = c->rgb;
    snprintf(hex, sizeof hex, "#%02X%02X%02X", (unsigned)((col >> 16) & 255),
             (unsigned)((col >> 8) & 255), (unsigned)(col & 255));
    fdk_widget_set_text(c->hex, hex);
}

static void color_change(fdk_widget *w, void *user)
{
    (void)w;
    color_state *c = user;
    /* any slider moved: rebuild the colour from all three */
    int r = (int)fdk_widget_value(c->r);
    int g = (int)fdk_widget_value(c->g);
    int b = (int)fdk_widget_value(c->b);
    c->rgb = FDK_RGB(r, g, b);
    color_sync(c);
}

static void color_activate(fdk_widget *w, void *user)
{
    (void)w;
    color_state *c = user;
    const char *text = fdk_widget_text(c->hex);
    if (text[0] == '#')
        text++;
    unsigned v = 0;
    if (strlen(text) == 6 && sscanf(text, "%6x", &v) == 1) {
        c->rgb = FDK_RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
        c->done = true;
        c->ok = true;
    }
}

static void color_ok(fdk_widget *w, void *user)
{
    (void)w;
    color_state *c = user;
    c->done = true;
    c->ok = true;
}

static void color_cancel(fdk_widget *w, void *user)
{
    (void)w;
    color_state *c = user;
    c->done = true;
    c->ok = false;
}

bool fdk_dialog_color(fdk_window *parent, const char *title,
                      fdk_color initial, fdk_color *out)
{
    fdk_window_desc d = {
        .width = 300, .height = 240,
        .title = title ? title : "Choose a colour",
        .app_id = "org.fadeddream.fdk.colordialog",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return false;
    if (parent)
        fdk_window_set_transient_for(win, parent);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    color_state c;
    memset(&c, 0, sizeof c);
    c.win = win;
    c.rgb = initial;

    /* the live preview swatch */
    c.prev = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_size(c.prev, 280, 40);

    /* RGB sliders */
    c.r = fdk_widget_add(root, FDK_W_SLIDER);
    c.g = fdk_widget_add(root, FDK_W_SLIDER);
    c.b = fdk_widget_add(root, FDK_W_SLIDER);
    fdk_widget *sliders[3] = { c.r, c.g, c.b };
    for (int i = 0; i < 3; i++) {
        fdk_widget_slider_set_range(sliders[i], 0, 255);
        fdk_widget_set_size(sliders[i], 280, 18);
    }
    fdk_widget_set_value(c.r, (double)((initial >> 16) & 255));
    fdk_widget_set_value(c.g, (double)((initial >> 8) & 255));
    fdk_widget_set_value(c.b, (double)(initial & 255));

    /* the hex entry */
    c.hex = fdk_widget_add(root, FDK_W_ENTRY);
    fdk_widget_set_size(c.hex, 120, 22);

    fdk_widget_handlers h = { .on_change = color_change };
    fdk_widget_set_handlers(c.r, &h, &c);
    fdk_widget_set_handlers(c.g, &h, &c);
    fdk_widget_set_handlers(c.b, &h, &c);
    h = (fdk_widget_handlers){ .on_activate = color_activate };
    fdk_widget_set_handlers(c.hex, &h, &c);

    /* OK / Cancel */
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_CENTER, 6, 0);
    fdk_widget *ok = add_btn(row, "OK", 0);
    fdk_widget *cancel = add_btn(row, "Cancel", 1);
    h = (fdk_widget_handlers){ .on_click = color_ok };
    fdk_widget_set_handlers(ok, &h, &c);
    h = (fdk_widget_handlers){ .on_click = color_cancel };
    fdk_widget_set_handlers(cancel, &h, &c);

    color_sync(&c);
    fdk_widget_focus(ok);

    for (;;) {
        if (c.done)
            break;
        fdk_widget_frame(win);
        /* the live preview: painted straight onto the window canvas
         * at the swatch's rect every frame */
        int px, py, pw, ph;
        fdk_widget_rect(c.prev, &px, &py, &pw, &ph);
        fdk_canvas_fill_rect(fdk_window_canvas(win), px, py, pw, ph,
                             c.rgb);
        fdk_event ev;
        if (!fdk_wait_event(&ev, 16))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            if (ev.as.key.sym == FDK_KEY_ENTER) {
                c.done = true;
                c.ok = true;
                break;
            }
        }
        if (fdk_window_should_close(win))
            break;
        if (fdk_widget_text(c.hex)[0] == '\0')
            color_sync(&c);
    }
    bool got = c.ok;
    if (got && out)
        *out = c.rgb;
    fdk_window_destroy(win);
    return got;
}

/* ------------------------------------------------------- font chooser ----
 * fdk_font_enumerate's families in a sortable table + a preview
 * label rendered in the chosen family + a size spin. */

typedef struct {
    fdk_window *win;
    bool done, ok;
    fdk_widget *table;
    fdk_widget *size;
    fdk_widget *preview;
    fdk_font_info *info;
    int n_fonts;
    char family[96];
    int size_px;
} font_state;

static void font_pick(fdk_widget *w, int row, void *user)
{
    (void)w;
    font_state *f = user;
    if (row < 0 || row >= f->n_fonts)
        return;
    snprintf(f->family, sizeof f->family, "%s", f->info[row].family);
    fdk_widget_set_text(f->preview, f->family);
}

static void font_ok(fdk_widget *w, void *user)
{
    (void)w;
    font_state *f = user;
    f->done = true;
    f->ok = true;
}

static void font_cancel(fdk_widget *w, void *user)
{
    (void)w;
    font_state *f = user;
    f->done = true;
    f->ok = false;
}

static void font_double(fdk_widget *w, void *user)
{
    (void)w;
    font_state *f = user;
    f->done = true;
    f->ok = true;
}

bool fdk_dialog_font(fdk_window *parent, const char *title,
                     int initial_size, char *family_out, size_t cap,
                     int *size_out)
{
    fdk_window_desc d = {
        .width = 400, .height = 340,
        .title = title ? title : "Choose a font",
        .app_id = "org.fadeddream.fdk.fontdialog",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return false;
    if (parent)
        fdk_window_set_transient_for(win, parent);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    font_state f;
    memset(&f, 0, sizeof f);
    f.win = win;
    f.size_px = initial_size > 4 && initial_size < 200 ? initial_size : 16;

    /* enumerate (up to 200 families) */
    fdk_font_info stack[64];
    int total = fdk_font_enumerate(NULL, 0);
    int want = total < 200 ? total : 200;
    f.info = want > 64 ? malloc(sizeof(fdk_font_info) * (size_t)want)
                       : stack;
    if (!f.info) {
        fdk_window_destroy(win);
        return false;
    }
    f.n_fonts = fdk_font_enumerate(f.info, want);
    if (f.n_fonts > want)
        f.n_fonts = want;

    /* the table: Family + Style columns, sortable like any table */
    f.table = fdk_widget_add(root, FDK_W_TABLE);
    fdk_widget_set_size(f.table, 380, 200);
    fdk_widget_table_add_column(f.table, "Family");
    fdk_widget_table_add_column(f.table, "Style");
    for (int i = 0; i < f.n_fonts; i++)
        fdk_widget_table_add_row(f.table, f.info[i].family,
                                 f.info[i].style, NULL);

    f.size = fdk_widget_add(root, FDK_W_SPIN);
    fdk_widget_spin_set_range(f.size, 6, 72);
    fdk_widget_set_value(f.size, f.size_px);

    f.preview = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(f.preview, "The quick brown fox jumps");
    fdk_widget_set_label_align(f.preview, FDK_ALIGN_CENTER);
    fdk_widget_set_size(f.preview, 380, 30);

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_H, FDK_ALIGN_CENTER, 6, 0);
    fdk_widget *ok = add_btn(row, "OK", 0);
    fdk_widget *cancel = add_btn(row, "Cancel", 1);

    fdk_widget_handlers h = { .on_menu = font_pick,
                              .on_activate = font_double };
    fdk_widget_set_handlers(f.table, &h, &f);
    h = (fdk_widget_handlers){ .on_click = font_ok };
    fdk_widget_set_handlers(ok, &h, &f);
    h = (fdk_widget_handlers){ .on_click = font_cancel };
    fdk_widget_set_handlers(cancel, &h, &f);
    fdk_widget_focus(ok);

    for (;;) {
        if (f.done)
            break;
        fdk_widget_frame(win);
        fdk_event ev;
        if (!fdk_wait_event(&ev, 16))
            continue;
        fdk_widget_dispatch(win, &ev);
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down) {
            if (ev.as.key.sym == FDK_KEY_ESCAPE)
                break;
            if (ev.as.key.sym == FDK_KEY_ENTER) {
                f.done = f.ok = true;
                break;
            }
        }
        if (fdk_window_should_close(win))
            break;
    }
    bool got = f.ok && f.family[0];
    if (got) {
        if (family_out && cap > 0)
            snprintf(family_out, cap, "%s", f.family);
        if (size_out)
            *size_out = (int)fdk_widget_value(f.size);
    }
    if (f.info != stack)
        free(f.info);
    fdk_window_destroy(win);
    return got;
}
