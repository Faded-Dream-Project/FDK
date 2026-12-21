#include <fdk/fdk.h>
#include <stdio.h>
#include <string.h>

static void close_app(fdk_widget *button, void *user)
{
    (void)button;
    fdk_window_set_should_close(user);
}

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO)) {
        fprintf(stderr,"%s\n",fdk_last_error());
        return 1;
    }
    fdk_window_desc desc={.title="My application",.width=480,.height=300,.resizable=true};
    fdk_window *window=fdk_window_create(&desc);
    if (!window) {
        fprintf(stderr,"%s\n",fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_widget *root=fdk_widget_create(window);
    fdk_widget_set_layout(root,FDK_DIR_V,FDK_ALIGN_FILL,24,12);
    fdk_widget *label=fdk_widget_add(root,FDK_W_LABEL);
    fdk_widget_set_text(label,"Hello from FDK");
    fdk_widget *button=fdk_widget_add(root,FDK_W_BUTTON);
    fdk_widget_set_text(button,"Close");
    fdk_widget_set_handlers(button,&(fdk_widget_handlers){.on_click=close_app},window);
    fdk_widget_focus(button);
    fdk_widget_frame(window);
    if (argc==2 && !strcmp(argv[1],"--test")) close_app(button,window);
    fdk_event event;
    while (!fdk_window_should_close(window)) {
        if (fdk_wait_event(&event,-1)) {
            fdk_widget_dispatch(window,&event);
            fdk_widget_frame(window);
        }
    }
    fdk_window_destroy(window);
    fdk_shutdown();
    return 0;
}
