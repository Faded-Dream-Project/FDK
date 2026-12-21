#define main editor_main
#include "../examples/text_editor.c"
#undef main
#include <stdlib.h>
#include "../src/fdk_internal.h"
#include <unistd.h>
#include <assert.h>

static int changes;
static void changed(fdk_widget *w,void *user)
{
    (void)w;
    (void)user;
    changes++;
}

int main(void)
{
    char path[]="/tmp/fdk-editor-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0);
    FILE *f=fdopen(fd,"wb");
    assert(f);
    for (int i=0;i<40000;i++) fputs("0123456789\n",f);
    assert(!fclose(f));
    assert(!fdk_init(FDK_PLATFORM_X11));
    fdk_window_desc desc={.title="Editor test",.width=480,.height=300};
    main_win=fdk_window_create(&desc);
    assert(main_win);
    fdk_widget *root=fdk_widget_create(main_win);
    ed.tabs=fdk_widget_add(root,FDK_W_TABS);
    open_path(path);
    size_t n=ed.count ? strlen(fdk_widget_text(ed.edit[0])) : 0;
    assert(save_text(path,fdk_widget_text(ed.edit[0])));
    struct stat st;
    assert(!stat(path,&st) && st.st_size==(off_t)n);
    add_search(root);
    fdk_widget_set_text(query,"1234");
    fdk_widget_set_text(replacement,"four");
    find_next(NULL,NULL);
    int a,b;
    assert(fdk_widget_textedit_selection(ed.edit[0],&a,&b) && a==1 && b==5);
    replace_match(NULL,NULL);
    assert(!strncmp(fdk_widget_text(ed.edit[0]),"0four5",6) && ed.modified[0]);
    save_current();
    assert(!ed.modified[0]);
    f=fopen(path,"rb");
    char sample[7]={0};
    assert(f && fread(sample,1,6,f)==6 && !strcmp(sample,"0four5"));
    fclose(f);
    assert(fdk_widget_tabs_rename(ed.tabs,0,"Renamed"));
    assert(!fdk_widget_tabs_rename(ed.tabs,1,"Invalid"));
    unlink(path);
    fdk_window_set_should_close(main_win);
    fdk_window_cancel_close(main_win);
    assert(!fdk_window_should_close(main_win));
    printf("opened %zu of 440000 bytes\n",n);
    fdk_widget *entry=fdk_widget_add(root,FDK_W_ENTRY);
    fdk_widget *edit=fdk_widget_add(root,FDK_W_TEXTEDIT);
    fdk_widget_set_password_mode(entry,true);
    fdk_widget_set_text(entry,"private");
    int failures=0;
    for (int i=0;i<fdk_a11y_count(main_win);i++) {
        fdk_a11y_node node;
        assert(fdk_a11y_get(main_win,i,&node));
        if (!strcmp(node.name,"private")) { puts("password disclosed"); failures++; }
    }
    fdk_widget_set_text(entry,"");
    fdk_widget_set_password_mode(entry,false);
    fdk_event key={.window=main_win,.type=FDK_EVENT_KEY};
    key.as.key.down=true;
    key.as.key.mods=FDK_MOD_CTRL;
    key.as.key.codepoint='v';
    assert(!fdk_clipboard_set_text("abc"));
    fdk_widget_focus(entry);
    fdk_widget_dispatch(main_win,&key);
    if (strcmp(fdk_widget_text(entry),"abc")) { puts("entry paste failed"); failures++; }
    char payload[300001];
    memset(payload,'z',sizeof payload-1);
    payload[sizeof payload-1]=0;
    assert(!fdk_clipboard_set_text(payload));
    fdk_widget_focus(edit);
    fdk_widget_dispatch(main_win,&key);
    if (strcmp(fdk_widget_text(edit),payload)) { printf("pasted %zu bytes\n",strlen(fdk_widget_text(edit))); failures++; }
    fdk_widget_set_text(entry,payload);
    fdk_widget_entry_select(entry,0,-1);
    const char *selected=fdk_widget_entry_selected_text(entry);
    if (!selected || strcmp(selected,payload)) { puts("entry selection truncated"); failures++; }
    fdk_widget_focus(entry);
    key.as.key.codepoint='x';
    fdk_widget_dispatch(main_win,&key);
    char *cut=fdk_clipboard_read_text(1000);
    if (!cut || strcmp(cut,payload) || *fdk_widget_text(entry)) {
        puts("entry cut lost data");
        failures++;
    }
    free(cut);
    fdk_widget_set_text(entry,"");
    fdk_widget_set_max_length(entry,2);
    fdk_event limited={.window=main_win,.type=FDK_EVENT_IME,
                       .as.ime={.kind=FDK_IME_COMMIT,.utf8="Aé"}};
    fdk_widget_dispatch(main_win,&limited);
    if (strcmp(fdk_widget_text(entry),"A")) { puts("entry limit split UTF-8"); failures++; }
    fdk_widget_set_max_length(entry,0);
    fdk_widget_set_text(entry,"é");
    fdk_widget_entry_select(entry,0,1);
    if (fdk_widget_entry_selected_text(entry)) { puts("entry split UTF-8"); failures++; }
    fdk_widget_focus(edit);
    fdk_widget_set_text(edit,"AéZ");
    fdk_widget_textedit_select(edit,0,-1);
    int caret=0;
    fdk_widget_textedit_caret(edit,&caret,NULL,NULL);
    if (caret!=4) { printf("select-all caret %d\n",caret); failures++; }
    fdk_widget_textedit_select(edit,1,2);
    fdk_widget_textedit_caret(edit,&caret,NULL,NULL);
    if (caret==2) { puts("selection split UTF-8"); failures++; }
    fdk_widget_textedit_select(edit,1,3);
    fdk_widget_set_handlers(edit,&(fdk_widget_handlers){.on_edit=changed},NULL);
    fdk_event ime={.window=main_win,.type=FDK_EVENT_IME,
                   .as.ime={.kind=FDK_IME_COMMIT,.utf8="中"}};
    fdk_widget_dispatch(main_win,&ime);
    if (strcmp(fdk_widget_text(edit),"A中Z") || changes!=1) {
        printf("IME produced %s with %d callbacks\n",fdk_widget_text(edit),changes);
        failures++;
    }
    fdk_widget_set_text(edit,"reset");
    fdk_widget *first=NULL,*last=NULL;
    for (int i=0;i<300;i++) {
        last=fdk_widget_add(root,FDK_W_BUTTON);
        if (!i) first=last;
    }
    key.as.key.mods=FDK_MOD_SHIFT;
    key.as.key.sym=FDK_KEY_TAB;
    key.as.key.codepoint=0;
    fdk_widget_focus(first);
    fdk_widget_dispatch(main_win,&key);
    if (!fdk_widget_has_focus(edit)) { puts("reverse tab failed"); failures++; }
    key.as.key.mods=0;
    fdk_widget_focus(last);
    fdk_widget_dispatch(main_win,&key);
    if (fdk_widget_has_focus(last)) { puts("focus stuck"); failures++; }
    key.as.key.mods=FDK_MOD_SHIFT;
    fdk_widget_dispatch(main_win,&key);
    if (!fdk_widget_has_focus(last)) { puts("last widget unreachable"); failures++; }
    fdk_window *temp=fdk_window_create(&desc);
    assert(temp);
    fdk__push_event(&(fdk_event){.window=temp,.type=FDK_EVENT_WINDOW_EXPOSE});
    fdk_window_destroy(temp);
    while (fdk_next_event(&key)) assert(key.window!=temp);
    fdk_window_destroy(main_win);
    fdk_shutdown();
    return failures || n!=440000;
}
