/*
 * clipboard_formats.c — the multi-format clipboard: the provider
 * model (offer mimes + a callback that produces the bytes when a
 * peer pastes), the read side (request one mime, get bytes), and the
 * three staple wrappers (text, image/png, text/uri-list). The
 * platform halves live in the backends; this file owns the shared
 * state and the public entry points.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ------------------------------------------------------------- provider ---
 * The app's offer: a list of mimes plus the callback that renders
 * them. Kept here so both backends reach the same data.
 */
typedef struct {
    char **mimes;
    int n_mimes;
    fdk_clipboard_provider provider;
    void *user;
} fdk__formats;

static fdk__formats g_formats;
static bool g_formats_owned; /* set via the formats API (vs plain text) */

void fdk__clipboard_formats_clear(void)
{
    for (int i = 0; i < g_formats.n_mimes; i++)
        free(g_formats.mimes[i]);
    free(g_formats.mimes);
    memset(&g_formats, 0, sizeof g_formats);
    g_formats_owned = false;
}

/* Called by a backend when a peer requests 'mime' from us: fills the
 * malloc'd buffer through the provider. Returns the size (0: the
 * provider declined). */
size_t fdk__clipboard_provide(const char *mime, unsigned char **out)
{
    if (!g_formats.provider || !out)
        return 0;
    *out = NULL;
    size_t n = g_formats.provider(mime, g_formats.user, out);
    if (!n) {
        free(*out);
        *out = NULL;
        return 0;
    }
    return n;
}

bool fdk__clipboard_mime_offered(const char *mime)
{
    for (int i = 0; i < g_formats.n_mimes; i++)
        if (strcmp(g_formats.mimes[i], mime) == 0)
            return true;
    return false;
}

/* The provider-side entry: register the formats, then let the backend
 * take the selection with the same TARGETS/offer machinery as plain
 * text. */
int fdk_clipboard_set_formats(const char *const *mimes, int n_mimes,
                              fdk_clipboard_provider provider, void *user)
{
    if (!mimes || n_mimes <= 0 || !provider || !mimes[0]) {
        fdk__set_error("clipboard: no mimes or provider given");
        return -1;
    }
    char **copy = calloc((size_t)n_mimes, sizeof(char *));
    if (!copy)
        return -1;
    for (int i = 0; i < n_mimes; i++) {
        copy[i] = mimes[i] ? strdup(mimes[i]) : NULL;
        if (!copy[i]) {
            while (--i >= 0)
                free(copy[i]);
            free(copy);
            return -1;
        }
    }
    fdk__clipboard_formats_clear();
    g_formats.mimes = copy;
    g_formats.n_mimes = n_mimes;
    g_formats.provider = provider;
    g_formats.user = user;
    g_formats_owned = true;

    if (!fdk__backend || !fdk__backend->clipboard_set_formats) {
        fdk__set_error("clipboard: the %s backend has no format support",
                       fdk_backend_name());
        return -1;
    }
    return fdk__backend->clipboard_set_formats(mimes, n_mimes);
}

/* B9: the cross-thread cancel flag. The wait loops below (and the
 * per-backend receive loops in platform_wayland.c and
 * xcb_clipboard.inc) check it between poll iterations. */
volatile int fdk__clip_cancel;

int fdk_clipboard_cancel(void)
{
    fdk__clip_cancel = 1;
    return 0;
}

/* every public get starts here: a stale cancel must not poison it */
static void clip_cancel_reset(void)
{
    fdk__clip_cancel = 0;
}

unsigned char *fdk_clipboard_get_format(const char *mime, size_t *out_len,
                                        int timeout_ms)
{
    if (!mime || !*mime) {
        fdk__set_error("clipboard: empty mime");
        return NULL;
    }
    clip_cancel_reset();
    if (!fdk__backend || !fdk__backend->clipboard_get_format) {
        fdk__set_error("clipboard: the %s backend has no format support",
                       fdk_backend_name());
        return NULL;
    }
    return fdk__backend->clipboard_get_format(mime, out_len, timeout_ms);
}

