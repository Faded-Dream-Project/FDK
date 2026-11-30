/*
 * FDK wire probe 2 — development utility, NOT part of the toolkit.
 *
 * Settles how wl_proxy_marshal_constructor consumes varargs for a request
 * whose signature has new_id BEFORE an object argument ("no" — e.g.
 * xdg_wm_base.get_xdg_surface(id, surface)): does the 'n' arg consume a
 * vararg or not? The two candidate call shapes are both executed against a
 * socket we control, and the wire bytes show which one marshals correctly.
 *
 * cc -std=c11 -Wall -Wextra -o wire_probe2 wire_probe2.c -ldl
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct wl_proxy;
struct wl_display;
struct wl_region;
struct wl_output;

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

static struct wl_display *(*wl_display_connect)(const char *);
static void (*wl_display_disconnect)(struct wl_display *);
static int (*wl_display_dispatch)(struct wl_display *);
static int (*wl_display_flush)(struct wl_display *);
static int (*wl_display_roundtrip)(struct wl_display *);
static struct wl_proxy *(*wl_proxy_marshal_constructor)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, ...);
static void (*wl_proxy_marshal)(struct wl_proxy *, uint32_t, ...);
static int (*wl_proxy_add_listener)(struct wl_proxy *, void (**)(void), void *);

/* --- minimal interface definitions (same shapes FDK's backend uses) --- */

static const struct wl_interface wl_registry_interface, wl_callback_interface,
    wl_surface_interface, wl_region_interface, wl_compositor_interface,
    xdg_wm_base_interface, xdg_positioner_interface, xdg_surface_interface,
    xdg_toplevel_interface, wl_output_interface;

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

static const struct wl_message callback_events[] = {
    { "done", "u", NULL },
};
static const struct wl_interface wl_callback_interface = {
    "wl_callback", 1, 0, NULL, 1, callback_events,
};

static const struct wl_interface *t_compositor_surface[] = {
    &wl_surface_interface
};
static const struct wl_message compositor_requests[] = {
    { "create_surface", "n", t_compositor_surface },
    { "create_region", "n", NULL },
};
static const struct wl_interface wl_compositor_interface = {
    "wl_compositor", 4, 2, compositor_requests, 0, NULL,
};

static const struct wl_interface *t_surface_attach[] = {
    &wl_surface_interface, NULL, NULL
};
static const struct wl_message surface_requests[] = {
    { "destroy", "", NULL },
    { "attach", "oii", t_surface_attach },
    { "commit", "", NULL },
};
static const struct wl_interface wl_surface_interface = {
    "wl_surface", 4, 3, surface_requests, 0, NULL,
};
static const struct wl_interface wl_region_interface = {
    "wl_region", 1, 0, NULL, 0, NULL,
};
static const struct wl_interface wl_output_interface = {
    "wl_output", 1, 0, NULL, 0, NULL,
};

static const struct wl_interface *t_wm_base_xdg_surface[] = {
    &wl_surface_interface, &xdg_surface_interface
};
static const struct wl_message wm_base_requests[] = {
    { "destroy", "", NULL },
    { "create_positioner", "n", NULL },
    { "get_xdg_surface", "on", t_wm_base_xdg_surface },
    { "ping", "u", NULL },
    { "pong", "u", NULL },
};
static const struct wl_message wm_base_events[] = {
    { "ping", "u", NULL },
};
static const struct wl_interface xdg_wm_base_interface = {
    "xdg_wm_base", 1, 5, wm_base_requests, 1, wm_base_events,
};
static const struct wl_interface xdg_positioner_interface = {
    "xdg_positioner", 1, 0, NULL, 0, NULL,
};
static const struct wl_interface *t_xdg_toplevel[] = {
    &xdg_toplevel_interface
};
static const struct wl_message xdg_surface_requests[] = {
    { "destroy", "", NULL },
    { "get_toplevel", "n", t_xdg_toplevel },
};
static const struct wl_interface xdg_surface_interface = {
    "xdg_surface", 1, 2, xdg_surface_requests, 0, NULL,
};
static const struct wl_interface xdg_toplevel_interface = {
    "xdg_toplevel", 1, 0, NULL, 0, NULL,
};

