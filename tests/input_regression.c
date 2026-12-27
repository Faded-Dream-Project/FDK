#include "fdk_internal.h"
#include <assert.h>
#define FDK_TEST_DARWIN
#define fdk__darwin_backend test_darwin_backend
#include "../src/platform_darwin.c"
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    const fdk_backend *mac = fdk__darwin_backend();
    assert(mac->init() == -1 && !mac->window_create);
    for (int cap=0;cap<FDK_CAP_COUNT_;cap++) assert(!mac->supports(cap));
    fdk_window win = {0};
    fdk__window_list = &win;
    fdk_widget *root = fdk_widget_create(&win);
    fdk_widget *bar = fdk_widget_add(root, FDK_W_MENUBAR);
    fdk_widget *menu = fdk_widget_menu_add(bar, "View");
    int i = fdk_widget_menu_item_check(menu,"Wrap","Ctrl+W",false);
    fdk_event e = { .type = FDK_EVENT_KEY, .window = &win };
    e.as.key.down = true;
    e.as.key.mods = FDK_MOD_CTRL;
    e.as.key.codepoint = 23; /* X11 Ctrl+W */
    fdk_widget_dispatch(&win,&e);
    bool fired = fdk_widget_menu_item_checked(menu,i);
    if (!fired) fprintf(stderr,"FAIL Ctrl+W\n");
    e.as.key.repeat = true;
    fdk_widget_dispatch(&win,&e);
    assert(fdk_widget_menu_item_checked(menu,i) == fired);
    /* More chunks than the old fixed ring could hold. */
    e=(fdk_event){.type=FDK_EVENT_IME,.window=&win};
    e.as.ime.kind=FDK_IME_COMMIT;
    for (int j=0;j<800;j++) {
        snprintf(e.as.ime.utf8,sizeof e.as.ime.utf8,"%d",j);
        fdk__push_event(&e);
    }
    for (int j=0;j<800;j++) {
        assert(fdk_next_event(&e));
        assert(e.type==FDK_EVENT_IME && atoi(e.as.ime.utf8)==j);
    }
    fdk__events_forget(NULL);
    fdk_widget_destroy(root);
    return !fired;
}
