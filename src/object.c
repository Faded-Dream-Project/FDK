/* object.c — Phase 1 core architecture: the object system.
 *
 * Runtime type registration (classes and interfaces), reference
 * counting, weak handles, parent ownership, destruction
 * notifications, per-object data and reentrancy-safe signals with
 * scoped connections. The ABI rules are in docs/abi.md §6; the
 * public contract, including the destruction order, is documented
 * in include/fdk/fdk.h.
 *
 * Layout facts the implementation relies on:
 *   - an instance is ONE allocation: [instance_size bytes rounded
 *     up to the priv alignment][fdk_object_priv]. The priv pointer
 *     is derived, never stored, so the public fdk_object header
 *     stays one pointer forever.
 *   - a class allocation is [root header][each type's own class
 *     members along the chain][the resolved interface vtables].
 *     Interfaces sit at the tail so every type's own members start
 *     exactly at own_offset(parent) + class_size(parent).
 *
 * Threading: ref/unref use the atomic counter; the thread that
 * drops the last reference runs the destruction sequence (the
 * notifications phase is the only resurrection point — a reference
 * taken after it extends nothing, see fdk.h). The type registry,
 * signals, parents and data are main-thread API (the same rule the
 * widget tree follows). The weak list has its own lock because
 * weak handles are the one object API meant for worker threads.
 */

#include "fdk/fdk.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "fdk_internal.h"

#define FDK_MAX_IMPLEMENTS 64  /* matches the fdk_type_info comment */

/* ------------------------------------------------------------------ priv */

enum { OF_DYING = 1u,         /* the destruction sequence started */
       OF_DEFERRED = 2u,      /* refs hit 0 mid-emission: the final
                               * free waits for the last emission */
       OF_WEAKS_CLEARED = 4u };

typedef struct conn {
    uint64_t id;          /* unique per object, never reused */
    uint64_t seq;         /* connect order; an emission only reaches
                           * connections with seq <= its snapshot */
    char *name;           /* signal name without the detail */
    char *detail;         /* the "::detail" part or NULL */
    fdk_signal_fn fn;
    void *user;
    unsigned blocked;     /* block()/unblock() nest count */
    bool alive;           /* false once disconnected; the node is
                           * freed at the next compaction, which
                           * never runs mid-emission */
    struct conn *next;
} conn;

typedef struct notify_node {
    uint64_t id;
    fdk_destroy_notify fn;
    void *user;
    struct notify_node *next;  /* prepend: walking the list runs the
                                * callbacks in reverse registration
                                * order, as documented */
} notify_node;

typedef struct data_node {
    char *key;
    void *data;
    fdk_destroy_notify destroy;
    struct data_node *next;    /* prepend: destroyed newest first */
} data_node;

typedef struct fdk_object_priv {
    _Atomic unsigned refs;  /* starts at 1; 0 only mid-destruction */
    unsigned flags;         /* OF_* */
    unsigned emissions;     /* signal emissions active on this object */
    fdk_object *parent;     /* the object that owns one reference */
    fdk_object **children;  /* the references this object owns */
    int n_children, cap_children;
    conn *conns;            /* singly-linked, append at the tail */
    conn *conns_tail;
    uint64_t next_conn_id;
    uint64_t conn_counter;  /* the seq source */
    notify_node *notifies;
    uint64_t next_notify_id;
    data_node *data;
    fdk_weak *weaks;        /* guarded by weak_lock */
} fdk_object_priv;

/* the priv starts right after the instance fields, rounded up so
 * its atomics and pointers stay aligned */
static fdk_object_priv *priv_of(const fdk_object *obj)
{
    size_t off = obj->_class->instance_size;
    size_t align = _Alignof(fdk_object_priv);
    off = (off + align - 1) & ~(align - 1);
    return (fdk_object_priv *)((char *)obj + off);
}

static void object_release(fdk_object *obj);  /* the teardown, below */

/* the registry's single-writer rule keeps the parent chain short
 * and acyclic: parents must be registered before children, so a
 * chain never repeats. Registration refuses to build one deeper
 * than this. */
#define FDK_TYPE_CHAIN_MAX 256

/* the weak registry lock: one global mutex, taken only around list
 * surgery and pointer reads, never around user callbacks */
#ifdef FDK_HAVE_THREADS
#include <threads.h>
static mtx_t weak_lock;
static bool weak_lock_ready;
static void weak_lock_acquire(void)
{
    if (!weak_lock_ready) {
        mtx_init(&weak_lock, mtx_plain);
        weak_lock_ready = true;
    }
    mtx_lock(&weak_lock);
}
static void weak_lock_release(void) { mtx_unlock(&weak_lock); }
#else
static void weak_lock_acquire(void) {}
static void weak_lock_release(void) {}
#endif

struct fdk_weak {
    fdk_object *target;   /* guarded by weak_lock; NULL once the
                           * object passed destruction step 3 */
    fdk_weak *prev, *next; /* the object's list, guarded by weak_lock */
};

/* ----------------------------------------------------------------- types */

typedef struct {
    fdk_type_id iface;      /* the interface id */
    size_t offset;          /* vtable position in the class allocation */
    fdk_type_id registrant; /* the most-derived type listing it */
} iface_slot;

