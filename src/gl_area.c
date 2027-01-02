/* gl_area.c — OpenGL content inside a widget window. See the GL area
 * section of fdk.h for the contract. An area is a custom widget whose
 * hooks live here; its pixels come from an offscreen framebuffer on the
 * window's area context (gl_backend.c), read back and composited into
 * the canvas at the widget's rectangle, so every present path carries
 * them. The context is the area's own: the application's GL state never
 * meets FDK's drawing. */

#include "fdk_internal.h"
#include "gl_backend.h"
#include "widget_internal.h"

/* GL types and constants (desktop GL 2.x compatibility + framebuffer
 * objects), as the runtime-loaded entry points use them */
typedef unsigned int GLenum_;
typedef unsigned int GLuint_;
typedef int GLint_;
typedef int GLsizei_;
typedef unsigned int GLbitfield_;
typedef float GLfloat_;
#define APIENTRYP *
#define GL_RGBA 0x1908u
#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_DEPTH_BUFFER_BIT 0x0100u
#define GL_STENCIL_BUFFER_BIT 0x0400u

#define GA_FRAMEBUFFER 0x8D40u
#define GA_COLOR_ATTACHMENT0 0x8CE0u
#define GA_DEPTH_STENCIL_ATTACHMENT 0x821Au
#define GA_FRAMEBUFFER_COMPLETE 0x8CD5u
#define GA_RENDERBUFFER 0x8D41u
#define GA_DEPTH_STENCIL 0x84F9u
#define GA_DEPTH24_STENCIL8 0x88F0u
#define GA_TEXTURE_2D 0x0DE1u
#define GA_RGBA8 0x8058u
#define GA_UNSIGNED_BYTE 0x1401u
#define GA_NEAREST 0x2600u
#define GA_TEXTURE_MIN_FILTER 0x2801u
#define GA_TEXTURE_MAG_FILTER 0x2800u
#define GA_TEXTURE_WRAP_S 0x2802u
#define GA_TEXTURE_WRAP_T 0x2803u
#define GA_CLAMP_TO_EDGE 0x812Fu
#define GA_SCISSOR_TEST 0x0C11u
#define GA_PACK_ALIGNMENT 0x0D05u
#define GA_NO_ERROR 0u

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GA_MAX_ERRORS 16u

typedef void (APIENTRYP GA_GenFramebuffers)(GLsizei_, GLuint_ *);
typedef void (APIENTRYP GA_BindFramebuffer)(GLenum_, GLuint_);
typedef void (APIENTRYP GA_DeleteFramebuffers)(GLsizei_, const GLuint_ *);
typedef GLenum_ (APIENTRYP GA_CheckFramebufferStatus)(GLenum_);
typedef void (APIENTRYP GA_GenRenderbuffers)(GLsizei_, GLuint_ *);
typedef void (APIENTRYP GA_BindRenderbuffer)(GLenum_, GLuint_);
typedef void (APIENTRYP GA_RenderbufferStorage)(GLenum_, GLenum_, GLsizei_, GLsizei_);
typedef void (APIENTRYP GA_DeleteRenderbuffers)(GLsizei_, const GLuint_ *);
typedef void (APIENTRYP GA_FramebufferTexture2D)(GLenum_, GLenum_, GLenum_, GLuint_, GLint_);
typedef void (APIENTRYP GA_FramebufferRenderbuffer)(GLenum_, GLenum_, GLenum_, GLuint_);
typedef void (APIENTRYP GA_GenTextures)(GLsizei_, GLuint_ *);
typedef void (APIENTRYP GA_DeleteTextures)(GLsizei_, const GLuint_ *);
typedef void (APIENTRYP GA_BindTexture)(GLenum_, GLuint_);
typedef void (APIENTRYP GA_TexParameteri)(GLenum_, GLenum_, GLint_);
typedef void (APIENTRYP GA_TexImage2D)(GLenum_, GLint_, GLint_, GLsizei_, GLsizei_,
                                        GLint_, GLenum_, GLenum_, const void *);
