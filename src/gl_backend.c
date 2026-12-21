/* gl_backend.c — Phase 6: the OpenGL present path. See gl_backend.h
 * for the design. Everything GL/GLX/EGL loads at runtime; libfdk
 * links nothing new. */

#include "fdk_internal.h"
#include "gl_backend.h"

/* the GLX/EGL loaders are the only dlopen users; a build with neither
 * backend (MinGW) still compiles the CPU present helpers */
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_WAYLAND)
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
typedef void (APIENTRYP FDKPFN_Finish)(void);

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
    FDKPFN_Finish Finish;
} gl;


/* the loaders below are GLX (X11) and EGL (Wayland); a build with
 * neither backend (Makefile.mingw on Windows, before WGL exists)
 * would warn this unused under -Werror */
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_WAYLAND)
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
        { "glFinish", (void **)&gl.Finish },
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (!(*tab[i].slot = getproc(tab[i].name)))
            return false;
    return true;
}
#endif /* FDK_HAVE_X11 || FDK_HAVE_WAYLAND */

/* per-window GL state */
typedef struct fdk_gl {
#ifdef FDK_HAVE_X11
    /* GLX */
    Display *x_dpy;
    Window x_win;
    void *x_ctx;
#endif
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
} fdk_gl;

/* ----------------------------------------------------------------- GLX --
 * The handful of GLX 1.3 / swap-control entry points, declared locally
 * (the system glx.h is not required) and resolved via
 * glXGetProcAddress. Types: GLX objects are XIDs except the context. */

#ifdef FDK_HAVE_X11
typedef XID fdk_glx_fbconfig;
typedef XID fdk_glx_drawable;
typedef struct __GLXcontextRec *fdk_glx_ctx;
typedef void (*fdk_glx_proc)(void);

static struct {
    fdk_glx_proc (*glXGetProcAddress)(const GLubyte *);
    fdk_glx_fbconfig *(*glXChooseFBConfig)(Display *, int, const int *,
                                           int *);
    int (*glXGetFBConfigAttrib)(Display *, fdk_glx_fbconfig, int, int *);
    XVisualInfo *(*glXGetVisualFromFBConfig)(Display *,
                                             fdk_glx_fbconfig);
    fdk_glx_ctx (*glXCreateNewContext)(Display *, fdk_glx_fbconfig,
                                       int, fdk_glx_ctx, Bool);
    Bool (*glXMakeCurrent)(Display *, fdk_glx_drawable, fdk_glx_ctx);
    void (*glXSwapBuffers)(Display *, fdk_glx_drawable);
    void (*glXDestroyContext)(Display *, fdk_glx_ctx);
    fdk_glx_drawable (*glXCreateWindow)(Display *, fdk_glx_fbconfig,
                                        Window, const int *);
    void (*glXDestroyWindow)(Display *, fdk_glx_drawable);
    void (*glXSwapIntervalEXT)(Display *, fdk_glx_drawable, int);
} glx;

static bool glx_loaded;

static bool glx_load(void)
{
    if (glx_loaded)
        return glx.glXGetProcAddress != NULL;
    glx_loaded = true;
    gl.lib = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!gl.lib)
        return false;
    glx.glXGetProcAddress =
        (fdk_glx_proc(*)(const GLubyte *))dlsym(gl.lib,
                                                "glXGetProcAddressARB");
    if (!glx.glXGetProcAddress)
        glx.glXGetProcAddress =
            (fdk_glx_proc(*)(const GLubyte *))dlsym(
                gl.lib, "glXGetProcAddress");
    if (!glx.glXGetProcAddress)
        return false;
    struct { const char *name; void **slot; } tab[] = {
        { "glXChooseFBConfig", (void **)&glx.glXChooseFBConfig },
        { "glXGetFBConfigAttrib", (void **)&glx.glXGetFBConfigAttrib },
        { "glXGetVisualFromFBConfig",
          (void **)&glx.glXGetVisualFromFBConfig },
        { "glXCreateNewContext", (void **)&glx.glXCreateNewContext },
        { "glXMakeCurrent", (void **)&glx.glXMakeCurrent },
        { "glXSwapBuffers", (void **)&glx.glXSwapBuffers },
        { "glXDestroyContext", (void **)&glx.glXDestroyContext },
        { "glXCreateWindow", (void **)&glx.glXCreateWindow },
        { "glXDestroyWindow", (void **)&glx.glXDestroyWindow },
        { "glXSwapIntervalEXT", (void **)&glx.glXSwapIntervalEXT },
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        *tab[i].slot = glx.glXGetProcAddress(
            (const GLubyte *)tab[i].name);
    /* the swap-control extension is optional */
    if (!glx.glXChooseFBConfig || !glx.glXGetVisualFromFBConfig ||
        !glx.glXCreateNewContext || !glx.glXMakeCurrent ||
        !glx.glXSwapBuffers || !glx.glXDestroyContext)
        return false;
    return load_gl_functions(
        (void *(*)(const char *))glx.glXGetProcAddress);
}