typedef struct type_node {
    fdk_type_info info;   /* copied; info.name replaced by our copy */
    fdk_type_id id;       /* our own id (the table index + 1) */
    bool is_interface;
    bool built;           /* class_mem is filled */
    void *class_mem;      /* the class allocation (NULL until built) */
    size_t class_total;   /* its size */
    size_t own_offset;    /* this type's own members inside it */
    iface_slot slots[FDK_MAX_IMPLEMENTS];
    int n_slots;          /* interfaces resolved for the whole chain */
} type_node;

/* The registry never shrinks; ids are indexes + 1. Registration is
 * main-thread; lookups read the published table without a lock
 * (single-writer, published before the id escapes). */
static type_node **type_table;
static int n_types, cap_types;
static bool registry_ready;

static type_node *node_of(fdk_type_id type)
{
    if (type == FDK_TYPE_INVALID || type > (fdk_type_id)n_types)
        return NULL;
    return type_table[type - 1];
}

static size_t round_up8(size_t n)
{
    return (n + 7u) & ~(size_t)7u;
}

fdk_type_id fdk_type_register(const fdk_type_info *info)
{
    if (!registry_ready) {
        /* set FIRST so the root below does not re-enter; the root
         * is a CLASS with no parent, which the public rule
         * (parent 0 = interface) reserves for interfaces — it is
         * appended directly, own class area = the root header */
        registry_ready = true;
        type_table = malloc(sizeof(*type_table) * 16);
        type_node *root = calloc(1, sizeof(*root));
        if (!type_table || !root)
            return FDK_TYPE_INVALID;  /* startup OOM: the registry
                                       * stays empty and every call
                                       * fails honestly */
        root->info = (fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_object",
            .parent = FDK_TYPE_INVALID,
            .instance_size = sizeof(fdk_object),
            .class_size = sizeof(fdk_object_class),
        };
        root->info.name = strdup("fdk_object");
        root->is_interface = false;
        root->own_offset = 0;
        root->class_total = round_up8(sizeof(fdk_object_class));
        root->id = FDK_TYPE_OBJECT;
        type_table[0] = root;
        cap_types = 16;
        n_types = 1;
    }

    if (!info || info->abi_version != FDK_TYPE_INFO_VERSION) {
        fdk__set_error("fdk_type_register: abi_version must be "
                       "FDK_TYPE_INFO_VERSION");
        return FDK_TYPE_INVALID;
    }
    if (!info->name || !info->name[0]) {
        fdk__set_error("fdk_type_register: name must be a non-empty "
                       "string");
        return FDK_TYPE_INVALID;
    }
    if (info->n_implements > FDK_MAX_IMPLEMENTS) {
        fdk__set_error("fdk_type_register: at most %d interfaces",
                       FDK_MAX_IMPLEMENTS);
        return FDK_TYPE_INVALID;
    }
    for (unsigned i = 0; i < info->n_implements; i++) {
        type_node *n = node_of(info->implements[i]);
        if (!n || !n->is_interface) {
            fdk__set_error("fdk_type_register: implements[%u] is not "
                           "a registered interface", i);
            return FDK_TYPE_INVALID;
        }
    }

    /* re-registering a name returns the existing id (the
     * static-initializer pattern); registering a DIFFERENT
     * descriptor under the same name is a bug, not a second type */
    for (int i = 0; i < n_types; i++)
        if (strcmp(type_table[i]->info.name, info->name) == 0)
            return (fdk_type_id)(i + 1);

    type_node *parent_node = NULL;
    bool is_interface = info->parent == FDK_TYPE_INVALID;
    if (!is_interface) {
        parent_node = node_of(info->parent);
        if (!parent_node || parent_node->is_interface) {
            fdk__set_error("fdk_type_register: parent %u is not a "
                           "registered class", info->parent);
            return FDK_TYPE_INVALID;
        }
    }
    if (is_interface) {
        if (info->instance_size != 0) {
            fdk__set_error("fdk_type_register: interface %s must set "
                           "instance_size 0", info->name);
            return FDK_TYPE_INVALID;
        }
        if (info->n_implements != 0) {
            fdk__set_error("fdk_type_register: interface %s cannot "
                           "implement interfaces", info->name);
            return FDK_TYPE_INVALID;
        }
    } else if (info->instance_size < sizeof(fdk_object)) {
        fdk__set_error("fdk_type_register: %s: instance_size must be "
                       "at least sizeof(fdk_object) — embed fdk_object "
                       "as the first member", info->name);
        return FDK_TYPE_INVALID;
    }
    if (!is_interface) {
        int depth = 1;
        for (fdk_type_id t = info->parent; t != FDK_TYPE_INVALID;
             t = node_of(t)->info.parent)
            if (++depth > FDK_TYPE_CHAIN_MAX) {
                fdk__set_error("fdk_type_register: %s: the parent "
                               "chain is deeper than %d",
                               info->name, FDK_TYPE_CHAIN_MAX);
                return FDK_TYPE_INVALID;
            }
    }

    if (n_types == cap_types) {
        int cap = cap_types ? cap_types * 2 : 16;
        type_node **t = realloc(type_table, sizeof(*t) * (size_t)cap);
        if (!t) {
            fdk__set_error("fdk_type_register: out of memory");
            return FDK_TYPE_INVALID;
        }
        type_table = t;
        cap_types = cap;
    }

    type_node *node = calloc(1, sizeof(*node));
    if (!node) {
        fdk__set_error("fdk_type_register: out of memory");
        return FDK_TYPE_INVALID;
    }
    node->info = *info;
    node->info.name = strdup(info->name);  /* our own copy */
    if (!node->info.name) {
        free(node);
        fdk__set_error("fdk_type_register: out of memory");
        return FDK_TYPE_INVALID;
    }
    /* the implements array too: callers pass compound literals on
     * their stack (the documented copy rule) */
    node->info.implements = NULL;
    if (info->n_implements) {
        fdk_type_id *impl =
            malloc(sizeof(*impl) * info->n_implements);
        if (!impl) {
            free((char *)node->info.name);
            free(node);
            fdk__set_error("fdk_type_register: out of memory");
            return FDK_TYPE_INVALID;
        }
        memcpy(impl, info->implements,
               sizeof(*impl) * info->n_implements);
        node->info.implements = impl;
    }
    node->is_interface = is_interface;

    /* publish first: the slot resolution below walks the chain
     * through the table, and this node is the chain's head */
    node->id = (fdk_type_id)(n_types + 1);
    type_table[n_types] = node;
    n_types++;
    fdk_type_id self = node->id;

    if (is_interface) {
        node->own_offset = 0;
        node->class_total = round_up8(info->class_size);
        return self;
    }

    /* the class layout: own members follow the parent's own members
     * exactly; the chain's interfaces resolve at the tail, the
     * most-derived registrant winning each slot */
    node->own_offset = parent_node->own_offset +
                       round_up8(parent_node->info.class_size);
    node->class_total = node->own_offset + round_up8(info->class_size);
    for (fdk_type_id t = self; t != FDK_TYPE_INVALID;
         t = node_of(t)->info.parent) {
        type_node *tn = node_of(t);
        for (unsigned i = 0; i < tn->info.n_implements; i++) {
            fdk_type_id iface = tn->info.implements[i];
            bool present = false;
            for (int s = 0; s < node->n_slots; s++)
                if (node->slots[s].iface == iface)
                    present = true;
            if (present)
                continue;
            node->slots[node->n_slots] = (iface_slot){
                .iface = iface,
                .offset = node->class_total,
                .registrant = t,
            };
            node->class_total +=
                round_up8(node_of(iface)->info.class_size);
            node->n_slots++;
        }
    }
    return self;
}

