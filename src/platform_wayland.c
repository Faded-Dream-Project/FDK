/*
 * FDK — Wayland backend on top of libwayland-client (loaded at runtime,
 * see src/wayland_client.h).
 *
 * FDK 1.x keeps exactly one third-party library on the Wayland side: the
 * compositor's own client library. The raw wire-format client FDK carried
 * in Phase 1 moved to the 2.0 milestone, where FDK will talk to both the
 * Wayland compositor and the X server over the socket directly (Roadmap.md,
 * "Version strategy"); that implementation remains in git history
 * (commit 237484b) as its starting point.
 *
 * The backend design is unchanged: xdg-shell windows mapped by the rules
 * (initial commit without buffer, configure, ack, then
 * attach/damage/frame/commit), double-buffered ARGB8888 wl_shm pools in a
 * memfd, buffer retirement on resize, ping answered with pong, seat input
 * with focus tracking, graceful close on compositor errors.
 */
#include "fdk_internal.h"
#include "gl_backend.h"
#include "fdk/fdk_compose.h"
#include "fdk/fdk_unicode.h"

#ifdef FDK_HAVE_WAYLAND

#include "wayland_client.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <limits.h>
#include <signal.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct wl_array;
struct wl_object;
struct wl_callback;
struct wl_buffer;
struct wl_shm;
struct wl_shm_pool;
struct wl_seat;
struct wl_pointer;
struct wl_keyboard;
struct wl_compositor;
struct xdg_wm_base;
struct xdg_positioner;
struct xdg_surface;
struct xdg_toplevel;
struct zxdg_decoration_manager_v1;
struct zxdg_toplevel_decoration_v1;

/* ------------------------------------------------------------- opcodes --- */

enum {
    WL_DISPLAY_SYNC = 0,
    WL_DISPLAY_GET_REGISTRY = 1,
};
enum { WL_REGISTRY_BIND = 0 };
enum {
    WL_COMPOSITOR_CREATE_SURFACE = 0,
    WL_COMPOSITOR_CREATE_REGION = 1,
};
enum { WL_SHM_CREATE_POOL = 0 };
enum {
    WL_SHM_POOL_CREATE_BUFFER = 0,
    WL_SHM_POOL_DESTROY = 1,
};
enum { WL_BUFFER_DESTROY = 0 };
/* the real wl_surface request order (wayland.xml, verified against the
 * installed libwayland-client's wl_surface_interface): destroy=0,
 * attach=1, damage=2, frame=3, set_opaque_region=4, set_input_region=5,
 * commit=6, set_buffer_transform=7, set_buffer_scale=8,
 * damage_buffer=9, offset=10 */
enum {
    WL_SURFACE_DESTROY = 0,
    WL_SURFACE_ATTACH = 1,
    WL_SURFACE_DAMAGE = 2,
    WL_SURFACE_FRAME = 3,
    WL_SURFACE_SET_OPAQUE_REGION = 4,
    WL_SURFACE_SET_INPUT_REGION = 5,
    WL_SURFACE_COMMIT = 6,
    WL_SURFACE_SET_BUFFER_TRANSFORM = 7,
    WL_SURFACE_SET_BUFFER_SCALE = 8,
    WL_SURFACE_DAMAGE_BUFFER = 9,
    WL_SURFACE_OFFSET = 10,
};
enum {
    WL_SEAT_GET_POINTER = 0,
    WL_SEAT_GET_KEYBOARD = 1,
};
enum { XDG_WM_BASE_GET_XDG_SURFACE = 2, XDG_WM_BASE_PONG = 3 };
enum {
    XDG_SURFACE_DESTROY = 0,
    XDG_SURFACE_GET_TOPLEVEL = 1,
    XDG_SURFACE_ACK_CONFIGURE = 4,
};
enum {
    ICON_MGR_DESTROY = 0,
    ICON_MGR_CREATE_ICON = 1,
    ICON_MGR_SET_ICON = 2,
};
enum {
    ICON_REQ_DESTROY = 0,
    ICON_REQ_SET_NAME = 1,
    ICON_REQ_ADD_BUFFER = 2,
};
enum {
    XDG_TOPLEVEL_DESTROY = 0,
    XDG_TOPLEVEL_SET_TITLE = 2,
    XDG_TOPLEVEL_SET_APP_ID = 3,
    XDG_TOPLEVEL_MOVE = 5,
    XDG_TOPLEVEL_RESIZE = 6,
    XDG_TOPLEVEL_SET_MIN_SIZE = 8,
    XDG_TOPLEVEL_SET_MAXIMIZED = 9,
    XDG_TOPLEVEL_UNSET_MAXIMIZED = 10,
    XDG_TOPLEVEL_SET_MINIMIZED = 13,
};
/* xdg_toplevel.resize edges (bitmask) */
#define XDG_TOPLEVEL_EDGE_TOP 1u
#define XDG_TOPLEVEL_EDGE_BOTTOM 2u
#define XDG_TOPLEVEL_EDGE_LEFT 4u
#define XDG_TOPLEVEL_EDGE_RIGHT 8u
enum { ZXDG_TOPLEVEL_DECORATION_SET_MODE = 1 };
enum {
    DDM_CREATE_DATA_SOURCE = 0,
    DDM_GET_DATA_DEVICE = 1,
};
enum {
    DATA_SOURCE_OFFER = 0,
    DATA_SOURCE_DESTROY = 1,
    DATA_SOURCE_SET_ACTIONS = 2,
    DATA_SOURCE_EVENT_TARGET = 0,
    DATA_SOURCE_EVENT_SEND = 1,
    DATA_SOURCE_EVENT_CANCELLED = 2,
};
enum {
    DATA_DEVICE_SET_SELECTION = 1,
    DATA_DEVICE_START_DRAG = 0,
    DATA_DEVICE_EVENT_DATA_OFFER = 0,
    DATA_DEVICE_EVENT_SELECTION = 5,
};
enum {
    DATA_OFFER_RECEIVE = 1,
    DATA_OFFER_DESTROY = 2,
    DATA_OFFER_SET_ACTIONS = 4,
    DATA_OFFER_EVENT_OFFER = 0,
};

#define WL_SHM_ARGB8888 0
#define WL_BTN_LEFT 0x110u
#define WL_BTN_RIGHT 0x111u
#define WL_BTN_MIDDLE 0x112u

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001u
#endif

/* -------------------------------------------- runtime library loading --- */

static void *fdk_libwayland;
union input_arg { int32_t i; uint32_t u; struct wl_proxy *object; };
typedef int (*dispatch_fn)(const void *, void *, uint32_t, const struct wl_message *,
                           union input_arg *);
static int (*add_dispatcher)(struct wl_proxy *, dispatch_fn, const void *, void *);

struct wl_display *(*fdk__wl_display_connect)(const char *name);
void (*fdk__wl_display_disconnect)(struct wl_display *display);
int (*fdk__wl_display_get_fd)(struct wl_display *display);
int (*fdk__wl_display_dispatch)(struct wl_display *display);
int (*fdk__wl_display_dispatch_pending)(struct wl_display *display);
int (*fdk__wl_display_flush)(struct wl_display *display);
int (*fdk__wl_display_roundtrip)(struct wl_display *display);
int (*fdk__wl_display_get_error)(struct wl_display *display);
struct wl_proxy *(*fdk__wl_proxy_marshal_constructor)(
    struct wl_proxy *proxy, uint32_t opcode,
    const struct wl_interface *interface, ...);
void (*fdk__wl_proxy_marshal)(struct wl_proxy *proxy, uint32_t opcode, ...);
int (*fdk__wl_proxy_add_listener)(struct wl_proxy *proxy,
                             void (**implementation)(void), void *data);
void (*fdk__wl_proxy_set_user_data)(struct wl_proxy *proxy, void *data);
void *(*fdk__wl_proxy_get_user_data)(struct wl_proxy *proxy);
void (*fdk__wl_proxy_destroy)(struct wl_proxy *proxy);

