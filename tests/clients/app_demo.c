/* app_demo — Phase 1's application object as a runnable program,
 * headless: lifecycle hooks (startup/activate/open/shutdown), the
 * single-instance socket with command-line forwarding, background
 * holds deferring quit, session state, the inhibition registry,
 * action groups with accelerators, the undo stack with command
 * merging, and a state machine with history. It self-verifies and
 * exits non-zero on failure.
 */
#include "fdk/fdk.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#else
#include <windows.h>
#include <direct.h>
#endif

/* small portable helpers for the demo's scratch directories */
static int demo_setenv(const char *name, const char *value)
{
#ifndef _WIN32
    return setenv(name, value, 1);
#else
    return _putenv_s(name, value) == 0 ? 0 : -1;
#endif
}

static int failures;

static void check(bool ok, const char *what)
{
    printf("  %-56s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok)
        failures++;
}

/* ------------------------------------------------------------ callbacks */

static char life_log[128];

static void on_startup(fdk_object *app, void *event, void *user)
{
    (void)app; (void)event; (void)user;
    strcat(life_log, "S");
}

static void on_activate(fdk_object *app, void *event, void *user)
{
    (void)app; (void)event; (void)user;
    strcat(life_log, "a");
}

static void on_open(fdk_object *app, void *event, void *user)
{
    (void)app; (void)user;
    const fdk_app_open_event *ev = event;
    char buf[64];
    snprintf(buf, sizeof(buf), "O%d:%s", ev->n_paths,
             ev->n_paths > 0 ? ev->paths[0] : "");
    strcat(life_log, buf);
}

static void on_shutdown(fdk_object *app, void *event, void *user)
{
    (void)app; (void)event; (void)user;
    strcat(life_log, "x");
}

static void on_args(fdk_object *app, void *event, void *user)
{
    (void)app; (void)user;
    const fdk_app_args_event *ev = event;
    char buf[64];
    snprintf(buf, sizeof(buf), "C%d:%s", ev->argc,
             ev->argc > 0 ? ev->argv[0] : "");
    strcat(life_log, buf);
}

static void hold_releaser(void *user)
{
    fdk_app *app = user;
    /* two holds: the first release keeps the deferred quit pending,
     * the second lands it */
    fdk_app_release(app);
    fdk_app_release(app);
}

static bool quit_from_timeout(void *user)
{
    fdk_app_quit((fdk_app *)user, 7);
    return false;
}

/* actions */
static int action_runs;
static void on_action(fdk_action_group *g, const char *name,
                      void *user)
{
    (void)g;
    action_runs += strcmp(name, (const char *)user) == 0;
}

/* undo commands over a shared counter */
typedef struct {
    int *value;
    int delta;
} counter_cmd;

static int executed, undone, merged, destroyed;

static void cmd_execute(fdk_command *cmd, void *user)
{
    (void)cmd;
    counter_cmd *c = user;
    *c->value += c->delta;
    executed++;
}

static void cmd_undo(fdk_command *cmd, void *user)
{
    (void)cmd;
    counter_cmd *c = user;
    *c->value -= c->delta;
    undone++;
}

/* merge consecutive same-direction deltas (command merging); the
 * next command's state rides on its "counter" data key */
static bool cmd_merge(fdk_command *cmd, fdk_command *next, void *user)
{
    (void)cmd;
    counter_cmd *a = user;
    counter_cmd *b = fdk_object_get_data((fdk_object *)next,
                                         "counter");
    if (a && b && a->value == b->value &&
        (a->delta > 0) == (b->delta > 0)) {
        a->delta += b->delta;
        merged++;
        return true;
    }
    return false;
}

static void cmd_destroy(void *user)
{
    free(user);
    destroyed++;
}

int main(void)
{
    /* a private runtime/config area for this demo run */
#ifndef _WIN32
    char runtime_dir[] = "/tmp/fdk-app-demo-XXXXXX";
    char config_dir[] = "/tmp/fdk-app-cfg-XXXXXX";
    if (!mkdtemp(runtime_dir) || !mkdtemp(config_dir)) {
        printf("mkdtemp failed\n");
        return 1;
    }
    demo_setenv("XDG_RUNTIME_DIR", runtime_dir);
    demo_setenv("XDG_CONFIG_HOME", config_dir);
#else
    /* Windows: scratch directories under %TEMP%-style fixed names */
    char runtime_dir[] = "C:\\Windows\\Temp\\fdk-app-demo";
    char config_dir[] = "C:\\Windows\\Temp\\fdk-app-cfg";
    _mkdir(runtime_dir);
    _mkdir(config_dir);
    demo_setenv("XDG_RUNTIME_DIR", runtime_dir);
    demo_setenv("XDG_CONFIG_HOME", config_dir);
#endif

    fdk_app *app = fdk_app_new("demo.app");
    check(app != NULL, "fdk_app_new");
    check(fdk_app_is_primary(app), "primary before run (no owner)");

    fdk_signal_connect((fdk_object *)app, "startup", on_startup,
                       NULL);
    fdk_signal_connect((fdk_object *)app, "activate", on_activate,
                       NULL);
    fdk_signal_connect((fdk_object *)app, "open", on_open, NULL);
    fdk_signal_connect((fdk_object *)app, "shutdown", on_shutdown,
                       NULL);
    fdk_signal_connect((fdk_object *)app, "command-line", on_args,
                       NULL);

    /* --- the secondary path: someone already owns the socket ---- */
    printf("single instance: a competing listener makes us the "
           "secondary\n");
    int rc = -1;
#ifndef _WIN32
    char sock[128];
    snprintf(sock, sizeof(sock), "%s/demo.app.sock", runtime_dir);
    int rival = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, sock);
    check(bind(rival, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
              listen(rival, 4) == 0, "the rival binds the socket");
    char *argv1[] = { (char *)"demo", (char *)"--flag",
                      (char *)"file.txt" };
    rc = fdk_app_run(app, 3, argv1);
    check(rc == 0 && !fdk_app_is_primary(app),
          "the secondary forwards and returns 0");
    check(strcmp(life_log, "") == 0, "the secondary never activates");
    /* read what was forwarded */
    int conn = accept(rival, NULL, NULL);
    check(conn >= 0, "the forward connected to the rival");
    if (conn >= 0) {
        uint32_t argc2 = 0;
        ssize_t got = read(conn, &argc2, 4);
        check(got == 4 && argc2 == 3,
              "the forwarded argc (whole read, 3 args)");
        char first[64] = "";
        uint32_t len = 0;
        got = read(conn, &len, 4);
        check(got == 4, "the forwarded argv length arrives whole");
        if (got == 4 && len < sizeof(first)) {
            got = read(conn, first, len);
            check(got == (ssize_t)len, "the forwarded argv arrives whole");
        } else {
            check(false, "the forwarded argv arrives whole");
        }
        check(strcmp(first, "demo") == 0, "the forwarded argv");
        close(conn);
    }
    close(rival);
    unlink(sock);
#else
    /* Windows has no Unix sockets: the app is always the primary
     * there (documented), so the forwarding test does not apply */
    printf("  (the socket machinery is POSIX-only: skipped)\n");
#endif

    /* --- the primary run: lifecycle + open + quit --------------- */
    printf("lifecycle: startup, open (paths), quit from a timer\n");
    fdk_main_timeout_add(fdk_main_context_default(),
                         FDK_PRIORITY_DEFAULT, 30, 0,
                         quit_from_timeout, app);
    life_log[0] = '\0';
    char *argv2[] = { (char *)"demo", (char *)"a.txt",
                      (char *)"b.txt" };
    rc = fdk_app_run(app, 3, argv2);
    check(rc == 7, "run returns the quit code (7)");
    check(strcmp(life_log, "SO2:a.txtx") == 0, "startup, open with "
          "two paths, shutdown");
    if (strcmp(life_log, "SO2:a.txtx") != 0)
        printf("    actual: \"%s\"\n", life_log);

    /* --- background holds defer quit ---------------------------- */
    printf("holds: quit waits for the last release\n");
    fdk_app_hold(app);
    fdk_app_hold(app);
    fdk_main_timeout_add(fdk_main_context_default(),
                         FDK_PRIORITY_DEFAULT, 10, 0,
                         quit_from_timeout, app);
    life_log[0] = '\0';
    /* the releaser runs on a worker; its callback is delivered by
     * the app's own async poll, after the quit request landed */
    fdk_job *job = fdk_job_run(hold_releaser, NULL, app);
    rc = fdk_app_run(app, 0, NULL);
    check(rc == 7, "the deferred quit still delivers the code");
    check(fdk_app_holds(app) == 0, "holds returned to zero");
    fdk_async_wait_all(2000);
    fdk_job_free(job);
    check(strcmp(life_log, "Sax") == 0, "activate when no paths");
    if (strcmp(life_log, "Sax") != 0)
        printf("    actual: \"%s\" rc=%d\n", life_log, rc);

    /* --- session state ------------------------------------------- */
    printf("session: save and load round trip\n");
    check(fdk_app_session_save(app, "open=file.txt;line=42") == 0,
          "session_save");
    char *state = fdk_app_session_load(app);
    check(state && strcmp(state, "open=file.txt;line=42") == 0,
          "session_load round trips");
    free(state);
    check(fdk_app_session_save(app, NULL) == 0 &&
              fdk_app_session_load(app) == NULL, "a NULL state "
          "removes the session");

    /* --- inhibition ----------------------------------------------- */
    printf("inhibition: the cookie registry\n");
    int c1 = fdk_app_inhibit(app, FDK_INHIBIT_SLEEP, "rendering");
    int c2 = fdk_app_inhibit(app, FDK_INHIBIT_IDLE, NULL);
    check(c1 > 0 && c2 > 0 && c1 != c2, "cookies are positive and "
          "distinct");
    check(fdk_app_inhibited(app) ==
              (FDK_INHIBIT_SLEEP | FDK_INHIBIT_IDLE), "the OR of "
          "active flags");
    fdk_app_uninhibit(app, c1);
    check(fdk_app_inhibited(app) == FDK_INHIBIT_IDLE, "uninhibit "
          "leaves the rest");
    fdk_app_uninhibit(app, 9999);  /* unknown: ignored */
    fdk_app_uninhibit(app, c2);
    check(fdk_app_inhibited(app) == 0, "all released");

    /* --- actions and accelerators --------------------------------- */
    printf("actions: groups, enable state, accelerators\n");
    fdk_action_group *acts = fdk_app_actions(app);
    check(acts != NULL, "the app owns an action group");
    check(fdk_action_group_add(acts, "save", on_action, (void *)"save") == 0 &&
          fdk_action_group_add(acts, "quit", on_action, (void *)"quit") == 0,
          "add two actions");
    check(fdk_action_group_add(acts, "save", on_action, NULL) == -1,
          "duplicate names refuse");
    check(fdk_action_group_has(acts, "save") &&
          !fdk_action_group_has(acts, "nope"), "has");
    check(fdk_action_group_n(acts) == 2 &&
          strcmp(fdk_action_group_name(acts, 0), "save") == 0,
          "names in insertion order");
    check(fdk_action_group_activate(acts, "save") == 0 &&
          action_runs == 1, "activate runs the callback");
    fdk_action_group_set_enabled(acts, "save", false);
    check(!fdk_action_group_enabled(acts, "save") &&
              fdk_action_group_activate(acts, "save") == -1,
          "a disabled action refuses");
    fdk_action_group_set_enabled(acts, "save", true);
    check(fdk_app_add_accelerator(app, "save", "Ctrl+S") == 0 &&
          fdk_app_add_accelerator(app, "quit", "Ctrl+Q") == 0,
          "accelerators parse");
    check(fdk_app_add_accelerator(app, "nope", "Ctrl+S") == -1,
          "accelerators need a real action");
    check(fdk_app_add_accelerator(app, "save", "Ctrl+") == -1,
          "an accelerator without a key refuses");
    action_runs = 0;
    check(fdk_app_accelerator_handle(app, 's', FDK_KEY_NONE,
                                     FDK_MOD_CTRL) &&
          action_runs == 1, "Ctrl+S dispatches to save");
    check(fdk_app_accelerator_handle(app, 'S', FDK_KEY_NONE,
                                     FDK_MOD_CTRL | FDK_MOD_SHIFT) ==
              false,
          "Ctrl+Shift+S does not hit Ctrl+S");
    check(fdk_app_accelerator_handle(app, 'x', FDK_KEY_NONE,
                                     FDK_MOD_CTRL) == false,
          "an unbound key does nothing");

    /* --- the undo stack -------------------------------------------- */
    printf("undo: execute, undo/redo, merging, the limit\n");
    int value = 0;
    fdk_undo_stack *stack = fdk_undo_stack_new(3);
    fdk_command *c;
    counter_cmd *cc;
    cc = malloc(sizeof(*cc));
    cc->value = &value;
    cc->delta = 1;
    c = fdk_command_new("insert", cmd_execute, cmd_undo, cmd_merge,
                        cmd_destroy, cc);
    fdk_object_set_data((fdk_object *)c, "counter", cc, NULL);
    check(c && strcmp(fdk_command_label(c), "insert") == 0,
          "commands carry labels");
    fdk_undo_stack_push(stack, c);
    cc = malloc(sizeof(*cc));
    cc->value = &value;
    cc->delta = 2;
    c = fdk_command_new("insert", cmd_execute, cmd_undo, cmd_merge,
                        cmd_destroy, cc);
    fdk_object_set_data((fdk_object *)c, "counter", cc, NULL);
    fdk_undo_stack_push(stack, c);
    check(merged == 1 && fdk_undo_stack_n_undo(stack) == 1,
          "consecutive inserts merged into one");
    check(value == 3, "the merged deltas applied");
    cc = malloc(sizeof(*cc));
    cc->value = &value;
    cc->delta = -1;
    c = fdk_command_new("delete", cmd_execute, cmd_undo, cmd_merge,
                        cmd_destroy, cc);
    fdk_object_set_data((fdk_object *)c, "counter", cc, NULL);
    fdk_undo_stack_push(stack, c);
    check(fdk_undo_stack_n_undo(stack) == 2 && value == 2,
          "an opposite direction does not merge");
    check(fdk_undo_stack_can_redo(stack) == false, "pushing clears "
          "redo");
    fdk_undo_stack_undo(stack);
    check(value == 3 && fdk_undo_stack_can_redo(stack), "undo "
          "restores and stages redo");
    fdk_undo_stack_redo(stack);
    check(value == 2 && fdk_undo_stack_label(stack, false) &&
          strcmp(fdk_undo_stack_label(stack, false), "delete") == 0,
          "redo reapplies");
    /* the limit drops the oldest */
    for (int i = 0; i < 4; i++) {
        cc = malloc(sizeof(*cc));
        cc->value = &value;
        cc->delta = 0;
        c = fdk_command_new("noop", cmd_execute, cmd_undo, NULL,
                            cmd_destroy, cc);
        fdk_object_set_data((fdk_object *)c, "counter", cc, NULL);
        fdk_undo_stack_push(stack, c);
    }
    check(fdk_undo_stack_n_undo(stack) == 3, "the limit drops the "
          "oldest (limit 3)");
    fdk_undo_stack_clear(stack);
    check(fdk_undo_stack_n_undo(stack) == 0 &&
          fdk_undo_stack_undo(stack) == 1, "clear empties; undo "
          "declines");
    fdk_object_unref((fdk_object *)stack);
    check(destroyed == 7, "every command's state was freed (7)");

    /* --- the state machine ----------------------------------------- */
    printf("state machine: transitions, wildcards, history\n");
    fdk_state_machine *m = fdk_state_machine_new("idle");
    fdk_state_machine_add(m, "idle", "start", "running");
    fdk_state_machine_add(m, "running", "pause", "paused");
    fdk_state_machine_add(m, "paused", "resume", "running");
    fdk_state_machine_add(m, "*", "reset", "idle");
    check(strcmp(fdk_state_machine_state(m), "idle") == 0, "the "
          "initial state");
    check(fdk_state_machine_send(m, "pause") == 1, "no transition: "
          "1, state unchanged");
    check(fdk_state_machine_send(m, "start") == 0 &&
              strcmp(fdk_state_machine_state(m), "running") == 0,
          "a registered transition fires");
    check(fdk_state_machine_history_depth(m) == 1, "history "
          "records the state we left");
    fdk_state_machine_send(m, "pause");
    fdk_state_machine_send(m, "reset");
    check(strcmp(fdk_state_machine_state(m), "idle") == 0, "the "
          "wildcard transition (any state -> idle)");
    fdk_state_machine_send(m, "start");
    check(fdk_state_machine_return(m) == 0 &&
              strcmp(fdk_state_machine_state(m), "idle") == 0,
          "return pops the history");
    while (fdk_state_machine_return(m) == 0)
        ;  /* drain the remaining history */
    check(fdk_state_machine_return(m) == 1 &&
              fdk_state_machine_history_depth(m) == 0,
          "an empty history declines");
    fdk_object_unref((fdk_object *)m);

    fdk_object_unref((fdk_object *)app);
#ifndef _WIN32
    unlink(sock);
    rmdir(runtime_dir);
    rmdir(config_dir);
#else
    (void)runtime_dir;
    (void)config_dir;
#endif
    printf("done (%d failures) — the application layer is "
           "foundation-compatible: no window was created.\n",
           failures);
    return failures ? 1 : 0;
}
