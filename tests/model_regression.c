#include "widget_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <threads.h>

static int seen;
static thrd_t main_thread;
static void delivered(void *user)
{
    assert(thrd_equal(thrd_current(),main_thread));
    assert(*(int *)user == seen++);
}
static int producer(void *user)
{
    int *values = user;
    for (int i = 0; i < 1000; i++) {
        values[i] = i;
        assert(fdk_post(delivered,&values[i]));
    }
    return 0;
}

int main(void)
{
    fdk_window win = {0};
    fdk_widget *root = fdk_widget_create(&win);
    fdk_widget *t = fdk_widget_add(root,FDK_W_TREE);
    assert(fdk_widget_tree_row_add(t,-1,"A")==0);
    assert(fdk_widget_tree_row_add(t,-1,"B")==1);
    assert(fdk_widget_tree_row_add(t,0,"A1")==2);
    assert(fdk_widget_tree_row_add(t,1,"B1")==3);
    assert(fdk_widget_tree_row_add(t,2,"A11")==4);
    t->selected = 3;
    assert(fdk_widget_tree_remove(t,0));
    assert(t->selected==1 && t->tree_parent[1]==0 && t->n_items==2);
    assert(fdk_widget_tree_rename(t,1,"B2"));
    assert(!strcmp(fdk_widget_tree_row_text(t,1),"B2"));
    fdk_widget_tree_clear(t);
    assert(fdk_widget_tree_row_add(t,-1,"Z")==0);
    t = fdk_widget_add(root,FDK_W_TABLE);
    fdk_widget_table_add_column(t,"Name");
    fdk_widget_table_add_row(t,"C");
    fdk_widget_table_add_row(t,"A");
    fdk_widget_table_add_row(t,"B");
    t->row_order[0]=1; t->row_order[1]=2; t->row_order[2]=0;
    assert(fdk_widget_table_set_cell(t,1,0,"B2"));
    assert(fdk_widget_table_remove_row(t,0));
    assert(!strcmp(fdk_widget_table_cell(t,0,0),"B2"));
    assert(!strcmp(fdk_widget_table_cell(t,1,0),"C"));
    assert(!fdk_widget_table_set_cell(t,2,0,"invalid"));
    fdk_widget_table_clear(t);
    assert(fdk_widget_table_add_row(t,"D")==0);
    fdk_widget *tabs=fdk_widget_add(root,FDK_W_TABS);
    fdk_widget *first=fdk_widget_add(root,FDK_W_ENTRY);
    fdk_widget *second=fdk_widget_add(root,FDK_W_ENTRY);
    for (int i=0;i<10;i++) assert(fdk_widget_tabs_add(tabs,"Page",i%2)==i);
    fdk_widget_tabs_set_page(tabs,0,first);
    fdk_widget_tabs_set_page(tabs,1,second);
    fdk_widget_focus(first);
    fdk_widget_tabs_select(tabs,1);
    if (!fdk_widget_has_focus(second)) fprintf(stderr,"focus stays on hidden page\n");
    fprintf(stderr,"10 tabs reserved %d page slots\n",tabs->cap_pages);
    assert(tabs->cap_pages<=32 && fdk_widget_has_focus(second));
    for (int i=10;i<80;i++) assert(fdk_widget_tabs_add(tabs,"Page",i%2)==i);
    fdk_widget_tabs_remove(tabs,3);
    assert(tabs->n_pages==79);
    for (int i=0;i<79;i++) assert(tabs->closable[i]==((i+(i>=3))%2));
    fdk_widget_destroy(root);
    thrd_t worker;
    int values[1000];
    main_thread = thrd_current();
    assert(thrd_create(&worker,producer,values)==thrd_success);
    thrd_join(worker,NULL);
    assert(seen==0);
    fdk_async_poll();
    assert(seen==1000);
}