int fdk__wayland_client_load(void)
{
    if (fdk_libwayland)
        return 0;
    fdk_libwayland = dlopen("libwayland-client.so.0", RTLD_NOW);
    if (!fdk_libwayland) {
        const char *e = dlerror();
        fdk__set_error("wayland: libwayland-client.so.0 not available (%s)",
                       e ? e : "not installed");
        return -1;
    }
/* ptr: the fdk__wl_-prefixed variable (the prefix keeps the name out
 * of libfdk.so's dynamic symbol table — the bare wl_ names once
 * interposed the real libwayland-client in every process that linked
 * both); name: the real symbol inside libwayland. */
#define FDK_WL_SYM(ptr, name)                                                \
    do {                                                                     \
        *(void **)&(ptr) = dlsym(fdk_libwayland, #name);                      \
        if (!(ptr)) {                                                        \
            fdk__set_error(                                                  \
                "wayland: libwayland-client is missing %s", #name);          \
            dlclose(fdk_libwayland);                                         \
            fdk_libwayland = NULL;                                           \
            return -1;                                                       \
        }                                                                    \
    } while (0)
    FDK_WL_SYM(fdk__wl_display_connect, wl_display_connect);
    FDK_WL_SYM(fdk__wl_display_disconnect, wl_display_disconnect);
    FDK_WL_SYM(fdk__wl_display_get_fd, wl_display_get_fd);
    FDK_WL_SYM(fdk__wl_display_dispatch, wl_display_dispatch);
    FDK_WL_SYM(fdk__wl_display_dispatch_pending, wl_display_dispatch_pending);
    FDK_WL_SYM(fdk__wl_display_flush, wl_display_flush);
    FDK_WL_SYM(fdk__wl_display_roundtrip, wl_display_roundtrip);
    FDK_WL_SYM(fdk__wl_display_get_error, wl_display_get_error);
    FDK_WL_SYM(fdk__wl_proxy_marshal_constructor, wl_proxy_marshal_constructor);
    FDK_WL_SYM(fdk__wl_proxy_marshal, wl_proxy_marshal);
    FDK_WL_SYM(fdk__wl_proxy_add_listener, wl_proxy_add_listener);
    FDK_WL_SYM(fdk__wl_proxy_set_user_data, wl_proxy_set_user_data);
    FDK_WL_SYM(fdk__wl_proxy_get_user_data, wl_proxy_get_user_data);
    FDK_WL_SYM(fdk__wl_proxy_destroy, wl_proxy_destroy);
    FDK_WL_SYM(add_dispatcher, wl_proxy_add_dispatcher);
#undef FDK_WL_SYM
    return 0;
}

/* --------------------------------------------- protocol interface defs ----
 * The interface objects below mirror wayland.xml and xdg-shell.xml (the
 * same data wayland-scanner generates). Each message's types array carries
 * one entry per argument so it stays valid regardless of how libwayland
 * indexes object arguments. FDK binds wl_compositor at v4 and everything
 * else at v1, so compositors never send higher-version events here.
 */

static const struct wl_interface wl_registry_interface,
    wl_callback_interface, wl_buffer_interface, wl_surface_interface,
    wl_region_interface, wl_compositor_interface, wl_shm_interface,
    wl_shm_pool_interface, wl_seat_interface, wl_pointer_interface,
    wl_keyboard_interface, wl_touch_interface, wl_output_interface,
    xdg_wm_base_interface, xdg_positioner_interface, xdg_surface_interface,
    xdg_toplevel_interface, zwp_text_input_manager_v3_interface,
    zwp_text_input_v3_interface, zxdg_decoration_manager_v1_interface,
    zxdg_toplevel_decoration_v1_interface;

/* Note: wl_display needs no interface definition here — the display proxy
 * is created inside fdk__wl_display_connect and carries libwayland's own one;
 * FDK's get_registry/sync requests marshal through that. */

/* wl_registry */
static const struct wl_interface *t_registry_bind[] = { NULL, NULL, NULL,
                                                       NULL };
static const struct wl_message registry_requests[] = {
    { "bind", "usun", t_registry_bind },
};
static const struct wl_interface *t_registry_global[] = { NULL, NULL, NULL };
static const struct wl_message registry_events[] = {
    { "global", "usu", t_registry_global },
    { "global_remove", "u", NULL },
};
static const struct wl_interface wl_registry_interface = {
    "wl_registry", 1, 1, registry_requests, 2, registry_events,
};

/* wl_callback */
static const struct wl_message callback_events[] = {
    { "done", "u", NULL },
};
static const struct wl_interface wl_callback_interface = {
    "wl_callback", 1, 0, NULL, 1, callback_events,
};

/* zwp_text_input_manager_v3 / zwp_text_input_v3 (IME, Phase 4):
 * wire layout exactly as the official text-input-unstable-v3.xml —
 * requests destroy(0) enable(1) disable(2) set_surrounding_text(3)
 * set_text_change_cause(4) set_content_type(5) set_cursor_rectangle(6)
 * commit(7); events enter(0) leave(1) preedit_string(2) commit_string(3)
 * delete_surrounding_text(4) done(5) */
static const struct wl_interface *t_manager_get_text_input[] = {
    &zwp_text_input_v3_interface, &wl_seat_interface,
};
static const struct wl_message ti_manager_requests[] = {
    { "destroy", "", NULL },
    { "get_text_input", "no", t_manager_get_text_input },
};
static const struct wl_interface zwp_text_input_manager_v3_interface = {
    "zwp_text_input_manager_v3", 1, 2, ti_manager_requests, 0, NULL,
};
static const struct wl_message ti_requests[] = {
    { "destroy", "", NULL },
    { "enable", "", NULL },
    { "disable", "", NULL },
    { "set_surrounding_text", "sii", NULL },
    { "set_text_change_cause", "u", NULL },
    { "set_content_type", "uu", NULL },
    { "set_cursor_rectangle", "iiii", NULL },
    { "commit", "", NULL },
};
static const struct wl_interface *t_ti_surface[] = { &wl_surface_interface };
static const struct wl_message ti_events[] = {
    { "enter", "o", t_ti_surface },
    { "leave", "o", t_ti_surface },
    { "preedit_string", "sii", NULL },
    { "commit_string", "s", NULL },
    { "delete_surrounding_text", "uu", NULL },
    { "done", "u", NULL },
};
static const struct wl_interface zwp_text_input_v3_interface = {
    "zwp_text_input_v3", 1, 8, ti_requests, 6, ti_events,
};


/* wl_buffer */
static const struct wl_message buffer_requests[] = {
    { "destroy", "", NULL },
};
static const struct wl_message buffer_events[] = {
    { "release", "", NULL },
};
static const struct wl_interface wl_buffer_interface = {
    "wl_buffer", 1, 1, buffer_requests, 1, buffer_events,
};

/* wl_surface */
static const struct wl_interface *t_surface_attach[] = {
    &wl_buffer_interface, NULL, NULL
};
static const struct wl_interface *t_surface_frame[] = {
    &wl_callback_interface
};
static const struct wl_interface *t_surface_region[] = { &wl_region_interface };
/* The real wl_surface request table (wayland.xml). The types array maps
 * argument positions to interfaces exactly as the protocol XML does:
 * attach's 'o' is wl_buffer, frame's 'n' is wl_callback, the region
 * requests take wl_region. This table was byte-verified against the
 * installed libwayland-client's own wl_surface_interface dump. */
static const struct wl_message surface_requests[] = {
    { "destroy", "", NULL },
    { "attach", "?oii", t_surface_attach },
    { "damage", "iiii", NULL },
    { "frame", "n", t_surface_frame },
    { "set_opaque_region", "?o", t_surface_region },
    { "set_input_region", "?o", t_surface_region },
    { "commit", "", NULL },
    { "set_buffer_transform", "2i", NULL },
    { "set_buffer_scale", "3i", NULL },
    { "damage_buffer", "4iiii", NULL },
    { "offset", "5ii", NULL },
};
static const struct wl_interface *t_surface_enter[] = {
    &wl_output_interface
};
static const struct wl_message surface_events[] = {
    { "enter", "o", t_surface_enter },
    { "leave", "o", t_surface_enter },
};
static const struct wl_interface wl_surface_interface = {
    "wl_surface", 4, 11, surface_requests, 2, surface_events,
};

/* wl_output v2: bound for the scale event (per-monitor DPI); the
 * geometry/mode events are consumed by libwayland, only scale is used */
static const struct wl_message output_events[] = {
    { "geometry", "iiiiissi", NULL },
    { "mode", "uiii", NULL },
    { "done", "", NULL },
    { "scale", "i", NULL },
};
static const struct wl_interface wl_output_interface = {
    "wl_output", 2, 0, NULL, 4, output_events,
};

/* wl_region: created by wl_compositor.create_region for the input
 * region (add/subtract take effect when a surface adopts it) */
static const struct wl_message region_requests[] = {
    { "destroy", "", NULL }, { "add", "iiii", NULL },
    { "subtract", "iiii", NULL },
};
/* xdg-activation v1: the compositor hands out tokens that a client
 * may spend to focus one of its windows (wayland's answer to
 * _NET_ACTIVE_WINDOW) */
static const struct wl_message activation_token_requests[] = {
    { "set_title", "s", NULL }, { "set_app_id", "s", NULL },
    { "commit", "", NULL }, { "destroy", "", NULL },
};
static const struct wl_message activation_token_events[] = {
    { "done", "us", NULL },
};
static const struct wl_interface xdg_activation_token_v1_interface = {
    "xdg_activation_token_v1", 1, 4, activation_token_requests, 1,
    activation_token_events,
};
static const struct wl_interface *t_activation_token[] = {
    &xdg_activation_token_v1_interface
};
static const struct wl_interface *t_activate[] = {
    NULL, &wl_surface_interface
};
static const struct wl_message activation_requests[] = {
    { "get_activation_token", "n", t_activation_token },
    { "activate", "s?o", t_activate },
};
static const struct wl_interface xdg_activation_v1_interface = {
    "xdg_activation_v1", 1, 2, activation_requests, 0, NULL,
};

static const struct wl_interface wl_region_interface = {
    "wl_region", 1, 3, region_requests, 0, NULL,
};
static const struct wl_interface *touch_types[] = {
    NULL, NULL, &wl_surface_interface, NULL, NULL, NULL
};
static const struct wl_message touch_requests[] = { {"release","3",NULL} };
static const struct wl_message touch_events[] = {
    {"down","uuoiff",touch_types}, {"up","uui",NULL},
    {"motion","uiff",NULL}, {"frame","",NULL}, {"cancel","",NULL}
};
static const struct wl_interface wl_touch_interface = {
    "wl_touch", 5, 1, touch_requests, 5, touch_events,
};

/* wl_compositor */
static const struct wl_interface *t_compositor_surface[] = {
    &wl_surface_interface
};
static const struct wl_interface *t_compositor_region[] = {
    &wl_region_interface
};
static const struct wl_message compositor_requests[] = {
    { "create_surface", "n", t_compositor_surface },
    { "create_region", "n", t_compositor_region },
};
static const struct wl_interface wl_compositor_interface = {
    "wl_compositor", 4, 2, compositor_requests, 0, NULL,
};

/* wl_shm */
static const struct wl_interface *t_shm_pool[] = { &wl_shm_pool_interface };
static const struct wl_message shm_requests[] = {
    { "create_pool", "nhi", t_shm_pool },
};
static const struct wl_message shm_events[] = {
    { "format", "u", NULL },
};
static const struct wl_interface wl_shm_interface = {
    "wl_shm", 1, 1, shm_requests, 1, shm_events,
};

/* wl_shm_pool */
static const struct wl_interface *t_pool_buffer[] = { &wl_buffer_interface,
                                                      NULL, NULL, NULL, NULL,
                                                      NULL };
static const struct wl_message shm_pool_requests[] = {
    { "create_buffer", "niiiiu", t_pool_buffer },
    { "destroy", "", NULL },
    { "resize", "i", NULL },
};
static const struct wl_interface wl_shm_pool_interface = {
    "wl_shm_pool", 1, 3, shm_pool_requests, 0, NULL,
};

/* wl_seat */
static const struct wl_interface *t_seat_pointer[] = {
    &wl_pointer_interface
};
static const struct wl_interface *t_seat_keyboard[] = {
    &wl_keyboard_interface
};
static const struct wl_interface *t_seat_touch[] = { &wl_touch_interface };
static const struct wl_message seat_requests[] = {
    { "get_pointer", "n", t_seat_pointer },
    { "get_keyboard", "n", t_seat_keyboard },
    { "get_touch", "n", t_seat_touch },
    { "release", "", NULL },
};
static const struct wl_message seat_events[] = {
    { "capabilities", "u", NULL },
    { "name", "2s", NULL },
};
static const struct wl_interface wl_seat_interface = {
    "wl_seat", 5, 4, seat_requests, 2, seat_events,
};

/* wl_pointer (v1 events; the later event entries exist so the array is
 * complete, a v1 proxy never receives them) */
static const struct wl_interface *t_pointer_enter[] = {
    NULL, &wl_surface_interface, NULL, NULL
};
static const struct wl_interface *t_pointer_leave[] = { NULL,
                                                        &wl_surface_interface };
static const struct wl_interface *t_pointer_cursor[] = {
    NULL, &wl_surface_interface, NULL, NULL
};
static const struct wl_message pointer_requests[] = {
    { "set_cursor", "u?oii", t_pointer_cursor },
    { "release", "", NULL },
};
static const struct wl_message pointer_events[] = {
    { "enter", "uoff", t_pointer_enter },
    { "leave", "uo", t_pointer_leave },
    { "motion", "uff", NULL },
    { "button", "uuuu", NULL },
    { "axis", "uuf", NULL },
    { "frame", "", NULL },
    { "axis_source", "u", NULL },
    { "axis_stop", "uu", NULL },
    { "axis_discrete", "ui", NULL },
};
static const struct wl_interface wl_pointer_interface = {
    "wl_pointer", 5, 2, pointer_requests, 9, pointer_events,
};

/* wl_keyboard */
static const struct wl_interface *t_keyboard_enter[] = { NULL,
                                                        &wl_surface_interface,
                                                        NULL };
static const struct wl_message keyboard_requests[] = {
    { "release", "", NULL },
};
static const struct wl_message keyboard_events[] = {
    { "keymap", "uhu", NULL },
    { "enter", "uoa", t_keyboard_enter },
    { "leave", "uo", t_keyboard_enter },
    { "key", "uuuu", NULL },
    { "modifiers", "uuuuu", NULL },
    { "repeat_info", "ii", NULL },
};
static const struct wl_interface wl_keyboard_interface = {
    "wl_keyboard", 5, 1, keyboard_requests, 6, keyboard_events,
};

/* xdg_wm_base */
/* xdg_wm_base — arg order per the xdg-shell XML: get_xdg_surface(id:
 * new_id<xdg_surface>, surface: object<wl_surface>); the types array
 * follows the signature, so the new_id's slot comes first. A real
 * compositor (weston was the test) rejects the swapped order with
 * "invalid arguments for get_xdg_surface" — the mock shared FDK's
 * dialect, which is why it never caught this. */
static const struct wl_interface *t_wm_base_positioner[] = {
    &xdg_positioner_interface
};
static const struct wl_interface *t_wm_base_xdg_surface[] = {
    &xdg_surface_interface, &wl_surface_interface
};
static const struct wl_message wm_base_requests[] = {
    { "destroy", "", NULL },
    { "create_positioner", "n", t_wm_base_positioner },
    { "get_xdg_surface", "no", t_wm_base_xdg_surface },
    { "pong", "u", NULL },
};
static const struct wl_message wm_base_events[] = {
    { "ping", "u", NULL },
};
static const struct wl_interface xdg_wm_base_interface = {
    "xdg_wm_base", 2, 4, wm_base_requests, 1, wm_base_events,
};
static const struct wl_message positioner_requests[]={
    {"destroy","",NULL},{"set_size","ii",NULL},{"set_anchor_rect","iiii",NULL},
    {"set_anchor","u",NULL},{"set_gravity","u",NULL},
    {"set_constraint_adjustment","u",NULL},{"set_offset","ii",NULL}
};
static const struct wl_interface xdg_positioner_interface = {
    "xdg_positioner", 1, 7, positioner_requests, 0, NULL,
};
static const struct wl_message popup_requests[]={{"destroy","",NULL}};
static const struct wl_message popup_events[]={
    {"configure","iiii",NULL},{"popup_done","",NULL}
};
static const struct wl_interface popup_iface={
    "xdg_popup",1,1,popup_requests,2,popup_events
};

/* xdg_surface */
static const struct wl_interface *t_xdg_toplevel[] = {
    &xdg_toplevel_interface
};
/* the types array follows the XML arg order: (id: new_id<xdg_popup>,
 * parent: object<xdg_surface>?, positioner: object<xdg_positioner>) —
 * the new_id slot needs no entry (the constructor interface supplies it) */
static const struct wl_interface *t_xdg_popup[] = { &popup_iface,
                                                    &xdg_surface_interface,
                                                    &xdg_positioner_interface };
static const struct wl_message xdg_surface_requests[] = {
    { "destroy", "", NULL },
    { "get_toplevel", "n", t_xdg_toplevel },
    /* XML order: get_popup(id: new_id, parent: object?, positioner: object) */
    { "get_popup", "n?oo", t_xdg_popup },
    { "set_window_geometry", "iiii", NULL },
    { "ack_configure", "u", NULL },
};
static const struct wl_message xdg_surface_events[] = {
    { "configure", "u", NULL },
};
static const struct wl_interface xdg_surface_interface = {
    "xdg_surface", 2, 5, xdg_surface_requests, 1, xdg_surface_events,
};

/* xdg_toplevel */
static const struct wl_interface *t_toplevel_parent[] = {
    &xdg_toplevel_interface
};
static const struct wl_interface *t_toplevel_fullscreen[] = {
    &wl_output_interface
};
static const struct wl_message xdg_toplevel_requests[] = {
    { "destroy", "", NULL },
    { "set_parent", "?o", t_toplevel_parent },
    { "set_title", "s", NULL },
    { "set_app_id", "s", NULL },
    /* seat object first, then the serial — the xdg-shell.xml order (a
     * wrong "uou..." here crashed the first move/resize marshal:
     * libwayland reads the varargs by these signatures) */
    { "show_window_menu", "ouii", NULL },
    { "move", "ou", NULL },
    { "resize", "ouu", NULL },
    { "set_max_size", "ii", NULL },
    { "set_min_size", "ii", NULL },
    { "set_maximized", "", NULL },
    { "unset_maximized", "", NULL },
    { "set_fullscreen", "?o", t_toplevel_fullscreen },
    { "unset_fullscreen", "", NULL },
    { "set_minimized", "", NULL },
};
static const struct wl_message xdg_toplevel_events[] = {
    { "configure", "iia", NULL },
    { "close", "", NULL },
    { "configure_bounds", "ii", NULL },
    { "wm_capabilities", "a", NULL },
};
static const struct wl_interface xdg_toplevel_interface = {
    "xdg_toplevel", 2, 14, xdg_toplevel_requests, 4, xdg_toplevel_events,
};

/* zxdg_decoration_manager_v1 / zxdg_toplevel_decoration_v1 (CSD):
 * wire layout exactly as xdg-decoration-unstable-v1.xml — manager
 * requests destroy(0) get_toplevel_decoration(1); decoration requests
 * destroy(0) set_mode(1) unset_mode(2); event configure(0) */
static const struct wl_interface *t_deco_mgr_get[] = {
    &zxdg_toplevel_decoration_v1_interface, &xdg_toplevel_interface
};
static const struct wl_message deco_mgr_requests[] = {
    { "destroy", "", NULL },
    { "get_toplevel_decoration", "no", t_deco_mgr_get },
};
static const struct wl_interface zxdg_decoration_manager_v1_interface = {
    "zxdg_decoration_manager_v1", 1, 2, deco_mgr_requests, 0, NULL,
};
static const struct wl_message decoration_requests[] = {
    { "destroy", "", NULL },
    { "set_mode", "u", NULL },
    { "unset_mode", "", NULL },
};
static const struct wl_message decoration_events[] = {
    { "configure", "u", NULL },
};
static const struct wl_interface zxdg_toplevel_decoration_v1_interface = {
    "zxdg_toplevel_decoration_v1", 1, 3, decoration_requests, 1,
    decoration_events,
};

/* xdg_toplevel_icon_manager_v1 / xdg_toplevel_icon_v1 — the
 * toplevel-icon protocol (the wire shape per the published spec):
 * manager requests destroy(0), create_icon(1) -> new icon, set_icon(2,
 * toplevel, icon?); events icon_size(0, i), done(1). Icon requests:
 * destroy(0), set_name(1, s), add_buffer(2, buffer, scale i). */
static const struct wl_interface xdg_toplevel_icon_v1_interface;
static const struct wl_interface *t_icon_create[] = { NULL };
static const struct wl_interface *t_icon_set[] = {
    &xdg_toplevel_interface, &xdg_toplevel_icon_v1_interface
};
static const struct wl_message icon_mgr_requests[] = {
    { "destroy", "", NULL },
    { "create_icon", "n", t_icon_create },
    { "set_icon", "o?o", t_icon_set },
};
static const struct wl_message icon_mgr_events[] = {
    { "icon_size", "i", NULL },
    { "done", "", NULL },
};
static const struct wl_interface xdg_toplevel_icon_manager_v1_interface = {
    "xdg_toplevel_icon_manager_v1", 1, 3, icon_mgr_requests,
    2, icon_mgr_events,
};
static const struct wl_interface *t_icon_add_buffer[] = {
    &wl_buffer_interface
};
static const struct wl_message icon_requests[] = {
    { "destroy", "", NULL },
    { "set_name", "s", NULL },
    { "add_buffer", "oi", t_icon_add_buffer },
};
/* the completed icon interface (defined after its requests) */
static const struct wl_interface xdg_toplevel_icon_v1_if_final = {
    "xdg_toplevel_icon_v1", 1, 3, icon_requests, 0, NULL,
};
/* the manager's set_icon types array must point at the FINAL icon
 * interface (the forward declaration above is incomplete for
 * libwayland's type checks) — patched here once both exist */
static void icon_types_fixup(void)
{
    t_icon_set[1] = &xdg_toplevel_icon_v1_if_final;
}


/* decoration modes (xdg-decoration) */
#define ZXDG_DECORATION_MODE_SERVER 2u
#define ZXDG_DECORATION_MODE_CLIENT 1u

/* wl_data_device_manager / wl_data_source / wl_data_device / wl_data_offer
 * (clipboard). '?' marks nullable arguments. */
static const struct wl_interface wl_data_source_interface,
    wl_data_device_interface, wl_data_offer_interface;

static const struct wl_interface *t_ddm_source[] = {
    &wl_data_source_interface
};
static const struct wl_interface *t_ddm_device[] = {
    &wl_data_device_interface, &wl_seat_interface
};
static const struct wl_message ddm_requests[] = {
    { "create_data_source", "n", t_ddm_source },
    { "get_data_device", "no", t_ddm_device },
};
static const struct wl_interface wl_data_device_manager_interface = {
    "wl_data_device_manager", 1, 2, ddm_requests, 0, NULL,
};

static const struct wl_message data_source_requests[] = {
    { "offer", "s", NULL },
    { "destroy", "", NULL },
    /* v3: the DnD action negotiation (B9) — the table and count must
     * include it or marshaling the opcode aborts the client */
    { "set_actions", "uu", NULL },
};
static const struct wl_message data_source_events[] = {
    { "target", "?s", NULL },
    { "send", "sh", NULL },
    { "cancelled", "", NULL },
    { "dnd_drop_performed", "u", NULL },
    { "dnd_finished", "", NULL },
    { "action", "u", NULL },
};
static const struct wl_interface wl_data_source_interface = {
    "wl_data_source", 1, 3, data_source_requests, 6, data_source_events,
};

static const struct wl_interface *t_device_drag[] = {
    &wl_data_source_interface, &wl_surface_interface, &wl_surface_interface, NULL
};
static const struct wl_interface *t_device_selection[] = {
    &wl_data_source_interface, NULL
};
static const struct wl_message data_device_requests[] = {
    { "start_drag", "?oo?ou", t_device_drag },
    { "set_selection", "?ou", t_device_selection },
};
static const struct wl_interface *t_device_offer[] = { &wl_data_offer_interface };
static const struct wl_interface *t_device_enter[] = {
    NULL, &wl_surface_interface, NULL, NULL, &wl_data_offer_interface
};
static const struct wl_message data_device_events[] = {
    { "data_offer", "n", t_device_offer },
    { "enter", "uoff?o", t_device_enter },
    { "leave", "", NULL },
    { "motion", "uff", NULL },
    { "drop", "", NULL },
    { "selection", "?o", t_device_offer },
};
static const struct wl_interface wl_data_device_interface = {
    "wl_data_device", 1, 2, data_device_requests, 6, data_device_events,
};

/* zwp_primary_selection_device_manager_v1: the X11 PRIMARY equivalent.
 * Requests: destroy(0), create_source -> new_id zwp_primary_selection_source_v1,
 * get_device -> new_id zwp_primary_selection_device_v1, wl_seat.
 * Source requests: offer(string), destroy; events: cancelled. Device
 * events: data_offer(na) + selection(o?) — the same shape as the
 * data_device. */
static const struct wl_interface zwp_primary_selection_source_v1_interface,
    zwp_primary_selection_device_v1_interface;

static const struct wl_interface *t_psm_source[] = {
    &zwp_primary_selection_source_v1_interface
};
static const struct wl_interface *t_psm_device[] = {
    &zwp_primary_selection_device_v1_interface, &wl_seat_interface
};
static const struct wl_message psm_requests[] = {
    { "destroy", "", NULL },
    { "create_source", "n", t_psm_source },
    { "get_device", "no", t_psm_device },
};
static const struct wl_interface zwp_primary_selection_device_manager_v1_interface = {
    "zwp_primary_selection_device_manager_v1", 1, 1,
    psm_requests, 0, NULL,
};
static const struct wl_message psource_requests[] = {
    { "offer", "s", NULL },
    { "destroy", "", NULL },
};
static const struct wl_message psource_events[] = {
    /* the real protocol order: send(0), cancelled(1) — the table was
     * missing send, which slid cancelled into its slot (B9) */
    { "send", "sh", NULL },
    { "cancelled", "", NULL },
};
static const struct wl_interface zwp_primary_selection_source_v1_interface = {
    "zwp_primary_selection_source_v1", 1, 1, psource_requests, 2,
    psource_events,
};
static const struct wl_interface zwp_primary_selection_offer_v1_interface;
static const struct wl_interface *t_pdevice_selection_ev[] = {
    &zwp_primary_selection_source_v1_interface
};
static const struct wl_interface *t_pdevice_offer[] = {
    &zwp_primary_selection_offer_v1_interface
};
/* zwp_pointer_constraints_v1 (B11): destroy(0), lock(1) and
 * confine(2) each create a constraint object; the locked pointer
 * reports locked(0)/unlocked(1), the confined one
 * confined(0)/unconfined(1). Region NULL: the whole surface. */
static const struct wl_interface zwp_locked_pointer_v1_interface,
    zwp_confined_pointer_v1_interface;
static const struct wl_interface *t_pcs_lock[] = {
    &zwp_locked_pointer_v1_interface, &wl_surface_interface,
    &wl_pointer_interface, &wl_region_interface
};
static const struct wl_message pcs_requests[] = {
    { "destroy", "", NULL },
    { "lock", "n?oo?ou", t_pcs_lock },
    { "confine", "n?oo?ou", t_pcs_lock },
};
static const struct wl_interface zwp_pointer_constraints_v1_interface = {
    "zwp_pointer_constraints_v1", 1, 1, pcs_requests, 0, NULL,
};
static const struct wl_message locked_pointer_requests[] = {
    { "destroy", "", NULL },
};
static const struct wl_message locked_pointer_events[] = {
    { "locked", "", NULL },
    { "unlocked", "", NULL },
};
static const struct wl_interface zwp_locked_pointer_v1_interface = {
    "zwp_locked_pointer_v1", 1, 1, locked_pointer_requests, 2,
    locked_pointer_events,
};
static const struct wl_message confined_pointer_requests[] = {
    { "destroy", "", NULL },
};
static const struct wl_message confined_pointer_events[] = {
    { "confined", "", NULL },
    { "unconfined", "", NULL },
};
static const struct wl_interface zwp_confined_pointer_v1_interface = {
    "zwp_confined_pointer_v1", 1, 1, confined_pointer_requests, 2,
    confined_pointer_events,
};

/* zwp_relative_pointer_manager_v1 (B11): get_relative_pointer(1)
 * creates zwp_relative_pointer_v1, whose relative_motion(0) carries
 * the 120.8-fixed dx/dy split into hi/lo halves. */
static const struct wl_interface zwp_relative_pointer_v1_interface;
static const struct wl_interface *t_rpm_get[] = {
    &zwp_relative_pointer_v1_interface, &wl_pointer_interface
};
static const struct wl_message rpm_requests[] = {
    { "destroy", "", NULL },
    { "get_relative_pointer", "no", t_rpm_get },
};
static const struct wl_interface zwp_relative_pointer_manager_v1_interface = {
    "zwp_relative_pointer_manager_v1", 1, 1, rpm_requests, 0, NULL,
};
static const struct wl_message rpointer_requests[] = {
    { "destroy", "", NULL },
};
static const struct wl_message rpointer_events[] = {
    { "relative_motion", "uuuuu", NULL },
};
static const struct wl_interface zwp_relative_pointer_v1_interface = {
    "zwp_relative_pointer_v1", 1, 1, rpointer_requests, 1,
    rpointer_events,
};

static const struct wl_message pdevice_requests[] = {
    { "set_selection", "?ou", t_pdevice_selection_ev },
    { "destroy", "", NULL },
};
/* the selection event carries an OFFER, not a source — the original
 * table pointed at the source interface (B9: fixed for the real read
 * path); data_offer creates the offer proxy */
static const struct wl_message pdevice_events[] = {
    { "data_offer", "n", t_pdevice_offer },
    { "selection", "?o", t_pdevice_offer },
};
static const struct wl_message poffer_requests[] = {
    { "receive", "sh", NULL },
    { "destroy", "", NULL },
};
static const struct wl_message poffer_events[] = {
    { "offer", "s", NULL },
};
static const struct wl_interface zwp_primary_selection_offer_v1_interface = {
    "zwp_primary_selection_offer_v1", 1, 1, poffer_requests, 1,
    poffer_events,
};
static const struct wl_interface zwp_primary_selection_device_v1_interface = {
    "zwp_primary_selection_device_v1", 1, 1, pdevice_requests, 2,
    pdevice_events,
};


static const struct wl_message data_offer_requests[] = {
    { "accept", "u?s", NULL },
    { "receive", "sh", NULL },
    { "destroy", "", NULL },
    { "finish", "", NULL },
    { "set_actions", "uu", NULL },
};
static const struct wl_message data_offer_events[] = {
    { "offer", "s", NULL },
    { "action", "u", NULL }, /* the negotiated action (v3) */
};
static const struct wl_interface wl_data_offer_interface = {
    "wl_data_offer", 1, 3, data_offer_requests, 2, data_offer_events,
};

/* ------------------------------------------------------------ state ------ */

typedef struct fdk_wl_buffer {
    struct wl_buffer *proxy;
    bool busy;    /* attached, release not yet received */
    struct fdk_wl_buffer *next;
    bool retired; /* pool was resized; destroy on release */
} fdk_wl_buffer;

typedef struct fdk_wl_pool {
    struct wl_shm_pool *proxy;
    int fd;
    void *mem;
    size_t size;
} fdk_wl_pool;

typedef struct wl_window {
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct wl_proxy *popup, *blur;
    struct zxdg_toplevel_decoration_v1 *decoration; /* CSD mode request */
    struct wl_proxy *cm_surface; /* the surface's colour object */
    bool color_native;           /* the canvas is in a space the compositor shows: its own view is presented */

    uint32_t pending_decoration; /* applied with xdg_surface.configure */
    struct wl_callback *frame_cb; /* pending frame callback or NULL */
    int64_t frame_cb_us;  /* when it was requested; 0 = none pending */
    bool occluded;        /* inferred: frames stopped arriving */
    bool frame_queued;   /* a present waiting for the pending frame */
    bool flushing;       /* a kept frame is being committed now (not a present) */
    fdk_rect queued_rects[64]; /* the queued present's damage */
    int queued_n;
    unsigned frames_committed; /* 0 until the first attach: the surface
                             * content is undefined then, so the first
                             * commit damages the whole canvas */
    fdk_wl_pool *pool;
    fdk_wl_buffer *bufs[2];
    bool configured;
    int pending_w, pending_h;
    unsigned entered, scale120, preferred, forced_scale;
    struct wl_proxy *fractional, *viewport;
    int scale;              /* wl_surface buffer scale (>= 1) */
    int logical_w, logical_h; /* surface size in logical px */
    struct xdg_toplevel_icon_v1 *icon; /* set once; NULL until then */
} wl_window;

static struct {
    struct wl_display *display;
    fdk_wl_buffer *retired;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    /* B11: every seat the registry names; the first keeps the
     * single-pointer model above, later seats get their own pointer
     * proxies so their events carry the right seat */
    struct wl_seat *seats[4];
    struct wl_proxy *seat_pointer[4], *seat_keyboard[4];
    int n_seats;
    struct wl_keyboard *keyboard;
    struct wl_proxy *touch, *tablet_manager, *tablet_seat;
    fdk_event contacts[32];
    double axis_remainder[2];
    uint8_t scroll_source; /* B11: the current frame's axis_source */
    /* B11: the pointer constraint objects + what the compositor
     * actually activated */
    struct wl_proxy *constraint_mgr, *locked_pointer, *confined_pointer;
    struct wl_proxy *relative_mgr, *relative_pointer;
    fdk_window *relative_win; /* the opt-in window: deltas are
                               * camera input, not position input */
    struct xdg_wm_base *wm_base;
    bool have_compositor, have_shm, have_wm_base, have_seat;
    bool fatal;
    fdk_window *ptr_focus, *kbd_focus;
    int ptr_x, ptr_y;
    uint32_t last_serial; /* most recent input serial */
    struct wl_output *output;   /* first output: the scale source */
    /* D2: every bound output's geometry (the output list API) */
    struct {
        struct wl_output *proxy;
        int x, y, w, h, scale;
        uint32_t name;
        /* the output's image description (wayland_color.inc) */
        struct wl_proxy *cm, *cm_desc;
        uint32_t cm_primaries, cm_tf;
        double cm_min_lum, cm_max_lum;
        bool cm_known;
    } outputs[8];
    int n_outputs;
    /* the colour management protocol (wayland_color.inc) */
    struct wl_proxy *color_manager;
    uint32_t color_manager_name;
    struct wl_proxy *color_desc[FDK_COLOR_COUNT];
    uint8_t color_desc_state[FDK_COLOR_COUNT];
    uint32_t color_intents, color_tfs, color_primaries_set;
    bool color_done, color_parametric, color_luminances;
    struct wl_proxy *effects;
    bool can_blur;
    uint32_t effects_name;
    struct wl_proxy *scale_manager, *viewporter, *activation;
    uint32_t activation_name; /* the global's name, bound lazily */
    int output_subpixel;       /* wl_output.geometry subpixel (0 unknown) */
    struct wl_data_device_manager *ddm;
    struct zwp_text_input_manager_v3 *ti_manager; /* input methods */
    struct zxdg_decoration_manager_v1 *deco_mgr;  /* CSD mode requests */
    struct xdg_toplevel_icon_manager_v1 *icon_mgr; /* window icons */
    struct zwp_text_input_v3 *text_input;
    bool ime_enabled;
    fdk_window *ime_win; /* the window that enabled text input */
    struct wl_data_device *data_device;
    struct wl_data_source *drag_source;
    struct wl_data_source *clip_source; /* our offered text or NULL */
    char *clip_text;                   /* owned copy of our offered text */
    struct wl_data_offer *pending_offer, *drag_offer;
    fdk_window *drag_focus;
    uint32_t drag_serial;
    int drag_x,drag_y,drag_offer_n_mimes,pending_count;
    char pending_mimes[8][40],drag_offer_mimes[8][40];
    struct wl_data_offer *paste_offer; /* current selection, or NULL */
    uint32_t drag_action, drag_offer_action; /* B9: the negotiated one */
    struct wl_surface *drag_icon_surface; /* B9: the preview */
    bool paste_offer_is_text;          /* the offer has a text/plain mime */
    char paste_offer_mimes[8][40];     /* the selection's mimes (truncated) */
    int paste_offer_n_mimes;           /* how many it offered (<= 8) */
    /* the primary selection: zwp_primary_selection_device_v1 when the
     * compositor has the protocol (else the hooks stay NULL) */
    struct zwp_primary_selection_device_manager_v1 *primary_mgr;
    /* B9: the peer's primary offer, for the real read path */
    struct zwp_primary_selection_offer_v1 *primary_pending_offer,
        *primary_paste_offer;
    char primary_paste_mimes[8][64];
    int primary_paste_count;
    struct zwp_primary_selection_device_v1 *primary_device;
    struct zwp_primary_selection_source_v1 *primary_source;
    char *primary_text;

    /* cursor role surface: TWO buffers in one pool — a buffer the
     * compositor may still be sampling (attach in flight) is never
     * rewritten; drawing flips to the free one (the in-place
     * rewrite tore pixels under load: the mock caught a half-written
     * crosshair) */
    struct wl_surface *cursor_surface;
    fdk_wl_pool *cursor_pool;
    struct wl_buffer *cursor_buffers[2];
    bool cursor_inflight[2]; /* attached, release not yet seen */
    int cursor_front;
    uint32_t *cursor_mem;
    int cursor_w, cursor_h;
    fdk_cursor cursor_current;
    bool cursor_ready; /* pool + buffers + surface created */
} wl;

enum { WL_POINTER_SET_CURSOR = 0 };

/* core's wake pipe (async jobs): polled next to libwayland's socket so
 * a finished job interrupts fdk_wait_event; -1 = none */
static int wl_wake_fd = -1;

static void wl_set_wake_fd(int fd)
{
    wl_wake_fd = fd;
}

static wl_window *wl_state(fdk_window *win)
{
    return win->backend;
}
/* ---------------------------------------------------- request flushing ---
 * A bare fdk__wl_display_flush() can return -1/EAGAIN with the request
 * STILL QUEUED (full socket buffer); ignoring the return value loses
 * it. This helper treats EAGAIN properly: bounded poll(POLLOUT)
 * until the socket accepts the queue again. */
static void wl__flush_requests(void)
{
    int rc = fdk__wl_display_flush(wl.display);
    if (rc != -1 || errno != EAGAIN)
        return;
    struct pollfd p = { .fd = fdk__wl_display_get_fd(wl.display),
                        .events = POLLOUT, .revents = 0 };
    for (int i = 0; i < 100; i++) { /* bounded: ~10 s worst case */
        if (poll(&p, 1, 100) > 0 && (p.revents & POLLOUT)) {
            if (fdk__wl_display_flush(wl.display) != -1 || errno != EAGAIN)
                return;
        }
    }
}


static void wl_fatal(const char *fmt, ...)
{
    if (wl.fatal)
        return;
    wl.fatal = true;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    for (fdk_window *w = fdk__window_list; w; w = w->next) {
        w->should_close = true;
        fdk_event ev = { .type = FDK_EVENT_WINDOW_CLOSE, .window = w };
        fdk__push_event(&ev);
    }
}

static void push_event(fdk_window *win, fdk_event_type type)
{
    fdk_event ev = { .type = type, .window = win };
    fdk__push_event(&ev);
}

/* --------------------------------------------------------- pool/buffers --- */

static void buffer_release(void *data, struct wl_buffer *proxy);

static const struct wl_buffer_listener {
    void (*release)(void *data, struct wl_buffer *proxy);
} buffer_listener_impl = { buffer_release };

static void buffer_release(void *data, struct wl_buffer *proxy)
{
    (void)proxy;
    fdk_wl_buffer *buf = data;
    if (buf->retired) {
        fdk_wl_buffer **link = &wl.retired;
        while (*link != buf)
            link = &(*link)->next;
        *link = buf->next;
        fdk__wl_proxy_marshal((struct wl_proxy *)buf->proxy, WL_BUFFER_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)buf->proxy);
        free(buf);
        return;
    }
    buf->busy = false;
}

static void destroy_buffer_now(fdk_wl_buffer *buf)
{
    fdk__wl_proxy_marshal((struct wl_proxy *)buf->proxy, WL_BUFFER_DESTROY);
    fdk__wl_proxy_destroy((struct wl_proxy *)buf->proxy);
    free(buf);
}

static fdk_wl_pool *create_pool(int w, int h)
{
    size_t bufbytes = (size_t)w * 4u * (size_t)h;
    size_t size = bufbytes * 2;

    int fd = memfd_create("fdk-shm", MFD_CLOEXEC);
    if (fd < 0) {
        wl_fatal("wayland: memfd_create failed: %s", strerror(errno));
        return NULL;
    }
    if (ftruncate(fd, (off_t)size) != 0) {
        wl_fatal("wayland: ftruncate failed: %s", strerror(errno));
        close(fd);
        return NULL;
    }
    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        wl_fatal("wayland: mmap failed: %s", strerror(errno));
        close(fd);
        return NULL;
    }

    fdk_wl_pool *pool = calloc(1, sizeof(*pool));
    if (!pool) {
        munmap(mem, size);
        close(fd);
        wl_fatal("wayland: out of memory");
        return NULL;
    }
    pool->fd = fd;
    pool->mem = mem;
    pool->size = size;
    /* fdk__wl_proxy_marshal_constructor takes one vararg per signature argument,
     * including a dummy NULL for the new_id ('n') — verified against the
     * reference implementation with tools/wire_check2.py */
    pool->proxy = (struct wl_shm_pool *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.shm, WL_SHM_CREATE_POOL, &wl_shm_pool_interface,
        NULL, fd, (int32_t)size, NULL);
    if (!pool->proxy) {
        munmap(mem, size);
        close(fd);
        free(pool);
        wl_fatal("wayland: wl_shm.create_pool failed");
        return NULL;
    }
    return pool;
}

/* Create the double-buffer set; returns false on allocation failure. */
static bool create_buffers(wl_window *st, int w, int h)
{
    size_t bufbytes = (size_t)w * 4u * (size_t)h;
    for (int i = 0; i < 2; i++) {
        fdk_wl_buffer *buf = calloc(1, sizeof(*buf));
        if (!buf)
            goto fail;
        buf->proxy = (struct wl_buffer *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)st->pool->proxy, WL_SHM_POOL_CREATE_BUFFER,
            &wl_buffer_interface, NULL, (int32_t)(bufbytes * (size_t)i),
            (int32_t)w, (int32_t)h, (int32_t)(w * 4), WL_SHM_ARGB8888, NULL);
        if (!buf->proxy) {
            free(buf);
            goto fail;
        }
        fdk__wl_proxy_add_listener((struct wl_proxy *)buf->proxy,
                              (void (**)(void))&buffer_listener_impl, buf);
        st->bufs[i] = buf;
    }
    return true;
