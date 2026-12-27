/* Run only on the private Xvfb display prepared by tests/randr.sh. */
#include "fdk/fdk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int changed;
static void wait_scale(fdk_window *w, int scale)
{
    uint64_t deadline=fdk_time_ms()+1500;
    int width=0,height=0;
    do {
        fdk_event e;
        if (fdk_wait_event(&e,20) && e.type==FDK_EVENT_MONITORS_CHANGED) changed++;
        fdk_window_get_size(w,&width,&height);
        if (fdk_window_scale(w)==scale && width==160*scale && height==100*scale)
            return;
    } while (fdk_time_ms()<deadline);
    fprintf(stderr,"expected %dx, got %g at %dx%d (changes %d, outputs %d)\n",
            scale,fdk_window_scale(w),width,height,changed,fdk_window_output_count(w));
    exit(1);
}

int main(void)
{
    if (!getenv("FDK_TEST_PRIVATE_RANDR")) return 77;
    assert(!fdk_init(FDK_PLATFORM_X11));
    if (!fdk_backend_supports(FDK_CAP_PER_MONITOR_SCALE)) {
        fdk_shutdown();
        return 77;
    }
    fdk_window_desc desc={.width=160,.height=100,.csd=FDK_CSD_OFF};
    fdk_window *w=fdk_window_create(&desc);
    assert(w && fdk_window_output_count(w)==2);
    assert(!fdk_window_set_position(w,20,20));
    wait_scale(w,1);
    assert(!fdk_window_set_position(w,540,20));
    wait_scale(w,2);
    assert(!fdk_window_set_position(w,20,20));
    wait_scale(w,1);
    assert(!fdk_window_set_position(w,540,20));
    wait_scale(w,2);
    /* Xvfb does not notify for a logical monitor deletion alone. Change
     * the screen dimensions to trigger an actual RandR screen event. */
    assert(!system("xrandr --delmonitor right && xrandr --fbmm 272x204"));
    wait_scale(w,1);
    for (int i=0;i<50 && !changed;i++) {
        fdk_event e;
        if (fdk_wait_event(&e,20) && e.type==FDK_EVENT_MONITORS_CHANGED) changed++;
    }
    assert(changed);
    fdk_window_destroy(w);
    fdk_shutdown();
    puts("RandR 1x -> 2x -> 1x and live output removal passed");
    return 0;
}