const char *fdk_type_name(fdk_type_id type)
{
    type_node *n = node_of(type);
    return n ? n->info.name : NULL;
}

fdk_type_id fdk_type_parent(fdk_type_id type)
{
    type_node *n = node_of(type);
    return n ? n->info.parent : FDK_TYPE_INVALID;
}

bool fdk_type_is_a(fdk_type_id type, fdk_type_id ancestor)
{
    while (type != FDK_TYPE_INVALID) {
        if (type == ancestor)
            return true;
        type_node *n = node_of(type);
        if (!n)
            return false;
        type = n->info.parent;
    }
    return false;
}

bool fdk_type_implements(fdk_type_id type, fdk_type_id iface)
{
    while (type != FDK_TYPE_INVALID) {
        type_node *n = node_of(type);
        if (!n)
            return false;
        for (unsigned i = 0; i < n->info.n_implements; i++)
            if (n->info.implements[i] == iface)
                return true;
        type = n->info.parent;
    }
    return false;
}

/* the chain self -> root as an id array (self first); returns the
 * length or 0 on a bad type */
static int chain_of(fdk_type_id type, fdk_type_id *out, int cap)
{
    int n = 0;
    while (type != FDK_TYPE_INVALID && n < cap) {
        type_node *tn = node_of(type);
        if (!tn)
            return 0;
        out[n++] = type;
        if (tn->is_interface)
            break;  /* interfaces terminate; classes reach the root */
        type = tn->info.parent;
    }
    return n;
}

/* build the class allocation: the chain's class_inits root first,
 * then the interface vtable fills (most-derived registrant first) */
static bool ensure_class(type_node *node)
{
    if (node->built)
        return true;
    if (node->is_interface)
        return false;  /* interfaces have no class of their own: a
                        * vtable copy lives in each implementer */

    void *mem = calloc(1, node->class_total ? node->class_total : 1);
    if (!mem) {
        fdk__set_error("object: class allocation failed");
        return false;
    }
    node->class_mem = mem;

    fdk_type_id self = node->id;
    fdk_object_class *hdr = mem;  /* the root header describes self */
    hdr->type = self;
    hdr->parent = node->info.parent;
    hdr->name = node->info.name;
    hdr->instance_size = node->info.instance_size;

    /* class_init for the whole chain, root first */
    fdk_type_id chain[FDK_TYPE_CHAIN_MAX];
    int depth = chain_of(self, chain, FDK_TYPE_CHAIN_MAX);
    for (int i = depth - 1; i >= 0; i--) {
        type_node *tn = node_of(chain[i]);
        if (tn->info.class_init)
            tn->info.class_init((char *)mem + tn->own_offset,
                                tn->info.class_user);
    }

    /* the interface vtables, most-derived registrant first */
    for (int s = 0; s < node->n_slots; s++) {
        type_node *reg = node_of(node->slots[s].registrant);
        if (reg->info.interface_init)
            reg->info.interface_init(node->slots[s].iface,
                                     (char *)mem + node->slots[s].offset,
                                     reg->info.class_user);
    }

    node->built = true;
    return true;
}