fail:
    wl_fatal("wayland: buffer creation failed");
    return false;
}

static void destroy_pool(fdk_wl_pool *pool)
{
    if (!pool)
        return;
    fdk__wl_proxy_marshal((struct wl_proxy *)pool->proxy, WL_SHM_POOL_DESTROY);
    fdk__wl_proxy_destroy((struct wl_proxy *)pool->proxy);
    munmap(pool->mem, pool->size);
    close(pool->fd);
    free(pool);
}

/* Retire or destroy a window's current buffers and pool. Busy buffers are
 * kept alive until their release event; their fdk_wl_buffer objects are
 * heap-owned and outlive the window if they must. */
static void retire_buffers(wl_window *st)
{
    for (int i = 0; i < 2; i++) {
        if (!st->bufs[i])
            continue;
        if (st->bufs[i]->busy) {
            st->bufs[i]->next = wl.retired;
            wl.retired = st->bufs[i];
            st->bufs[i]->retired = true; /* destroyed on release */
        } else
            destroy_buffer_now(st->bufs[i]);
        st->bufs[i] = NULL;
    }
    destroy_pool(st->pool);
    st->pool = NULL;
}

static bool ensure_pool(wl_window *st, int w, int h)
{
    retire_buffers(st);
    st->pool = create_pool(w, h);
    if (!st->pool)
        return false;
    return create_buffers(st, w, h);
}

/* ------------------------------------------------------------ xdg flow --- */

static void copy_retire(void);
static void fit_surface(fdk_window *win);
/* forward: the first configure sends the frame a present made before it */
static void wl_present_damage(fdk_window *win, const fdk_rect *rects, int n);
static void commit_kept(fdk_window *win, const fdk_rect *rects, int n);
#include "wayland_scale.inc"

static void apply_configure(fdk_window *win, uint32_t serial)
{
    wl_window *st = wl_state(win);

    /* ack before the next commit, per xdg_surface rules */
    fdk__wl_proxy_marshal((struct wl_proxy *)st->xdg_surface,
                     XDG_SURFACE_ACK_CONFIGURE, serial);

    if (st->pending_decoration) {
        win->csd = st->pending_decoration == ZXDG_DECORATION_MODE_CLIENT;
        st->pending_decoration = 0;
    }
    if (st->pending_w > 0)
        st->logical_w = st->pending_w;
    if (st->pending_h > 0)
        st->logical_h = st->pending_h;
    st->pending_w = st->pending_h = 0;

    fit_surface(win);
}

static void fit_surface(fdk_window *win)
{
    wl_window *st = wl_state(win);
    int nw = scaled_extent(st->logical_w, st->scale120);
    int nh = scaled_extent(st->logical_h, st->scale120);
    if (st->preferred)
        fdk__wl_proxy_marshal(st->viewport, 2, st->logical_w, st->logical_h);
    bool size_changed = (nw != win->canvas.w || nh != win->canvas.h);
    bool first = !st->configured;
    st->configured = true;

    /* a frame presented before the first configure was kept for this
     * moment; one queued against a frame in flight when the canvas is
     * resized is dropped: the canvas no longer holds it and the expose
     * asks for it again */
    bool deferred = first && st->frame_queued && !st->frame_cb;
    if (first || size_changed || !st->pool) {
        /* fdk__window_resized pushes FDK_EVENT_WINDOW_RESIZE itself when
         * the size actually changes */
        copy_retire();
        st->queued_n = 0;
        st->frame_queued = false;
        if (fdk__window_resized(win, nw, nh) != 0) {
            wl_fatal("wayland: canvas resize failed: %s", fdk_last_error());
            return;
        }
        if (!ensure_pool(st, nw, nh))
            return;
        if (deferred && !size_changed) {
            /* the whole canvas: the first commit carries it all, through
             * GL or the buffer pool as the window presents. A configure
             * that changes the size reallocates the canvas, which no
             * longer holds the frame: the expose asks for it again */
            fdk_rect all = { 0, 0, win->canvas.w, win->canvas.h };
            commit_kept(win, &all, 1);
        }
    }
    push_event(win, FDK_EVENT_WINDOW_EXPOSE);
}

static void xdg_surface_configure(void *data, struct xdg_surface *proxy,
                                  uint32_t serial)
{
    (void)proxy;
    apply_configure(data, serial);
}

static void toplevel_configure(void *data, struct xdg_toplevel *proxy,
                               int32_t width, int32_t height,
                               struct wl_array *states)
{
    (void)proxy;
    wl_window *st = wl_state(data);
    if (width > 0)
        st->pending_w = width;
    if (height > 0)
        st->pending_h = height;
    /* the state array (uint32 values) carries the maximized bit the
     * chrome's button paints from */
    unsigned flags = 0;
    if (states && states->data) {
        const uint32_t *p = (const uint32_t *)states->data;
        size_t n = states->size / sizeof(uint32_t);
        for (size_t i = 0; i < n; i++) {
            if (p[i]==1) flags|=FDK_STATE_MAXIMIZED;
            if (p[i]==2) flags|=FDK_STATE_FULLSCREEN;
            if (p[i]>=5 && p[i]<=8) flags|=FDK_STATE_TILED;
        }
    }
    fdk__state(data,FDK_STATE_MAXIMIZED|FDK_STATE_FULLSCREEN|FDK_STATE_TILED,flags);
}

/* The decoration mode belongs to the next surface configure. */
static void decoration_configure(void *data,
                                 struct zxdg_toplevel_decoration_v1 *proxy,
                                 uint32_t mode)
{
    (void)proxy;
    if (mode == ZXDG_DECORATION_MODE_CLIENT || mode == ZXDG_DECORATION_MODE_SERVER)
        wl_state(data)->pending_decoration = mode;
}

static void toplevel_close(void *data, struct xdg_toplevel *proxy)
{
    (void)proxy;
    /* should_close takes effect when the app pops the event (src/event.c),
     * so input queued ahead of the close is still delivered */
    push_event(data, FDK_EVENT_WINDOW_CLOSE);
}

static const struct xdg_surface_listener {
    void (*configure)(void *data, struct xdg_surface *proxy, uint32_t serial);
} xdg_surface_listener_impl = { xdg_surface_configure };

static const struct xdg_toplevel_listener {
    void (*configure)(void *data, struct xdg_toplevel *proxy, int32_t width,
                      int32_t height, struct wl_array *states);
    void (*close)(void *data, struct xdg_toplevel *proxy);
    void (*configure_bounds)(void *data, struct xdg_toplevel *proxy,
                             int32_t width, int32_t height);
    void (*wm_capabilities)(void *data, struct xdg_toplevel *proxy,
                            struct wl_array *caps);
} xdg_toplevel_listener_impl = { toplevel_configure, toplevel_close, NULL,
                                NULL };

static const struct zxdg_toplevel_decoration_v1_listener {
    void (*configure)(void *data, struct zxdg_toplevel_decoration_v1 *proxy,
                      uint32_t mode);
} decoration_listener_impl = { decoration_configure };

static void wm_base_ping(void *data, struct xdg_wm_base *proxy,
                         uint32_t serial)
{
    (void)data;
    fdk__wl_proxy_marshal((struct wl_proxy *)proxy, XDG_WM_BASE_PONG, serial);
}

static const struct xdg_wm_base_listener {
    void (*ping)(void *data, struct xdg_wm_base *proxy, uint32_t serial);
} wm_base_listener_impl = { wm_base_ping };

/* ------------------------------------------------------ frame callbacks --- */

static void frame_done(void *data, struct wl_callback *proxy, uint32_t time);

static void wl_present(fdk_window *win); /* forward: frame_done defers to it */
static void queue_damage(wl_window *st, const fdk_rect *rects, int n);
static void request_frame(fdk_window *win);
static void cancel_frame(fdk_window *win);
static void copy_retire(void);
static bool copy_enqueue(fdk_window *win, const fdk_color *pixels,
                         const fdk_rect *rects, int n, int buf_idx);
static void copy_retire_if_done(void);
static void commit_staged(fdk_window *win, int idx, const fdk_rect *rects,
                          int n);

static const struct wl_callback_listener {
    void (*done)(void *data, struct wl_callback *proxy, uint32_t time);
} callback_listener_impl = { frame_done };

/* B8: the occlusion inference. A frame callback that stays unanswered
 * for 750 ms means the compositor stopped presenting the surface (it
 * is hidden, minimized or fully covered). Checked from wl_pump so it
 * runs on every wait iteration; the 750 ms window keeps slow
 * compositors from tripping it. */
#define WL_OCCLUSION_US 750000
static int64_t wl_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
extern volatile int fdk__clip_cancel; /* src/clipboard_formats.c */

static void wl_check_occlusion(void)
{
    int64_t now = wl_us();
    for (fdk_window *w = fdk__window_list; w; w = w->next) {
        if (!w->backend)
            continue;
        wl_window *st = w->backend;
        if (st->frame_cb && st->frame_cb_us && !st->occluded
            && now - st->frame_cb_us > WL_OCCLUSION_US) {
            st->occluded = true;
            fdk__frameclock_occluded(w, true);
            fdk_event ev = { .type = FDK_EVENT_WINDOW_OCCLUSION,
                             .window = w };
            ev.as.occlusion.occluded = true;
            fdk__push_event(&ev);
        }
    }
}

static void frame_done(void *data, struct wl_callback *proxy, uint32_t time)
{
    (void)time;
    fdk_window *win = data;
    wl_window *st = wl_state(win);
    if (st->frame_cb == proxy) {
        st->frame_cb = NULL;
        st->frame_cb_us = 0;
        fdk__wl_proxy_destroy((struct wl_proxy *)proxy);
        /* the frame clock: this frame reached the screen at `time`
         * (the compositor's monotonic milliseconds) */
        fdk__frameclock_presented(win, time ? (int64_t)time * 1000 : 0);
        /* frames arriving again ends an occlusion */
        if (st->occluded) {
            st->occluded = false;
            fdk__frameclock_occluded(win, false);
            fdk_event ev = { .type = FDK_EVENT_WINDOW_OCCLUSION,
                             .window = win };
            ev.as.occlusion.occluded = false;
            fdk__push_event(&ev);
        }
    }
    /* a present made while this frame was still on its way goes out
     * once the whole batch of events is dispatched (flush_queued, from
     * wl_pump) or with the next present, never from here: a configure
     * may follow the callback in the same batch, and a frame committed
     * now would go out at the old size before the resize is applied */
}

/* ---------------------------------------------------------------- input --- */

static int normalize_button(uint32_t wl_button)
{
    if (wl_button == WL_BTN_LEFT)
        return FDK_BUTTON_LEFT;
    if (wl_button == WL_BTN_MIDDLE)
        return FDK_BUTTON_MIDDLE;
    if (wl_button == WL_BTN_RIGHT)
        return FDK_BUTTON_RIGHT;
    return (int)wl_button;
}

/* wl_fixed_t is a signed 24.8 integer over the wire */
static inline int fixed_to_int(int32_t v)
{
    return (v >= 0) ? (int)((v + 128) / 256) : -(int)((-v + 128) / 256);
}

static void wl_set_cursor(fdk_window *,fdk_cursor);
static void pointer_enter(void *data, struct wl_pointer *proxy,
                          uint32_t serial, struct wl_surface *surface,
                          int32_t sx, int32_t sy);
static void pointer_leave(void *data, struct wl_pointer *proxy,
                          uint32_t serial, struct wl_surface *surface);
static void pointer_motion(void *data, struct wl_pointer *proxy,
                           uint32_t time, int32_t sx, int32_t sy);
static void pointer_button(void *data, struct wl_pointer *proxy,
                           uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state);
static void wl_deco_start(fdk_window *win, fdk__deco_action act);

static void pointer_axis(void *data, struct wl_pointer *proxy,
                        uint32_t time, uint32_t axis, int32_t value)
{
    (void)data;
    (void)proxy;
    (void)time;
    if (!wl.ptr_focus || axis > 1 || !value) return;
    double delta = (double)value / (axis ? 2560.0 : -2560.0);
    fdk_event smooth = { .type = FDK_EVENT_SCROLL,
                         .window = wl.ptr_focus, .time = time,
                         .seat = (uint8_t)(uintptr_t)data };
    smooth.as.scroll.source = wl.scroll_source;
    if (axis) smooth.as.scroll.dx = (float)delta;
    else smooth.as.scroll.dy = (float)delta;
    fdk__push_event(&smooth);
    wl.axis_remainder[axis] += delta;
    int notches = (int)wl.axis_remainder[axis];
    wl.axis_remainder[axis] -= notches;
    if (!notches) return;
    fdk_event ev = { .type = FDK_EVENT_POINTER_WHEEL,
                     .window = wl.ptr_focus, .time = time,
                     .seat = (uint8_t)(uintptr_t)data };
    ev.as.wheel.smooth=wl.scroll_source==FDK_SCROLL_FINGER ||
                       wl.scroll_source==FDK_SCROLL_CONTINUOUS;
    if (axis == 0)
        ev.as.wheel.dy = notches;
    else
        ev.as.wheel.dx = notches;
    fdk__push_event(&ev);
}

static void pointer_axis_source(void *data, struct wl_pointer *proxy,
                                uint32_t source);
static void pointer_axis_stop(void *data, struct wl_pointer *proxy,
                              uint32_t time, uint32_t axis);

static void axis_frame(void *data,struct wl_pointer *pointer)
{
    (void)data; (void)pointer;
    wl.scroll_source=FDK_SCROLL_WHEEL;
}

static void axis_discrete(void *data,struct wl_pointer *pointer,uint32_t axis,int steps)
{
    (void)data; (void)pointer; (void)axis; (void)steps;
}

static const struct wl_pointer_listener {
    void (*enter)(void *data, struct wl_pointer *proxy, uint32_t serial,
                  struct wl_surface *surface, int32_t sx, int32_t sy);
    void (*leave)(void *data, struct wl_pointer *proxy, uint32_t serial,
                  struct wl_surface *surface);
    void (*motion)(void *data, struct wl_pointer *proxy, uint32_t time,
                   int32_t sx, int32_t sy);
    void (*button)(void *data, struct wl_pointer *proxy, uint32_t serial,
                   uint32_t time, uint32_t button, uint32_t state);
    void (*axis)(void *data, struct wl_pointer *proxy, uint32_t time,
                 uint32_t axis, int32_t value);
    void (*frame)(void *data, struct wl_pointer *proxy);
    void (*axis_source)(void *data, struct wl_pointer *proxy,
                        uint32_t source);
    void (*axis_stop)(void *data, struct wl_pointer *proxy, uint32_t time,
                      uint32_t axis);
    void (*axis_discrete)(void *data, struct wl_pointer *proxy,
                          uint32_t axis, int32_t discrete);
} pointer_listener_impl = {
    pointer_enter, pointer_leave, pointer_motion, pointer_button,
    pointer_axis, axis_frame, pointer_axis_source, pointer_axis_stop, axis_discrete,
};

/* B11: the axis_source names what produced the axis events of this
 * frame — the wheel, a touchpad finger, a fling, a tilt switch */
static void pointer_axis_source(void *data, struct wl_pointer *proxy,
                                uint32_t source)
{
    (void)data;
    (void)proxy;
    if (source > 3)
        return;
    wl.scroll_source = (uint8_t)source;
}

/* the axis_stop ends a smooth-scroll sequence: surface it so apps
 * can finish their momentum handling (X11 has no equivalent — a
 * wheel notch is complete the moment it arrives) */
static void pointer_axis_stop(void *data, struct wl_pointer *proxy,
                              uint32_t time, uint32_t axis)
{
    (void)proxy;
    if (axis > 1 || !wl.ptr_focus)
        return;
    fdk_event ev = { .type = FDK_EVENT_SCROLL, .window = wl.ptr_focus,
                     .time = time,
                     .seat = (uint8_t)(uintptr_t)data };
    ev.as.scroll.stopped = 1;
    ev.as.scroll.source = wl.scroll_source;
    fdk__push_event(&ev);
}

static void pointer_enter(void *data, struct wl_pointer *proxy,
                          uint32_t serial, struct wl_surface *surface,
                          int32_t sx, int32_t sy)
{
    (void)data;
    (void)proxy;
    wl.last_serial = serial;
    fdk_window *win = surface ? fdk__wl_proxy_get_user_data((struct wl_proxy *)surface) : NULL;
    memset(wl.axis_remainder, 0, sizeof wl.axis_remainder);
    wl.ptr_focus = win;
    wl.cursor_current=(fdk_cursor)-1;
    if (win && win->cursor_frames) wl_set_cursor(win,FDK_CURSOR_DEFAULT);
    if (win) {
        double s = fdk_window_scale(win);
        wl.ptr_x = (int)(sx / 256.0 * s);
        wl.ptr_y = (int)(sy / 256.0 * s);
        fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION, .window = win,
                         .serial = serial,
                         .seat = (uint8_t)(uintptr_t)data };
        ev.as.motion.x = wl.ptr_x;
        ev.as.motion.y = wl.ptr_y;
        fdk__push_event(&ev);
        /* D1: the public enter event alongside the first motion */
        fdk_event en = { .type = FDK_EVENT_POINTER_ENTER, .window = win,
                         .serial = serial,
                         .seat = (uint8_t)(uintptr_t)data };
        en.as.motion.x = wl.ptr_x;
        en.as.motion.y = wl.ptr_y;
        fdk__push_event(&en);
    }
}

static void pointer_leave(void *data, struct wl_pointer *proxy,
                          uint32_t serial, struct wl_surface *surface)
{
    (void)data;
    (void)proxy;
    (void)serial;
    (void)surface;
    if (wl.ptr_focus) {
        fdk_event ev = { .type = FDK_EVENT_POINTER_LEAVE,
                          .window = wl.ptr_focus };
        fdk__push_event(&ev);
        fdk__deco_leave(wl.ptr_focus); /* chrome hover states reset */
    }
    wl.ptr_focus = NULL;
}

static void pointer_motion(void *data, struct wl_pointer *proxy,
                           uint32_t time, int32_t sx, int32_t sy)
{
    (void)data;
    (void)proxy;
    (void)time;
    if (wl.ptr_focus) {
        double s = fdk_window_scale(wl.ptr_focus);
        wl.ptr_x = (int)(sx / 256.0 * s);
        wl.ptr_y = (int)(sy / 256.0 * s);
        /* the chrome takes its motions first (hover states, cursors,
         * the title-bar drag threshold) */
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_motion(wl.ptr_focus, wl.ptr_x, wl.ptr_y, &act)) {
            if (act != FDK__DECO_ACT_NONE)
                wl_deco_start(wl.ptr_focus, act);
            return;
        }
        fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION,
                         .window = wl.ptr_focus, .time = time,
                         .seat = (uint8_t)(uintptr_t)data };
        ev.as.motion.x = wl.ptr_x;
        ev.as.motion.y = wl.ptr_y;
        fdk__push_event(&ev);
    }
}

static bool wl_dnd_maybe_drop(void)
{
    if (!wl.drag_offer || wl.drag_offer_n_mimes == 0)
        return false;
    /* read the first mime the widget under the pointer accepts */
    if (!wl.drag_focus)
        return false;
    fdk_widget *hit = fdk__widget_at(wl.drag_focus, wl.drag_x, wl.drag_y);
    if (!hit)
        return false;
    for (int i = 0; i < wl.drag_offer_n_mimes; i++) {
        if (!fdk__dnd_accepts(hit, wl.drag_offer_mimes[i])) {
            /* also accept through the explicit app mimes */
            continue;
        }
        int fds[2];
        if (pipe(fds) != 0)
            return false;
        int fl = fcntl(fds[0], F_GETFL);
        fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_offer,
                         DATA_OFFER_RECEIVE, wl.drag_offer_mimes[i],
                         fds[1]);
        wl__flush_requests();
        close(fds[1]);
        uint64_t deadline = fdk_time_ms() + 1000;
        size_t cap = 4096, len = 0;
        unsigned char *buf = malloc(cap);
        if (!buf) {
            close(fds[0]);
            return false;
        }
        for (;;) {
            struct pollfd p = { .fd = fds[0], .events = POLLIN };
            uint64_t now = fdk_time_ms();
            if (now >= deadline)
                break;
            int rc = poll(&p, 1, (int)(deadline - now));
            if (rc <= 0)
                break;
            if (p.revents & POLLIN) {
                if (len + 4096 > cap) {
                    cap *= 2;
                    unsigned char *grown = realloc(buf, cap);
                    if (!grown) {
                        free(buf);
                        close(fds[0]);
                        return false;
                    }
                    buf = grown;
                }
                ssize_t n = read(fds[0], buf + len, cap - len);
                if (n > 0)
                    len += (size_t)n;
                else if (n == 0)
                    break;
                else if (errno != EAGAIN)
                    break;
            }
            if (p.revents & (POLLHUP | POLLERR)) {
                if (!(p.revents & POLLIN))
                    break;
            }
        }
        close(fds[0]);
        if (len) {
            fdk__dnd_set_last_action(wl.drag_offer_action);
            fdk__dnd_deliver(hit, wl.drag_offer_mimes[i], buf, len,
                             wl.drag_x, wl.drag_y);
            free(buf);
            /* retire the offer: the drop consumed it */
            fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_offer,
                             DATA_OFFER_DESTROY);
            fdk__wl_proxy_destroy((struct wl_proxy *)wl.drag_offer);
            wl.drag_offer = NULL;

            wl.drag_offer_n_mimes = 0;
            return true;
        }
        free(buf);
    }
    return false;
}

static void pointer_button(void *data, struct wl_pointer *proxy,
                           uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state)
{
    (void)data;
    (void)proxy;
    (void)time;
    wl.last_serial = serial;
    if (wl.ptr_focus) {
        /* the chrome takes its buttons first */
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_pointer(wl.ptr_focus, wl.ptr_x, wl.ptr_y,
                              state == 1, normalize_button(button), &act)) {
            if (act != FDK__DECO_ACT_NONE)
                wl_deco_start(wl.ptr_focus, act);
            return;
        }
        fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON,
                         .window = wl.ptr_focus, .time = time,
                         .serial = serial,
                         .seat = (uint8_t)(uintptr_t)data };
        ev.as.button.button = normalize_button(button);
        ev.as.button.down = (state == 1);
        ev.as.button.x = wl.ptr_x; /* last known position */
        ev.as.button.y = wl.ptr_y;
        fdk__push_event(&ev);
    }
}

/* ------------------------------------------------------------- keyboard --- */
/* wl_keyboard.key delivers raw Linux evdev keycodes (the +8 offset is an
 * xkb convention applied client-side, not on the wire). Keysyms come from
 * the compositor-delivered XKB keymap, parsed by the built-in compiler in
 * src/keymap.c; the built-in base US table is the fallback when a
 * compositor ships no keymap. */

static struct {
    fdk_keymap *map;       /* parsed wl_keyboard.keymap text or NULL */
    uint32_t depressed, latched, locked; /* last modifiers event */
    uint32_t group, repeating, interval, delay;
    uint64_t due;
    fdk_compose *compose;
    bool tried_compose;
} wl_kbd;

static void keyboard_reset(void)
{
    wl_kbd.due = 0;
    fdk_compose_close(wl_kbd.compose);
    wl_kbd.compose = NULL;
    wl_kbd.tried_compose = false;
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *proxy,
                                 int32_t rate, int32_t delay)
{
    (void)data;
    (void)proxy;
    wl_kbd.due = 0;
    wl_kbd.interval = rate > 0 ? (rate > 1000 ? 1 : 1000 / rate) : 0;
    wl_kbd.delay = delay > 0 ? (unsigned)delay : 0;
}

/* built-in base US table — the fallback for compositors that deliver no
 * keymap (rare, but must not leave the keyboard dead) */
typedef struct {
    uint16_t code;
    uint32_t sym;
    uint32_t cp;
} wl_key_entry;

