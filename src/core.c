/*
 * FDK — core: lifecycle, platform selection, version, time, errors.
 */
#include "fdk_internal.h"

#include <stdatomic.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

const fdk_backend *fdk__backend;
fdk_window *fdk__window_list;

static bool fdk_initialized;

/*
 * The event loop (event.c) reaches the platform only through
 * fdk__backend->pump(). core publishes the backend with its pump
 * replaced by async_pump(), so every wait first runs the due timers and
 * the finished jobs' callbacks and then never sleeps past the next due
 * timer. The real vtable stays behind `platform`.
 */
static const fdk_backend *platform;
static fdk_backend async_backend;
static int wake_rd = -1, wake_wr = -1; /* the self-pipe, -1 = none */

void fdk__wake_drain(int fd)
{
    char buf[256];
    while (read(fd, buf, sizeof(buf)) > 0) {
        /* a full pipe needs several reads; EAGAIN ends the loop */
    }
}

/* The wait the backend gets for the wait the application asked for:
 * clamped to the next due timer, and capped at 20 ms when a finishing
 * job cannot interrupt the poll (no wake hook) while jobs or timers are
 * pending. Widget windows also poll for desktop preference changes. */
static uint64_t next_preferences;

static int wait_timeout(int timeout_ms)
{
    int t = timeout_ms;
    if (t < 0 || t > 200) {
        for (fdk_window *w = fdk__window_list; w; w = w->next) {
            if (w->widgets) {
                t = 200;
                break;
            }
        }
    }
    int due = fdk__async_next_due();
    if (due >= 0 && (t < 0 || due < t))
        t = due;
    bool wakeable = wake_rd >= 0 && platform->set_wake_fd != NULL;
    if (!wakeable && (due >= 0 || fdk__async_busy()) && (t < 0 || t > 20))
        t = 20;
    return t;
}

/* What the event loop calls through fdk__backend->pump(): the due timers
 * and the finished jobs' callbacks run first, then the platform's pump.
 * After callbacks ran it never blocks — a callback may have queued an
 * event — and when none did, a tick is queued in its place: that is what
 * gives a loop which waits before it draws control back at all (without
 * it, a timer's effect would stay invisible until the next input).
 * The tray socket is serviced here too (tray.c's StatusNotifierItem
 * connection) so its traffic also runs on the app's main thread. */
void fdk__tray_pump(void);

static void async_pump(int timeout_ms)
{
    fdk__tray_pump();
    fdk__atspi_pump();
    bool notify = fdk_async_poll() > 0;
    uint64_t now = fdk_time_ms();
    if (now >= next_preferences) {
        next_preferences = now + 200;
        notify |= fdk__design_refresh();
    }
    if (notify) {
        platform->pump(0);
        if (!fdk__events_pending()) {
            fdk_event tick = { .type = FDK_EVENT_TICK };
            fdk__push_event(&tick);
        }
        return;
    }
    platform->pump(wait_timeout(timeout_ms));
}

static void wake_pipe_open(void)
{
    if (!platform->set_wake_fd)
        return; /* the backend polls with the 20 ms cap instead */
#ifndef _WIN32 /* the Win32 backend has no set_wake_fd (no self-pipe) */
    int fds[2];
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
        fdk__set_error("fdk_init: no wake pipe (%s)", strerror(errno));
        return;
    }
    wake_rd = fds[0];
    wake_wr = fds[1];
    platform->set_wake_fd(wake_rd);
    fdk__async_set_wake_fd(wake_wr);
#endif
}

static void wake_pipe_close(void)
{
    fdk__async_set_wake_fd(-1);
#ifndef _WIN32
    if (wake_rd >= 0)
        close(wake_rd);
    if (wake_wr >= 0)
        close(wake_wr);
#endif
    wake_rd = wake_wr = -1;
}

/* --------------------------------------------------------------- sessions */
/* fdk_init and fdk_shutdown advance the session number; work started in
 * one (an asynchronous image decode) checks the number before it reports
 * anything, so a delivery that waited through a shutdown — whether the
 * queue is polled before or after the next init — never reaches an
 * application callback. */
static _Atomic unsigned long fdk_session_count;

unsigned long fdk__session_id(void)
{
    return atomic_load(&fdk_session_count);
}

/* ------------------------------------------------------------------ errors */

/* one buffer per thread: a worker's fdk__set_error never clobbers
 * the main thread's last error (and vice versa) */
static _Thread_local char fdk_error_buf[512];

void fdk__set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fdk_error_buf, sizeof(fdk_error_buf), fmt, ap);
    va_end(ap);
}

const char *fdk_last_error(void)
{
    return fdk_error_buf[0] ? fdk_error_buf : "";
}

/* ----------------------------------------------------------------- version */