typedef void (APIENTRYP GA_Viewport)(GLint_, GLint_, GLsizei_, GLsizei_);
typedef void (APIENTRYP GA_Scissor)(GLint_, GLint_, GLsizei_, GLsizei_);
typedef void (APIENTRYP GA_Enable)(GLenum_);
typedef void (APIENTRYP GA_Disable)(GLenum_);
typedef void (APIENTRYP GA_ClearColor)(GLfloat_, GLfloat_, GLfloat_, GLfloat_);
typedef void (APIENTRYP GA_Clear)(GLbitfield_);
typedef void (APIENTRYP GA_PixelStorei)(GLenum_, GLint_);
typedef void (APIENTRYP GA_ReadPixels)(GLint_, GLint_, GLsizei_, GLsizei_,
                                       GLenum_, GLenum_, void *);
typedef GLenum_ (APIENTRYP GA_GetError)(void);

typedef struct {
    GA_GenFramebuffers GenFramebuffers;
    GA_BindFramebuffer BindFramebuffer;
    GA_DeleteFramebuffers DeleteFramebuffers;
    GA_CheckFramebufferStatus CheckFramebufferStatus;
    GA_GenRenderbuffers GenRenderbuffers;
    GA_BindRenderbuffer BindRenderbuffer;
    GA_RenderbufferStorage RenderbufferStorage;
    GA_DeleteRenderbuffers DeleteRenderbuffers;
    GA_FramebufferTexture2D FramebufferTexture2D;
    GA_FramebufferRenderbuffer FramebufferRenderbuffer;
    GA_GenTextures GenTextures;
    GA_DeleteTextures DeleteTextures;
    GA_BindTexture BindTexture;
    GA_TexParameteri TexParameteri;
    GA_TexImage2D TexImage2D;
    GA_Viewport Viewport;
    GA_Scissor Scissor;
    GA_Enable Enable;
    GA_Disable Disable;
    GA_ClearColor ClearColor;
    GA_Clear Clear;
    GA_PixelStorei PixelStorei;
    GA_ReadPixels ReadPixels;
    GA_GetError GetError;
} ga_funcs;

static ga_funcs ga;
static bool ga_loaded, ga_missing;

static bool ga_load(void)
{
    if (ga_loaded)
        return !ga_missing;
    ga_loaded = true;
    struct { const char *name; void **slot; } tab[] = {
        { "glGenFramebuffers", (void **)&ga.GenFramebuffers },
        { "glBindFramebuffer", (void **)&ga.BindFramebuffer },
        { "glDeleteFramebuffers", (void **)&ga.DeleteFramebuffers },
        { "glCheckFramebufferStatus", (void **)&ga.CheckFramebufferStatus },
        { "glGenRenderbuffers", (void **)&ga.GenRenderbuffers },
        { "glBindRenderbuffer", (void **)&ga.BindRenderbuffer },
        { "glRenderbufferStorage", (void **)&ga.RenderbufferStorage },
        { "glDeleteRenderbuffers", (void **)&ga.DeleteRenderbuffers },
        { "glFramebufferTexture2D", (void **)&ga.FramebufferTexture2D },
        { "glFramebufferRenderbuffer", (void **)&ga.FramebufferRenderbuffer },
        { "glGenTextures", (void **)&ga.GenTextures },
        { "glDeleteTextures", (void **)&ga.DeleteTextures },
        { "glBindTexture", (void **)&ga.BindTexture },
        { "glTexParameteri", (void **)&ga.TexParameteri },
        { "glTexImage2D", (void **)&ga.TexImage2D },
        { "glViewport", (void **)&ga.Viewport },
        { "glScissor", (void **)&ga.Scissor },
        { "glEnable", (void **)&ga.Enable },
        { "glDisable", (void **)&ga.Disable },
        { "glClearColor", (void **)&ga.ClearColor },
        { "glClear", (void **)&ga.Clear },
        { "glPixelStorei", (void **)&ga.PixelStorei },
        { "glReadPixels", (void **)&ga.ReadPixels },
        { "glGetError", (void **)&ga.GetError },
    };
    ga_missing = false;
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        fdk_gl_proc p = fdk__gl_lookup(tab[i].name);
        if (!p) {
            ga_missing = true;
            continue;
        }
        memcpy(tab[i].slot, &p, sizeof p);
    }
    return !ga_missing;
}

