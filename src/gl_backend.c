/* gl_backend.c — Phase 6: the OpenGL present path. See gl_backend.h
 * for the design. Everything GL/EGL loads at runtime; libfdk
 * links nothing new. */

#include "fdk_internal.h"
#include "gl_backend.h"

#if defined(FDK_HAVE_WAYLAND) || defined(FDK_HAVE_XCB)
#include <dlfcn.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "GL/glcorearb.h"
/* the fixed-pipeline matrix-mode enums are compatibility-profile
 * constants; glcorearb.h (core + ARB only) omits them */
#define FDK_GL_MATRIXMODE_PROJECTION 0x1701u
#define FDK_GL_MATRIXMODE_MODELVIEW  0x1700u

/* ------------------------------------------------------------ GL state --
 * One process-wide loader; per-window context handles live in the
 * fdk_window. The GL 1.x/2.1 compatibility entry points are loaded by
 * name through glXGetProcAddress / eglGetProcAddress — on every GL
 * implementation these resolve the core functions too. */

typedef void (APIENTRYP FDKPFN_Enable)(GLenum);
typedef void (APIENTRYP FDKPFN_GetError)(void);
typedef GLenum (APIENTRYP FDKPFN_PGetError)(void);
typedef const GLubyte *(APIENTRYP FDKPFN_GetString)(GLenum);
typedef void (APIENTRYP FDKPFN_Clear)(GLbitfield);
typedef void (APIENTRYP FDKPFN_ClearColor)(GLfloat, GLfloat, GLfloat,
                                           GLfloat);
typedef void (APIENTRYP FDKPFN_Viewport)(GLint, GLint, GLsizei, GLsizei);
typedef void (APIENTRYP FDKPFN_MatrixMode)(GLenum);
typedef void (APIENTRYP FDKPFN_LoadIdentity)(void);
typedef void (APIENTRYP FDKPFN_Ortho)(GLdouble, GLdouble, GLdouble,
                                      GLdouble, GLdouble, GLdouble);
typedef void (APIENTRYP FDKPFN_GenTextures)(GLsizei, GLuint *);
typedef void (APIENTRYP FDKPFN_DeleteTextures)(GLsizei,
                                               const GLuint *);
typedef void (APIENTRYP FDKPFN_BindTexture)(GLenum, GLuint);
typedef void (APIENTRYP FDKPFN_TexParameteri)(GLenum, GLenum, GLint);
typedef void (APIENTRYP FDKPFN_TexImage2D)(GLenum, GLint, GLint,
                                           GLsizei, GLsizei, GLint,
                                           GLenum, GLenum,
                                           const void *);
typedef void (APIENTRYP FDKPFN_TexSubImage2D)(GLenum, GLint, GLint,
                                              GLint, GLsizei, GLsizei,
                                              GLenum, GLenum,
                                              const void *);
typedef void (APIENTRYP FDKPFN_PixelStorei)(GLenum, GLint);
typedef void (APIENTRYP FDKPFN_Begin)(GLenum);
typedef void (APIENTRYP FDKPFN_End)(void);
typedef void (APIENTRYP FDKPFN_Vertex2f)(GLfloat, GLfloat);
typedef void (APIENTRYP FDKPFN_TexCoord2f)(GLfloat, GLfloat);
typedef void (APIENTRYP FDKPFN_ReadPixels)(GLint, GLint, GLsizei,
                                           GLsizei, GLenum, GLenum,
                                           void *);
typedef void (APIENTRYP FDKPFN_Flush)(void);

static struct {
    void *lib; /* dlopen handle of libGL / libEGL */

    FDKPFN_Enable Enable;
    FDKPFN_PGetError GetError;
    FDKPFN_GetString GetString;
    FDKPFN_Clear Clear;
    FDKPFN_ClearColor ClearColor;
    FDKPFN_Viewport Viewport;
    FDKPFN_MatrixMode MatrixMode;
    FDKPFN_LoadIdentity LoadIdentity;
    FDKPFN_Ortho Ortho;
    FDKPFN_GenTextures GenTextures;
    FDKPFN_DeleteTextures DeleteTextures;
    FDKPFN_BindTexture BindTexture;
    FDKPFN_TexParameteri TexParameteri;
    FDKPFN_TexImage2D TexImage2D;
    FDKPFN_TexSubImage2D TexSubImage2D;
    FDKPFN_PixelStorei PixelStorei;
    FDKPFN_Begin Begin;
    FDKPFN_End End;
    FDKPFN_Vertex2f Vertex2f;
    FDKPFN_TexCoord2f TexCoord2f;
    FDKPFN_ReadPixels ReadPixels;
    FDKPFN_Flush Flush;
} gl;


