/* model.c — Phase 1's shared data models: the list-model interface
 * (an object-system interface, so stores and proxies compose), the
 * concrete store (batched mutations, persistent ids, edit
 * transactions, fetch-on-demand), the filter/sort/slice/join
 * proxies (prefix/suffix sequence diffs for incremental change
 * reporting), the independent selection, the tree store, and the
 * recycled item factory. Foundation: no fdk_init, no backend.
 *
 * Thread model: mutations are main-thread. A background producer
 * posts them through a main context — the model only requires that
 * its mutations arrive on one thread.
 */

#include <stdlib.h>
#include <string.h>

#include "fdk_internal.h"
#include "object_internal.h"

/* ------------------------------------------------------- the interface */

static void store_finalize(fdk_object *obj, void *class);

/* the resolved vtable, checked for the version */
static fdk_list_model_iface *list_iface(fdk_object *model)
{
    if (!model)
        return NULL;
    fdk_list_model_iface *vt =
        fdk_object_interface(model, fdk_list_model_type());
    if (!vt || vt->abi_version != FDK_LIST_MODEL_VERSION) {
        fdk__set_error("fdk_list: %s does not implement the "
                       "list-model interface",
                       fdk_type_name(fdk_object_type(model)));
        return NULL;
    }
    return vt;
}

int fdk_list_n_items(fdk_object *model)
{
    fdk_list_model_iface *vt = list_iface(model);
    return vt ? vt->n_items(model) : -1;
}

fdk_object *fdk_list_item_at(fdk_object *model, int position)
{
    fdk_list_model_iface *vt = list_iface(model);
    if (!vt)
        return NULL;
    if (position < 0 || position >= vt->n_items(model)) {
        fdk__set_error("fdk_list_item_at: position %d out of range",
                       position);
        return NULL;
    }
    return vt->item_at(model, position);
}

uint64_t fdk_list_id_at(fdk_object *model, int position)
{
    fdk_list_model_iface *vt = list_iface(model);
    if (!vt)
        return 0;
    if (position < 0 || position >= vt->n_items(model)) {
        fdk__set_error("fdk_list_id_at: position %d out of range",
                       position);
        return 0;
    }
    return vt->id_at(model, position);
}

int fdk_list_position_of(fdk_object *model, uint64_t item_id)
{
    fdk_list_model_iface *vt = list_iface(model);
    return vt ? vt->position_of(model, item_id) : -1;
}

static void emit_change(fdk_object *obj, int position, int removed,
                        int added, bool batch)
{
    fdk_list_change_event ev = { .position = position,
                                 .removed = removed,
                                 .added = added,
                                 .batch = batch };
    fdk_signal_emit(obj, "items-changed", &ev);
}

/* prefix/suffix sequence diff: one hunk that a view can rebind to
 * become correct. Minimal for single-point changes (appends,
 * removals, splices); degrades to one covering range for
 * interleaved ones — never wrong. */
static void emit_sequence_diff(fdk_object *self, fdk_object **old,
                               int n_old, fdk_object **new,
                               int n_new)
{
    int p = 0;
    while (p < n_old && p < n_new && old[p] == new[p])
        p++;
    int s = 0;
    while (s < n_old - p && s < n_new - p &&
           old[n_old - 1 - s] == new[n_new - 1 - s])
        s++;
    int removed = n_old - p - s;
    int added = n_new - p - s;
    if (removed || added)
        emit_change(self, p, removed, added, false);
}

/* ------------------------------------------------------------- the store */

typedef struct {
    fdk_object object;
    fdk_object **items;   /* strong references */
    uint64_t *ids;        /* parallel: the stable stamps */
    int n, cap;
    uint64_t next_id;     /* 1.., never reused */
    int batch_depth;
    int batch_pos, batch_removed, batch_added;
    bool batch_dirty;
    fdk_list_fetch_fn fetch;
    void *fetch_user;
    int fetch_batch;
    bool has_more;
} list_store;

static int store_n_items(fdk_object *self)
{
    return ((list_store *)self)->n;
}

static fdk_object *store_item_at(fdk_object *self, int position)
{
    list_store *st = (list_store *)self;
    return position >= 0 && position < st->n ? st->items[position]
                                             : NULL;
}

static uint64_t store_id_at(fdk_object *self, int position)
{
    list_store *st = (list_store *)self;
    return position >= 0 && position < st->n ? st->ids[position] : 0;
}

static int store_position_of(fdk_object *self, uint64_t id)
{
    list_store *st = (list_store *)self;
    for (int i = 0; i < st->n; i++)
        if (st->ids[i] == id)
            return i;
    return -1;
}

static void store_iface_init(fdk_type_id iface, void *vtable,
                             void *user)
{
    (void)iface; (void)user;
    fdk_list_model_iface *vt = vtable;
    vt->abi_version = FDK_LIST_MODEL_VERSION;
    vt->n_items = store_n_items;
    vt->item_at = store_item_at;
    vt->id_at = store_id_at;
    vt->position_of = store_position_of;
}

static void store_finalize(fdk_object *obj, void *class)
{
    (void)class;
    list_store *st = (list_store *)obj;
    for (int i = 0; i < st->n; i++)
        fdk_object_unref(st->items[i]);
    free(st->items);
    free(st->ids);
}

/* the interface id must exist before the implementors register
 * (the registry resolves parents/interfaces first), so one lazy
 * gate registers the pair in order. The implements array is static
 * storage: the registry keeps the pointer. */
static fdk_type_id iface_id = FDK_TYPE_INVALID;
static fdk_type_id store_id = FDK_TYPE_INVALID;
static fdk_type_id implements_store[1];

