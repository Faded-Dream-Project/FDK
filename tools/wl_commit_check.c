/*
 * wl_commit_check.c — development utility (not part of the toolkit).
 *
 * Drives the REFERENCE libwayland-client (dlopen'd, exactly like FDK's
 * backend) through a real-protocol surface lifecycle: bind wl_compositor
 * v3, create a surface, attach a wl_shm buffer, damage, frame, commit.
 * The Python driver (wl_commit_check.py) plays the compositor with the
 * REAL wl_surface opcode order and asserts:
 *   - every request lands with the opcode libwayland itself emitted
 *     (attach=1, damage=2, frame=3, commit=6 — the historic failure
 *     mode was the first commit being silently dropped),
 *   - the frame callback object the constructor returns matches the id
 *     on the wire.
 * This validates the exact marshaling path FDK uses
 * (wl_proxy_marshal_constructor + wl_proxy_marshal with the 'n' new_id
 * of frame) against the reference implementation's own tables.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct wl_proxy;
struct wl_display;

struct wl_message { const char *name; const char *signature;
                    const struct wl_interface **types; };
struct wl_interface { const char *name; int version; int method_count;
                      const struct wl_message *methods; int event_count;
                      const struct wl_message *events; };

static struct wl_display *(*p_connect)(const char *);
static void (*p_disconnect)(struct wl_display *);
static int (*p_flush)(struct wl_display *);
static int (*p_dispatch)(struct wl_display *);
static struct wl_proxy *(*p_mcons)(struct wl_proxy *, uint32_t,
                                   const struct wl_interface *, ...);
static void (*p_marshal)(struct wl_proxy *, uint32_t, ...);
static uint32_t (*p_get_id)(struct wl_proxy *);

/* the wl_surface table EXACTLY as FDK's platform_wayland.c declares it
 * (the reordered real-protocol table, method_count 11); the registry/
 * callback/shm tables match FDK's too */
static const struct wl_interface wl_callback_interface, wl_surface_interface,
    wl_buffer_interface, wl_shm_pool_interface, wl_shm_interface,
    wl_registry_interface, wl_compositor_interface;

static const struct wl_interface *t_attach[] = { &wl_buffer_interface,
                                                 NULL, NULL };
static const struct wl_interface *t_frame[] = { &wl_callback_interface };
static const struct wl_message surface_requests[] = {
    { "destroy", "", NULL },
    { "attach", "?oii", t_attach },
    { "damage", "iiii", NULL },
    { "frame", "n", t_frame },
    { "set_opaque_region", "?o", NULL },
    { "set_input_region", "?o", NULL },
    { "commit", "", NULL },
    { "set_buffer_transform", "2i", NULL },
    { "set_buffer_scale", "3i", NULL },
    { "damage_buffer", "4iiii", NULL },
    { "offset", "5ii", NULL },
};
static const struct wl_interface wl_surface_interface = {
    "wl_surface", 4, 11, surface_requests, 0, NULL,
};
static const struct wl_message callback_events[] = { { "done", "u", NULL } };
static const struct wl_interface wl_callback_interface = {
    "wl_callback", 1, 0, NULL, 1, callback_events,
};
static const struct wl_message buffer_requests[] = { { "destroy", "", NULL } };
static const struct wl_message buffer_events[] = { { "release", "", NULL } };
static const struct wl_interface wl_buffer_interface = {
    "wl_buffer", 1, 1, buffer_requests, 1, buffer_events,
};
static const struct wl_interface *t_pool_buf[] = { &wl_buffer_interface };
static const struct wl_message pool_requests[] = {
    { "create_buffer", "niiiiu", t_pool_buf },
    { "destroy", "", NULL },
    { "resize", "i", NULL },
};
static const struct wl_interface wl_shm_pool_interface = {
    "wl_shm_pool", 1, 3, pool_requests, 0, NULL,
};
static const struct wl_interface *t_shm_pool[] = { &wl_shm_pool_interface };
static const struct wl_message shm_requests[] = {
    { "create_pool", "nhi", t_shm_pool },
};
static const struct wl_interface wl_shm_interface = {
    "wl_shm", 1, 1, shm_requests, 0, NULL,
};
static const struct wl_interface *t_reg_bind[] = { NULL, NULL, NULL, NULL };
static const struct wl_message registry_requests[] = {
    { "bind", "usun", t_reg_bind },
};
static const struct wl_message registry_events[] = {
    { "global", "usu", NULL },
    { "global_remove", "u", NULL },
};
static const struct wl_interface wl_registry_interface = {
    "wl_registry", 1, 1, registry_requests, 2, registry_events,
};
static const struct wl_interface *t_comp_surface[] = { &wl_surface_interface };
static const struct wl_message compositor_requests[] = {
    { "create_surface", "n", t_comp_surface },
};
static const struct wl_interface wl_compositor_interface = {
    "wl_compositor", 4, 2, compositor_requests, 0, NULL,
};