#if defined(FDK_HAVE_WAYLAND) || defined(FDK_HAVE_XCB)
static bool load_gl_functions(void *(*getproc)(const char *))
{
    if (!getproc)
        return false;
    struct { const char *name; void **slot; } tab[] = {
        { "glEnable", (void **)&gl.Enable },
        { "glGetError", (void **)&gl.GetError },
        { "glGetString", (void **)&gl.GetString },
        { "glClear", (void **)&gl.Clear },
        { "glClearColor", (void **)&gl.ClearColor },
        { "glViewport", (void **)&gl.Viewport },
        { "glMatrixMode", (void **)&gl.MatrixMode },
        { "glLoadIdentity", (void **)&gl.LoadIdentity },
        { "glOrtho", (void **)&gl.Ortho },
        { "glGenTextures", (void **)&gl.GenTextures },
        { "glDeleteTextures", (void **)&gl.DeleteTextures },
        { "glBindTexture", (void **)&gl.BindTexture },
        { "glTexParameteri", (void **)&gl.TexParameteri },
        { "glTexImage2D", (void **)&gl.TexImage2D },
        { "glTexSubImage2D", (void **)&gl.TexSubImage2D },
        { "glPixelStorei", (void **)&gl.PixelStorei },
        { "glBegin", (void **)&gl.Begin },
        { "glEnd", (void **)&gl.End },
        { "glVertex2f", (void **)&gl.Vertex2f },
        { "glTexCoord2f", (void **)&gl.TexCoord2f },
        { "glReadPixels", (void **)&gl.ReadPixels },
        { "glFlush", (void **)&gl.Flush },
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (!(*tab[i].slot = getproc(tab[i].name)))
            return false;
    return true;
}
#endif /* FDK_HAVE_XCB || FDK_HAVE_WAYLAND */

/* per-window GL state */
typedef struct fdk_gl {
#ifdef FDK_HAVE_WAYLAND
    /* EGL + Wayland */
    void *egl_dpy;
    void *egl_surf;
    void *egl_ctx;
    void *wl_egl_window;
#endif
    unsigned tex;
    int tex_w, tex_h;
    bool stale; /* the canvas changed wholesale (resize, first present) */
    unsigned char *swz; /* RGBA scratch the canvas uploads swizzle into */
    /* what the context was made of, to make it again after a loss */
    int init_platform, init_pbuffer;
    void *init_display, *init_surface;
    unsigned long x11_window;
} fdk_gl;


/* ----------------------------------------------------------------- EGL --
 * EGL 1.4-class core entry points, dlsym'd from libEGL.so.1; the
 * Wayland platform display comes through eglGetPlatformDisplayEXT
 * (every real EGL implementation exports it). wl_egl_window_* comes
 * from libwayland-egl.so.1. */

#ifdef FDK_HAVE_WAYLAND
typedef void *EGLDisplay_;
typedef void *EGLSurface_;
typedef void *EGLContext_;
typedef unsigned int EGLBoolean_;
typedef int32_t EGLint_;

static struct {
    void *lib_egl;
    void *lib_wle;
    EGLDisplay_ (*eglGetDisplay)(void *);
    EGLBoolean_ (*eglInitialize)(EGLDisplay_, EGLint_ *, EGLint_ *);
    EGLBoolean_ (*eglTerminate)(EGLDisplay_);
    EGLBoolean_ (*eglChooseConfig)(EGLDisplay_, const EGLint_ *,
                                   void *, EGLint_, EGLint_ *);
    EGLSurface_ (*eglCreateWindowSurface)(EGLDisplay_, void *,
                                          void *, const EGLint_ *);
    EGLSurface_ (*eglCreatePbufferSurface)(EGLDisplay_, void *,
                                           const EGLint_ *);
    EGLBoolean_ (*eglDestroySurface)(EGLDisplay_, EGLSurface_);
    EGLContext_ (*eglCreateContext)(EGLDisplay_, void *, EGLContext_,
                                    const EGLint_ *);
    EGLBoolean_ (*eglDestroyContext)(EGLDisplay_, EGLContext_);
    EGLBoolean_ (*eglMakeCurrent)(EGLDisplay_, EGLSurface_,
                                  EGLSurface_, EGLContext_);
    EGLBoolean_ (*eglSwapBuffers)(EGLDisplay_, EGLSurface_);
    EGLBoolean_ (*eglSwapInterval)(EGLDisplay_, EGLint_);
    void *(*eglGetPlatformDisplayEXT)(unsigned int, void *,
                                      const EGLint_ *);
    /* libwayland-egl */
    void *(*wl_egl_window_create)(void *, int, int);
    void (*wl_egl_window_resize)(void *, int, int, int, int);
    void (*wl_egl_window_destroy)(void *);
} egl;

static bool egl_loaded;
static unsigned egl_users;

enum { EGL_X11 = 0x31D5, EGL_WAYLAND = 0x31D8, EGL_XCB = 0x31DC };
static unsigned active_platform;

static bool init_egl(fdk_window *win, void *display, void *surface, unsigned platform,
                     bool pbuffer)
{
    bool x11 = platform != EGL_WAYLAND;
    void *(*lookup)(const char *);
    if (!egl_loaded) {

        egl.lib_egl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!egl.lib_egl)
            return false;
        struct { const char *name; void **slot; } tab[] = {
            { "eglGetDisplay", (void **)&egl.eglGetDisplay },
            { "eglInitialize", (void **)&egl.eglInitialize },
            { "eglTerminate", (void **)&egl.eglTerminate },
            { "eglChooseConfig", (void **)&egl.eglChooseConfig },
            { "eglCreateWindowSurface",
              (void **)&egl.eglCreateWindowSurface },
            { "eglCreatePbufferSurface",
              (void **)&egl.eglCreatePbufferSurface },
            { "eglDestroySurface", (void **)&egl.eglDestroySurface },
            { "eglCreateContext", (void **)&egl.eglCreateContext },
            { "eglDestroyContext", (void **)&egl.eglDestroyContext },
            { "eglMakeCurrent", (void **)&egl.eglMakeCurrent },
            { "eglSwapBuffers", (void **)&egl.eglSwapBuffers },
            { "eglSwapInterval", (void **)&egl.eglSwapInterval },
            { "eglGetPlatformDisplayEXT",
              (void **)&egl.eglGetPlatformDisplayEXT },
        };
        for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
            *tab[i].slot = dlsym(egl.lib_egl, tab[i].name);
        if (!egl.eglInitialize || !egl.eglChooseConfig ||
            !egl.eglCreateWindowSurface || !egl.eglCreatePbufferSurface ||
            !egl.eglCreateContext ||
            !egl.eglMakeCurrent || !egl.eglSwapBuffers)
            return false;
        lookup=dlsym(egl.lib_egl,"eglGetProcAddress");
        if (!lookup || !load_gl_functions(lookup)) return false;
        if (!egl.eglGetPlatformDisplayEXT)
            egl.eglGetPlatformDisplayEXT=lookup("eglGetPlatformDisplayEXT");
        if (!egl.eglGetPlatformDisplayEXT || !egl.eglTerminate ||
            !egl.eglDestroyContext || !egl.eglDestroySurface || !egl.eglSwapInterval)
            return false;
        egl_loaded=true;
    }
    lookup=dlsym(egl.lib_egl,"eglGetProcAddress");
    if (!pbuffer && !x11 && !egl.wl_egl_window_create) {
        egl.lib_wle = dlopen("libwayland-egl.so.1",
                             RTLD_LAZY | RTLD_LOCAL);
        if (!egl.lib_wle)
            return false;
        egl.wl_egl_window_create =
            dlsym(egl.lib_wle, "wl_egl_window_create");
        egl.wl_egl_window_resize =
            dlsym(egl.lib_wle, "wl_egl_window_resize");
        egl.wl_egl_window_destroy =
            dlsym(egl.lib_wle, "wl_egl_window_destroy");
        if (!egl.wl_egl_window_create || !egl.wl_egl_window_destroy)
            return false;
    }
    /* The fixed-function canvas renderer requires desktop OpenGL. */
    EGLBoolean_ (*bind_api)(unsigned)=dlsym(egl.lib_egl,"eglBindAPI");
    if (!bind_api || !bind_api(0x30A2)) return false;
    EGLDisplay_ ed=egl.eglGetPlatformDisplayEXT(platform,display,NULL);
    if (!ed)
        return false;
    EGLint_ maj = 0, mi = 0;
    if (!egl.eglInitialize(ed, &maj, &mi))
        return false;
    EGLint_ cattrs[] = {
        0x3024 /* EGL_RED_SIZE */, 8, 0x3023 /* EGL_GREEN_SIZE */, 8,
        0x3022 /* EGL_BLUE_SIZE */, 8, 0x3021 /* EGL_ALPHA_SIZE */, x11 ? 0 : 8,
        0x3040 /* EGL_RENDERABLE_TYPE */, 8 /* EGL_OPENGL_BIT */,
        0x3033 /* EGL_SURFACE_TYPE */, pbuffer ? 0x0001 /* EGL_PBUFFER_BIT */
                                                : 0x0004 /* EGL_WINDOW_BIT */,
        0x3038 /* EGL_NONE */, 0
    };
    void *cfg = NULL;
    EGLint_ n = 0;
    if (!egl.eglChooseConfig(ed, cattrs, &cfg, 1, &n) || n < 1)
        goto failed;
    void *wlew=NULL;
    EGLSurface_ surf=NULL;
    if (pbuffer) {
        /* the 1x1 surface a GL area's context is bound to on a window
         * that presents on the CPU: never shown, never swapped */
        EGLint_ pattrs[] = { 0x3057 /* EGL_WIDTH */, 1, 0x3056 /* EGL_HEIGHT */, 1,
                             0x3038 /* EGL_NONE */ };
        surf = egl.eglCreatePbufferSurface(ed, cfg, pattrs);
    } else if (x11) {
        EGLSurface_ (*create)(EGLDisplay_,void *,void *,const EGLint_ *)=
            lookup("eglCreatePlatformWindowSurfaceEXT");
        if (create) surf=create(ed,cfg,surface,NULL);
    } else {
        wlew=egl.wl_egl_window_create(surface,win->canvas.w,win->canvas.h);
        if (wlew) surf=egl.eglCreateWindowSurface(ed,cfg,wlew,NULL);
    }
    if (!surf) {
        if (wlew) egl.wl_egl_window_destroy(wlew);
        goto failed;
    }
    /* a GL area's context shares GL objects with the window's
     * presentation context; its state stays its own */
    EGLContext_ share = pbuffer && win->gl_ctx ? ((fdk_gl *)win->gl_ctx)->egl_ctx : NULL;
    EGLContext_ ctx=egl.eglCreateContext(ed,cfg,share,NULL);
    if (!ctx) {
        egl.eglDestroySurface(ed, surf);
        if (wlew) egl.wl_egl_window_destroy(wlew);
        goto failed;
    }
    if (!egl.eglMakeCurrent(ed, surf, surf, ctx)) {
        egl.eglDestroyContext(ed, ctx);
        egl.eglDestroySurface(ed, surf);
        if (wlew) egl.wl_egl_window_destroy(wlew);
        goto failed;
    }
    /* Wayland: FDK paces the swaps with its own frame callback (the
     * backend asks for one before every commit and queues the damage
     * while the compositor owes a frame). A swap interval of 1 would
     * make the driver throttle inside eglSwapBuffers instead, waiting
     * there for a frame callback of its own — and a compositor that
     * withholds it (a hidden or unanswered window) blocked the event
     * loop in the swap. X11 keeps vsync: the X server always answers. */
    if (!pbuffer)
        egl.eglSwapInterval(ed, x11 ? 1 : 0);
    fdk_gl *g = calloc(1, sizeof(*g));
    if (!g) {
        egl.eglMakeCurrent(ed, NULL, NULL, NULL);
        egl.eglDestroyContext(ed, ctx);
        egl.eglDestroySurface(ed, surf);
        if (wlew) egl.wl_egl_window_destroy(wlew);
        goto failed;
    }
    active_platform=platform;
    egl_users++;
    g->egl_dpy = ed;
    g->egl_surf = surf;
    g->egl_ctx = ctx;
    g->wl_egl_window = wlew;
    g->init_platform = platform;
    g->init_pbuffer = pbuffer;
    g->init_display = display;
    g->init_surface = surface;
    if (x11 && surface)
        g->x11_window = *(const unsigned long *)surface;
    if (pbuffer) {
        /* a GL area's context: the window keeps presenting on the CPU */
        win->gl_area_ctx = g;
        return true;
    }
    if (gl.GetString) fprintf(stderr,"gpu: GL renderer %s\n",gl.GetString(GL_RENDERER));
    g->stale = true;
    win->gl_ctx = g;
    win->gpu = true;
    return true;
failed:
    if (!egl_users) egl.eglTerminate(ed);
    return false;
}