struct fdk_gl_area {
    fdk_widget *w;
    fdk_window *win;
    fdk_gl_area_render_fn render;
    void *user;
    fdk_gl_area_input_fn input;
    void *input_user;
    unsigned fbo, tex, rb;   /* the offscreen framebuffer (0 = none yet) */
    int tex_w, tex_h;
    unsigned generation;     /* the window's gl_generation the framebuffer was
                              * made at: a recovered context has none of it */
    unsigned char *buf;      /* readback rows, RGBA, bottom row first */
    uint32_t *pixels;        /* the straight ARGB image composited */
    size_t cap;              /* pixels of both buffers */
    unsigned last_error;
    int pref_w, pref_h;      /* the preferred size */
    bool lost;               /* the context could not be made current */
};

/* ------------------------------------------------------------ context --
 * The window's area context, made on first use. Returns false with an
 * error when the platform has none to give. */
static bool area_context(fdk_window *win)
{
    if (win->gl_area_ctx)
        return true;
    if (!fdk__backend || !fdk__backend->gl_area_init) {
        fdk__set_error("GL areas need a GL context: this backend has none");
        return false;
    }
    if (!fdk__backend->gl_area_init(win)) {
        fdk__set_error("GL areas: no GL context on this display");
        return false;
    }
    return true;
}

static bool buffer_size(struct fdk_gl_area *a, int w, int h)
{
    size_t need = (size_t)w * (size_t)h;
    if (a->cap < need) {
        unsigned char *buf = realloc(a->buf, need * 4u);
        if (!buf)
            return false;
        a->buf = buf;
        uint32_t *px = realloc(a->pixels, need * sizeof *px);
        if (!px)
            return false;
        a->pixels = px;
        a->cap = need;
    }
    return true;
}

/* the offscreen framebuffer at w x h (reallocated when the size changes) */
static bool ensure_framebuffer(struct fdk_gl_area *a, int w, int h)
{
    if (a->fbo && a->tex_w == w && a->tex_h == h && a->generation == a->win->gl_generation)
        return true;
    ga.DeleteFramebuffers(1, &a->fbo);
    ga.DeleteTextures(1, &a->tex);
    ga.DeleteRenderbuffers(1, &a->rb);
    a->fbo = a->tex = a->rb = 0;
    ga.GenFramebuffers(1, &a->fbo);
    ga.GenTextures(1, &a->tex);
    ga.GenRenderbuffers(1, &a->rb);
    if (!a->fbo || !a->tex || !a->rb)
        return false;
    ga.BindTexture(GA_TEXTURE_2D, a->tex);
    ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_MIN_FILTER, GA_NEAREST);
    ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_MAG_FILTER, GA_NEAREST);
    ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_WRAP_S, GA_CLAMP_TO_EDGE);
    ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_WRAP_T, GA_CLAMP_TO_EDGE);
    ga.TexImage2D(GA_TEXTURE_2D, 0, GA_RGBA8, w, h, 0, GL_RGBA,
                  GA_UNSIGNED_BYTE, NULL);
    ga.BindRenderbuffer(GA_RENDERBUFFER, a->rb);
    ga.RenderbufferStorage(GA_RENDERBUFFER, GA_DEPTH24_STENCIL8, w, h);
    ga.BindFramebuffer(GA_FRAMEBUFFER, a->fbo);
    ga.FramebufferTexture2D(GA_FRAMEBUFFER, GA_COLOR_ATTACHMENT0,
                            GA_TEXTURE_2D, a->tex, 0);
    ga.FramebufferRenderbuffer(GA_FRAMEBUFFER, GA_DEPTH_STENCIL_ATTACHMENT,
                               GA_RENDERBUFFER, a->rb);
    GLenum_ status = ga.CheckFramebufferStatus(GA_FRAMEBUFFER);
    if (status != GA_FRAMEBUFFER_COMPLETE) {
        a->last_error = status;
        ga.BindFramebuffer(GA_FRAMEBUFFER, 0);
        ga.DeleteFramebuffers(1, &a->fbo);
        ga.DeleteTextures(1, &a->tex);
        ga.DeleteRenderbuffers(1, &a->rb);
        a->fbo = a->tex = a->rb = 0;
        return false;
    }
    a->tex_w = w;
    a->tex_h = h;
    a->generation = a->win->gl_generation;
    return true;
}

