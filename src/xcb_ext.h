#ifndef FDK_XCB_EXT_H
#define FDK_XCB_EXT_H
#include "fdk_internal.h"
bool x11_ready(void);
int x11_fullscreen(fdk_window *, bool);
int x11_on_top(fdk_window *, bool);
int x11_transient(fdk_window *, fdk_window *);
int x11_opacity(fdk_window *, double);
int x11_lower(fdk_window *);
int x11_restack(fdk_window *, fdk_window *, bool above);
int x11_input_region(fdk_window *, const int *rects, unsigned n);
int x11_reset_input_region(fdk_window *);
int x11_system_move(fdk_window *);
int x11_system_resize(fdk_window *, int edge);
int x11_work_area(const fdk_output *, int *, int *, int *, int *);
int x11_fullscreen_on(fdk_window *, const fdk_output *);
int x11_set_group(fdk_window *, fdk_window *);
int x11_activate(fdk_window *);
int x11_wrap_native(fdk_window *win, uintptr_t native_id, int *w, int *h);
int x11_embed(fdk_window *parent, uintptr_t native_id, bool out);
uintptr_t x11_native_id(fdk_window *);
int x11_set_icon(fdk_window *, const uint32_t *, int, int);
int x11_size_hints(fdk_window *, int, int, int, int);
int x11_set_pos(fdk_window *, int, int);
int x11_get_pos(const fdk_window *, int *, int *);
int x11_output_count(const fdk_window *);
int x11_output_at(const fdk_window *, int, fdk_output *);
void fdk__xcb_preferences(fdk_preferences *);
int fdk__xcb_drag(fdk_window *,const char *const *,int,fdk_clipboard_provider,void *,fdk_drag_end_cb);
#endif
