/* gl_backend.h — Phase 6: the OpenGL present path. The 2D canvas stays
 * exactly where it was (the app keeps the same API and the same pixel
 * semantics); the GL path uploads the canvas (damage-aware) into a
 * texture, composites it and swaps. Everything GL loads at runtime via
 * dlopen / glXGetProcAddress / eglGetProcAddress — libfdk keeps zero
 * new link-time dependencies, and if no usable context can be created
 * the window falls back to the CPU present path automatically.
 *
 * GLX on X11: a framebuffer config with a double-buffered RGBA8 visual
 * is chosen before the window exists (the X window must be created on
 * that visual), a compatibility context is requested (GL 2.1 class:
 * fixed pipeline, GL_BGRA uploads straight from the canvas uint32s).
 * EGL on Wayland: eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND), an
 * wl_egl_window over the xdg surface, eglSwapBuffers commits. */

#ifndef FDK_GL_BACKEND_H
#define FDK_GL_BACKEND_H

#include <stdbool.h>
#include "fdk_internal.h"

/* X11: choose an RGBA8 double-buffered visual before the window is
 * created (the X window must be created on that visual, with a matching
 * colormap); the state is consumed by fdk_gl_init_x11 after mapping.
 * Returns false when GL cannot come up — the caller keeps the default
 * visual and the CPU present path. */
#ifdef FDK_HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
bool fdk_gl_choose_visual_x11(Display *dpy, Visual **vis_out,
                              int *depth_out, Colormap *cmap_out,
                              void **state_out);
bool fdk_gl_init_x11(fdk_window *win, Display *dpy, Window xid,
                     void *state);
#endif

#ifdef FDK_HAVE_XCB
bool fdk_gl_init_xcb(fdk_window *,void *,uint32_t *);
#endif
#ifdef FDK_HAVE_WAYLAND
bool fdk_gl_init_wayland(fdk_window *win, void *wl_display,
                         void *wl_surface);
#endif

/* damage-aware present: upload the canvas rectangles into the texture,
 * composite, swap. n == 0 means "texture is stale, upload everything". */
void fdk_gl_present(fdk_window *win, const fdk_rect *rects, int n);

/* the canvas grew: recreate the texture, mark it stale */
void fdk_gl_resized(fdk_window *win);

void fdk_gl_teardown(fdk_window *win);

#endif /* FDK_GL_BACKEND_H */