static void ensure_list_types(void)
{
    if (store_id != FDK_TYPE_INVALID)
        return;
    iface_id = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "fdk_list_model",
        .parent = FDK_TYPE_INVALID,  /* an interface */
        .class_size = sizeof(fdk_list_model_iface),
    });
    if (iface_id == FDK_TYPE_INVALID)
        return;
    implements_store[0] = iface_id;
    store_id = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "fdk_list_store",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(list_store),
        .finalize = store_finalize,
        .implements = implements_store,
        .n_implements = 1,
        .interface_init = store_iface_init,
    });
}

FDK_API fdk_type_id fdk_list_model_type(void)
{
    ensure_list_types();
    return iface_id;
}


/* the mutation core: fold or emit, then the splice itself */
static int store_splice(list_store *st, int position, int n_removed,
                        fdk_object **added, int n_added)
{
    if (position < 0 || position > st->n || n_removed < 0 ||
        position + n_removed > st->n || n_added < 0 ||
        (n_added > 0 && !added)) {
        fdk__set_error("fdk_list_store_splice: bad argument");
        return -1;
    }
    for (int i = 0; i < n_added; i++)
        if (!added[i]) {
            fdk__set_error("fdk_list_store_splice: item %d is NULL",
                           i);
            return -1;
        }
    int n_new = st->n - n_removed + n_added;
    if (n_new > st->cap) {
        int cap = st->cap ? st->cap * 2 : 16;
        if (cap < n_new)
            cap = n_new;
        fdk_object **items = realloc(st->items,
                                     sizeof(*items) * (size_t)cap);
        if (!items) {
            fdk__set_error("fdk_list_store_splice: out of memory");
            return -1;
        }
        st->items = items;  /* larger than cap until ids grows too;
                            * only [0, n) is ever read */
        uint64_t *ids =
            realloc(st->ids, sizeof(*ids) * (size_t)cap);
        if (!ids) {
            fdk__set_error("fdk_list_store_splice: out of memory");
            return -1;
        }
        st->ids = ids;
        st->cap = cap;
    }
    /* release the removed, make room, take the added */
    for (int i = 0; i < n_removed; i++)
        fdk_object_unref(st->items[position + i]);
    memmove(st->items + position + n_added,
            st->items + position + n_removed,
            sizeof(*st->items) *
                (size_t)(st->n - position - n_removed));
    memmove(st->ids + position + n_added,
            st->ids + position + n_removed,
            sizeof(*st->ids) *
                (size_t)(st->n - position - n_removed));
    for (int i = 0; i < n_added; i++) {
        st->items[position + i] = fdk_object_ref(added[i]);
        st->ids[position + i] = st->next_id++;
    }
    st->n = n_new;

    if (st->batch_depth > 0) {
        if (!st->batch_dirty) {
            st->batch_pos = position;
            st->batch_dirty = true;
        } else if (position < st->batch_pos)
            st->batch_pos = position;
        st->batch_removed += n_removed;
        st->batch_added += n_added;
    } else {
        emit_change(&st->object, position, n_removed, n_added,
                    false);
    }
    return 0;
}