/* --- globals tracking --- */

static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_xdg_wm_base *wm_base;
static bool have_compositor, have_wm_base;

#define REGISTRY_PROXY (struct wl_proxy *)registry

static void on_global(void *data, struct wl_proxy *r, uint32_t name,
                      const char *interface, uint32_t version)
{
    (void)data;
    (void)r;
    if (strcmp(interface, "wl_compositor") == 0 && !compositor) {
        compositor = (struct wl_compositor *)wl_proxy_marshal_constructor(
            REGISTRY_PROXY, 0, &wl_compositor_interface, name,
            "wl_compositor", version < 4 ? version : 4, NULL);
        have_compositor = !!compositor;
    } else if (strcmp(interface, "xdg_wm_base") == 0 && !wm_base) {
        wm_base = (struct wl_xdg_wm_base *)wl_proxy_marshal_constructor(
            REGISTRY_PROXY, 0, &xdg_wm_base_interface, name, "xdg_wm_base",
            1u, NULL);
        have_wm_base = !!wm_base;
    }
}

int main(void)
{
    void *lib = dlopen("libwayland-client.so.0", RTLD_NOW);
    if (!lib) {
        fprintf(stderr, "probe2: %s\n", dlerror());
        return 1;
    }
#define SYM(x) *(void **)&(x) = dlsym(lib, #x)
    SYM(wl_display_connect);
    SYM(wl_display_disconnect);
    SYM(wl_display_dispatch);
    SYM(wl_display_flush);
    SYM(wl_display_roundtrip);
    SYM(wl_proxy_marshal_constructor);
    SYM(wl_proxy_marshal);
    SYM(wl_proxy_add_listener);
#undef SYM

    struct wl_display *display = wl_display_connect("fdk-probe2");
    if (!display) {
        fprintf(stderr, "probe2: connect failed\n");
        return 1;
    }

    registry = (struct wl_registry *)wl_proxy_marshal_constructor(
        (struct wl_proxy *)display, 1, &wl_registry_interface, NULL);
    void (*listener[2])(void) = { (void (*)(void))on_global, NULL };
    wl_proxy_add_listener((struct wl_proxy *)registry,
                          (void (**)(void))listener, NULL);

    while (!have_compositor || !have_wm_base)
        wl_display_dispatch(display);

    struct wl_surface *surface = (struct wl_surface *)wl_proxy_marshal_constructor(
        (struct wl_proxy *)compositor, 0, &wl_surface_interface, NULL);
    printf("probe2: create_surface(\"n\") with only the trailing NULL -> %p\n",
           (void *)surface);
    fflush(stdout);

    /*
     * Variant A: the way wayland-scanner-generated inline functions call it
     * for get_xdg_surface("no"): (surface, NULL).
     */
    struct xdg_surface_probe *a =
        (struct xdg_surface_probe *)wl_proxy_marshal_constructor(
            (struct wl_proxy *)wm_base, 2, &xdg_surface_interface, surface,
            NULL);
    printf("probe2: variant A get_xdg_surface(surface, NULL) -> %p\n",
           (void *)a);
    fflush(stdout);

    /*
     * Variant B: (NULL, surface, NULL) — expected to FAIL: arg 0 ('o')
     * would receive NULL. Kept behind FDK_PROBE2_B to keep the connection
     * valid in the default run.
     */
    if (getenv("FDK_PROBE2_B")) {
        struct xdg_surface_probe *b =
            (struct xdg_surface_probe *)wl_proxy_marshal_constructor(
                (struct wl_proxy *)wm_base, 2, &xdg_surface_interface, NULL,
                surface, NULL);
        printf("probe2: variant B get_xdg_surface(NULL, surface, NULL) -> %p\n",
               (void *)b);
        fflush(stdout);
    }

    int fr = wl_display_flush(display);
    printf("probe2: wl_display_flush -> %d\n", fr);
    fflush(stdout);
    sleep(1);
    wl_display_disconnect(display);
    return 0;
}
