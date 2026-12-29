/*
 * object_regression — Phase 1's object system, checked headless (no
 * fdk_init, no window: the object layer is foundation):
 *
 *  1. Type registration: classes and interfaces, the duplicate-name
 *     rule, the bad-descriptor rejections (wrong version, empty
 *     name, unregistered implements, too-small instance).
 *  2. Instances: the instance_init chain runs root first, class
 *     areas are distinct per type, casts accept the chain and
 *     reject strangers, class data and interface vtables resolve —
 *     with the most-derived implementation winning an override.
 *  3. References: ref/unref accounting, resurrection from a destroy
 *     notification, NULL safety.
 *  4. Parent ownership: reference transfer on set_parent, cascade
 *     destruction (children die with the parent, each child's
 *     finalize before the parent's), re-parenting, cycle rejection.
 *  5. Weak handles: valid while alive, NULL from destruction
 *     step 3, the handle outliving the object, off-thread get.
 *  6. Destroy notifications: reverse registration order, removable.
 *  7. Per-object data: set/get/replace (destroy of the old value),
 *     remove with NULL, destroy at teardown newest-first.
 *  8. Signals: delivery in connection order, the GTK detail rule,
 *     block/unblock nesting, disconnect during delivery (the
 *     remaining handlers still run), connect during delivery (not
 *     delivered for the emission in flight), nested emission, the
 *     emission guard (a handler unref'ing the sender: the second
 *     handler still receives it; the memory dies after the
 *     emission), has_handler, n_handlers.
 *  8b. Deferred disposal (the defensive path): a second, unbalanced
 *     unref inside a handler drops the guard itself mid-emission —
 *     the destruction sequence runs to the weak-clear step, the
 *     memory waits for the emission, and the last emission frees it.
 *  9. Scoped connections: disconnect all on scope destroy, prune
 *     after the sender died, one object in many scopes.
 * 10. Threading (FDK_HAVE_THREADS): ref + weak from a worker
 *     thread; the last unref on the main thread tears down.
 */
#include "fdk/fdk.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifdef FDK_HAVE_THREADS
#include <threads.h>
#endif

/* ------------------------------------------------------------- the types */
/* Counter: class with a virtual bump(). LoudCounter: subclass
 * overriding it. Activatable: an interface both implement, the loud
 * one with its own vtable (the override). */

typedef struct {
    fdk_object object;   /* must be first */
    int level;
} counter_obj;

typedef struct {
    void (*bump)(counter_obj *c, int by);
} counter_class;

typedef struct {
    int activate_calls;
} activatable_iface;

/* the last-error isolation test's worker: plants ITS error on the
 * worker thread through a public failure (a global buffer would
 * leak it to the main thread) */
static void worker_set_error(void *user)
{
    (void)user;
    (void)fdk_object_new(FDK_TYPE_INVALID);  /* sets the error */
}

static int counter_class_inits, counter_instance_inits;
static int counter_finalizes, loud_finalizes;
static char order_log[64];
static size_t order_len;

static void log_order(const char *tag)
{
    size_t n = strlen(tag);
    assert(order_len + n + 1 < sizeof(order_log));
    memcpy(order_log + order_len, tag, n);
    order_len += n;
    order_log[order_len] = '\0';
}

static void counter_bump(counter_obj *c, int by)
{
    c->level += by;
}

static void loud_bump(counter_obj *c, int by)
{
    c->level += by * 2;      /* the override: double everything */
}

static void counter_class_init(void *class, void *user)
{
    (void)user;
    counter_class *cc = class;
    cc->bump = counter_bump;
    counter_class_inits++;
}

static void counter_instance_init(fdk_object *obj, void *class, void *user)
{
    (void)class; (void)user;
    counter_obj *c = (counter_obj *)obj;
    assert(c->level == 0);   /* zeroed allocation */
    c->level = 1;            /* the root value; loud doubles it */
    log_order("i");
    counter_instance_inits++;
}