int fdk_list_store_insert(fdk_object *store, int position,
                          fdk_object *item)
{
    if (!store || !item) {
        fdk__set_error("fdk_list_store_insert: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    if (position < 0 || position > st->n) {
        fdk__set_error("fdk_list_store_insert: position %d out of "
                       "range", position);
        return -1;
    }
    return store_splice(st, position, 0, &item, 1);
}

int fdk_list_store_append(fdk_object *store, fdk_object *item)
{
    if (!store || !item) {
        fdk__set_error("fdk_list_store_append: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    return store_splice(st, st->n, 0, &item, 1);
}

int fdk_list_store_remove(fdk_object *store, int position)
{
    if (!store) {
        fdk__set_error("fdk_list_store_remove: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    if (position < 0 || position >= st->n) {
        fdk__set_error("fdk_list_store_remove: position %d out of "
                       "range", position);
        return -1;
    }
    return store_splice(st, position, 1, NULL, 0);
}

int fdk_list_store_move(fdk_object *store, int from, int to)
{
    if (!store) {
        fdk__set_error("fdk_list_store_move: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    if (from < 0 || from >= st->n || to < 0 || to >= st->n) {
        fdk__set_error("fdk_list_store_move: position out of range");
        return -1;
    }
    if (from == to)
        return 0;
    /* rotate the affected range; the id travels with the item */
    fdk_object *item = st->items[from];
    uint64_t id = st->ids[from];
    if (from < to) {
        memmove(st->items + from, st->items + from + 1,
                sizeof(*st->items) * (size_t)(to - from));
        memmove(st->ids + from, st->ids + from + 1,
                sizeof(*st->ids) * (size_t)(to - from));
    } else {
        memmove(st->items + to + 1, st->items + to,
                sizeof(*st->items) * (size_t)(from - to));
        memmove(st->ids + to + 1, st->ids + to,
                sizeof(*st->ids) * (size_t)(from - to));
    }
    st->items[to] = item;
    st->ids[to] = id;
    int lo = from < to ? from : to;
    int hi = from < to ? to : from;
    if (st->batch_depth > 0) {
        if (!st->batch_dirty) {
            st->batch_pos = lo;
            st->batch_dirty = true;
        } else if (lo < st->batch_pos)
            st->batch_pos = lo;
        st->batch_removed += hi - lo + 1;
        st->batch_added += hi - lo + 1;
    } else {
        emit_change(&st->object, lo, hi - lo + 1, hi - lo + 1,
                    false);
    }
    return 0;
}

int fdk_list_store_splice(fdk_object *store, int position,
                          int n_removed, fdk_object **added,
                          int n_added)
{
    if (!store) {
        fdk__set_error("fdk_list_store_splice: bad argument");
        return -1;
    }
    return store_splice((list_store *)store, position, n_removed,
                        added, n_added);
}

int fdk_list_store_begin(fdk_object *store)
{
    if (!store) {
        fdk__set_error("fdk_list_store_begin: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    if (st->batch_depth == 0) {
        st->batch_pos = 0;
        st->batch_removed = 0;
        st->batch_added = 0;
        st->batch_dirty = false;
    }
    st->batch_depth++;
    return 0;
}

int fdk_list_store_end(fdk_object *store)
{
    if (!store) {
        fdk__set_error("fdk_list_store_end: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    if (st->batch_depth == 0) {
        fdk__set_error("fdk_list_store_end: no transaction open");
        return -1;
    }
    st->batch_depth--;
    if (st->batch_depth == 0 && st->batch_dirty) {
        emit_change(&st->object, st->batch_pos, st->batch_removed,
                    st->batch_added, true);
        st->batch_dirty = false;
    }
    return 0;
}

int fdk_list_store_set_fetch(fdk_object *store, fdk_list_fetch_fn fetch,
                             int batch, void *user)
{
    if (!store) {
        fdk__set_error("fdk_list_store_set_fetch: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    st->fetch = fetch;
    st->fetch_user = user;
    st->fetch_batch = batch;
    st->has_more = fetch != NULL;
    return 0;
}

int fdk_list_store_need_more(fdk_object *store, int min_items)
{
    if (!store) {
        fdk__set_error("fdk_list_store_need_more: bad argument");
        return -1;
    }
    list_store *st = (list_store *)store;
    while (st->n < min_items && st->has_more && st->fetch) {
        int before = st->n;
        if (!st->fetch(store, st->fetch_user)) {
            st->has_more = false;
            break;
        }
        if (st->n == before) {
            /* no progress: refuse to spin forever */
            st->has_more = false;
        }
    }
    return st->n;
}

bool fdk_list_store_has_more(fdk_object *store)
{
    return store ? ((list_store *)store)->has_more : false;
}

fdk_object *fdk_list_store_new(void)
{
    ensure_list_types();
    return store_id == FDK_TYPE_INVALID
               ? NULL
               : fdk_object_new(store_id);
}

/* ------------------------------------------------------------- the proxies */

/* The proxies share one shape: a strong base reference, a cached
 * VISIBLE sequence (borrowed item pointers — never dereferenced
 * after the base dropped them, only compared), the map from a
 * visible position to the base position, and a rebuild that
 * pointer-diffs the old sequence against the new one and emits the
 * single hunk. */
typedef struct {
    fdk_object object;
    fdk_object *base;        /* strong; NULL entries in joins */
    fdk_object **visible;    /* borrowed item pointers */
    int *map;                /* visible -> base position */
    int n_visible, cap;
    uint64_t conn;
    /* kind-specific state */
    int kind;                /* 0 filter, 1 sort, 2 slice */
    fdk_list_filter_fn filter_fn;
    fdk_list_compare_fn cmp;
    void *user;
    int offset, span;        /* the slice window */
} proxy_model;

enum { PROXY_FILTER = 0, PROXY_SORT = 1, PROXY_SLICE = 2 };

static void proxy_rebuild(proxy_model *p);
static int proxy_n_items(fdk_object *self);
static fdk_object *proxy_item_at(fdk_object *self, int position);
static uint64_t proxy_id_at(fdk_object *self, int position);
static int proxy_position_of(fdk_object *self, uint64_t item_id);
static void proxy_finalize(fdk_object *obj, void *class);

static fdk_type_id proxy_type_id = FDK_TYPE_INVALID;
static fdk_type_id implements_proxy[1];

static void proxy_iface_init(fdk_type_id iface, void *vtable,
                             void *user)
{
    (void)iface; (void)user;
    fdk_list_model_iface *vt = vtable;
    vt->abi_version = FDK_LIST_MODEL_VERSION;
    vt->n_items = proxy_n_items;
    vt->item_at = proxy_item_at;
    vt->id_at = proxy_id_at;
    vt->position_of = proxy_position_of;
}

static void proxy_finalize(fdk_object *obj, void *class)
{
    (void)class;
    proxy_model *p = (proxy_model *)obj;
    if (p->base) {
        /* disconnect BEFORE the unref: the base's next emission
         * must not reach a half-dead proxy */
        fdk_signal_disconnect(p->base, p->conn);
        fdk_object_unref(p->base);
    }
    free(p->visible);
    free(p->map);
}

static int proxy_n_items(fdk_object *self)
{
    return ((proxy_model *)self)->n_visible;
}

static fdk_object *proxy_item_at(fdk_object *self, int position)
{
    proxy_model *p = (proxy_model *)self;
    return position >= 0 && position < p->n_visible
               ? p->visible[position]
               : NULL;
}

static uint64_t proxy_id_at(fdk_object *self, int position)
{
    proxy_model *p = (proxy_model *)self;
    if (!p->base || position < 0 || position >= p->n_visible)
        return 0;
    return fdk_list_id_at(p->base, p->map[position]);
}

static int proxy_position_of(fdk_object *self, uint64_t item_id)
{
    proxy_model *p = (proxy_model *)self;
    if (!p->base)
        return -1;
    int base_pos = fdk_list_position_of(p->base, item_id);
    if (base_pos < 0)
        return -1;
    for (int i = 0; i < p->n_visible; i++)
        if (p->map[i] == base_pos)
            return i;
    return -1;
}

static fdk_type_id proxy_type(void)
{
    if (proxy_type_id == FDK_TYPE_INVALID) {
        ensure_list_types();
        if (iface_id == FDK_TYPE_INVALID)
            return FDK_TYPE_INVALID;
        implements_proxy[0] = iface_id;
        proxy_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_list_proxy",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(proxy_model),
            .finalize = proxy_finalize,
            .implements = implements_proxy,
            .n_implements = 1,
            .interface_init = proxy_iface_init,
        });
    }
    return proxy_type_id;
}

/* grow the buffers for n entries; false on OOM (state untouched) */
static bool proxy_reserve(proxy_model *p, int n)
{
    if (n <= p->cap)
        return true;
    int cap = p->cap ? p->cap * 2 : 16;
    if (cap < n)
        cap = n;
    fdk_object **visible =
        realloc(p->visible, sizeof(*visible) * (size_t)cap);
    if (!visible)
        return false;
    p->visible = visible;
    int *map = realloc(p->map, sizeof(*map) * (size_t)cap);
    if (!map)
        return false;
    p->map = map;
    p->cap = cap;
    return true;
}

/* append one (item, base position) pair to the NEW sequence being
 * built in (tmp arrays); returns false on OOM */
typedef struct {
    fdk_object **items;
    int *map;
    int n, cap;
} seq_builder;

static bool seq_push(seq_builder *b, fdk_object *item, int base_pos)
{
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 16;
        fdk_object **items =
            realloc(b->items, sizeof(*items) * (size_t)cap);
        if (!items)
            return false;
        b->items = items;
        int *map = realloc(b->map, sizeof(*map) * (size_t)cap);
        if (!map)
            return false;
        b->map = map;
        b->cap = cap;
    }
    b->items[b->n] = item;
    b->map[b->n] = base_pos;
    b->n++;
    return true;
}

/* recompute the sequence, swap it in, emit the diff */
static void proxy_rebuild(proxy_model *p)
{
    seq_builder b = { 0 };
    int n_base = p->base ? fdk_list_n_items(p->base) : 0;
    if (n_base < 0)
        n_base = 0;
    bool ok = true;
    if (p->kind == PROXY_FILTER && p->filter_fn) {
        for (int i = 0; ok && i < n_base; i++) {
            fdk_object *item = fdk_list_item_at(p->base, i);
            if (item && p->filter_fn(item, p->user))
                ok = seq_push(&b, item, i);
        }
    } else if (p->kind == PROXY_SORT && p->cmp) {
        /* a stable insertion sort over the base order */
        for (int i = 0; ok && i < n_base; i++) {
            fdk_object *item = fdk_list_item_at(p->base, i);
            if (!item)
                continue;
            int at = b.n;
            while (at > 0 &&
                   p->cmp(b.items[at - 1], item, p->user) > 0)
                at--;
            /* one more slot (grows when needed), then open the
             * hole at `at`: shift the tail [at, b.n-1) right onto
             * the pushed slot, and place */
            if (!seq_push(&b, NULL, 0)) {
                ok = false;
                break;
            }
            if (b.n - 1 > at) {
                memmove(b.items + at + 1, b.items + at,
                        sizeof(*b.items) *
                            (size_t)(b.n - 1 - at));
                memmove(b.map + at + 1, b.map + at,
                        sizeof(*b.map) * (size_t)(b.n - 1 - at));
            }
            b.items[at] = item;
            b.map[at] = i;
        }
    } else {  /* slice, or a detached filter/sort: pass-through */
        int from = p->kind == PROXY_SLICE ? p->offset : 0;
        int to = p->kind == PROXY_SLICE
                     ? (p->span < 0
                            ? n_base
                            : (from + p->span < n_base
                                   ? from + p->span
                                   : n_base))
                     : n_base;
        if (from < 0)
            from = 0;
        for (int i = from; ok && i < to; i++)
            ok = seq_push(&b, fdk_list_item_at(p->base, i), i);
    }
    if (!ok) {
        free(b.items);
        free(b.map);
        fdk__set_error("fdk_list_proxy: out of memory");
        return;
    }
    /* diff the old visible against the new, then swap */
    emit_sequence_diff(&p->object, p->visible, p->n_visible, b.items,
                       b.n);
    if (proxy_reserve(p, b.n > 0 ? b.n : 1)) {
        memcpy(p->visible, b.items,
               sizeof(*b.items) * (size_t)b.n);
        memcpy(p->map, b.map, sizeof(*b.map) * (size_t)b.n);
        p->n_visible = b.n;
    }
    free(b.items);
    free(b.map);
}

/* the base changed: re-derive (the connection survives because the
 * proxy holds the base alive) */
static void on_base_changed(fdk_object *sender, void *event,
                            void *user)
{
    (void)sender; (void)event;
    proxy_rebuild((proxy_model *)user);
}

/* the shared constructor: kind + fn/cmp/window set by the callers */
static fdk_object *proxy_new(fdk_object *base, int kind,
                             fdk_list_filter_fn filter_fn,
                             fdk_list_compare_fn cmp, void *user,
                             int offset, int span)
{
    if (!base || fdk_list_n_items(base) < 0) {
        fdk__set_error("fdk proxy: the base is not a list model");
        return NULL;
    }
    if (proxy_type() == FDK_TYPE_INVALID)
        return NULL;
    proxy_model *p = (proxy_model *)fdk_object_new(proxy_type());
    if (!p)
        return NULL;
    p->base = fdk_object_ref(base);
    p->kind = kind;
    p->filter_fn = filter_fn;
    p->cmp = cmp;
    p->user = user;
    p->offset = offset;
    p->span = span;
    p->conn = fdk_signal_connect(base, "items-changed",
                                 on_base_changed, p);
    if (!p->conn) {
        fdk_object_unref(&p->object);
        return NULL;
    }
    proxy_rebuild(p);
    return &p->object;
}

fdk_object *fdk_filter_model_new(fdk_object *base,
                                 fdk_list_filter_fn fn, void *user)
{
    return proxy_new(base, PROXY_FILTER, fn, NULL, user, 0, -1);
}

fdk_object *fdk_sort_model_new(fdk_object *base,
                               fdk_list_compare_fn cmp, void *user)
{
    return proxy_new(base, PROXY_SORT, NULL, cmp, user, 0, -1);
}

fdk_object *fdk_slice_model_new(fdk_object *base, int offset, int n)
{
    return proxy_new(base, PROXY_SLICE, NULL, NULL, NULL, offset, n);
}

int fdk_slice_model_set_range(fdk_object *slice, int offset, int n)
{
    if (!slice) {
        fdk__set_error("fdk_slice_model_set_range: bad argument");
        return -1;
    }
    proxy_model *p = (proxy_model *)slice;
    p->offset = offset;
    p->span = n;
    proxy_rebuild(p);
    return 0;
}

/* ---------------------------------------------------------- the join model */

/* the concatenation of n base models. One struct per visible entry
 * maps back to (base, position). Any base change re-derives. */
typedef struct {
    int base, pos;
} join_entry;

typedef struct {
    fdk_object object;
    fdk_object **bases;      /* strong references */
    int n_bases;
    uint64_t *conns;
    fdk_object **visible;    /* borrowed */
    join_entry *map;
    int n_visible, cap;
} join_model;

static fdk_type_id join_type_id = FDK_TYPE_INVALID;
static fdk_type_id implements_join[1];

static void join_finalize(fdk_object *obj, void *class)
{
    (void)class;
    join_model *j = (join_model *)obj;
    for (int i = 0; i < j->n_bases; i++) {
        fdk_signal_disconnect(j->bases[i], j->conns[i]);
        fdk_object_unref(j->bases[i]);
    }
    free(j->bases);
    free(j->conns);
    free(j->visible);
    free(j->map);
}

static int join_n_items(fdk_object *self)
{
    return ((join_model *)self)->n_visible;
}

static fdk_object *join_item_at(fdk_object *self, int position)
{
    join_model *j = (join_model *)self;
    if (position < 0 || position >= j->n_visible)
        return NULL;
    join_entry e = j->map[position];
    return fdk_list_item_at(j->bases[e.base], e.pos);
}

static uint64_t join_id_at(fdk_object *self, int position)
{
    join_model *j = (join_model *)self;
    if (position < 0 || position >= j->n_visible)
        return 0;
    join_entry e = j->map[position];
    return fdk_list_id_at(j->bases[e.base], e.pos);
}

static int join_position_of(fdk_object *self, uint64_t item_id)
{
    join_model *j = (join_model *)self;
    for (int i = 0; i < j->n_visible; i++) {
        join_entry e = j->map[i];
        if (fdk_list_position_of(j->bases[e.base], item_id) == e.pos)
            return i;
    }
    return -1;
}

static void join_iface_init(fdk_type_id iface, void *vtable,
                            void *user)
{
    (void)iface; (void)user;
    fdk_list_model_iface *vt = vtable;
    vt->abi_version = FDK_LIST_MODEL_VERSION;
    vt->n_items = join_n_items;
    vt->item_at = join_item_at;
    vt->id_at = join_id_at;
    vt->position_of = join_position_of;
}

static void join_rebuild(join_model *j)
{
    fdk_object **visible = NULL;
    join_entry *map = NULL;
    int n = 0, cap = 0;
    bool ok = true;
    for (int b = 0; ok && b < j->n_bases; b++) {
        int nb = fdk_list_n_items(j->bases[b]);
        if (nb < 0)
            nb = 0;
        for (int i = 0; ok && i < nb; i++) {
            if (n == cap) {
                int grown_cap = cap ? cap * 2 : 16;
                fdk_object **vi =
                    realloc(visible, sizeof(*vi) *
                                         (size_t)grown_cap);
                if (!vi) {
                    ok = false;
                    break;
                }
                visible = vi;
                join_entry *mi = realloc(
                    map, sizeof(*mi) * (size_t)grown_cap);
                if (!mi) {
                    ok = false;
                    break;
                }
                map = mi;
                cap = grown_cap;
            }
            visible[n] = fdk_list_item_at(j->bases[b], i);
            if (!visible[n])
                continue;  /* a hole: skip it */
            map[n].base = b;
            map[n].pos = i;
            n++;
        }
    }
    if (!ok) {
        free(visible);
        free(map);
        fdk__set_error("fdk_join_model: out of memory");
        return;
    }
    emit_sequence_diff(&j->object, j->visible, j->n_visible, visible,
                       n);
    if (n > j->cap) {
        free(j->visible);
        free(j->map);
        j->visible = visible;
        j->map = map;
        j->cap = cap;
    } else {
        if (n > 0) { /* visible/map can be NULL for an empty join */
            memcpy(j->visible, visible, sizeof(*visible) * (size_t)n);
            memcpy(j->map, map, sizeof(*map) * (size_t)n);
        }
        free(visible);
        free(map);
    }
    j->n_visible = n;
}

static void on_join_base_changed(fdk_object *sender, void *event,
                                 void *user)
{
    (void)sender; (void)event;
    join_rebuild((join_model *)user);
}

fdk_object *fdk_join_model_new(fdk_object **bases, int n_bases)
{
    if (!bases && n_bases > 0) {
        fdk__set_error("fdk_join_model_new: bad argument");
        return NULL;
    }
    ensure_list_types();
    if (iface_id == FDK_TYPE_INVALID)
        return NULL;
    if (join_type_id == FDK_TYPE_INVALID) {
        implements_join[0] = iface_id;
        join_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_join_model",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(join_model),
            .finalize = join_finalize,
            .implements = implements_join,
            .n_implements = 1,
            .interface_init = join_iface_init,
        });
    }
    if (join_type_id == FDK_TYPE_INVALID)
        return NULL;
    join_model *j = (join_model *)fdk_object_new(join_type_id);
    if (!j)
        return NULL;
    j->bases = calloc(n_bases > 0 ? (size_t)n_bases : 1,
                      sizeof(*j->bases));
    j->conns = calloc(n_bases > 0 ? (size_t)n_bases : 1,
                      sizeof(*j->conns));
    if (!j->bases || !j->conns) {
        free(j->bases);
        free(j->conns);
        fdk__set_error("fdk_join_model_new: out of memory");
        fdk_object_unref(&j->object);
        return NULL;
    }
    for (int i = 0; i < n_bases; i++) {
        if (!bases[i])
            continue;  /* skipped, documented */
        if (fdk_list_n_items(bases[i]) < 0) {
            fdk__set_error("fdk_join_model_new: base %d is not a "
                           "list model", i);
            fdk_object_unref(&j->object);
            return NULL;
        }
        j->bases[j->n_bases] = fdk_object_ref(bases[i]);
        j->conns[j->n_bases] = fdk_signal_connect(
            bases[i], "items-changed", on_join_base_changed, j);
        if (!j->conns[j->n_bases]) {
            fdk_object_unref(&j->object);
            return NULL;
        }
        j->n_bases++;
    }
    join_rebuild(j);
    return &j->object;
}

/* --------------------------------------------------------------- selection */

typedef struct {
    fdk_object object;
    fdk_object *model;       /* strong */
    uint64_t conn;
    int *sel;                /* sorted selected positions */
    int n_sel, cap_sel;
    bool single;
} selection;

static fdk_type_id selection_type_id = FDK_TYPE_INVALID;

static void selection_finalize(fdk_object *obj, void *class)
{
    (void)class;
    selection *s = (selection *)obj;
    if (s->model) {
        fdk_signal_disconnect(s->model, s->conn);
        fdk_object_unref(s->model);
    }
    free(s->sel);
}

static void emit_selection(fdk_object *obj, int position, int count,
                           bool all)
{
    fdk_selection_event ev = { .position = position,
                               .count = count, .all = all };
    fdk_signal_emit(obj, "selection-changed", &ev);
}

/* keep the sorted array of positions valid; assumes pos is not
 * already present */
static bool sel_insert(selection *s, int pos)
{
    if (s->n_sel == s->cap_sel) {
        int cap = s->cap_sel ? s->cap_sel * 2 : 8;
        int *grown = realloc(s->sel, sizeof(*grown) * (size_t)cap);
        if (!grown)
            return false;
        s->sel = grown;
        s->cap_sel = cap;
    }
    int at = s->n_sel;
    while (at > 0 && s->sel[at - 1] > pos) {
        s->sel[at] = s->sel[at - 1];
        at--;
    }
    s->sel[at] = pos;
    s->n_sel++;
    return true;
}

static void sel_remove_at(selection *s, int index)
{
    memmove(s->sel + index, s->sel + index + 1,
            sizeof(*s->sel) * (size_t)(s->n_sel - index - 1));
    s->n_sel--;
}

/* binary search: the index of pos, or where it would insert */
static int sel_find(selection *s, int pos)
{
    int lo = 0, hi = s->n_sel;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s->sel[mid] < pos)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static void on_model_changed(fdk_object *sender, void *event,
                             void *user)
{
    (void)sender;
    selection *s = (selection *)user;
    const fdk_list_change_event *ev = event;
    if (!ev)
        return;
    /* shift and drop in place: build the new selection */
    int *kept = malloc(sizeof(*kept) *
                       (size_t)(s->n_sel > 0 ? s->n_sel : 1));
    if (!kept)
        return;  /* OOM: keep the stale selection, documented */
    int n_kept = 0;
    for (int i = 0; i < s->n_sel; i++) {
        int pos = s->sel[i];
        if (pos < ev->position)
            kept[n_kept++] = pos;
        else if (pos >= ev->position + ev->removed)
            kept[n_kept++] = pos - ev->removed + ev->added;
        /* inside the removed range: dropped */
    }
    memcpy(s->sel, kept, sizeof(*kept) * (size_t)n_kept);
    free(kept);
    s->n_sel = n_kept;
    emit_selection(&s->object, ev->position, ev->removed + ev->added,
                   false);
}

fdk_object *fdk_selection_new(fdk_object *model)
{
    if (!model || fdk_list_n_items(model) < 0) {
        fdk__set_error("fdk_selection_new: not a list model");
        return NULL;
    }
    if (selection_type_id == FDK_TYPE_INVALID) {
        selection_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_selection",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(selection),
            .finalize = selection_finalize,
        });
    }
    if (selection_type_id == FDK_TYPE_INVALID)
        return NULL;
    selection *s = (selection *)fdk_object_new(selection_type_id);
    if (!s)
        return NULL;
    s->model = fdk_object_ref(model);
    s->conn = fdk_signal_connect(model, "items-changed",
                                 on_model_changed, s);
    if (!s->conn) {
        fdk_object_unref(&s->object);
        return NULL;
    }
    return &s->object;
}

int fdk_selection_set_single(fdk_object *sel, bool single)
{
    if (!sel)
        return -1;
    selection *s = (selection *)sel;
    if (single && !s->single && s->n_sel > 1) {
        int keep = s->sel[s->n_sel - 1];  /* the newest set wins */
        s->n_sel = 1;
        s->sel[0] = keep;
        emit_selection(&s->object, 0, 0, false);
    }
    s->single = single;
    return 0;
}

bool fdk_selection_single(fdk_object *sel)
{
    return sel && ((selection *)sel)->single;
}

int fdk_selection_set(fdk_object *sel, int position, bool selected)
{
    if (!sel || position < 0) {
        fdk__set_error("fdk_selection_set: bad argument");
        return -1;
    }
    selection *s = (selection *)sel;
    int at = sel_find(s, position);
    bool had = at < s->n_sel && s->sel[at] == position;
    if (selected == had)
        return 0;
    if (selected) {
        if (s->single && s->n_sel > 0) {
            int old = s->sel[0];
            s->n_sel = 0;
            if (!sel_insert(s, position)) {
                (void)old;
                return -1;
            }
            emit_selection(&s->object, old < position ? old
                                                      : position,
                           2, false);
            return 0;
        }
        if (!sel_insert(s, position)) {
            fdk__set_error("fdk_selection_set: out of memory");
            return -1;
        }
    } else {
        sel_remove_at(s, at);
    }
    emit_selection(&s->object, position, 1, false);
    return 0;
}

int fdk_selection_toggle(fdk_object *sel, int position)
{
    if (!sel || position < 0)
        return -1;
    selection *s = (selection *)sel;
    int at = sel_find(s, position);
    bool had = at < s->n_sel && s->sel[at] == position;
    return fdk_selection_set(sel, position, !had);
}

int fdk_selection_select_range(fdk_object *sel, int from, int to,
                               bool selected)
{
    if (!sel || from < 0 || to < from) {
        fdk__set_error("fdk_selection_select_range: bad argument");
        return -1;
    }
    selection *s = (selection *)sel;
    if (s->single && selected) {
        /* one position in single mode: the range's end */
        fdk_selection_set(sel, to, true);
        return 0;
    }
    for (int pos = from; pos <= to; pos++) {
        int at = sel_find(s, pos);
        bool had = at < s->n_sel && s->sel[at] == pos;
        if (selected && !had) {
            if (!sel_insert(s, pos))
                return -1;
        } else if (!selected && had) {
            sel_remove_at(s, at);
        }
    }
    emit_selection(&s->object, from, to - from + 1, false);
    return 0;
}

int fdk_selection_clear(fdk_object *sel)
{
    if (!sel)
        return -1;
    selection *s = (selection *)sel;
    s->n_sel = 0;
    emit_selection(&s->object, 0, 0, true);
    return 0;
}

int fdk_selection_all(fdk_object *sel)
{
    if (!sel || !((selection *)sel)->model)
        return -1;
    selection *s = (selection *)sel;
    int n = fdk_list_n_items(s->model);
    if (n <= 0)
        return 0;
    if (s->single) {
        fdk_selection_set(sel, n - 1, true);
        return 0;
    }
    s->n_sel = 0;
    for (int i = 0; i < n; i++)
        if (!sel_insert(s, i)) {
            fdk__set_error("fdk_selection_all: out of memory");
            return -1;
        }
    emit_selection(&s->object, 0, n, true);
    return 0;
}

bool fdk_selection_is_selected(fdk_object *sel, int position)
{
    if (!sel || position < 0)
        return false;
    selection *s = (selection *)sel;
    int at = sel_find(s, position);
    return at < s->n_sel && s->sel[at] == position;
}

int fdk_selection_n_selected(fdk_object *sel)
{
    return sel ? ((selection *)sel)->n_sel : 0;
}

int64_t fdk_selection_next(fdk_object *sel, int64_t cookie,
                           int *position)
{
    if (!sel || !position) {
        fdk__set_error("fdk_selection_next: bad argument");
        return -1;
    }
    selection *s = (selection *)sel;
    int i = cookie < 0 || cookie > s->n_sel ? -1 : (int)cookie;
    if (i < 0) {
        fdk__set_error("fdk_selection_next: bad cookie");
        return -1;
    }
    if (i == s->n_sel)
        return 0;  /* done */
    *position = s->sel[i];
    return i + 1;
}

/* ------------------------------------------------------------- tree store */

struct fdk_tree_node {
    fdk_object *item;        /* strong; NULL for the root */
    fdk_tree_node *parent;
    fdk_tree_node **children;
    int n, cap;
    bool expanded;
};

typedef struct {
    fdk_object object;
    fdk_tree_node root;
} tree_store;

static fdk_type_id tree_type_id = FDK_TYPE_INVALID;

static void node_free(fdk_tree_node *node)
{
    for (int i = 0; i < node->n; i++)
        node_free(node->children[i]);
    free(node->children);
    if (node->item)
        fdk_object_unref(node->item);
    if (node->parent)  /* heap nodes only (the root is embedded) */
        free(node);
}

static void tree_finalize(fdk_object *obj, void *class)
{
    (void)class;
    tree_store *t = (tree_store *)obj;
    /* detach the root's children without freeing the root itself */
    for (int i = 0; i < t->root.n; i++)
        node_free(t->root.children[i]);
    free(t->root.children);
    t->root.children = NULL;
    t->root.n = 0;
}

static void emit_tree_change(fdk_object *tree, fdk_tree_node *node,
                             int position, int removed, int added)
{
    fdk_tree_change_event ev = { .node = node,
                                 .position = position,
                                 .removed = removed,
                                 .added = added };
    fdk_signal_emit(tree, "tree-changed", &ev);
}

fdk_object *fdk_tree_store_new(void)
{
    if (tree_type_id == FDK_TYPE_INVALID) {
        tree_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_tree_store",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(tree_store),
            .finalize = tree_finalize,
        });
    }
    if (tree_type_id == FDK_TYPE_INVALID)
        return NULL;
    return fdk_object_new(tree_type_id);
}