static const wl_key_entry wl_keys[] = {
    { 1, FDK_KEY_ESCAPE, 0 },        { 2, FDK_KEY_NONE, '1' },
    { 3, FDK_KEY_NONE, '2' },        { 4, FDK_KEY_NONE, '3' },
    { 5, FDK_KEY_NONE, '4' },        { 6, FDK_KEY_NONE, '5' },
    { 7, FDK_KEY_NONE, '6' },        { 8, FDK_KEY_NONE, '7' },
    { 9, FDK_KEY_NONE, '8' },        { 10, FDK_KEY_NONE, '9' },
    { 11, FDK_KEY_NONE, '0' },      { 12, FDK_KEY_NONE, '-' },
    { 13, FDK_KEY_NONE, '=' },      { 14, FDK_KEY_BACKSPACE, 0 },
    { 15, FDK_KEY_TAB, 0 },         { 16, FDK_KEY_NONE, 'q' },
    { 17, FDK_KEY_NONE, 'w' },      { 18, FDK_KEY_NONE, 'e' },
    { 19, FDK_KEY_NONE, 'r' },      { 20, FDK_KEY_NONE, 't' },
    { 21, FDK_KEY_NONE, 'y' },      { 22, FDK_KEY_NONE, 'u' },
    { 23, FDK_KEY_NONE, 'i' },      { 24, FDK_KEY_NONE, 'o' },
    { 25, FDK_KEY_NONE, 'p' },      { 26, FDK_KEY_NONE, '[' },
    { 27, FDK_KEY_NONE, ']' },      { 28, FDK_KEY_ENTER, 0 },
    { 30, FDK_KEY_NONE, 'a' },      { 31, FDK_KEY_NONE, 's' },
    { 32, FDK_KEY_NONE, 'd' },      { 33, FDK_KEY_NONE, 'f' },
    { 34, FDK_KEY_NONE, 'g' },      { 35, FDK_KEY_NONE, 'h' },
    { 36, FDK_KEY_NONE, 'j' },      { 37, FDK_KEY_NONE, 'k' },
    { 38, FDK_KEY_NONE, 'l' },      { 39, FDK_KEY_NONE, ';' },
    { 40, FDK_KEY_NONE, '\'' },     { 41, FDK_KEY_NONE, '`' },
    { 43, FDK_KEY_NONE, '\\' },     { 44, FDK_KEY_NONE, 'z' },
    { 45, FDK_KEY_NONE, 'x' },      { 46, FDK_KEY_NONE, 'c' },
    { 47, FDK_KEY_NONE, 'v' },      { 48, FDK_KEY_NONE, 'b' },
    { 49, FDK_KEY_NONE, 'n' },      { 50, FDK_KEY_NONE, 'm' },
    { 51, FDK_KEY_NONE, ',' },      { 52, FDK_KEY_NONE, '.' },
    { 53, FDK_KEY_NONE, '/' },      { 57, FDK_KEY_SPACE, ' ' },
    { 59, FDK_KEY_F1, 0 },          { 60, FDK_KEY_F2, 0 },
    { 61, FDK_KEY_F3, 0 },          { 62, FDK_KEY_F4, 0 },
    { 63, FDK_KEY_F5, 0 },          { 64, FDK_KEY_F6, 0 },
    { 65, FDK_KEY_F7, 0 },          { 66, FDK_KEY_F8, 0 },
    { 67, FDK_KEY_F9, 0 },          { 68, FDK_KEY_F10, 0 },
    { 87, FDK_KEY_F11, 0 },         { 88, FDK_KEY_F12, 0 },
    { 102, FDK_KEY_HOME, 0 },       { 103, FDK_KEY_UP, 0 },
    { 104, FDK_KEY_PAGE_UP, 0 },    { 105, FDK_KEY_LEFT, 0 },
    { 106, FDK_KEY_RIGHT, 0 },      { 107, FDK_KEY_END, 0 },
    { 108, FDK_KEY_DOWN, 0 },       { 109, FDK_KEY_PAGE_DOWN, 0 },
    { 110, FDK_KEY_DELETE, 0 },
};



static void keyboard_keymap(void *data, struct wl_keyboard *proxy,
                            uint32_t format, int32_t fd, uint32_t size)
{
    (void)data;
    (void)proxy;
    if (fd < 0)
        return;
    keyboard_reset();
    if (format == 1 && size > 0 && size < 32u * 1024u * 1024u) {
        void *mem = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (mem != MAP_FAILED) {
            fdk_keymap *km = fdk__keymap_parse((const char *)mem, size);
            if (km) {
                fdk__keymap_free(wl_kbd.map);
                wl_kbd.map = km;
            }
            munmap(mem, size);
        }
    }
    close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *proxy,
                           uint32_t serial, struct wl_surface *surface,
                           struct wl_array *keys)
{
    (void)data;
    (void)proxy;
    (void)keys;
    wl.last_serial = serial;
    wl.kbd_focus = surface ? fdk__wl_proxy_get_user_data((struct wl_proxy *)surface) : NULL;
    if (wl.kbd_focus) {
        fdk_event ev = { .type = FDK_EVENT_WINDOW_FOCUS_IN,
                          .window = wl.kbd_focus };
        fdk__push_event(&ev);
    }
}

static void keyboard_leave(void *data, struct wl_keyboard *proxy,
                           uint32_t serial, struct wl_surface *surface)
{
    (void)data;
    (void)proxy;
    (void)serial;
    (void)surface;
    if (wl.kbd_focus) {
        fdk_event ev = { .type = FDK_EVENT_WINDOW_FOCUS_OUT,
                          .window = wl.kbd_focus };
        fdk__push_event(&ev);
    }
    keyboard_reset();
    wl.kbd_focus = NULL;
}

static void keyboard_key(void *data, struct wl_keyboard *proxy,
                         uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t state)
{
    (void)data;
    (void)proxy;
    (void)time;
    wl.last_serial = serial;
    if (!wl.kbd_focus)
        return;

    unsigned mods = wl_kbd.depressed | wl_kbd.latched | wl_kbd.locked;
    uint32_t keysym = fdk__keymap_group(wl_kbd.map, key, mods, wl_kbd.group);
    if (!state && key == wl_kbd.repeating)
        wl_kbd.due = 0;
    if (state == 1 && wl_kbd.interval && fdk__keymap_repeats(wl_kbd.map, key, keysym)) {
        wl_kbd.repeating = key;
        wl_kbd.due = fdk_time_ms() + wl_kbd.delay;
    }

    fdk_event ev = { .type = FDK_EVENT_KEY, .window = wl.kbd_focus,
                     .time = time, .serial = serial,
                     .seat = (uint8_t)(uintptr_t)data };
    ev.as.key.down = state != 0;
    ev.as.key.repeat = state == 2;
    ev.as.key.mods = (mods & 1 ? FDK_MOD_SHIFT : 0) |
                     (mods & 4 ? FDK_MOD_CTRL : 0) |
                     (mods & 8 ? FDK_MOD_ALT : 0) |
                     (mods & 64 ? FDK_MOD_LOGO : 0);
    if (wl_kbd.map) {
        ev.as.key.sym = fdk__keysym_key(keysym);
        ev.as.key.codepoint = fdk__keysym_unicode(keysym);
        if (state && keysym && !(keysym >= 0xffe1 && keysym <= 0xffee)) {
            if (!wl_kbd.tried_compose && (keysym == 0xff20 ||
                                          (keysym >= 0xfe50 && keysym <= 0xfe93))) {
                wl_kbd.compose = fdk_compose_open(fdk__keymap_resolve);
                wl_kbd.tried_compose = true;
            }
            char result[8];
            int cr = fdk_compose_feed(wl_kbd.compose, keysym, result, sizeof result);
            if (cr == FDK_COMPOSE_PARTIAL) return;
            if (cr == FDK_COMPOSE_RESULT) {
                size_t pos = 0;
                ev.as.key.codepoint = fdk_utf8_next(result, &pos);
            }
        }
    } else {
        /* no keymap: built-in base US table */
        for (size_t i = 0; i < sizeof(wl_keys) / sizeof(wl_keys[0]); i++) {
            if (wl_keys[i].code == key) {
                ev.as.key.sym = wl_keys[i].sym;
                ev.as.key.codepoint = wl_keys[i].cp;
                break;
            }
        }
    }
    fdk__push_event(&ev);
}

static void keyboard_modifiers(void *data, struct wl_keyboard *proxy,
                               uint32_t serial, uint32_t mods_depressed,
                               uint32_t mods_latched, uint32_t mods_locked,
                               uint32_t group)
{
    (void)data;
    (void)proxy;
    (void)serial;
    wl_kbd.group = group;
    wl_kbd.depressed = mods_depressed;
    wl_kbd.latched = mods_latched;
    wl_kbd.locked = mods_locked;
}

static const struct wl_keyboard_listener {
    void (*keymap)(void *data, struct wl_keyboard *proxy, uint32_t format,
                   int32_t fd, uint32_t size);
    void (*enter)(void *data, struct wl_keyboard *proxy, uint32_t serial,
                  struct wl_surface *surface, struct wl_array *keys);
    void (*leave)(void *data, struct wl_keyboard *proxy, uint32_t serial,
                  struct wl_surface *surface);
    void (*key)(void *data, struct wl_keyboard *proxy, uint32_t serial,
                uint32_t time, uint32_t key, uint32_t state);
    void (*modifiers)(void *data, struct wl_keyboard *proxy, uint32_t serial,
                      uint32_t mods_depressed, uint32_t mods_latched,
                      uint32_t mods_locked, uint32_t group);
    void (*repeat_info)(void *data, struct wl_keyboard *proxy, int32_t rate,
                        int32_t delay);
} keyboard_listener_impl = { keyboard_keymap,    keyboard_enter,
                             keyboard_leave,     keyboard_key,
                             keyboard_modifiers, keyboard_repeat_info };

/* ----------------------------------------------------------------- seat --- */

#include "wayland_input.inc"

static void seat_capabilities(void *data, struct wl_seat *proxy,
                              uint32_t caps)
{
    int idx = (int)(intptr_t)data;
    if (idx > 0) {
        /* later seats: their own pointer/keyboard proxies so their
         * events carry the seat; the shared focus state stays with
         * the last seat that acted (the documented single-pointer
         * model) */
        if ((caps & 1u) && !wl.seat_pointer[idx]) {
            wl.seat_pointer[idx] = fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)proxy, WL_SEAT_GET_POINTER,
                &wl_pointer_interface, NULL);
            if (wl.seat_pointer[idx])
                fdk__wl_proxy_add_listener(wl.seat_pointer[idx],
                                  (void (**)(void))&pointer_listener_impl,
                                  (void *)(intptr_t)idx);
        }
        if ((caps & 2u) && !wl.seat_keyboard[idx]) {
            wl.seat_keyboard[idx] = fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)proxy, WL_SEAT_GET_KEYBOARD,
                &wl_keyboard_interface, NULL);
            if (wl.seat_keyboard[idx])
                fdk__wl_proxy_add_listener(wl.seat_keyboard[idx],
                                  (void (**)(void))&keyboard_listener_impl,
                                  (void *)(intptr_t)idx);
        }
        return;
    }
    if ((caps & 4u) && !wl.touch) {
        wl.touch = fdk__wl_proxy_marshal_constructor((struct wl_proxy *)proxy,
                                                    2, &wl_touch_interface, NULL);
        if (wl.touch) fdk__wl_proxy_add_listener(wl.touch, touch_listener, NULL);
    } else if (!(caps & 4u) && wl.touch) {
        touch_cancel(NULL,wl.touch);
        fdk__wl_proxy_destroy(wl.touch);
        wl.touch = NULL;
    }
    if ((caps & 1u) && !wl.pointer) {
        wl.pointer = (struct wl_pointer *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)proxy, WL_SEAT_GET_POINTER,
            &wl_pointer_interface, NULL);
        if (wl.pointer)
            fdk__wl_proxy_add_listener((struct wl_proxy *)wl.pointer,
                                  (void (**)(void))&pointer_listener_impl,
                                  (void *)(intptr_t)0);
    }
    if (!(caps & 2u) && wl.keyboard) {
        keyboard_reset();
        wl.kbd_focus = NULL;
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.keyboard);
        wl.keyboard = NULL;
    }
    if ((caps & 2u) && !wl.keyboard) {
        wl.keyboard = (struct wl_keyboard *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)proxy, WL_SEAT_GET_KEYBOARD,
            &wl_keyboard_interface, NULL);
        if (wl.keyboard)
            fdk__wl_proxy_add_listener((struct wl_proxy *)wl.keyboard,
                                  (void (**)(void))&keyboard_listener_impl,
                                  (void *)(intptr_t)0);
    }
}

static void seat_name(void *data, struct wl_seat *proxy, const char *name)
{
    (void)data;
    (void)proxy;
    (void)name;
}

static const struct wl_seat_listener {
    void (*capabilities)(void *data, struct wl_seat *proxy, uint32_t caps);
    void (*name)(void *data, struct wl_seat *proxy, const char *name);
} seat_listener_impl = { seat_capabilities, seat_name };

/* -------------------------------------------------------------- registry --- */

#include "wayland_desktop.inc"

#include "wayland_color.inc"

static int output_slot(struct wl_output *proxy)
{
    for (int i = 0; i < wl.n_outputs; i++)
        if (wl.outputs[i].proxy == proxy)
            return i;
    /* a new proxy: keep it (max 8) */
    if (wl.n_outputs < 8) {
        wl.outputs[wl.n_outputs].proxy = proxy;
        wl.outputs[wl.n_outputs].scale = 1;
        return wl.n_outputs++;
    }
    return -1;
}

static void output_scale(void *data, struct wl_output *proxy,
                          int32_t scale)
{
    (void)data;
    int slot = output_slot(proxy);
    if (slot < 0 || scale <= 0 || scale > 4) return;
    wl.outputs[slot].scale = scale;
    for (fdk_window *win = fdk__window_list; win; win = win->next)
        update_scale(win);
}

/* geometry carries the output's sub-pixel order (the text antialiasing
 * follows it); mode/done carry no state FDK uses, but every event must
 * have a listener: libwayland aborts on a NULL one */
static void output_geometry(void *data, struct wl_output *proxy,
                            int32_t x, int32_t y, int32_t pw, int32_t ph,
                            int32_t subpixel, const char *make,
                            const char *model, int32_t transform)
{
    (void)data; (void)proxy; (void)make; (void)model; (void)transform;
    (void)pw; (void)ph;
    wl.output_subpixel = subpixel;
    int slot = output_slot(proxy);
    if (slot >= 0) {
        wl.outputs[slot].x = x;
        wl.outputs[slot].y = y;
    }
}

static void output_mode(void *data, struct wl_output *proxy,
                        uint32_t flags, int32_t w, int32_t h,
                        int32_t refresh)
{
    (void)data; (void)proxy; (void)refresh;
    /* the current mode (the first with the CURSOR flag, else any) */
    int slot = output_slot(proxy);
    if (slot >= 0 && (flags & 2 /* WL_OUTPUT_MODE_CURRENT */) == 0)
        return;
    if (slot >= 0) {
        wl.outputs[slot].w = w;
        wl.outputs[slot].h = h;
    }
}

static void output_done(void *data, struct wl_output *proxy)
{
    (void)data; (void)proxy;
    if (fdk__window_list) push_event(NULL,FDK_EVENT_MONITORS_CHANGED);
}

static const struct wl_output_listener {
    void (*geometry)(void *data, struct wl_output *proxy, int32_t x,
                     int32_t y, int32_t pw, int32_t ph, int32_t subpixel,
                     const char *make, const char *model, int32_t transform);
    void (*mode)(void *data, struct wl_output *proxy, uint32_t flags,
                 int32_t w, int32_t h, int32_t refresh);
    void (*done)(void *data, struct wl_output *proxy);
    void (*scale)(void *data, struct wl_output *proxy, int32_t factor);
} wl_output_listener_impl = {
    output_geometry, output_mode, output_done, output_scale
};

static void registry_global(void *data, struct wl_registry *proxy,
                            uint32_t name, const char *interface,
                            uint32_t version)
{
    (void)data;
    (void)proxy;
    if (strcmp(interface, "wl_compositor") == 0 && !wl.compositor) {
        wl.compositor = (struct wl_compositor *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &wl_compositor_interface, name, "wl_compositor",
            version < 4 ? version : 4, NULL);
        wl.have_compositor = !!wl.compositor;
    } else if (strcmp(interface, "wl_shm") == 0 && !wl.shm) {
        wl.shm = (struct wl_shm *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &wl_shm_interface, name, "wl_shm", 1u, NULL);
        wl.have_shm = !!wl.shm;
    } else if (strcmp(interface, "xdg_wm_base") == 0 && !wl.wm_base) {
        wl.wm_base = (struct xdg_wm_base *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &xdg_wm_base_interface, name, "xdg_wm_base", version < 2 ? version : 2u, NULL);
        wl.have_wm_base = !!wl.wm_base;
        if (wl.wm_base)
            fdk__wl_proxy_add_listener((struct wl_proxy *)wl.wm_base,
                                  (void (**)(void))&wm_base_listener_impl,
                                  NULL);
    } else if (strcmp(interface, "wl_data_device_manager") == 0 && !wl.ddm) {
        wl.ddm = (struct wl_data_device_manager *)
            fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.registry,
                                        WL_REGISTRY_BIND,
                                        &wl_data_device_manager_interface,
                                        name, "wl_data_device_manager", 1u,
                                        NULL);
    } else if (!strcmp(interface,"wp_color_manager_v1") && !wl.color_manager) {
        color_manager_bind(name);
        for (int i = 0; i < wl.n_outputs; i++)
            color_output_attach(i);
    } else if (!strcmp(interface,"wp_fractional_scale_manager_v1") && !wl.scale_manager) {
        wl.scale_manager = fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.registry,
            WL_REGISTRY_BIND,&scale_manager_iface,name,interface,1u,NULL);
    } else if (!strcmp(interface,"wp_viewporter") && !wl.viewporter) {
        wl.viewporter = fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.registry,
            WL_REGISTRY_BIND,&viewporter_iface,name,interface,1u,NULL);
    } else if (!strcmp(interface,effects_iface.name) && !wl.effects) {
        wl.effects=fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.registry,
                          WL_REGISTRY_BIND,&effects_iface,name,interface,1u,NULL);
        wl.effects_name=name;
        if (wl.effects)
            fdk__wl_proxy_add_listener(wl.effects,(void (**)(void))effects_listener,NULL);
    } else if (!strcmp(interface,"wl_output") && wl.n_outputs < 8) {
        struct wl_output *out = (struct wl_output *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &wl_output_interface, name, interface, version < 2 ? version : 2u, NULL);
        if (out) {
            if (!wl.output) wl.output = out;
            int slot = output_slot(out);
            if (slot >= 0) {
                wl.outputs[slot].name = name;
                color_output_attach(slot);
            }
            fdk__wl_proxy_add_listener((struct wl_proxy *)out,
                                      (void (**)(void))&wl_output_listener_impl,NULL);
        }
    } else if (strcmp(interface, "xdg_toplevel_icon_manager_v1") == 0
               && !wl.icon_mgr) {
        icon_types_fixup();
        wl.icon_mgr = (struct xdg_toplevel_icon_manager_v1 *)
            fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
                &xdg_toplevel_icon_manager_v1_interface, name,
                "xdg_toplevel_icon_manager_v1", 1u, NULL);
    } else if (strcmp(interface, "zxdg_decoration_manager_v1") == 0
               && !wl.deco_mgr) {
        wl.deco_mgr = (struct zxdg_decoration_manager_v1 *)
            fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.registry,
                                        WL_REGISTRY_BIND,
                                        &zxdg_decoration_manager_v1_interface,
                                        name, "zxdg_decoration_manager_v1",
                                        1u, NULL);
    } else if (strcmp(interface, "zwp_text_input_manager_v3") == 0
               && !wl.ti_manager) {
        wl.ti_manager = (struct zwp_text_input_manager_v3 *)
            fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
                &zwp_text_input_manager_v3_interface, name,
                "zwp_text_input_manager_v3", 1u, NULL);
    } else if (strcmp(interface, "xdg_activation_v1") == 0) {
        /* remembered, bound on the first activate: clients that never
         * activate never own the proxy */
        wl.activation_name = name;
    } else if (strcmp(interface,
                      "zwp_primary_selection_device_manager_v1") == 0 &&
               !wl.primary_mgr) {
        wl.primary_mgr = (struct
            zwp_primary_selection_device_manager_v1 *)
            fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
                &zwp_primary_selection_device_manager_v1_interface, name,
                "zwp_primary_selection_device_manager_v1", 1u, NULL);
    } else if (strcmp(interface,
                      "zwp_primary_selection_device_manager_v1") == 0 &&
               !wl.primary_mgr) {
        wl.primary_mgr = (struct
            zwp_primary_selection_device_manager_v1 *)
            fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
                &zwp_primary_selection_device_manager_v1_interface, name,
                "zwp_primary_selection_device_manager_v1", 1u, NULL);
    } else if (!strcmp(interface,"zwp_tablet_manager_v2") && !wl.tablet_manager) {
        wl.tablet_manager = fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &zwp_tablet_manager_v2_interface, name, interface, 1u, NULL);
    } else if (strcmp(interface,
                      "zwp_relative_pointer_manager_v1") == 0
               && !wl.relative_mgr) {
        wl.relative_mgr = fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &zwp_relative_pointer_manager_v1_interface, name,
            "zwp_relative_pointer_manager_v1", 1u, NULL);
    } else if (strcmp(interface,
                      "zwp_pointer_constraints_v1") == 0
               && !wl.constraint_mgr) {
        wl.constraint_mgr = fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &zwp_pointer_constraints_v1_interface, name,
            "zwp_pointer_constraints_v1", 1u, NULL);
    } else if (strcmp(interface, "wl_seat") == 0 && wl.n_seats < 4) {
        int idx = wl.n_seats++;
        struct wl_seat *seat = (struct wl_seat *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &wl_seat_interface, name, "wl_seat", version < 5 ? version : 5u, NULL);
        wl.seats[idx] = seat;
        if (!idx) {
            wl.seat = seat;
            wl.have_seat = !!seat;
        }
        if (seat)
            fdk__wl_proxy_add_listener((struct wl_proxy *)seat,
                                  (void (**)(void))&seat_listener_impl,
                                  (void *)(intptr_t)idx);
    }
}

/* ---------------------------------------------------------- text input --- */

static void ti_preedit_string(void *data, struct zwp_text_input_v3 *proxy,
                              const char *text, int32_t cb, int32_t ce)
{
    (void)data;
    (void)proxy;
    (void)cb;
    (void)ce;
    fdk_event e = { .type = FDK_EVENT_IME, .window = wl.ime_win };
    e.as.ime.kind = FDK_IME_PREEDIT;
    snprintf(e.as.ime.utf8, sizeof e.as.ime.utf8, "%s", text ? text : "");
    fdk__push_event(&e);
}

static void ti_commit_string(void *data, struct zwp_text_input_v3 *proxy,
                             const char *text)
{
    (void)data;
    (void)proxy;
    fdk_event e = { .type = FDK_EVENT_IME, .window = wl.ime_win };
    e.as.ime.kind = FDK_IME_COMMIT;
    snprintf(e.as.ime.utf8, sizeof e.as.ime.utf8, "%s", text ? text : "");
    fdk__push_event(&e);
}

static void ti_ignore(void *data, struct zwp_text_input_v3 *proxy)
{
    (void)data;
    (void)proxy;
}

static void ti_delete_surrounding(void *data,
                                  struct zwp_text_input_v3 *proxy,
                                  uint32_t before, uint32_t after)
{
    (void)data;
    (void)proxy;
    fdk_event e = { .type = FDK_EVENT_IME, .window = wl.ime_win };
    e.as.ime.kind = FDK_IME_DELETE;
    e.as.ime.before = before;
    e.as.ime.after = after;
    fdk__push_event(&e);
}

static const struct zwp_text_input_v3_listener {
    void (*enter)(void *, struct zwp_text_input_v3 *);
    void (*leave)(void *, struct zwp_text_input_v3 *);
    void (*preedit_string)(void *, struct zwp_text_input_v3 *, const char *,
                           int32_t, int32_t);
    void (*commit_string)(void *, struct zwp_text_input_v3 *, const char *);
    void (*delete_surrounding_text)(void *, struct zwp_text_input_v3 *,
                                    uint32_t, uint32_t);
    void (*done)(void *, struct zwp_text_input_v3 *);
} ti_listener_impl = { ti_ignore,   ti_ignore,  ti_preedit_string,
                       ti_commit_string, ti_delete_surrounding,
                       ti_ignore };

/* the wayland ime hook (event.c dispatches fdk__ime_notify here):
 * turns the zwp_text_input_v3 machinery on for the focused entry */
/* the latest input-method state (mirrors event.c's, gated for
 * privacy there) for the text-input batch */
static struct {
    fdk_ime_purpose purpose;
    char text[256];
    unsigned cursor, anchor;
} wl_ime_state = { FDK_IME_NORMAL, "", 0, 0 };

/* event.c calls this whenever the purpose or the surrounding text
 * changes (and from the enable path): one batch — content type,
 * surrounding text, commit — the zwp_text_input_v3 flow */
void fdk__wl_ime_update(fdk_ime_purpose purpose, const char *text,
                        unsigned cursor, unsigned anchor)
{
    wl_ime_state.purpose = purpose;
    if (text != wl_ime_state.text)
        snprintf(wl_ime_state.text,sizeof wl_ime_state.text,"%s",text ? text : "");
    wl_ime_state.cursor = cursor;
    wl_ime_state.anchor = anchor;
    if (!wl.text_input || !wl.ime_enabled)
        return;
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.text_input,
                   5 /* hints, purpose */, (purpose==FDK_IME_PASSWORD ||
                   purpose==FDK_IME_PIN) ? 0xc0u : 0u, (uint32_t)purpose);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.text_input,
                   3 /* set_surrounding_text */, wl_ime_state.text,
                   (int32_t)cursor, (int32_t)anchor);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.text_input,
                   7 /* commit */);
}

/* the platform hook behind fdk_ime_enable/disable: turns the
 * zwp_text_input_v3 machinery on for the focused entry */
void fdk__wl_ime_rect(fdk_window *win)
{
    if (!wl.text_input || !wl.ime_enabled || wl.ime_win!=win || !win->ime_w) return;
    double scale = fdk_window_scale(win);
    int w = (int)ceil(win->ime_w/scale), h = (int)ceil(win->ime_h/scale);
    struct wl_proxy *ti = (struct wl_proxy *)wl.text_input;
    fdk__wl_proxy_marshal(ti,6u,(int)(win->ime_x/scale),(int)(win->ime_y/scale),w,h);
    fdk__wl_proxy_marshal(ti,7u);
}

