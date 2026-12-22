/* A focusable canvas with a live model. Click or press Space to update. */
#include <fdk/fdk.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    fdk_widget *meter, *tree, *table;
    int level;
} model;

static void measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w; (void)user;
    *width = 280;
    *height = 48;
}

static void draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    model *m = user;
    int x,y,width,height;
    fdk_widget_rect(w,&x,&y,&width,&height);
    fdk_canvas_fill_rect(cv,x,y,width,height,FDK_RGB(29,40,52));
    fdk_canvas_fill_rect(cv,x,y,width*m->level/100,height,FDK_RGB(25,175,145));
    if (focused) fdk_canvas_draw_rect(cv,x,y,width,height,FDK_RGB(255,215,95));
}

static void describe(fdk_widget *w, fdk_a11y_node *node, void *user)
{
    (void)w;
    snprintf(node->name,sizeof node->name,"Volume %d%%",((model *)user)->level);
}

static void update(void *user)
{
    model *m = user;
    m->level = (m->level + 10) % 110;
    char value[32];
    snprintf(value,sizeof value,"%d%%",m->level);
    fdk_widget_table_set_cell(m->table,0,1,value);
    fdk_widget_tree_rename(m->tree,1,value);
    fdk_widget_invalidate(m->meter);
}

static bool input(fdk_widget *w, const fdk_event *e, void *user)
{
    (void)w;
    if ((e->type == FDK_EVENT_POINTER_BUTTON && e->as.button.down) ||
        (e->type == FDK_EVENT_KEY && e->as.key.down && e->as.key.codepoint == ' '))
        return fdk_post(update,user);
    return false;
}

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_AUTO)) return 1;
    fdk_window_desc desc = { .width=420, .height=340, .title="Volume" };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) return 1;
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root,FDK_DIR_V,FDK_ALIGN_FILL,12,10);
    model m = { .level=40 };
    m.meter = fdk_widget_add(root,FDK_W_CUSTOM);
    fdk_custom_hooks hooks = { .measure = measure, .draw = draw,
                               .input = input, .describe = describe };
    fdk_widget_set_custom(m.meter,&hooks,&m);
    m.table = fdk_widget_add(root,FDK_W_TABLE);
    fdk_widget_table_add_column(m.table,"Output");
    fdk_widget_table_add_column(m.table,"Level");
    fdk_widget_table_add_row(m.table,"Speakers","40%");
    m.tree = fdk_widget_add(root,FDK_W_TREE);
    fdk_widget_tree_row_add(m.tree,-1,"Speakers");
    fdk_widget_tree_row_add(m.tree,0,"40%");
    fdk_widget_focus(m.meter);
    fdk_widget_frame(win);
    int status = 0;
    if (argc > 1 && !strcmp(argv[1],"--test")) {
        int x,y,w,h;
        fdk_widget_rect(m.meter,&x,&y,&w,&h);
        fdk_event e = { .window=win, .type=FDK_EVENT_POINTER_BUTTON,
                        .as.button={x+2,y+2,1,true,1} };
        fdk_widget_dispatch(win,&e);
        fdk_async_poll();
        fdk_widget_frame(win);
        fdk_a11y_node node;
        status = h!=48 || !fdk_a11y_get(win,1,&node) || !node.focused ||
                 strcmp(node.name,"Volume 50%") ||
                 strcmp(fdk_widget_table_cell(m.table,0,1),"50%") ||
                 strcmp(fdk_widget_tree_row_text(m.tree,1),"50%");
    } else {
        fdk_event e;
        while (!fdk_window_should_close(win) && fdk_wait_event(&e,-1)) {
            fdk_widget_dispatch(win,&e);
            fdk_widget_frame(win);
        }
    }
    fdk_widget_tree_remove(m.tree,1);
    fdk_widget_table_remove_row(m.table,0);
    fdk_widget_table_clear(m.table);
    fdk_widget_tree_clear(m.tree);
    fdk_window_destroy(win);
    fdk_shutdown();
    return status;
}