/* RGBA rows from the framebuffer (bottom row first, premultiplied) to
 * straight ARGB rows for the canvas (top row first) */
static void convert(struct fdk_gl_area *a, int w, int h)
{
    const unsigned char *src = a->buf;
    for (int y = 0; y < h; y++) {
        const unsigned char *in = src + (size_t)(h - 1 - y) * (size_t)w * 4u;
        uint32_t *out = a->pixels + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            unsigned r = in[0], g = in[1], b = in[2], al = in[3];
            uint32_t c;
            if (al == 255 || al == 0) {
                c = (uint32_t)(al << 24 | r << 16 | g << 8 | b);
            } else {
                /* un-premultiply: the canvas blends straight alpha */
                unsigned rr = (r * 255u + al / 2) / al;
                unsigned gg = (g * 255u + al / 2) / al;
                unsigned bb = (b * 255u + al / 2) / al;
                if (rr > 255) rr = 255;
                if (gg > 255) gg = 255;
                if (bb > 255) bb = 255;
                c = (uint32_t)(al << 24 | rr << 16 | gg << 8 | bb);
            }
            out[x] = c;
            in += 4;
        }
    }
}

static void area_draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    (void)focused;
    struct fdk_gl_area *a = user;
    int aw = w->w, ah = w->h;
    if (aw < 1 || ah < 1)
        return;
    if (!ga_load()) {
        a->lost = true;
        return;
    }
    if (!area_context(a->win) || !fdk__gl_area_make_current(a->win)) {
        a->lost = true;
        return;
    }
    a->lost = false;
    bool ok = ensure_framebuffer(a, aw, ah) && buffer_size(a, aw, ah);
    if (ok) {
        ga.BindFramebuffer(GA_FRAMEBUFFER, a->fbo);
        ga.Viewport(0, 0, aw, ah);
        ga.Disable(GA_SCISSOR_TEST);
        ga.ClearColor(0.f, 0.f, 0.f, 0.f);
        ga.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        if (a->render)
            a->render(w, aw, ah, a->user);
        /* the callback's errors are its own: report the first, clear
         * the rest so the window's present path does not see them */
        a->last_error = 0;
        for (unsigned i = 0; i < GA_MAX_ERRORS; i++) {
            GLenum_ e = ga.GetError();
            if (e == GA_NO_ERROR)
                break;
            if (!a->last_error)
                a->last_error = e;
        }
        ga.PixelStorei(GA_PACK_ALIGNMENT, 1);
        ga.ReadPixels(0, 0, aw, ah, GL_RGBA, GA_UNSIGNED_BYTE, a->buf);
        ga.PixelStorei(GA_PACK_ALIGNMENT, 4);
        ga.BindFramebuffer(GA_FRAMEBUFFER, 0);
        convert(a, aw, ah);
    }
    fdk__gl_area_release(a->win);
    if (ok) {
        fdk_image img = { aw, ah, a->pixels };
        fdk_canvas_draw_image(cv, &img, w->x, w->y);
    }
}

/* the preferred size: the one the area was created with */
static void area_measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w;
    struct fdk_gl_area *a = user;
    *width = a->pref_w;
    *height = a->pref_h;
}

static bool area_input(fdk_widget *w, const fdk_event *ev, void *user)
{
    struct fdk_gl_area *a = user;
    return a->input ? a->input(w, ev, a->input_user) : false;
}

static const fdk_custom_hooks area_hooks = {
    .measure = area_measure,
    .draw = area_draw,
    .input = area_input,
};

/* called by fdk_widget_destroy: the GL objects go while the window's
 * context still exists */
void fdk__gl_area_destroy(fdk_widget *w)
{
    struct fdk_gl_area *a = w->gl_area;
    if (!a)
        return;
    w->gl_area = NULL;
    if (a->fbo && !a->lost && ga_load() && fdk__gl_area_make_current(a->win)) {
        ga.BindFramebuffer(GA_FRAMEBUFFER, 0);
        ga.DeleteFramebuffers(1, &a->fbo);
        ga.DeleteTextures(1, &a->tex);
        ga.DeleteRenderbuffers(1, &a->rb);
        fdk__gl_area_release(a->win);
    }
    free(a->buf);
    free(a->pixels);
    free(a);
}