void fdk__wl_ime_notify(fdk_window *win, bool enable)
{
    if (!wl.ti_manager || !wl.seat || !win)
        return;
    if (!wl.text_input) {
        wl.text_input = (struct zwp_text_input_v3 *)
            fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.ti_manager,
                                         1 /* get_text_input */,
                                         &zwp_text_input_v3_interface, NULL,
                                         wl.seat);
        if (wl.text_input)
            fdk__wl_proxy_add_listener((struct wl_proxy *)wl.text_input,
                                  (void (**)(void))&ti_listener_impl, NULL);
    }
    if (!wl.text_input || wl.ime_enabled == enable)
        return;
    wl.ime_win = win;
    /* v3 is stateful: requests batch until commit */
    if (enable) {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.text_input,
                         1 /* enable */);
        wl.ime_enabled = true;
        fdk__wl_ime_update(wl_ime_state.purpose, wl_ime_state.text,
                           wl_ime_state.cursor, wl_ime_state.anchor);
        fdk__wl_ime_rect(win);
    } else {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.text_input,
                         2 /* disable */);
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.text_input, 7 /* commit */);
        wl.ime_enabled = false;
    }
}

static void registry_global_remove(void *data, struct wl_registry *proxy,
                                   uint32_t name)
{
    (void)data;
    (void)proxy;
    if (wl.effects && wl.effects_name==name) {
        drop_proxy(wl.effects);
        wl.effects=NULL;
        wl.can_blur=false;
    }
    if (wl.color_manager && wl.color_manager_name == name)
        color_manager_drop();
    for (int i = 0; i < wl.n_outputs; i++) {
        if (wl.outputs[i].name != name) continue;
        if (wl.outputs[i].cm)
            fdk__wl_proxy_destroy(wl.outputs[i].cm);
        if (wl.outputs[i].cm_desc)
            fdk__wl_proxy_destroy(wl.outputs[i].cm_desc);
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.outputs[i].proxy);
        int last = --wl.n_outputs;
        push_event(NULL,FDK_EVENT_MONITORS_CHANGED);
        wl.outputs[i] = wl.outputs[last];
        wl.output = last ? wl.outputs[0].proxy : NULL;
        for (fdk_window *win = fdk__window_list; win; win = win->next) {
            wl_window *st = wl_state(win);
            unsigned moved = (st->entered >> last) & 1;
            st->entered &= ~((1u << i) | (1u << last));
            if (i != last) st->entered |= moved << i;
            update_scale(win);
        }
        break;
    }
}

static const struct wl_registry_listener {
    void (*global)(void *data, struct wl_registry *proxy, uint32_t name,
                   const char *interface, uint32_t version);
    void (*global_remove)(void *data, struct wl_registry *proxy,
                          uint32_t name);
} registry_listener_impl = { registry_global, registry_global_remove };

/* note: no listener on the wl_display proxy — libwayland keeps its own
 * internal one there; protocol errors surface through fdk__wl_display_get_error()
 * in wl_pump() */

/* -------------------------------------------------------------- clipboard */

static void wl_pump(int timeout_ms);

static void data_source_target(void *data, struct wl_data_source *proxy,
                               const char *mime)
{
    (void)data;
    (void)proxy;
    (void)mime; /* someone is about to read our text; nothing to do */
}

/* Each receiver gets a snapshot. Slow or abandoned readers must not
 * block dispatch or change the application's SIGPIPE disposition. */
typedef struct {
    unsigned char *data;
    size_t off, size;
    int fd;
} wl_writer;
static wl_writer writers[16];

static void finish_writer(wl_writer *w)
{
    if (!w->data) return;
    close(w->fd);
    free(w->data);
    w->data=NULL;
}

static void drain_writer(wl_writer *w)
{
    sigset_t set,old,pending;
    sigemptyset(&set);
    sigaddset(&set,SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK,&set,&old)) { finish_writer(w); return; }
    bool had_pipe=sigpending(&pending)==0 && sigismember(&pending,SIGPIPE);
    while (w->off<w->size) {
        ssize_t n=write(w->fd,w->data+w->off,w->size-w->off);
        if (n>0) { w->off+=(size_t)n; continue; }
        if (n<0 && errno==EINTR) continue;
        if (n<0 && errno==EAGAIN) break;
        if (n<0 && errno==EPIPE && !had_pipe) {
            struct timespec zero={0};
            while (sigtimedwait(&set,NULL,&zero)<0 && errno==EINTR) {}
        }
        finish_writer(w);
        break;
    }
    pthread_sigmask(SIG_SETMASK,&old,NULL);
    if (w->off==w->size) finish_writer(w);
}

static void data_source_send(void *data, struct wl_data_source *proxy,
                             const char *mime, int32_t fd)
{
    (void)data;
    if (fd<0) return;
    int flags=fcntl(fd,F_GETFL);
    if ((proxy!=wl.clip_source && proxy!=wl.drag_source) || flags<0 || fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0) {
        close(fd);
        return;
    }
    for (size_t i=0;i<sizeof writers/sizeof *writers;i++) {
        if (writers[i].data) continue;
        unsigned char *bytes=NULL;
        size_t n=0;
        if (proxy==wl.clip_source && wl.clip_text) {
            bytes=(unsigned char *)strdup(wl.clip_text);
            n=strlen(wl.clip_text);
        } else if (mime && fdk__clipboard_mime_offered(mime))
            n=fdk__clipboard_provide(mime,&bytes);
        if (!bytes) break;
        writers[i]=(wl_writer){bytes,0,n,fd};
        drain_writer(&writers[i]);
        return;
    }
    close(fd);
}

static void data_source_cancelled(void *data, struct wl_data_source *proxy);
static void data_source_dnd_drop_performed(void *data,
                                           struct wl_data_source *proxy);
static void data_source_dnd_finished(void *data,
                                     struct wl_data_source *proxy);

static void data_source_action(void *data,
                               struct wl_data_source *proxy,
                               uint32_t action)
{
    (void)data;
    if (proxy == wl.drag_source)
        wl.drag_action = action; /* the negotiated one */
}

static const struct wl_data_source_listener {
    void (*target)(void *data, struct wl_data_source *proxy, const char *mime);
    void (*send)(void *data, struct wl_data_source *proxy, const char *mime,
                 int32_t fd);
    void (*cancelled)(void *data, struct wl_data_source *proxy);
    void (*dnd_drop_performed)(void *data, struct wl_data_source *proxy);
    void (*dnd_finished)(void *data, struct wl_data_source *proxy);
    void (*action)(void *data, struct wl_data_source *proxy, uint32_t action);
} data_source_listener_impl = {
    data_source_target, data_source_send, data_source_cancelled,
    data_source_dnd_drop_performed, data_source_dnd_finished,
    data_source_action,
};

static void data_source_cancelled(void *data, struct wl_data_source *proxy)
{
    (void)data;
    if (wl.drag_source == proxy) {
        fdk__dnd_set_last_action(0); /* rejected or aborted */
        if (wl.drag_icon_surface) {
            fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_icon_surface,
                                  WL_SURFACE_DESTROY);
            fdk__wl_proxy_destroy(
                (struct wl_proxy *)wl.drag_icon_surface);
            wl.drag_icon_surface = NULL;
        }
        /* B9: a cancelled drag must end like a finished one — the
         * app's on_end/DRAG_END wait hangs otherwise */
        fdk__push_event(&(fdk_event){
            .type = FDK_EVENT_DRAG_END, .window = wl.kbd_focus,
            .as = { .drag = { .cancelled = true } },
        });
    }
    if (wl.drag_source == proxy) {
        fdk__wl_proxy_marshal((struct wl_proxy *)proxy, DATA_SOURCE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)proxy);
        wl.drag_source = NULL;
    } else if (wl.clip_source == proxy) {
        fdk__wl_proxy_marshal((struct wl_proxy *)proxy, DATA_SOURCE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)proxy);
        wl.clip_source = NULL;
        /* B9: someone else owns the clipboard now */
        fdk_event ev = { .type = FDK_EVENT_CLIPBOARD_LOST };
        fdk__push_event(&ev);
    }
}

/* B9: the offer's mime list, as the clipboard_formats backend */
static int wl_clipboard_formats(char *buf, size_t cap, int timeout_ms)
{
    uint64_t deadline =
        fdk_time_ms() + (uint64_t)(timeout_ms < 0 ? 1000 : timeout_ms);
    while (!wl.paste_offer) {
        if (wl.fatal || fdk__clip_cancel)
            return -1;
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return 0;
        /* bounded slices: a cancel from another thread must be seen
         * within one slice, not after the whole timeout */
        uint64_t left = deadline - now;
        wl_pump((int)(left > 200 ? 200 : left));
    }
    size_t used = 0;
    int n = 0;
    for (int i = 0; i < wl.paste_offer_n_mimes; i++) {
        const char *name = wl.paste_offer_mimes[i];
        size_t len = strlen(name) + 1;
        if (used + len + 1 > cap)
            break; /* the buffer bounds the list */
        memcpy(buf + used, name, len);
        used += len;
        n++;
    }
    buf[used] = 0; /* the double NUL */
    return n;
}

/* the drag landed: the target read our payload (the compositor
 * already delivered it through the pipe we wrote on 'send') */
static void data_source_dnd_drop_performed(void *data,
                                           struct wl_data_source *proxy)
{
    (void)data;
    (void)proxy;
    fdk__push_event(&(fdk_event){
        .type = FDK_EVENT_DRAG_END, .window = wl.kbd_focus,
        .as = { .drag = { .cancelled = false } },
    });
}

static void data_source_dnd_finished(void *data,
                                     struct wl_data_source *proxy)
{
    (void)data;
    uint32_t negotiated = wl.drag_action;
    data_source_cancelled(data,proxy); /* tears down, reports 0 */
    fdk__dnd_set_last_action(negotiated); /* the negotiated result */
}

static void retire_offer(struct wl_data_offer **offer)
{
    if (!*offer) return;
    fdk__wl_proxy_marshal((struct wl_proxy *)*offer,DATA_OFFER_DESTROY);
    fdk__wl_proxy_destroy((struct wl_proxy *)*offer);
    *offer=NULL;
}

static void data_offer_offer(void *data,struct wl_data_offer *offer,const char *mime)
{
    (void)data;
    if (offer==wl.pending_offer && mime && wl.pending_count<8 &&
        strlen(mime)<sizeof wl.pending_mimes[0])
        strcpy(wl.pending_mimes[wl.pending_count++],mime);
}

static void data_offer_action(void *data,struct wl_data_offer *offer,
                              uint32_t action)
{
    (void)data;
    if (offer==wl.drag_offer)
        wl.drag_offer_action=action; /* B9: what the compositor chose */
}

static const struct {
    void (*offer)(void *,struct wl_data_offer *,const char *);
    void (*action)(void *,struct wl_data_offer *,uint32_t);
} data_offer_listener_impl={data_offer_offer,data_offer_action};

static void device_offer(void *data,struct wl_data_device *device,struct wl_data_offer *offer)
{
    (void)data; (void)device;
    retire_offer(&wl.pending_offer);
    wl.pending_offer=offer;
    wl.pending_count=0;
    fdk__wl_proxy_add_listener((struct wl_proxy *)offer,
                              (void (**)(void))&data_offer_listener_impl,NULL);
}

static void device_selection(void *data,struct wl_data_device *device,struct wl_data_offer *offer)
{
    (void)data; (void)device;
    retire_offer(&wl.paste_offer);
    wl.paste_offer_is_text=false;
    wl.paste_offer_n_mimes=0;
    if (!offer || offer!=wl.pending_offer) return;
    wl.paste_offer=offer;
    wl.pending_offer=NULL;
    wl.paste_offer_n_mimes=wl.pending_count;
    memcpy(wl.paste_offer_mimes,wl.pending_mimes,sizeof wl.pending_mimes);
    for (int i=0;i<wl.pending_count;i++)
        if (!strncmp(wl.pending_mimes[i],"text/plain",10)) wl.paste_offer_is_text=true;
}

static void device_motion(void *data,struct wl_data_device *device,uint32_t time,int32_t x,int32_t y)
{
    (void)data; (void)device; (void)time;
    if (!wl.drag_focus || !wl.drag_offer) return;
    wl.drag_x=(int)input_coord(wl.drag_focus,x);
    wl.drag_y=(int)input_coord(wl.drag_focus,y);
    fdk_widget *hit=fdk__widget_at(wl.drag_focus,wl.drag_x,wl.drag_y);
    const char *mime=NULL;
    for (int i=0;hit && i<wl.drag_offer_n_mimes;i++) {
        if (fdk__dnd_accepts(hit,wl.drag_offer_mimes[i])) {
            mime=wl.drag_offer_mimes[i];
            break;
        }
    }
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_offer,0,wl.drag_serial,mime);
}

static void device_leave(void *data,struct wl_data_device *device)
{
    (void)data; (void)device;
    retire_offer(&wl.drag_offer);
    wl.drag_focus=NULL;
    wl.drag_offer_n_mimes=0;
}

static void device_enter(void *data,struct wl_data_device *device,uint32_t serial,
                         struct wl_surface *surface,int32_t x,int32_t y,struct wl_data_offer *offer)
{
    device_leave(data,device);
    if (!surface || !offer || offer!=wl.pending_offer) return;
    wl.drag_offer=offer;
    wl.pending_offer=NULL;
    wl.drag_serial=serial;
    wl.drag_offer_n_mimes=wl.pending_count;
    memcpy(wl.drag_offer_mimes,wl.pending_mimes,sizeof wl.pending_mimes);
    wl.drag_focus=fdk__wl_proxy_get_user_data((struct wl_proxy *)surface);
    /* B9: the target model delivers the bytes the same way for every
     * action (the semantic difference is the source's to honour
     * after dnd_finished), so it accepts all three and prefers COPY */
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_offer,
                     DATA_OFFER_SET_ACTIONS,
                     FDK_DND_COPY|FDK_DND_MOVE|FDK_DND_LINK, FDK_DND_COPY);
    wl.drag_offer_action=0;
    device_motion(data,device,0,x,y);
}

static void device_drop(void *data,struct wl_data_device *device)
{
    wl_dnd_maybe_drop();
    device_leave(data,device);
}

static const struct {
    void (*offer)(void *,struct wl_data_device *,struct wl_data_offer *);
    void (*enter)(void *,struct wl_data_device *,uint32_t,struct wl_surface *,int32_t,int32_t,struct wl_data_offer *);
    void (*leave)(void *,struct wl_data_device *);
    void (*motion)(void *,struct wl_data_device *,uint32_t,int32_t,int32_t);
    void (*drop)(void *,struct wl_data_device *);
    void (*selection)(void *,struct wl_data_device *,struct wl_data_offer *);
} data_device_listener_impl={device_offer,device_enter,device_leave,device_motion,device_drop,device_selection};

static int wl_clipboard_set(const char *utf8, size_t len)
{
    if (!wl.ddm || !wl.seat)
        return -1;

    char *copy = malloc(len + 1);
    if (!copy)
        return -1;
    memcpy(copy, utf8, len + 1);
    free(wl.clip_text);
    wl.clip_text = copy;

    if (wl.clip_source) {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.clip_source,
                         DATA_SOURCE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.clip_source);
    }
    wl.clip_source = (struct wl_data_source *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.ddm, DDM_CREATE_DATA_SOURCE,
        &wl_data_source_interface, NULL);
    if (!wl.clip_source)
        return -1;
    fdk__wl_proxy_add_listener((struct wl_proxy *)wl.clip_source,
                          (void (**)(void))&data_source_listener_impl, NULL);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.clip_source, DATA_SOURCE_OFFER,
                     "text/plain;charset=utf-8");
    if (!wl.data_device)
        wl.data_device = (struct wl_data_device *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.ddm, DDM_GET_DATA_DEVICE,
            &wl_data_device_interface, NULL, wl.seat);
    if (!wl.data_device)
        return -1;
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.data_device,
                     DATA_DEVICE_SET_SELECTION, wl.clip_source,
                     wl.last_serial);
    fdk__wl_display_flush(wl.display);
    return 0;
}

/* set the selection offering every registered mime (the provider
 * renders bytes when the compositor sends each) */
static int wl_clipboard_set_formats(const char *const *mimes, int n_mimes)
{
    if (!wl.ddm || !wl.seat)
        return -1;
    if (wl.clip_source) {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.clip_source,
                         DATA_SOURCE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.clip_source);
        wl.clip_source = NULL;
    }
    free(wl.clip_text);
    wl.clip_text = NULL;
    free(wl.primary_text);
    wl.primary_text = NULL;
    wl.clip_source = (struct wl_data_source *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.ddm, DDM_CREATE_DATA_SOURCE,
        &wl_data_source_interface, NULL);
    if (!wl.clip_source)
        return -1;
    fdk__wl_proxy_add_listener((struct wl_proxy *)wl.clip_source,
                          (void (**)(void))&data_source_listener_impl, NULL);
    for (int i = 0; i < n_mimes && mimes && mimes[i]; i++)
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.clip_source,
                         DATA_SOURCE_OFFER, mimes[i]);
    bool fresh_device = !wl.data_device;
    if (fresh_device)
        wl.data_device = (struct wl_data_device *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.ddm, DDM_GET_DATA_DEVICE,
            &wl_data_device_interface, NULL, wl.seat);
    if (!wl.data_device)
        return -1;
    if (fresh_device) /* B9: the listener goes on once — re-adding it
                       * aborts, so a second clipboard set crashed */
        fdk__wl_proxy_add_listener((struct wl_proxy *)wl.data_device,
                          (void (**)(void))&data_device_listener_impl, NULL);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.data_device,
                     DATA_DEVICE_SET_SELECTION, wl.clip_source,
                     wl.last_serial);
    wl__flush_requests();
    return 0;
}

/* read one mime from the current selection offer */
#include "wayland_async.inc"

static unsigned char *wl_clipboard_get_format(const char *mime,
                                                size_t *out_len,
                                                int timeout_ms)
{
    *out_len = 0;
    uint64_t deadline =
        fdk_time_ms() + (uint64_t)(timeout_ms < 0 ? 1000 : timeout_ms);
    /* wait for the offer with that mime to appear */
    while (!wl.paste_offer) {
        if (wl.fatal)
            return NULL;
        if (fdk__clip_cancel) {
            fdk__set_error("clipboard: cancelled");
            return NULL;
        }
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return NULL;
        uint64_t left = deadline - now;
        wl_pump((int)(left > 200 ? 200 : left));
    }
    const char *chosen=NULL;
    for (int i=0;i<wl.paste_offer_n_mimes;i++) {
        const char *name=wl.paste_offer_mimes[i];
        if (mime && !strcmp(name,mime)) { chosen=name; break; }
        if (!mime && !strcasecmp(name,"text/plain;charset=utf-8")) { chosen=name; break; }
        if (!mime && !strcmp(name,"text/plain")) chosen=name;
    }
    if (!chosen) return NULL;
    mime=chosen;
    int fds[2];
    if (pipe(fds) != 0)
        return NULL;
    int fl = fcntl(fds[0], F_GETFL);
    fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.paste_offer, DATA_OFFER_RECEIVE,
                     mime, fds[1]);
    wl__flush_requests();
    close(fds[1]);
    size_t cap=65536,len=0;
    unsigned char *buf=malloc(cap);
    while (buf) {
        struct pollfd p={.fd=fds[0],.events=POLLIN};
        uint64_t now=fdk_time_ms();
        if (fdk__clip_cancel) { free(buf); close(fds[0]); fdk__set_error("clipboard: cancelled"); return NULL; }
        if (now>=deadline) break;
        int rc=poll(&p,1,(int)(deadline-now));
        if (rc<0 && errno==EINTR) continue;
        if (rc<=0) break;
        if (len==cap) {
            if (cap>=INT_MAX) break;
            cap=cap>INT_MAX/2 ? INT_MAX : cap*2;
            unsigned char *next=realloc(buf,cap);
            if (!next) break;
            buf=next;
        }
        ssize_t n=read(fds[0],buf+len,cap-len);
        if (n<0 && (errno==EAGAIN || errno==EINTR)) continue;
        if (n<0) break;
        if (!n) {
            close(fds[0]);
            *out_len=len;
            return buf;
        }
        len+=(size_t)n;
    }
    close(fds[0]);
    free(buf);
    return NULL;
}

/* ---- primary: zwp_primary_selection_device_v1 ---- */
enum { PSM_CREATE_SOURCE = 1, PSM_GET_DEVICE = 2 };
enum { PSOURCE_OFFER = 0, PSOURCE_DESTROY = 1 };
enum { PDEVICE_SET_SELECTION = 0, PDEVICE_DESTROY = 1 };
enum { POFFER_RECEIVE = 0, POFFER_DESTROY = 1 };

/* the primary source's events: send(mime, fd) writes our primary
 * text to the reader's pipe; cancelled retires the source */
static void primary_source_send(void *data,
                                struct zwp_primary_selection_source_v1 *proxy,
                                const char *mime, int32_t fd)
{
    (void)data;
    (void)proxy;
    (void)mime;
    if (fd < 0)
        return;
    if (wl.primary_text) {
        size_t len = strlen(wl.primary_text), off = 0;
        while (off < len) {
            ssize_t n = write(fd, wl.primary_text + off, len - off);
            if (n <= 0) {
                if (n < 0 && errno == EINTR)
                    continue;
                break;
            }
            off += (size_t)n;
        }
    }
    close(fd);
}

static void primary_source_cancelled(void *data,
                                     struct zwp_primary_selection_source_v1
                                         *proxy)
{
    (void)data;
    if (wl.primary_source == proxy) {
        fdk__wl_proxy_destroy((struct wl_proxy *)proxy);
        wl.primary_source = NULL;
        /* B9: another client owns the primary now — the own-text
         * shortcut must not answer reads with stale local text */
        free(wl.primary_text);
        wl.primary_text = NULL;
    }
}

static const struct zwp_primary_selection_source_v1_listener {
    void (*send)(void *data,
                 struct zwp_primary_selection_source_v1 *proxy,
                 const char *mime, int32_t fd);
    void (*cancelled)(void *data,
                       struct zwp_primary_selection_source_v1 *proxy);
} primary_source_listener_impl = { primary_source_send,
                                     primary_source_cancelled };

/* B9: the primary device's offer events, the same shape as the
 * clipboard's — pending offer, its mimes, then selection accepts it */
static void poffer_offer(void *data,
                         struct zwp_primary_selection_offer_v1 *offer,
                         const char *mime)
{
    (void)data;
    if (offer == wl.primary_pending_offer && mime
        && wl.primary_paste_count < 8
        && strlen(mime) < sizeof wl.primary_paste_mimes[0])
        strcpy(wl.primary_paste_mimes[wl.primary_paste_count++], mime);
}

static const struct {
    void (*offer)(void *, struct zwp_primary_selection_offer_v1 *,
                  const char *);
} poffer_listener_impl = { poffer_offer };

static void pdevice_data_offer(
    void *data, struct zwp_primary_selection_device_v1 *device,
    struct zwp_primary_selection_offer_v1 *offer)
{
    (void)data;
    (void)device;
    if (wl.primary_pending_offer) {
        fdk__wl_proxy_marshal(
            (struct wl_proxy *)wl.primary_pending_offer, POFFER_DESTROY);
        fdk__wl_proxy_destroy(
            (struct wl_proxy *)wl.primary_pending_offer);
    }
    wl.primary_pending_offer = offer;
    wl.primary_paste_count = 0;
    fdk__wl_proxy_add_listener((struct wl_proxy *)offer,
                               (void (**)(void))&poffer_listener_impl,
                               NULL);
}

static void pdevice_selection(
    void *data, struct zwp_primary_selection_device_v1 *device,
    struct zwp_primary_selection_offer_v1 *offer)
{
    (void)data;
    (void)device;
    if (wl.primary_paste_offer) {
        fdk__wl_proxy_marshal(
            (struct wl_proxy *)wl.primary_paste_offer, POFFER_DESTROY);
        fdk__wl_proxy_destroy(
            (struct wl_proxy *)wl.primary_paste_offer);
    }
    wl.primary_paste_offer = NULL;
    if (!offer || offer != wl.primary_pending_offer)
        return;
    wl.primary_paste_offer = offer;
    wl.primary_pending_offer = NULL;
}

static const struct {
    void (*data_offer)(void *, struct zwp_primary_selection_device_v1 *,
                       struct zwp_primary_selection_offer_v1 *);
    void (*selection)(void *, struct zwp_primary_selection_device_v1 *,
                      struct zwp_primary_selection_offer_v1 *);
} pdevice_listener_impl = { pdevice_data_offer, pdevice_selection };

/* the device is created lazily; the listener must be attached before
 * the compositor's selection event can arrive */
static struct zwp_primary_selection_device_v1 *primary_device_ensure(void)
{
    if (wl.primary_device)
        return wl.primary_device;
    if (!wl.primary_mgr || !wl.seat)
        return NULL;
    wl.primary_device = (struct zwp_primary_selection_device_v1 *)
        fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.primary_mgr, PSM_GET_DEVICE,
            &zwp_primary_selection_device_v1_interface, NULL, wl.seat);
    if (wl.primary_device)
        fdk__wl_proxy_add_listener((struct wl_proxy *)wl.primary_device,
                              (void (**)(void))&pdevice_listener_impl,
                              NULL);
    return wl.primary_device;
}

static int wl_primary_set(const char *utf8, size_t len)
{
    if (!wl.primary_mgr || !wl.seat)
        return -1;
    char *copy = malloc(len + 1);
    if (!copy)
        return -1;
    memcpy(copy, utf8, len + 1);
    free(wl.primary_text);
    wl.primary_text = copy;
    if (wl.primary_source) {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.primary_source,
                         PSOURCE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.primary_source);
    }
    wl.primary_source = (struct zwp_primary_selection_source_v1 *)
        fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.primary_mgr, PSM_CREATE_SOURCE,
            &zwp_primary_selection_source_v1_interface, NULL);
    if (!wl.primary_source)
        return -1;
    fdk__wl_proxy_add_listener((struct wl_proxy *)wl.primary_source,
                          (void (**)(void))&primary_source_listener_impl,
                          NULL);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.primary_source, PSOURCE_OFFER,
                     "text/plain;charset=utf-8");
    if (!primary_device_ensure())
        return -1;
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.primary_device,
                     PDEVICE_SET_SELECTION, wl.primary_source,
                     wl.last_serial);
    wl__flush_requests();
    return 0;
}

