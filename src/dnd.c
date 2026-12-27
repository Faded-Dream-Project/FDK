#ifdef FDK_HAVE_XCB
#include "xcb_ext.h"
#endif
/*
 * dnd.c — the widget-level drag-and-drop glue: the drop-target state
 * lives on the widget, the gesture itself in the backends (X11 XDND
 * v5 in platform_xcb.c, wl_data_device in platform_wayland.c). This
 * file owns the public entry points and the hooks the widget layer
 * calls when data lands.
 */
#include "fdk_internal.h"
#include "widget_internal.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void fdk_widget_set_drop_mimes(fdk_widget *w, const char *const *mimes,
                                int n_mimes, fdk_drop_cb on_drop,
                                void *user)
{
    if (!w || !mimes || n_mimes <= 0 || !on_drop) {
        fdk__set_error("dnd: no widget, mimes or callback given");
        return;
    }
    w->n_drop_mimes = 0;
    for (int i = 0; i < n_mimes && i < 8; i++) {
        if (!mimes[i] || !*mimes[i])
            continue;
        snprintf(w->drop_mimes[w->n_drop_mimes],
                 sizeof w->drop_mimes[0], "%s", mimes[i]);
        w->n_drop_mimes++;
    }
    w->on_drop = on_drop;
    w->drop_user = user;
}

/* the built-in drop behavior: no on_drop needed */
static void dnd_default_drop(fdk_widget *w, const char *mime,
                             const unsigned char *data, size_t len)
{
    if (strncmp(mime, "text/plain", 10) == 0
        && (w->type == FDK_W_ENTRY || w->type == FDK_W_TEXTEDIT
            || w->type == FDK_W_TEXTVIEW)) {
        /* insert the text (a trailing NUL is safe: on_drop data is
         * raw bytes, the widget APIs take C strings) */
        char *text = malloc(len + 1);
        if (!text)
            return;
        memcpy(text, data, len);
        text[len] = '\0';
        fdk_widget_set_text(w, text);
        free(text);
        return;
    }
    if (w->type == FDK_W_IMAGE && strcmp(mime, "image/png") == 0) {
        /* decode the PNG bytes: fdk_image_load wants a file; the
         * in-memory decode is the encoder's inverse */
        char path[] = "/tmp/fdk-dnd-XXXXXX";
        int fd = mkstemp(path);
        if (fd < 0)
            return;
        FILE *f = fdopen(fd, "wb");
        if (!f) {
            /* fdopen takes the fd only on success */
            close(fd);
            unlink(path);
            return;
        }
        fwrite(data, 1, len, f);
        fclose(f);
        fdk_image img;
        if (fdk_image_load(path, &img) == 0) {
            fdk_widget_set_image(w, &img); /* the widget copies */
            fdk_image_free(&img);
        }
        unlink(path);
        return;
    }
    if (w->type == FDK_W_ENTRY && strcmp(mime, "text/uri-list") == 0) {
        /* a dropped file onto the chooser's name field: the file's
         * NAME (the last path segment of the first file:// line) */
        char *copy = malloc(len + 1);
        if (!copy)
            return;
        memcpy(copy, data, len);
        copy[len] = '\0';
        char *line = copy;
        char *nl = strchr(line, '\r');
        if (!nl)
            nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, "file://", 7) == 0 && line[7]) {
            char *slash = strrchr(line + 7, '/');
            fdk_widget_set_text(w, slash ? slash + 1 : line + 7);
        }
        free(copy);
        return;
    }
    if (w->type == FDK_W_IMAGE && strcmp(mime, "text/uri-list") == 0) {
        /* a dropped image file: load it (first file:// line) */
        char *copy = malloc(len + 1);
        if (!copy)
            return;
        memcpy(copy, data, len);
        copy[len] = '\0';
        for (char *line = copy; line; line = NULL) {
            char *nl = strchr(line, '\r');
            if (!nl)
                nl = strchr(line, '\n');
            if (nl)
                *nl = '\0';
            if (strncmp(line, "file://", 7) == 0 && line[7]) {
                fdk_image img;
                if (fdk_image_load(line + 7, &img) == 0) {
                    fdk_widget_set_image(w, &img);
                    fdk_image_free(&img);
                }
            }
            if (!nl)
                break;
        }
        free(copy);
        return;
    }
}

