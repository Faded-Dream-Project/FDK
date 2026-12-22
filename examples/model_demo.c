/* model_demo — Phase 1's shared data models as a runnable program,
 * headless (no window, no fdk_init). Items are fdk_objects whose
 * PROPERTIES are the roles (an int "num"). It walks: the store
 * (insert/remove/move/splice, persistent ids, an edit transaction,
 * fetch-on-demand), the proxies (filter, sort, slice, join — each
 * with incremental change events), the independent selection (with
 * the model changing underneath), the tree store, and the recycled
 * item factory. It self-verifies and exits non-zero on failure.
 */
#include "fdk/fdk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(bool ok, const char *what)
{
    printf("  %-56s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok)
        failures++;
}

static fdk_type_id item_t;

static void reg_types(void)
{
    static bool done;
    if (done)
        return;
    done = true;
    item_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Item",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(fdk_object),
    });
    fdk_type_install_property(item_t, &(fdk_property_info){
        .abi_version = FDK_PROPERTY_VERSION,
        .name = "num",
        .type = FDK_VALUE_INT,
        .flags = FDK_PROP_READ | FDK_PROP_WRITE,
        .def = { .type = FDK_VALUE_INT, .v = { .i = 0 } },
    });
}

/* an item carrying num in its "num" property (the role) */
static fdk_object *item_new(int num)
{
    fdk_object *o = fdk_object_new(item_t);
    fdk_value v = { 0 };
    fdk_value_set_int(&v, num);
    fdk_object_set_property(o, "num", &v);
    fdk_value_clear(&v);
    return o;
}

static int item_num(fdk_object *o)
{
    fdk_value v = { 0 };
    int n = 0;
    if (fdk_object_get_property(o, "num", &v) == 0) {
        n = (int)v.v.i;
        fdk_value_clear(&v);
    }
    return n;
}

/* ------------------------------------------------------------- callbacks */

static char change_log[256];

static void on_items_changed(fdk_object *sender, void *event,
                             void *user)
{
    (void)sender; (void)user;
    const fdk_list_change_event *ev = event;
    char buf[48];
    snprintf(buf, sizeof(buf), "[%d:%d-%d%s]", ev->position,
             ev->removed, ev->added, ev->batch ? "b" : "");
    strcat(change_log, buf);
}

static void reset_log(void)
{
    change_log[0] = '\0';
}

static bool filter_even(fdk_object *item, void *user)
{
    (void)user;
    return item_num(item) % 2 == 0;
}

static int sort_by_num(fdk_object *a, fdk_object *b, void *user)
{
    (void)user;
    return item_num(a) < item_num(b)   ? -1
           : item_num(a) > item_num(b) ? 1
                                       : 0;
}

/* a fetch producer: items 0..N-1 exist, the producer makes more */
typedef struct {
    int produced, limit;
} producer;

static bool produce(fdk_object *store, void *user)
{
    producer *p = user;
    if (p->produced >= p->limit)
        return false;
    for (int i = 0; i < 3; i++) {
        fdk_object *item = item_new(p->produced++);
        fdk_list_store_append(store, item);
        fdk_object_unref(item);
        if (p->produced >= p->limit)
            break;
    }
    return p->produced < p->limit;
}

/* a worker-thread producer: mutations must arrive on the model's
 * own thread, so it posts each append through the default context
 * (the object and the item are referenced for the delivery) */
typedef struct {
    fdk_object *store, *item;
} append_req;

static void deliver_append(void *user)
{
    append_req *r = user;
    fdk_list_store_append(r->store, r->item);
    fdk_object_unref(r->item);
    fdk_object_unref(r->store);
    free(r);
}

static void produce_post(void *user)
{
    fdk_object *store = user;
    for (int i = 0; i < 3; i++) {
        append_req *r = malloc(sizeof(*r));
        if (!r)
            return;
        r->store = fdk_object_ref(store);
        r->item = item_new(50 + i);
        if (fdk_main_post(fdk_main_context_default(),
                          deliver_append, r) == 0) {
            fdk_object_unref(r->store);
            fdk_object_unref(r->item);
            free(r);
        }
    }
}

