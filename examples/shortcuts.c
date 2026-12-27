/* The Phase 2 shortcut engine: chains, scopes, conflicts, remapping,
 * recording and platform names, driven through a scripted session
 * and printed as it happens. */
#include <fdk/fdk.h>
#include <stdio.h>
#include <stdlib.h>

static const char *press(fdk_shortcut_map *map, uint32_t cp,
                         fdk_key sym, unsigned mods)
{
    static char status[256];
    const char *action = NULL;
    if (!fdk_shortcut_map_dispatch(map, cp, sym, mods, NULL, NULL,
                                    &action)) {
        snprintf(status, sizeof status, "  (no binding: falls "
                 "through to the app)");
        return status;
    }
    if (action) {
        snprintf(status, sizeof status, "  -> action \"%s\"", action);
        return status;
    }
    char pending[64];
    fdk_shortcut_map_pending(map, pending, sizeof pending);
    snprintf(status, sizeof status, "  chain open: \"%s\" ...",
             pending);
    return status;
}

int main(void)
{
    fdk_shortcut_map *map = fdk_shortcut_map_new(NULL);
    if (!map)
        return 1;
    fdk_shortcut_map_add(map, "edit.copy-all", "Ctrl+X Ctrl+C",
                         FDK_SCOPE_APPLICATION, NULL, NULL);
    fdk_shortcut_map_add(map, "edit.copy-all", "Ctrl+Y",
                         FDK_SCOPE_APPLICATION, NULL, NULL);
    fdk_shortcut_map_add(map, "edit.save", "Ctrl+S",
                         FDK_SCOPE_APPLICATION, NULL, NULL);

    printf("an alternative binding: edit.copy-all is Ctrl+X Ctrl+C "
           "and Ctrl+Y\n");
    char *specs[4];
    size_t n = fdk_shortcut_map_bindings(map, "edit.copy-all", specs,
                                          4);
    for (size_t i = 0; i < n; i++) {
        printf("  edit.copy-all: %s\n", specs[i]);
        free(specs[i]);
    }

    printf("typing Ctrl+X, then Ctrl+C:\n");
    printf("Ctrl+X%s\n", press(map, 'x', FDK_KEY_NONE, FDK_MOD_CTRL));
    printf("Ctrl+C%s\n", press(map, 'c', FDK_KEY_NONE, FDK_MOD_CTRL));
    printf("typing the alternative directly:\n");
    printf("Ctrl+Y%s\n", press(map, 'y', FDK_KEY_NONE, FDK_MOD_CTRL));
    printf("typing a key the map does not know:\n");
    printf("Ctrl+Q%s\n", press(map, 'q', FDK_KEY_NONE, FDK_MOD_CTRL));

    printf("user remapping edit.save from Ctrl+S to Ctrl+Alt+S\n");
    fdk_shortcut_map_rebind(map, "edit.save", "Ctrl+Alt+S",
                            FDK_SCOPE_APPLICATION, NULL, NULL);
    printf("Ctrl+S%s\n", press(map, 's', FDK_KEY_NONE, FDK_MOD_CTRL));
    printf("Ctrl+Alt+S%s\n", press(map, 's', FDK_KEY_NONE,
                                   FDK_MOD_CTRL | FDK_MOD_ALT));

    printf("a colliding binding reports its conflict:\n");
    fdk_shortcut_map_add(map, "edit.search", "Ctrl+Y",
                         FDK_SCOPE_APPLICATION, NULL, NULL);
    size_t conflicts = 0;
    char spec[64];
    const char *owner = NULL, *shadowed = NULL;
    if (fdk_shortcut_map_conflicts(map, &conflicts, spec, sizeof spec,
                                   &owner, &shadowed) == 1)
        printf("  %s: \"%s\" shadows \"%s\"\n", spec, owner,
               shadowed);

    printf("recording a fresh binding (a modifier press ends it):\n");
    fdk_shortcut_recorder *rec = fdk_shortcut_recorder_new(true);
    char recorded[64];
    if (fdk_shortcut_recorder_feed(rec, 'k', FDK_KEY_NONE,
                                   FDK_MOD_CTRL | FDK_MOD_SHIFT,
                                   recorded, sizeof recorded) == 1)
        printf("  recorded: %s\n", recorded);
    fdk_shortcut_recorder_free(rec);

    char name[128];
    fdk_shortcut_platform("Ctrl+X Ctrl+S", name, sizeof name);
    printf("the chain renders for this platform as \"%s\"\n", name);
    fdk_shortcut_platform("Logo+S", name, sizeof name);
    printf("the Logo modifier renders as \"%s\" here\n", name);

    fdk_shortcut_map_free(map);
    return 0;
}