/* the backends call this when the gesture delivered bytes onto the
 * widget at window coordinates */
void fdk__dnd_deliver(fdk_widget *w, const char *mime,
                      const unsigned char *data, size_t len, int x, int y)
{
    if (!w || !mime || !data)
        return;
    if (w->on_drop && w->n_drop_mimes > 0) {
        w->on_drop(w, mime, data, len, x, y);
        return;
    }
    dnd_default_drop(w, mime, data, len);
}

/* does this widget accept the mime? the backends' target search.
 * The BUILT-IN widget defaults apply when the app set no explicit
 * drop mimes: entries, textedits and textviews take text drops, the
 * image widget takes image/png and text/uri-list (a dropped file
 * loads), and a file-chooser path field takes file lists. An app's
 * fdk_widget_set_drop_mimes call overrides the defaults entirely. */
bool fdk__dnd_accepts(fdk_widget *w, const char *mime)
{
    if (!w || !mime)
        return false;
    if (w->n_drop_mimes > 0) {
        for (int i = 0; i < w->n_drop_mimes; i++)
            if (strcmp(w->drop_mimes[i], mime) == 0)
                return true;
        return false;
    }
    switch (w->type) {
    case FDK_W_ENTRY: /* the file chooser's name field takes files too */
        return strncmp(mime, "text/plain", 10) == 0
               || strcmp(mime, "text/uri-list") == 0;
    case FDK_W_TEXTEDIT:
    case FDK_W_TEXTVIEW:
        return strncmp(mime, "text/plain", 10) == 0;
    case FDK_W_IMAGE:
        return strcmp(mime, "image/png") == 0
               || strcmp(mime, "text/uri-list") == 0;
    default:
        return false;
    }
}

/* B9: the actions the next drag may perform + the negotiated result
 * of the last finished one; shared by every backend */
unsigned fdk__dnd_allowed = FDK_DND_COPY;
unsigned fdk__dnd_preferred = 0;
unsigned fdk__dnd_last_action;
static bool fdk__dnd_actions_set;

static fdk_image fdk__dnd_preview_img;
static bool fdk__dnd_preview_set;

int fdk_drag_set_preview(const fdk_image *img)
{
    if (fdk__dnd_preview_img.pixels) {
        free(fdk__dnd_preview_img.pixels);
        memset(&fdk__dnd_preview_img, 0, sizeof fdk__dnd_preview_img);
        fdk__dnd_preview_set = false;
    }
    if (!img)
        return 0; /* cleared */
    if (img->w <= 0 || img->h <= 0 || !img->pixels) {
        fdk__set_error("dnd preview: empty image");
        return -1;
    }
    size_t n = (size_t)img->w * (size_t)img->h;
    fdk__dnd_preview_img.pixels = malloc(n * 4);
    if (!fdk__dnd_preview_img.pixels) {
        fdk__set_error("dnd preview: out of memory");
        return -1;
    }
    memcpy(fdk__dnd_preview_img.pixels, img->pixels, n * 4);
    fdk__dnd_preview_img.w = img->w;
    fdk__dnd_preview_img.h = img->h;
    fdk__dnd_preview_set = true;
    return 0;
}

const fdk_image *fdk__dnd_preview(void)
{
    return fdk__dnd_preview_set ? &fdk__dnd_preview_img : NULL;
}

/* B9: XDS source filename and target save directory. Both are process
 * configuration like the drag action/preview declarations; the X11
 * backend consumes them for the wire protocol and the other backends
 * fail honestly rather than pretending file promises exist. */
static char *fdk__dnd_filename_buf;
static char *fdk__dnd_save_dir_buf;

bool fdk__dnd_xds_name_ok(const char *name, size_t len)
{
    if (!name || len == 0 || len > 255)
        return false;
    if ((len == 1 && name[0] == '.')
        || (len == 2 && name[0] == '.' && name[1] == '.'))
        return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c == 0 || c == '/' || c == '\\' || c < 0x20 || c == 0x7f)
            return false;
    }
    return true;
}

const char *fdk__dnd_filename(void)
{
    return fdk__dnd_filename_buf;
}

