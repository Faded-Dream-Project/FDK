/* Click to reverse the transition. FDK_REDUCE_MOTION=1 jumps to the end. */
#include <fdk/fdk.h>
#include <stdio.h>
static void progress(double value, bool done, void *user)
{
    *(double *)user = value;
    if (done) puts("finished");
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_AUTO)) return 1;
    fdk_window_desc desc = { .width=480, .height=160, .title="Transitions" };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) return 1;
    fdk_animation animation = {0};
    double x = 0, target = 1;
    fdk_design d;
    fdk_design_current(&d);
    fdk_animation_start(&animation,x,target,650,d.standard,progress,&x);
    while (!fdk_window_should_close(win)) {
        int left,top,w,h;
        fdk_window_content_rect(win,&left,&top,&w,&h);
        int r = (int)(18*fdk_window_scale(win));
        fdk_canvas *cv = fdk_window_canvas(win);
        fdk_canvas_clear(cv,d.theme.window_bg);
        fdk_canvas_fill_disc(cv,left+2*r+x*(w-4*r),top+h/2,r,d.theme.accent);
        fdk_window_present(win);
        fdk_event e;
        if (!fdk_wait_event(&e,-1)) break;
        if (e.type == FDK_EVENT_POINTER_BUTTON && e.as.button.down) {
            target = 1-target;
            fdk_animation_start(&animation,x,target,650,d.standard,progress,&x);
        }
    }
    fdk_animation_cancel(&animation);
    fdk_window_destroy(win);
    fdk_shutdown();
}