void *fdk_type_class_data(fdk_type_id type, fdk_type_id ancestor)
{
    type_node *n = node_of(type);
    if (!n || n->is_interface || !fdk_type_is_a(type, ancestor))
        return NULL;
    type_node *a = node_of(ancestor);
    if (!a || !ensure_class(n))
        return NULL;
    return (char *)n->class_mem + a->own_offset;
}

void *fdk_type_interface_data(fdk_type_id type, fdk_type_id iface)
{
    type_node *n = node_of(type);
    if (!n || n->is_interface || !fdk_type_implements(type, iface))
        return NULL;
    if (!ensure_class(n))
        return NULL;
    for (int s = 0; s < n->n_slots; s++)
        if (n->slots[s].iface == iface)
            return (char *)n->class_mem + n->slots[s].offset;
    return NULL;
}

/* ---------------------------------------------------------------- objects */

fdk_object *fdk_object_new(fdk_type_id type)
{
    type_node *n = node_of(type);
    if (!n) {
        fdk__set_error("fdk_object_new: type %u is not registered",
                       type);
        return NULL;
    }
    if (n->is_interface) {
        fdk__set_error("fdk_object_new: %s is an interface — "
                       "instantiate a class that implements it",
                       n->info.name);
        return NULL;
    }
    if (!ensure_class(n))
        return NULL;

    size_t off = (n->info.instance_size + _Alignof(fdk_object_priv) - 1) &
                 ~(_Alignof(fdk_object_priv) - 1);
    fdk_object *obj = calloc(1, off + sizeof(fdk_object_priv));
    if (!obj) {
        fdk__set_error("fdk_object_new: out of memory");
        return NULL;
    }
    obj->_class = n->class_mem;
    fdk_object_priv *p = priv_of(obj);
    atomic_init(&p->refs, 1u);

    /* instance_init root first, most-derived last */
    fdk_type_id chain[FDK_TYPE_CHAIN_MAX];
    int depth = chain_of(type, chain, FDK_TYPE_CHAIN_MAX);
    for (int i = depth - 1; i >= 0; i--) {
        type_node *tn = node_of(chain[i]);
        if (tn->info.instance_init)
            tn->info.instance_init(obj, (char *)n->class_mem +
                                          tn->own_offset,
                                   tn->info.instance_user);
    }
    return obj;
}

fdk_type_id fdk_object_type(const fdk_object *obj)
{
    return obj ? obj->_class->type : FDK_TYPE_INVALID;
}

fdk_object *fdk_object_ref(fdk_object *obj)
{
    if (!obj)
        return NULL;
    atomic_fetch_add(&priv_of(obj)->refs, 1u);
    return obj;
}

void fdk_object_unref(fdk_object *obj)
{
    if (!obj)
        return;
    fdk_object_priv *p = priv_of(obj);
    unsigned cur = atomic_load(&p->refs);
    while (cur > 0) {
        if (atomic_compare_exchange_weak(&p->refs, &cur, cur - 1)) {
            if (cur == 1)
                object_release(obj);
            return;
        }
    }
    /* refs == 0: the destruction sequence owns the release (it runs
     * on this thread — cross-thread it cannot happen, the releasing
     * thread is the one inside it); an unref racing the sequence is
     * absorbed, see fdk.h */
}

fdk_object *fdk_object_cast(void *instance, fdk_type_id type)
{
    fdk_object *obj = instance;
    if (!obj || !obj->_class)
        return NULL;
    return fdk_type_is_a(obj->_class->type, type) ? obj : NULL;
}

const fdk_object_class *fdk_object_get_class(const fdk_object *obj)
{
    return obj ? obj->_class : NULL;
}

void *fdk_object_class_data(fdk_object *obj, fdk_type_id ancestor)
{
    if (!obj)
        return NULL;
    type_node *a = node_of(ancestor);
    if (!a)
        return NULL;
    if (a->is_interface)
        return fdk_object_interface(obj, ancestor);
    type_node *n = node_of(obj->_class->type);
    if (!n || !fdk_type_is_a(obj->_class->type, ancestor))
        return NULL;
    if (!ensure_class(n))
        return NULL;
    return (char *)n->class_mem + a->own_offset;
}

void *fdk_object_interface(fdk_object *obj, fdk_type_id iface)
{
    if (!obj)
        return NULL;
    return fdk_type_interface_data(obj->_class->type, iface);
}