const char *fdk__dnd_save_dir_path(void)
{
    return fdk__dnd_save_dir_buf;
}

static bool dnd_xds_available(const char *what)
{
    if (!fdk__backend) {
        fdk__set_error("%s: no backend", what);
        return false;
    }
    if (!fdk_backend_supports(FDK_CAP_FILE_PROMISES)) {
        fdk__set_error("%s: the %s backend has no XDS file promises",
                       what, fdk_backend_name());
        return false;
    }
    return true;
}

int fdk_drag_set_filename(const char *name)
{
    if (!dnd_xds_available("dnd filename"))
        return -1;
    if (!name) {
        free(fdk__dnd_filename_buf);
        fdk__dnd_filename_buf = NULL;
        return 0;
    }
    size_t len = strlen(name);
    if (!fdk__dnd_xds_name_ok(name, len)) {
        fdk__set_error("dnd filename: not a safe single-component "
                       "basename");
        return -1;
    }
    char *copy = strdup(name);
    if (!copy) {
        fdk__set_error("dnd filename: out of memory");
        return -1;
    }
    free(fdk__dnd_filename_buf);
    fdk__dnd_filename_buf = copy;
    return 0;
}

int fdk_drop_set_save_dir(const char *path)
{
    if (!dnd_xds_available("drop save dir"))
        return -1;
    if (!path) {
        free(fdk__dnd_save_dir_buf);
        fdk__dnd_save_dir_buf = NULL;
        return 0;
    }
    if (!*path) {
        fdk__set_error("drop save dir: empty path");
        return -1;
    }
    char resolved[PATH_MAX];
#ifdef _WIN32
    if (!_fullpath(resolved, path, sizeof resolved)) {
        fdk__set_error("drop save dir: invalid directory '%s': %s",
                       path, strerror(errno));
        return -1;
    }
#else
    errno = 0;
    if (!realpath(path, resolved)) {
        fdk__set_error("drop save dir: invalid directory '%s': %s",
                       path, strerror(errno));
        return -1;
    }
#endif
    struct stat st;
    if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fdk__set_error("drop save dir: '%s' is not a directory", path);
        return -1;
    }
    if (access(resolved, W_OK | X_OK) != 0) {
        fdk__set_error("drop save dir: '%s' is not writable: %s",
                       path, strerror(errno));
        return -1;
    }
    char *copy = strdup(resolved);
    if (!copy) {
        fdk__set_error("drop save dir: out of memory");
        return -1;
    }
    free(fdk__dnd_save_dir_buf);
    fdk__dnd_save_dir_buf = copy;
    return 0;
}

int fdk_drag_set_actions(unsigned allowed, unsigned preferred)
{
    if (!allowed || (allowed & ~7u) || (preferred & ~7u)
        || !(preferred & allowed)) {
        fdk__set_error("dnd: unknown action bits (allowed=%u "
                       "preferred=%u)", allowed, preferred);
        return -1;
    }
    fdk__dnd_allowed = allowed;
    fdk__dnd_preferred = preferred;
    fdk__dnd_actions_set = true;
    return 0;
}

unsigned fdk_drag_last_action(void)
{
    return fdk__dnd_last_action;
}

int fdk_drag_start(fdk_window *win, fdk_widget *source,
                   const char *const *mimes, int n_mimes,
                   fdk_clipboard_provider provider, void *user,
                   fdk_drag_end_cb on_end)
{
    (void)source;
    (void)provider;
    (void)user;
    (void)on_end;
    if (!win) {
        fdk__set_error("dnd: no window to drag from");
        return -1;
    }
    if (!mimes || n_mimes <= 0 || !provider) {
        fdk__set_error("dnd: no mimes or provider given");
        return -1;
    }
    /* every drag starts from the current declaration (or COPY) */
    fdk__dnd_last_action = 0;
    if (!fdk__dnd_actions_set) {
        fdk__dnd_allowed = FDK_DND_COPY;
        fdk__dnd_preferred = 0;
    }
#ifdef FDK_HAVE_XCB
    if (fdk__backend && !strcmp(fdk_backend_name(),"x11"))
        return fdk__xcb_drag(win,mimes,n_mimes,provider,user,on_end);
#endif
    if (!fdk__backend || !fdk__backend->drag_start) {
        fdk__set_error("dnd: the %s backend has no drag support",
                       fdk_backend_name());
        return -1;
    }
    return fdk__backend->drag_start(win, mimes, n_mimes);
}

