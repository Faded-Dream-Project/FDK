/* app.c — Phase 1's application object: lifecycle hooks, the
 * single-instance socket with command-line forwarding and file
 * opening, background holds, session state, the inhibition
 * registry, action groups with accelerators, undo stacks with
 * command merging, and state machines with history. The app drives
 * the DEFAULT main context; windows are optional.
 *
 * The single instance is a Unix socket at
 * $XDG_RUNTIME_DIR/<sanitized id>.sock (fallback /tmp): the primary
 * binds, listens and watches the socket through the main context; a
 * secondary connects, forwards its argv as one length-prefixed
 * message and exits without activating.
 */

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <direct.h>
#define fdk_mkdir(path) _mkdir(path)
#else
#define fdk_mkdir(path) mkdir(path, 0777)
#endif
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

#include "fdk_internal.h"

#include <math.h>
#include "object_internal.h"

/* ------------------------------------------------------------------- app */

typedef struct {
    fdk_object object;
    char *id;                 /* NULL when single-instance is off */
    char *socket_path;        /* NULL when off or the fallback failed */
    int listen_fd;            /* -1 when not the listening primary */
    fdk_main_source *watch;   /* the listen fd's source, NULL off */
    bool primary;             /* decided in fdk_app_run */
    bool running;
    int holds;
    bool quit_pending;
    int quit_code;
    int next_cookie;
    /* inhibition registry */
    struct inhibit {
        int cookie;
        unsigned flags;
        char *reason;
        struct inhibit *next;
    } *inhibits;
    /* the app's actions + accelerators */
    fdk_action_group *actions;
    struct accel {
        char *action;
        unsigned mods;
        uint32_t codepoint;   /* 0 = match by sym only */
        fdk_key sym;          /* FDK_KEY_NONE = match by codepoint */
        struct accel *next;
    } *accels;
} app_obj;

static fdk_type_id app_type_id = FDK_TYPE_INVALID;
static void app_finalize(fdk_object *obj, void *class);

static void app_emit(fdk_object *obj, const char *signal)
{
    fdk_signal_emit(obj, signal, NULL);
}

static void inhibit_free_all(app_obj *a)
{
    while (a->inhibits) {
        struct inhibit *in = a->inhibits;
        a->inhibits = in->next;
        free(in->reason);
        free(in);
    }
}

static void accel_free_all(app_obj *a)
{
    while (a->accels) {
        struct accel *ac = a->accels;
        a->accels = ac->next;
        free(ac->action);
        free(ac);
    }
}

static void app_finalize(fdk_object *obj, void *class)
{
    (void)class;
    app_obj *a = (app_obj *)obj;
    if (a->watch) {
        fdk_source_destroy(a->watch);  /* detaches from the context */
        a->watch = NULL;
    }
#ifndef _WIN32
    if (a->listen_fd >= 0)
        close(a->listen_fd);
    if (a->socket_path)
        unlink(a->socket_path);  /* the primary cleans its socket */
#endif
    if (a->actions)
        fdk_object_unref((fdk_object *)a->actions);
    inhibit_free_all(a);
    accel_free_all(a);
    free(a->id);
    free(a->socket_path);
}

fdk_app *fdk_app_new(const char *app_id)
{
    if (app_type_id == FDK_TYPE_INVALID) {
        app_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_app",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(app_obj),
            .finalize = app_finalize,
        });
    }
    if (app_type_id == FDK_TYPE_INVALID)
        return NULL;
    app_obj *a = (app_obj *)fdk_object_new(app_type_id);
    if (!a)
        return NULL;
    a->listen_fd = -1;
    a->primary = true;  /* until run proves otherwise */
    if (app_id && app_id[0]) {
        a->id = strdup(app_id);
        if (!a->id) {
            fdk_object_unref(&a->object);
            return NULL;
        }
    }
    a->actions = fdk_action_group_new();
    if (!a->actions) {
        fdk_object_unref(&a->object);
        return NULL;
    }
    return (fdk_app *)a;
}

/* the socket path for an id, or NULL when single-instance is off */
static char *socket_path_for(const char *id)
{
    if (!id)
        return NULL;
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (!dir || !dir[0])
        dir = "/tmp";
    /* sanitize: everything not [A-Za-z0-9._-] becomes '_' */
    char *path = malloc(strlen(dir) + strlen(id) + 8);
    if (!path)
        return NULL;
    char *p = path;
    const char *d = dir;
    while (*d)
        *p++ = *d++;
    *p++ = '/';
    for (const char *c = id; *c; c++)
        *p++ = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                       (*c >= '0' && *c <= '9') || *c == '.' ||
                       *c == '_' || *c == '-'
                   ? *c
                   : '_';
    strcpy(p, ".sock");
    return path;
}

static void emit_open_or_activate(fdk_object *app, int argc,
                                  char **argv);

#ifndef _WIN32

/* try to become the primary; false when another instance owns the
 * socket */
static bool try_bind(app_obj *a)
{
    if (!a->socket_path)
        return true;  /* single-instance off: always primary */
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return true;  /* no sockets: degrade to primary, documented */
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(a->socket_path) >= sizeof(addr.sun_path)) {
        close(fd);
        return true;
    }
    strcpy(addr.sun_path, a->socket_path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(fd, 8) != 0) {
        close(fd);
        return false;  /* taken: we are a secondary */
    }
    a->listen_fd = fd;
    return true;
}

/* forward argv to the primary; 0 on success */
static int forward_argv(app_obj *a, int argc, char **argv)
{
    if (!a->socket_path)
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, a->socket_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    /* one length-prefixed message: u32 argc, then per argument a
     * u32 length (no NUL) and the bytes */
    uint32_t header = (uint32_t)(argc < 0 ? 0 : argc);
    if (write(fd, &header, 4) != 4) {
        close(fd);
        return -1;
    }
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i] ? argv[i] : "";
        uint32_t len = (uint32_t)strlen(arg);
        if (write(fd, &len, 4) != 4 ||
            (len && write(fd, arg, len) != (ssize_t)len)) {
            close(fd);
            return -1;
        }
    }
    close(fd);
    return 0;
}

