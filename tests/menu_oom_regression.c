/*
 * menu_oom_regression — menu-state allocation failures (fanalyzer
 * triage: the state-less MENUBAR child).
 *
 * fdk_widget_menu_add / fdk_menu_create append the widget BEFORE
 * menu_state_new runs; when the state cannot be created (the g_menus
 * registry holds at most 128 live states, or calloc fails) the child
 * must not stay in the bar: menu_of() on it returns NULL and
 * fdk__menubar_any_open / the bar's button dispatch dereference it.
 * The 129th menu is the deterministic trigger (no OOM injection
 * needed); the raw fdk_widget_add(bar, FDK_W_MENUBAR) child is the
 * app-misuse twin the guards must survive.
 */
#include "widget_internal.h"

#include <stdio.h>
#include <string.h>

static int failures;

/* from widget_menu.c (declared there only) */
extern bool fdk__menubar_any_open(fdk_widget *bar);

static void check(const char *what, bool ok)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

int main(void)
{
    /* 1. registry exhaustion: 128 menus live, the 129th fails cleanly */
    fdk_window win;
    memset(&win, 0, sizeof(win));
    fdk_widget *root = fdk_widget_create(&win);
    fdk_widget *bar = fdk_widget_add(root, FDK_W_MENUBAR);
    int added = 0;
    for (int i = 0; i < 129; i++) {
        fdk_widget *m = fdk_widget_menu_add(bar, "M");
        if (m)
            added++;
        else {
            check("menu add fails when the state cannot be created",
                  i == 128);
        }
    }
    check("the 128 menu adds before it all succeeded", added == 128);
    check("the failed add leaves no state-less child in the bar",
          fdk_widget_child_count(bar) == 128);
    /* the state-less child is the pre-fix any_open crash oracle */
    check("any_open over the full bar answers false without crashing",
          !fdk__menubar_any_open(bar));

    /* 2. destroying the bar frees the registry: menus work again */
    fdk_widget_destroy(bar);
    fdk_widget *bar2 = fdk_widget_add(root, FDK_W_MENUBAR);
    check("menus create again after the bar was destroyed",
          fdk_widget_menu_add(bar2, "Again") != NULL);
    check("any_open over the new bar answers false",
          !fdk__menubar_any_open(bar2));

    /* 3. a raw fdk_widget_add MENUBAR child has no state: the
     * iterators must skip it (pre-fix: NULL dereference) */
    fdk_widget *raw = fdk_widget_add(bar2, FDK_W_MENUBAR);
    check("the raw MENUBAR child was added", raw != NULL);
    check("any_open skips the state-less child",
          !fdk__menubar_any_open(bar2));
    /* the attach invariant behind the submenu warnings: a state-less
     * widget is refused as a submenu */
    fdk_widget *m2 = fdk_widget_child_at(bar2, 0);
    check("attaching a state-less submenu is refused",
          fdk_widget_menu_item_submenu(m2, "S", raw) == -1);

    fdk_widget_destroy(root);
    printf("%s: %d failure(s)\n",
           failures ? "MENU OOM REGRESSION FAILED" : "menu_oom: OK",
           failures);
    return failures ? 1 : 0;
}