/* A context for GL areas (gl_area.c) on a window that presents on the
 * CPU: the platform's display, a 1x1 pbuffer. The window's own
 * presentation context is used instead whenever it has one. */
static bool gl_area_init(fdk_window *win, void *display, void *surface,
                         unsigned platform)
{
    return init_egl(win, display, surface, platform, true);
}

#ifdef FDK_HAVE_WAYLAND
bool fdk_gl_area_init_wayland(fdk_window *win, void *display)
{
    return gl_area_init(win, display, NULL, EGL_WAYLAND);
}
#endif
#ifdef FDK_HAVE_XCB
bool fdk_gl_area_init_xcb(fdk_window *win, void *connection, uint32_t *id)
{
    unsigned long window = *id;
    if (!egl_users || active_platform == EGL_X11) {
        if (gl_area_init(win, NULL, &window, EGL_X11))
            return true;
        if (egl_users)
            return false;
    }
    return gl_area_init(win, connection, id, EGL_XCB);
}
#endif
bool fdk_gl_init_wayland(fdk_window *win,void *display,void *surface)
{
    return init_egl(win,display,surface,EGL_WAYLAND,false);
}
#ifdef FDK_HAVE_XCB
bool fdk_gl_init_xcb(fdk_window *win,void *connection,uint32_t *id)
{
    /* EGL vendors can support X11 without supporting EGL_EXT_platform_xcb.
     * Let EGL open the default X display. Its native Window is an unsigned
     * long, unlike the 32-bit XCB id. Keep one platform across windows. */
    unsigned long window=*id;
    if (!egl_users || active_platform==EGL_X11) {
        if (init_egl(win,NULL,&window,EGL_X11,false)) return true;
        if (egl_users) return false;
    }
    return init_egl(win,connection,id,EGL_XCB,false);
}
#endif
#endif /* FDK_HAVE_WAYLAND */