/* read exactly n bytes (blocking) */
static bool read_all(int fd, void *buf, size_t n)
{
    char *p = buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r <= 0)
            return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

/* a secondary connected: read its argv, emit "command-line" (and
 * "open"/"activate" for document arguments, as with a local run) */
static void on_secondary(int fd, fdk_watch_cond cond, void *user)
{
    (void)fd;
    if (!(cond & FDK_WATCH_IN))
        return;
    fdk_object *app = user;
    app_obj *a = (app_obj *)app;
    int conn = accept(a->listen_fd, NULL, NULL);
    if (fd < 0)
        return;
    uint32_t argc = 0;
    if (!read_all(conn, &argc, 4) || argc > 4096) {
        close(conn);
        return;
    }
    char **argv = calloc(argc ? argc : 1, sizeof(*argv));
    if (!argv) {
        close(conn);
        return;
    }
    for (uint32_t i = 0; i < argc; i++) {
        uint32_t len = 0;
        if (!read_all(conn, &len, 4) || len > 1u << 20) {
            for (uint32_t k = 0; k < i; k++)
                free(argv[k]);
            free(argv);
            close(conn);
            return;
        }
        argv[i] = malloc(len + 1);
        if (!argv[i] ||
            (len && !read_all(conn, argv[i], len))) {
            if (argv[i])
                argv[i][0] = '\0';
            for (uint32_t k = 0; k < i; k++)
                free(argv[k]);
            free(argv[i]);
            free(argv);
            close(conn);
            return;
        }
        argv[i][len] = '\0';
    }
    close(conn);
    fdk_app_args_event ev = { .argc = (int)argc, .argv = argv };
    fdk_signal_emit(app, "command-line", &ev);
    /* document arguments open, like a local invocation */
    emit_open_or_activate(app, (int)argc, argv);
    for (uint32_t i = 0; i < argc; i++)
        free(argv[i]);
    free(argv);
}

#else  /* Windows: no Unix sockets — every instance is primary */

static bool try_bind(app_obj *a)
{
    (void)a;  /* single-instance machinery is off on Windows */
    return true;
}

static int forward_argv(app_obj *a, int argc, char **argv)
{
    (void)a; (void)argc; (void)argv;
    return -1;
}

#endif

/* emit "open" for the document arguments (or "activate" when none) */
static void emit_open_or_activate(fdk_object *app, int argc,
                                  char **argv)
{
    const char **paths = NULL;
    int n_paths = 0;
    if (argc > 0) {
        paths = calloc((size_t)argc, sizeof(*paths));
        if (paths) {
            bool dashdash = false;
            for (int i = 1; i < argc; i++) {  /* argv[0] is the
                                               * program name */
                const char *arg = argv[i];
                if (!dashdash && arg && strcmp(arg, "--") == 0) {
                    dashdash = true;
                    continue;
                }
                if (!dashdash && arg && arg[0] == '-')
                    continue;  /* options belong to the app, not FDK */
                if (arg && arg[0])
                    paths[n_paths++] = arg;
            }
        }
    }
    if (n_paths > 0) {
        fdk_app_open_event ev = { .n_paths = n_paths, .paths = paths };
        fdk_signal_emit(app, "open", &ev);
    } else {
        fdk_signal_emit(app, "activate", NULL);
    }
    free(paths);
}

static bool app_poll_async(void *user)
{
    (void)user;
    fdk_async_poll();
    return true;
}

int fdk_app_run(fdk_app *app, int argc, char **argv)
{
    if (!app) {
        fdk__set_error("fdk_app_run: bad argument");
        return -1;
    }
    app_obj *a = (app_obj *)app;
    if (a->running) {
        fdk__set_error("fdk_app_run: already running");
        return -1;
    }
    if (a->id && !a->socket_path)
        a->socket_path = socket_path_for(a->id);
    a->primary = try_bind(a);
    if (!a->primary) {
        /* a secondary: forward and leave (command-line forwarding) */
        forward_argv(a, argc, argv);
        return 0;
    }
    a->running = true;
    fdk_main_context *ctx = fdk_main_context_default();
#ifndef _WIN32
    if (a->listen_fd >= 0) {
        a->watch = fdk_main_watch_fd(ctx, a->listen_fd, FDK_WATCH_IN,
                                     on_secondary, a);
        if (!a->watch) {
            /* no watch: accept the degradation, stay primary */
            close(a->listen_fd);
            a->listen_fd = -1;
        }
    }
#endif
    app_emit((fdk_object *)app, "startup");
    emit_open_or_activate((fdk_object *)app, argc, argv);
    /* drive the async layer (jobs, futures, timers) while the app
     * runs, so completions deliver inside the loop */
    fdk_main_source *poll = fdk_main_timeout_add(
        ctx, FDK_PRIORITY_DEFAULT_IDLE, 10, 10, app_poll_async, NULL);
    int code = fdk_main_context_run(ctx);
    if (poll)
        fdk_source_destroy(poll);
    /* release the single-instance ownership: a later run of the
     * same app (the tests do exactly that) must be able to rebind */
    if (a->watch) {
        fdk_source_destroy(a->watch);
        a->watch = NULL;
    }
#ifndef _WIN32
    if (a->listen_fd >= 0) {
        close(a->listen_fd);
        a->listen_fd = -1;
    }
    if (a->socket_path)
        unlink(a->socket_path);
#endif
    app_emit((fdk_object *)app, "shutdown");
    a->running = false;
    return code;
}

void fdk_app_quit(fdk_app *app, int code)
{
    if (!app)
        return;
    app_obj *a = (app_obj *)app;
    a->quit_code = code;
    if (a->holds > 0) {
        a->quit_pending = true;  /* deferred: see fdk_app_release */
        return;
    }
    fdk_main_quit(fdk_main_context_default(), code);
}

bool fdk_app_is_primary(fdk_app *app)
{
    return app && ((app_obj *)app)->primary;
}