/* the get side: the compositor sends selection events with a source we
 * read through the same pipe dance; text only (the public pair is
 * text-only) */
static int wl_primary_get(char *buf, size_t cap, int timeout_ms)
{
    buf[0] = '\0';
    if (wl.primary_text) { /* our own: the classic shortcut */
        int n = (int)strlen(wl.primary_text);
        if ((size_t)n >= cap)
            n = (int)cap - 1;
        memcpy(buf, wl.primary_text, (size_t)n);
        buf[n] = '\0';
        return n;
    }
    if (!primary_device_ensure()) {
        fdk__set_error("primary: no primary-selection device");
        return -1;
    }
    /* wait for a peer's offer (bounded slices: a cancel from another
     * thread must be seen within one slice) */
    uint64_t deadline =
        fdk_time_ms() + (uint64_t)(timeout_ms < 0 ? 1000 : timeout_ms);
    while (!wl.primary_paste_offer) {
        if (wl.fatal || fdk__clip_cancel)
            return -1;
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return 0;
        uint64_t left = deadline - now;
        wl_pump((int)(left > 200 ? 200 : left));
    }
    int fds[2];
    if (pipe(fds) != 0)
        return -1;
    int fl = fcntl(fds[0], F_GETFL);
    fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.primary_paste_offer,
                     POFFER_RECEIVE, "text/plain;charset=utf-8", fds[1]);
    wl__flush_requests();
    close(fds[1]);
    size_t used = 0;
    int n = 0;
    while (used + 1 < cap) {
        struct pollfd p = { .fd = fds[0], .events = POLLIN };
        uint64_t now = fdk_time_ms();
        if (fdk__clip_cancel) {
            close(fds[0]);
            fdk__set_error("primary: cancelled");
            return -1;
        }
        if (now >= deadline)
            break;
        int rc = poll(&p, 1, (int)(deadline - now));
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            break;
        ssize_t got = read(fds[0], buf + used, cap - 1 - used);
        if (got > 0) {
            used += (size_t)got;
            n = (int)used;
            continue;
        }
        if (got < 0 && errno == EINTR)
            continue;
        break; /* EOF or the pipe is drained for now */
    }
    close(fds[0]);
    buf[used] = '\0';
    return n;
}

/* D3 drag and drop: the source side. The mimes come through the same
 * data_source machinery as the clipboard; the gesture starts with the
 * triggering serial and the compositor takes the pointer from there
 * (the icon surface is optional — NULL for the plain pointer). */
static int wl_drag_start(fdk_window *win, const char *const *mimes,
                         int n_mimes)
{
    wl_window *st = win ? wl_state(win) : NULL;
    if (!st || !st->surface || !wl.last_serial || !wl.ddm || !wl.seat || !wl.data_device)
        return -1;
    if (wl.drag_source) {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_source, DATA_SOURCE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.drag_source);
    }
    wl.drag_source = (struct wl_data_source *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.ddm, DDM_CREATE_DATA_SOURCE,
        &wl_data_source_interface, NULL);
    if (!wl.drag_source)
        return -1;
    fdk__wl_proxy_add_listener((struct wl_proxy *)wl.drag_source,
                          (void (**)(void))&data_source_listener_impl,
                          NULL);
    /* B9: declare the actions the compositor may negotiate with the
     * target (the preferred one when several are allowed) */
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_source,
                          DATA_SOURCE_SET_ACTIONS, fdk__dnd_allowed,
                          fdk__dnd_preferred ? fdk__dnd_preferred
                                             : FDK_DND_COPY);
    for (int i = 0; i < n_mimes && mimes && mimes[i]; i++)
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.drag_source,
                         DATA_SOURCE_OFFER, mimes[i]);
    /* the source's payload comes from the clipboard formats state
     * (fdk_drag_start's callers registered it) */
    /* B9: the drag preview — an icon surface with its own one-shot
     * pool (the same shape as the toplevel icon). The buffer keeps
     * the shm alive after the pool is gone. */
    const fdk_image *preview = fdk__dnd_preview();
    struct wl_surface *icon = NULL;
    if (preview && preview->w > 0 && preview->h > 0) {
        size_t bufbytes = (size_t)preview->w * 4u * (size_t)preview->h;
        int fd = memfd_create("fdk-drag-icon", MFD_CLOEXEC);
        if (fd >= 0 && ftruncate(fd, (off_t)bufbytes) != 0) {
            close(fd);
            fd = -1;
        }
        void *mem = fd < 0 ? MAP_FAILED
                            : mmap(NULL, bufbytes, PROT_READ | PROT_WRITE,
                                   MAP_SHARED, fd, 0);
        if (mem == MAP_FAILED) {
            if (fd >= 0)
                close(fd);
        } else {
            memcpy(mem, preview->pixels, bufbytes);
            struct wl_shm_pool *pool =
                (struct wl_shm_pool *)fdk__wl_proxy_marshal_constructor(
                    (struct wl_proxy *)wl.shm, WL_SHM_CREATE_POOL,
                    &wl_shm_pool_interface, NULL, fd, (int32_t)bufbytes,
                    NULL);
            close(fd);
            munmap(mem, bufbytes);
            struct wl_buffer *ibuf =
                (struct wl_buffer *)fdk__wl_proxy_marshal_constructor(
                    (struct wl_proxy *)pool, WL_SHM_POOL_CREATE_BUFFER,
                    &wl_buffer_interface, NULL, 0, (int32_t)preview->w,
                    (int32_t)preview->h, (int32_t)(preview->w * 4),
                    WL_SHM_ARGB8888, NULL);
            icon = (struct wl_surface *)fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.compositor, WL_COMPOSITOR_CREATE_SURFACE,
                &wl_surface_interface, NULL);
            if (pool && ibuf && icon) {
                fdk__wl_proxy_marshal((struct wl_proxy *)icon,
                                      WL_SURFACE_ATTACH, ibuf, 0, 0);
                fdk__wl_proxy_marshal((struct wl_proxy *)icon,
                                      WL_SURFACE_DAMAGE_BUFFER, 0, 0,
                                      (int32_t)preview->w,
                                      (int32_t)preview->h);
                fdk__wl_proxy_marshal((struct wl_proxy *)icon,
                                      WL_SURFACE_COMMIT);
                fdk__wl_proxy_marshal((struct wl_proxy *)ibuf,
                                      WL_BUFFER_DESTROY);
                fdk__wl_proxy_destroy((struct wl_proxy *)ibuf);
                fdk__wl_proxy_marshal((struct wl_proxy *)pool,
                                      WL_SHM_POOL_DESTROY);
                fdk__wl_proxy_destroy((struct wl_proxy *)pool);
                wl.drag_icon_surface = icon;
            } else {
                if (icon) {
                    fdk__wl_proxy_destroy((struct wl_proxy *)icon);
                    icon = NULL;
                }
                if (pool) {
                    fdk__wl_proxy_destroy((struct wl_proxy *)pool);
                }
            }
        }
    }
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.data_device,
                     DATA_DEVICE_START_DRAG, wl.drag_source, st->surface,
                     icon, wl.last_serial);
    wl__flush_requests();
    return 0;
}

static char *wl_read_text(int timeout_ms)
{
    if (wl.clip_source && wl.clip_text) {
        /* Process the compositor's selection/cancellation before deciding
           whether the selection still belongs to this process. */
        if (timeout_ms && fdk__wl_display_roundtrip(wl.display)<0) return NULL;
        if (wl.clip_source && wl.clip_text) return strdup(wl.clip_text);
    }
    size_t n=0;
    unsigned char *raw=wl_clipboard_get_format(NULL,&n,timeout_ms);
    if (!raw || !n || n>=INT_MAX) { free(raw); return NULL; }
    char *text=realloc(raw,n+1);
    if (!text) { free(raw); return NULL; }
    text[n]=0;
    return text;
}

static int wl_clipboard_get(char *buf,size_t cap,int timeout_ms)
{
    char *text=wl_read_text(timeout_ms);
    size_t n=text ? strlen(text) : 0;
    if (n>=cap) n=cap-1;
    if (n) memcpy(buf,text,n);
    buf[n]=0;
    free(text);
    return (int)n;
}

/* ------------------------------------------------- backend implementation --- */

/* Disconnect does not free client proxies. No more events can be
 * dispatched after this point, even for unreleased buffers. */
static void disconnect_display(void)
{
    while (wl.retired) {
        fdk_wl_buffer *buf = wl.retired;
        wl.retired = buf->next;
        fdk__wl_proxy_destroy((struct wl_proxy *)buf->proxy);
        free(buf);
    }
    while (devices) {
        tablet_device *next = devices->next;
        fdk__wl_proxy_destroy(devices->proxy);
        free(devices);
        devices = next;
    }
    color_manager_drop();
    for (int i = 0; i < wl.n_outputs; i++)
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.outputs[i].proxy);
    void *proxies[] = {
        wl.effects, wl.scale_manager, wl.viewporter, wl.activation,
        wl.touch, wl.tablet_seat, wl.tablet_manager,
        wl.text_input, wl.ti_manager, wl.pending_offer, wl.drag_offer, wl.paste_offer, wl.clip_source, wl.drag_source,
        /* B9: the primary peer offer + the drag icon surface — live
         * proxies libwayland never frees at disconnect */
        wl.primary_pending_offer, wl.primary_paste_offer,
        wl.drag_icon_surface,
        wl.seat_pointer[1], wl.seat_pointer[2], wl.seat_pointer[3],
        wl.seat_keyboard[1], wl.seat_keyboard[2], wl.seat_keyboard[3],
        wl.seats[1], wl.seats[2], wl.seats[3],
        wl.constraint_mgr, wl.locked_pointer, wl.confined_pointer,
        wl.relative_mgr, wl.relative_pointer,
        wl.data_device, wl.ddm, wl.primary_source, wl.primary_device,
        wl.primary_mgr, wl.pointer, wl.keyboard, wl.seat,
        wl.icon_mgr, wl.deco_mgr, wl.wm_base, wl.shm, wl.compositor,
        wl.registry
    };
    for (size_t i = 0; i < sizeof proxies / sizeof proxies[0]; i++)
        if (proxies[i])
            fdk__wl_proxy_destroy(proxies[i]);
    /* the requests still in the output buffer (the destroy requests
     * above, an ack a late configure got) go out before the connection
     * closes */
    wl__flush_requests();
    fdk__wl_display_disconnect(wl.display);
}

/* the constraint events: the compositor's own word on whether the
 * lock or confine actually took (and when it ended) */
static void locked_pointer_locked(void *data,
                                  struct wl_proxy *proxy)
{
    (void)data;
    (void)proxy;
    fdk__set_constraint_state(FDK_CONSTRAINT_LOCK);
}

static void locked_pointer_unlocked(void *data,
                                    struct wl_proxy *proxy)
{
    (void)data;
    (void)proxy;
    fdk__set_constraint_state(FDK_CONSTRAINT_NONE);
}

static void (*locked_pointer_listener[])(void) = {
    (void (*)(void))locked_pointer_locked,
    (void (*)(void))locked_pointer_unlocked,
};

static void confined_pointer_confined(void *data,
                                      struct wl_proxy *proxy)
{
    (void)data;
    (void)proxy;
    fdk__set_constraint_state(FDK_CONSTRAINT_CONFINE);
}

static void confined_pointer_unconfined(void *data,
                                        struct wl_proxy *proxy)
{
    (void)data;
    (void)proxy;
    fdk__set_constraint_state(FDK_CONSTRAINT_NONE);
}

static void (*confined_pointer_listener[])(void) = {
    (void (*)(void))confined_pointer_confined,
    (void (*)(void))confined_pointer_unconfined,
};

static void constraint_release(void)
{
    if (wl.locked_pointer) {
        fdk__wl_proxy_marshal(wl.locked_pointer, 0); /* destroy */
        fdk__wl_proxy_destroy(wl.locked_pointer);
        wl.locked_pointer = NULL;
    }
    if (wl.confined_pointer) {
        fdk__wl_proxy_marshal(wl.confined_pointer, 0); /* destroy */
        fdk__wl_proxy_destroy(wl.confined_pointer);
        wl.confined_pointer = NULL;
    }
    fdk__set_constraint_state(FDK_CONSTRAINT_NONE);
}

static int wl_pointer_constraint(fdk_window *win, int mode)
{
    wl_window *st = win ? wl_state(win) : NULL;
    if (!st || !st->surface || !wl.constraint_mgr || !wl.pointer) {
        fdk__set_error("constraint: no manager, pointer or surface");
        return -1;
    }
    constraint_release(); /* one at a time */
    if (mode == FDK_CONSTRAINT_NONE) {
        wl__flush_requests();
        return 0;
    }
    /* lifetime 2 = persistent: survives unlock/unconfine cycles */
    if (mode == FDK_CONSTRAINT_LOCK) {
        wl.locked_pointer = fdk__wl_proxy_marshal_constructor(
            wl.constraint_mgr, 1, &zwp_locked_pointer_v1_interface,
            NULL, st->surface, wl.pointer, NULL, 2);
        if (wl.locked_pointer)
            fdk__wl_proxy_add_listener(wl.locked_pointer,
                                       locked_pointer_listener, NULL);
    } else {
        wl.confined_pointer = fdk__wl_proxy_marshal_constructor(
            wl.constraint_mgr, 2, &zwp_confined_pointer_v1_interface,
            NULL, st->surface, wl.pointer, NULL, 2);
        if (wl.confined_pointer)
            fdk__wl_proxy_add_listener(wl.confined_pointer,
                                       confined_pointer_listener,
                                       NULL);
    }
    wl__flush_requests();
    return 0;
}

/* the relative deltas: 120.8 fixed split across hi/lo 32-bit
 * halves — a 56-bit integer and 8 fractional bits per axis */
static void relative_motion(void *data, struct wl_proxy *proxy,
                            uint32_t time, uint32_t dx_hi,
                            uint32_t dx_lo, uint32_t dy_hi,
                            uint32_t dy_lo)
{
    (void)data;
    (void)proxy;
    if (!wl.relative_win)
        return;
    fdk_event ev = { .type = FDK_EVENT_POINTER_RELATIVE,
                     .window = wl.relative_win, .time = time };
    double dx = (((uint64_t)dx_hi << 32) | dx_lo) / 256.0;
    double dy = (((uint64_t)dy_hi << 32) | dy_lo) / 256.0;
    ev.as.motion.x = (int)dx; /* the deltas, not a position */
    ev.as.motion.y = (int)dy;
    fdk__push_event(&ev);
}

static void (*relative_pointer_listener[])(void) = {
    (void (*)(void))relative_motion,
};

static int wl_pointer_relative(fdk_window *win, bool enable)
{
    if (!wl.relative_mgr || !wl.pointer) {
        fdk__set_error("relative: no manager or pointer");
        return -1;
    }
    if (wl.relative_pointer && !enable) {
        fdk__wl_proxy_marshal(wl.relative_pointer, 0); /* destroy */
        fdk__wl_proxy_destroy(wl.relative_pointer);
        wl.relative_pointer = NULL;
        wl.relative_win = NULL;
        wl__flush_requests();
        return 0;
    }
    if (!enable)
        return 0; /* nothing was on */
    wl.relative_pointer = fdk__wl_proxy_marshal_constructor(
        wl.relative_mgr, 1, &zwp_relative_pointer_v1_interface,
        NULL, wl.pointer);
    if (!wl.relative_pointer)
        return -1;
    fdk__wl_proxy_add_listener(wl.relative_pointer,
                               relative_pointer_listener, NULL);
    wl.relative_win = win;
    wl__flush_requests();
    return 0;
}

static bool wl_supports(int cap)
{
    /* the audited matrix: Wayland gives no stacking/grouping/work
     * areas or reconnect, and the clipboard manager is the
     * compositor's job, not a client's */
    switch (cap) {
    case FDK_CAP_NATIVE_WRAP:
    case FDK_CAP_ACTIVATION:
    case FDK_CAP_PRIMARY_SELECTION:
    case FDK_CAP_DND:
    case FDK_CAP_DND_ACTIONS:
    case FDK_CAP_DRAG_PREVIEW:
    case FDK_CAP_OCCLUSION_EVENTS:
    case FDK_CAP_PER_MONITOR_SCALE:
        return true;
    default:
        return false;
    }
}

static int wl_input_seat_count(void)
{
    return wl.n_seats ? wl.n_seats : 1;
}

static int wl_backend_init(void)
{
    memset(&wl, 0, sizeof(wl));
    wl.cursor_current = (fdk_cursor)-1; /* 0 is FDK_CURSOR_DEFAULT */

    if (fdk__wayland_client_load() != 0)
        return -1; /* error already recorded */

    wl.display = fdk__wl_display_connect(NULL);
    if (!wl.display) {
        fdk__set_error("wayland: cannot connect to a compositor "
                       "(WAYLAND_DISPLAY=%s)",
                       getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY")
                                                 : "");
        return -1;
    }

    wl.registry = (struct wl_registry *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.display, WL_DISPLAY_GET_REGISTRY,
        &wl_registry_interface, NULL);
    if (!wl.registry) {
        fdk__set_error("wayland: wl_display.get_registry failed");
        goto fail;
    }
    fdk__wl_proxy_add_listener((struct wl_proxy *)wl.registry,
                          (void (**)(void))&registry_listener_impl, NULL);

    /* two roundtrips: globals sometimes arrive in waves */
    for (int i = 0; i < 2; i++) {
        if (fdk__wl_display_roundtrip(wl.display) < 0)
            goto fail;
        if (wl.have_compositor && wl.have_shm && wl.have_wm_base)
            break;
    }
    if (!wl.have_compositor || !wl.have_shm || !wl.have_wm_base) {
        fdk__set_error("wayland: compositor is missing wl_compositor, wl_shm "
                       "or xdg_wm_base");
        goto fail;
    }
    /* the binds queue during the globals dispatch and only flush now:
     * one more roundtrip collects their events (seat caps, wl_output
     * scale) before any window exists — the scale must be known at
     * window creation, not after */
    fdk__wl_display_flush(wl.display);
    if (fdk__wl_display_roundtrip(wl.display) < 0)
        goto fail;
    if (wl.tablet_manager && wl.seat) {
        wl.tablet_seat = fdk__wl_proxy_marshal_constructor(wl.tablet_manager, 0,
                            &zwp_tablet_seat_v2_interface, NULL, wl.seat);
        if (wl.tablet_seat)
            add_dispatcher(wl.tablet_seat, tablet_dispatch, &zwp_tablet_seat_v2_interface, NULL);
    }
    if (wl.ddm && wl.seat) {
        wl.data_device =
            (struct wl_data_device *)fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.ddm, DDM_GET_DATA_DEVICE,
                &wl_data_device_interface, NULL, wl.seat);
        if (wl.data_device)
            fdk__wl_proxy_add_listener((struct wl_proxy *)wl.data_device,
                                  (void (**)(void))&data_device_listener_impl,
                                  NULL);
    }
    fdk__wl_display_flush(wl.display);
    return 0;

fail:
    if (!fdk_last_error()[0]) {
        int err = fdk__wl_display_get_error(wl.display);
        fdk__set_error("wayland: handshake failed%s%s", err ? ": " : "",
                       err ? strerror(err) : " (compositor rejected FDK)");
    }
    disconnect_display();
    memset(&wl, 0, sizeof(wl));
    return -1;
}

/* ------------------------------------------------------------ cursors ---
 * The theme image goes onto a cursor wl_surface: full ARGB (Wayland
 * cursors are premultiplied-over), hotspot from the theme file. With
 * no image the pointer falls back to the compositor default by sending
 * a NULL surface. FDK_CURSOR_NONE sends a NULL surface with the
 * pointer-leave-free convention: an empty (0x0) surface hides it.
 */

/* the cursor buffers' release listener: data is the slot index */
static void cursor_buffer_release(void *data, struct wl_buffer *proxy)
{
    (void)proxy;
    int slot = (int)(size_t)data;
    wl.cursor_inflight[slot] = false;
}

static const struct wl_cursor_buffer_listener {
    void (*release)(void *data, struct wl_buffer *proxy);
} cursor_buffer_listener_impl = { cursor_buffer_release };

static bool cursor_pool_create(int w, int h)
{
    /* two buffers, buffer 1 at offset w*h*4: the attach in flight is
     * never rewritten, the free one takes the next shape */
    wl.cursor_pool = create_pool(w, h * 2);
    if (!wl.cursor_pool)
        return false;
    for (int i = 0; i < 2; i++) {
        wl.cursor_buffers[i] = (struct wl_buffer *)
            fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.cursor_pool->proxy,
                WL_SHM_POOL_CREATE_BUFFER, &wl_buffer_interface, NULL,
                (int32_t)(i * w * h * 4), (int32_t)w, (int32_t)h,
                (int32_t)(w * 4), WL_SHM_ARGB8888, NULL);
        fdk__wl_proxy_add_listener((struct wl_proxy *)wl.cursor_buffers[i],
                              (void (**)(void))&cursor_buffer_listener_impl,
                              (void *)(size_t)i);
        if (!wl.cursor_buffers[i]) {
            for (int j = 0; j < i; j++) {
                fdk__wl_proxy_destroy((struct wl_proxy *)wl.cursor_buffers[j]);
                wl.cursor_buffers[j] = NULL;
            }
            destroy_pool(wl.cursor_pool);
            wl.cursor_pool = NULL;
            return false;
        }
    }
    wl.cursor_front = 0;
    wl.cursor_inflight[0] = wl.cursor_inflight[1] = false;
    wl.cursor_surface = (struct wl_surface *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.compositor, WL_COMPOSITOR_CREATE_SURFACE,
        &wl_surface_interface, NULL);
    if (!wl.cursor_surface) {
        for (int i = 0; i < 2; i++) {
            fdk__wl_proxy_destroy((struct wl_proxy *)wl.cursor_buffers[i]);
            wl.cursor_buffers[i] = NULL;
        }
        destroy_pool(wl.cursor_pool);
        wl.cursor_pool = NULL;
        return false;
    }
    wl.cursor_w = w;
    wl.cursor_h = h;
    wl.cursor_ready = true;
    return true;
}

static void cursor_pool_destroy(void)
{
    if (wl.cursor_surface) {
        fdk__wl_proxy_destroy((struct wl_proxy *)wl.cursor_surface);
        wl.cursor_surface = NULL;
    }
    for (int i = 0; i < 2; i++) {
        if (wl.cursor_buffers[i]) {
            fdk__wl_proxy_marshal((struct wl_proxy *)wl.cursor_buffers[i],
                             WL_BUFFER_DESTROY);
            fdk__wl_proxy_destroy((struct wl_proxy *)wl.cursor_buffers[i]);
            wl.cursor_buffers[i] = NULL;
        }
    }
    if (wl.cursor_pool) {
        destroy_pool(wl.cursor_pool);
        wl.cursor_pool = NULL;
    }
    wl.cursor_ready = false;
}

static void wl_set_cursor(fdk_window *win, fdk_cursor shape)
{
    (void)win;
    if (!wl.pointer || wl.last_serial == 0)
        return; /* no pointer enter yet: nothing to restyle */
    if (shape == FDK_CURSOR_NONE) {
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.pointer, WL_POINTER_SET_CURSOR,
                         wl.last_serial, (struct wl_surface *)NULL,
                         (int32_t)0, (int32_t)0);
        wl.cursor_current = shape;
        return;
    }
    if (win->cursor_frames && wl.ptr_focus!=win) return;
    if (!win->cursor_frames && wl.cursor_current == shape)
        return; /* buffer already on the surface */

    const fdk_cursor_image *img = fdk__cursor_frame(win);
    if (!img) img=fdk__cursor_load(shape);
    if (!img) {
        /* no theme image: compositor default */
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.pointer, WL_POINTER_SET_CURSOR,
                         wl.last_serial, (struct wl_surface *)NULL,
                         (int32_t)0, (int32_t)0);
        wl.cursor_current = shape;
        return;
    }
    if (!wl.cursor_ready || wl.cursor_w != img->width
        || wl.cursor_h != img->height) {
        cursor_pool_destroy();
        if (!cursor_pool_create(img->width, img->height))
            return;
    }
    /* pick the free buffer; when BOTH are with the compositor, drain
     * events until one is released (bounded) — rewriting an
     * in-flight buffer is what tore the cursor image under load */
    int back;
    if (!wl.cursor_inflight[0])
        back = 0;
    else if (!wl.cursor_inflight[1])
        back = 1;
    else {
        /* Animated cursors retry on the next timer tick. */
        if (fdk__cursor_animated(win)) return;
        for (int try = 0; try < 50; try++) {
            if (fdk__wl_display_dispatch_pending(wl.display) == -1)
                return;
            wl__flush_requests();
            if (fdk__wl_display_dispatch(wl.display) == -1)
                return;
            if (!wl.cursor_inflight[0] || !wl.cursor_inflight[1])
                break;
        }
        if (wl.cursor_inflight[0] && wl.cursor_inflight[1])
            return; /* compositor very slow: keep the old shape */
        back = wl.cursor_inflight[0] ? 1 : 0;
    }
    /* premultiply the straight-ARGB theme pixels into the BACK buffer */
    uint32_t *dst = (uint32_t *)wl.cursor_pool->mem
                    + (size_t)back * img->width * img->height;
    for (int i = 0; i < img->width * img->height; i++) {
        uint32_t p = img->argb[i];
        uint32_t a = p >> 24;
        uint32_t r = (p >> 16 & 0xFF) * a / 255;
        uint32_t g = (p >> 8 & 0xFF) * a / 255;
        uint32_t b = (p & 0xFF) * a / 255;
        dst[i] = a << 24 | r << 16 | g << 8 | b;
    }
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.pointer, WL_POINTER_SET_CURSOR,
                     wl.last_serial, wl.cursor_surface,
                     (int32_t)img->xhot, (int32_t)img->yhot);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.cursor_surface,
                     WL_SURFACE_ATTACH, wl.cursor_buffers[back],
                     (int32_t)0, (int32_t)0);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.cursor_surface,
                     WL_SURFACE_DAMAGE, (int32_t)0, (int32_t)0,
                     (int32_t)img->width, (int32_t)img->height);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.cursor_surface,
                     WL_SURFACE_COMMIT);
    wl.cursor_inflight[back] = true;
    wl.cursor_front = back;
    wl.cursor_current = win->cursor_frames ? (fdk_cursor)-1 : shape;
    wl__flush_requests();
}

