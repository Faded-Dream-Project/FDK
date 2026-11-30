/*
 * FDK wire probe 3 — development utility, NOT part of the toolkit.
 *
 * Settles how libwayland-client demarshals an 'h' (fd) argument in an
 * EVENT: wl_keyboard.keymap(format u32, fd, size u32) is the case FDK
 * depends on. The Python driver (tools/wire_check3.py) sends the keymap
 * event with distinctive argument values plus a follow-up key event; if
 * the fd arg shifts the byte pointer, the printed values will show it.
 *
 * cc -std=c11 -Wall -Wextra -o wire_probe3 wire_probe3.c -ldl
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
static struct wl_proxy *(*wl_proxy_marshal_constructor)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, ...);
static void (*wl_proxy_marshal)(struct wl_proxy *, uint32_t, ...);
static int (*wl_proxy_add_listener)(struct wl_proxy *, void (**)(void), void *);

static const struct wl_interface wl_registry_interface, wl_callback_interface,
    wl_surface_interface, wl_region_interface, wl_seat_interface,
    wl_pointer_interface, wl_keyboard_interface, wl_touch_interface,
    wl_output_interface;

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
    { "name", "s", NULL },
    { "capabilities", "u", NULL },
};
static const struct wl_interface wl_seat_interface = {
    "wl_seat", 1, 4, seat_requests, 2, seat_events,
};

static const struct wl_interface *t_keyboard_enter[] = { NULL,
                                                         &wl_surface_interface,
                                                         NULL };
static const struct wl_message keyboard_events[] = {
    { "keymap", "uhu", NULL },
    { "enter", "uoa", t_keyboard_enter },
    { "leave", "uo", t_keyboard_enter },
    { "key", "uuuu", NULL },
    { "modifiers", "uuuuu", NULL },
    { "repeat_info", "ii", NULL },
};
static const struct wl_interface wl_keyboard_interface = {
    "wl_keyboard", 1, 1, NULL, 6, keyboard_events,
};

static const struct wl_interface wl_surface_interface = {
    "wl_surface", 4, 0, NULL, 0, NULL,
};
static const struct wl_interface wl_region_interface = {
    "wl_region", 1, 0, NULL, 0, NULL,
};
static const struct wl_interface wl_touch_interface = {
    "wl_touch", 1, 0, NULL, 0, NULL,
};
static const struct wl_interface wl_output_interface = {
    "wl_output", 1, 0, NULL, 0, NULL,
};

static struct wl_registry *registry;
static struct wl_seat *seat;
static struct wl_keyboard *keyboard;
static bool have_seat;

#define REGISTRY_PROXY (struct wl_proxy *)registry

static void on_caps(void *data, struct wl_proxy *s, uint32_t caps);

static const struct seat_listener_stub {
    void (*name)(void *data, struct wl_proxy *seat, const char *name);
    void (*capabilities)(void *data, struct wl_proxy *seat, uint32_t caps);
} seat_listener_impl = { NULL, on_caps };

static void on_global(void *data, struct wl_proxy *r, uint32_t name,
                      const char *interface, uint32_t version)
{
    (void)data;
    (void)r;
    (void)version;
    if (strcmp(interface, "wl_seat") == 0 && !seat) {
        seat = (struct wl_seat *)wl_proxy_marshal_constructor(
            REGISTRY_PROXY, 0, &wl_seat_interface, name, "wl_seat", 1u,
            NULL);
        have_seat = !!seat;
        if (seat)
            wl_proxy_add_listener((struct wl_proxy *)seat,
                                  (void (**)(void))&seat_listener_impl,
                                  NULL);
    }
}

static void on_keymap(void *data, struct wl_proxy *kb, uint32_t format,
                      int32_t fd, uint32_t size)
{
    (void)data;
    (void)kb;
    printf("probe3: keymap(format=0x%08x, fd=%d, size=0x%08x)\n", format, fd,
           size);
    fflush(stdout);
    if (fd >= 0) {
        char buf[16] = { 0 };
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        printf("probe3: fd content (%zd bytes): %s\n", n, buf);
        fflush(stdout);
        close(fd);
    }
}

static void on_enter(void *data, struct wl_proxy *kb, uint32_t serial,
                     struct wl_surface *surface, struct wl_array *keys)
{
    (void)data;
    (void)kb;
    (void)surface;
    (void)keys;
    printf("probe3: enter(serial=0x%08x)\n", serial);
    fflush(stdout);
}

static void on_key(void *data, struct wl_proxy *kb, uint32_t serial,
                   uint32_t time, uint32_t key, uint32_t state)
{
    (void)data;
    (void)kb;
    printf("probe3: key(serial=0x%08x time=0x%08x key=0x%08x state=0x%08x)\n",
           serial, time, key, state);
    fflush(stdout);
}

static void on_modifiers(void *data, struct wl_proxy *kb, uint32_t serial,
                         uint32_t dep, uint32_t lat, uint32_t lock,
                         uint32_t group)
{
    (void)data;
    (void)kb;
    printf("probe3: modifiers(serial=0x%08x dep=0x%08x lat=0x%08x "
           "lock=0x%08x group=0x%08x)\n",
           serial, dep, lat, lock, group);
    fflush(stdout);
}

static void on_caps(void *data, struct wl_proxy *s, uint32_t caps)
{
    (void)data;
    (void)s;
    printf("probe3: caps(0x%x)\n", caps);
    fflush(stdout);
    if ((caps & 2u) && !keyboard) {
        keyboard = (struct wl_keyboard *)wl_proxy_marshal_constructor(
            (struct wl_proxy *)seat, 1, &wl_keyboard_interface, NULL);
        void (*kb_listener[6])(void) = {
            (void (*)(void))on_keymap, (void (*)(void))on_enter, NULL,
            (void (*)(void))on_key, (void (*)(void))on_modifiers, NULL
        };
        wl_proxy_add_listener((struct wl_proxy *)keyboard,
                              (void (**)(void))kb_listener, NULL);
    }
}

int main(void)
{
    void *lib = dlopen("libwayland-client.so.0", RTLD_NOW);
    if (!lib) {
        fprintf(stderr, "probe3: %s\n", dlerror());
        return 1;
    }
#define SYM(x) *(void **)&(x) = dlsym(lib, #x)
    SYM(wl_display_connect);
    SYM(wl_display_disconnect);
    SYM(wl_display_dispatch);
    SYM(wl_display_flush);
    SYM(wl_proxy_marshal_constructor);
    SYM(wl_proxy_marshal);
    SYM(wl_proxy_add_listener);
#undef SYM

    struct wl_display *display = wl_display_connect("fdk-probe3");
    if (!display) {
        fprintf(stderr, "probe3: connect failed\n");
        return 1;
    }

    registry = (struct wl_registry *)wl_proxy_marshal_constructor(
        (struct wl_proxy *)display, 1, &wl_registry_interface, NULL);
    void (*reg_listener[2])(void) = { (void (*)(void))on_global, NULL };
    wl_proxy_add_listener((struct wl_proxy *)registry,
                          (void (**)(void))reg_listener, NULL);

    /* dispatch until the seat is bound and the keyboard created */
    while (!keyboard)
        wl_display_dispatch(display);

    /* let the server send the events, then drain */
    for (int i = 0; i < 10; i++)
        wl_display_dispatch(display);
    wl_display_flush(display);
    sleep(1);
    wl_display_disconnect(display);
    return 0;
}