fdk_tree_node *fdk_tree_root(fdk_object *tree)
{
    return tree ? &((tree_store *)tree)->root : NULL;
}

fdk_tree_node *fdk_tree_insert_child(fdk_object *tree,
                                     fdk_tree_node *parent,
                                     int position, fdk_object *item)
{
    if (!tree || !item || !parent) {
        fdk__set_error("fdk_tree_insert_child: bad argument");
        return NULL;
    }
    if (position < 0 || position > parent->n) {
        fdk__set_error("fdk_tree_insert_child: position %d out of "
                       "range", position);
        return NULL;
    }
    if (parent->n == parent->cap) {
        int cap = parent->cap ? parent->cap * 2 : 8;
        fdk_tree_node **grown = realloc(
            parent->children, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            fdk__set_error("fdk_tree_insert_child: out of memory");
            return NULL;
        }
        parent->children = grown;
        parent->cap = cap;
    }
    fdk_tree_node *node = calloc(1, sizeof(*node));
    if (!node) {
        fdk__set_error("fdk_tree_insert_child: out of memory");
        return NULL;
    }
    node->item = fdk_object_ref(item);
    node->parent = parent;
    memmove(parent->children + position + 1,
            parent->children + position,
            sizeof(*parent->children) *
                (size_t)(parent->n - position));
    parent->children[position] = node;
    parent->n++;
    emit_tree_change(tree, parent == &((tree_store *)tree)->root
                                ? NULL
                                : parent,
                     position, 0, 1);
    return node;
}