/* --------------------------------------------------------------- present */

static bool ensure_texture(fdk_window *win, fdk_gl *g)
{
    fdk_canvas *cv = &win->canvas;
    /* Keep a little spare storage during live X11 resizes. Changing the
     * viewport alone must not allocate a texture and scratch image for
     * every one-pixel step. Release excess storage after a large shrink. */
    int width=cv->w, height=cv->h;
    if (!strcmp(win->backend_name,"x11")) {
        width=(width+127)&~127;
        height=(height+127)&~127;
    }
    if (g->tex && g->tex_w>=width && g->tex_h>=height &&
        g->tex_w-width<256 && g->tex_h-height<256) {
        gl.BindTexture(GL_TEXTURE_2D,g->tex);
        return true;
    }
    if (!gl.GenTextures || !gl.TexImage2D)
        return false;
    unsigned char *scratch=fdk__mem_alloc((size_t)width*height,4u);
    if (!scratch) return false;
    if (!g->tex) gl.GenTextures(1,&g->tex);
    gl.BindTexture(GL_TEXTURE_2D,g->tex);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_MIN_FILTER,
                     GL_NEAREST);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_MAG_FILTER,
                     0x2600);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_WRAP_S,
                     GL_CLAMP_TO_EDGE);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_WRAP_T, 0x812F);
    gl.TexImage2D(GL_TEXTURE_2D,0,GL_RGBA,width,height,0,
                  GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    free(g->swz);
    g->swz=scratch;
    g->tex_w=width;
    g->tex_h=height;
    g->stale = true;
    return true;
}