/* -------------------------------------------------------- the destruction
 * sequence (the order is public, see fdk.h):
 *   1. destroy notifications, reverse registration order; a
 *      notification may ref() and resurrect the object
 *   2. detach from the parent, release the children
 *   3. weak handles report NULL
 *   4. the finalize chain (most-derived first), per-object data
 *      destroy callbacks, free
 */
static void finish_teardown(fdk_object *obj, fdk_object_priv *p)
{
    /* finalize chain: most-derived first */
    fdk_type_id chain[FDK_TYPE_CHAIN_MAX];
    int depth = chain_of(obj->_class->type, chain, FDK_TYPE_CHAIN_MAX);
    for (int i = 0; i < depth; i++) {
        type_node *tn = node_of(chain[i]);
        if (tn->info.finalize)
            tn->info.finalize(obj, (char *)tn->class_mem + tn->own_offset);
    }

    for (data_node *d = p->data; d;) {
        data_node *next = d->next;
        if (d->destroy)
            d->destroy(obj, d->data);
        free(d->key);
        free(d);
        d = next;
    }
    p->data = NULL;

    for (conn *c = p->conns; c;) {
        conn *next = c->next;
        free(c->name);
        free(c->detail);
        free(c);
        c = next;
    }
    p->conns = NULL;
    p->conns_tail = NULL;

    for (notify_node *nn = p->notifies; nn;) {
        notify_node *next = nn->next;
        free(nn);
        nn = next;
    }
    p->notifies = NULL;

    free(p->children);
    free(obj);  /* the single allocation includes the priv */
}

static void object_release(fdk_object *obj)
{
    fdk_object_priv *p = priv_of(obj);
    if (p->flags & OF_DYING)
        return;  /* the running sequence owns this release */
    p->flags |= OF_DYING;

    /* 1. destruction notifications — the resurrection point */
    for (notify_node *nn = p->notifies; nn; nn = nn->next)
        nn->fn(obj, nn->user);
    if (atomic_load(&p->refs) != 0) {
        p->flags &= ~OF_DYING;
        return;  /* resurrected: a notification took a reference */
    }

    /* 2a. detach from the parent without dropping the reference —
     * the reference being released IS the parent's owned one */
    if (p->parent) {
        fdk_object_priv *pp = priv_of(p->parent);
        for (int i = 0; i < pp->n_children; i++) {
            if (pp->children[i] == obj) {
                pp->children[i] = pp->children[--pp->n_children];
                break;
            }
        }
        p->parent = NULL;
    }

    /* 2b. release the children (the reference each child got from
     * this object), newest first; their own sequences may run right
     * here and may even destroy siblings — popping the top entry
     * each turn survives that (a sibling's self-unlink only
     * rearranges the remaining array) */
    while (p->n_children > 0) {
        fdk_object *c = p->children[--p->n_children];
        priv_of(c)->parent = NULL;
        fdk_object_unref(c);
    }

    /* 3. weak handles report NULL from now on */
    weak_lock_acquire();
    fdk_weak *w = p->weaks;
    while (w) {
        fdk_weak *next = w->next;  /* read before the fields are wiped */
        w->target = NULL;
        w->prev = w->next = NULL;
        w = next;
    }
    p->weaks = NULL;
    p->flags |= OF_WEAKS_CLEARED;
    weak_lock_release();

    /* 4. finalize + free. If an emission is still running on this
     * object (its guard reference was consumed mid-loop), the free
     * is deferred: the last emission to finish calls
     * finish_teardown itself (see fdk_signal_emit). */
    if (p->emissions > 0) {
        p->flags |= OF_DEFERRED;
        return;
    }
    finish_teardown(obj, p);
}

/* -------------------------------------------------------------- parents */

int fdk_object_set_parent(fdk_object *child, fdk_object *parent)
{
    if (!child) {
        fdk__set_error("fdk_object_set_parent: child is NULL");
        return -1;
    }
    fdk_object_priv *cp = priv_of(child);
    if (cp->flags & OF_DYING) {
        fdk__set_error("fdk_object_set_parent: child is being "
                       "destroyed");
        return -1;
    }
    if (parent == child) {
        fdk__set_error("fdk_object_set_parent: an object cannot "
                       "parent itself");
        return -1;
    }
    if (parent) {
        fdk_object_priv *pp = priv_of(parent);
        if (pp->flags & OF_DYING) {
            fdk__set_error("fdk_object_set_parent: parent is being "
                           "destroyed");
            return -1;
        }
        /* cycle check: the parent must not be a descendant of the
         * child (parents are validated at registration, so walking
         * the chain terminates) */
        for (fdk_object *a = parent; a; a = priv_of(a)->parent)
            if (a == child) {
                fdk__set_error("fdk_object_set_parent: parenting to "
                               "a descendant would create a cycle");
                return -1;
            }
    }
    if (cp->parent == parent)
        return 0;

    if (cp->parent) {  /* detach from the old parent first */
        fdk_object_priv *old = priv_of(cp->parent);
        for (int i = 0; i < old->n_children; i++) {
            if (old->children[i] == child) {
                old->children[i] = old->children[--old->n_children];
                break;
            }
        }
        cp->parent = NULL;
        fdk_object_unref(child);
    }
    if (parent) {
        fdk_object_priv *pp = priv_of(parent);
        if (pp->n_children == pp->cap_children) {
            int cap = pp->cap_children ? pp->cap_children * 2 : 4;
            fdk_object **grown = realloc(pp->children,
                                         sizeof(*grown) * (size_t)cap);
            if (!grown) {
                fdk__set_error("fdk_object_set_parent: out of memory");
                return -1;
            }
            pp->children = grown;
            pp->cap_children = cap;
        }
        pp->children[pp->n_children++] = child;
        cp->parent = parent;
        fdk_object_ref(child);
    }
    return 0;
}