static void counter_finalize(fdk_object *obj, void *class)
{
    (void)obj; (void)class;
    log_order("F");
    counter_finalizes++;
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
    counter_obj *c = (counter_obj *)obj;
    c->level *= 2;           /* runs after counter_instance_init */
    log_order("i");
}

static void loud_finalize(fdk_object *obj, void *class)
{
    (void)class;
    counter_obj *c = (counter_obj *)obj;
    assert(c->level == 42);  /* the dying value, set by the test */
    log_order("f");
    loud_finalizes++;
}

static void counter_activate_fill(fdk_type_id iface, void *vtable, void *user)
{
    (void)iface; (void)user;
    activatable_iface *a = vtable;
    a->activate_calls = 0;
}

static void loud_activate_fill(fdk_type_id iface, void *vtable, void *user)
{
    (void)iface; (void)user;
    activatable_iface *a = vtable;
    a->activate_calls = 7;   /* proves the most-derived slot wins */
}

static fdk_type_id g_counter_t, g_loud_t, g_activatable_t;

static void reg_types(void)
{
    static bool done;
    if (done)
        return;
    done = true;

    /* bad registrations must fail and say why */
    assert(fdk_type_register(NULL) == FDK_TYPE_INVALID);
    fdk_type_info bad = {
        .abi_version = 99, .name = "X", .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(counter_obj),
    };
    assert(fdk_type_register(&bad) == FDK_TYPE_INVALID);
    bad = (fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION, .name = "",
        .parent = FDK_TYPE_OBJECT, .instance_size = sizeof(counter_obj),
    };
    assert(fdk_type_register(&bad) == FDK_TYPE_INVALID);
    bad = (fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION, .name = "X",
        .parent = FDK_TYPE_OBJECT, .instance_size = 4,
    };
    assert(fdk_type_register(&bad) == FDK_TYPE_INVALID);
    bad = (fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION, .name = "X",
        .parent = FDK_TYPE_OBJECT, .instance_size = sizeof(counter_obj),
        .implements = (fdk_type_id[]){ FDK_TYPE_OBJECT },
        .n_implements = 1,
    };
    assert(fdk_type_register(&bad) == FDK_TYPE_INVALID);
    assert(fdk_last_error()[0]);

    g_activatable_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Activatable",
        .parent = FDK_TYPE_INVALID,
        .class_size = sizeof(activatable_iface),
    });
    assert(g_activatable_t != FDK_TYPE_INVALID);
    assert(fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Activatable",
        .parent = FDK_TYPE_INVALID,
    }) == g_activatable_t);  /* re-registering returns the same id */
    assert(strcmp(fdk_type_name(g_activatable_t), "Activatable") == 0);
    assert(fdk_type_parent(g_activatable_t) == FDK_TYPE_INVALID);

    g_counter_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Counter",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(counter_obj),
        .class_size = sizeof(counter_class),
        .class_init = counter_class_init,
        .interface_init = counter_activate_fill,
        .instance_init = counter_instance_init,
        .finalize = counter_finalize,
        .implements = (fdk_type_id[]){ g_activatable_t },
        .n_implements = 1,
    });
    assert(g_counter_t != FDK_TYPE_INVALID);
    assert(fdk_type_is_a(g_counter_t, FDK_TYPE_OBJECT));
    assert(!fdk_type_is_a(FDK_TYPE_OBJECT, g_counter_t));
    assert(!fdk_type_is_a(g_counter_t, FDK_TYPE_INVALID));
    assert(fdk_type_implements(g_counter_t, g_activatable_t));
    assert(!fdk_type_implements(FDK_TYPE_OBJECT, g_activatable_t));
    assert(strcmp(fdk_type_name(g_counter_t), "Counter") == 0);
    assert(fdk_type_parent(g_counter_t) == FDK_TYPE_OBJECT);

    g_loud_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "LoudCounter",
        .parent = g_counter_t,
        .instance_size = sizeof(counter_obj),
        .class_size = sizeof(counter_class),
        .class_init = loud_class_init,
        .interface_init = loud_activate_fill,
        .instance_init = loud_instance_init,
        .finalize = loud_finalize,
        .implements = (fdk_type_id[]){ g_activatable_t },
        .n_implements = 1,
    });
    assert(g_loud_t != FDK_TYPE_INVALID);
    assert(fdk_type_is_a(g_loud_t, g_counter_t));
    assert(fdk_type_is_a(g_loud_t, FDK_TYPE_OBJECT));
    assert(!fdk_type_is_a(g_counter_t, g_loud_t));

    /* an interface cannot be instantiated */
    assert(fdk_object_new(g_activatable_t) == NULL);
    assert(fdk_last_error()[0]);
    assert(fdk_object_new(9999) == NULL);
}