int fdk_tree_remove_child(fdk_object *tree, fdk_tree_node *parent,
                          int position)
{
    if (!tree || !parent || position < 0 || position >= parent->n) {
        fdk__set_error("fdk_tree_remove_child: bad argument");
        return -1;
    }
    fdk_tree_node *node = parent->children[position];
    memmove(parent->children + position,
            parent->children + position + 1,
            sizeof(*parent->children) *
                (size_t)(parent->n - position - 1));
    parent->n--;
    node_free(node);
    emit_tree_change(tree, parent == &((tree_store *)tree)->root
                                ? NULL
                                : parent,
                     position, 1, 0);
    return 0;
}

int fdk_tree_n_children(fdk_object *tree, fdk_tree_node *node)
{
    (void)tree;
    return node ? node->n : -1;
}

fdk_tree_node *fdk_tree_child(fdk_object *tree, fdk_tree_node *node,
                              int position)
{
    (void)tree;
    if (!node || position < 0 || position >= node->n)
        return NULL;
    return node->children[position];
}

fdk_object *fdk_tree_item(fdk_object *tree, fdk_tree_node *node)
{
    (void)tree;
    return node ? node->item : NULL;
}

fdk_tree_node *fdk_tree_parent(fdk_object *tree, fdk_tree_node *node)
{
    (void)tree;
    if (!node || !node->parent || !node->parent->parent)
        return NULL;  /* a root child's parent is the root: NULL is
                       * the documented root form */
    return node->parent;
}