int main(void)
{
    /* an anonymous shm memfd for the pool (dev tool only) */
    int shmfd = memfd_create("fdk-check", 0);
    if (shmfd < 0)
        return 1;

    void *lib = dlopen("libwayland-client.so.0", RTLD_NOW);
    if (!lib) {
        fprintf(stderr, "check: dlopen failed: %s\n", dlerror());
        return 1;
    }
    *(void **)&p_connect = dlsym(lib, "wl_display_connect");
    *(void **)&p_disconnect = dlsym(lib, "wl_display_disconnect");
    *(void **)&p_flush = dlsym(lib, "wl_display_flush");
    *(void **)&p_dispatch = dlsym(lib, "wl_display_dispatch");
    *(void **)&p_mcons = dlsym(lib, "wl_proxy_marshal_constructor");
    *(void **)&p_marshal = dlsym(lib, "wl_proxy_marshal");
    *(void **)&p_get_id = dlsym(lib, "wl_proxy_get_id");
    if (!p_connect || !p_disconnect || !p_flush || !p_mcons || !p_marshal
        || !p_get_id) {
        fprintf(stderr, "check: missing symbols\n");
        return 1;
    }

    struct wl_display *display = p_connect(getenv("WAYLAND_DISPLAY"));
    if (!display) {
        fprintf(stderr, "check: connect failed\n");
        return 1;
    }
    struct wl_registry *registry = (struct wl_registry *)p_mcons(
        (struct wl_proxy *)display, 1, &wl_registry_interface, NULL);
    /* the driver sends globals for wl_compositor and wl_shm; bind both */
    struct wl_compositor *compositor = (struct wl_compositor *)p_mcons(
        (struct wl_proxy *)registry, 0, &wl_compositor_interface,
        (uint32_t)1, "wl_compositor", (uint32_t)3, NULL);
    struct wl_shm *shm = (struct wl_shm *)p_mcons(
        (struct wl_proxy *)registry, 0, &wl_shm_interface,
        (uint32_t)2, "wl_shm", (uint32_t)1, NULL);
    p_flush(display);
    /* dispatch the globals arrival (wl_shm.format events may follow) */
    p_dispatch(display);

    struct wl_surface *surface = (struct wl_surface *)p_mcons(
        (struct wl_proxy *)compositor, 0, &wl_surface_interface, NULL);
    struct wl_shm_pool *pool = (struct wl_shm_pool *)p_mcons(
        (struct wl_proxy *)shm, 0, &wl_shm_pool_interface, NULL,
        shmfd, (int32_t)4096);
    if (!surface || !pool) {
        fprintf(stderr, "check: constructor failed\n");
        return 1;
    }
    struct wl_buffer *buffer = (struct wl_buffer *)p_mcons(
        (struct wl_proxy *)pool, 0, &wl_buffer_interface, NULL,
        (int32_t)0, (int32_t)32, (int32_t)32, (int32_t)128,
        (uint32_t)0);
    p_marshal((struct wl_proxy *)surface, 1 /* attach */, buffer,
             (int32_t)0, (int32_t)0);
    p_marshal((struct wl_proxy *)surface, 2 /* damage */, (int32_t)0,
              (int32_t)0, (int32_t)32, (int32_t)32);
    struct wl_callback *cb = (struct wl_callback *)p_mcons(
        (struct wl_proxy *)surface, 3 /* frame */,
        &wl_callback_interface, NULL);
    fprintf(stdout, "frame_callback_id=%u\n", p_get_id((struct wl_proxy *)cb));
    p_marshal((struct wl_proxy *)surface, 6 /* commit */);
    p_flush(display);
    fprintf(stdout, "committed surface\n");
    fflush(stdout);
    sleep(1); /* let the driver read the wire */
    p_disconnect(display);
    return 0;
}