int fdk_app_hold(fdk_app *app)
{
    if (!app) {
        fdk__set_error("fdk_app_hold: bad argument");
        return -1;
    }
    return ++((app_obj *)app)->holds;
}

int fdk_app_release(fdk_app *app)
{
    if (!app) {
        fdk__set_error("fdk_app_release: bad argument");
        return -1;
    }
    app_obj *a = (app_obj *)app;
    if (a->holds == 0) {
        fdk__set_error("fdk_app_release: nothing is held");
        return -1;
    }
    int left = --a->holds;
    if (left == 0 && a->quit_pending) {
        a->quit_pending = false;
        fdk_main_quit(fdk_main_context_default(), a->quit_code);
    }
    return left;
}

int fdk_app_holds(fdk_app *app)
{
    return app ? ((app_obj *)app)->holds : 0;
}

/* ---------------------------------------------------------------- session */

static char *session_path(const char *id)
{
    if (!id)
        return NULL;
    const char *base = getenv("XDG_CONFIG_HOME");
    char *home = NULL;
    if (!base || !base[0]) {
        home = getenv("HOME");
        if (!home || !home[0])
            return NULL;
        base = home;
    }
    const char *suffix = home ? "/.config" : "";
    char *path = malloc(strlen(base) + strlen(suffix) + strlen(id) +
                        16);
    if (!path)
        return NULL;
    sprintf(path, "%s%s/%s/session.conf", base, suffix, id);
    return path;
}

static int mkdirs_for(const char *path)
{
    /* create every parent of <dir>/<id>/session.conf */
    char *copy = strdup(path);
    if (!copy)
        return -1;
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (fdk_mkdir(copy) != 0 && errno != EEXIST) {
                free(copy);
                return -1;
            }
            *p = '/';
        }
    }
    free(copy);
    return 0;
}

int fdk_app_session_save(fdk_app *app, const char *state)
{
    if (!app || !((app_obj *)app)->id) {
        fdk__set_error("fdk_app_session_save: the app has no id");
        return -1;
    }
    char *path = session_path(((app_obj *)app)->id);
    if (!path) {
        fdk__set_error("fdk_app_session_save: no config directory");
        return -1;
    }
    /* the parent directory is the app's own (id sanitized like the
     * settings store's) */
    int rc = -1;
    if (mkdirs_for(path) != 0) {
        free(path);
        fdk__set_error("fdk_app_session_save: cannot create the "
                       "directory");
        return -1;
    }
    if (!state || !state[0]) {
        remove(path);
        rc = 0;
    } else {
        FILE *f = fopen(path, "w");
        if (f) {
            rc = fputs(state, f) == EOF ? -1 : 0;
            fclose(f);
        }
    }
    free(path);
    if (rc != 0)
        fdk__set_error("fdk_app_session_save: write failed");
    return rc;
}

char *fdk_app_session_load(fdk_app *app)
{
    if (!app || !((app_obj *)app)->id) {
        fdk__set_error("fdk_app_session_load: the app has no id");
        return NULL;
    }
    char *path = session_path(((app_obj *)app)->id);
    if (!path)
        return NULL;
    FILE *f = fopen(path, "rb");
    free(path);
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > (1l << 20)) {
        fclose(f);
        return NULL;
    }
    char *buf = malloc((size_t)size + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[got] = '\0';
    return buf;
}

/* -------------------------------------------------------------- inhibition */

int fdk_app_inhibit(fdk_app *app, fdk_inhibit_flags flags,
                    const char *reason)
{
    if (!app || flags == 0) {
        fdk__set_error("fdk_app_inhibit: bad argument");
        return -1;
    }
    app_obj *a = (app_obj *)app;
    struct inhibit *in = calloc(1, sizeof(*in));
    if (!in) {
        fdk__set_error("fdk_app_inhibit: out of memory");
        return -1;
    }
    in->cookie = ++a->next_cookie;
    in->flags = (unsigned)flags;
    in->reason = reason ? strdup(reason) : NULL;
    in->next = a->inhibits;
    a->inhibits = in;
    return in->cookie;
}

int fdk_app_uninhibit(fdk_app *app, int cookie)
{
    if (!app || cookie <= 0)
        return -1;
    app_obj *a = (app_obj *)app;
    for (struct inhibit **pp = &a->inhibits; *pp; pp = &(*pp)->next) {
        if ((*pp)->cookie != cookie)
            continue;
        struct inhibit *in = *pp;
        *pp = in->next;
        free(in->reason);
        free(in);
        break;
    }
    int left = 0;
    for (struct inhibit *in = a->inhibits; in; in = in->next)
        left++;
    return left;
}

unsigned fdk_app_inhibited(fdk_app *app)
{
    if (!app)
        return 0;
    unsigned flags = 0;
    for (struct inhibit *in = ((app_obj *)app)->inhibits; in;
         in = in->next)
        flags |= in->flags;
    return flags;
}

/* ---------------------------------------------------------- action groups */

typedef struct {
    char *name;
    fdk_action_fn activate;
    void *user;
    bool enabled;
} action;

typedef struct {
    fdk_object object;
    action *actions;       /* insertion order */
    int n, cap;
} action_group;

static fdk_type_id group_type_id = FDK_TYPE_INVALID;

static void group_finalize(fdk_object *obj, void *class)
{
    (void)class;
    action_group *g = (action_group *)obj;
    for (int i = 0; i < g->n; i++)
        free(g->actions[i].name);
    free(g->actions);
}

static action *group_find(action_group *g, const char *name)
{
    for (int i = 0; i < g->n; i++)
        if (strcmp(g->actions[i].name, name) == 0)
            return &g->actions[i];
    return NULL;
}

fdk_action_group *fdk_action_group_new(void)
{
    if (group_type_id == FDK_TYPE_INVALID) {
        group_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_action_group",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(action_group),
            .finalize = group_finalize,
        });
    }
    if (group_type_id == FDK_TYPE_INVALID)
        return NULL;
    return (fdk_action_group *)fdk_object_new(group_type_id);
}

