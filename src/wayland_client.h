/*
 * FDK — libwayland-client ABI subset, loaded at runtime.
 *
 * FDK 1.x uses libwayland-client as its Wayland dependency. It is loaded
 * with dlopen instead of linked, so building FDK needs no wayland headers
 * and libfdk keeps no link-time dependencies; on a Wayland system the
 * library is always present (it is the compositor's own client library),
 * and if it is missing FDK reports a clean error instead of failing to
 * load. The structs and prototypes below mirror the public, stable
 * libwayland ABI (wayland-util.h / wayland-client.h).
 *
 * FDK 2.0 will talk to the compositor over the socket directly (and to the
 * X server as well) — see Roadmap.md, "Version strategy".
 */
#ifndef FDK_WAYLAND_CLIENT_H
#define FDK_WAYLAND_CLIENT_H

struct wl_proxy;
struct wl_display;
struct wl_region;
struct wl_output;

struct wl_array {
    size_t size;
    size_t alloc;
    void *data;
};

struct wl_message {
    const char *name;
    const char *signature;
    const struct wl_interface **types;
};

struct wl_interface {
    const char *name;
    int version;
    int method_count;
    const struct wl_message *methods;
    int event_count;
    const struct wl_message *events;
};

/*
 * Loaded by fdk__wayland_client_load() (defined in platform_wayland.c).
 * The pointers carry an fdk__wl_ prefix — NOT the bare libwayland names.
 * They are globals, and as wl_display_connect & friends they were
 * EXPORTED from libfdk.so: any process linking both libraries got
 * libfdk's (still-NULL) variable interposed over the real
 * libwayland-client, and wl_display_connect() crashed on the call
 * through the null pointer. The prefix (plus -fvisibility=hidden, see
 * FDK_API in fdk.h) makes that class of clash impossible.
 */
extern struct wl_display *(*fdk__wl_display_connect)(const char *name);
extern void (*fdk__wl_display_disconnect)(struct wl_display *display);
extern int (*fdk__wl_display_get_fd)(struct wl_display *display);
extern int (*fdk__wl_display_dispatch)(struct wl_display *display);
extern int (*fdk__wl_display_dispatch_pending)(struct wl_display *display);
extern int (*fdk__wl_display_flush)(struct wl_display *display);
extern int (*fdk__wl_display_roundtrip)(struct wl_display *display);
extern int (*fdk__wl_display_get_error)(struct wl_display *display);
extern struct wl_proxy *(*fdk__wl_proxy_marshal_constructor)(
    struct wl_proxy *proxy, uint32_t opcode,
    const struct wl_interface *interface, ...);
extern void (*fdk__wl_proxy_marshal)(struct wl_proxy *proxy, uint32_t opcode, ...);
extern int (*fdk__wl_proxy_add_listener)(struct wl_proxy *proxy,
                                    void (**implementation)(void), void *data);
extern void (*fdk__wl_proxy_set_user_data)(struct wl_proxy *proxy, void *data);
extern void *(*fdk__wl_proxy_get_user_data)(struct wl_proxy *proxy);
extern void (*fdk__wl_proxy_destroy)(struct wl_proxy *proxy);

/* dlopen + dlsym the library; returns 0 on success (idempotent). */
int fdk__wayland_client_load(void);

#endif /* FDK_WAYLAND_CLIENT_H */