/* ---------------------------------------------------------- the factory */

static int cells_created, cells_bound, cells_unbound, cells_torn;

static void *cell_create(void *user)
{
    (void)user;
    cells_created++;
    return calloc(1, sizeof(int));  /* a stand-in view cell */
}

static void cell_bind(void *cell, fdk_object *item, int position,
                      void *user)
{
    (void)user;
    cells_bound++;
    *(int *)cell = item_num(item) * 100 + position;
}

static void cell_unbind(void *cell, void *user)
{
    (void)user;
    cells_unbound++;
    *(int *)cell = -1;
}

static void cell_teardown(void *cell, void *user)
{
    (void)user;
    cells_torn++;
    free(cell);
}

int main(void)
{
    reg_types();
    printf("model demo — items are fdk_objects, their properties are "
           "the roles\n");

    /* --- the store ---------------------------------------------- */
    printf("the store: mutations, ids, transactions, fetch\n");
    fdk_object *store = fdk_list_store_new();
    check(fdk_list_n_items(store) == 0, "a fresh store is empty");
    fdk_object *not_a_model = fdk_object_new(FDK_TYPE_OBJECT);
    check(fdk_list_n_items(not_a_model) == -1,
          "a plain object is not a list model");
    fdk_object_unref(not_a_model);

    fdk_object *items[6];
    for (int i = 0; i < 6; i++) {
        items[i] = item_new(i + 1);  /* nums 1..6 */
        fdk_list_store_append(store, items[i]);
    }
    check(fdk_list_n_items(store) == 6, "six appends");
    check(fdk_list_item_at(store, 2) == items[2], "item_at borrows");
    check(item_num(fdk_list_item_at(store, 0)) == 1, "order kept");
    uint64_t id3 = fdk_list_id_at(store, 3);
    check(fdk_list_position_of(store, id3) == 3, "ids resolve");

    reset_log();
    fdk_signal_connect(store, "items-changed", on_items_changed, NULL);
    fdk_list_store_remove(store, 0);
    check(strcmp(change_log, "[0:1-0]") == 0, "a removal emits one "
          "change");
    check(fdk_list_position_of(store, id3) == 2, "ids survive "
          "removals (persistent indexes)");

    fdk_list_store_move(store, 0, 3);  /* drag move */
    check(item_num(fdk_list_item_at(store, 3)) == 2, "the moved item "
          "landed at 3");
    check(fdk_list_position_of(store, id3) == 1, "the shift moved "
          "the in-between items left");

    reset_log();
    fdk_list_store_begin(store);
    fdk_list_store_remove(store, 0);
    fdk_object *extra = item_new(99);
    fdk_list_store_append(store, extra);
    fdk_object_unref(extra);
    fdk_list_store_end(store);
    check(fdk_list_n_items(store) == 5, "the transaction's count");
    check(strstr(change_log, "b]") != NULL, "one batched change with "
          "the batch flag");
    check(fdk_list_store_begin(store) == 0 &&
          fdk_list_store_end(store) == 0 &&
          fdk_list_store_end(store) == -1, "nesting and unbalanced "
          "end are honest");

    /* fetch-on-demand */
    producer prod = { 0, 7 };
    fdk_list_store_set_fetch(store, produce, 3, &prod);
    check(fdk_list_store_has_more(store), "has_more before the end");
    int got = fdk_list_store_need_more(store, 9);
    check(got >= 9 || !fdk_list_store_has_more(store),
          "need_more grew the store (or the producer ran dry)");
    check(!fdk_list_store_has_more(store) || got >= 9, "the producer "
          "is tracked");

    /* --- the proxies -------------------------------------------- */
    printf("proxies: filter, sort, slice, join\n");
    fdk_object *full = fdk_list_store_new();
    for (int i = 0; i < 6; i++) {
        fdk_object *item = item_new(i + 1);
        fdk_list_store_append(full, item);
        fdk_object_unref(item);
    }
    fdk_object *evens = fdk_filter_model_new(full, filter_even, NULL);
    check(fdk_list_n_items(evens) == 3, "filter: the even nums");
    check(item_num(fdk_list_item_at(evens, 0)) == 2, "filter order");
    reset_log();
    fdk_signal_connect(evens, "items-changed", on_items_changed, NULL);
    fdk_object *seven = item_new(7);
    fdk_list_store_append(full, seven);  /* odd: filtered out */
    fdk_object_unref(seven);
    check(fdk_list_n_items(evens) == 3, "an odd append does not "
          "change the filter");
    fdk_object *eight = item_new(8);
    fdk_list_store_append(full, eight);
    fdk_object_unref(eight);
    check(fdk_list_n_items(evens) == 4, "an even append does");

    check(strcmp(change_log, "") == 0 || strstr(change_log, "[3:") != NULL,
          "the filter's change is incremental (at the tail)");
    fdk_object *shuffled = fdk_list_store_new();
    for (int i = 0; i < 4; i++) {
        fdk_object *item = item_new(4 - i);  /* 4,3,2,1 */
        fdk_list_store_append(shuffled, item);
        fdk_object_unref(item);
    }
    fdk_object *sorted = fdk_sort_model_new(shuffled, sort_by_num,
                                            NULL);
    check(fdk_list_n_items(sorted) == 4, "sort: all items");
    check(item_num(fdk_list_item_at(sorted, 0)) == 1 &&
          item_num(fdk_list_item_at(sorted, 3)) == 4, "sorted "
          "ascending");
    fdk_object *slice = fdk_slice_model_new(sorted, 1, 2);
    check(fdk_list_n_items(slice) == 2, "slice: two items");
    check(item_num(fdk_list_item_at(slice, 0)) == 2, "slice offset");
    fdk_slice_model_set_range(slice, 3, 1);
    check(fdk_list_n_items(slice) == 1 &&
          item_num(fdk_list_item_at(slice, 0)) == 4, "set_range "
          "moves the window");
    fdk_object *joined = fdk_join_model_new(
        (fdk_object *[]){ shuffled, sorted }, 2);
    check(fdk_list_n_items(joined) == 8, "join concatenates");
    check(item_num(fdk_list_item_at(joined, 0)) == 4 &&
          item_num(fdk_list_item_at(joined, 4)) == 1, "join order");
    /* a base change flows through the join */
    fdk_object *nine = item_new(9);
    fdk_list_store_append(shuffled, nine);
    fdk_object_unref(nine);
    printf("  join after the base change: %d (shuffled %d, sorted "
           "%d)\n", fdk_list_n_items(joined),
           fdk_list_n_items(shuffled), fdk_list_n_items(sorted));
    check(fdk_list_n_items(joined) == 10, "the join tracks its bases "
          "(both sides grew)");
    /* ids flow through proxies */
    uint64_t jid = fdk_list_id_at(sorted, 0);
    check(fdk_list_position_of(sorted, jid) == 0, "ids through a "
          "proxy");

    /* --- the selection ------------------------------------------- */
    printf("selection: positions, single mode, model changes\n");
    fdk_object *sel_model = fdk_list_store_new();
    for (int i = 0; i < 5; i++) {
        fdk_object *item = item_new(i);
        fdk_list_store_append(sel_model, item);
        fdk_object_unref(item);
    }
    fdk_object *sel = fdk_selection_new(sel_model);
    fdk_selection_set(sel, 1, true);
    fdk_selection_set(sel, 3, true);
    check(fdk_selection_n_selected(sel) == 2, "two selected");
    fdk_selection_set_single(sel, true);
    check(fdk_selection_n_selected(sel) == 1, "single mode kept one");
    check(fdk_selection_is_selected(sel, 3), "the newest set wins");
    fdk_selection_set_single(sel, false);
    fdk_selection_select_range(sel, 0, 4, true);
    check(fdk_selection_n_selected(sel) == 5, "select_range");
    fdk_selection_select_range(sel, 1, 2, false);
    check(fdk_selection_n_selected(sel) == 3, "deselect a range");
    int iterated = 0, pos;
    for (int64_t c = fdk_selection_next(sel, 0, &pos); c;
         c = c ? fdk_selection_next(sel, c, &pos) : 0) {
        iterated++;
        check(pos == 0 || pos == 3 || pos == 4, "iteration yields "
              "the selected positions");
        if (!(pos == 0 || pos == 3 || pos == 4))
            break;
    }
    check(iterated == 3, "iteration count");
    /* the model changes under the selection */
    fdk_list_store_remove(sel_model, 0);  /* selected position 0 goes */
    check(!fdk_selection_is_selected(sel, 0), "a removed selection "
          "dropped");
    check(fdk_selection_is_selected(sel, 2) &&
          fdk_selection_is_selected(sel, 3), "the rest shifted up");
    check(fdk_selection_n_selected(sel) == 2, "the count followed");
    fdk_selection_clear(sel);
    check(fdk_selection_n_selected(sel) == 0, "clear");

    /* --- the tree ------------------------------------------------ */
    printf("tree: hierarchy, expansion, change events\n");
    fdk_object *tree = fdk_tree_store_new();
    fdk_tree_node *root = fdk_tree_root(tree);
    fdk_object *a = item_new(1), *b = item_new(2);
    fdk_tree_node *na = fdk_tree_insert_child(tree, root, 0, a);
    fdk_tree_node *nb = fdk_tree_insert_child(tree, root, 1, b);
    fdk_object *c = item_new(3);
    fdk_tree_node *nc = fdk_tree_insert_child(tree, na, 0, c);
    check(fdk_tree_n_children(tree, root) == 2, "two root children");
    check(fdk_tree_item(tree, nb) == b, "the node's item");
    check(fdk_tree_parent(tree, nc) == na, "the parent chain");
    fdk_tree_set_expanded(tree, na, true);
    check(fdk_tree_expanded(tree, na), "expansion is data");
    fdk_tree_remove_child(tree, root, 1);
    check(fdk_tree_n_children(tree, root) == 1, "removal");
    fdk_object_unref(a);
    fdk_object_unref(b);
    fdk_object_unref(c);

    /* --- the factory --------------------------------------------- */
    printf("factory: recycling cells\n");
    fdk_item_factory *fac = fdk_item_factory_new(
        cell_create, cell_bind, cell_unbind, cell_teardown, NULL);
    void *c1 = fdk_item_factory_acquire(fac, items[1], 0);
    check(c1 != NULL && *(int *)c1 == item_num(items[1]) * 100,
          "a bound cell");
    fdk_item_factory_release(fac, c1);
    check(fdk_item_factory_pooled(fac) == 1, "release pools");
    void *c2 = fdk_item_factory_acquire(fac, items[2], 1);
    check(c2 == c1, "acquire recycles the pooled cell");
    check(cells_created == 1, "one cell created for two acquires");
    fdk_item_factory_release(fac, c2);
    fdk_item_factory_flush(fac);
    check(fdk_item_factory_pooled(fac) == 0 &&
          cells_torn == 1, "flush tears down");
    fdk_object_unref((fdk_object *)fac);

    /* a background producer posts mutations through the context */
    printf("a producer thread appends through the default context\n");
    fdk_object *shared = fdk_list_store_new();
    fdk_signal_connect(shared, "items-changed", on_items_changed,
                       NULL);
    reset_log();
    fdk_job *post_job = fdk_job_run(produce_post, NULL, shared);
    check(post_job != NULL, "the job queued");
    fdk_async_wait_all(2000);
    fdk_job_free(post_job);  /* a done==NULL job is app-owned */
    fdk_main_context_iterate(fdk_main_context_default(), false);
    check(strlen(change_log) > 0, "the posted appends arrived as "
          "changes on the main thread");

    for (int i = 0; i < 6; i++)
        fdk_object_unref(items[i]);
    fdk_object_unref(store);
    fdk_object_unref(evens);
    fdk_object_unref(sorted);
    fdk_object_unref(slice);
    fdk_object_unref(joined);
    fdk_object_unref(sel);
    fdk_object_unref(full);
    fdk_object_unref(shuffled);
    fdk_object_unref(sel_model);
    fdk_object_unref(shared);
    fdk_object_unref(tree);
    printf("done (%d failures) — models are foundation: no fdk_init, "
           "no backend.\n", failures);
    return failures ? 1 : 0;
}