int fdk_action_group_add(fdk_action_group *group, const char *name,
                         fdk_action_fn activate, void *user)
{
    if (!group || !name || !name[0]) {
        fdk__set_error("fdk_action_group_add: bad argument");
        return -1;
    }
    action_group *g = (action_group *)group;
    if (group_find(g, name)) {
        fdk__set_error("fdk_action_group_add: \"%s\" already exists",
                       name);
        return -1;
    }
    if (g->n == g->cap) {
        int cap = g->cap ? g->cap * 2 : 8;
        action *grown =
            realloc(g->actions, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            fdk__set_error("fdk_action_group_add: out of memory");
            return -1;
        }
        g->actions = grown;
        g->cap = cap;
    }
    action *a = &g->actions[g->n++];
    a->name = strdup(name);
    a->activate = activate;
    a->user = user;
    a->enabled = true;
    if (!a->name) {
        g->n--;
        fdk__set_error("fdk_action_group_add: out of memory");
        return -1;
    }
    fdk_signal_emit((fdk_object *)group, "changed", NULL);
    return 0;
}

bool fdk_action_group_has(fdk_action_group *group, const char *name)
{
    return group && group_find((action_group *)group, name);
}

int fdk_action_group_activate(fdk_action_group *group,
                              const char *name)
{
    if (!group || !name) {
        fdk__set_error("fdk_action_group_activate: bad argument");
        return -1;
    }
    action_group *g = (action_group *)group;
    action *a = group_find(g, name);
    if (!a) {
        fdk__set_error("fdk_action_group_activate: no action "
                       "\"%s\"", name);
        return -1;
    }
    if (!a->enabled) {
        fdk__set_error("fdk_action_group_activate: \"%s\" is "
                       "disabled", name);
        return -1;
    }
    if (a->activate)
        a->activate(group, name, a->user);
    return 0;
}

int fdk_action_group_set_enabled(fdk_action_group *group,
                                 const char *name, bool enabled)
{
    if (!group || !name)
        return -1;
    action_group *g = (action_group *)group;
    action *a = group_find(g, name);
    if (!a)
        return -1;
    if (a->enabled != enabled) {
        a->enabled = enabled;
        fdk_signal_emit((fdk_object *)group, "changed", NULL);
    }
    return 0;
}

bool fdk_action_group_enabled(fdk_action_group *group,
                              const char *name)
{
    if (!group || !name)
        return false;
    action *a = group_find((action_group *)group, name);
    return a && a->enabled;
}

int fdk_action_group_n(fdk_action_group *group)
{
    return group ? ((action_group *)group)->n : 0;
}

const char *fdk_action_group_name(fdk_action_group *group, int index)
{
    if (!group || index < 0 || index >= ((action_group *)group)->n)
        return NULL;
    return ((action_group *)group)->actions[index].name;
}

/* ------------------------------------------------------------ accelerators */

fdk_action_group *fdk_app_actions(fdk_app *app)
{
    return app ? ((app_obj *)app)->actions : NULL;
}

/* parse one accelerator spec: modifiers + key. Returns false (and
 * fdk_last_error) for an unparsable spec. */
static bool accel_parse(const char *spec, unsigned *mods,
                        uint32_t *codepoint, fdk_key *sym)
{
    *mods = 0;
    *codepoint = 0;
    *sym = FDK_KEY_NONE;
    char *copy = strdup(spec);
    if (!copy)
        return false;
    char *save = NULL;
    char *tok;
    bool ok = false;
    for (tok = strtok_r(copy, "+", &save); tok;
         tok = strtok_r(NULL, "+", &save)) {
        if (strcmp(tok, "Ctrl") == 0 || strcmp(tok, "Control") == 0)
            *mods |= FDK_MOD_CTRL;
        else if (strcmp(tok, "Shift") == 0)
            *mods |= FDK_MOD_SHIFT;
        else if (strcmp(tok, "Alt") == 0)
            *mods |= FDK_MOD_ALT;
        else if (strcmp(tok, "Super") == 0 || strcmp(tok, "Logo") == 0)
            *mods |= FDK_MOD_LOGO;
        else if (strlen(tok) == 1 && tok[0] >= 'a' && tok[0] <= 'z') {
            *codepoint = (uint32_t)tok[0];  /* lowercase: Shift is a
                                             * separate modifier */
            *sym = FDK_KEY_NONE;
        } else if (strlen(tok) == 1 && tok[0] >= 'A' && tok[0] <= 'Z') {
            *codepoint = (uint32_t)(tok[0] - 'A' + 'a');
            *sym = FDK_KEY_NONE;
        } else if (strlen(tok) == 1 && tok[0] >= '0' && tok[0] <= '9') {
            *codepoint = (uint32_t)tok[0];
            *sym = FDK_KEY_NONE;
        } else {
            struct { const char *name; fdk_key key; } table[] = {
                { "Escape", FDK_KEY_ESCAPE },
                { "Return", FDK_KEY_ENTER },
                { "Enter", FDK_KEY_ENTER },
                { "BackSpace", FDK_KEY_BACKSPACE },
                { "Tab", FDK_KEY_TAB },
                { "Space", FDK_KEY_SPACE },
                { "Left", FDK_KEY_LEFT },
                { "Up", FDK_KEY_UP },
                { "Right", FDK_KEY_RIGHT },
                { "Down", FDK_KEY_DOWN },
                { "Home", FDK_KEY_HOME },
                { "End", FDK_KEY_END },
                { "PageUp", FDK_KEY_PAGE_UP },
                { "PageDown", FDK_KEY_PAGE_DOWN },
                { "Delete", FDK_KEY_DELETE },
                { "F1", FDK_KEY_F1 }, { "F2", FDK_KEY_F2 },
                { "F3", FDK_KEY_F3 }, { "F4", FDK_KEY_F4 },
                { "F5", FDK_KEY_F5 }, { "F6", FDK_KEY_F6 },
                { "F7", FDK_KEY_F7 }, { "F8", FDK_KEY_F8 },
                { "F9", FDK_KEY_F9 }, { "F10", FDK_KEY_F10 },
                { "F11", FDK_KEY_F11 }, { "F12", FDK_KEY_F12 },
            };
            bool found = false;
            for (size_t i = 0; i < sizeof(table) / sizeof(table[0]);
                 i++)
                if (strcmp(tok, table[i].name) == 0) {
                    *sym = table[i].key;
                    *codepoint = 0;
                    found = true;
                    break;
                }
            if (!found)
                goto out;
        }
    }
    ok = *codepoint != 0 || *sym != FDK_KEY_NONE;
    if (!ok)
        fdk__set_error("fdk_app_add_accelerator: no key in \"%s\"",
                       spec);
out:
    free(copy);
    return ok;
}