static void upload_rect(fdk_canvas *cv, const fdk_rect *r, fdk_gl *g)
{
    /* swizzle the rectangle's rows into the RGBA scratch: canvas pixel
     * bytes are B,G,R,A (A<<24|R<<16|G<<8|B), the texture wants R,G,B,A */
    const fdk_color *p = fdk_canvas_pixels(cv);
    unsigned char *sw = g->swz;
    if (!sw)
        return;
    for (int y = r->y; y < r->y + r->h; y++) {
        const fdk_color *row = p + (size_t)y * cv->w;
        unsigned char *out = sw + ((size_t)y * cv->w + r->x) * 4u;
        for (int x = r->x; x < r->x + r->w; x++) {
            fdk_color c = row[x];
            out[0] = (unsigned char)(c >> 16 & 0xFF);
            out[1] = (unsigned char)(c >> 8 & 0xFF);
            out[2] = (unsigned char)(c & 0xFF);
            out[3] = (unsigned char)(c >> 24);
            out += 4;
        }
    }
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, cv->w);
    gl.TexSubImage2D(0x0DE1, 0, r->x, r->y, r->w, r->h, GL_RGBA, GL_UNSIGNED_BYTE,
                     sw + ((size_t)r->y * cv->w + r->x) * 4u);
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