/* ---------------------------------------------------------- the staples ---

 * image/png: the provider encodes lazily at PASTE time (a peer asking
 * for image/png gets a fresh fdk_png_encode of the image the app
 * set). The image is copied here because the caller's may go away.
 */
typedef struct {
    fdk_image img;
} png_clip;

static size_t png_provider(const char *mime, void *user, unsigned char **out)
{
    if (strcmp(mime, "image/png") != 0)
        return 0;
    png_clip *pc = user;
    return fdk_png_encode(&pc->img, out);
}

static png_clip g_png_clip;

int fdk_clipboard_set_image(const fdk_image *img)
{
    if (!img || !img->pixels || img->w <= 0 || img->h <= 0) {
        fdk__set_error("clipboard: empty image");
        return -1;
    }
    size_t npx = (size_t)img->w * (size_t)img->h;
    uint32_t *px = fdk__mem_alloc(npx, sizeof(uint32_t));
    if (!px)
        return -1;
    memcpy(px, img->pixels, npx * sizeof(uint32_t));
    free(g_png_clip.img.pixels);
    g_png_clip.img.w = img->w;
    g_png_clip.img.h = img->h;
    g_png_clip.img.pixels = px;

    const char *mimes[] = { "image/png" };
    return fdk_clipboard_set_formats(mimes, 1, png_provider, &g_png_clip);
}

unsigned char *fdk_clipboard_get_image(fdk_image *out, int timeout_ms)
{
    if (!out) {
        fdk__set_error("clipboard: NULL image out");
        return NULL;
    }
    size_t n = 0;
    unsigned char *png = fdk_clipboard_get_format("image/png", &n,
                                                   timeout_ms);
    if (!png)
        return NULL;
    /* decode through the existing loader: write to a memfile-free
     * path is overkill for the format pair — temp file it */
    /* mkstemp wants the template to END in X's; the loader sniffs
     * magic bytes, not extensions */
    char path[] = "/tmp/fdk-clip-png-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        free(png);
        fdk__set_error("clipboard: no temp file for the png decode");
        return NULL;
    }
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        /* fdopen takes the fd only on success */
        close(fd);
        unlink(path);
        free(png);
        fdk__set_error("clipboard: fdopen failed for the png decode");
        return NULL;
    }
    fwrite(png, 1, n, f);
    fclose(f);
    int rc = fdk_image_load(path, out);
    unlink(path);
    free(png);
    if (rc != 0)
        return NULL;
    return (unsigned char *)out->pixels; /* non-NULL marker: decoded */
}

/* text/uri-list: "file://path\r\n" per line, a leading '#' comment
 * line is allowed and skipped by readers. */
typedef struct {
    char **paths;
    int n_paths;
} uri_clip;

static size_t uri_provider(const char *mime, void *user, unsigned char **out)
{
    if (strcmp(mime, "text/uri-list") != 0)
        return 0;
    uri_clip *uc = user;
    /* total size: each "file://" + path + "\r\n" */
    size_t total = 0;
    for (int i = 0; i < uc->n_paths; i++) {
        size_t one = strlen(uc->paths[i]);
        if (total > SIZE_MAX - 16 || one > SIZE_MAX - 16 - total)
            return 0; /* the sum would wrap */
        total += 7 + one + 2;
    }
    unsigned char *buf = malloc(total + 1);
    if (!buf)
        return 0;
    size_t o = 0;
    for (int i = 0; i < uc->n_paths; i++) {
        memcpy(buf + o, "file://", 7);
        o += 7;
        size_t l = strlen(uc->paths[i]);
        memcpy(buf + o, uc->paths[i], l);
        o += l;
        buf[o++] = '\r';
        buf[o++] = '\n';
    }
    buf[o] = '\0';
    *out = buf;
    return o;
}

static uri_clip g_uri_clip;