int fdk_app_add_accelerator(fdk_app *app, const char *action,
                            const char *accel)
{
    if (!app || !action || !accel) {
        fdk__set_error("fdk_app_add_accelerator: bad argument");
        return -1;
    }
    app_obj *a = (app_obj *)app;
    if (!fdk_action_group_has((fdk_action_group *)a->actions,
                              action)) {
        fdk__set_error("fdk_app_add_accelerator: no action \"%s\"",
                       action);
        return -1;
    }
    unsigned mods;
    uint32_t codepoint;
    fdk_key sym;
    if (!accel_parse(accel, &mods, &codepoint, &sym))
        return -1;
    struct accel *ac = calloc(1, sizeof(*ac));
    if (!ac) {
        fdk__set_error("fdk_app_add_accelerator: out of memory");
        return -1;
    }
    ac->action = strdup(action);
    if (!ac->action) {
        free(ac);
        fdk__set_error("fdk_app_add_accelerator: out of memory");
        return -1;
    }
    ac->mods = mods;
    ac->codepoint = codepoint;
    ac->sym = sym;
    ac->next = a->accels;
    a->accels = ac;
    return 0;
}

bool fdk_app_accelerator_handle(fdk_app *app, uint32_t codepoint,
                                fdk_key sym, unsigned mods)
{
    if (!app)
        return false;
    app_obj *a = (app_obj *)app;
    /* printable keys match by codepoint (Shift is a modifier, the
     * codepoint is lowercase); non-printables by sym */
    for (struct accel *ac = a->accels; ac; ac = ac->next) {
        if (ac->mods != mods)
            continue;
        if (ac->codepoint != 0) {
            uint32_t cp = codepoint;
            if (cp >= 'A' && cp <= 'Z')
                cp = cp - 'A' + 'a';
            if (cp != ac->codepoint)
                continue;
        } else if (ac->sym != FDK_KEY_NONE && ac->sym != sym) {
            continue;
        } else if (ac->sym == FDK_KEY_NONE) {
            continue;
        }
        return fdk_action_group_activate(
                   (fdk_action_group *)a->actions, ac->action) == 0;
    }
    return false;
}

/* -------------------------------------------------------------- undo stack */

struct fdk_command {
    fdk_object object;
    char *label;
    fdk_command_fn execute;
    fdk_command_fn undo;
    fdk_command_merge_fn merge;
    fdk_command_destroy_fn destroy;
    void *user;
};

static fdk_type_id command_type_id = FDK_TYPE_INVALID;

static void command_finalize(fdk_object *obj, void *class)
{
    (void)class;
    fdk_command *cmd = (fdk_command *)obj;
    if (cmd->destroy)
        cmd->destroy(cmd->user);
    free(cmd->label);
}

fdk_command *fdk_command_new(const char *label,
                             fdk_command_fn execute,
                             fdk_command_fn undo,
                             fdk_command_merge_fn merge,
                             fdk_command_destroy_fn destroy,
                             void *user)
{
    if (!execute || !undo) {
        fdk__set_error("fdk_command_new: execute and undo are "
                       "required");
        return NULL;
    }
    if (command_type_id == FDK_TYPE_INVALID) {
        command_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_command",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(struct fdk_command),
            .finalize = command_finalize,
        });
    }
    if (command_type_id == FDK_TYPE_INVALID)
        return NULL;
    fdk_command *cmd = (fdk_command *)fdk_object_new(command_type_id);
    if (!cmd)
        return NULL;
    cmd->label = label ? strdup(label) : NULL;
    cmd->execute = execute;
    cmd->undo = undo;
    cmd->merge = merge;
    cmd->destroy = destroy;
    cmd->user = user;
    return cmd;
}

const char *fdk_command_label(const fdk_command *cmd)
{
    return cmd ? cmd->label : NULL;
}

typedef struct {
    fdk_object object;
    fdk_command **undo;      /* oldest first, top at n_undo-1 */
    int n_undo, cap_undo;
    fdk_command **redo;
    int n_redo, cap_redo;
    int limit;               /* <= 0 = unlimited */
} undo_stack;

static fdk_type_id undo_type_id = FDK_TYPE_INVALID;

static void stack_finalize(fdk_object *obj, void *class)
{
    (void)class;
    undo_stack *st = (undo_stack *)obj;
    for (int i = 0; i < st->n_undo; i++)
        fdk_object_unref((fdk_object *)st->undo[i]);
    for (int i = 0; i < st->n_redo; i++)
        fdk_object_unref((fdk_object *)st->redo[i]);
    free(st->undo);
    free(st->redo);
}

static void stack_changed(undo_stack *st)
{
    fdk_signal_emit((fdk_object *)st, "changed", NULL);
}

static bool stack_reserve(fdk_command ***arr, int n, int *cap)
{
    if (n <= *cap)
        return true;
    int grown = *cap ? *cap * 2 : 16;
    if (grown < n)
        grown = n;
    fdk_command **bigger =
        realloc(*arr, sizeof(**arr) * (size_t)grown);
    if (!bigger)
        return false;
    *arr = bigger;
    *cap = grown;
    return true;
}

fdk_undo_stack *fdk_undo_stack_new(int limit)
{
    if (undo_type_id == FDK_TYPE_INVALID) {
        undo_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_undo_stack",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(undo_stack),
            .finalize = stack_finalize,
        });
    }
    if (undo_type_id == FDK_TYPE_INVALID)
        return NULL;
    undo_stack *st = (undo_stack *)fdk_object_new(undo_type_id);
    if (!st)
        return NULL;
    st->limit = limit;
    return (fdk_undo_stack *)st;
}

