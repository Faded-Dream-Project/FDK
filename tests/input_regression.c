#ifdef FDK_HAVE_XCB
#define fdk__x11_backend fdk__test_xlib_backend
#define fdk__x11_xid fdk__test_xlib_xid
#endif
/* Replace only the XIM lookup to force overflow and long commits. */
#define Xutf8LookupString test_lookup
#include "../src/platform_x11.c"
#include <assert.h>

static const char commit[] = "一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十";
int test_lookup(XIC ic, XKeyPressedEvent *key, char *out, int cap,
                KeySym *sym, Status *status)
{
    (void)ic; (void)key; (void)sym;
    int len = strlen(commit);
    *status = cap < len ? XBufferOverflow : XLookupChars;
    if (cap >= len) memcpy(out, commit, len);
    return len;
}

int main(void)
{
    x11_window backend = { .xid = 7, .ic = (XIC)&backend };
    fdk_window win = { .backend = &backend };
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
    XEvent xe = { .xkey = { .type = KeyPress, .window = 7 } };
    handle_event(&xe);
    size_t off = 0;
    while (fdk_next_event(&e)) {
        if (e.type != FDK_EVENT_IME || e.as.ime.kind != FDK_IME_COMMIT) continue;
        size_t len = strlen(e.as.ime.utf8);
        assert(len % 3 == 0 && !strncmp(commit+off,e.as.ime.utf8,len));
        off += len;
    }
    if (off != strlen(commit)) fprintf(stderr,"FAIL XIM commit %zu bytes\n",off);
    XIMText part = { .length = 3, .string.multi_byte = "aéb" };
    XIMPreeditDrawCallbackStruct edit = { .text = &part };
    setlocale(LC_CTYPE,"C.UTF-8");
    xim_draw(NULL,(XPointer)&win,(XPointer)&edit);
    assert(fdk_next_event(&e) && !strcmp(e.as.ime.utf8,"aéb"));
    edit.chg_first = 1; edit.chg_length = 1; edit.text = NULL;
    xim_draw(NULL,(XPointer)&win,(XPointer)&edit);
    assert(fdk_next_event(&e) && !strcmp(e.as.ime.utf8,"ab"));
    xim_done(NULL,(XPointer)&win,NULL);
    assert(fdk_next_event(&e) && !e.as.ime.utf8[0]);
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
    return !fired || off != strlen(commit);
}