/* ------------------------------------------------------ the drag-OUT ---

 * The gesture: a press on a SELECTED range (or any list row) arms
 * the drag; a motion beyond the threshold past the selection starts
 * it. The backends run the wire protocol; the payload comes from the
 * provider the app registered (or the built-in text). */
#define FDK_DRAG_THRESHOLD 8

void fdk_widget_set_drag_source(fdk_widget *w, const char *const *mimes,
                                int n_mimes,
                                fdk_clipboard_provider payload,
                                void *user)
{
    if (!w || !mimes || n_mimes <= 0) {
        fdk__set_error("dnd: no widget or mimes given");
        return;
    }
    w->n_drag_mimes = 0;
    for (int i = 0; i < n_mimes && i < 4; i++) {
        if (!mimes[i] || !*mimes[i])
            continue;
        snprintf(w->drag_mimes[w->n_drag_mimes],
                 sizeof w->drag_mimes[0], "%s", mimes[i]);
        w->n_drag_mimes++;
    }
    w->drag_payload = payload;
    w->drag_user = user;
}

/* the built-in payload: the widget's selected text or the row's text */
static size_t default_drag_payload(const char *mime, void *user,
                                   unsigned char **out)
{
    if (strncmp(mime, "text/plain", 10) != 0)
        return 0;
    fdk_widget *w = user;
    const char *text = NULL;
    if (w->type == FDK_W_LIST) {
        int idx = fdk_widget_selected(w);
        if (idx >= 0)
            text = fdk_widget_list_item(w, idx);
    } else if (w->drag_sel[0]) {
        text = w->drag_sel; /* the snapshot at press time */
    } else {
        text = fdk_widget_entry_selected_text(w);
        if (!text || !*text)
            text = fdk_widget_text(w);
    }
    if (!text)
        return 0;
    *out = (unsigned char *)strdup(text);
    return *out ? strlen(text) : 0;
}

/* the widget layer calls this from its press/motion path: true when
 * the motion STARTED the drag (the platform's gesture takes over) */
bool fdk__dnd_maybe_start(fdk_window *win, fdk_widget *w, int x, int y)
{
    if (!win || !w || !w->drag_pending)
        return false;
    if (abs(x - w->drag_press_x) < FDK_DRAG_THRESHOLD
        && abs(y - w->drag_press_y) < FDK_DRAG_THRESHOLD)
        return false;
    w->drag_pending = false; /* armed once: this motion starts it */
    fdk_clipboard_provider p = w->drag_payload;
    void *user = w->drag_user;
    if (!p) {
        p = default_drag_payload;
        user = w;
    }
    /* register the payload as the clipboard formats: the XDND target
     * reads it through the selection machinery */
    const char *mimes[4];
    int n = 0;
    for (int i = 0; i < w->n_drag_mimes; i++)
        mimes[n++] = w->drag_mimes[i];
    if (n == 0)
        return false;
    fdk_clipboard_set_formats(mimes, n, p, user);
    return fdk_drag_start(win, w, mimes, n, p, user, NULL) == 0;
}

/* arm on a press over a selected range or a list row; the selection
 * TEXT is snapshotted here because the entry's own press handling
 * clears the selection (the caret moves) before the drag starts */
bool fdk__dnd_press(fdk_window *win, fdk_widget *w, int x, int y)
{
    (void)win;
    if (!w || w->n_drag_mimes == 0)
        return false;
    w->drag_pending = true;
    w->drag_press_x = x;
    w->drag_press_y = y;
    const char *sel = NULL;
    if (w->type == FDK_W_ENTRY)
        sel = fdk_widget_entry_selected_text(w);
    if (sel && *sel) {
        snprintf(w->drag_sel, sizeof w->drag_sel, "%s", sel);
    } else {
        /* the textedit's selection: sliced out of the document (the
         * same pattern the PRIMARY hook uses) */
        w->drag_sel[0] = '\0';
    }
    return true;
}