int fdk_tree_set_expanded(fdk_object *tree, fdk_tree_node *node,
                          bool expanded)
{
    (void)tree;
    if (!node)
        return -1;
    node->expanded = expanded;
    return 0;
}

bool fdk_tree_expanded(fdk_object *tree, fdk_tree_node *node)
{
    (void)tree;
    return node ? node->expanded : false;
}

/* ----------------------------------------------------------- item factory */

struct fdk_item_factory {
    fdk_object object;
    fdk_factory_create_fn create;
    fdk_factory_bind_fn bind;
    fdk_factory_unbind_fn unbind;
    fdk_factory_teardown_fn teardown;
    void *user;
    void **pool;             /* unbound cells, ready to recycle */
    int n_pool, cap_pool;
};

static fdk_type_id factory_type_id = FDK_TYPE_INVALID;

static void factory_finalize(fdk_object *obj, void *class)
{
    (void)class;
    struct fdk_item_factory *f = (struct fdk_item_factory *)obj;
    for (int i = 0; i < f->n_pool; i++)
        if (f->teardown)
            f->teardown(f->pool[i], f->user);
    free(f->pool);
}

fdk_item_factory *fdk_item_factory_new(fdk_factory_create_fn create,
                                       fdk_factory_bind_fn bind,
                                       fdk_factory_unbind_fn unbind,
                                       fdk_factory_teardown_fn teardown,
                                       void *user)
{
    if (!create || !bind) {
        fdk__set_error("fdk_item_factory_new: create and bind are "
                       "required");
        return NULL;
    }
    if (factory_type_id == FDK_TYPE_INVALID) {
        factory_type_id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_item_factory",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(struct fdk_item_factory),
            .finalize = factory_finalize,
        });
    }
    if (factory_type_id == FDK_TYPE_INVALID)
        return NULL;
    struct fdk_item_factory *f =
        (struct fdk_item_factory *)fdk_object_new(factory_type_id);
    if (!f)
        return NULL;
    f->create = create;
    f->bind = bind;
    f->unbind = unbind;
    f->teardown = teardown;
    f->user = user;
    return (fdk_item_factory *)f;
}

