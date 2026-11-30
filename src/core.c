/*
 * FDK — core: lifecycle, platform selection, version, time, errors.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const fdk_backend *fdk__backend;
fdk_window *fdk__window_list;

static bool fdk_initialized;

/* ------------------------------------------------------------------ errors */

static char fdk_error_buf[512];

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
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* --------------------------------------------------------------- lifecycle */

static int try_backend(const fdk_backend *b)
{
    if (!b)
        return -1;
    if (b->init() != 0)
        return -1;
    fdk__backend = b;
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

    fdk_platform want = preferred;
    fdk_platform env;
    if (!platform_from_env(&env))
        return -1;
    if (env != FDK_PLATFORM_AUTO)
        want = env; /* environment override wins */

    fdk_platform order[2];
    if (want == FDK_PLATFORM_AUTO) {
        /* Wayland when the compositor socket is there, X11 otherwise. */
        const char *wl = getenv("WAYLAND_DISPLAY");
        order[0] = (wl && *wl) ? FDK_PLATFORM_WAYLAND : FDK_PLATFORM_X11;
        order[1] = (order[0] == FDK_PLATFORM_WAYLAND) ? FDK_PLATFORM_X11
                                                       : FDK_PLATFORM_WAYLAND;
    } else {
        order[0] = want;
        order[1] = FDK_PLATFORM_AUTO;
    }

    for (int i = 0; i < 2; i++) {
        if (i == 1 && order[1] == FDK_PLATFORM_AUTO)
            break;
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
    fdk_initialized = true;
    return 0;
}

void fdk_shutdown(void)
{
    if (!fdk_initialized)
        return;
    while (fdk__window_list)
        fdk_window_destroy(fdk__window_list);
    if (fdk__backend && fdk__backend->shutdown)
        fdk__backend->shutdown();
    fdk__cursor_shutdown();
    fdk__backend = NULL;
    fdk_initialized = false;
}

const char *fdk_backend_name(void)
{
    return fdk__backend ? fdk__backend->name : "none";
}

/* -------------------------------------------------- weak backend stubs ----
 * Keep the library linkable when a backend is compiled out (the strong
 * definition in the backend object wins whenever it is linked in).
 */
#if !defined(FDK_HAVE_X11)
const fdk_backend *fdk__x11_backend(void) { return NULL; }
#endif
#if !defined(FDK_HAVE_WAYLAND)
const fdk_backend *fdk__wayland_backend(void) { return NULL; }
#endif
