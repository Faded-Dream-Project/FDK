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
