#include "../../src/fdk_internal.h"
#include <stdio.h>
int main(void)
{
#ifdef FDK_HAVE_XCB
    if (fdk_init(FDK_PLATFORM_X11)) return 1;
    fdk_window_desc desc={.title="XIM bridge",.width=320,.height=140};
    fdk_window *w=fdk_window_create(&desc);
    if (!w) return 1;
    fdk_xim *ic=fdk__xim_open(w,(uint32_t)fdk_window_native_id(w),0,10,20);
    int ok=ic && fdk__xim_active(ic);
    if (ok) {
        fdk__xim_focus(ic,true);
        fdk__xim_set_spot(ic,20,25);
        fdk__xim_focus(ic,false);
        fdk__xim_close(ic);
    }
    printf("XIM context %s\n",ok ? "active" : "failed");
    fdk_window_destroy(w);
    fdk_shutdown();
    return !ok;
#else
    return 77;
#endif
}
