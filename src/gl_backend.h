/* gl_backend.h — Phase 6: the OpenGL present path. The 2D canvas stays
 * exactly where it was (the app keeps the same API and the same pixel
 * semantics); the GL path uploads the canvas (damage-aware) into a
 * texture, composites it and swaps. Everything GL loads at runtime via
 * dlopen / eglGetProcAddress — libfdk keeps zero
 * new link-time dependencies, and if no usable context can be created
 * the window falls back to the CPU present path automatically.
 *
 * EGL on X11 uses the XCB platform extension.
 * EGL on Wayland: eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND), an
 * wl_egl_window over the xdg surface, eglSwapBuffers commits. */

#ifndef FDK_GL_BACKEND_H
#define FDK_GL_BACKEND_H

#include <stdbool.h>
#include "fdk_internal.h"

#ifdef FDK_HAVE_XCB
bool fdk_gl_init_xcb(fdk_window *,void *,uint32_t *);
/* a GL area's context (gl_area.c) on a CPU-presented window: a 1x1
 * pbuffer on the platform's display, no presentation */
bool fdk_gl_area_init_xcb(fdk_window *,void *,uint32_t *);
#endif
#ifdef FDK_HAVE_WAYLAND
bool fdk_gl_init_wayland(fdk_window *win, void *wl_display,
                         void *wl_surface);
bool fdk_gl_area_init_wayland(fdk_window *win, void *wl_display);
#endif

/* the GL area context (one per window with areas): made current on
 * the UI thread for a render, released after it */
bool fdk__gl_area_make_current(fdk_window *win);
void fdk__gl_area_release(fdk_window *win);
/* releases the context (window teardown) */
void fdk__gl_area_teardown(fdk_window *win);
/* eglGetProcAddress through the loaded EGL library; NULL without one */
fdk_gl_proc fdk__gl_lookup(const char *name);

/* damage-aware present: upload the canvas rectangles into the texture,
 * composite, swap. n == 0 means "texture is stale, upload everything". */
/* true when the swap was issued (the frame reached the compositor) */
bool fdk_gl_present(fdk_window *win, const fdk_rect *rects, int n);

/* the canvas grew: recreate the texture, mark it stale */
void fdk_gl_resized(fdk_window *win);

void fdk_gl_teardown(fdk_window *win);

#endif /* FDK_GL_BACKEND_H */
