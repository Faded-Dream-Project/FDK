/* A second connection reads the actual X11 window. A canvas dump cannot
 * detect a swap that left a strip of the old back buffer on the screen. */
#include <fdk/fdk.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void wait_size(fdk_window *win,int width,int height)
{
    uint64_t end=fdk_time_ms()+2000;
    do {
        fdk_event e;
        if (!fdk_wait_event(&e,20) || e.window!=win) continue;
        int w,h;
        fdk_window_get_size(win,&w,&h);
        if (w==width && h==height && (e.type==FDK_EVENT_WINDOW_RESIZE ||
                                      e.type==FDK_EVENT_WINDOW_EXPOSE)) return;
    } while (fdk_time_ms()<end);
    fprintf(stderr,"resize timed out at %dx%d\n",width,height);
    exit(1);
}

/* Cross the three buttons, reverse direction, then stop completely.
 * No application redraw or extra input may be needed to see the last hover. */
static void hover(Display *peer,Window id,int w,int from,int to)
{
    int step=from<to ? 1 : -1;
    for (int offset=from;;offset+=step) {
        XEvent ev={.xmotion={.type=MotionNotify,.display=peer,.window=id,
                            .x=w-offset,.y=17,.same_screen=True}};
        assert(XSendEvent(peer,id,False,PointerMotionMask,&ev));
        if (offset==to) break;
    }
    XSync(peer,False);
    uint64_t end=fdk_time_ms()+1000;
    do {
        fdk_event e;
        fdk_wait_event(&e,10);
        XImage *image=XGetImage(peer,id,w-126,8,126,1,AllPlanes,ZPixmap);
        assert(image);
        unsigned long bg=XGetPixel(image,0,0);
        bool match=true;
        for (int off=21;off<126;off+=42)
            if ((XGetPixel(image,126-off,0)!=bg)!=(off==to)) match=false;
        XDestroyImage(image);
        if (match) return;
    } while (fdk_time_ms()<end);
    fprintf(stderr,"stale X11 title button at offset %d\n",to);
    exit(1);
}

int main(void)
{
    assert(fdk_init(FDK_PLATFORM_X11)==0);
    fdk_window_desc desc={.title="FDK resize readback",.width=480,.height=300,
                          .resizable=true,.csd=FDK_CSD_ON};
    fdk_window *win=fdk_window_create(&desc);
    assert(win);
    Display *peer=XOpenDisplay(NULL);
    assert(peer);
    Window id=fdk_window_native_id(win);
    int w,h;
    fdk_window_get_size(win,&w,&h);
    wait_size(win,w,h);
    XWindowAttributes attr;
    assert(XGetWindowAttributes(peer,id,&attr));
    assert(attr.bit_gravity==NorthWestGravity);
    const int sizes[][2]={{w,h},{181,97},{513,389},{491,351},{w,h}};
    for (unsigned i=0;i<sizeof sizes/sizeof *sizes;i++) {
        w=sizes[i][0];
        h=sizes[i][1];
        if (i) {
            XResizeWindow(peer,id,w,h);
            XFlush(peer);
            wait_size(win,w,h);
        }
        fdk_canvas *cv=fdk_window_canvas(win);
        fdk_canvas_clear(cv,FDK_RGB(32,33,38));
        fdk_canvas_fill_rect(cv,w-24,h-24,12,12,FDK_RGB(30,170,140));
        fdk_window_present(win);
        /* Exactly one application frame per resize. Wait for the server
         * without drawing a second frame that could hide the failure. */
        uint64_t end=fdk_time_ms()+1000;
        bool ok=false;
        do {
            fdk_event e;
            fdk_wait_event(&e,10);
            XImage *image=XGetImage(peer,id,0,0,w,h,AllPlanes,ZPixmap);
            assert(image);
            ok=(XGetPixel(image,20,45)&0xffffff)==0x202126 &&
               (XGetPixel(image,w-15,h-15)&0xffffff)==0x1eaa8c &&
               (XGetPixel(image,w-25,h-15)&0xffffff)==0x202126;
            XDestroyImage(image);
        } while (!ok && fdk_time_ms()<end);
        if (!ok) {
            fprintf(stderr,"wrong frame after resize to %dx%d\n",w,h);
            return 1;
        }
    }
    hover(peer,id,w,140,21);
    hover(peer,id,w,21,63);
    hover(peer,id,w,63,105);
    hover(peer,id,w,105,140);
    printf("X11 resize readback passed (%s)\n",fdk_gpu_active(win)?"EGL":"CPU");
    XCloseDisplay(peer);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