int fdk_undo_stack_push(fdk_undo_stack *stack, fdk_command *cmd)
{
    if (!stack || !cmd) {
        fdk__set_error("fdk_undo_stack_push: bad argument");
        return -1;
    }
    undo_stack *st = (undo_stack *)stack;
    /* pushing clears the redo side (freed) */
    for (int i = 0; i < st->n_redo; i++)
        fdk_object_unref((fdk_object *)st->redo[i]);
    st->n_redo = 0;
    /* execute first: an absorbed command's effect is real, the
     * merge only folds the STACK RECORD into the top */
    cmd->execute(cmd, cmd->user);
    /* command merging: the top may absorb the new command */
    if (st->n_undo > 0 && cmd->merge) {
        fdk_command *top = st->undo[st->n_undo - 1];
        if (top->merge && top->merge(top, cmd, top->user)) {
            fdk_object_unref((fdk_object *)cmd);
            stack_changed(st);
            return 0;  /* absorbed: no new entry, but it ran */
        }
    }
    if (!stack_reserve(&st->undo, st->n_undo + 1, &st->cap_undo)) {
        fdk__set_error("fdk_undo_stack_push: out of memory");
        return -1;
    }
    st->undo[st->n_undo++] = cmd;
    /* the limit drops the OLDEST (documented; the header's "-1 at
     * the limit" is superseded) */
    if (st->limit > 0 && st->n_undo > st->limit) {
        fdk_object_unref((fdk_object *)st->undo[0]);
        memmove(st->undo, st->undo + 1,
                sizeof(*st->undo) * (size_t)(st->n_undo - 1));
        st->n_undo--;
    }
    stack_changed(st);
    return 0;
}

int fdk_undo_stack_undo(fdk_undo_stack *stack)
{
    if (!stack || ((undo_stack *)stack)->n_undo == 0)
        return 1;  /* nothing to undo */
    undo_stack *st = (undo_stack *)stack;
    fdk_command *cmd = st->undo[st->n_undo - 1];
    cmd->undo(cmd, cmd->user);
    st->n_undo--;
    if (!stack_reserve(&st->redo, st->n_redo + 1, &st->cap_redo)) {
        /* the redo slot failed: the command is simply gone */
        fdk_object_unref((fdk_object *)cmd);
        stack_changed(st);
        return 0;
    }
    st->redo[st->n_redo++] = cmd;
    stack_changed(st);
    return 0;
}

int fdk_undo_stack_redo(fdk_undo_stack *stack)
{
    if (!stack || ((undo_stack *)stack)->n_redo == 0)
        return 1;  /* nothing to redo */
    undo_stack *st = (undo_stack *)stack;
    fdk_command *cmd = st->redo[st->n_redo - 1];
    cmd->execute(cmd, cmd->user);
    st->n_redo--;
    if (!stack_reserve(&st->undo, st->n_undo + 1, &st->cap_undo)) {
        fdk_object_unref((fdk_object *)cmd);
        stack_changed(st);
        return 0;
    }
    st->undo[st->n_undo++] = cmd;
    stack_changed(st);
    return 0;
}

bool fdk_undo_stack_can_undo(fdk_undo_stack *stack)
{
    return stack && ((undo_stack *)stack)->n_undo > 0;
}

bool fdk_undo_stack_can_redo(fdk_undo_stack *stack)
{
    return stack && ((undo_stack *)stack)->n_redo > 0;
}

int fdk_undo_stack_n_undo(fdk_undo_stack *stack)
{
    return stack ? ((undo_stack *)stack)->n_undo : 0;
}

int fdk_undo_stack_n_redo(fdk_undo_stack *stack)
{
    return stack ? ((undo_stack *)stack)->n_redo : 0;
}

const char *fdk_undo_stack_label(fdk_undo_stack *stack, bool redo)
{
    if (!stack)
        return NULL;
    undo_stack *st = (undo_stack *)stack;
    if (redo)
        return st->n_redo > 0
                   ? st->redo[st->n_redo - 1]->label
                   : NULL;
    return st->n_undo > 0 ? st->undo[st->n_undo - 1]->label : NULL;
}

void fdk_undo_stack_clear(fdk_undo_stack *stack)
{
    if (!stack)
        return;
    undo_stack *st = (undo_stack *)stack;
    for (int i = 0; i < st->n_undo; i++)
        fdk_object_unref((fdk_object *)st->undo[i]);
    for (int i = 0; i < st->n_redo; i++)
        fdk_object_unref((fdk_object *)st->redo[i]);
    st->n_undo = st->n_redo = 0;
    stack_changed(st);
}

/* --------------------------------------------------------- state machines */

typedef struct {
    char *from;      /* "*" = any state */
    char *event;
    char *to;
} transition;

/* a value a state gives a property whenever it is entered */
typedef struct {
    char *state;
    fdk_object *obj; /* referenced */
    char *name;
    fdk_value value; /* owned */
} assignment;

/* the animation of one transition (from, event), both "*" for every
 * transition of the event */
typedef struct anim_rule {
    char *from, *event;
    double duration_s; /* 0: snap */
    fdk_curve curve;
    fdk_window *clock; /* borrowed; NULL: the core timers */
} anim_rule;

typedef struct {
    fdk_object object;
    char *current;
    transition *trans;
    int n_trans, cap_trans;
    char **history;  /* the states we left, oldest first */
    int n_history, cap_history;
    assignment *assign;
    int n_assign, cap_assign;
    struct anim_rule *rules;
    int n_rules, cap_rules;
    fdk_tween *tween;     /* the animation of the last transition */
    double duration_s;    /* the default animation (0: snap) */
    fdk_curve curve;
    fdk_window *clock;    /* borrowed */
} machine;

static void machine_enter(machine *m, const char *state, const struct anim_rule *rule);
static const struct anim_rule *machine_rule(const machine *m, const char *from,
                                             const char *event);

static fdk_type_id machine_type_id = FDK_TYPE_INVALID;