fdk_object *fdk_object_parent(const fdk_object *obj)
{
    if (!obj)
        return NULL;
    fdk_object_priv *p = priv_of(obj);
    return (p->flags & OF_DYING) ? NULL : p->parent;
}

int fdk_object_n_children(const fdk_object *obj)
{
    if (!obj)
        return 0;
    fdk_object_priv *p = priv_of(obj);
    return (p->flags & OF_DYING) ? 0 : p->n_children;
}

fdk_object *fdk_object_child(const fdk_object *obj, int index)
{
    if (!obj || index < 0)
        return NULL;
    fdk_object_priv *p = priv_of(obj);
    if (p->flags & OF_DYING || index >= p->n_children)
        return NULL;
    return p->children[index];
}

/* ----------------------------------------------------------------- weak */

fdk_weak *fdk_weak_new(fdk_object *obj)
{
    if (!obj)
        return NULL;
    fdk_weak *w = calloc(1, sizeof(*w));
    if (!w)
        return NULL;
    weak_lock_acquire();
    fdk_object_priv *p = priv_of(obj);
    if (p->flags & OF_WEAKS_CLEARED) {
        w->target = NULL;  /* dying past the weak point: hand out an
                            * already-dead handle */
    } else {
        w->target = obj;
        w->next = p->weaks;
        if (p->weaks)
            p->weaks->prev = w;
        p->weaks = w;
    }
    weak_lock_release();
    return w;
}

fdk_object *fdk_weak_get(fdk_weak *w)
{
    if (!w)
        return NULL;
    weak_lock_acquire();
    fdk_object *t = w->target;
    weak_lock_release();
    return t;
}

void fdk_weak_destroy(fdk_weak *w)
{
    if (!w)
        return;
    weak_lock_acquire();
    if (w->target) {
        fdk_weak **head = &priv_of(w->target)->weaks;
        if (w->prev)
            w->prev->next = w->next;
        else if (*head == w)
            *head = w->next;
        if (w->next)
            w->next->prev = w->prev;
    }
    weak_lock_release();
    free(w);
}

/* --------------------------------------------------------------- notify */

uint64_t fdk_object_add_destroy_notify(fdk_object *obj,
                                       fdk_destroy_notify fn, void *user)
{
    if (!obj || !fn) {
        fdk__set_error("fdk_object_add_destroy_notify: bad argument");
        return 0;
    }
    fdk_object_priv *p = priv_of(obj);
    notify_node *nn = malloc(sizeof(*nn));
    if (!nn) {
        fdk__set_error("fdk_object_add_destroy_notify: out of memory");
        return 0;
    }
    *nn = (notify_node){
        .id = ++p->next_notify_id,
        .fn = fn,
        .user = user,
        .next = p->notifies,
    };
    p->notifies = nn;
    return nn->id;
}

void fdk_object_remove_destroy_notify(fdk_object *obj, uint64_t id)
{
    if (!obj || id == 0)
        return;
    fdk_object_priv *p = priv_of(obj);
    notify_node **link = &p->notifies;
    while (*link) {
        if ((*link)->id == id) {
            notify_node *dead = *link;
            *link = dead->next;
            free(dead);
            return;
        }
        link = &(*link)->next;
    }
}

/* ----------------------------------------------------------------- data */

int fdk_object_set_data(fdk_object *obj, const char *key, void *data,
                        fdk_destroy_notify destroy)
{
    if (!obj || !key) {
        fdk__set_error("fdk_object_set_data: bad argument");
        return -1;
    }
    fdk_object_priv *p = priv_of(obj);
    for (data_node *d = p->data; d; d = d->next) {
        if (strcmp(d->key, key) == 0) {
            if (d->destroy)
                d->destroy(obj, d->data);
            if (!data) {  /* NULL removes the entry */
                data_node **link = &p->data;
                while (*link && *link != d)
                    link = &(*link)->next;
                if (*link)
                    *link = d->next;
                free(d->key);
                free(d);
                return 0;
            }
            d->data = data;
            d->destroy = destroy;
            return 0;
        }
    }
    if (!data)
        return 0;  /* removing a key that was never set */
    data_node *d = malloc(sizeof(*d));
    if (!d) {
        fdk__set_error("fdk_object_set_data: out of memory");
        return -1;
    }
    d->key = strdup(key);
    if (!d->key) {
        free(d);
        fdk__set_error("fdk_object_set_data: out of memory");
        return -1;
    }
    d->data = data;
    d->destroy = destroy;
    d->next = p->data;
    p->data = d;
    return 0;
}