fdk_widget *fdk_gl_area_create(fdk_widget *parent, int width, int height)
{
    if (!parent || !parent->win) {
        fdk__set_error("fdk_gl_area_create: the parent needs a window");
        return NULL;
    }
    if (width < 1 || height < 1) {
        fdk__set_error("fdk_gl_area_create: %dx%d is not a size", width, height);
        return NULL;
    }
    if (!area_context(parent->win))
        return NULL;
    struct fdk_gl_area *a = calloc(1, sizeof *a);
    if (!a) {
        fdk__set_error("fdk_gl_area_create: out of memory");
        return NULL;
    }
    a->w = fdk_widget_add(parent, FDK_W_CUSTOM);
    if (!a->w) {
        free(a);
        fdk__set_error("fdk_gl_area_create: out of memory");
        return NULL;
    }
    a->win = parent->win;
    a->pref_w = width;
    a->pref_h = height;
    a->w->gl_area = a;
    fdk_widget_set_custom(a->w, &area_hooks, a);
    fdk_widget_set_size(a->w, width, height);
    fdk_widget_set_text(a->w, "GL area");
    return a->w;
}

bool fdk_gl_area_set_render(fdk_widget *area, fdk_gl_area_render_fn render,
                            void *user)
{
    if (!area || !area->gl_area)
        return false;
    area->gl_area->render = render;
    area->gl_area->user = user;
    fdk_widget_invalidate(area);
    return true;
}

bool fdk_gl_area_set_input(fdk_widget *area, fdk_gl_area_input_fn input,
                           void *user)
{
    if (!area || !area->gl_area)
        return false;
    area->gl_area->input = input;
    area->gl_area->input_user = user;
    return true;
}

bool fdk_gl_area_available(const fdk_widget *area)
{
    return area && area->gl_area && !area->gl_area->lost;
}

bool fdk_gl_area_make_current(fdk_widget *area)
{
    if (!area || !area->gl_area)
        return false;
    struct fdk_gl_area *a = area->gl_area;
    if (!area_context(a->win))
        return false;
    if (!fdk__gl_area_make_current(a->win)) {
        a->lost = true;
        return false;
    }
    a->lost = false;
    return true;
}

void fdk_gl_area_release(fdk_widget *area)
{
    if (area && area->gl_area)
        fdk__gl_area_release(area->gl_area->win);
}

bool fdk_gl_area_sync(const fdk_widget *area, int timeout_ms)
{
    if (!area || !area->gl_area || !area_context(area->gl_area->win))
        return false;
    if (!fdk_gl_area_make_current((fdk_widget *)area))
        return false;
    bool done = fdk__gl_sync(timeout_ms);
    fdk__gl_area_release(area->gl_area->win);
    return done;
}

bool fdk_gl_area_texture_from_image(const fdk_widget *area, const fdk_image *img, unsigned *name)
{
    if (!area || !area->gl_area || !img || !img->pixels || img->w <= 0 || img->h <= 0 || !name ||
        !ga_load() || !area_context(area->gl_area->win))
        return false;
    if (!fdk_gl_area_make_current((fdk_widget *)area))
        return false;
    size_t n = (size_t)img->w * (size_t)img->h;
    unsigned char *rgba = malloc(n * 4);
    unsigned tex = 0;
    if (rgba) {
        /* premultiplied RGBA rows, as the framebuffer holds them */
        for (size_t i = 0; i < n; i++) {
            uint32_t c = img->pixels[i];
            unsigned a = c >> 24;
            rgba[4 * i] = (unsigned char)(((c >> 16 & 255) * a + 127) / 255);
            rgba[4 * i + 1] = (unsigned char)(((c >> 8 & 255) * a + 127) / 255);
            rgba[4 * i + 2] = (unsigned char)(((c & 255) * a + 127) / 255);
            rgba[4 * i + 3] = (unsigned char)a;
        }
        ga.GenTextures(1, &tex);
        ga.BindTexture(GA_TEXTURE_2D, tex);
        ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_MIN_FILTER, 0x2601u /* linear */);
        ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_MAG_FILTER, 0x2601u /* linear */);
        ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_WRAP_S, GA_CLAMP_TO_EDGE);
        ga.TexParameteri(GA_TEXTURE_2D, GA_TEXTURE_WRAP_T, GA_CLAMP_TO_EDGE);
        ga.PixelStorei(GA_PACK_ALIGNMENT, 1);
        ga.TexImage2D(GA_TEXTURE_2D, 0, GA_RGBA8, img->w, img->h, 0, GL_RGBA, GA_UNSIGNED_BYTE, rgba);
        if (ga.GetError() != 0) {
            ga.DeleteTextures(1, &tex);
            tex = 0;
        }
    }
    free(rgba);
    fdk__gl_area_release(area->gl_area->win);
    if (!tex) {
        fdk__set_error("GL area: the texture could not be made");
        return false;
    }
    *name = tex;
    return true;
}

