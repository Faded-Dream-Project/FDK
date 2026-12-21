#include "widget_internal.h"
#include <assert.h>
#include <stdio.h>

static void send_key(fdk_window *win, uint32_t letter, fdk_key sym)
{
    fdk_event e={.type=FDK_EVENT_KEY,.window=win};
    e.as.key.down=true;
    e.as.key.mods=letter ? FDK_MOD_ALT : 0;
    e.as.key.codepoint=letter;
    e.as.key.sym=sym;
    fdk_widget_dispatch(win,&e);
}

int main(void)
{
    assert(!fdk_init(FDK_PLATFORM_X11));
    fdk_window_desc desc={.title="Menu contrast",.width=480,.height=260,.csd=FDK_CSD_OFF};
    fdk_window *win=fdk_window_create(&desc);
    assert(win);
    fdk_widget *root=fdk_widget_create(win);
    fdk_widget_set_layout(root,FDK_DIR_V,FDK_ALIGN_FILL,0,0);
    fdk_widget *bar=fdk_widget_add(root,FDK_W_MENUBAR);
    fdk_widget *file=fdk_widget_menu_add(bar,"&File");
    fdk_widget_menu_item(file,"&Save","Ctrl+S");
    fdk_widget *empty=fdk_widget_menu_add(bar,"&Empty");
    fdk_widget_menu_item_separator(empty);
    fdk_widget_menu_item_separator(empty);
    int failures=0;
    for (int i=0;i<3;i++) {
        fdk_design d;
        fdk_design_init(&d,i,i==FDK_STYLE_LIGHT ? 0xffffffff : 0xff000000);
        fdk_widget_set_theme(win,&d.theme);
        fdk_widget_frame(win);
        send_key(win,'f',0);
        send_key(win,0,FDK_KEY_DOWN);
        fdk_widget_frame(win);
        fdk_widget *popup=root->children[root->n_children-1];
        assert(popup->popup && popup->visible);
        int pixels=0;
        fdk_canvas *cv=fdk_window_canvas(win);
        for (int y=popup->y+3;y<popup->y+popup->h-3;y++)
            for (int x=popup->x+5;x<popup->x+popup->w-5;x++)
                if (fdk_canvas_pixels(cv)[y*fdk_canvas_width(cv)+x]==d.accent_fg) pixels++;
        fprintf(stderr,"style %d menu foreground pixels %d\n",i,pixels);
        if (!pixels) failures++;
        send_key(win,0,FDK_KEY_ESCAPE);
    }
    send_key(win,'e',0);
    send_key(win,0,FDK_KEY_DOWN);
    send_key(win,0,FDK_KEY_ESCAPE);
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures!=0;
}