/* the FBConfig is kept between the visual choice and the context
 * creation; GLXFBConfig is an XID, so it travels as an unsigned long */
static fdk_glx_fbconfig glx_saved_fbconfig;

bool fdk_gl_choose_visual_x11(Display *dpy, Visual **vis_out,
                              int *depth_out, Colormap *cmap_out,
                              void **state_out)
{
    *state_out = NULL;
    if (!glx_load())
        return false;
    int attrs[] = {
        0x0004 /* GLX_RGBA */,           True,
        0x0005 /* GLX_DOUBLEBUFFER */,   True,
        0x0008 /* GLX_RED_SIZE */,       8,
        0x0009 /* GLX_GREEN_SIZE */,     8,
        0x000A /* GLX_BLUE_SIZE */,      8,
        0x000B /* GLX_ALPHA_SIZE */,     8,
        0x000C /* GLX_DEPTH_SIZE */,     24,
        0
    };
    int n = 0;
    fdk_glx_fbconfig *cfgs =
        glx.glXChooseFBConfig(dpy, DefaultScreen(dpy), attrs, &n);
    if (!cfgs || n < 1) {
        if (cfgs)
            XFree(cfgs);
        return false;
    }
    fdk_glx_fbconfig cfg = cfgs[0];
    XVisualInfo *vi = glx.glXGetVisualFromFBConfig(dpy, cfg);
    XFree(cfgs);
    if (!vi)
        return false;
    *vis_out = vi->visual;
    *depth_out = vi->depth;
    *cmap_out = XCreateColormap(dpy, DefaultRootWindow(dpy),
                                vi->visual, AllocNone);
    *state_out = (void *)(uintptr_t)cfg;
    XFree(vi);
    glx_saved_fbconfig = cfg;
    return true;
}

bool fdk_gl_init_x11(fdk_window *win, Display *dpy, Window xid,
                     void *state)
{
    if (!glx_loaded && !glx_load())
        return false;
    fdk_glx_fbconfig cfg =
        state ? (fdk_glx_fbconfig)(uintptr_t)state : glx_saved_fbconfig;
    fdk_glx_ctx ctx =
        glx.glXCreateNewContext(dpy, cfg, 0x8014 /* GLX_RGBA_TYPE */,
                                NULL, True);
    if (!ctx)
        return false;
    if (!glx.glXMakeCurrent(dpy, xid, ctx)) {
        glx.glXDestroyContext(dpy, ctx);
        return false;
    }
    /* vsync through the present path: the compositor and the swap
     * cadence own the frame pacing */
    if (glx.glXSwapIntervalEXT)
        glx.glXSwapIntervalEXT(dpy, xid, 1);
    fdk_gl *g = calloc(1, sizeof(*g));
    if (!g) {
        glx.glXDestroyContext(dpy, ctx);
        return false;
    }
    g->x_dpy = dpy;
    g->x_win = xid;
    g->x_ctx = ctx;
    g->stale = true;
    win->gl_ctx = g;
    win->gpu = true;
    if (gl.GetString)
        fprintf(stderr, "gpu: GL renderer %s\n",
                gl.GetString(GL_RENDERER));
    return true;
}
#endif /* FDK_HAVE_X11 */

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