int fdk_clipboard_set_file_list(const char *const *paths, int n_paths)
{
    if (!paths || n_paths <= 0 || !paths[0]) {
        fdk__set_error("clipboard: no paths given");
        return -1;
    }
    char **copy = calloc((size_t)n_paths, sizeof(char *));
    if (!copy)
        return -1;
    for (int i = 0; i < n_paths; i++) {
        copy[i] = paths[i] ? strdup(paths[i]) : NULL;
        if (!copy[i]) {
            while (--i >= 0)
                free(copy[i]);
            free(copy);
            return -1;
        }
    }
    for (int i = 0; i < g_uri_clip.n_paths; i++)
        free(g_uri_clip.paths[i]);
    free(g_uri_clip.paths);
    g_uri_clip.paths = copy;
    g_uri_clip.n_paths = n_paths;

    const char *mimes[] = { "text/uri-list" };
    return fdk_clipboard_set_formats(mimes, 1, uri_provider, &g_uri_clip);
}

unsigned char *fdk_clipboard_get_file_list(char ***out_paths, int *out_n,
                                           int timeout_ms)
{
    if (!out_paths || !out_n) {
        fdk__set_error("clipboard: NULL out array");
        return NULL;
    }
    *out_paths = NULL;
    *out_n = 0;
    size_t n = 0;
    unsigned char *raw = fdk_clipboard_get_format("text/uri-list", &n,
                                                  timeout_ms);
    if (!raw)
        return NULL;
    /* parse: skip comment lines (#), strip 'file://', split at CRLF/LF */
    char **list = NULL;
    int count = 0;
    size_t i = 0;
    while (i < n) {
        while (i < n && (raw[i] == '\r' || raw[i] == '\n'))
            i++;
        if (i >= n)
            break;
        size_t start = i;
        while (i < n && raw[i] != '\r' && raw[i] != '\n')
            i++;
        if (raw[start] == '#')
            continue; /* comment */
        size_t len = i - start;
        const char *line = (const char *)raw + start;
        if (len > 7 && strncmp(line, "file://", 7) == 0) {
            line += 7;
            len -= 7;
        }
        char **grown = fdk__mem_grow(list, (size_t)(count + 1),
                                     sizeof(char *));
        if (!grown)
            break;
        list = grown;
        char *item = malloc(len + 1);
        if (!item)
            break;
        memcpy(item, line, len);
        item[len] = '\0';
        list[count++] = item;
    }
    free(raw);
    *out_paths = list;
    *out_n = count;
    if (!count) {
        fdk__set_error("clipboard: uri-list had no file lines");
        return NULL;
    }
    return (unsigned char *)1; /* a marker: the caller owns *out_paths */
}

/* ------------------------------------------------------------- primary ---
 * Text-only pair for the primary selection; backends with real
 * support override these. */
FDK_API int fdk_clipboard_offer_manager(int timeout_ms)
{
    if (!fdk__backend || !fdk__backend->clipboard_offer_manager) {
        fdk__set_error("clipboard: the %s backend has no clipboard "
                       "manager support", fdk_backend_name());
        return -1;
    }
    return fdk__backend->clipboard_offer_manager(timeout_ms);
}

/* list what the current owner offers: backends fill the buffer with
 * NUL-separated names; NULL vtable entry = the backend cannot list */
int fdk_clipboard_formats(char *buf, size_t cap, int timeout_ms)
{
    if (!buf || !cap) {
        fdk__set_error("clipboard: no buffer");
        return -1;
    }
    buf[0] = 0;
    clip_cancel_reset();
    if (!fdk__backend || !fdk__backend->clipboard_formats) {
        fdk__set_error("clipboard: the %s backend does not list "
                       "formats", fdk_backend_name());
        return -1;
    }
    return fdk__backend->clipboard_formats(buf, cap, timeout_ms);
}

