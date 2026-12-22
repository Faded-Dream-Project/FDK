/* Browse folders, open documents and create directories. */
#include <fdk/fdk.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

static fdk_widget *location, *files, *status, *folder, *hidden;
static char *directory;
static fdk_settings *prefs;

static char *join(const char *dir, const char *leaf)
{
    size_t n=strlen(dir);
    char *result=malloc(n+strlen(leaf)+2);
    if (result) sprintf(result,"%s%s%s",dir,n && dir[n-1]=='/' ? "" : "/",leaf);
    return result;
}

static int order(const void *a,const void *b)
{
    const char *x=*(char *const *)a, *y=*(char *const *)b;
    bool dx=x[strlen(x)-1]=='/', dy=y[strlen(y)-1]=='/';
    return dx!=dy ? (dx ? -1 : 1) : strcmp(x,y);
}

static bool browse(const char *path)
{
#ifdef _WIN32
    char *dir=_fullpath(NULL,path,0);
#else
    char *dir=realpath(path,NULL);
#endif
    DIR *stream=dir ? opendir(dir) : NULL;
    if (!stream) {
        fdk_widget_set_text(status,strerror(errno));
        free(dir);
        return false;
    }
    char **names=NULL;
    size_t n=0, cap=0;
    bool ok=true;
    for (;;) {
        errno=0;
        struct dirent *entry=readdir(stream);
        if (!entry) { if (errno) ok=false; break; }
        const char *name=entry->d_name;
        if (!strcmp(name,".") || !strcmp(name,"..") ||
            (*name=='.' && !fdk_widget_checked(hidden))) continue;
        char *full=join(dir,name);
        if (!full) { ok=false; break; }
        struct stat st;
        bool is_dir=!stat(full,&st) && S_ISDIR(st.st_mode);
        free(full);
        if (n==cap) {
            cap=cap ? cap*2 : 32;
            char **tmp=realloc(names,cap*sizeof *names);
            if (!tmp) { ok=false; break; }
            names=tmp;
        }
        names[n]=malloc(strlen(name)+2);
        if (!names[n]) { ok=false; break; }
        sprintf(names[n++],"%s%s",name,is_dir ? "/" : "");
    }
    closedir(stream);
    if (n>1) qsort(names,n,sizeof *names,order);
    free(directory);
    directory=dir;
    fdk_widget_set_text(location,dir);
    fdk_widget_list_clear(files);
    for (size_t i=0;i<n;i++) {
        if (fdk_widget_list_add(files,names[i])<0) ok=false;
        free(names[i]);
    }
    free(names);
    char buf[64];
    snprintf(buf,sizeof buf,"%zu items",n);
    fdk_widget_set_text(status,ok ? buf : "Could not load every item");
    fdk_widget_focus(files);
    return ok;
}

static void navigate(fdk_widget *w,void *user)
{
    (void)user;
    if (w==location) { browse(fdk_widget_text(w)); return; }
    if (!directory) return;
    if (w==hidden) { browse(directory); return; }
    const char *name=w==files ? fdk_widget_list_item(files,fdk_widget_selected(files)) : "..";
    if (!name) return;
    char *full=join(directory,name);
    if (!full) return;
    struct stat st;
    if (!stat(full,&st) && S_ISDIR(st.st_mode)) browse(full);
    else if (fdk_open_uri(full)) fdk_widget_set_text(status,"Could not launch file opener");
    free(full);
}

static void create_folder(fdk_widget *w,void *user)
{
    (void)w; (void)user;
    const char *name=fdk_widget_text(folder);
    if (!directory || !*name || !strcmp(name,".") || !strcmp(name,"..") ||
        strpbrk(name,"/\\")) {
        fdk_widget_set_text(status,"Enter one folder name");
        return;
    }
    char *full=join(directory,name);
    if (!full) return;
#ifdef _WIN32
    int rc=_mkdir(full);
#else
    int rc=mkdir(full,0777);
#endif
    if (rc) fdk_widget_set_text(status,strerror(errno));
    else {
        fdk_widget_set_text(folder,"");
        browse(directory);
    }
    free(full);
}

int main(int argc,char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO)) return 1;
    fdk_window_desc desc={.title="Files",.width=720,.height=480,.resizable=true,.min_width=360,.min_height=300};
    fdk_window *win=fdk_window_create(&desc);
    if (!win) return 1;
    prefs=fdk_settings_open("fdk-files");
    fdk_widget *root=fdk_widget_create(win);
    fdk_widget_set_layout(root,FDK_DIR_V,FDK_ALIGN_FILL,12,8);
    fdk_widget *row=fdk_widget_add(root,FDK_W_CONTAINER);
    fdk_widget_set_layout(row,FDK_DIR_H,FDK_ALIGN_FILL,0,6);
    fdk_widget *up=fdk_widget_add(row,FDK_W_BUTTON);
    fdk_widget_set_text(up,"Up");
    fdk_widget_set_handlers(up,&(fdk_widget_handlers){.on_click=navigate},NULL);
    location=fdk_widget_add(row,FDK_W_ENTRY);
    fdk_widget_set_expand(location,true);
    fdk_widget_set_handlers(location,&(fdk_widget_handlers){.on_activate=navigate},NULL);
    hidden=fdk_widget_add(row,FDK_W_CHECKBOX);
    fdk_widget_set_text(hidden,"Show hidden");
    fdk_widget_set_checked(hidden,fdk_settings_get_bool(prefs,"hidden",false));
    fdk_widget_set_handlers(hidden,&(fdk_widget_handlers){.on_change=navigate},NULL);
    files=fdk_widget_add(root,FDK_W_LIST);
    fdk_widget_set_expand(files,true);
    fdk_widget_set_built_in_scrollbar(files,true);
    fdk_widget_set_handlers(files,&(fdk_widget_handlers){.on_activate=navigate},NULL);
    folder=fdk_widget_add(root,FDK_W_ENTRY);
    fdk_widget_set_placeholder(folder,"New folder name");
    fdk_widget_set_handlers(folder,&(fdk_widget_handlers){.on_activate=create_folder},NULL);
    fdk_widget *create=fdk_widget_add(root,FDK_W_BUTTON);
    fdk_widget_set_text(create,"Create folder");
    fdk_widget_set_handlers(create,&(fdk_widget_handlers){.on_click=create_folder},NULL);
    status=fdk_widget_add(root,FDK_W_LABEL);
    bool ok=browse(argc>1 ? argv[1] : ".");
    fdk_widget_frame(win);
    if (argc>2 && !strcmp(argv[2],"--test")) {
        fdk_widget_set_text(folder,"New folder");
        create_folder(NULL,NULL);
        ok=ok && fdk_widget_list_count(files)==2 &&
            !strcmp(fdk_widget_list_item(files,0),"New folder/");
        fdk_widget_set_selected(files,0);
        navigate(files,NULL);
        ok=ok && fdk_widget_list_count(files)==0;
    } else {
        fdk_event e;
        while (!fdk_window_should_close(win) && fdk_wait_event(&e,-1)) {
            fdk_widget_dispatch(win,&e);
            fdk_widget_frame(win);
        }
    }
    fdk_settings_set_bool(prefs,"hidden",fdk_widget_checked(hidden));
    fdk_settings_close(prefs);
    free(directory);
    fdk_window_destroy(win);
    fdk_shutdown();
    return !ok;
}