static bool init_egl(fdk_window *win, void *display, void *surface, bool xcb)
{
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
            !egl.eglCreateWindowSurface || !egl.eglCreateContext ||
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
    if (!xcb && !egl.wl_egl_window_create) {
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
    EGLDisplay_ ed=egl.eglGetPlatformDisplayEXT(xcb ? 0x31DC : 0x31D8,display,NULL);
    if (!ed)
        return false;
    EGLint_ maj = 0, mi = 0;
    if (!egl.eglInitialize(ed, &maj, &mi))
        return false;
    EGLint_ cattrs[] = {
        0x3024 /* EGL_RED_SIZE */, 8, 0x3023 /* EGL_GREEN_SIZE */, 8,
        0x3022 /* EGL_BLUE_SIZE */, 8, 0x3021 /* EGL_ALPHA_SIZE */, xcb ? 0 : 8,
        0x3040 /* EGL_RENDERABLE_TYPE */, 8 /* EGL_OPENGL_BIT */,
        0x3033 /* EGL_SURFACE_TYPE */, 0x0004 /* EGL_WINDOW_BIT */,
        0x3038 /* EGL_NONE */, 0
    };
    void *cfg = NULL;
    EGLint_ n = 0;
    if (!egl.eglChooseConfig(ed, cattrs, &cfg, 1, &n) || n < 1)
        return false;
    void *wlew=NULL;
    EGLSurface_ surf=NULL;
    if (xcb) {
        EGLSurface_ (*create)(EGLDisplay_,void *,void *,const EGLint_ *)=
            lookup("eglCreatePlatformWindowSurfaceEXT");
        if (create) surf=create(ed,cfg,surface,NULL);
    } else {
        wlew=egl.wl_egl_window_create(surface,win->canvas.w,win->canvas.h);
        if (wlew) surf=egl.eglCreateWindowSurface(ed,cfg,wlew,NULL);
    }
    if (!surf) {
        if (wlew) egl.wl_egl_window_destroy(wlew);
        return false;
    }
    EGLContext_ ctx=egl.eglCreateContext(ed,cfg,NULL,NULL);
    if (!ctx) {
        egl.eglDestroySurface(ed, surf);
        if (wlew) egl.wl_egl_window_destroy(wlew);
        return false;
    }
    if (!egl.eglMakeCurrent(ed, surf, surf, ctx)) {
        egl.eglDestroyContext(ed, ctx);
        egl.eglDestroySurface(ed, surf);
        if (wlew) egl.wl_egl_window_destroy(wlew);
        return false;
    }
    egl.eglSwapInterval(ed, 1);
    fdk_gl *g = calloc(1, sizeof(*g));
    if (!g) {
        egl.eglMakeCurrent(ed, NULL, NULL, NULL);
        egl.eglDestroyContext(ed, ctx);
        egl.eglDestroySurface(ed, surf);
        if (wlew) egl.wl_egl_window_destroy(wlew);
        return false;
    }
    egl_users++;
    g->egl_dpy = ed;
    g->egl_surf = surf;
    g->egl_ctx = ctx;
    g->wl_egl_window = wlew;
    if (gl.GetString) fprintf(stderr,"gpu: GL renderer %s\n",gl.GetString(GL_RENDERER));
    g->stale = true;
    win->gl_ctx = g;
    win->gpu = true;
    return true;
}
bool fdk_gl_init_wayland(fdk_window *win,void *display,void *surface)
{
    return init_egl(win,display,surface,false);
}
#ifdef FDK_HAVE_XCB
bool fdk_gl_init_xcb(fdk_window *win,void *connection,uint32_t *id)
{
    return init_egl(win,connection,id,true);
}
#endif
#endif /* FDK_HAVE_WAYLAND */

/* --------------------------------------------------------------- present */

static bool ensure_texture(fdk_window *win, fdk_gl *g)
{
    fdk_canvas *cv = &win->canvas;
    if (g->tex && g->tex_w == cv->w && g->tex_h == cv->h)
        return true;
    if (g->tex && gl.DeleteTextures && fdk_window_gl_make_current(win))
        gl.DeleteTextures(1, &g->tex);
    if (!gl.GenTextures || !gl.TexImage2D)
        return false;
    gl.GenTextures(1, &g->tex);
    gl.BindTexture(GL_TEXTURE_2D, g->tex);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_MIN_FILTER,
                     GL_NEAREST);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_MAG_FILTER,
                     0x2600);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_WRAP_S,
                     GL_CLAMP_TO_EDGE);
    gl.TexParameteri(0x0DE1, GL_TEXTURE_WRAP_T, 0x812F);
    /* the canvas uint32s are A<<24|R<<16|G<<8|B — little-endian memory
     * order B,G,R,A — which GL_BGRA + UNSIGNED_INT_8_8_8_8_REV reads
     * directly, no swizzle pass */
    /* GL_BGRA uploads (the no-swizzle path) read canvas uint32s
     * directly but every Mesa 25 build we tested answers
     * GL_INVALID_OPERATION for them — RGBA + UNSIGNED_BYTE is the
     * combination that works everywhere, so the upload swizzles
     * A<<24|R<<16|G<<8|B into the RGBA scratch below */
    gl.TexImage2D(0x0DE1, 0, GL_RGBA, cv->w, cv->h, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    free(g->swz);
    g->swz = fdk__mem_alloc((size_t)cv->w * (size_t)cv->h, 4u);
    g->tex_w = cv->w;
    g->tex_h = cv->h;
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

void fdk_gl_present(fdk_window *win, const fdk_rect *rects, int n)
{
    fdk_gl *g = win->gl_ctx;
    if (!g || !gl.Begin || !fdk_window_gl_make_current(win))
        return;
    fdk_canvas *cv = &win->canvas;
    if (!ensure_texture(win, g))
        return;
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
    gl.Viewport(0, 0, cv->w, cv->h);
    gl.MatrixMode(FDK_GL_MATRIXMODE_PROJECTION);
    gl.LoadIdentity();
    gl.Ortho(0.0, cv->w, cv->h, 0.0, -1.0, 1.0);
    gl.MatrixMode(FDK_GL_MATRIXMODE_MODELVIEW);
    gl.LoadIdentity();
    gl.Enable(0x0DE1);
    gl.Begin(GL_QUADS);
    gl.TexCoord2f(0.0f, 0.0f);
    gl.Vertex2f(0.0f, 0.0f);
    gl.TexCoord2f(1.0f, 0.0f);
    gl.Vertex2f((GLfloat)cv->w, 0.0f);
    gl.TexCoord2f(1.0f, 1.0f);
    gl.Vertex2f((GLfloat)cv->w, (GLfloat)cv->h);
    gl.TexCoord2f(0.0f, 1.0f);
    gl.Vertex2f(0.0f, (GLfloat)cv->h);
    gl.End();
#ifdef FDK_HAVE_X11
    if (g->x_dpy)
        glx.glXSwapBuffers(g->x_dpy, g->x_win);
#endif
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy)
        egl.eglSwapBuffers(g->egl_dpy, g->egl_surf);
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
        fprintf(stderr, "gpu: after draw err=0x%x\n", gl.GetError());
    }
    win->last_present_pixels = (unsigned long)cv->w * (unsigned long)cv->h;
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
    fdk_gl *g = win->gl_ctx;
    if (!g)
        return;
    if (g->tex && gl.DeleteTextures && fdk_window_gl_make_current(win))
        gl.DeleteTextures(1, &g->tex);
    free(g->swz);
