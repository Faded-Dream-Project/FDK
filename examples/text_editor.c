/*
 * text_editor — the first real FDK application (Phase 7): multi-tab
 * editing on the FDK_W_TEXTEDIT widget, settings persisted through the
 * key-value store (window geometry, wrap preference), files opened and
 * saved through the FDK file dialog, notifications on the session bus
 * (or the FDK toast when no daemon is running).
 *
 * The whole app is FDK: widgets, chrome, dialogs, settings — no second
 * library anywhere.
 */
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#ifndef _WIN32
#include <unistd.h>
#include <sys/stat.h>
#endif
#include <string.h>

#include "fdk/fdk.h"

#define MAX_TABS 8

typedef struct {
    fdk_widget *tabs;
    fdk_widget *edit[MAX_TABS];
    fdk_widget *page[MAX_TABS];
    char path[MAX_TABS][1024];
    bool modified[MAX_TABS];
    int count;
    fdk_settings *cfg;
    bool wrap;
    char last_dir[1024];
} editor;

static editor ed;
static fdk_window *main_win;

static void set_title(void)
{
    fdk_str title;
    fdk_str_init(&title);
    fdk_str_appendf(&title, "FDK Editor");
    for (int i = 0; i < ed.count; i++) {
        if (!ed.modified[i])
            continue;
        fdk_str_clear(&title);
        fdk_str_appendf(&title, "FDK Editor — modified");
        break;
    }
    fdk_window_set_title(main_win, title.data);
    fdk_str_free(&title);
}

static void on_edit(fdk_widget *w, void *user)
{
    (void)w;
    int i = (int)(intptr_t)user;
    if (!ed.modified[i]) {
        ed.modified[i] = true;
        set_title();
    }
}