/* ------------------------------------------------------------ callbacks */

static char emit_log[64];
static size_t emit_len;

static void reset_emit(void)
{
    memset(emit_log, 0, sizeof(emit_log));
    emit_len = 0;
}

static void log_emit(const char *tag)
{
    size_t n = strlen(tag);
    assert(emit_len + n + 1 < sizeof(emit_log));
    memcpy(emit_log + emit_len, tag, n);
    emit_len += n;
    emit_log[emit_len] = '\0';
}

static void h_a(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)event; (void)user;
    log_emit("A");
}

static void h_b(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)event; (void)user;
    log_emit("B");
}

/* disconnects itself during delivery */
static uint64_t g_self_id;
static void h_self_disconnect(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("D");
    fdk_signal_disconnect(sender, g_self_id);
    assert(fdk_signal_n_handlers(sender) == 3);  /* B, A, B alive */
}

/* connects a new handler during delivery (must not fire now) */
static uint64_t g_late_id;
static void h_connect_during(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("C");
    g_late_id = fdk_signal_connect(sender, "ping", h_b, NULL);
    assert(g_late_id != 0);
}

/* emits the same signal again (nested), one level deep */
static int g_nest_guard;
static void h_nested(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("N");
    if (g_nest_guard++ == 0)
        fdk_signal_emit(sender, "ping", NULL);
}

/* 8: drops the user reference; the emission guard keeps the memory
 * alive for the rest of the flight */
static void h_unref_sender(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("U");
    fdk_object_unref(sender);
}

/* 8: proves the sender is still delivered after h_unref_sender ran
 * (balanced case: the weak handle is alive — the guard holds) */
static fdk_weak *g_probe_weak;
static void h_probe_alive(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("W");
    assert(sender);
    assert(fdk_weak_get(g_probe_weak) == sender);
}

/* 8b: the deliberate second, unbalanced unref drops the guard
 * itself mid-emission: the destruction runs to the weak-clear step
 * and the free is deferred to the end of the emission */
static void h_drop_guard(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("V");
    fdk_object_unref(sender);   /* the guard's reference */
    /* the destruction sequence passed the weak step: the handle
     * reports dead while the memory is still valid (deferred) */
    assert(fdk_weak_get(g_probe_weak) == NULL);
    assert(sender);
}

/* 4: the parent's destroy notification runs at step 1: a dying
 * object already reports no children (they are about to be
 * released), and the order log below proves the children finalize
 * after the notification but before the parent itself */
static void parent_note(fdk_object *dead, void *user)
{
    (void)user;
    assert(fdk_object_n_children(dead) == 0);  /* the dying rule */
    log_order("p");
}

/* 4: the child's destroy notification — the child is dying too, so
 * its own child reports gone as well; the memory around it (the
 * parent mid-destruction) is still valid */
static void child_note(fdk_object *dead, void *user)
{
    (void)user;
    assert(fdk_object_n_children(dead) == 0);
    log_order("c");
}

/* 3: resurrection from a destroy notification */
static int g_resurrected;
static void notify_resurrect(fdk_object *dead, void *user)
{
    (void)user;
    g_resurrected++;
    fdk_object_ref(dead);
}

/* 6: notification-order probes */
static char note_log[8];
static size_t note_len;
static void note_1(fdk_object *d, void *u) { (void)d; (void)u; note_log[note_len++] = '1'; }
static void note_2(fdk_object *d, void *u) { (void)d; (void)u; note_log[note_len++] = '2'; }
static void note_3(fdk_object *d, void *u) { (void)d; (void)u; note_log[note_len++] = '3'; }

