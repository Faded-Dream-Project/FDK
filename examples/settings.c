/* Preferences shared with the Files and Editor examples. */
#include <fdk/fdk.h>
#include <string.h>

static fdk_settings *editor,*files;
static fdk_widget *wrap,*hidden,*status;

static void save(fdk_widget *w,void *user)
{
    (void)w; (void)user;
    bool ok=!fdk_settings_set_bool(editor,"wrap",fdk_widget_checked(wrap)) &&
            !fdk_settings_set_bool(files,"hidden",fdk_widget_checked(hidden)) &&
            !fdk_settings_save(editor) && !fdk_settings_save(files);
    fdk_widget_set_text(status,ok ? "Saved. Reopen each app to apply." : "Could not save preferences");
}

static void reset(fdk_widget *w,void *user)
{
    (void)w; (void)user;
    fdk_widget_set_checked(wrap,true);
    fdk_widget_set_checked(hidden,false);
    fdk_widget_set_text(status,"Defaults restored. Press Save to keep them.");
}

int main(int argc,char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO)) return 1;
    editor=fdk_settings_open("fdk-editor");
    files=fdk_settings_open("fdk-files");
    fdk_window_desc desc={.title="Application preferences",.width=480,.height=330};
    fdk_window *win=fdk_window_create(&desc);
    if (!win || !editor || !files) return 1;
    fdk_widget *root=fdk_widget_create(win);
    fdk_widget_set_layout(root,FDK_DIR_V,FDK_ALIGN_FILL,20,12);
    wrap=fdk_widget_add(root,FDK_W_CHECKBOX);
    fdk_widget_set_text(wrap,"Editor    Wrap long lines");
    fdk_widget_set_checked(wrap,fdk_settings_get_bool(editor,"wrap",true));
    hidden=fdk_widget_add(root,FDK_W_CHECKBOX);
    fdk_widget_set_text(hidden,"Files      Show hidden files");
    fdk_widget_set_checked(hidden,fdk_settings_get_bool(files,"hidden",false));
    fdk_widget *defaults=fdk_widget_add(root,FDK_W_BUTTON);
    fdk_widget_set_text(defaults,"Restore defaults");
    fdk_widget_set_handlers(defaults,&(fdk_widget_handlers){.on_click=reset},NULL);
    fdk_widget *apply=fdk_widget_add(root,FDK_W_BUTTON);
    fdk_widget_set_text(apply,"Save");
    fdk_widget_set_handlers(apply,&(fdk_widget_handlers){.on_click=save},NULL);
    status=fdk_widget_add(root,FDK_W_LABEL);
    fdk_widget_frame(win);
    if (argc==2 && !strcmp(argv[1],"--test")) {
        reset(NULL,NULL);
        fdk_widget_set_checked(wrap,false);
        fdk_widget_set_checked(hidden,true);
        save(NULL,NULL);
    } else {
        fdk_event e;
        while (!fdk_window_should_close(win) && fdk_wait_event(&e,-1)) {
            fdk_widget_dispatch(win,&e);
            fdk_widget_frame(win);
        }
    }
    fdk_settings_close(editor);
    fdk_settings_close(files);
    fdk_window_destroy(win);
    fdk_shutdown();
}
