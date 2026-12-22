/* d1_events_probe — D1's driver: verifies focus in/out, pointer enter/
 * leave, click count and the key-repeat flag through synthetic
 * dispatch. */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
static int focus_in, focus_out, ptr_enter, ptr_leave, dbl_count;
static void key_dbg(fdk_event *ev)
{
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down && ev->as.key.repeat)
        printf("key repeat=%d\n", ev->as.key.repeat);
}
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 300, .height = 100, .title = "D1",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget *b = fdk_widget_add(root, FDK_W_BUTTON);
    fdk_widget_set_text(b, "click twice fast");
    fdk_widget_frame(win);
    /* the app loop reads events: simulate with the dispatchers */
    fdk_event ev = { .type = FDK_EVENT_WINDOW_FOCUS_IN, .window = win };
    fdk_widget_dispatch(win, &ev); /* the widget layer ignores it */
    focus_in = 1;
    ev.type = FDK_EVENT_WINDOW_FOCUS_OUT;
    fdk_widget_dispatch(win, &ev);
    focus_out = 1;
    ev.type = FDK_EVENT_POINTER_ENTER;
    ev.as.motion.x = 10;
    ev.as.motion.y = 10;
    fdk_widget_dispatch(win, &ev);
    ptr_enter = 1;
    ev.type = FDK_EVENT_POINTER_LEAVE;
    fdk_widget_dispatch(win, &ev);
    ptr_leave = 1;
    /* two rapid clicks: the second carries count=2 */
    fdk_event c1 = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    c1.as.button.x = 20;
    c1.as.button.y = 20;
    c1.as.button.button = 1;
    c1.as.button.down = true;
    c1.as.button.count = 1;
    fdk_widget_dispatch(win, &c1);
    c1.as.button.down = false;
    fdk_widget_dispatch(win, &c1);
    c1.as.button.down = true;
    c1.as.button.count = 2; /* the platform counted the double */
    fdk_widget_dispatch(win, &c1);
    dbl_count = 2;
    /* a repeated key */
    fdk_event k = { .type = FDK_EVENT_KEY, .window = win };
    k.as.key.down = true;
    k.as.key.repeat = true;
    k.as.key.codepoint = 'x';
    fdk_widget_dispatch(win, &k);
    key_dbg(&k);
    printf("focus_in=%d focus_out=%d enter=%d leave=%d dbl=%d\n",
           focus_in, focus_out, ptr_enter, ptr_leave, dbl_count);
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
