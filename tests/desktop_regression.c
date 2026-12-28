/* Exercise the XInput decoder without claiming a physical tablet run. */
#include "../src/platform_xcb.c"
#include <assert.h>
#include <math.h>
#include "../src/kinetic.inc"

int main(void)
{
    native st={.id=42};
    fdk_window w={.backend=&st,.pixel_scale=1},dialog={.modal_parent=&w,.next=&w};
    fdk__window_list=&dialog;
    fdk_event e={.type=FDK_EVENT_KEY,.window=&w};
    fdk__push_event(&e);
    assert(!fdk__events_pending());
    e.window=&dialog;
    fdk__push_event(&e);
    assert(fdk_next_event(&e) && e.window==&dialog);
    dialog.modal_parent=NULL;
    fdk__window_list=&w;

    /* A stale hover cannot arm a neighbour. Implicit X grabs can also
     * send a release above or beyond the right edge of the window. */
    fdk_window bar={.csd=true,.resizable=true,.pixel_scale=1,
                    .canvas={.w=500,.h=300},.deco_hover=FDK__DECO_BTN_CLOSE};
    fdk__deco_action action;
    assert(fdk__deco_pointer(&bar,437,17,true,1,&action));
    assert(bar.deco_pressed_btn==FDK__DECO_BTN_MAX && bar.deco_hover==FDK__DECO_BTN_MAX);
    assert(fdk__deco_pointer(&bar,479,17,false,1,&action));
    assert(!bar.should_close && !bar.deco_pressed_btn && !bar.deco_press);
    for (int i=0;i<2;i++) {
        assert(fdk__deco_pointer(&bar,479,17,true,1,&action));
        assert(fdk__deco_pointer(&bar,i ? 500 : 479,i ? 17 : -1,false,1,&action));
        assert(!bar.should_close && !bar.deco_hover && !bar.deco_press);
    }

    fdk_widget list={.type=FDK_W_LIST,.win=&w,.content_h=800,.h=200};
    e=(fdk_event){.type=FDK_EVENT_SCROLL,.window=&w,.time=300};
    e.as.scroll.source=FDK_SCROLL_FINGER;
    e.as.scroll.dy=-.5;
    assert(scroll_smooth(&list,&e) && list.scroll==5);
    e.time+=10;
    assert(scroll_smooth(&list,&e) && list.scroll==10);
    e.as.scroll.stopped=1;
    assert(scroll_smooth(&list,&e) && list.inertia);
    list.inertia_time-=16;
    scroll_step(&list);
    assert(list.scroll>10 && list.velocity>0 && list.velocity<.5);
    scroll_stop(&list);
    assert(!list.inertia);

#ifdef FDK_HAVE_XI2
    xi.opcode=100;
    xi_touch(&w,XCB_INPUT_TOUCH_BEGIN,10,1,1,1);
    xi_touch(&w,XCB_INPUT_TOUCH_BEGIN,11,2,2,1);
    xi_touch(&w,XCB_INPUT_TOUCH_UPDATE,11,3,3,1);
    assert(fdk_next_event(&e) && e.as.touch.id==10);
    assert(fdk_next_event(&e) && e.as.touch.id==11);
    assert(fdk_next_event(&e) && e.type==FDK_EVENT_GESTURE && e.as.gesture.scale==2);
    assert(fdk_next_event(&e) && e.as.touch.phase==FDK_CONTACT_UPDATE);
    xi_touch(&w,XCB_INPUT_TOUCH_END,11,4,3,1);
    assert(fdk_next_event(&e) && e.as.touch.phase==FDK_CONTACT_END);
    struct {
        xcb_input_motion_event_t ev;
        uint32_t mask;
        xcb_input_fp3232_t values[3];
    } packet={.ev={.event=42,.extension=100,.event_type=XCB_INPUT_MOTION,
        .sourceid=5,.valuators_len=1,.length=(sizeof packet-36)/4},
        .mask=0x1c,.values={{512,0},{-15,0},{20,0}}};
    xi.count=1;
    xi.pens[0]=(pen_source){.id=5,.tool=FDK_TOOL_PEN,.axis={2,3,4},.span={1024,0,0}};
    xi_event(&packet.ev);
    assert(fdk_next_event(&e) && e.type==FDK_EVENT_TABLET);
    assert(e.as.tablet.pressure==.5 && e.as.tablet.tilt_x==-15 && e.as.tablet.tilt_y==20);
    xi_forget(&w);
    assert(!xi.contacts[0].window);
#endif
    fdk__window_list=NULL;
    fdk__async_shutdown();
    return 0;
}
