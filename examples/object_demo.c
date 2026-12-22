/* object_demo — Phase 1's object system as a runnable program,
 * headless (no window: the object layer is foundation, it works
 * before fdk_init and without any backend).
 *
 * Defines a Counter class with a "changed" signal, a LoudCounter
 * subclass overriding the virtual bump, a Representable interface
 * both implement, then exercises: typed instances, checked casts,
 * parent ownership (a document owning items), scoped connections,
 * weak handles, detail signals, block/unblock and the destruction
 * order. Run it and read the trace.
 */
#include "fdk/fdk.h"
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------- the app types */

typedef struct {
    fdk_object object;      /* must be the first member */
    int level;
} counter_obj;

typedef struct {
    void (*bump)(counter_obj *c, int by);
} counter_class;

typedef struct {
    const char *(*label)(fdk_object *obj);
} representable_iface;

static fdk_type_id counter_t, loud_t, representable_t;

static void counter_bump(counter_obj *c, int by) { c->level += by; }
static void loud_bump(counter_obj *c, int by) { c->level += by * 2; }

static const char *counter_label(fdk_object *obj)
{
    static char buf[32];
    snprintf(buf, sizeof(buf), "counter at %d",
             ((counter_obj *)obj)->level);
    return buf;
}

static const char *loud_label(fdk_object *obj)
{
    static char buf[32];
    snprintf(buf, sizeof(buf), "LOUD counter at %d",
             ((counter_obj *)obj)->level);
    return buf;
}

static void counter_class_init(void *class, void *user)
{
    (void)user;
    counter_class *cc = class;
    cc->bump = counter_bump;
}

static void loud_class_init(void *class, void *user)
{
    (void)user;
    counter_class *cc = class;
    cc->bump = loud_bump;
}

static void loud_instance_init(fdk_object *obj, void *class, void *user)
{
    (void)class; (void)user;
    ((counter_obj *)obj)->level = 100;  /* loud starts high */
}

static void counter_iface_init(fdk_type_id iface, void *vtable, void *user)
{
    (void)iface; (void)user;
    ((representable_iface *)vtable)->label = counter_label;
}

static void loud_iface_init(fdk_type_id iface, void *vtable, void *user)
{
    (void)iface; (void)user;
    ((representable_iface *)vtable)->label = loud_label;
}

static void counter_finalize(fdk_object *obj, void *class)
{
    (void)class;
    printf("  finalize: counter at %d\n", ((counter_obj *)obj)->level);
}

static void loud_finalize(fdk_object *obj, void *class)
{
    (void)class;
    printf("  finalize: LOUD counter at %d (the subclass hook runs "
           "first)\n", ((counter_obj *)obj)->level);
}

static void register_types(void)
{
    representable_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Representable",
        .parent = FDK_TYPE_INVALID,          /* an interface */
        .class_size = sizeof(representable_iface),
    });
    counter_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Counter",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(counter_obj),
        .class_size = sizeof(counter_class),
        .class_init = counter_class_init,
        .interface_init = counter_iface_init,
        .finalize = counter_finalize,
        .implements = (fdk_type_id[]){ representable_t },
        .n_implements = 1,
    });
    loud_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "LoudCounter",
        .parent = counter_t,
        .instance_size = sizeof(counter_obj),
        .class_size = sizeof(counter_class),
        .class_init = loud_class_init,
        .instance_init = loud_instance_init,
        .interface_init = loud_iface_init,
        .finalize = loud_finalize,
        .implements = (fdk_type_id[]){ representable_t },
        .n_implements = 1,
    });
}

/* ------------------------------------------------------------ callbacks */

static void on_changed(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    counter_obj *c = (counter_obj *)fdk_object_cast(sender, counter_t);
    printf("  signal: changed (level now %d)\n", c->level);
}

static void on_odd_only(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    counter_obj *c = (counter_obj *)sender;
    if (c->level % 2)
        printf("  signal: odd-level detail handler (%d)\n", c->level);
}

static int doc_items_left;

static void on_item_destroyed(fdk_object *dead, void *user)
{
    (void)dead; (void)user;
    doc_items_left--;
}

