/* object_internal.h — the object system's private state, shared by
 * object.c (registry, lifetimes, signals) and property.c (values,
 * properties, bindings). Nothing here is public ABI; it changes
 * freely with the library.
 */
#ifndef FDK_OBJECT_INTERNAL_H
#define FDK_OBJECT_INTERNAL_H

#include "fdk/fdk.h"

/* teardown/emission state flags (OF_*) */
enum {
    OF_DYING = 1u,         /* the destruction sequence started */
    OF_DEFERRED = 2u,      /* refs hit 0 mid-emission: the final
                            * free waits for the last emission */
    OF_WEAKS_CLEARED = 4u, /* weak handles report dead from here */
};

/* internal list nodes (definitions live in object.c) */
struct conn;
struct notify_node;
struct data_node;

typedef struct fdk_object_priv {
    _Atomic unsigned refs;  /* starts at 1; 0 only mid-destruction */
    unsigned flags;         /* OF_* */
    unsigned emissions;     /* signal emissions active on this object */
    fdk_object *parent;     /* the object that owns one reference */
    fdk_object **children;  /* the references this object owns */
    int n_children, cap_children;
    struct conn *conns;     /* singly-linked, append at the tail */
    struct conn *conns_tail;
    uint64_t next_conn_id;
    uint64_t conn_counter;  /* the seq source */
    struct notify_node *notifies;
    uint64_t next_notify_id;
    struct data_node *data;
    fdk_weak *weaks;        /* guarded by weak_lock (object.c) */

    /* properties (property.c): the chain-canonical slots, defaults
     * copied in fdk_object_new BEFORE the instance_init chain */
    fdk_value *props;       /* NULL when the type has none */
    /* grouped notifications: > 0 while "notify" emissions wait */
    unsigned freeze;
    int *notify_queue;      /* property indexes, first-change order */
    int n_queued, cap_queued;
} fdk_object_priv;

/* the priv starts right after the instance fields, rounded up so
 * its atomics and pointers stay aligned; one allocation with the
 * instance (see docs/abi.md §6.1) */
static inline fdk_object_priv *fdk__obj_priv(const fdk_object *obj)
{
    size_t off = obj->_class->instance_size;
    size_t align = _Alignof(fdk_object_priv);
    off = (off + align - 1) & ~(align - 1);
    return (fdk_object_priv *)((char *)obj + off);
}

/* the chain-canonical property table, shared by object.c (install,
 * defaults, queries) and property.c (get/set/notify). The order is
 * the documented one: root type first, install order within a
 * type. fdk__type_prop returns the library-owned descriptor. */
int fdk__type_prop_count(fdk_type_id type);
const fdk_property_info *fdk__type_prop(fdk_type_id type, int index);

#endif
