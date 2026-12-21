/* Independent XTEST peer. Send physical keycodes without translating
 * symbolic names or resetting the server's active layout. */
#include <X11/XKBlib.h>
#include <assert.h>

extern int XTestFakeKeyEvent(Display *,unsigned,Bool,unsigned long);

int main(void)
{
    Display *d=XOpenDisplay(NULL);
    assert(d);
    const unsigned keys[]={38,38,24,38};
    for (unsigned group=0;group<4;group++) {
        assert(XkbLockGroup(d,XkbUseCoreKbd,group));
        XkbStateRec state;
        assert(XkbGetState(d,XkbUseCoreKbd,&state)==Success && state.group==group);
        if (group>=2) assert(XTestFakeKeyEvent(d,92,True,0));
        assert(XTestFakeKeyEvent(d,keys[group],True,0));
        assert(XTestFakeKeyEvent(d,keys[group],False,0));
        if (group>=2) assert(XTestFakeKeyEvent(d,92,False,0));
    }
    XSync(d,False);
    XCloseDisplay(d);
    return 0;
}
