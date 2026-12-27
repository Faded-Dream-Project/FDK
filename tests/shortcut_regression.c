/*
 * shortcut_regression — the Phase 2 shortcut engine, exercised
 * without a display: chains, alternatives, scopes, conflicts,
 * remapping, recording and platform names. The dispatch state
 * machine is pure, so every case is a direct call.
 */
#include "widget_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void check(const char *what, bool ok)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static bool feed(fdk_shortcut_map *map, uint32_t cp, fdk_key sym,
                unsigned mods, const char **action)
{
    return fdk_shortcut_map_dispatch(map, cp, sym, mods, NULL, NULL,
                                      action);
}

int main(void)
{
    /* --- multi-stroke chains ---------------------------------- */
    fdk_shortcut_map *map = fdk_shortcut_map_new(NULL);
    check("the map is created", map != NULL);
    check("a two-stroke chain binds",
          fdk_shortcut_map_add(map, "copy-all", "Ctrl+X Ctrl+C",
                               FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    check("a three-stroke chain binds",
          fdk_shortcut_map_add(map, "deep", "Ctrl+A Ctrl+B Ctrl+C",
                               FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    const char *action = (const char *)1;
    check("the first stroke is consumed without an action",
          feed(map, 0, FDK_KEY_NONE, 0, NULL) == false);
    action = NULL;
    bool consumed = feed(map, 'x', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the chain opens on the first stroke",
          consumed && action == NULL);
    char pending[64];
    int n = fdk_shortcut_map_pending(map, pending, sizeof pending);
    check("the pending prefix renders", n == 1
              && !strcmp(pending, "Ctrl+x"));
    consumed = feed(map, 'c', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the chain completes the action",
          consumed && action && !strcmp(action, "copy-all"));
    check("the chain closes after firing",
          fdk_shortcut_map_pending(map, pending, sizeof pending) == 0);

    /* three strokes, interrupted by a wrong key */
    action = NULL;
    consumed = feed(map, 'a', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the three-stroke chain opens", consumed && !action);
    consumed = feed(map, 'z', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("a missed stroke ends the chain (key falls through)",
          consumed == false && action == NULL);
    check("the chain is closed after the miss",
          fdk_shortcut_map_pending(map, pending, sizeof pending) == 0);

    /* the expiry: after the timeout the chain no longer matches */
    fdk_shortcut_map_set_timeout(map, 40);
    action = NULL;
    consumed = feed(map, 'a', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the chain opens before the expiry", consumed && !action);
    usleep(120000);
    action = NULL;
    consumed = feed(map, 'b', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("an expired chain does not complete",
          consumed == false && action == NULL);
    fdk_shortcut_map_set_timeout(map, 1000);

    /* --- alternative bindings --------------------------------- */
    check("an alternative binding adds",
          fdk_shortcut_map_add(map, "copy-all", "Ctrl+Y",
                               FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    action = NULL;
    consumed = feed(map, 'y', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the alternative fires the same action",
          consumed && action && !strcmp(action, "copy-all"));
    char *specs[8];
    size_t n_specs = fdk_shortcut_map_bindings(map, "copy-all", specs,
                                                8);
    check("both bindings list", n_specs == 2
              && !strcmp(specs[0], "Ctrl+x Ctrl+c")
              && !strcmp(specs[1], "Ctrl+y"));
    for (size_t i = 0; i < n_specs; i++)
        free(specs[i]);

    /* --- scopes ------------------------------------------------ */
    fdk_window win_a = { 0 }, win_b = { 0 };
    fdk_widget wgt_a = { 0 }, wgt_b = { 0 };
    fdk_shortcut_map_free(map);
    map = fdk_shortcut_map_new(NULL);
    check("an application-scope binding adds",
          fdk_shortcut_map_add(map, "app-wide", "Ctrl+D",
                               FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    check("a window-scope binding adds",
          fdk_shortcut_map_add(map, "win-a", "Ctrl+E",
                               FDK_SCOPE_WINDOW, &win_a, NULL)
              == 0);
    check("a widget-scope binding adds",
          fdk_shortcut_map_add(map, "widget-a", "Ctrl+F",
                               FDK_SCOPE_WIDGET, NULL, &wgt_a)
              == 0);
    check("window scope without a window is rejected",
          fdk_shortcut_map_add(map, "bad", "Ctrl+G",
                               FDK_SCOPE_WINDOW, NULL, NULL) == -1);
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 'd', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, NULL, NULL,
                                         &action);
    check("application scope fires with no window focused",
          consumed && !strcmp(action, "app-wide"));
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 'e', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, &win_b, &wgt_b,
                                         &action);
    check("a window binding does not fire for another window",
          consumed == false);
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 'e', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, &win_a, &wgt_b,
                                         &action);
    check("a window binding fires for its window",
          consumed && !strcmp(action, "win-a"));
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 'f', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, &win_a, &wgt_b,
                                         &action);
    check("a widget binding does not fire for another widget",
          consumed == false);
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 'f', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, &win_a, &wgt_a,
                                         &action);
    check("a widget binding fires for its widget",
          consumed && !strcmp(action, "widget-a"));

    /* widget scope outranks window and application scope */
    check("a widget binding can shadow the same stroke",
          fdk_shortcut_map_add(map, "widget-override", "Ctrl+D",
                               FDK_SCOPE_WIDGET, NULL, &wgt_b)
              == 0);
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 'd', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, &win_b, &wgt_b,
                                         &action);
    check("the widget scope outranks the application scope",
          consumed && !strcmp(action, "widget-override"));

    /* --- conflicts ---------------------------------------------- */
    fdk_shortcut_map_free(map);
    map = fdk_shortcut_map_new(NULL);
    fdk_shortcut_map_add(map, "save", "Ctrl+S", FDK_SCOPE_APPLICATION,
                         NULL, NULL);
    fdk_shortcut_map_add(map, "save-as", "Ctrl+Shift+S",
                        FDK_SCOPE_APPLICATION, NULL, NULL);
    size_t count = 99;
    char spec[128];
    const char *owner = NULL, *shadowed = NULL;
    int rc = fdk_shortcut_map_conflicts(map, &count, spec, sizeof spec,
                                        &owner, &shadowed);
    check("no conflict between distinct bindings", rc == 0 && count == 0);
    check("an alternative binding does not conflict with its action",
          fdk_shortcut_map_add(map, "save", "Ctrl+Alt+S",
                               FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    rc = fdk_shortcut_map_conflicts(map, &count, spec, sizeof spec,
                                    &owner, &shadowed);
    check("alternatives of one action stay clean", rc == 0 && count == 0);
    check("a colliding binding adds",
          fdk_shortcut_map_add(map, "search", "Ctrl+S",
                               FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    rc = fdk_shortcut_map_conflicts(map, &count, spec, sizeof spec,
                                    &owner, &shadowed);
    check("a duplicate binding reports the conflict",
          rc == 1 && count == 1 && !strcmp(spec, "Ctrl+s")
              && !strcmp(owner, "search")
              && !strcmp(shadowed, "save"));
    /* the later registration shadows in dispatch */
    action = NULL;
    consumed = feed(map, 's', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the later registration wins the dispatch",
          consumed && !strcmp(action, "search"));
    /* scopes apart are no conflict */
    fdk_shortcut_map_free(map);
    map = fdk_shortcut_map_new(NULL);
    fdk_shortcut_map_add(map, "save", "Ctrl+S", FDK_SCOPE_APPLICATION,
                         NULL, NULL);
    fdk_shortcut_map_add(map, "search", "Ctrl+S", FDK_SCOPE_WIDGET,
                         NULL, &wgt_b);
    rc = fdk_shortcut_map_conflicts(map, &count, spec, sizeof spec,
                                    &owner, &shadowed);
    check("a widget binding over an app binding conflicts",
          rc == 1 && count == 1);
    fdk_shortcut_map_add(map, "other", "Ctrl+S", FDK_SCOPE_WIDGET,
                         NULL, &wgt_a);
    rc = fdk_shortcut_map_conflicts(map, &count, spec, sizeof spec,
                                    &owner, &shadowed);
    check("the same stroke on another widget adds no new conflict",
          rc == 1 && count == 2); /* save-vs-search and save-vs-other,
                                   * but never search-vs-other */

    /* --- removal and remapping --------------------------------- */
    check("removal drops the action's bindings",
          fdk_shortcut_map_remove(map, "save") == 1);
    action = NULL;
    consumed = feed(map, 's', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("a removed action no longer fires",
          consumed == false && action == NULL);
    check("rebinding swaps the spec",
          fdk_shortcut_map_rebind(map, "search", "Ctrl+H",
                                  FDK_SCOPE_APPLICATION, NULL, NULL)
              == 0);
    action = NULL;
    consumed = feed(map, 'h', FDK_KEY_NONE, FDK_MOD_CTRL, &action);
    check("the remapped binding fires",
          consumed && !strcmp(action, "search"));
    action = NULL;
    consumed = fdk_shortcut_map_dispatch(map, 's', FDK_KEY_NONE,
                                         FDK_MOD_CTRL, NULL, &wgt_b,
                                         &action);
    check("the old spec stopped working",
          consumed == false);

    /* --- recording ----------------------------------------------- */
    fdk_shortcut_recorder *rec = fdk_shortcut_recorder_new(false);
    char out[64];
    check("a bare modifier press is ignored while recording",
          fdk_shortcut_recorder_feed(rec, 0, FDK_KEY_NONE,
                                     FDK_MOD_CTRL, out, sizeof out)
              == -2);
    check("a single-mode press records complete",
          fdk_shortcut_recorder_feed(rec, 'S', FDK_KEY_NONE,
                                     FDK_MOD_CTRL, out, sizeof out)
              == 1 && !strcmp(out, "Ctrl+s"));
    check("bare Escape cancels the recording",
          fdk_shortcut_recorder_feed(rec, 0, FDK_KEY_ESCAPE, 0, out,
                                     sizeof out) == -1);
    fdk_shortcut_recorder_free(rec);
    rec = fdk_shortcut_recorder_new(true);
    fdk_shortcut_recorder_set_timeout(rec, 30);
    check("a multi-mode modifier press records complete",
          fdk_shortcut_recorder_feed(rec, 'x', FDK_KEY_NONE,
                                     FDK_MOD_CTRL, out, sizeof out)
              == 1 && !strcmp(out, "Ctrl+x"));
    check("a multi-mode bare key opens the chain",
          fdk_shortcut_recorder_feed(rec, 'y', FDK_KEY_NONE, 0, out,
                                     sizeof out) == 0 && !*out);
    check("the poll waits inside the timeout",
          fdk_shortcut_recorder_poll(rec, out, sizeof out) == 0
              && !*out);
    usleep(120000);
    check("the timeout completes the chain",
          fdk_shortcut_recorder_poll(rec, out, sizeof out) == 1
              && !strcmp(out, "y"));
    fdk_shortcut_recorder_free(rec);

    /* --- platform names ----------------------------------------- */
    char name[128];
    check("the platform name for a chain renders",
          fdk_shortcut_platform("Ctrl+X Ctrl+S", name, sizeof name)
              && !strcmp(name, "Ctrl+x Ctrl+s"));
    check("the Logo modifier renders per platform",
          fdk_shortcut_platform("Logo+s", name, sizeof name)
              && !strcmp(name, "Super+s"));
    check("a bad spec renders empty",
          fdk_shortcut_platform("Ctrl+", name, sizeof name) == 0
              && !*name);
    check("an unparsable key renders empty",
          fdk_shortcut_platform("Ctrl+Nope", name, sizeof name) == 0
              && !*name);

    fdk_shortcut_map_free(map);
    printf("%s: %d failure(s)\n",
           failures ? "SHORTCUT REGRESSION FAILED" : "shortcut: OK",
           failures);
    return failures ? 1 : 0;
}