static void wl_activation_teardown(void); /* defined with the token
 * machinery below; called from wl_backend_shutdown */

static void wl_backend_shutdown(void)
{
    for (size_t i=0;i<sizeof writers/sizeof *writers;i++) finish_writer(&writers[i]);
    /* Order matters at shutdown: destroy requests go into the out
     * queue (cursor_pool_destroy marshals them), the FLUSH must
     * actually deliver them, and a ROUNDTRIP drains what the
     * compositor still owes us. Closing with unread server data gets
     * the client an RST that DISCARDS its own just-flushed requests
     * from the server's receive queue — the "marshals never arrive"
     * failure seen on the wire; a real user loses the last frame
     * the same way. wl_pump's EAGAIN/POLLOUT path keeps the flush
     * complete; the roundtrip keeps the close graceful. */
    wl_activation_teardown(); /* an unpumped token still owns a proxy */
    cursor_pool_destroy();
    if (wl.display) {
        fdk__wl_display_flush(wl.display);
        fdk__wl_display_roundtrip(wl.display);
        fdk__wl_display_flush(wl.display);
        disconnect_display();
    }
    fdk__keymap_free(wl_kbd.map);
    keyboard_reset();
    memset(&wl_kbd, 0, sizeof wl_kbd);
    free(wl.clip_text);
    wl.clip_text = NULL;
    free(wl.primary_text);
    wl.primary_text = NULL;
    memset(&wl, 0, sizeof(wl));
    wl_wake_fd = -1; /* core closed the pipe */
}

static int wl_window_create(fdk_window *win, const fdk_window_desc *desc)
{
    wl_window *st = calloc(1, sizeof(*st));
    if (!st) {
        fdk__set_error("wayland: out of memory");
        return -1;
    }
    win->backend = st;

    st->surface = (struct wl_surface *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.compositor, WL_COMPOSITOR_CREATE_SURFACE,
        &wl_surface_interface, NULL);
    if (!st->surface)
        goto fail;
    fdk__wl_proxy_set_user_data((struct wl_proxy *)st->surface, win);
    /* Phase 6: when the GPU is requested, EGL takes the surface now —
     * the CPU path stays as the fallback whenever no context comes up
     * (the mock compositor, headless machines, missing libEGL) */
    if (fdk__gpu_requested() && win->canvas.cspace == FDK_COLOR_SRGB)
        fdk_gl_init_wayland(win, wl.display, st->surface);
    color_surface_attach(win, st);

    /* the XML order is (id: new_id, surface: object) — a real weston
     * rejected the old swapped order with "invalid arguments for
     * get_xdg_surface". The varargs follow libwayland's generated
     * protocol code: a NULL placeholder for the new_id slot, then the
     * surface. */
    st->xdg_surface = (struct xdg_surface *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.wm_base, XDG_WM_BASE_GET_XDG_SURFACE,
        &xdg_surface_interface, NULL, st->surface);
    if (!st->xdg_surface)
        goto fail;
    fdk__wl_proxy_add_listener((struct wl_proxy *)st->xdg_surface,
                          (void (**)(void))&xdg_surface_listener_impl, win);

    if (desc->popup_parent) {
        if (!assign_popup(win,desc)) goto fail;
    } else {
    st->toplevel = (struct xdg_toplevel *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)st->xdg_surface, XDG_SURFACE_GET_TOPLEVEL,
        &xdg_toplevel_interface, NULL);
    if (!st->toplevel)
        goto fail;
    fdk__wl_proxy_add_listener((struct wl_proxy *)st->toplevel,
                          (void (**)(void))&xdg_toplevel_listener_impl, win);

    /* Only windows that opted into FDK chrome negotiate client mode. */
    if (win->csd && wl.deco_mgr) {
        st->decoration = (struct zxdg_toplevel_decoration_v1 *)
            fdk__wl_proxy_marshal_constructor(
                (struct wl_proxy *)wl.deco_mgr, 1 /* get_toplevel_decoration */,
                &zxdg_toplevel_decoration_v1_interface, NULL, st->toplevel);
        if (st->decoration) {
            fdk__wl_proxy_add_listener((struct wl_proxy *)st->decoration,
                                  (void (**)(void))&decoration_listener_impl,
                                  win);
            fdk__wl_proxy_marshal((struct wl_proxy *)st->decoration,
                             ZXDG_TOPLEVEL_DECORATION_SET_MODE,
                             ZXDG_DECORATION_MODE_CLIENT);
        }
    }

    }

    /* per-monitor scale: the canvas allocates at scale x logical and
     * the widget tree grows with it (fonts, pads, fixed sizes), so a
     * scale-2 surface renders sharp 2x pixels; input arrives logical
     * and is scaled to device on entry; FDK_SCALE overrides for
     * testing (no output scale event on some compositors) */
    st->logical_w = win->canvas.w;
    st->logical_h = win->canvas.h;
    if (getenv("FDK_SCALE")) {
        int force = atoi(getenv("FDK_SCALE"));
        if (force >= 1 && force <= 4) st->forced_scale = force;
    }
    fdk__wl_proxy_add_listener((struct wl_proxy *)st->surface, monitor_listener, win);
    if (!st->forced_scale && wl.scale_manager && wl.viewporter) {
        st->viewport = fdk__wl_proxy_marshal_constructor(wl.viewporter,1,
                            &viewport_iface,NULL,st->surface);
        st->fractional = fdk__wl_proxy_marshal_constructor(wl.scale_manager,1,
                            &scale_iface,NULL,st->surface);
        if (st->fractional)
            fdk__wl_proxy_add_listener(st->fractional, preferred_listener, win);
    }
    update_scale(win);

    if (st->toplevel) {
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel, XDG_TOPLEVEL_SET_TITLE,
                     win->title);
    if (desc->app_id && *desc->app_id)
        fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                         XDG_TOPLEVEL_SET_APP_ID, desc->app_id);
    if (win->min_w > 0 && win->min_h > 0) {
        /* the app's minimum is content pixels; the chrome adds to it
         * (set_min_size is in logical surface pixels, unscaled) */
        int edge = win->resizable ? FDK_DECO_EDGE_PX : FDK_DECO_EDGE_FIXED_PX;
        fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                         XDG_TOPLEVEL_SET_MIN_SIZE,
                         win->min_w + 2 * edge,
                         win->min_h + FDK_DECO_TITLE_PX + edge);
    }

    }
    /* initial commit with no buffer; the surface maps after configure +
     * ack + the first present() */
    fdk__wl_proxy_marshal((struct wl_proxy *)st->surface, WL_SURFACE_COMMIT);
    fdk__wl_display_flush(wl.display);
    return 0;

fail:
    wl_fatal("wayland: window creation failed");
    if (st->xdg_surface)
        fdk__wl_proxy_destroy((struct wl_proxy *)st->xdg_surface);
    if (st->surface)
        fdk__wl_proxy_destroy((struct wl_proxy *)st->surface);
    free(st);
    return -1;
}

/* a GL area on a CPU-presented window: EGL's own context (pbuffer) */
static bool wl_gl_reinit(fdk_window *win)
{
    return fdk_gl_init_wayland(win, wl.display, ((wl_window *)win->backend)->surface);
}

static bool wl_gl_area_init(fdk_window *win)
{
    return fdk_gl_area_init_wayland(win, wl.display);
}

static void wl_window_destroy(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (!st)
        return;
    if (wl.ime_win == win) {
        fdk__wl_ime_notify(win,false);
        wl.ime_win=NULL;
    }
    if (wl.drag_focus == win) device_leave(NULL,NULL);
    if (wl.ptr_focus == win)
        wl.ptr_focus = NULL;
    for (int i = 0; i < 32; i++)
        if (wl.contacts[i].window == win) wl.contacts[i].window = NULL;
    for (tablet_device *d = devices; d; d = d->next)
        if (d->event.window == win) d->event.window = NULL;
    if (wl.kbd_focus == win) {
        keyboard_reset();
        wl.kbd_focus = NULL;
    }
    if (wl.display) {
        /* reap releases quickly so retirement can complete; a staged
         * copy for this window commits before its pool goes away */
        fdk__wl_display_dispatch_pending(wl.display);
        copy_retire();
        retire_buffers(st);
        scale_destroy_window(st);
        if (st->icon)
            fdk__wl_proxy_destroy((struct wl_proxy *)st->icon);
        color_surface_detach(st);
        if (st->decoration) {
            fdk__wl_proxy_marshal((struct wl_proxy *)st->decoration,
                             0 /* destroy */);
            fdk__wl_proxy_destroy((struct wl_proxy *)st->decoration);
        }
        drop_proxy(st->blur);
        drop_proxy(st->popup);
        drop_proxy((struct wl_proxy *)st->toplevel);
        fdk__wl_proxy_marshal((struct wl_proxy *)st->xdg_surface,
                         XDG_SURFACE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)st->xdg_surface);
        if (st->frame_cb)
            fdk__wl_proxy_destroy((struct wl_proxy *)st->frame_cb);
        if (win->gl_ctx || win->gl_area_ctx)
            fdk_gl_teardown(win); /* EGL surfaces outlive nothing */
        fdk__wl_proxy_marshal((struct wl_proxy *)st->surface, WL_SURFACE_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)st->surface);
        fdk__wl_display_flush(wl.display);
    }
    free(st);
    win->backend = NULL;
}

static void wl_window_set_title(fdk_window *win, const char *title)
{
    wl_window *st = wl_state(win);
    if (!st->toplevel) return;
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel, XDG_TOPLEVEL_SET_TITLE,
                     title);
    wl__flush_requests();
}

/* ------------------------------------------------------------ csd drags ---
 * Interactive move/resize goes through xdg_toplevel (the protocol has
 * no client-side window move: the compositor drives the drag). The
 * chrome's other buttons map to set_minimized and the maximize toggle.
 */

static void wl_deco_start(fdk_window *win, fdk__deco_action act)
{
    wl_window *st = wl_state(win);
    if (!wl.seat || !st->toplevel)
        return;
    uint32_t serial = wl.last_serial;
    if (getenv("FDK_CSD_DEBUG"))
        fprintf(stderr, "csd: xdg act=%d serial=%u seat=%u\n", (int)act,
                serial, (unsigned)(uintptr_t)wl.seat & 0xFFFF);
    uint32_t edges = 0;
    switch (act) {
    case FDK__DECO_ACT_MOVE:
        fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel, XDG_TOPLEVEL_MOVE,
                         wl.seat, serial);
        break;
    case FDK__DECO_ACT_RESIZE_NW:
        edges = XDG_TOPLEVEL_EDGE_TOP | XDG_TOPLEVEL_EDGE_LEFT;
        break;
    case FDK__DECO_ACT_RESIZE_N:
        edges = XDG_TOPLEVEL_EDGE_TOP;
        break;
    case FDK__DECO_ACT_RESIZE_NE:
        edges = XDG_TOPLEVEL_EDGE_TOP | XDG_TOPLEVEL_EDGE_RIGHT;
        break;
    case FDK__DECO_ACT_RESIZE_E:
        edges = XDG_TOPLEVEL_EDGE_RIGHT;
        break;
    case FDK__DECO_ACT_RESIZE_SE:
        edges = XDG_TOPLEVEL_EDGE_BOTTOM | XDG_TOPLEVEL_EDGE_RIGHT;
        break;
    case FDK__DECO_ACT_RESIZE_S:
        edges = XDG_TOPLEVEL_EDGE_BOTTOM;
        break;
    case FDK__DECO_ACT_RESIZE_SW:
        edges = XDG_TOPLEVEL_EDGE_BOTTOM | XDG_TOPLEVEL_EDGE_LEFT;
        break;
    case FDK__DECO_ACT_RESIZE_W:
        edges = XDG_TOPLEVEL_EDGE_LEFT;
        break;
    default:
        return;
    }
    if (edges)
        fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel, XDG_TOPLEVEL_RESIZE,
                         wl.seat, serial, edges);
    fdk__deco_drag_done(win); /* the compositor owns the pointer now */
    fdk__wl_display_flush(wl.display);
}

static void wl_minimize(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (!st->toplevel)
        return;
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                     XDG_TOPLEVEL_SET_MINIMIZED);
    fdk__wl_display_flush(wl.display);
}

static void wl_maximize(fdk_window *win, bool maximize)
{
    wl_window *st = wl_state(win);
    if (!st->toplevel || win->maximized == maximize)
        return;
    win->maximized = maximize; /* the next configure confirms it */
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                     maximize ? XDG_TOPLEVEL_SET_MAXIMIZED
                              : XDG_TOPLEVEL_UNSET_MAXIMIZED);
    fdk__wl_display_flush(wl.display);
}

/* copy the damaged rectangles of the canvas into the pool buffer
 * `idx` (the rows of each rect; the rest of the buffer keeps the frame
 * it already holds) */
static void copy_damage(wl_window *st, const fdk_color *pixels, fdk_canvas *cv, int idx,
                        const fdk_rect *rects, int n)
{
    size_t bufbytes = cv->stride * (size_t)cv->h;
    uint8_t *dst = (uint8_t *)st->pool->mem + (size_t)idx * bufbytes;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    for (int i = 0; i < n; i++) {
        const uint8_t *src =
            (const uint8_t *)pixels + (size_t)rects[i].y * cv->stride +
            (size_t)rects[i].x * 4;
        uint8_t *d = dst + (size_t)rects[i].y * cv->stride +
                     (size_t)rects[i].x * 4;
        size_t w4 = (size_t)rects[i].w * 4;
        if (w4 == cv->stride) {
            memcpy(d, src, w4 * (size_t)rects[i].h);
            continue;
        }
        for (int y = 0; y < rects[i].h; y++, src += cv->stride, d += cv->stride)
            memcpy(d, src, w4);
    }
#else
    (void)rects;
    (void)n;
    for (size_t i = 0; i < bufbytes / 4; i++)
        ((uint32_t *)dst)[i] = __builtin_bswap32(pixels[i]);
#endif
}

/* the damage-driven present. Frame pacing: while the compositor still
 * owes a frame this present is only remembered and runs when that
 * frame is shown — a loop that draws every iteration never renders
 * ahead of the display. Worker pipeline (fdk_set_render_threads > 0):
 * the canvas copy runs on the worker; the commit lands when the copy
 * retires (the next present or the next pump), one frame deep. */
static void wl_present_damage(fdk_window *win, const fdk_rect *rects,
                              int n)
{
    wl_window *st = wl_state(win);
    if (wl.fatal || n <= 0)
        return;
    if (!st->configured) {
        /* nothing is committed before the compositor's first configure
         * (an xdg_surface must not carry a buffer until it has one), so
         * the frame is kept — it counts as pending — and goes out on
         * the configure (fit_surface), whole, without the application
         * presenting again */
        queue_damage(st, rects, n);
        if (getenv("FDK_GPU_DEBUG"))
            fprintf(stderr, "gpu: present kept (waiting for the configure)\n");
        return;
    }
    fdk_rect merged[64];
    if (st->frame_queued && !st->frame_cb) {
        /* a frame kept from while the last one was on its way (its answer
         * came, but no pump or present has run since) goes out with this
         * one: the kept rectangles and this frame's together */
        queue_damage(st, rects, n);
        n = st->queued_n;
        for (int i = 0; i < n; i++)
            merged[i] = st->queued_rects[i];
        st->queued_n = 0;
        st->frame_queued = false;
        rects = merged;
    }
    if (win->gl_ctx || fdk__gl_recover(win)) {
        /* EGL owns the buffers and the swap is the commit. The frame
         * callback paces the swaps as it paces the CPU path's commits:
         * asked for before the commit that shows the frame, and while
         * the compositor owes one the damage waits in the queue. The
         * driver must not pace instead: the swap interval is 0 on this
         * backend, because a driver throttling inside eglSwapBuffers
         * waits there for a callback of its own, and a compositor that
         * withholds it (a hidden or unanswered window) blocked the
         * whole event loop in the swap. A scene draws itself through
         * GL, or into the canvas when the frame needs the CPU. */
        if (st->frame_cb) {
            queue_damage(st, rects, n);
            if (getenv("FDK_GPU_DEBUG"))
                fprintf(stderr, "gpu: present kept (waiting for the compositor's answer)\n");
            return;
        }
        request_frame(win);
        bool committed;
        if (win->scene && fdk__scene_gl_present(win, rects, n)) {
            committed = true;
        } else if (win->scene && fdk__scene_cpu_draw(win, win->scene, rects, n)) {
            /* the canvas was drawn whole: it is presented whole */
            fdk_rect whole = { 0, 0, win->canvas.w, win->canvas.h };
            committed = fdk_gl_present(win, &whole, 1);
        } else {
            committed = fdk_gl_present(win, rects, n);
        }
        if (!committed)
            cancel_frame(win); /* nothing was shown: no answer will come */
        if (getenv("FDK_GPU_DEBUG"))
            /* one line per present: the kept ones above, swapped or failed
             * here; a kept frame's commit (flush_queued) says so instead */
            fprintf(stderr, "gpu: %s %s\n", st->flushing ? "kept frame committed" : "present",
                    committed ? "swapped" : "failed");
        return;
    }
    bool pipelined = fdk__render_threads() > 0;
    if (pipelined)
        copy_retire(); /* the previous frame's copy: commit it now */
    if (st->frame_cb) {
        /* sent when the frame is shown (presents in between collapse,
         * but every changed area still goes out) */
        queue_damage(st, rects, n);
        return;
    }

    /* the surface's content is undefined until the first attach: the
     * first commit carries the whole canvas */
    fdk_rect all = { 0, 0, win->canvas.w, win->canvas.h };
    if (st->frames_committed == 0) {
        rects = &all;
        n = 1;
    }

    int idx = st->bufs[0]->busy ? 1 : 0;
    if (st->bufs[idx]->busy) {
        /* both busy: reap releases, then reuse buffer 0 as a fallback */
        fdk__wl_display_dispatch_pending(wl.display);
        idx = !st->bufs[0]->busy ? 0 : (!st->bufs[1]->busy ? 1 : 0);
    }

    /* an 8-bit canvas is its own pixels; a canvas in a colour space
     * gives the view the compositor is told about */
    const fdk_color *pixels = st->color_native ? fdk__canvas_view_native(&win->canvas)
                                                : fdk__canvas_view(&win->canvas);
    if (pipelined && copy_enqueue(win, pixels, rects, n, idx)) {
        st->bufs[idx]->busy = true; /* the worker fills it */
        return;                     /* commit lands on retire */
    }

    copy_damage(st, pixels, &win->canvas, idx, rects, n);
    commit_staged(win, idx, rects, n);
}

static void wl_present(fdk_window *win)
{
    fdk_rect full = { 0, 0, win->canvas.w, win->canvas.h };
    wl_present_damage(win, &full, 1);
}

static bool wl_frame_pending(fdk_window *win)
{
    wl_window *st = wl_state(win);
    return st->frame_cb != NULL || st->frame_queued;
}

/* ------------------------------------------------- worker copy pipeline ---
 * fdk_set_render_threads(>0): the canvas→upload-buffer copy of one
 * present runs on a worker while the application draws the next frame;
 * the next present (or the next idle pump) waits for that copy at most
 * once and commits the finished buffer. One job slot: the pipeline is
 * exactly one frame deep. The canvas is only read by the worker. */

#if FDK_HAVE_THREADS
#include <threads.h>

struct copy_job {
    fdk_window *win;
    const fdk_color *pixels; /* the canvas's 8-bit view to copy */
    fdk_rect rects[64];
    int n;
    int buf_idx;
    bool active;
    bool done;
};

static mtx_t job_mtx;
static cnd_t job_cv;   /* the worker: a job arrived */
static cnd_t done_cv;  /* the main thread: the job finished */
static struct copy_job g_job;
static bool job_sync_ready; /* mutexes + worker up */
static thrd_t copy_thread;
static bool copy_thread_up;

static int copy_worker(void *arg)
{
    (void)arg;
    for (;;) {
        mtx_lock(&job_mtx);
        while (!g_job.active)
            cnd_wait(&job_cv, &job_mtx);
        wl_window *st = wl_state(g_job.win);
        if (st && st->pool) {
            copy_damage(st, g_job.pixels, &g_job.win->canvas, g_job.buf_idx, g_job.rects,
                        g_job.n);
        }
        g_job.done = true;
        cnd_signal(&done_cv);
        mtx_unlock(&job_mtx);
        /* g_job.active stays set until the main thread retires it */
    }
    return 0;
}

static void copy_sync_init(void)
{
    if (job_sync_ready)
        return;
    mtx_init(&job_mtx, mtx_plain);
    cnd_init(&job_cv);
    cnd_init(&done_cv);
    if (thrd_create(&copy_thread, copy_worker, NULL) == thrd_success)
        copy_thread_up = true;
    job_sync_ready = true;
}

/* retire a finished job: the buffer it filled is committed now */
static void copy_retire(void)
{
    if (!job_sync_ready)
        return;
    mtx_lock(&job_mtx);
    while (g_job.active && !g_job.done)
        cnd_wait(&done_cv, &job_mtx);
    bool had = g_job.active && g_job.done;
    fdk_window *win = g_job.win;
    int idx = g_job.buf_idx;
    fdk_rect rects[64];
    int n = 0;
    if (had) {
        n = g_job.n;
        for (int i = 0; i < n; i++)
            rects[i] = g_job.rects[i];
        g_job.active = false;
        g_job.done = false;
    }
    mtx_unlock(&job_mtx);
    if (had)
        commit_staged(win, idx, rects, n);
}

/* enqueue the damaged rects of this present: the worker copies them
 * into buf idx while the application draws on; the commit happens when
 * the copy retires */
static bool copy_enqueue(fdk_window *win, const fdk_color *pixels,
                         const fdk_rect *rects, int n, int buf_idx)
{
    copy_sync_init();
    if (!copy_thread_up)
        return false; /* no worker: copy inline instead (caller handles) */
    mtx_lock(&job_mtx);
    g_job.win = win;
    g_job.pixels = pixels;
    int cn = n < 64 ? n : 64;
    for (int i = 0; i < cn; i++)
        g_job.rects[i] = rects[i];
    g_job.n = cn;
    g_job.buf_idx = buf_idx;
    g_job.done = false;
    g_job.active = true;
    cnd_signal(&job_cv);
    mtx_unlock(&job_mtx);
    return true;
}

/* retire only when the copy already finished (never blocks) */
static void copy_retire_if_done(void)
{
    if (!job_sync_ready)
        return;
    mtx_lock(&job_mtx);
    bool done = g_job.active && g_job.done;
    mtx_unlock(&job_mtx);
    if (done)
        copy_retire();
}

#else /* no threads.h: everything stays inline */

static void copy_retire(void) {}
static void copy_retire_if_done(void) {}
static bool copy_enqueue(fdk_window *win, const fdk_rect *rects, int n, int buf_idx)
{
    (void)win; (void)rects; (void)n; (void)buf_idx;
    return false; /* no worker: the caller copies inline */
}

#endif

/* ask the compositor for a frame callback: its answer paces the next
 * present (and ends an occlusion); one is pending at a time, always
 * requested before the commit that shows the frame it belongs to */
static void request_frame(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (st->frame_cb)
        return;
    st->frame_cb = (struct wl_callback *)fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)st->surface, WL_SURFACE_FRAME,
        &wl_callback_interface, NULL);
    if (st->frame_cb) {
        fdk__wl_proxy_add_listener((struct wl_proxy *)st->frame_cb,
                              (void (**)(void))&callback_listener_impl,
                              win);
        st->frame_cb_us = wl_us();
    }
}

/* a frame that was asked for but never committed (nothing to show): a
 * compositor answers callbacks when it repaints, so this one could wait
 * for good and stall the pacing */
static void cancel_frame(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (!st->frame_cb)
        return;
    fdk__wl_proxy_destroy((struct wl_proxy *)st->frame_cb);
    st->frame_cb = NULL;
    st->frame_cb_us = 0;
    /* the frame clock waited for the answer that will not come: the
     * present is over as far as it is concerned (its scheduled frame, or
     * the one the answer would have run, goes on) */
    fdk__frameclock_presented(win, 0);
}

/* the damage of a present made while the compositor still owes a frame:
 * kept for the frame_done answer, overlapping rectangles merged (each
 * one is removed before the re-scan so a rect never unions with itself:
 * that would spin forever) */