static void machine_finalize(fdk_object *obj, void *class)
{
    (void)class;
    machine *m = (machine *)obj;
    for (int i = 0; i < m->n_trans; i++) {
        free(m->trans[i].from);
        free(m->trans[i].event);
        free(m->trans[i].to);
    }
    free(m->trans);
    for (int i = 0; i < m->n_history; i++)
        free(m->history[i]);
    free(m->history);
    free(m->current);
    for (int i = 0; i < m->n_assign; i++) {
        free(m->assign[i].state);
        if (m->assign[i].obj)
            fdk_object_unref(m->assign[i].obj);
        free(m->assign[i].name);
        fdk_value_clear(&m->assign[i].value);
    }
    free(m->assign);
    for (int i = 0; i < m->n_rules; i++) {
        free(m->rules[i].from);
        free(m->rules[i].event);
    }
    free(m->rules);
    fdk_tween_free(m->tween);
}

fdk_state_machine *fdk_state_machine_new(const char *initial)
{
    if (!initial || !initial[0]) {
        fdk__set_error("fdk_state_machine_new: an initial state is "
                       "required");
        return NULL;
    }
    if (machine_type_id == FDK_TYPE_INVALID) {
        machine_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_state_machine",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(machine),
            .finalize = machine_finalize,
        });
    }
    if (machine_type_id == FDK_TYPE_INVALID)
        return NULL;
    machine *m = (machine *)fdk_object_new(machine_type_id);
    if (!m)
        return NULL;
    m->current = strdup(initial);
    if (!m->current) {
        fdk_object_unref(&m->object);
        return NULL;
    }
    return (fdk_state_machine *)m;
}

int fdk_state_machine_add(fdk_state_machine *mach, const char *from,
                          const char *event, const char *to)
{
    if (!mach || !from || !event || !to) {
        fdk__set_error("fdk_state_machine_add: bad argument");
        return -1;
    }
    machine *m = (machine *)mach;
    if (m->n_trans == m->cap_trans) {
        int cap = m->cap_trans ? m->cap_trans * 2 : 8;
        transition *grown =
            realloc(m->trans, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            fdk__set_error("fdk_state_machine_add: out of memory");
            return -1;
        }
        m->trans = grown;
        m->cap_trans = cap;
    }
    transition *t = &m->trans[m->n_trans];
    t->from = strdup(from);
    t->event = strdup(event);
    t->to = strdup(to);
    if (!t->from || !t->event || !t->to) {
        free(t->from);
        free(t->event);
        free(t->to);
        fdk__set_error("fdk_state_machine_add: out of memory");
        return -1;
    }
    m->n_trans++;
    return 0;
}

static bool history_push(machine *m, const char *state)
{
    if (m->n_history == m->cap_history) {
        int cap = m->cap_history ? m->cap_history * 2 : 8;
        char **grown =
            realloc(m->history, sizeof(*grown) * (size_t)cap);
        if (!grown)
            return false;
        m->history = grown;
        m->cap_history = cap;
    }
    m->history[m->n_history] = strdup(state);
    if (!m->history[m->n_history])
        return false;
    m->n_history++;
    return true;
}

int fdk_state_machine_send(fdk_state_machine *mach, const char *event)
{
    if (!mach || !event) {
        fdk__set_error("fdk_state_machine_send: bad argument");
        return -1;
    }
    machine *m = (machine *)mach;
    /* a registered (from == current) transition wins over "*" */
    transition *match = NULL, *wildcard = NULL;
    for (int i = 0; i < m->n_trans; i++) {
        if (strcmp(m->trans[i].event, event) != 0)
            continue;
        if (strcmp(m->trans[i].from, m->current) == 0)
            match = &m->trans[i];
        else if (strcmp(m->trans[i].from, "*") == 0)
            wildcard = &m->trans[i];
    }
    transition *t = match ? match : wildcard;
    if (!t || strcmp(t->to, m->current) == 0)
        return 1;  /* no applicable transition (or a self-loop) */
    if (!history_push(m, m->current)) {
        fdk__set_error("fdk_state_machine_send: out of memory");
        return -1;
    }
    char *next = strdup(t->to);
    if (!next) {
        m->n_history--;  /* undo the push */
        free(m->history[m->n_history]);
        fdk__set_error("fdk_state_machine_send: out of memory");
        return -1;
    }
    fdk_machine_event ev = { .from = m->current,
                             .event = t->event,
                             .to = next };
    free(m->current);
    m->current = next;
    machine_enter(m, next, machine_rule(m, t->from, t->event));
    fdk_signal_emit((fdk_object *)mach, "transition", &ev);
    return 0;
}

/* the animation of the transition (from, event): its own rule, then
 * the rule for every transition of the event, then the machine's */
static const struct anim_rule *machine_rule(const machine *m, const char *from,
                                             const char *event)
{
    const struct anim_rule *any = NULL;
    for (int i = 0; i < m->n_rules; i++) {
        if (strcmp(m->rules[i].event, event) != 0)
            continue;
        if (strcmp(m->rules[i].from, from) == 0)
            return &m->rules[i];
        if (strcmp(m->rules[i].from, "*") == 0 && !any)
            any = &m->rules[i];
    }
    return any;
}

/* a state's assignments on entering it: the numeric ones whose values
 * change tween when the transition animates, the others (and every one
 * of a transition that does not, or under reduced motion) are written
 * at once. The animation of the transition before is replaced. */