void *fdk_object_get_data(const fdk_object *obj, const char *key)
{
    if (!obj || !key)
        return NULL;
    fdk_object_priv *p = priv_of(obj);
    for (data_node *d = p->data; d; d = d->next)
        if (strcmp(d->key, key) == 0)
            return d->data;
    return NULL;
}

/* -------------------------------------------------------------- signals */

#define SIGNAL_NAME_MAX 128

/* "changed::level" -> name "changed", detail "level" (has_detail
 * false when there is no "::"). -1 when a part is too long. */
static int split_detail(const char *detailed_signal, char *name,
                        char *detail, bool *has_detail)
{
    const char *sep = strstr(detailed_signal, "::");
    size_t name_len = sep ? (size_t)(sep - detailed_signal)
                          : strlen(detailed_signal);
    if (name_len == 0 || name_len >= SIGNAL_NAME_MAX)
        return -1;
    memcpy(name, detailed_signal, name_len);
    name[name_len] = '\0';
    if (sep) {
        const char *d = sep + 2;
        size_t len = strlen(d);
        if (len >= SIGNAL_NAME_MAX)
            return -1;
        memcpy(detail, d, len + 1);
        *has_detail = true;
    } else {
        detail[0] = '\0';
        *has_detail = false;
    }
    return 0;
}

/* the GTK rule: a handler without a detail matches every emission
 * of the name; a handler with a detail matches that detail only */
static bool conn_matches(const conn *c, const char *name,
                         const char *detail, bool has_detail)
{
    if (strcmp(c->name, name) != 0)
        return false;
    if (!c->detail)
        return true;
    if (!has_detail)
        return false;
    return strcmp(c->detail, detail) == 0;
}

/* unlink and free the disconnected nodes; never mid-emission (the
 * emission loop walks the list) */
static void compact_conns(fdk_object_priv *p)
{
    if (p->emissions > 0)
        return;
    conn **link = &p->conns;
    p->conns_tail = NULL;
    while (*link) {
        conn *c = *link;
        if (!c->alive) {
            *link = c->next;
            free(c->name);
            free(c->detail);
            free(c);
        } else {
            p->conns_tail = c;
            link = &c->next;
        }
    }
}

uint64_t fdk_signal_connect(fdk_object *obj, const char *detailed_signal,
                            fdk_signal_fn fn, void *user)
{
    if (!obj || !detailed_signal || !fn) {
        fdk__set_error("fdk_signal_connect: bad argument");
        return 0;
    }
    char name[SIGNAL_NAME_MAX], detail[SIGNAL_NAME_MAX];
    bool has_detail;
    if (split_detail(detailed_signal, name, detail, &has_detail) != 0) {
        fdk__set_error("fdk_signal_connect: the signal name or detail "
                       "must be shorter than %d characters",
                       SIGNAL_NAME_MAX);
        return 0;
    }
    conn *c = calloc(1, sizeof(*c));
    if (!c) {
        fdk__set_error("fdk_signal_connect: out of memory");
        return 0;
    }
    c->name = strdup(name);
    if (!c->name) {
        free(c);
        fdk__set_error("fdk_signal_connect: out of memory");
        return 0;
    }
    c->detail = has_detail ? strdup(detail) : NULL;
    if (has_detail && !c->detail) {
        free(c->name);
        free(c);
        fdk__set_error("fdk_signal_connect: out of memory");
        return 0;
    }
    c->fn = fn;
    c->user = user;
    c->alive = true;

    fdk_object_priv *p = priv_of(obj);
    c->id = ++p->next_conn_id;
    c->seq = ++p->conn_counter;
    if (p->conns_tail)
        p->conns_tail->next = c;
    else
        p->conns = c;
    p->conns_tail = c;
    return c->id;
}

void fdk_signal_disconnect(fdk_object *obj, uint64_t id)
{
    if (!obj || id == 0)
        return;
    fdk_object_priv *p = priv_of(obj);
    for (conn *c = p->conns; c; c = c->next) {
        if (c->id == id) {
            c->alive = false;  /* unknown ids and double disconnects
                                * are no-ops */
            compact_conns(p);
            return;
        }
    }
}

int fdk_signal_handler_block(fdk_object *obj, uint64_t id)
{
    if (!obj || id == 0) {
        fdk__set_error("fdk_signal_handler_block: bad argument");
        return -1;
    }
    fdk_object_priv *p = priv_of(obj);
    for (conn *c = p->conns; c; c = c->next) {
        if (c->id == id && c->alive) {
            c->blocked++;
            return 0;
        }
    }
    fdk__set_error("fdk_signal_handler_block: no connection %llu",
                   (unsigned long long)id);
    return -1;
}

int fdk_signal_handler_unblock(fdk_object *obj, uint64_t id)
{
    if (!obj || id == 0) {
        fdk__set_error("fdk_signal_handler_unblock: bad argument");
        return -1;
    }
    fdk_object_priv *p = priv_of(obj);
    for (conn *c = p->conns; c; c = c->next) {
        if (c->id == id && c->alive) {
            if (c->blocked == 0) {
                fdk__set_error("fdk_signal_handler_unblock: "
                               "connection %llu is not blocked",
                               (unsigned long long)id);
                return -1;
            }
            c->blocked--;
            return 0;
        }
    }
    fdk__set_error("fdk_signal_handler_unblock: no connection %llu",
                   (unsigned long long)id);
    return -1;
}