static int new_tab(const char *path, const char *content)
{
    if (ed.count >= MAX_TABS)
        return -1;
    int i = ed.count++;
    fdk_widget *page = fdk_widget_add(fdk_widget_parent(ed.tabs),
                                      FDK_W_CONTAINER);
    fdk_widget_set_layout(page, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *e = fdk_widget_add(page, FDK_W_TEXTEDIT);
    ed.edit[i] = e;
    ed.page[i] = page;
    fdk_widget_set_expand(page, true);
    fdk_widget_set_expand(e, true);
    fdk_widget_set_built_in_scrollbar(e, true);
    fdk_widget_textedit_set_wrap(e, ed.wrap);
    fdk_widget_set_text(e, content ? content : "");
    fdk_widget_handlers h = { 0 };
    h.on_edit = on_edit;
    fdk_widget_set_handlers(e, &h, (void *)(intptr_t)i);

    fdk_str label;
    fdk_str_init(&label);
    if (path && *path) {
        const char *base = strrchr(path, '/');
        fdk_str_append(&label, base ? base + 1 : path, (size_t)-1);
        snprintf(ed.path[i], sizeof(ed.path[i]), "%s", path);
    } else {
        fdk_str_appendf(&label, "untitled %d", i + 1);
        ed.path[i][0] = '\0';
    }
    int idx = fdk_widget_tabs_add(ed.tabs, label.data, true);
    fdk_str_free(&label);
    fdk_widget_tabs_set_page(ed.tabs, idx, page);
    fdk_widget_tabs_select(ed.tabs, idx);
    fdk_widget_focus(e);
    return i;
}

static int read_tab(const char *path)
{
    if (ed.count == MAX_TABS || strlen(path) >= sizeof ed.path[0]) return -1;
    FILE *f = fopen(path,"rb");
    if (!f) return -1;
    char block[16384];
    fdk_str text;
    fdk_str_init(&text);
    size_t n;
    bool ok = true;
    while ((n=fread(block,1,sizeof block,f))) {
        if (memchr(block,0,n) || text.len > INT_MAX-n ||
            fdk_str_append(&text,block,n)) {
            ok = false;
            break;
        }
    }
    if (ferror(f)) ok = false;
    fclose(f);
    int index = ok ? new_tab(path,text.data) : -1;
    fdk_str_free(&text);
    return index;
}

static bool save_text(const char *path, const char *text)
{
#ifndef _WIN32
    char tmp[1100];
    int n = snprintf(tmp,sizeof tmp,"%s.XXXXXX",path);
    if (n<0 || (size_t)n>=sizeof tmp) return false;
    struct stat st;
    bool exists = !lstat(path,&st);
    if (exists && !S_ISREG(st.st_mode)) return false;
    int fd = mkstemp(tmp);
    if (fd<0) return false;
    FILE *out = fdopen(fd,"wb");
    if (!out) { close(fd); unlink(tmp); return false; }
    bool ok = fputs(text,out)>=0 && !fflush(out) &&
              (!exists || !fchmod(fd,st.st_mode&0777)) && !fsync(fd);
    if (fclose(out)) ok = false;
    if (ok && !rename(tmp,path)) return true;
    unlink(tmp);
    return false;
#else
    FILE *out = fopen(path,"wb");
    if (!out) return false;
    bool ok = fputs(text,out)>=0;
    return fclose(out)==0 && ok;
#endif
}

static fdk_widget *search_bar,*query,*replacement,*search_status;

static void find_next(fdk_widget *button,void *user)
{
    (void)button; (void)user;
    int sel=fdk_widget_tabs_selected(ed.tabs);
    if (sel<0) return;
    fdk_widget *edit=ed.edit[sel];
    const char *text=fdk_widget_textedit_text(edit);
    const char *needle=fdk_widget_text(query);
    if (!needle || !*needle) { fdk_widget_set_text(search_status,"Enter text"); return; }
    int start,end;
    fdk_widget_textedit_selection(edit,&start,&end);
    const char *match=strstr(text+end,needle);
    bool wrapped=!match;
    if (!match) match=strstr(text,needle);
    if (!match) { fdk_widget_set_text(search_status,"No match"); return; }
    int offset=(int)(match-text);
    fdk_widget_textedit_select(edit,offset,offset+(int)strlen(needle));
    fdk_widget_set_text(search_status,wrapped ? "Wrapped" : "");
}

static void replace_match(fdk_widget *button,void *user)
{
    int sel=fdk_widget_tabs_selected(ed.tabs);
    if (sel<0) return;
    fdk_widget *edit=ed.edit[sel];
    const char *needle=fdk_widget_text(query);
    int start,end;
    if (fdk_widget_textedit_selection(edit,&start,&end) &&
        (size_t)(end-start)==strlen(needle) &&
        !memcmp(fdk_widget_textedit_text(edit)+start,needle,end-start) &&
        !fdk_widget_textedit_replace_selection(edit,fdk_widget_text(replacement))) {
        fdk_widget_set_text(search_status,"Replace failed");
        return;
    }
    find_next(button,user);
}

static void hide_search(fdk_widget *button,void *user)
{
    (void)button; (void)user;
    fdk_widget_set_visible(search_bar,false);
    int sel=fdk_widget_tabs_selected(ed.tabs);
    if (sel>=0) fdk_widget_focus(ed.edit[sel]);
}

static void search_menu(fdk_widget *menu,int item,void *user)
{
    (void)menu; (void)user;
    fdk_widget_set_visible(search_bar,true);
    if (item==0) {
        fdk_widget_focus(query);
        fdk_widget_entry_select(query,0,-1);
    } else find_next(NULL,NULL);
}

static void add_search(fdk_widget *root)
{
    search_bar=fdk_widget_add(root,FDK_W_CONTAINER);
    fdk_widget_set_layout(search_bar,FDK_DIR_H,FDK_ALIGN_FILL,6,6);
    query=fdk_widget_add(search_bar,FDK_W_ENTRY);
    fdk_widget_set_expand(query,true);
    fdk_widget_set_placeholder(query,"Find");
    fdk_widget_set_handlers(query,&(fdk_widget_handlers){.on_activate=find_next},NULL);
    replacement=fdk_widget_add(search_bar,FDK_W_ENTRY);
    fdk_widget_set_expand(replacement,true);
    fdk_widget_set_placeholder(replacement,"Replace with");
    fdk_widget_set_handlers(replacement,&(fdk_widget_handlers){.on_activate=replace_match},NULL);
    const char *labels[]={"Next","Replace","Done"};
    void (*callbacks[])(fdk_widget *,void *)={find_next,replace_match,hide_search};
    for (int i=0;i<3;i++) {
        fdk_widget *button=fdk_widget_add(search_bar,FDK_W_BUTTON);
        fdk_widget_set_text(button,labels[i]);
        fdk_widget_set_handlers(button,&(fdk_widget_handlers){.on_click=callbacks[i]},NULL);
    }
    search_status=fdk_widget_add(search_bar,FDK_W_LABEL);
    fdk_widget_set_visible(search_bar,false);
}

static void do_open(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    fdk_dialog_desc desc = {
        .title = "Open file",
        .start_dir = ed.last_dir[0] ? ed.last_dir : NULL,
    };
    char path[1024];
    if (!fdk_dialog_open_file(NULL, &desc, path, sizeof(path)))
        return;
    int i = read_tab(path);
    if (i<0) fdk_notify(NULL,"FDK Editor","Cannot open text file or tab limit reached",4000);
    if (i >= 0) {
        snprintf(ed.last_dir, sizeof(ed.last_dir), "%s", path);
        char *slash = strrchr(ed.last_dir, '/');
        if (slash)
            *slash = '\0';
        set_title();
    }
}

static void do_save_as(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    int sel = fdk_widget_tabs_selected(ed.tabs);
    if (sel < 0)
        return;
    fdk_dialog_desc desc = {
        .title = "Save as",
        .start_dir = ed.last_dir[0] ? ed.last_dir : NULL,
        .suggested = "untitled.txt",
        .filters = "Text\t*.txt;*.md;*.c;*.h\0All files\t*\0\0",
    };
    char path[1024];
    if (!fdk_dialog_save_file(NULL, &desc, path, sizeof(path)))
        return;
    if (!save_text(path,fdk_widget_text(ed.edit[sel]))) {
        fdk_notify(NULL,"FDK Editor","Save failed",4000);
        return;
    }
    snprintf(ed.path[sel], sizeof(ed.path[sel]), "%s", path);
    const char *base=strrchr(path,'/');
    fdk_widget_tabs_rename(ed.tabs,sel,base ? base+1 : path);
    ed.modified[sel] = false;
    fdk_widget_textedit_set_modified(ed.edit[sel], false);
    set_title();
    fdk_notify(NULL, "FDK Editor", path, 4000);
}

static void toggle_wrap(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    ed.wrap = !ed.wrap;
    for (int i = 0; i < ed.count; i++)
        fdk_widget_textedit_set_wrap(ed.edit[i], ed.wrap);
    if (ed.cfg) {
        fdk_settings_set_bool(ed.cfg, "wrap", ed.wrap);
        fdk_settings_save(ed.cfg);
    }
}

static void save_current(void)
{
    int i=fdk_widget_tabs_selected(ed.tabs);
    if (i<0) return;
    if (!ed.path[i][0]) { do_save_as(NULL,NULL); return; }
    if (!save_text(ed.path[i],fdk_widget_textedit_text(ed.edit[i]))) {
        fdk_notify(main_win,"Editor","Could not save this file",4000);
        return;
    }
    ed.modified[i]=false;
    fdk_widget_textedit_set_modified(ed.edit[i],false);
    set_title();
}

static fdk_widget *ctx_menu;
static int menu_fired_count;

/* the File menu: 0 new, 1 open, 2 save, 3 save as, 5 quit */
static void on_file_menu(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    menu_fired_count++;
    switch (item) {
    case 0: new_tab(NULL, ""); set_title(); break;
    case 1: do_open(NULL, NULL); break;
    case 2: save_current(); break;
    case 3: do_save_as(NULL, NULL); break;
    case 5: fdk_window_set_should_close(main_win); break;
    default: break;
    }
}

/* the View menu: 1 toggles wrap (a check item) */
static void on_view_menu(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    menu_fired_count++;
    if (item == 1)
        toggle_wrap(NULL, NULL);
}

/* the context menu over the editor: 0 cut? plain demo — copy/paste info */
static void on_ctx_menu(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    menu_fired_count++;
    /* The separator occupies item 2. */
    if (item == 0) {
        int sel = fdk_widget_tabs_selected(ed.tabs);
        if (sel >= 0)
            fdk_widget_textedit_select(ed.edit[sel], 0, -1);
    } else if (item == 1) {
        toggle_wrap(NULL, NULL);
    } else if (item == 3) {
        fdk_notify(NULL, "FDK Editor",
                   "A plain text editor built with FDK", 4000);
    }
}

static void open_path(const char *path)
{
    if (read_tab(path)>=0) set_title();
    else fprintf(stderr,"Cannot open %s as text or tab limit reached\n",path);
}

static void close_tab(fdk_widget *tabs, int index, void *user)
{
    (void)user;
    if (index<0 || index>=ed.count) return;
    if (ed.modified[index] && !fdk_dialog_confirm(main_win,"Close tab","Discard unsaved changes?"))
        return;
    fdk_widget_tabs_remove(tabs,index);
    fdk_widget_destroy(ed.page[index]);
    ed.count--;
    for (int i=index;i<ed.count;i++) {
        ed.page[i]=ed.page[i+1];
        ed.edit[i]=ed.edit[i+1];
        ed.modified[i]=ed.modified[i+1];
        memcpy(ed.path[i],ed.path[i+1],sizeof ed.path[i]);
        fdk_widget_handlers h={.on_edit=on_edit};
        fdk_widget_set_handlers(ed.edit[i],&h,(void *)(intptr_t)i);
    }
    ed.modified[ed.count]=false;
    if (!ed.count) new_tab(NULL,"");
    fdk_widget_focus(ed.edit[fdk_widget_tabs_selected(tabs)]);
    set_title();
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (fdk_init(FDK_PLATFORM_AUTO) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    ed.wrap = true;
    ed.cfg = fdk_settings_open("fdk-editor");

    fdk_window_desc desc = {
        .width = fdk_settings_get_int(ed.cfg, "width", 720),
        .height = fdk_settings_get_int(ed.cfg, "height", 520),
        .min_width = 480, .min_height = 260,
        .title = "FDK Editor",
        .app_id = "org.fadeddream.fdk.editor",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    main_win = win;
    ed.wrap = fdk_settings_get_bool(ed.cfg, "wrap", true);

    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    /* the menu bar (fdk_widget_menu_add / fdk_widget_menu_item):
     * File and View, with mnemonics ('&' marks the letter), a
     * separator, a check item, a submenu and shortcut hints */
    fdk_widget *bar = fdk_widget_add(root, FDK_W_MENUBAR);

    fdk_widget *file_menu = fdk_widget_menu_add(bar, "&File");
    fdk_widget_handlers mh = { 0 };
    mh.on_menu = on_file_menu;
    fdk_widget_set_handlers(file_menu, &mh, NULL);
    fdk_widget_menu_item(file_menu, "&New", "Ctrl+N");
    fdk_widget_menu_item(file_menu, "&Open...", "Ctrl+O");
    fdk_widget_menu_item(file_menu, "&Save", "Ctrl+S");
    fdk_widget_menu_item(file_menu, "Save &as...", "Ctrl+Shift+S");
    fdk_widget_menu_item_separator(file_menu);
    fdk_widget_menu_item(file_menu, "&Quit", "Ctrl+Q");

    fdk_widget *view_menu = fdk_widget_menu_add(bar, "&View");
    fdk_widget_handlers vh = { 0 };
    vh.on_menu = on_view_menu;
    fdk_widget_set_handlers(view_menu, &vh, NULL);
    fdk_widget_menu_item_separator(view_menu); /* under the title */
    fdk_widget_menu_item_check(view_menu, "&Wrap", NULL, ed.wrap);

    fdk_widget *search=fdk_widget_menu_add(bar,"&Search");
    fdk_widget_menu_item(search,"&Find and replace","Ctrl+F");
    fdk_widget_menu_item(search,"Find &next","F3");
    fdk_widget_set_handlers(search,&(fdk_widget_handlers){.on_menu=search_menu},NULL);
    add_search(root);

    /* the context menu over the editor (right-click) */
    ctx_menu = fdk_menu_create(win);
    if (ctx_menu) {
        fdk_widget_handlers ch = { 0 };
        ch.on_menu = on_ctx_menu;
        fdk_widget_set_handlers(ctx_menu, &ch, NULL);
        fdk_widget_menu_item(ctx_menu, "Select &all", NULL);
        fdk_widget_menu_item_check(ctx_menu, "&Wrap", NULL, ed.wrap);
        fdk_widget_menu_item_separator(ctx_menu);
        fdk_widget_menu_item(ctx_menu, "&About", NULL);
    }

    /* the tab strip: its pages are siblings under the root, shown and
     * hidden by tabs_apply as the selection changes */
    ed.tabs = fdk_widget_add(root, FDK_W_TABS);

    fdk_widget_handlers th = { .on_close=close_tab };
    fdk_widget_set_handlers(ed.tabs,&th,NULL);
    for (int a = 1; a < argc; a++)
        open_path(argv[a]);
    if (!ed.count) new_tab(NULL,"");

    printf("editor: %d tab(s), wrap=%d, settings=%s, menus=file+view+search+context\n",
           ed.count,
           ed.wrap ? 1 : 0,
           fdk_settings_get(ed.cfg, "wrap", NULL) ? "loaded" : "fresh");
    fflush(stdout);

    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_widget_frame(win);
        /* the waited event is part of the loop: fdk_wait_event pops it
         * from the queue, so it must be dispatched here too (throwing it
         * away makes every click and keystroke that arrives while the
         * queue is empty disappear) */
        if (!fdk_wait_event(&ev, 16))
            continue;
        do {
            if (!fdk_widget_dispatch(win,&ev) && ctx_menu &&
                ev.type==FDK_EVENT_POINTER_BUTTON && ev.as.button.down &&
                ev.as.button.button==FDK_BUTTON_RIGHT)
                fdk_menu_context(win,ev.as.button.x,ev.as.button.y,ctx_menu);
        } while (fdk_next_event(&ev));
        if (fdk_window_should_close(win)) {
            bool dirty=false;
            for (int i=0;i<ed.count;i++) dirty |= ed.modified[i];
            if (dirty) {
                fdk_window_cancel_close(win);
                if (fdk_dialog_confirm(win,"Quit Editor","Discard all unsaved changes?"))
                    fdk_window_set_should_close(win);
            }
        }
    }

    fdk_window_set_should_close(win);
    /* store the content size, not the canvas: the canvas also holds the
     * CSD title bar, and re-creating a window from it would add that
     * chrome again on every launch (the window grew each run) */
    int cx, cy, cw, ch;
    fdk_window_content_rect(win, &cx, &cy, &cw, &ch);
    fdk_settings_set_int(ed.cfg, "width", (int)(cw/fdk_window_scale(win)+.5));
    fdk_settings_set_int(ed.cfg, "height", (int)(ch/fdk_window_scale(win)+.5));
    fdk_settings_save(ed.cfg);
    fdk_settings_close(ed.cfg);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