static void draw_texture(const fdk_canvas *cv,const fdk_gl *g)
{
    gl.Viewport(0, 0, cv->w, cv->h);
    gl.MatrixMode(FDK_GL_MATRIXMODE_PROJECTION);
    gl.LoadIdentity();
    gl.Ortho(0.0, cv->w, cv->h, 0.0, -1.0, 1.0);
    gl.MatrixMode(FDK_GL_MATRIXMODE_MODELVIEW);
    gl.LoadIdentity();
    gl.Enable(0x0DE1);
    GLfloat u=(GLfloat)cv->w/g->tex_w;
    GLfloat v=(GLfloat)cv->h/g->tex_h;
    gl.Begin(GL_QUADS);
    gl.TexCoord2f(0.0f, 0.0f);
    gl.Vertex2f(0.0f, 0.0f);
    gl.TexCoord2f(u, 0.0f);
    gl.Vertex2f((GLfloat)cv->w, 0.0f);
    gl.TexCoord2f(u, v);
    gl.Vertex2f((GLfloat)cv->w, (GLfloat)cv->h);
    gl.TexCoord2f(0.0f, v);
    gl.Vertex2f(0.0f, (GLfloat)cv->h);
    gl.End();
}

#ifdef FDK_HAVE_WAYLAND
static bool swap_surface(fdk_gl *g)
{
    /* On NVIDIA X11 the last draw can remain one frame behind until
     * another swap. Submit before swapping, including on idle windows.
     * glFlush does not wait for GPU completion. */
    if (!g->wl_egl_window) gl.Flush();
    return egl.eglSwapBuffers(g->egl_dpy,g->egl_surf);
}
#endif

bool fdk_gl_present(fdk_window *win, const fdk_rect *rects, int n)
{
    fdk_gl *g = win->gl_ctx;
    if (!g || !gl.Begin || !fdk_window_gl_make_current(win))
        return false;
    fdk_canvas *cv = &win->canvas;
    if (!ensure_texture(win, g))
        return false;
    if (g->stale) {
        upload_rect(cv, &(fdk_rect){ 0, 0, cv->w, cv->h }, g);
        g->stale = false;
        if (getenv("FDK_GPU_DEBUG"))
            fprintf(stderr, "gpu: full upload err=0x%x\n",
                    gl.GetError());
    } else {
        for (int i = 0; i < n; i++)
            upload_rect(cv, &rects[i], g);
    }
    draw_texture(cv,g);
    bool swapped = true;
#ifdef FDK_HAVE_WAYLAND
    swapped = g->egl_dpy ? swap_surface(g) : true;
#endif
    GLenum err = gl.GetError();
    if (err != GL_NO_ERROR) {
        static int warned;
        if (!warned++) {
            fprintf(stderr, "gpu: GL error 0x%x on present\n", err);
            if (getenv("FDK_GPU_DEBUG")) {
                fprintf(stderr, "gpu: tex=%u %dx%d stale=%d n=%d\n",
                        g->tex, g->tex_w, g->tex_h, g->stale, n);
            }
        }
    }
    if (getenv("FDK_GPU_DEBUG")) {
        fprintf(stderr, "gpu: after draw err=0x%x swapped=%d\n", gl.GetError(), (int)swapped);
    }
    win->last_present_pixels = (unsigned long)cv->w * (unsigned long)cv->h;
    return swapped;
}

void fdk_gl_resized(fdk_window *win)
{
    fdk_gl *g = win->gl_ctx;
    if (!g)
        return;
    g->stale = true;
#ifdef FDK_HAVE_WAYLAND
    if (g->wl_egl_window && egl.wl_egl_window_resize)
        egl.wl_egl_window_resize(g->wl_egl_window, win->canvas.w,
                                 win->canvas.h, 0, 0);
#endif
}

void fdk_gl_teardown(fdk_window *win)
{
    /* the area context first: the display is terminated by whichever
     * context is the last user */
    fdk__gl_area_teardown(win);
    fdk_gl *g = win->gl_ctx;
    if (!g)
        return;
    if (g->tex && gl.DeleteTextures && fdk_window_gl_make_current(win))
        gl.DeleteTextures(1, &g->tex);
    free(g->swz);
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy) {
        egl.eglMakeCurrent(g->egl_dpy, NULL, NULL, NULL);
        if (g->egl_ctx)
            egl.eglDestroyContext(g->egl_dpy, g->egl_ctx);
        if (g->egl_surf)
            egl.eglDestroySurface(g->egl_dpy, g->egl_surf);
        if (g->wl_egl_window && egl.wl_egl_window_destroy)
            egl.wl_egl_window_destroy(g->wl_egl_window);
        if (!--egl_users) egl.eglTerminate(g->egl_dpy);
    }