int main(void)
{
    register_types();
    printf("object system demo — the root type is \"%s\"\n",
           fdk_type_name(FDK_TYPE_OBJECT));

    /* --- typed instances, casts, virtual calls, interfaces ------ */
    fdk_object *doc = fdk_object_new(counter_t);
    fdk_object *loud = fdk_object_new(loud_t);
    counter_obj *c = (counter_obj *)fdk_object_cast(doc, counter_t);
    counter_obj *l = (counter_obj *)fdk_object_cast(loud, loud_t);
    printf("instances: counter=%d (zeroed allocation), loud=%d "
           "(the subclass instance_init)\n", c->level, l->level);
    printf("checked cast of the loud one to Counter: %s\n",
           fdk_object_cast(loud, counter_t) ? "accepted" : "refused");
    printf("checked cast of the counter to LoudCounter: %s\n",
           fdk_object_cast(doc, loud_t) ? "accepted" : "refused");

    counter_class *vt = fdk_object_class_data(loud, loud_t);
    vt->bump(l, 5);   /* the override: 5 counts double */
    printf("virtual bump through the subclass vtable: %d\n", l->level);

    representable_iface *rep = fdk_object_interface(loud,
                                                    representable_t);
    printf("interface vtable (most-derived wins): \"%s\"\n",
           rep->label(loud));
    rep = fdk_object_interface(doc, representable_t);
    printf("                                   (the base): \"%s\"\n",
           rep->label(doc));

    /* --- signals, details, blocking ------------------------------ */
    printf("signals:\n");
    fdk_signal_connect(doc, "changed", on_changed, NULL);
    fdk_signal_connect(doc, "changed::odd", on_odd_only, NULL);
    c->level = 40;
    fdk_signal_emit(doc, "changed", NULL);
    counter_class *base_vt = fdk_object_class_data(doc, counter_t);
    base_vt->bump(c, 1);   /* 41 */
    fdk_signal_emit(doc, "changed::odd", NULL);  /* with detail */
    uint64_t id = fdk_signal_connect(doc, "changed", on_changed, NULL);
    fdk_signal_handler_block(doc, id);
    printf("  (with one handler blocked:)\n");
    fdk_signal_emit(doc, "changed", NULL);
    fdk_signal_handler_unblock(doc, id);

    /* --- parent ownership: the document owns its items ----------- */
    printf("parent ownership:\n");
    fdk_object *item_a = fdk_object_new(counter_t);
    fdk_object *item_b = fdk_object_new(counter_t);
    ((counter_obj *)item_b)->level = 7;
    fdk_object_set_parent(item_a, doc);   /* the parent owns a ref */
    fdk_object_set_parent(item_b, doc);
    fdk_object_set_parent(loud, doc);
    fdk_object_unref(item_a);             /* hand the refs over */
    fdk_object_unref(item_b);
    fdk_object_unref(loud);
    printf("  the document now owns %d items\n",
           fdk_object_n_children(doc));
    fdk_object_add_destroy_notify(item_a, on_item_destroyed, NULL);
    doc_items_left = 1;

    /* --- scoped connections -------------------------------------- */
    fdk_signal_scope *scope = fdk_signal_scope_new();
    fdk_signal_scope_connect(scope, item_b, "changed", on_changed, NULL);
    printf("scoped connection: the scope tracks %d\n",
           fdk_signal_scope_n(scope));
    printf("  emit through the scope-connected handler:\n");
    fdk_signal_emit(item_b, "changed", NULL);

    /* --- weak handles -------------------------------------------- */
    fdk_weak *weak = fdk_weak_new(doc);
    printf("weak handle before close: %s\n",
           fdk_weak_get(weak) ? "alive" : "dead");

    /* --- the destruction order ----------------------------------- */
    printf("closing the document (the children finalize first):\n");
    fdk_object_unref(doc);
    printf("after close: weak handle %s, scope still tracks %d "
           "(its sender died; prune or destroy cleans up), item "
           "notifications left: %d\n",
           fdk_weak_get(weak) ? "alive" : "dead",
           fdk_signal_scope_n(scope), doc_items_left);
    fdk_signal_scope_destroy(scope);
    fdk_weak_destroy(weak);
    printf("done — the object system is foundation: no fdk_init, "
           "no backend, no window.\n");
    return 0;
}