void *fdk_item_factory_acquire(fdk_item_factory *fac, fdk_object *item,
                               int position)
{
    if (!fac || !item) {
        fdk__set_error("fdk_item_factory_acquire: bad argument");
        return NULL;
    }
    struct fdk_item_factory *f = (struct fdk_item_factory *)fac;
    void *cell;
    if (f->n_pool > 0) {
        cell = f->pool[--f->n_pool];  /* recycled */
    } else {
        cell = f->create(f->user);
        if (!cell)
            return NULL;
    }
    f->bind(cell, item, position, f->user);
    return cell;
}

void fdk_item_factory_release(fdk_item_factory *fac, void *cell)
{
    if (!fac || !cell)
        return;
    struct fdk_item_factory *f = (struct fdk_item_factory *)fac;
    if (f->unbind)
        f->unbind(cell, f->user);
    if (f->n_pool == f->cap_pool) {
        int cap = f->cap_pool ? f->cap_pool * 2 : 8;
        void **grown =
            realloc(f->pool, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            /* OOM: tear this cell down instead of pooling it */
            if (f->teardown)
                f->teardown(cell, f->user);
            return;
        }
        f->pool = grown;
        f->cap_pool = cap;
    }
    f->pool[f->n_pool++] = cell;
}

void fdk_item_factory_flush(fdk_item_factory *fac)
{
    if (!fac)
        return;
    struct fdk_item_factory *f = (struct fdk_item_factory *)fac;
    for (int i = 0; i < f->n_pool; i++)
        if (f->teardown)
            f->teardown(f->pool[i], f->user);
    f->n_pool = 0;
}

int fdk_item_factory_pooled(fdk_item_factory *fac)
{
    return fac ? ((struct fdk_item_factory *)fac)->n_pool : 0;
}