static void queue_damage(wl_window *st, const fdk_rect *rects, int n)
{
    for (int i = 0; i < n; i++) {
        fdk_rect r = rects[i];
        bool merged = true;
        while (merged) {
            merged = false;
            for (int k = 0; k < st->queued_n; k++) {
                fdk_rect *q = &st->queued_rects[k];
                if (r.x < q->x + q->w && q->x < r.x + r.w &&
                    r.y < q->y + q->h && q->y < r.y + r.h) {
                    int x0 = q->x < r.x ? q->x : r.x;
                    int y0 = q->y < r.y ? q->y : r.y;
                    int x1 = q->x + q->w > r.x + r.w ? q->x + q->w
                                                     : r.x + r.w;
                    int y1 = q->y + q->h > r.y + r.h ? q->y + q->h
                                                     : r.y + r.h;
                    r.x = x0;
                    r.y = y0;
                    r.w = x1 - x0;
                    r.h = y1 - y0;
                    st->queued_rects[k] = st->queued_rects[--st->queued_n];
                    merged = true;
                    break;
                }
            }
        }
        if (st->queued_n < 64) {
            st->queued_rects[st->queued_n++] = r;
        } else {
            /* the cap: everything collapses into one bounding box */
            int bx0 = r.x, by0 = r.y, bx1 = r.x + r.w, by1 = r.y + r.h;
            for (int k = 0; k < st->queued_n; k++) {
                fdk_rect *q = &st->queued_rects[k];
                if (q->x < bx0)
                    bx0 = q->x;
                if (q->y < by0)
                    by0 = q->y;
                if (q->x + q->w > bx1)
                    bx1 = q->x + q->w;
                if (q->y + q->h > by1)
                    by1 = q->y + q->h;
            }
            st->queued_rects[0] =
                (fdk_rect){ bx0, by0, bx1 - bx0, by1 - by0 };
            st->queued_n = 1;
        }
    }
    st->frame_queued = true;
}

/* the frame kept while the last one was on its way goes out (presents in
 * between collapsed into it); nothing to do while a callback is owed or
 * before the first configure */
static void flush_queued(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (!st->frame_queued || st->frame_cb || wl.fatal || !st->configured)
        return;
    st->frame_queued = false;
    int qn = st->queued_n;
    st->queued_n = 0;
    fdk_rect qr[64];
    for (int i = 0; i < qn; i++)
        qr[i] = st->queued_rects[i];
    commit_kept(win, qr, qn);
}

/* a kept frame goes out: the same present path, marked as the commit of
 * a frame the application presented earlier (FDK_GPU_DEBUG tells the
 * two apart) */
static void commit_kept(fdk_window *win, const fdk_rect *rects, int n)
{
    wl_window *st = wl_state(win);
    st->flushing = true;
    wl_present_damage(win, rects, n);
    st->flushing = false;
}

/* after every event of a batch was dispatched */
static void flush_queued_all(void)
{
    for (fdk_window *w = fdk__window_list; w; w = w->next)
        flush_queued(w);
}

/* attach + damage + commit of a buffer whose copy is complete (the
 * shared tail of the inline and the pipelined present) */
static void commit_staged(fdk_window *win, int idx, const fdk_rect *rects,
                          int n)
{
    wl_window *st = wl_state(win);
    if (!st->configured || !st->pool || wl.fatal)
        return;
    fdk__wl_proxy_marshal((struct wl_proxy *)st->surface, WL_SURFACE_ATTACH,
                     st->bufs[idx]->proxy, 0, 0);
    for (int i = 0; i < n; i++) {
        fdk__wl_proxy_marshal((struct wl_proxy *)st->surface,
                         WL_SURFACE_DAMAGE_BUFFER, rects[i].x, rects[i].y,
                         rects[i].w, rects[i].h);
    }
    request_frame(win);
    fdk__wl_proxy_marshal((struct wl_proxy *)st->surface, WL_SURFACE_COMMIT);
    st->bufs[idx]->busy = true;
    st->frames_committed++;
    fdk__wl_display_flush(wl.display);
}

static void keyboard_repeat(uint64_t now)
{
    if (wl_kbd.due && now >= wl_kbd.due && wl.kbd_focus) {
        wl_kbd.due = now + wl_kbd.interval;
        keyboard_key(NULL, wl.keyboard, wl.last_serial, 0, wl_kbd.repeating, 2);
    }
}

static void wl_pump(int timeout_ms)
{
    wl_check_occlusion();
    if (wl.fatal)
        return;

    /* a staged copy that already finished commits now: the frame goes
     * out without waiting for the next present */
    copy_retire_if_done();

    /* dispatch events libwayland already read; if listeners fired, return
     * so the application can drain the FDK queue before blocking */
    int n = fdk__wl_display_dispatch_pending(wl.display);
    if (n == -1)
        goto err;
    if (n > 0) {
        /* frames kept while a callback was owed go out now that every
         * event of the batch (a configure above all) has been applied */
        flush_queued_all();
        fdk__wl_display_flush(wl.display);
        return;
    }

    /* flush our requests; EAGAIN means poll must include POLLOUT */
    int rc = fdk__wl_display_flush(wl.display);
    if (rc == -1 && errno != EAGAIN)
        goto err;

    struct pollfd pfds[2+sizeof writers/sizeof *writers];
    nfds_t nfds = 1;
    pfds[0].fd = fdk__wl_display_get_fd(wl.display);
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;
    if (rc == -1)
        pfds[0].events |= POLLOUT;
    if (wl_wake_fd >= 0) {
        pfds[1].fd = wl_wake_fd;
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;
        nfds = 2;
    }
    nfds_t first_writer=nfds;
    for (size_t i=0;i<sizeof writers/sizeof *writers;i++)
        if (writers[i].data) pfds[nfds++]=(struct pollfd){.fd=writers[i].fd,.events=POLLOUT};
    if (wl_kbd.due) {
        uint64_t now = fdk_time_ms();
        int remaining = now >= wl_kbd.due ? 0 : (int)(wl_kbd.due - now);
        if (timeout_ms < 0 || remaining < timeout_ms) timeout_ms = remaining;
    }
    int pr = poll(pfds, nfds, timeout_ms < 0 ? -1 : timeout_ms);
    if (pr < 0) {
        if (errno == EINTR)
            return;
        goto err;
    }
    if (pr == 0) {
        keyboard_repeat(fdk_time_ms());
        return;
    }
    for (size_t i=0;i<sizeof writers/sizeof *writers;i++)
        if (writers[i].data && pfds[first_writer++].revents) drain_writer(&writers[i]);
    if (wl_wake_fd>=0 && (pfds[1].revents & POLLIN))
        fdk__wake_drain(wl_wake_fd); /* a job finished: the caller polls */
    /* only the display fd may send us into libwayland: its dispatch
     * blocks when nothing was read, and a wake byte is not protocol */
    if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
        if (fdk__wl_display_dispatch(wl.display) == -1)
            goto err;
        flush_queued_all();
        /* what the listeners asked for goes out at once: an ack of the
         * configure they just applied, a pong — a client that exits on
         * the close request of the same batch would otherwise take them
         * with it */
        wl__flush_requests();
        return;
    }
    keyboard_repeat(fdk_time_ms());
    if (pfds[0].revents & POLLOUT) {
        if (fdk__wl_display_flush(wl.display) == -1 && errno != EAGAIN)
            goto err;
    }
    return;

err:
    {
        int err = fdk__wl_display_get_error(wl.display);
        wl_fatal("wayland: connection error (%s)",
                 err ? strerror(err) : "compositor closed the connection");
    }
}

/* wl_output subpixel orders: 2 = rgb (red leftmost), 3 = bgr; the rest
 * (unknown, none, the vertical orders) are grayscale to FDK. Known once
 * the bound output's geometry arrived — the init roundtrip collects it */
static fdk_subpixel wl_subpixel(void)
{
    if (wl.output_subpixel == 2)
        return FDK_SUBPIXEL_RGB;
    if (wl.output_subpixel == 3)
        return FDK_SUBPIXEL_BGR;
    return FDK_SUBPIXEL_NONE;
}

static const fdk_backend wayland_backend = {
    .name = "wayland",
    .init = wl_backend_init,
    .shutdown = wl_backend_shutdown,
    .window_create = wl_window_create,
    .window_destroy = wl_window_destroy,
    .window_set_title = wl_window_set_title,
    .window_set_cursor = wl_set_cursor,
    .present = wl_present,
    .pump = wl_pump,
    .set_wake_fd = wl_set_wake_fd,
    .window_minimize = wl_minimize,
    .window_maximize = wl_maximize,
    .present_damage = wl_present_damage,
    .frame_pending = wl_frame_pending,
    .clipboard_set = wl_clipboard_set,
    .clipboard_get = wl_clipboard_get,
    .clipboard_read = wl_read_text,
    .clipboard_set_formats = wl_clipboard_set_formats,
    .clipboard_get_format = wl_clipboard_get_format,
    .clipboard_formats = wl_clipboard_formats,
    .supports = wl_supports,
    .input_seat_count = wl_input_seat_count,
    .pointer_constraint = wl_pointer_constraint,
    .pointer_relative = wl_pointer_relative,
    .primary_set = wl_primary_set,
    .primary_get = wl_primary_get,
    .drag_start = wl_drag_start,
    .subpixel = wl_subpixel,
    .gl_area_init = wl_gl_area_init,
    .gl_reinit = wl_gl_reinit,
    .color_space_supported = wl_color_space_supported,
};

const fdk_backend *fdk__wayland_backend(void)
{
    return &wayland_backend;
}

#else
typedef int fdk_wayland_backend_disabled; /* backend compiled out */
#endif /* FDK_HAVE_WAYLAND (the backend body) */

/* the D2 window_ext helpers share the backend's own guard: without
 * Wayland there is no wl state to reach and window_ext.c compiles its
 * FDK_HAVE_WAYLAND dispatches out anyway */
#ifdef FDK_HAVE_WAYLAND

/* ------------------------------------------------- D2 (window_ext.c) ---
 * The Wayland half of the window-management API: fullscreen/min/max/
 * parent through xdg_toplevel, outputs from the bound wl_outputs. The
 * compositor owns placement and stacking — those requests return the
 * honest failure instead of pretending. */
enum {
    XDG_TOPLEVEL_SET_PARENT = 1,
    XDG_TOPLEVEL_SET_MAX_SIZE = 7,
    XDG_TOPLEVEL_SET_FULLSCREEN = 11,
    XDG_TOPLEVEL_UNSET_FULLSCREEN = 12,
};

/* B8: the public input region, system move/resize and fullscreen on
 * one chosen output. Stacking, grouping and activation are the
 * compositor's alone: no protocol this build binds offers them, so
 * those stay honest failures in window_ext.c. */

int fdk__wl_window_input_region(fdk_window *win, const int *rects,
                                unsigned n, bool reset)
{
    if (!win || !win->backend) {
        fdk__set_error("set_input_region: no window");
        return -1;
    }
    if (!rects && n) {
        fdk__set_error("set_input_region: bad argument");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->surface || !wl.compositor) {
        fdk__set_error("set_input_region: the surface is not up yet");
        return -1;
    }
    if (n > 4096) {
        fdk__set_error("set_input_region: too many rectangles");
        return -1;
    }
    if (reset) {
        /* no region object at all: the whole surface takes input */
        fdk__wl_proxy_marshal((struct wl_proxy *)st->surface,
                              5 /* wl_surface.set_input_region */,
                              NULL);
        return 0;
    }
    /* n == 0 is the empty region: an empty wl_region is still an
     * object, so every click falls through */
    struct wl_proxy *region = fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.compositor, 1 /* wl_compositor.create_region */,
        &wl_region_interface, NULL, NULL);
    if (!region) {
        fdk__set_error("set_input_region: out of memory");
        return -1;
    }
    for (unsigned i = 0; i < n; i++)
        fdk__wl_proxy_marshal(region, 1 /* wl_region.add */,
                              (int32_t)rects[i * 4],
                              (int32_t)rects[i * 4 + 1],
                              (int32_t)rects[i * 4 + 2],
                              (int32_t)rects[i * 4 + 3]);
    fdk__wl_proxy_marshal((struct wl_proxy *)st->surface,
                          5 /* wl_surface.set_input_region */, region);
    fdk__wl_proxy_marshal(region, 0 /* wl_region.destroy */);
    fdk__wl_proxy_destroy(region); /* the request went out; free the
                                     * client-side proxy too */
    return 0;
}

/* the public system move/resize reuses the chrome's drag path (the
 * same xdg_toplevel.move/resize requests the CSD edges send) */
int fdk__wl_window_system_drag(fdk_window *win, int edge)
{
    static const fdk__deco_action acts[8] = {
        FDK__DECO_ACT_RESIZE_N, FDK__DECO_ACT_RESIZE_NE,
        FDK__DECO_ACT_RESIZE_E, FDK__DECO_ACT_RESIZE_SE,
        FDK__DECO_ACT_RESIZE_S, FDK__DECO_ACT_RESIZE_SW,
        FDK__DECO_ACT_RESIZE_W, FDK__DECO_ACT_RESIZE_NW,
    };
    if (!win || !win->backend) {
        fdk__set_error("system move/resize: no window");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel || !wl.seat) {
        fdk__set_error("system move/resize: no toplevel or seat yet");
        return -1;
    }
    if (edge < 0)
        wl_deco_start(win, FDK__DECO_ACT_MOVE);
    else if (edge <= 7)
        wl_deco_start(win, acts[edge]);
    else {
        fdk__set_error("system_resize: bad edge");
        return -1;
    }
    return 0;
}

/* the pending activation: one token at a time. fdk_window_activate
 * commits a token; when the compositor answers done, the token is
 * spent on the requesting window's surface in the done handler. */
static struct {
    struct wl_proxy *token;
    fdk_window *win;
} wl_pending_activation;

static void activation_token_done(void *data, struct wl_proxy *proxy,
                                 uint32_t serial, const char *token)
{
    (void)data;
    (void)serial;
    if (proxy != wl_pending_activation.token || !wl_pending_activation.win
        || !token || !token[0])
        return;
    wl_window *st = wl_pending_activation.win->backend;
    if (st && st->surface)
        fdk__wl_proxy_marshal(wl.activation, 1 /* activate */, token,
                             st->surface);
    fdk__wl_proxy_destroy(wl_pending_activation.token);
    wl_pending_activation.token = NULL;
    wl_pending_activation.win = NULL;
}

static const struct {
    void (*done)(void *data, struct wl_proxy *proxy, uint32_t serial,
                 const char *token);
} activation_token_listener_impl = {
    activation_token_done
};

static void wl_activation_teardown(void)
{
    if (wl_pending_activation.token) {
        /* a client that never pumped the done event still owns its
         * token proxy */
        fdk__wl_proxy_destroy(wl_pending_activation.token);
        wl_pending_activation.token = NULL;
        wl_pending_activation.win = NULL;
    }
}

int fdk__wl_window_activate(fdk_window *win)
{
    if (!win || !win->backend) {
        fdk__set_error("activate: no window");
        return -1;
    }
    if (!wl.activation) {
        if (!wl.activation_name) {
            fdk__set_error("activate: this compositor offers no "
                           "xdg-activation protocol");
            return -1;
        }
        wl.activation = fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.registry, WL_REGISTRY_BIND,
            &xdg_activation_v1_interface, wl.activation_name,
            "xdg_activation_v1", 1u, NULL);
        if (!wl.activation) {
            fdk__set_error("activate: binding xdg_activation_v1 failed");
            return -1;
        }
    }
    if (wl_pending_activation.token) {
        fdk__set_error("activate: an activation token is already "
                       "pending");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->surface) {
        fdk__set_error("activate: the surface is not up yet");
        return -1;
    }
    struct wl_proxy *token = fdk__wl_proxy_marshal_constructor(
        wl.activation, 0 /* get_activation_token */,
        &xdg_activation_token_v1_interface, NULL, NULL);
    if (!token) {
        fdk__set_error("activate: out of memory");
        return -1;
    }
    wl_pending_activation.token = token;
    wl_pending_activation.win = win;
    fdk__wl_proxy_add_listener(token,
                               (void (**)(void))&activation_token_listener_impl,
                               NULL);
    fdk__wl_proxy_marshal(token, 0 /* set_title */,
                          "fdk window activation");
    fdk__wl_proxy_marshal(token, 2 /* commit */);
    return 0; /* activate goes out when the done event arrives */
}

int fdk__wl_window_fullscreen_on(fdk_window *win, fdk_output *out)
{
    if (!win || !win->backend || !out) {
        fdk__set_error("fullscreen_on: bad argument");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel) {
        fdk__set_error("fullscreen_on: no toplevel yet");
        return -1;
    }
    /* match the output description back to the bound proxy: the
     * request carries the wl_output object itself */
    struct wl_output *proxy = NULL;
    for (int i = 0; i < wl.n_outputs; i++)
        if (wl.outputs[i].x == out->x && wl.outputs[i].y == out->y
            && wl.outputs[i].w == out->width
            && wl.outputs[i].h == out->height
            && wl.outputs[i].scale == out->scale) {
            proxy = wl.outputs[i].proxy;
            break;
        }
    if (!proxy) {
        fdk__set_error("fullscreen_on: no such wl_output is bound");
        return -1;
    }
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                         XDG_TOPLEVEL_SET_FULLSCREEN, proxy);
    return 0;
}

int fdk__wl_window_fullscreen(fdk_window *win, bool on);
int fdk__wl_window_fullscreen(fdk_window *win, bool on)
{
    if (!win || !win->backend) {
        fdk__set_error("fullscreen: no window");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel) return -1;
    if (on) {
        /* set_fullscreen(output?) — the optional output may be NULL
         * (fullscreen on the current one), but this libwayland
         * rejects a NULL object argument, so the bound output is
         * sent; without one bound the request cannot go out */
        if (!wl.output) {
            fdk__set_error("fullscreen: no wl_output bound (this "
                           "libwayland refuses a NULL output argument)");
            return -1;
        }
        fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                         XDG_TOPLEVEL_SET_FULLSCREEN,
                         (struct wl_output *)wl.output);
    } else {
        fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                         XDG_TOPLEVEL_UNSET_FULLSCREEN);
    }
    wl__flush_requests();
    return 0;
}

int fdk__wl_window_min_size(fdk_window *win, int w, int h);
int fdk__wl_window_min_size(fdk_window *win, int w, int h)
{
    if (!win || !win->backend || w <= 0 || h <= 0) {
        fdk__set_error("min size: no window or bad size");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel) return -1;
    int edge = win->resizable ? FDK_DECO_EDGE_PX : FDK_DECO_EDGE_FIXED_PX;
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                     XDG_TOPLEVEL_SET_MIN_SIZE, w + 2 * edge,
                     h + FDK_DECO_TITLE_PX + edge);
    wl__flush_requests();
    return 0;
}

/* set the toplevel icon: a one-shot shm pool with the ARGB pixels,
 * add_buffer on a fresh xdg_toplevel_icon_v1, set_icon on the manager
 * (the toplevel + the icon). The pool and buffer deliberately leak
 * for the window's lifetime — the protocol requires the buffer to
 * outlive the icon and its contents to stay unmodified. Returns -1
 * with fdk_last_error() when the compositor did not expose the
 * toplevel-icon protocol (the honest failure, never a pretend one). */
int fdk__wl_window_set_icon(fdk_window *win, const uint32_t *argb,
                             int w, int h);
int fdk__wl_window_set_icon(fdk_window *win, const uint32_t *argb,
                             int w, int h)
{
    if (!win || !win->backend || !argb || w <= 0 || h <= 0) {
        fdk__set_error("set_icon: bad window or image");
        return -1;
    }
    if (!wl.icon_mgr) {
        fdk__set_error("set_icon: the compositor has no "
                       "xdg_toplevel_icon_manager_v1 (the protocol is "
                       "not exposed)");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel) return -1;
    /* a fresh icon per set call; a previous one is destroyed after the
     * replacement is in place (the protocol allows re-setting) */
    struct xdg_toplevel_icon_v1 *icon =
        (struct xdg_toplevel_icon_v1 *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.icon_mgr, ICON_MGR_CREATE_ICON,
            &xdg_toplevel_icon_v1_if_final, NULL);
    if (!icon) {
        fdk__set_error("set_icon: create_icon failed");
        return -1;
    }
    /* the buffer: one-shot pool (the icon is set once, never redrawn;
     * the pixels must stay unmodified, so no reuse pool) */
    size_t bufbytes = (size_t)w * 4u * (size_t)h;
    int fd = memfd_create("fdk-icon", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)bufbytes) != 0) {
        if (fd >= 0)
            close(fd);
        fdk__set_error("set_icon: shared memory setup failed");
        fdk__wl_proxy_destroy((struct wl_proxy *)icon);
        return -1;
    }
    void *mem = mmap(NULL, bufbytes, PROT_READ | PROT_WRITE, MAP_SHARED,
                     fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        fdk__set_error("set_icon: mmap failed");
        fdk__wl_proxy_destroy((struct wl_proxy *)icon);
        return -1;
    }
    memcpy(mem, argb, bufbytes);
    struct wl_shm_pool *pool =
        (struct wl_shm_pool *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)wl.shm, WL_SHM_CREATE_POOL,
            &wl_shm_pool_interface, NULL, fd, (int32_t)bufbytes, NULL);
    close(fd); /* the pool holds its own reference */
    munmap(mem, bufbytes);
    if (!pool) {
        fdk__set_error("set_icon: create_pool failed");
        fdk__wl_proxy_destroy((struct wl_proxy *)icon);
        return -1;
    }
    struct wl_buffer *buf =
        (struct wl_buffer *)fdk__wl_proxy_marshal_constructor(
            (struct wl_proxy *)pool, WL_SHM_POOL_CREATE_BUFFER,
            &wl_buffer_interface, NULL, 0, (int32_t)w, (int32_t)h,
            (int32_t)(w * 4), WL_SHM_ARGB8888, NULL);
    if (!buf) {
        fdk__wl_proxy_marshal((struct wl_proxy *)pool, WL_SHM_POOL_DESTROY);
        fdk__wl_proxy_destroy((struct wl_proxy *)pool);
        fdk__set_error("set_icon: buffer creation failed");
        fdk__wl_proxy_destroy((struct wl_proxy *)icon);
        return -1;
    }
    fdk__wl_proxy_marshal((struct wl_proxy *)icon, ICON_REQ_ADD_BUFFER, buf, 1);
    fdk__wl_proxy_marshal((struct wl_proxy *)wl.icon_mgr, ICON_MGR_SET_ICON,
                     st->toplevel, icon);
    fdk__wl_proxy_marshal((struct wl_proxy *)pool, WL_SHM_POOL_DESTROY);
    fdk__wl_proxy_destroy((struct wl_proxy *)pool);
    fdk__wl_proxy_destroy((struct wl_proxy *)buf);
    wl__flush_requests();
    /* swap: destroy the previous icon now that the new one is set */
    if (st->icon)
        fdk__wl_proxy_destroy((struct wl_proxy *)st->icon);
    st->icon = icon;
    return 0;
}

int fdk__wl_window_max_size(fdk_window *win, int w, int h);
int fdk__wl_window_max_size(fdk_window *win, int w, int h)
{
    if (!win || !win->backend || w <= 0 || h <= 0) {
        fdk__set_error("max size: no window or bad size");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel) return -1;
    int edge = win->resizable ? FDK_DECO_EDGE_PX : FDK_DECO_EDGE_FIXED_PX;
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                     XDG_TOPLEVEL_SET_MAX_SIZE, w + 2 * edge,
                     h + FDK_DECO_TITLE_PX + edge);
    wl__flush_requests();
    return 0;
}

int fdk__wl_window_transient(fdk_window *win, fdk_window *parent);
int fdk__wl_window_transient(fdk_window *win, fdk_window *parent)
{
    if (!win || !win->backend) {
        fdk__set_error("transient: no window");
        return -1;
    }
    wl_window *st = win->backend;
    if (!st->toplevel) return -1;
    void *parent_proxy=NULL;
    if (parent) {
        if (!parent->backend || parent==win) return -1;
        parent_proxy=((wl_window *)parent->backend)->toplevel;
        if (!parent_proxy) return -1;
    }
    fdk__wl_proxy_marshal((struct wl_proxy *)st->toplevel,
                     XDG_TOPLEVEL_SET_PARENT, parent_proxy);
    wl__flush_requests();
    return 0;
}

int fdk__wl_on_output(const fdk_window *win, int index)
{
    const wl_window *st = win->backend;
    if (!st || index < 0 || index >= wl.n_outputs) return -1;
    return !!(st->entered & (1u << index));
}

int fdk__wl_output_count(void);
int fdk__wl_output_count(void)
{
    return wl.n_outputs > 0 ? wl.n_outputs : 1;
}

int fdk__wl_output_at(int index, fdk_output *out);
int fdk__wl_output_at(int index, fdk_output *out)
{
    if (!out || index < 0 || index >= (wl.n_outputs > 0 ? wl.n_outputs : 1)) {
        fdk__set_error("outputs: no such output");
        return -1;
    }
    if (wl.n_outputs > 0) {
        out->x = wl.outputs[index].x;
        out->y = wl.outputs[index].y;
        out->width = wl.outputs[index].w;
        out->height = wl.outputs[index].h;
        out->scale = wl.outputs[index].scale > 0 ? wl.outputs[index].scale : 1;
        return 0;
    }
    /* nothing bound yet (the registry never delivered one): an honest
     * single unknown output */
    out->x = out->y = 0;
    out->width = out->height = 0;
    out->scale = 1;
    return 0;
}
#endif /* FDK_HAVE_WAYLAND (D2 helpers) */