#endif
    free(g);
    win->gl_ctx = NULL;
    win->gpu = false;
}

void fdk__gl_area_teardown(fdk_window *win)
{
    fdk_gl *g = win->gl_area_ctx;
    if (!g)
        return;
    win->gl_area_ctx = NULL;
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy) {
        egl.eglMakeCurrent(g->egl_dpy, NULL, NULL, NULL);
        if (g->egl_ctx)
            egl.eglDestroyContext(g->egl_dpy, g->egl_ctx);
        if (g->egl_surf)
            egl.eglDestroySurface(g->egl_dpy, g->egl_surf);
        if (!--egl_users) egl.eglTerminate(g->egl_dpy);
    }
#endif
    free(g);
}

/* ------------------------------------------------------ loss and recovery */

/* FDK_GL_SIMULATE_LOSS=n (tests): the n-th attempt to make a context
 * current fails as a lost context would. */
static long loss_counter, loss_at = -2;

void fdk__gl_simulate_loss_at(long at)
{
    loss_at = at;
    loss_counter = 0;
}

#ifdef FDK_HAVE_WAYLAND
static bool simulate_loss(void)
{
    if (loss_at == -2) {
        const char *v = getenv("FDK_GL_SIMULATE_LOSS");
        loss_at = v ? atol(v) : -1;
    }
    return loss_at > 0 && ++loss_counter == loss_at;
}
#else
#define simulate_loss() 0
#endif /* FDK_HAVE_WAYLAND */

static void post(fdk_window *win, int type)
{
    fdk_event ev = { .type = (fdk_event_type)type, .window = win };
    ev.as.gl.areas = win->gl_had_area;
    fdk__push_event(&ev);
}

/* The window's contexts are gone: their names are dropped, the scene's
 * GPU resources and the GL areas' framebuffers with them, and the
 * window draws through the CPU until a context can be made again. */
#ifdef FDK_HAVE_WAYLAND
static void gl_lose(fdk_window *win)
{
    if (!win->gl_lost) {
        win->gl_had_present = win->gl_ctx != NULL;
        win->gl_had_area = win->gl_area_ctx != NULL;
        win->gl_lost = true;
        post(win, FDK_EVENT_GL_CONTEXT_LOST);
    }
    fdk_gl *ctxs[2] = { (fdk_gl *)win->gl_ctx, (fdk_gl *)win->gl_area_ctx };
    win->gl_ctx = NULL;
    win->gl_area_ctx = NULL;
    win->gpu = false;
    for (int i = 0; i < 2; i++) {
        fdk_gl *g = ctxs[i];
        if (!g)
            continue;
#ifdef FDK_HAVE_WAYLAND
        /* a display that is not lost frees these; one that is ignores */
        if (g->egl_dpy) {
            egl.eglMakeCurrent(g->egl_dpy, NULL, NULL, NULL);
            if (g->egl_ctx)
                egl.eglDestroyContext(g->egl_dpy, g->egl_ctx);
            if (g->egl_surf)
                egl.eglDestroySurface(g->egl_dpy, g->egl_surf);
            if (g->wl_egl_window && egl.wl_egl_window_destroy)
                egl.wl_egl_window_destroy(g->wl_egl_window);
            if (!--egl_users)
                egl.eglTerminate(g->egl_dpy);
        }
#endif
        free(g->swz);
        free(g);
    }
    fdk__scene_gl_reset(win);
}
#else
#define gl_lose(win) ((void)0)
#endif /* FDK_HAVE_WAYLAND */

/* A context is current again after a loss: the window's GL objects are
 * made anew from here (the scene's on its next frame, an application's
 * on the event). */
static void gl_regained(fdk_window *win)
{
    win->gl_lost = false;
    win->gl_generation++;
    post(win, FDK_EVENT_GL_CONTEXT_REGAINED);
}

/* The presentation context again after a loss; false while the display
 * offers none. The area context is made again on demand, as at first. */
static bool gl_recover(fdk_window *win)
{
    /* a window without a presentation context keeps presenting on the
     * CPU; its area context is made again when an area draws, and that
     * is the recovery */
    if (!win->gl_had_present)
        return false;
    if (!fdk__backend || !fdk__backend->gl_reinit || !fdk__backend->gl_reinit(win))
        return false;
    return win->gl_ctx != NULL;
}