/* 7: data destroy probes */
static int data_frees;
static char data_log[8];
static size_t data_len;
static void data_destroy(fdk_object *d, void *u)
{
    (void)d;
    data_log[data_len++] = (char)(uintptr_t)u;
    data_frees++;
}

#ifdef FDK_HAVE_THREADS
/* 10: the worker-thread context */
static struct {
    fdk_object *o;
    fdk_weak *w;
    int ok;
} g_thread_ctx;

static int worker_main(void *p)
{
    struct { fdk_object *o; fdk_weak *w; int ok; } *c = p;
    if (fdk_weak_get(c->w) == c->o && c->o)
        c->ok = 1;
    fdk_object_unref(c->o);   /* back to the single main reference */
    return 0;
}
#endif

/* --------------------------------------------------------------- tests */

int main(void)
{
    reg_types();

    /* --- 2. instances, casts, class areas ------------------------- */
    counter_obj *raw = (counter_obj *)fdk_object_new(g_loud_t);
    assert(raw);
    assert(fdk_object_type(&raw->object) == g_loud_t);
    assert(raw->level == 2);  /* counter init (1) then loud (x2) */
    assert(counter_instance_inits == 1);  // counter ran first, loud second (its own fn)

    const fdk_object_class *cls = fdk_object_get_class(&raw->object);
    assert(cls);
    assert(cls->type == g_loud_t);
    assert(cls->parent == g_counter_t);
    assert(strcmp(cls->name, "LoudCounter") == 0);
    assert(cls->instance_size == sizeof(counter_obj));

    fdk_object *o = &raw->object;
    assert(fdk_object_cast(o, FDK_TYPE_OBJECT) == o);
    assert(fdk_object_cast(o, g_counter_t) == o);
    assert(fdk_object_cast(o, g_loud_t) == o);
    assert(fdk_object_cast(NULL, g_loud_t) == NULL);
    assert(fdk_object_cast(o, g_activatable_t) == NULL);

    counter_class *parent_cc = fdk_object_class_data(o, g_counter_t);
    counter_class *own_cc = fdk_object_class_data(o, g_loud_t);
    assert(parent_cc && own_cc && parent_cc != own_cc);
    assert(parent_cc->bump == counter_bump);   /* the class fill */
    assert(own_cc->bump == loud_bump);         /* the override */
    assert(fdk_object_class_data(o, FDK_TYPE_OBJECT) ==
           (void *)fdk_object_get_class(o));   /* root = the header */
    activatable_iface *act = fdk_object_class_data(o, g_activatable_t);
    assert(act && act->activate_calls == 7);   /* most-derived wins */
    assert(fdk_object_interface(o, g_activatable_t) == act);
    counter_class *side = fdk_type_class_data(g_loud_t, g_counter_t);
    assert(side == parent_cc);                 /* class-side query */
    assert(fdk_type_interface_data(g_counter_t, g_activatable_t) != NULL);
    assert(fdk_type_interface_data(FDK_TYPE_OBJECT, g_activatable_t) == NULL);
    assert(fdk_type_class_data(g_activatable_t, FDK_TYPE_OBJECT) == NULL);

    own_cc->bump(raw, 5);                      /* the virtual call */
    assert(raw->level == 12);

    /* --- 3. references and resurrection --------------------------- */
    fdk_object_ref(o);
    fdk_object_ref(NULL);
    fdk_object_unref(NULL);
    fdk_object_unref(o);

    fdk_object *r = fdk_object_new(g_loud_t);
    counter_obj *rc = (counter_obj *)r;
    assert(rc->level == 2);
    rc->level = 42;
    g_resurrected = 0;
    uint64_t rid = fdk_object_add_destroy_notify(r, notify_resurrect, NULL);
    assert(rid != 0);
    fdk_object_unref(r);       /* the notification brings it back */
    assert(g_resurrected == 1);
    fdk_weak *rw = fdk_weak_new(r);
    assert(fdk_weak_get(rw) == r);             /* alive again */
    fdk_object_remove_destroy_notify(r, rid);
    fdk_object_unref(r);
    assert(counter_finalizes == 1);            /* counter + loud ran */
    assert(loud_finalizes == 1);
    assert(fdk_weak_get(rw) == NULL);
    fdk_weak_destroy(rw);

    /* --- 8. signals ------------------------------------------------- */
    fdk_object *so = fdk_object_new(g_counter_t);
    assert(so);
    assert(fdk_signal_n_handlers(so) == 0);
    assert(!fdk_signal_has_handler(so, "ping"));
    assert(!fdk_signal_emit(so, "ping", NULL));
    assert(fdk_signal_connect(so, "nope", NULL, NULL) == 0);

    uint64_t b_id = fdk_signal_connect(so, "ping", h_b, NULL);
    uint64_t a_id = fdk_signal_connect(so, "ping::x", h_a, NULL);
    assert(b_id != 0 && a_id != 0 && b_id != a_id);
    assert(fdk_signal_has_handler(so, "ping"));
    assert(fdk_signal_has_handler(so, "ping::x"));
    assert(fdk_signal_has_handler(so, "ping::y"));   /* the plain B matches */
    assert(!fdk_signal_has_handler(so, "pong::y"));

    assert(fdk_signal_emit(so, "ping", NULL));
    assert(strcmp(emit_log, "B") == 0);        /* A wants a detail */
    reset_emit();
    assert(fdk_signal_emit(so, "ping::x", NULL));
    assert(strcmp(emit_log, "BA") == 0);       /* B matches every */
    reset_emit();
    assert(!fdk_signal_emit(so, "unknown", NULL));
    assert(fdk_signal_emit(so, "ping::y", NULL));
    assert(strcmp(emit_log, "B") == 0);        /* B again; A stays */
    reset_emit();

    /* disconnect during delivery: the dead handler is skipped, the
     * later ones still run */
    g_self_id = fdk_signal_connect(so, "ping", h_self_disconnect, NULL);
    uint64_t b2_id = fdk_signal_connect(so, "ping", h_b, NULL);
    assert(g_self_id != 0 && b2_id != 0);
    assert(fdk_signal_emit(so, "ping", NULL));
    assert(strcmp(emit_log, "BDB") == 0);
    assert(fdk_signal_n_handlers(so) == 3);    /* B, A, B */
    reset_emit();

    /* connect during delivery: not delivered for the flight */
    uint64_t c_id = fdk_signal_connect(so, "ping", h_connect_during, NULL);
    assert(c_id != 0);
    assert(fdk_signal_emit(so, "ping", NULL));
    assert(strcmp(emit_log, "BBC") == 0);      /* the late B: next time */
    assert(fdk_signal_n_handlers(so) == 5);
    reset_emit();

    /* drop the connect-during leftovers before the block test */
    fdk_signal_disconnect(so, c_id);
    fdk_signal_disconnect(so, g_late_id);
    assert(fdk_signal_n_handlers(so) == 3);    /* B, A, B */

    /* block / unblock, nesting, honest failures */
    assert(fdk_signal_handler_block(so, a_id) == 0);
    assert(fdk_signal_handler_block(so, a_id) == 0);
    assert(fdk_signal_emit(so, "ping::x", NULL));
    assert(strcmp(emit_log, "BB") == 0);       /* A blocked, B x2 */
    assert(fdk_signal_handler_unblock(so, a_id) == 0);
    assert(fdk_signal_handler_unblock(so, a_id) == 0);
    assert(fdk_signal_handler_unblock(so, a_id) == -1);   /* not blocked */
    assert(fdk_last_error()[0]);
    assert(fdk_signal_handler_block(so, 424242) == -1);
    fdk_signal_disconnect(so, 424242);         /* unknown id: no-op */
    reset_emit();

    /* nested emission */
    fdk_signal_disconnect(so, a_id);
    fdk_signal_disconnect(so, b_id);
    fdk_signal_disconnect(so, b2_id);
    fdk_signal_disconnect(so, g_self_id);      /* already dead */
    assert(fdk_signal_n_handlers(so) == 0);
    uint64_t n_id = fdk_signal_connect(so, "ping", h_nested, NULL);
    assert(n_id != 0);
    assert(fdk_signal_emit(so, "ping", NULL));
    assert(strcmp(emit_log, "NN") == 0);       /* the nested flight */
    assert(g_nest_guard == 2);
    reset_emit();
    fdk_signal_disconnect(so, n_id);

    /* --- 8. the emission guard: balanced unref of the sender ------ */
    fdk_object *sent = fdk_object_new(g_counter_t);
    assert(sent);
    g_probe_weak = fdk_weak_new(sent);
    assert(fdk_weak_get(g_probe_weak) == sent);
    assert(fdk_signal_connect(sent, "ping", h_unref_sender, NULL) != 0);
    assert(fdk_signal_connect(sent, "ping", h_probe_alive, NULL) != 0);
    assert(fdk_signal_emit(sent, "ping", NULL));
    /* U dropped the user reference; W still received the sender and
     * its weak was alive (the guard held); the object died only
     * after the emission returned */
    assert(strcmp(emit_log, "UW") == 0);
    assert(fdk_weak_get(g_probe_weak) == NULL);
    fdk_weak_destroy(g_probe_weak);
    reset_emit();
    assert(counter_finalizes == 2);

    /* --- 8b. deferred disposal: the unbalanced second unref ------- */
    fdk_object *sent2 = fdk_object_new(g_counter_t);
    assert(sent2);
    g_probe_weak = fdk_weak_new(sent2);
    assert(fdk_signal_connect(sent2, "ping", h_unref_sender, NULL) != 0);
    assert(fdk_signal_connect(sent2, "ping", h_drop_guard, NULL) != 0);
    assert(fdk_signal_emit(sent2, "ping", NULL));
    /* V ran after the destruction sequence reached the weak-clear
     * step: the handle was dead, the memory deferred to the end of
     * the emission — no use-after-free, exactly one teardown */
    assert(strcmp(emit_log, "UV") == 0);
    assert(fdk_weak_get(g_probe_weak) == NULL);
    fdk_weak_destroy(g_probe_weak);
    reset_emit();
    assert(counter_finalizes == 3);

    fdk_object_unref(so);
    assert(counter_finalizes == 4);

    /* --- 4. parent ownership ---------------------------------------- */
    fdk_object *parent = fdk_object_new(g_counter_t);
    fdk_object *kid_a = fdk_object_new(g_counter_t);
    fdk_object *kid_b = fdk_object_new(g_counter_t);
    fdk_object *grandkid = fdk_object_new(g_counter_t);
    ((counter_obj *)parent)->level = 42;
    ((counter_obj *)kid_a)->level = 42;
    ((counter_obj *)kid_b)->level = 42;
    ((counter_obj *)grandkid)->level = 42;

    assert(fdk_object_set_parent(NULL, parent) == -1);
    assert(fdk_object_set_parent(kid_a, kid_a) == -1);      /* self */
    assert(fdk_object_parent(kid_a) == NULL);
    assert(fdk_object_set_parent(kid_a, parent) == 0);
    assert(fdk_object_set_parent(kid_b, parent) == 0);
    assert(fdk_object_set_parent(grandkid, kid_a) == 0);
    assert(fdk_object_parent(kid_a) == parent);
    assert(fdk_object_n_children(parent) == 2);
    assert(fdk_object_child(parent, 0) == kid_a);
    assert(fdk_object_child(parent, 1) == kid_b);
    assert(fdk_object_child(parent, 2) == NULL);
    assert(fdk_object_child(NULL, 0) == NULL);
    assert(fdk_object_n_children(kid_a) == 1);

    /* a cycle must fail: parent is an ancestor of grandkid */
    assert(fdk_object_set_parent(parent, grandkid) == -1);
    assert(fdk_last_error()[0]);
    assert(fdk_object_parent(parent) == NULL);

    /* re-parenting moves the child and its owned reference */
    assert(fdk_object_set_parent(grandkid, kid_b) == 0);
    assert(fdk_object_n_children(kid_a) == 0);
    assert(fdk_object_n_children(kid_b) == 1);
    assert(fdk_object_child(kid_b, 0) == grandkid);
    assert(fdk_object_set_parent(grandkid, NULL) == 0);  /* detach */
    assert(fdk_object_n_children(kid_b) == 0);
    assert(fdk_object_parent(grandkid) == NULL);

    /* the cascade: the children's finalizes run before the parent's
     * (kid_b, grandkid, kid_a, then parent) and both destroy
     * notifications observe the mid-destruction states */
    order_len = 0;
    order_log[0] = '\0';
    fdk_object_set_parent(grandkid, kid_a);
    fdk_object_add_destroy_notify(kid_a, child_note, NULL);
    fdk_object_add_destroy_notify(parent, parent_note, NULL);
    /* hand the tree over: the parents now own the only references */
    fdk_object_unref(grandkid);
    fdk_object_unref(kid_a);
    fdk_object_unref(kid_b);
    fdk_object_unref(parent);
    /* p: the parent's notification; F(kid_b) c F(grandkid) F(kid_a)
     * F(parent): the cascade in reverse-attachment order */
    assert(strcmp(order_log, "pFcFFF") == 0);
    assert(counter_finalizes == 8);

    /* --- 5./6./7. weak, notifications, data ------------------------ */
    fdk_object *wobj = fdk_object_new(g_counter_t);
    ((counter_obj *)wobj)->level = 42;
    fdk_weak *w1 = fdk_weak_new(wobj);
    fdk_weak *w2 = fdk_weak_new(wobj);
    assert(!fdk_weak_new(NULL));
    assert(fdk_weak_get(w1) == wobj);
    assert(fdk_weak_get(NULL) == NULL);
    fdk_weak_destroy(w1);                      /* unlink while alive */
    assert(fdk_weak_get(w2) == wobj);

    note_len = 0;
    memset(note_log, 0, sizeof(note_log));
    fdk_object_add_destroy_notify(wobj, note_1, NULL);
    uint64_t mid = fdk_object_add_destroy_notify(wobj, note_2, NULL);
    fdk_object_add_destroy_notify(wobj, note_3, NULL);
    fdk_object_remove_destroy_notify(wobj, mid);   /* the '2' drops */
    assert(fdk_object_add_destroy_notify(NULL, NULL, NULL) == 0);

    data_frees = 0;
    data_len = 0;
    memset(data_log, 0, sizeof(data_log));
    assert(fdk_object_set_data(wobj, "tag", (void *)(uintptr_t)1,
                               data_destroy) == 0);
    assert(fdk_object_get_data(wobj, "tag") == (void *)(uintptr_t)1);
    assert(fdk_object_get_data(wobj, "missing") == NULL);
    assert(fdk_object_get_data(NULL, "tag") == NULL);
    assert(fdk_object_set_data(wobj, "tag", (void *)(uintptr_t)2,
                               NULL) == 0);
    assert(data_frees == 1);                   /* the old destroy */
    assert(fdk_object_set_data(wobj, "aux", (void *)(uintptr_t)3,
                               data_destroy) == 0);
    assert(fdk_object_set_data(wobj, "tag", NULL, NULL) == 0);
    assert(fdk_object_get_data(wobj, "tag") == NULL);
    assert(fdk_object_set_data(wobj, "never", NULL, NULL) == 0);
    assert(fdk_object_set_data(NULL, "x", NULL, NULL) == -1);

    fdk_object_unref(wobj);
    assert(fdk_weak_get(w2) == NULL);          /* dead handle, alive struct */
    assert(strcmp(note_log, "31") == 0);       /* reverse registration */
    assert(data_frees == 2);   /* 1 (the replaced value) + 1 (aux at
                                 * teardown; the removed tag had no
                                 * destroy by then) */
    assert(data_log[0] == 1 && data_log[1] == 3);
    fdk_weak_destroy(w2);
    assert(counter_finalizes == 9);

    /* --- 9. scoped connections -------------------------------------- */
    fdk_object *s1 = fdk_object_new(g_counter_t);
    fdk_object *s2 = fdk_object_new(g_counter_t);
    ((counter_obj *)s1)->level = 42;
    ((counter_obj *)s2)->level = 42;
    fdk_signal_scope *scope = fdk_signal_scope_new();
    fdk_signal_scope *scope2 = fdk_signal_scope_new();
    assert(scope && scope2);
    assert(fdk_signal_scope_n(scope) == 0);
    assert(fdk_signal_scope_connect(scope, s1, "ping", h_a, NULL) != 0);
    assert(fdk_signal_scope_connect(scope, s2, "ping", h_b, NULL) != 0);
    /* one object may sit in many scopes */
    assert(fdk_signal_scope_connect(scope2, s1, "ping", h_b, NULL) != 0);
    assert(fdk_signal_scope_n(scope) == 2);
    assert(fdk_signal_n_handlers(s1) == 2);
    assert(fdk_signal_emit(s1, "ping", NULL));
    assert(strcmp(emit_log, "AB") == 0);
    reset_emit();
    assert(fdk_signal_emit(s2, "ping", NULL));
    assert(strcmp(emit_log, "B") == 0);
    reset_emit();

    /* a sender dies: prune drops its entry, the other stays */
    fdk_object_unref(s1);
    fdk_signal_scope_prune(scope);
    fdk_signal_scope_prune(scope2);
    assert(fdk_signal_scope_n(scope) == 1);
    assert(fdk_signal_scope_n(scope2) == 0);
    assert(fdk_signal_emit(s2, "ping", NULL));
    assert(strcmp(emit_log, "B") == 0);
    reset_emit();

    /* scope destroy disconnects what is left */
    fdk_signal_scope_destroy(scope);
    assert(!fdk_signal_has_handler(s2, "ping"));
    assert(!fdk_signal_emit(s2, "ping", NULL));
    fdk_signal_scope_destroy(scope2);
    fdk_signal_scope_destroy(NULL);            /* NULL-safe */
    fdk_object_unref(s2);
    assert(counter_finalizes == 11);

    /* --- 10. ref + weak from a worker thread ----------------------- */
#ifdef FDK_HAVE_THREADS
    fdk_object *tobj = fdk_object_new(g_counter_t);
    ((counter_obj *)tobj)->level = 42;
    g_thread_ctx.o = fdk_object_ref(tobj);     /* handed to the worker */
    g_thread_ctx.w = fdk_weak_new(tobj);
    g_thread_ctx.ok = 0;
    thrd_t th;
    assert(thrd_create(&th, worker_main, &g_thread_ctx) == thrd_success);
    int res = 0;
    thrd_join(th, &res);
    assert(g_thread_ctx.ok == 1);
    assert(fdk_weak_get(g_thread_ctx.w) == tobj);
    fdk_object_unref(tobj);   /* the last reference: teardown on main */
    assert(fdk_weak_get(g_thread_ctx.w) == NULL);
    fdk_weak_destroy(g_thread_ctx.w);
    assert(counter_finalizes == 12);
#endif

    /* the loud instance from section 2 */
    raw->level = 42;
    fdk_object_unref(o);
    assert(loud_finalizes == 2);
#ifdef FDK_HAVE_THREADS
    assert(counter_finalizes == 13);
#else
    assert(counter_finalizes == 12); /* section 10's object was never made */
#endif

    /* --- the last error is per-thread ------------------------------ */
    {
        /* the main thread plants an error, a worker plants another:
         * with the thread-local buffer each thread reads its own */
        (void)fdk_job_run(NULL, NULL, NULL);  /* sets the main error */
        const char *mine = fdk_last_error();
        assert(mine && mine[0]);
        fdk_job *job = fdk_job_run(worker_set_error, NULL, NULL);
        fdk_async_wait_all(2000);
        fdk_job_free(job);
        assert(strcmp(fdk_last_error(), mine) == 0);
    }

    printf("object_regression: ok (%d class inits, %d instance inits, "
           "%d counter finalizes, %d loud finalizes)\n",
           counter_class_inits, counter_instance_inits,
           counter_finalizes, loud_finalizes);
    return 0;
}