const char *fdk_version_string(void)
{
    static char buf[64];
    snprintf(buf, sizeof(buf), "FDK %d.%d.%d (%s)", FDK_VERSION_MAJOR,
             FDK_VERSION_MINOR, FDK_VERSION_PATCH, fdk_backend_name());
    return buf;
}

uint32_t fdk_version_number(void)
{
    return (uint32_t)FDK_VERSION_MAJOR << 16 | (uint32_t)FDK_VERSION_MINOR << 8 |
           (uint32_t)FDK_VERSION_PATCH;
}

/* --------------------------------------------------------------------- time */

uint64_t fdk_time_ms(void)
{
#ifdef _WIN32
    /* the performance counter is the monotonic clock on Windows */
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)(now.QuadPart / freq.QuadPart * 1000 +
                      now.QuadPart % freq.QuadPart * 1000 / freq.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

uint64_t fdk_time_us(void)
{
#ifdef _WIN32
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)(now.QuadPart / freq.QuadPart * 1000000 +
                      now.QuadPart % freq.QuadPart * 1000000 / freq.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

/* --------------------------------------------------------------- lifecycle */

static int try_backend(const fdk_backend *b)
{
    if (!b)
        return -1;
    if (b->init() != 0)
        return -1;
    platform = b;
    async_backend = *b; /* a copy with the async-aware pump */
    async_backend.pump = async_pump;
    fdk__backend = &async_backend;
    wake_pipe_open();
    return 0;
}

static bool platform_from_env(fdk_platform *out)
{
    const char *env = getenv("FDK_BACKEND");
    if (!env || !*env) {
        *out = FDK_PLATFORM_AUTO;
        return true;
    }
    if (strcmp(env, "x11") == 0) {
        *out = FDK_PLATFORM_X11;
        return true;
    }
    if (strcmp(env, "wayland") == 0) {
        *out = FDK_PLATFORM_WAYLAND;
        return true;
    }
    fdk__set_error("FDK_BACKEND must be \"x11\", \"wayland\" or unset (got \"%s\")",
                   env);
    return false;
}

int fdk_init(fdk_platform preferred)
{
    if (fdk_initialized)
        return 0;

    fdk__simd_init(); /* the render kernels' dispatch (Phase 5) */

    fdk_platform want = preferred;
    fdk_platform env;
    if (!platform_from_env(&env))
        return -1;
    if (env != FDK_PLATFORM_AUTO)
        want = env; /* environment override wins */

    fdk_platform order[3];
    int order_n = 2;
    if (want == FDK_PLATFORM_AUTO) {
#ifdef _WIN32
        order[0] = FDK_PLATFORM_WIN32;
        order[1] = FDK_PLATFORM_AUTO;
        order_n = 1;
#else
        /* Wayland when the compositor socket is there, X11 otherwise. */
        const char *wl = getenv("WAYLAND_DISPLAY");
        order[0] = (wl && *wl) ? FDK_PLATFORM_WAYLAND : FDK_PLATFORM_X11;
        order[1] = (order[0] == FDK_PLATFORM_WAYLAND) ? FDK_PLATFORM_X11
                                                       : FDK_PLATFORM_WAYLAND;
#endif
    } else {
        order[0] = want;
        order[1] = FDK_PLATFORM_AUTO;
    }

    for (int i = 0; i < order_n; i++) {
        if (i == 1 && order[1] == FDK_PLATFORM_AUTO)
            break;
        if (order[i] == FDK_PLATFORM_WIN32
            && try_backend(fdk__win32_backend()) == 0)
            goto ok;
        if (order[i] == FDK_PLATFORM_X11 && try_backend(fdk__x11_backend()) == 0)
            goto ok;
        if (order[i] == FDK_PLATFORM_WAYLAND &&
            try_backend(fdk__wayland_backend()) == 0)
            goto ok;
    }

    fdk__set_error("fdk_init: no usable backend (WAYLAND_DISPLAY=%s, DISPLAY=%s)",
                   getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "",
                   getenv("DISPLAY") ? getenv("DISPLAY") : "");
    return -1;

ok:
    fdk_error_buf[0] = '\0';
    atomic_fetch_add(&fdk_session_count, 1);
    fdk_initialized = true;
    return 0;
}

void fdk_shutdown(void)
{
    if (!fdk_initialized)
        return;
    /* invalidate outstanding deliveries before anything else: a poll
     * after this point must see the old session as over, even before
     * the next fdk_init() */
    atomic_fetch_add(&fdk_session_count, 1);
    /* running jobs finish and the workers are joined before anything a
     * job or callback could touch goes away; no one writes to the wake
     * pipe after this */
    fdk__clip_async_reset();
    fdk__async_shutdown();
    fdk__portal_close();
    next_preferences = 0;
    wake_pipe_close();
    while (fdk__window_list)
        fdk_window_destroy(fdk__window_list);
    if (fdk__backend && fdk__backend->shutdown)
        fdk__backend->shutdown();
    fdk__clipboard_formats_clear();
    fdk__events_forget(NULL);
    fdk__cursor_shutdown();
    fdk__icon_theme_cache_free();
    fdk__font_fallback_shutdown(); /* the system fallback fonts */
    fdk__deco_shutdown(); /* the chrome's font */
    fdk__backend = NULL;
    platform = NULL;
    fdk_initialized = false;
}

int fdk_pointer_grab(fdk_window *win, bool grab)
{
    if (!fdk__backend) {
        fdk__set_error("grab: no backend");
        return -1;
    }
    if (!win || !win->backend) {
        fdk__set_error("grab: no window");
        return -1;
    }
    if (!fdk__backend->pointer_grab) {
        fdk__set_error("grab: the %s backend has no pointer grab",
                       fdk_backend_name());
        return -1;
    }
    return fdk__backend->pointer_grab(win, grab);
}

int fdk_pointer_constraint(fdk_window *win, int mode)
{
    if (!fdk__backend) {
        fdk__set_error("constraint: no backend");
        return -1;
    }
    if (!win || !win->backend) {
        fdk__set_error("constraint: no window");
        return -1;
    }
    if (mode < FDK_CONSTRAINT_NONE || mode > FDK_CONSTRAINT_CONFINE) {
        fdk__set_error("constraint: unknown mode %d", mode);
        return -1;
    }
    if (!fdk__backend->pointer_constraint) {
        fdk__set_error("constraint: the %s backend has no pointer "
                       "constraints", fdk_backend_name());
        return -1;
    }
    return fdk__backend->pointer_constraint(win, mode);
}

static int g_constraint_state; /* FDK_CONSTRAINT_* */

void fdk__set_constraint_state(int state)
{
    g_constraint_state = state;
}

int fdk_pointer_constraint_state(fdk_window *win)
{
    (void)win; /* the constraint is session-wide: the events say so */
    return g_constraint_state;
}

int fdk_pointer_relative(fdk_window *win, bool enable)
{
    if (!fdk__backend) {
        fdk__set_error("relative: no backend");
        return -1;
    }
    if (!win || !win->backend) {
        fdk__set_error("relative: no window");
        return -1;
    }
    if (!fdk__backend->pointer_relative) {
        fdk__set_error("relative: the %s backend has no relative "
                       "pointer", fdk_backend_name());
        return -1;
    }
    return fdk__backend->pointer_relative(win, enable);
}

int fdk_pointer_button_map(unsigned char *buttons, int cap)
{
    if (!fdk__backend) {
        fdk__set_error("button map: no backend");
        return 0;
    }
    if (!buttons || cap <= 0) {
        fdk__set_error("button map: no buffer");
        return 0;
    }
    if (!fdk__backend->button_map)
        return 0; /* the backend knows no map (Wayland) */
    return fdk__backend->button_map(buttons, cap);
}

int fdk_pointer_set_button_map(const unsigned char *buttons, int n)
{
    if (!fdk__backend) {
        fdk__set_error("button map: no backend");
        return -1;
    }
    if (!buttons || n <= 0) {
        fdk__set_error("button map: no map given");
        return -1;
    }
    if (!fdk__backend->button_map_set) {
        fdk__set_error("button map: the %s backend cannot set the "
                       "pointer map", fdk_backend_name());
        return -1;
    }
    return fdk__backend->button_map_set(buttons, n);
}

int fdk_input_seat_count(void)
{
    if (!fdk__backend) {
        fdk__set_error("seats: no backend");
        return 0;
    }
    if (!fdk__backend->input_seat_count)
        return 1;
    return fdk__backend->input_seat_count();
}

bool fdk_backend_supports(fdk_capability cap)
{
    if (!fdk__backend || !fdk__backend->supports) {
        fdk__set_error("capability: no backend");
        return false;
    }
    if ((int)cap < 0 || cap >= FDK_CAP_COUNT_) {
        fdk__set_error("capability: unknown capability %d", (int)cap);
        return false;
    }
    return fdk__backend->supports((int)cap);
}

const char *fdk_backend_name(void)
{
    return fdk__backend ? fdk__backend->name : "none";
}

/* -------------------------------------------------- weak backend stubs ----
 * Keep the library linkable when a backend is compiled out (the strong
 * definition in the backend object wins whenever it is linked in).
 */
#if !defined(FDK_HAVE_X11) && !defined(FDK_HAVE_XCB)
const fdk_backend *fdk__x11_backend(void) { return NULL; }
#endif
#if !defined(FDK_HAVE_WAYLAND)
const fdk_backend *fdk__wayland_backend(void) { return NULL; }
#endif
#ifndef _WIN32
const fdk_backend *fdk__win32_backend(void) { return NULL; }
#endif
#if !defined(__APPLE__)
const fdk_backend *fdk__darwin_backend(void) { return NULL; }
#endif