FDK_API int fdk_primary_set_text(const char *utf8)
{
    if (!utf8 || !*utf8) {
        fdk__set_error("primary: empty text");
        return -1;
    }
    if (!fdk__backend || !fdk__backend->primary_set) {
        fdk__set_error("primary: the %s backend has no primary "
                       "selection", fdk_backend_name());
        return -1;
    }
    return fdk__backend->primary_set(utf8, strlen(utf8));
}

int fdk_primary_get_text(char *buf, size_t cap, int timeout_ms)
{
    if (!buf || cap == 0)
        return 0;
    buf[0] = '\0';
    if (!fdk__backend || !fdk__backend->primary_get) {
        fdk__set_error("primary: the %s backend has no primary "
                       "selection", fdk_backend_name());
        return 0;
    }
    int n = fdk__backend->primary_get(buf, cap, timeout_ms);
    if (n < 0)
        return 0;
    if ((size_t)n >= cap)
        n = (int)cap - 1;
    buf[n] = '\0';
    return n;
}

/* Never call a blocking clipboard getter from a timer. The selection
 * notify/property events or a nonblocking offer pipe advance the read. */
static struct {
    char *mime;
    unsigned char *data;
    size_t size, capacity;
    uint64_t deadline;
    fdk_timer timer;
    fdk_clipboard_done done;
    void *user;
    int (*step)(bool,const char *);
    void (*reset)(void);
    bool started;
} transfer;

int fdk__clip_append(const void *p,size_t n)
{
    if (!transfer.done || n>SIZE_MAX-1-transfer.size) return -1;
    size_t needed=transfer.size+n+1;
    if (needed>transfer.capacity) {
        size_t cap=needed<=SIZE_MAX/2 ? needed*2 : needed;
        void *copy=realloc(transfer.data,cap);
        if (!copy) return -1;
        transfer.data=copy;
        transfer.capacity=cap;
    }
    if (n) memcpy(transfer.data+transfer.size,p,n);
    transfer.size+=n;
    transfer.data[transfer.size]=0;
    return 0;
}

void fdk__clip_async_reset(void)
{
    if (transfer.timer) fdk_timer_cancel(transfer.timer);
    if (transfer.reset) transfer.reset();
    free(transfer.mime);
    free(transfer.data);
    memset(&transfer,0,sizeof transfer);
}

static void transfer_poll(void *unused)
{
    (void)unused;
    int result=-1;
    if (!fdk__clip_cancel && fdk_time_ms()<transfer.deadline)
        result=transfer.step(!transfer.started,transfer.mime);
    transfer.started=true;
    if (!result) return;
    fdk_clipboard_done done=transfer.done;
    void *user=transfer.user;
    unsigned char *data=transfer.data;
    size_t n=transfer.size;
    transfer.data=NULL;
    fdk__clip_async_reset();
    done(result>0 ? data : NULL,result>0 ? n : 0,user);
    free(data);
}

int fdk_clipboard_get_async(const char *mime,int timeout_ms,
                            fdk_clipboard_done done,void *user)
{
    if (!mime || !*mime || !done || !fdk__backend || transfer.done) return -1;
#ifdef FDK_HAVE_XCB
    if (!strcmp(fdk_backend_name(),"x11")) {
        transfer.step=fdk__xcb_async_step;
        transfer.reset=fdk__xcb_async_reset;
    }
#endif
#ifdef FDK_HAVE_WAYLAND
    if (!strcmp(fdk_backend_name(),"wayland")) {
        transfer.step=fdk__wl_async_step;
        transfer.reset=fdk__wl_async_reset;
    }
#endif
    if (!transfer.step) {
        fdk__set_error("async clipboard unsupported by this backend");
        return -1;
    }
    transfer.mime=strdup(mime);
    transfer.done=done;
    transfer.user=user;
    transfer.deadline=fdk_time_ms()+(timeout_ms<0 ? 5000 : timeout_ms);
    clip_cancel_reset();
    if (!transfer.mime || !(transfer.timer=fdk_timer_every(2,transfer_poll,NULL))) {
        fdk__clip_async_reset();
        return -1;
    }
    return 0;
}