bool fdk_gl_area_image_from_texture(const fdk_widget *area, unsigned name, int w, int h, fdk_image *out)
{
    if (!area || !area->gl_area || !name || w <= 0 || h <= 0 || !out || !ga_load() ||
        !area_context(area->gl_area->win))
        return false;
    if (!fdk_gl_area_make_current((fdk_widget *)area))
        return false;
    unsigned char *rgba = malloc((size_t)w * h * 4);
    uint32_t *pixels = malloc((size_t)w * h * sizeof *pixels);
    unsigned fbo = 0;
    bool ok = rgba && pixels;
    if (ok) {
        ga.GenFramebuffers(1, &fbo);
        ga.BindFramebuffer(GA_FRAMEBUFFER, fbo);
        ga.FramebufferTexture2D(GA_FRAMEBUFFER, GA_COLOR_ATTACHMENT0, GA_TEXTURE_2D, name, 0);
        ok = ga.CheckFramebufferStatus(GA_FRAMEBUFFER) == GA_FRAMEBUFFER_COMPLETE;
        if (ok) {
            ga.PixelStorei(GA_PACK_ALIGNMENT, 1);
            ga.ReadPixels(0, 0, w, h, GL_RGBA, GA_UNSIGNED_BYTE, rgba);
            /* the texture's rows in its own order (a readback starts at
             * its first row), un-premultiplied to straight ARGB */
            for (int y = 0; y < h; y++) {
                const unsigned char *in = rgba + (size_t)y * (size_t)w * 4u;
                uint32_t *line = pixels + (size_t)y * (size_t)w;
                for (int x = 0; x < w; x++, in += 4) {
                    unsigned r = in[0], g = in[1], b = in[2], a = in[3];
                    if (a != 255 && a != 0) {
                        r = (r * 255u + a / 2) / a;
                        g = (g * 255u + a / 2) / a;
                        b = (b * 255u + a / 2) / a;
                        if (r > 255) r = 255;
                        if (g > 255) g = 255;
                        if (b > 255) b = 255;
                    }
                    line[x] = (uint32_t)(a << 24 | r << 16 | g << 8 | b);
                }
            }
        }
        ga.BindFramebuffer(GA_FRAMEBUFFER, 0);
        if (fbo)
            ga.DeleteFramebuffers(1, &fbo);
    }
    free(rgba);
    fdk__gl_area_release(area->gl_area->win);
    if (!ok) {
        free(pixels);
        fdk__set_error("GL area: the texture could not be read back");
        return false;
    }
    out->w = w;
    out->h = h;
    out->pixels = pixels;
    return true;
}

fdk_gl_proc fdk_gl_area_proc(const fdk_widget *area, const char *name)
{
    if (!area || !area->gl_area || !area->gl_area->win->gl_area_ctx)
        return NULL;
    return fdk__gl_lookup(name);
}

unsigned fdk_gl_area_last_error(const fdk_widget *area)
{
    return area && area->gl_area ? area->gl_area->last_error : 0;
}

void fdk_gl_area_render(fdk_widget *area)
{
    fdk_widget_invalidate(area);
}