static void machine_enter(machine *m, const char *state, const struct anim_rule *rule)
{
    if (!m->n_assign)
        return;
    bool animate = rule ? rule->duration_s > 0 : m->duration_s > 0;
    double duration = rule ? rule->duration_s : m->duration_s;
    fdk_curve curve = rule ? rule->curve : m->curve;
    fdk_window *clock = rule ? rule->clock : m->clock;
    fdk_design d;
    fdk_design_current(&d);
    fdk_tween *t = animate && !d.reduce_motion ? fdk_tween_new(clock) : NULL;
    for (int i = 0; i < m->n_assign; i++) {
        assignment *a = &m->assign[i];
        if (strcmp(a->state, state) != 0)
            continue;
        bool numeric = a->value.type == FDK_VALUE_INT || a->value.type == FDK_VALUE_DOUBLE ||
                       a->value.type == FDK_VALUE_BOOL;
        if (t && numeric && fdk_tween_to(t, a->obj, a->name,
                                         fdk_value_as_double(&a->value)) == 0)
            continue;
        fdk_object_set_property(a->obj, a->name, &a->value);
    }
    if (m->tween) {
        fdk_tween_free(m->tween);
        m->tween = NULL;
    }
    if (t) {
        if (fdk_tween_count(t) > 0 && fdk_tween_run(t, duration, curve) == 0)
            m->tween = t;
        else
            fdk_tween_free(t);
    }
}

int fdk_state_machine_assign(fdk_state_machine *mach, const char *state,
                             fdk_object *obj, const char *property,
                             const fdk_value *value)
{
    if (!mach || !state || !obj || !property || !value) {
        fdk__set_error("fdk_state_machine_assign: bad argument");
        return -1;
    }
    machine *m = (machine *)mach;
    int index = fdk_type_find_property(fdk_object_type(obj), property);
    if (index < 0 || !(fdk_type_property(fdk_object_type(obj), index)->flags & FDK_PROP_WRITE)) {
        fdk__set_error("fdk_state_machine_assign: %s is not a writable property of %s",
                       property, fdk_type_name(fdk_object_type(obj)));
        return -1;
    }
    assignment *a = NULL;
    for (int i = 0; i < m->n_assign; i++)
        if (m->assign[i].obj == obj && strcmp(m->assign[i].state, state) == 0 &&
            strcmp(m->assign[i].name, property) == 0)
            a = &m->assign[i];
    if (!a) {
        if (m->n_assign == m->cap_assign) {
            int cap = m->cap_assign ? m->cap_assign * 2 : 8;
            assignment *grown = realloc(m->assign, sizeof *grown * (size_t)cap);
            if (!grown) {
                fdk__set_error("fdk_state_machine_assign: out of memory");
                return -1;
            }
            m->assign = grown;
            m->cap_assign = cap;
        }
        a = &m->assign[m->n_assign];
        a->state = strdup(state);
        a->name = strdup(property);
        a->obj = fdk_object_ref(obj);
        a->value.type = FDK_VALUE_NONE;
        if (!a->state || !a->name) {
            free(a->state);
            free(a->name);
            fdk_object_unref(a->obj);
            fdk__set_error("fdk_state_machine_assign: out of memory");
            return -1;
        }
        m->n_assign++;
    }
    fdk_value copy;
    copy.type = FDK_VALUE_NONE;
    if (fdk_value_copy(&copy, value) != 0) {
        fdk__set_error("fdk_state_machine_assign: out of memory");
        return -1;
    }
    fdk_value_clear(&a->value);
    a->value = copy;
    if (strcmp(m->current, state) == 0)
        fdk_object_set_property(obj, property, &a->value);
    return 0;
}

int fdk_state_machine_animate(fdk_state_machine *mach, const char *from,
                              const char *event, double duration_s,
                              fdk_curve curve, fdk_window *clock)
{
    if (!mach || !from || !event || !isfinite(duration_s) || duration_s < 0) {
        fdk__set_error("fdk_state_machine_animate: bad argument");
        return -1;
    }
    machine *m = (machine *)mach;
    struct anim_rule *r = NULL;
    for (int i = 0; i < m->n_rules; i++)
        if (strcmp(m->rules[i].from, from) == 0 && strcmp(m->rules[i].event, event) == 0)
            r = &m->rules[i];
    if (!r) {
        if (m->n_rules == m->cap_rules) {
            int cap = m->cap_rules ? m->cap_rules * 2 : 4;
            struct anim_rule *grown = realloc(m->rules, sizeof *grown * (size_t)cap);
            if (!grown) {
                fdk__set_error("fdk_state_machine_animate: out of memory");
                return -1;
            }
            m->rules = grown;
            m->cap_rules = cap;
        }
        r = &m->rules[m->n_rules];
        r->from = strdup(from);
        r->event = strdup(event);
        if (!r->from || !r->event) {
            free(r->from);
            free(r->event);
            fdk__set_error("fdk_state_machine_animate: out of memory");
            return -1;
        }
        m->n_rules++;
    }
    r->duration_s = duration_s;
    r->curve = curve;
    r->clock = clock;
    return 0;
}

int fdk_state_machine_set_animation(fdk_state_machine *mach, double duration_s,
                                    fdk_curve curve, fdk_window *clock)
{
    if (!mach || !isfinite(duration_s) || duration_s < 0) {
        fdk__set_error("fdk_state_machine_set_animation: bad argument");
        return -1;
    }
    machine *m = (machine *)mach;
    m->duration_s = duration_s;
    m->curve = curve;
    m->clock = clock;
    return 0;
}

bool fdk_state_machine_animating(const fdk_state_machine *mach)
{
    return mach && fdk_tween_playing(((const machine *)mach)->tween);
}

const char *fdk_state_machine_state(fdk_state_machine *mach)
{
    return mach ? ((machine *)mach)->current : NULL;
}

int fdk_state_machine_return(fdk_state_machine *mach)
{
    if (!mach) {
        fdk__set_error("fdk_state_machine_return: bad argument");
        return -1;
    }
    machine *m = (machine *)mach;
    if (m->n_history == 0)
        return 1;
    char *target = m->history[m->n_history - 1];
    char *next = strdup(target);
    if (!next) {
        fdk__set_error("fdk_state_machine_return: out of memory");
        return -1;
    }
    m->n_history--;
    free(target);
    fdk_machine_event ev = { .from = m->current,
                             .event = "return",
                             .to = next };
    free(m->current);
    m->current = next;
    machine_enter(m, next, NULL);
    fdk_signal_emit((fdk_object *)mach, "transition", &ev);
    return 0;
}

int fdk_state_machine_history_depth(fdk_state_machine *mach)
{
    return mach ? ((machine *)mach)->n_history : 0;
}
