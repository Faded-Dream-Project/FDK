/* A dedicated GL window. Read back the clear colour before swapping. */
#include <fdk/fdk.h>
#include <string.h>
#include <stdio.h>
typedef void (*clear_color_fn)(float,float,float,float);
typedef void (*clear_fn)(unsigned);
typedef void (*read_fn)(int,int,int,int,unsigned,unsigned,void *);

int main(void)
{
    if (fdk_init(FDK_PLATFORM_AUTO)) return 1;
    fdk_set_gpu(1);
    fdk_window_desc desc = { .width=320, .height=200, .title="GL surface",
                             .csd=FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    int status = 1;
    if (!strcmp(fdk_backend_name(),"wayland")) {
        fdk_event e;
        while (fdk_wait_event(&e,1000) && e.type!=FDK_EVENT_WINDOW_EXPOSE) {}
    }
    if (fdk_window_gl_make_current(win)) {
        clear_color_fn color = (clear_color_fn)fdk_window_gl_proc(win,"glClearColor");
        clear_fn clear = (clear_fn)fdk_window_gl_proc(win,"glClear");
        read_fn read = (read_fn)fdk_window_gl_proc(win,"glReadPixels");
        if (color && clear && read) {
            unsigned char rgb[4] = {0};
            color(0,1,1,1);
            clear(0x4000); /* GL_COLOR_BUFFER_BIT */
            read(0,0,1,1,0x1908,0x1401,rgb); /* GL_RGBA, GL_UNSIGNED_BYTE */
            printf("GL pixel %u %u %u\n",rgb[0],rgb[1],rgb[2]);
            status = rgb[0] || rgb[1]!=255 || rgb[2]!=255 || !fdk_window_gl_swap(win);
        }
    }
    if (win) fdk_window_destroy(win);
    fdk_shutdown();
    return status;
}