bool fdk_signal_emit(fdk_object *obj, const char *detailed_signal,
                     void *event)
{
    if (!obj || !detailed_signal)
        return false;
    char name[SIGNAL_NAME_MAX], detail[SIGNAL_NAME_MAX];
    bool has_detail;
    if (split_detail(detailed_signal, name, detail, &has_detail) != 0) {
        fdk__set_error("fdk_signal_emit: the signal name or detail "
                       "must be shorter than %d characters",
                       SIGNAL_NAME_MAX);
        return false;
    }

    fdk_object_priv *p = priv_of(obj);
    fdk_object_ref(obj);  /* the emission guard: the sender outlives
                           * the emission even if a handler unrefs
                           * its last reference */
    p->emissions++;
    uint64_t at = p->conn_counter;  /* connections added during this
                                     * emission do not fire for it */

    bool delivered = false;
    for (conn *c = p->conns; c; c = c->next) {
        if (!c->alive || c->seq > at || c->blocked)
            continue;
        if (!conn_matches(c, name, detail, has_detail))
            continue;
        c->fn(obj, event, c->user);
        delivered = true;
    }

    p->emissions--;
    if (p->emissions == 0 && (p->flags & OF_DEFERRED)) {
        /* deferred disposal: the destruction sequence started inside
         * a handler and consumed the guard reference; the memory
         * stays until this, the last emission, ends. No unref: the
         * release owns the accounting. */
        finish_teardown(obj, p);
        return delivered;
    }
    fdk_object_unref(obj);  /* may run the destruction sequence now
                             * that every handler returned */
    return delivered;
}

bool fdk_signal_has_handler(fdk_object *obj, const char *detailed_signal)
{
    if (!obj || !detailed_signal)
        return false;
    char name[SIGNAL_NAME_MAX], detail[SIGNAL_NAME_MAX];
    bool has_detail;
    if (split_detail(detailed_signal, name, detail, &has_detail) != 0)
        return false;
    fdk_object_priv *p = priv_of(obj);
    for (conn *c = p->conns; c; c = c->next)
        if (c->alive && !c->blocked &&
            conn_matches(c, name, detail, has_detail))
            return true;
    return false;
}

int fdk_signal_n_handlers(fdk_object *obj)
{
    if (!obj)
        return 0;
    fdk_object_priv *p = priv_of(obj);
    int n = 0;
    for (conn *c = p->conns; c; c = c->next)
        if (c->alive)
            n++;
    return n;
}

/* ----------------------------------------------------------------- scope */

typedef struct scope_conn {
    fdk_weak *w;      /* the sender: NULL once it died */
    uint64_t id;      /* the per-object connection id */
    struct scope_conn *next;
} scope_conn;

struct fdk_signal_scope {
    scope_conn *head;
    int n;
};

fdk_signal_scope *fdk_signal_scope_new(void)
{
    return calloc(1, sizeof(fdk_signal_scope));
}

uint64_t fdk_signal_scope_connect(fdk_signal_scope *scope,
                                  fdk_object *obj,
                                  const char *detailed_signal,
                                  fdk_signal_fn fn, void *user)
{
    if (!scope)
        return 0;
    uint64_t id = fdk_signal_connect(obj, detailed_signal, fn, user);
    if (id == 0)
        return 0;
    scope_conn *sc = malloc(sizeof(*sc));
    if (!sc) {
        fdk_signal_disconnect(obj, id);
        fdk__set_error("fdk_signal_scope_connect: out of memory");
        return 0;
    }
    sc->w = fdk_weak_new(obj);
    if (!sc->w) {
        free(sc);
        fdk_signal_disconnect(obj, id);
        fdk__set_error("fdk_signal_scope_connect: out of memory");
        return 0;
    }
    sc->id = id;
    sc->next = scope->head;
    scope->head = sc;
    scope->n++;
    return id;
}

void fdk_signal_scope_destroy(fdk_signal_scope *scope)
{
    if (!scope)
        return;
    for (scope_conn *sc = scope->head; sc;) {
        scope_conn *next = sc->next;
        fdk_object *obj = fdk_weak_get(sc->w);
        if (obj)
            fdk_signal_disconnect(obj, sc->id);
        fdk_weak_destroy(sc->w);
        free(sc);
        sc = next;
    }
    free(scope);
}

void fdk_signal_scope_prune(fdk_signal_scope *scope)
{
    if (!scope)
        return;
    scope_conn **link = &scope->head;
    while (*link) {
        scope_conn *sc = *link;
        if (!fdk_weak_get(sc->w)) {  /* the sender died */
            *link = sc->next;
            fdk_weak_destroy(sc->w);
            free(sc);
            scope->n--;
        } else {
            link = &sc->next;
        }
    }
}

int fdk_signal_scope_n(fdk_signal_scope *scope)
{
    return scope ? scope->n : 0;
}