/* Before a frame: a lost context is made again here, so the frame takes
 * the GL path as soon as there is one (true: the window presents by GL). */
bool fdk__gl_recover(fdk_window *win)
{
    if (!win->gl_lost)
        return win->gpu;
    if (!gl_recover(win))
        return false;
    gl_regained(win);
    return win->gpu;
}

static bool make_current(fdk_window *win, fdk_gl *g)
{
    (void)win;
    if (!g)
        return false;
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy) {
        if (simulate_loss()) {
            gl_lose(win);
            return false;
        }
        if (!egl.eglMakeCurrent(g->egl_dpy, g->egl_surf, g->egl_surf, g->egl_ctx)) {
            gl_lose(win);
            return false;
        }
        return true;
    }
#endif
    return false;
}

bool fdk_window_gl_make_current(fdk_window *win)
{
    if (!win)
        return false;
    if (win->gl_lost && !gl_recover(win))
        return false;
    if (!make_current(win, win->gl_ctx))
        return false;
    if (win->gl_lost)
        gl_regained(win);
    return true;
}

fdk_gl_proc fdk_window_gl_proc(fdk_window *win, const char *name)
{
    if (!win || !win->gl_ctx)
        return NULL;
    return fdk__gl_lookup(name);
}

fdk_gl_proc fdk__gl_lookup(const char *name)
{
#ifdef FDK_HAVE_WAYLAND
    if (!name || !*name || !egl.lib_egl)
        return NULL;
    fdk_gl_proc (*lookup)(const char *) = dlsym(egl.lib_egl, "eglGetProcAddress");
    if (lookup) return lookup(name);
#else
    (void)name;
#endif
    return NULL;
}

bool fdk__gl_area_make_current(fdk_window *win)
{
    if (!win)
        return false;
    if (win->gl_lost && win->gl_had_present && !gl_recover(win))
        return false;
    if (!make_current(win, win->gl_area_ctx))
        return false;
    if (win->gl_lost)
        gl_regained(win);
    return true;
}

/* ------------------------------------------------------------ the fence */

bool fdk__gl_sync(int timeout_ms)
{
    typedef void *GLsync_;
    GLsync_ (*fence)(unsigned, unsigned) = (void *)fdk__gl_lookup("glFenceSync");
    unsigned (*wait)(GLsync_, unsigned, unsigned long long) = (void *)fdk__gl_lookup("glClientWaitSync");
    void (*del)(GLsync_) = (void *)fdk__gl_lookup("glDeleteSync");
    void (*flush)(void) = (void *)fdk__gl_lookup("glFlush");
    if (!fence || !wait || !del || !flush)
        return false;
    GLsync_ sync = fence(0x9118u /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0);
    if (sync) {
        flush();
        unsigned long long ns = timeout_ms < 0 ? ~0ull : (unsigned long long)timeout_ms * 1000000ull;
        unsigned r = wait(sync, 0, ns);
        del(sync);
        return r == 0x911Cu /* GL_CONDITION_SATISFIED */ || r == 0x911Au /* GL_ALREADY_SIGNALED */;
    }
    /* a driver without sync objects (llvmpipe here refuses glFenceSync):
     * its error is cleared and the commands are finished, whatever the
     * timeout */
    unsigned (*get_error)(void) = (void *)fdk__gl_lookup("glGetError");
    if (get_error)
        get_error();
    flush();
    return true;
}

bool fdk_window_gl_sync(fdk_window *win, int timeout_ms)
{
    if (!fdk_window_gl_make_current(win))
        return false;
    return fdk__gl_sync(timeout_ms);
}

void fdk__gl_area_release(fdk_window *win)
{
#ifdef FDK_HAVE_WAYLAND
    fdk_gl *g = win ? win->gl_area_ctx : NULL;
    if (g && g->egl_dpy)
        egl.eglMakeCurrent(g->egl_dpy, NULL, NULL, NULL);
#else
    (void)win;
#endif
}

bool fdk_window_gl_swap(fdk_window *win)
{
    /* swapping is for the presentation surface; a GL area's context
     * has none */
    if (!win || !win->gl_ctx) return false;
    if (!fdk_window_gl_make_current(win)) return false;
    fdk_gl *g = win->gl_ctx;
    (void)g;
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy) {
        bool ok=swap_surface(g);
#ifdef FDK_HAVE_XCB
        if (ok && !strcmp(win->backend_name,"x11")) fdk__xcb_frame_swapped(win);
#endif
        return ok;
    }
#endif
    return false;
}