#ifdef FDK_HAVE_X11
    if (g->x_dpy && g->x_ctx) {
        glx.glXMakeCurrent(g->x_dpy, 0, NULL);
        glx.glXDestroyContext(g->x_dpy, g->x_ctx);
    }
#endif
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

bool fdk_window_gl_make_current(fdk_window *win)
{
    fdk_gl *g = win ? win->gl_ctx : NULL;
    if (!g) return false;
#ifdef FDK_HAVE_X11
    if (g->x_dpy) return glx.glXMakeCurrent(g->x_dpy, g->x_win, g->x_ctx);
#endif
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy)
        return egl.eglMakeCurrent(g->egl_dpy, g->egl_surf, g->egl_surf, g->egl_ctx);
#endif
    return false;
}

fdk_gl_proc fdk_window_gl_proc(fdk_window *win, const char *name)
{
    fdk_gl *g = win ? win->gl_ctx : NULL;
    if (!g || !name || !*name) return NULL;
#ifdef FDK_HAVE_X11
    if (g->x_dpy) return (fdk_gl_proc)glx.glXGetProcAddress((const GLubyte *)name);
#endif
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy) {
        fdk_gl_proc (*lookup)(const char *) = dlsym(egl.lib_egl, "eglGetProcAddress");
        if (lookup) return lookup(name);
    }
#endif
    return NULL;
}

bool fdk_window_gl_swap(fdk_window *win)
{
    if (!fdk_window_gl_make_current(win)) return false;
    fdk_gl *g = win->gl_ctx;
    (void)g;
#ifdef FDK_HAVE_X11
    if (g->x_dpy) {
        glx.glXSwapBuffers(g->x_dpy, g->x_win);
        return true;
    }
#endif
#ifdef FDK_HAVE_WAYLAND
    if (g->egl_dpy) return egl.eglSwapBuffers(g->egl_dpy, g->egl_surf);
#endif
    return false;
}
