/*
 * property_regression — Phase 1's value/property/binding layer,
 * checked headless (no fdk_init, no window):
 *
 *  1. Values: clear/copy (deep for strings, re-referenced objects),
 *     equality semantics, typed setters (NULL string/object = NONE),
 *     raw getters with type-mismatch defaults, the conversions and
 *     the as_string/parse round trip (plus every parse failure).
 *  2. Properties: install validation (version, name, type, flags,
 *     default mismatch, duplicates, after-instance refusal
 *     including through subtypes), canonical order root-first,
 *     per-instance defaults, set/get with flag and type
 *     enforcement, validate clamping, equal-write no-ops, "notify"
 *     with the detail syntax and the event payload.
 *  3. Grouped notifications: freeze/thaw nesting, dedupe (one
 *     notify per changed property, final value), honest unbalanced
 *     thaw, and a handler that writes another property during a
 *     notification.
 *  4. The teardown reentrancy fixes: a destroy notification that
 *     removes a later one (it must not fire), one that adds a new
 *     one (it must not fire either), and a data destroy callback
 *     that sets data again.
 *  5. Object-valued properties hold a reference and release it at
 *     teardown (after the finalize chain).
 *  6. Bindings: creation failures, the initial sync, detail-only
 *     delivery (an unrelated property change does not sync),
 *     bidirectional sync without ping-pong (notify counters), a
 *     declining transform, far-side validation, unbind, endpoint
 *     death auto-unbind, and the reference accounting in both
 *     orders (app unrefs first / endpoint dies first) — verified by
 *     the finalize counters.
 */
#include "fdk/fdk.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------- the types */

typedef struct {
    fdk_object object;   /* must be first */
} box_obj;

static fdk_type_id box_t, sub_t, other_t, holder_t;

static int box_finalizes, other_finalizes;
static int finalize_saw_level = -1;

static void box_finalize(fdk_object *obj, void *class)
{
    (void)class;
    /* 5: property values survive into the finalize chain */
    fdk_value v = { 0 };
    if (fdk_object_get_property(obj, "level", &v) == 0) {
        finalize_saw_level = (int)v.v.i;
        fdk_value_clear(&v);
    }
    box_finalizes++;
}

static void other_finalize(fdk_object *obj, void *class)
{
    (void)obj; (void)class;
    other_finalizes++;
}

static void reg_types(void)
{
    static bool done;
    if (done)
        return;
    done = true;

    box_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Box",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(box_obj),
        .finalize = box_finalize,
    });
    assert(box_t != FDK_TYPE_INVALID);
    assert(fdk_type_install_property(box_t, &(fdk_property_info){
        .abi_version = FDK_PROPERTY_VERSION,
        .name = "level",
        .type = FDK_VALUE_INT,
        .flags = FDK_PROP_READ | FDK_PROP_WRITE,
        .def = { .type = FDK_VALUE_INT, .v = { .i = 10 } },
        .doc = "the level property",
    }) == 0);
    assert(fdk_type_install_property(box_t, &(fdk_property_info){
        .abi_version = FDK_PROPERTY_VERSION,
        .name = "title",
        .type = FDK_VALUE_STRING,
        .flags = FDK_PROP_READ | FDK_PROP_WRITE,
        .def = { 0 },
    }) == 0);

    other_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Other",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(fdk_object),
        .finalize = other_finalize,
    });
    assert(other_t != FDK_TYPE_INVALID);
    assert(fdk_type_install_property(other_t, &(fdk_property_info){
        .abi_version = FDK_PROPERTY_VERSION,
        .name = "ok",
        .type = FDK_VALUE_INT,
        .flags = FDK_PROP_READ | FDK_PROP_WRITE,
        .def = { .type = FDK_VALUE_INT, .v = { .i = 1 } },
    }) == 0);

    sub_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "SubBox",
        .parent = box_t,
        .instance_size = sizeof(box_obj),
    });
    assert(sub_t != FDK_TYPE_INVALID);

    holder_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Holder",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(fdk_object),
    });
    assert(holder_t != FDK_TYPE_INVALID);
    assert(fdk_type_install_property(holder_t, &(fdk_property_info){
        .abi_version = FDK_PROPERTY_VERSION,
        .name = "peer",
        .type = FDK_VALUE_OBJECT,
        .flags = FDK_PROP_READ | FDK_PROP_WRITE,
        .def = { 0 },
    }) == 0);
}

/* ------------------------------------------------------------ callbacks */

static char emit_log[256];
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

static void on_any(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)user;
    const fdk_property_event *ev = event;
    assert(ev);
    log_emit(ev->name);
}

static void on_level(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)user;
    const fdk_property_event *ev = event;
    assert(ev && ev->index == 0 && strcmp(ev->name, "level") == 0);
    log_emit("L");
}

static void on_count(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)event;
    (*(int *)user)++;
}

/* a handler that writes another property during the notification */
static void on_write_title(fdk_object *sender, void *event, void *user)
{
    (void)event; (void)user;
    log_emit("w");
    fdk_value v = { 0 };
    fdk_value_set_string(&v, "written-in-handler");
    fdk_object_set_property(sender, "title", &v);
    fdk_value_clear(&v);
}

/* 4: removes a later notification (the id in the global); the
 * victim must never run because the snapshot re-checks the live
 * list */
static uint64_t g_victim_id;
static void note_remover(fdk_object *dead, void *user)
{
    (void)user;
    log_emit("R");
    fdk_object_remove_destroy_notify(dead, g_victim_id);
}

static void note_victim(fdk_object *dead, void *user)
{
    (void)dead; (void)user;
    log_emit("V");  /* must not run */
}

/* 4: registers a new notification during the destruction — the
 * snapshot does not contain it, it never fires */
static void note_adder(fdk_object *dead, void *user)
{
    (void)user;
    log_emit("A");
    fdk_object_add_destroy_notify(dead, note_adder, NULL);
}

/* 4: a data destroy that sets data again (on a fresh list) */
static int data_readds;
static void data_destroy_readd(fdk_object *obj, void *data)
{
    (void)data;
    data_readds++;
    if (data_readds == 1)
        fdk_object_set_data(obj, "readded", (void *)1, NULL);
}

/* 7: an expression summing its sources */
static int expr_evals;
static bool expr_sum(const fdk_value *const *sources, int n,
                     fdk_value *out, void *user)
{
    (void)user;
    expr_evals++;
    int64_t sum = 0;
    for (int i = 0; i < n; i++)
        sum += fdk_value_get_int(sources[i]);
    fdk_value_set_int(out, sum);
    return true;
}

/* 7: a queued "notify" handler */
static int queued_runs;
static char queued_name[32];
static void on_queued(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)user;
    const fdk_property_event *ev = event;
    if (ev)
        snprintf(queued_name, sizeof(queued_name), "%s", ev->name);
    queued_runs++;
}

/* 6: transforms */
static bool xform_int_to_string(const fdk_value *in, fdk_value *out,
                                void *user)
{
    (void)user;
    char buf[32];
    snprintf(buf, sizeof(buf), "n=%lld", (long long)in->v.i);
    return fdk_value_set_string(out, buf) == 0;
}

static bool xform_decline(const fdk_value *in, fdk_value *out,
                          void *user)
{
    (void)in; (void)out; (void)user;
    return false;  /* skip every update */
}

static bool clamp_100(fdk_value *inout, void *user)
{
    (void)user;
    if (inout->type == FDK_VALUE_INT && inout->v.i > 100)
        inout->v.i = 100;
    return true;
}

/* --------------------------------------------------------------- tests */

int main(void)
{
    reg_types();

    /* --- 1. values -------------------------------------------------- */
    {
        fdk_value a, b;
        memset(&a, 0, sizeof(a));
        memset(&b, 0, sizeof(b));

        assert(fdk_value_set_string(&a, "hi") == 0);
        assert(a.type == FDK_VALUE_STRING && a.v.s);
        assert(fdk_value_set_string(&a, "there") == 0);  /* frees old */
        assert(strcmp(a.v.s, "there") == 0);
        assert(fdk_value_copy(&b, &a) == 0);
        assert(fdk_value_equal(&a, &b));
        b.v.s[0] = 'T';  /* deep: b's own copy */
        assert(!fdk_value_equal(&a, &b));
        assert(strcmp(a.v.s, "there") == 0);
        fdk_value_clear(&b);
        assert(b.type == FDK_VALUE_NONE);
        assert(fdk_value_set_string(&a, NULL) == 0);
        assert(a.type == FDK_VALUE_NONE);
        assert(fdk_value_get_string(&a) == NULL);
        assert(fdk_value_set_string(NULL, "x") == -1);

        fdk_value_set_int(&a, 42);
        assert(fdk_value_get_int(&a) == 42);
        assert(fdk_value_get_string(&a) == NULL);  /* wrong type */
        assert(fdk_value_get_bool(&a) == false);
        assert(fdk_value_get_double(&a) == 0.0);
        assert(!fdk_value_equal(&a, &b));
        fdk_value_set_bool(&b, true);
        assert(!fdk_value_equal(&a, &b));
        assert(fdk_value_as_bool(&a) == true);
        assert(fdk_value_as_bool(&b) == true);
        assert(fdk_value_as_int(&b) == 1);
        fdk_value_set_double(&b, 2.6);
        assert(fdk_value_as_int(&b) == 3);  /* llround */
        assert(fdk_value_as_double(&a) == 42.0);
        fdk_value_clear(&a);
        fdk_value_clear(&b);

        /* round trip: as_string -> parse -> equal */
        fdk_value_type types[4] = {
            FDK_VALUE_BOOL, FDK_VALUE_INT, FDK_VALUE_DOUBLE,
            FDK_VALUE_STRING,
        };
        fdk_value seeds[4];
        memset(seeds, 0, sizeof(seeds));
        fdk_value_set_bool(&seeds[0], true);
        fdk_value_set_int(&seeds[1], -1234567890123LL);
        fdk_value_set_double(&seeds[2], 0.1);  /* %.17g exact */
        fdk_value_set_string(&seeds[3], "hello world");
        char buf[64];
        for (int i = 0; i < 4; i++) {
            assert(fdk_value_as_string(&seeds[i], buf,
                                       sizeof(buf)) > 0);
            fdk_value back;
            memset(&back, 0, sizeof(back));
            assert(fdk_value_parse(types[i], buf, &back) == 0);
            assert(fdk_value_equal(&seeds[i], &back));
            fdk_value_clear(&back);
        }
        char tiny[4];
        assert(fdk_value_as_string(&seeds[3], tiny, sizeof(tiny)) == -1);
        assert(fdk_value_as_string(NULL, buf, sizeof(buf)) == -1);
        assert(fdk_value_as_string(&seeds[0], NULL, 8) == -1);
        for (int i = 0; i < 4; i++)
            fdk_value_clear(&seeds[i]);

        /* parse failures: junk, partial, empty, overflow, object */
        fdk_value back;
        memset(&back, 0, sizeof(back));
        assert(fdk_value_parse(FDK_VALUE_INT, "12x", &back) == -1);
        assert(fdk_value_parse(FDK_VALUE_INT, "", &back) == -1);
        assert(fdk_value_parse(FDK_VALUE_INT, "99999999999999999999",
                               &back) == -1);  /* ERANGE */
        assert(fdk_value_parse(FDK_VALUE_DOUBLE, "1.2.3", &back) == -1);
        assert(fdk_value_parse(FDK_VALUE_BOOL, "TRUE", &back) == -1);
        assert(fdk_value_parse(FDK_VALUE_OBJECT, "object:Box",
                               &back) == -1);
        assert(fdk_last_error()[0]);
        assert(fdk_value_parse(FDK_VALUE_BOOL, " true ", &back) == 0);
        assert(fdk_value_get_bool(&back) == true);
        fdk_value_clear(&back);

        /* object values hold a reference; copy re-references */
        fdk_object *o = fdk_object_new(other_t);
        assert(fdk_value_set_object(&a, o) == 0);
        assert(fdk_value_get_object(&a) == o);
        fdk_object_unref(o);           /* the value's ref keeps it */
        assert(fdk_value_get_object(&a) == o);
        assert(fdk_value_copy(&b, &a) == 0);   /* a second reference */
        char obuf[48];
        assert(fdk_value_as_string(&a, obuf, sizeof(obuf)) > 0);
        assert(strcmp(obuf, "object:Other") == 0);
        fdk_value_clear(&a);
        fdk_value_clear(&b);           /* both references gone */
        assert(other_finalizes == 1);
    }

    /* --- 2. install validation -------------------------------------- */
    {
        fdk_property_info bad;
        memset(&bad, 0, sizeof(bad));
        bad.abi_version = FDK_PROPERTY_VERSION;
        bad.name = "ok";
        bad.type = FDK_VALUE_INT;
        bad.flags = FDK_PROP_READ | FDK_PROP_WRITE;
        /* FDK_VALUE_NONE def = the zero default: valid, installs */
        assert(fdk_type_install_property(box_t, &bad) == 0);
        assert(fdk_type_install_property(box_t, &bad) == -1);  /* dup */
        assert(fdk_last_error()[0]);
        bad.name = "ok2";
        bad.def.type = FDK_VALUE_INT;
        bad.def.v.i = 3;
        assert(fdk_type_install_property(box_t, &bad) == 0);
        bad.name = "ok3";
        bad.abi_version = 99;
        assert(fdk_type_install_property(box_t, &bad) == -1);
        bad.abi_version = FDK_PROPERTY_VERSION;
        bad.name = "";
        assert(fdk_type_install_property(box_t, &bad) == -1);
        bad.name = "x";
        bad.type = (fdk_value_type)77;
        assert(fdk_type_install_property(box_t, &bad) == -1);
        bad.type = FDK_VALUE_INT;
        bad.flags = 64;
        assert(fdk_type_install_property(box_t, &bad) == -1);
        bad.flags = 0;
        assert(fdk_type_install_property(box_t, &bad) == -1);  /* no access */
        bad.flags = FDK_PROP_READ | FDK_PROP_WRITE;
        bad.def.type = FDK_VALUE_DOUBLE;  /* mismatch with .type */
        assert(fdk_type_install_property(box_t, &bad) == -1);
        bad.def.type = FDK_VALUE_INT;
        assert(fdk_type_install_property(box_t, NULL) == -1);
        assert(fdk_type_install_property(other_t + 500, &bad) == -1);
        /* the root already has instances (Other above): refused */
        assert(fdk_type_install_property(FDK_TYPE_OBJECT, &bad) == -1);
        assert(fdk_last_error()[0]);

        /* after-instance refusal, including through subtypes */
        fdk_object *sub = fdk_object_new(sub_t);
        assert(sub);
        assert(fdk_type_install_property(box_t, &bad) == -1);
        assert(fdk_last_error()[0]);
        fdk_object_unref(sub);
        assert(box_finalizes == 1);  /* level readable in finalize */
        assert(finalize_saw_level == 10);  /* the default */
        box_finalizes = 0;           /* rebase for the sections below */
    }

    /* --- 2b. canonical order, defaults, set/get ---------------------- */
    {
        /* level, title, ok, ok2 — the two section-2 installs count */
        assert(fdk_type_n_properties(sub_t) == 4);
        assert(fdk_type_find_property(sub_t, "level") == 0);
        assert(fdk_type_find_property(sub_t, "title") == 1);
        assert(fdk_type_find_property(sub_t, "ok") == 2);
        assert(fdk_type_find_property(sub_t, "ok2") == 3);
        assert(fdk_type_find_property(sub_t, "missing") == -1);
        const fdk_property_info *pi = fdk_type_property(sub_t, 0);
        assert(pi && strcmp(pi->name, "level") == 0 &&
               pi->type == FDK_VALUE_INT &&
               pi->flags == (FDK_PROP_READ | FDK_PROP_WRITE));
        assert(pi->doc && strcmp(pi->doc, "the level property") == 0);
        assert(fdk_type_property(sub_t, 99) == NULL);
        assert(fdk_type_n_properties(FDK_TYPE_OBJECT) == 0);

        fdk_object *b = fdk_object_new(box_t);
        assert(b);
        fdk_value v;
        memset(&v, 0, sizeof(v));
        assert(fdk_object_get_property(b, "level", &v) == 0);
        assert(v.type == FDK_VALUE_INT && v.v.i == 10);  /* default */
        fdk_value_clear(&v);
        assert(fdk_object_get_property(b, "title", &v) == 0);
        assert(v.type == FDK_VALUE_STRING && v.v.s &&
               v.v.s[0] == '\0');   /* the zero default: owned "" */
        fdk_value_clear(&v);

        /* type mismatch, unknown name, NULL safety */
        fdk_value_set_double(&v, 1.5);
        assert(fdk_object_set_property(b, "level", &v) == -1);
        assert(fdk_last_error()[0]);
        fdk_value_set_int(&v, 42);
        assert(fdk_object_set_property(b, "nope", &v) == -1);
        assert(fdk_object_get_property(b, "nope", &v) == -1);
        assert(fdk_object_set_property(NULL, "level", &v) == -1);
        assert(fdk_object_get_property(NULL, "level", &v) == -1);

        /* set -> get round trip + notify (connection order!) */
        reset_emit();
        assert(fdk_signal_connect(b, "notify", on_any, NULL) != 0);
        assert(fdk_signal_connect(b, "notify::level", on_level,
                                  NULL) != 0);
        assert(fdk_object_set_property(b, "level", &v) == 0);
        assert(strcmp(emit_log, "levelL") == 0);
        reset_emit();
        assert(fdk_object_set_property(b, "level", &v) == 0);
        assert(strcmp(emit_log, "") == 0);        /* equal: no-op */
        fdk_value_set_string(&v, "box title");
        assert(fdk_object_set_property(b, "title", &v) == 0);
        assert(strcmp(emit_log, "title") == 0);   /* only plain got it */
        fdk_value_clear(&v);

        /* string values are per instance (deep copies) */
        fdk_object *b2 = fdk_object_new(box_t);
        fdk_value_set_string(&v, "two");
        assert(fdk_object_set_property(b2, "title", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(b, "title", &v) == 0);
        assert(strcmp(v.v.s, "box title") == 0);  /* b unaffected */
        fdk_value_clear(&v);

        /* a handler that writes another property mid-notification:
         * the nested set re-notifies, the equal write stops it */
        reset_emit();
        fdk_value_set_string(&v, "t");
        assert(fdk_signal_connect(b, "notify::title", on_write_title,
                                  NULL) != 0);
        assert(fdk_object_set_property(b, "title", &v) == 0);
        assert(strcmp(emit_log, "titlewtitlew") == 0);
        fdk_value_clear(&v);

        fdk_object_unref(b);
        assert(finalize_saw_level == 42);
        fdk_object_unref(b2);
        assert(finalize_saw_level == 10);  /* b2 kept the default */
        assert(box_finalizes == 2);
        box_finalizes = 0;
    }

    /* --- 3. validate + freeze/thaw ----------------------------------- */
    {
        fdk_type_id vtype = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "Clamped",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(fdk_object),
        });
        assert(fdk_type_install_property(vtype, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "pct",
            .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { .type = FDK_VALUE_INT, .v = { .i = 0 } },
            .validate = clamp_100,
        }) == 0);
        fdk_object *c = fdk_object_new(vtype);
        fdk_value v;
        memset(&v, 0, sizeof(v));
        fdk_value_set_int(&v, 150);
        assert(fdk_object_set_property(c, "pct", &v) == 0);  /* clamp */
        assert(fdk_object_get_property(c, "pct", &v) == 0);
        assert(v.v.i == 100);
        fdk_value_clear(&v);
        fdk_object_unref(c);

        /* grouped notifications */
        fdk_object *g = fdk_object_new(box_t);
        int notified = 0;
        assert(fdk_signal_connect(g, "notify", on_count,
                                  &notified) != 0);
        assert(fdk_object_freeze_notify(g) == 0);
        assert(fdk_object_freeze_notify(g) == 0);     /* nested */
        fdk_value_set_int(&v, 1);
        assert(fdk_object_set_property(g, "level", &v) == 0);
        fdk_value_set_int(&v, 2);
        assert(fdk_object_set_property(g, "level", &v) == 0);  /* dedupe */
        fdk_value_set_string(&v, "g");
        assert(fdk_object_set_property(g, "title", &v) == 0);
        fdk_value_clear(&v);
        assert(notified == 0);                        /* still frozen */
        /* the values changed while frozen */
        assert(fdk_object_get_property(g, "level", &v) == 0);
        assert(v.v.i == 2);
        fdk_value_clear(&v);
        assert(fdk_object_thaw_notify(g) == 0);       /* inner level */
        assert(notified == 0);
        assert(fdk_object_thaw_notify(g) == 0);       /* outer: emits */
        assert(notified == 2);   /* level once (final), title once */
        assert(fdk_object_thaw_notify(g) == -1);      /* unbalanced */
        assert(fdk_last_error()[0]);
        assert(fdk_object_freeze_notify(NULL) == -1);
        assert(fdk_object_thaw_notify(NULL) == -1);
        fdk_object_unref(g);
        assert(box_finalizes == 1);
        box_finalizes = 0;
    }

    /* --- 4. teardown reentrancy -------------------------------------- */
    {
        /* register order victim, adder, remover: the list runs
         * remover -> adder -> victim (reverse registration). The
         * remover removes the victim, so the snapshot re-check
         * skips it; the adder's late registration never fires. */
        reset_emit();
        fdk_object *t = fdk_object_new(box_t);
        g_victim_id = fdk_object_add_destroy_notify(t, note_victim,
                                                    NULL);
        assert(g_victim_id != 0);
        assert(fdk_object_add_destroy_notify(t, note_adder, NULL) != 0);
        assert(fdk_object_add_destroy_notify(t, note_remover,
                                             NULL) != 0);
        fdk_object_unref(t);
        assert(strcmp(emit_log, "RA") == 0);   /* V never ran */

        /* a data destroy that sets data again: the re-added entry
         * lands on a fresh list, without a destroy callback */
        fdk_object *d = fdk_object_new(box_t);
        data_readds = 0;
        assert(fdk_object_set_data(d, "one", (void *)1,
                                   data_destroy_readd) == 0);
        fdk_object_unref(d);
        assert(data_readds == 1);
        assert(box_finalizes == 2);
        box_finalizes = 0;
    }

    /* --- 5. object-valued properties --------------------------------- */
    {
        fdk_object *h = fdk_object_new(holder_t);
        fdk_object *peer = fdk_object_new(other_t);
        fdk_value v;
        memset(&v, 0, sizeof(v));
        assert(fdk_value_set_object(&v, peer) == 0);
        assert(fdk_object_set_property(h, "peer", &v) == 0);
        fdk_value_clear(&v);
        fdk_object_unref(peer);   /* the property holds the reference */
        assert(fdk_object_get_property(h, "peer", &v) == 0);
        assert(fdk_value_get_object(&v) == peer);
        fdk_value_clear(&v);
        fdk_object_unref(h);      /* releases the held reference */
        assert(other_finalizes == 2);
    }

    /* --- 6. bindings -------------------------------------------------- */
    {
        fdk_object *src = fdk_object_new(box_t);      /* level, title */
        fdk_object *dst = fdk_object_new(box_t);
        fdk_object *unrel = fdk_object_new(other_t);
        assert(src && dst && unrel);

        /* creation failures */
        assert(fdk_binding_new(NULL, "level", dst, "level", false,
                               NULL, NULL) == NULL);
        assert(fdk_binding_new(src, "nope", dst, "level", false,
                               NULL, NULL) == NULL);
        assert(fdk_binding_new(src, "level", dst, "nope", false,
                               NULL, NULL) == NULL);
        /* type mismatch without a transform: int level -> string title */
        assert(fdk_binding_new(src, "level", dst, "title", false,
                               NULL, NULL) == NULL);
        assert(fdk_last_error()[0]);

        /* unidirectional with a transform */
        fdk_value v;
        memset(&v, 0, sizeof(v));
        fdk_value_set_int(&v, 7);
        assert(fdk_object_set_property(src, "level", &v) == 0);
        fdk_value_clear(&v);
        fdk_binding *bi = fdk_binding_new(src, "level", dst, "title",
                                          false, xform_int_to_string,
                                          NULL);
        assert(bi);
        assert(fdk_object_get_property(dst, "title", &v) == 0);
        assert(v.type == FDK_VALUE_STRING);
        assert(strcmp(v.v.s, "n=7") == 0);       /* the initial sync */
        fdk_value_clear(&v);
        fdk_value_set_int(&v, 9);
        assert(fdk_object_set_property(src, "level", &v) == 0);
        assert(fdk_object_get_property(dst, "title", &v) == 0);
        assert(strcmp(v.v.s, "n=9") == 0);
        fdk_value_clear(&v);
        /* an unrelated property change on the source does not sync */
        fdk_value_set_string(&v, "src title");
        assert(fdk_object_set_property(src, "title", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(dst, "title", &v) == 0);
        assert(strcmp(v.v.s, "n=9") == 0);
        fdk_value_clear(&v);
        /* target writes do not flow back (unidirectional) */
        fdk_value_set_string(&v, "manual");
        assert(fdk_object_set_property(dst, "title", &v) == 0);
        fdk_value_clear(&v);

        /* unbind stops the sync; idempotent */
        fdk_binding_unbind(bi);
        fdk_binding_unbind(bi);
        fdk_value_set_int(&v, 11);
        assert(fdk_object_set_property(src, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(dst, "title", &v) == 0);
        assert(strcmp(v.v.s, "manual") == 0);
        fdk_value_clear(&v);
        fdk_object_unref((fdk_object *)bi);

        /* bidirectional same-type, ping-pong proved away by the
         * notify counters on both sides */
        fdk_object *s2 = fdk_object_new(box_t);
        fdk_object *d2 = fdk_object_new(box_t);
        int s2_notifies = 0, d2_notifies = 0;
        assert(fdk_signal_connect(s2, "notify", on_count,
                                  &s2_notifies) != 0);
        assert(fdk_signal_connect(d2, "notify", on_count,
                                  &d2_notifies) != 0);
        fdk_value_set_int(&v, 5);
        assert(fdk_object_set_property(s2, "level", &v) == 0);
        fdk_binding *bb = fdk_binding_new(s2, "level", d2, "level",
                                          true, NULL, NULL);
        assert(bb);
        assert(fdk_object_get_property(d2, "level", &v) == 0);
        assert(v.v.i == 5);                       /* initial sync */
        fdk_value_clear(&v);
        fdk_value_set_int(&v, 6);
        assert(fdk_object_set_property(s2, "level", &v) == 0);
        assert(fdk_object_get_property(d2, "level", &v) == 0);
        assert(v.v.i == 6);
        fdk_value_clear(&v);
        fdk_value_set_int(&v, 8);
        assert(fdk_object_set_property(d2, "level", &v) == 0);  /* back */
        assert(fdk_object_get_property(s2, "level", &v) == 0);
        assert(v.v.i == 8);
        fdk_value_clear(&v);
        /* exactly: s2 5,6,8 + d2 5(initial),6,8 — no echo loops */
        assert(s2_notifies == 3);
        assert(d2_notifies == 3);
        fdk_object_unref((fdk_object *)bb);

        /* far-side validation clamps the synced update */
        fdk_type_id ct = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "Clamped2",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(fdk_object),
        });
        assert(ct != FDK_TYPE_INVALID);
        assert(fdk_type_install_property(ct, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "pct",
            .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { .type = FDK_VALUE_INT, .v = { .i = 0 } },
            .validate = clamp_100,
        }) == 0);
        fdk_object *cl = fdk_object_new(ct);
        fdk_binding *cb = fdk_binding_new(s2, "level", cl, "pct",
                                          false, NULL, NULL);
        assert(cb);
        fdk_value_set_int(&v, 40);
        assert(fdk_object_set_property(s2, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(cl, "pct", &v) == 0);
        assert(v.v.i == 40);
        fdk_value_clear(&v);
        fdk_object_unref((fdk_object *)cb);

        /* a declining transform never updates the target */
        fdk_binding *db = fdk_binding_new(s2, "level", unrel, "ok",
                                          false, xform_decline, NULL);
        assert(db);
        assert(fdk_object_get_property(unrel, "ok", &v) == 0);
        assert(v.v.i == 1);
        fdk_value_clear(&v);
        fdk_value_set_int(&v, 20);
        assert(fdk_object_set_property(s2, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(unrel, "ok", &v) == 0);
        assert(v.v.i == 1);           /* declined */
        fdk_value_clear(&v);
        fdk_object_unref((fdk_object *)db);

        /* endpoint death auto-unbinds; the binding stays a live
         * object until the application unrefs it */
        fdk_object *es = fdk_object_new(box_t);
        fdk_object *ed = fdk_object_new(box_t);
        fdk_binding *eb = fdk_binding_new(es, "level", ed, "level",
                                          true, NULL, NULL);
        assert(eb);
        fdk_object_unref(es);         /* the source dies */
        fdk_value_set_int(&v, 55);    /* the binding is inert now */
        assert(fdk_object_set_property(ed, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(ed, "level", &v) == 0);
        assert(v.v.i == 55);          /* nothing bounced back */
        fdk_value_clear(&v);
        fdk_object_unref((fdk_object *)eb);   /* the app's reference */
        fdk_object_unref(ed);

        /* the application unrefs FIRST; the endpoints die later:
         * no double free, everything freed exactly once */
        fdk_object *fs = fdk_object_new(box_t);
        fdk_object *ft = fdk_object_new(box_t);
        fdk_binding *fb = fdk_binding_new(fs, "level", ft, "level",
                                          true, NULL, NULL);
        assert(fb);
        fdk_object_unref((fdk_object *)fb);
        fdk_object_unref(fs);
        fdk_object_unref(ft);

        fdk_object_unref(s2);
        fdk_object_unref(d2);
        fdk_object_unref(cl);
        fdk_object_unref(unrel);
        fdk_object_unref(src);
        fdk_object_unref(dst);
        assert(box_finalizes == 8);   /* the eight box endpoints, once each */
    }

    /* --- 7. expressions --------------------------------------------- */
    {
        fdk_object *a = fdk_object_new(box_t);
        fdk_object *b = fdk_object_new(box_t);
        fdk_object *t = fdk_object_new(box_t);
        fdk_value v;
        memset(&v, 0, sizeof(v));

        /* creation failures */
        assert(fdk_expression_new(NULL, "level", expr_sum, NULL) ==
               NULL);
        assert(fdk_expression_new(t, "nope", expr_sum, NULL) == NULL);
        assert(fdk_expression_new(t, "level", NULL, NULL) == NULL);

        expr_evals = 0;
        fdk_expression *x = fdk_expression_new(t, "level", expr_sum,
                                               NULL);
        assert(x);
        /* no sources yet: the target keeps its default (evaluation
         * starts with the first source) */
        assert(fdk_object_get_property(t, "level", &v) == 0);
        assert(v.v.i == 10);
        fdk_value_clear(&v);
        assert(fdk_expression_add_source(x, a, "level") == 0);
        assert(fdk_object_get_property(t, "level", &v) == 0);
        assert(v.v.i == 10);            /* a's default */
        fdk_value_clear(&v);
        assert(fdk_expression_add_source(x, b, "level") == 0);
        assert(fdk_object_get_property(t, "level", &v) == 0);
        assert(v.v.i == 20);            /* both defaults */
        fdk_value_clear(&v);
        assert(expr_evals == 2);        /* once per add_source */

        /* a source change recomputes */
        fdk_value_set_int(&v, 7);
        assert(fdk_object_set_property(a, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(t, "level", &v) == 0);
        assert(v.v.i == 17);            /* 7 + 10 */
        fdk_value_clear(&v);
        assert(expr_evals == 3);

        /* one source dying only removes that source */
        fdk_object_unref(b);
        fdk_value_set_int(&v, 5);
        assert(fdk_object_set_property(a, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(t, "level", &v) == 0);
        assert(v.v.i == 5);             /* only a remains */
        fdk_value_clear(&v);

        /* add_source failures after unbind / bad props */
        assert(fdk_expression_add_source(NULL, a, "level") == -1);
        fdk_expression_unbind(x);
        fdk_expression_unbind(x);       /* idempotent */
        assert(fdk_expression_add_source(x, a, "level") == -1);
        fdk_value_set_int(&v, 40);
        assert(fdk_object_set_property(a, "level", &v) == 0);
        fdk_value_clear(&v);
        assert(fdk_object_get_property(t, "level", &v) == 0);
        assert(v.v.i == 5);             /* unbound: inert */
        fdk_value_clear(&v);
        fdk_object_unref((fdk_object *)x);
        fdk_object_unref(a);
        fdk_object_unref(t);

        /* the target dying unbinds (and frees) the expression */
        fdk_object *t2 = fdk_object_new(box_t);
        fdk_object *s3 = fdk_object_new(box_t);
        fdk_expression *x2 = fdk_expression_new(t2, "level", expr_sum,
                                                NULL);
        assert(x2);
        assert(fdk_expression_add_source(x2, s3, "level") == 0);
        fdk_object_unref(t2);           /* target death -> unbind */
        fdk_object_unref(s3);           /* borrowed, ours to drop */
        fdk_object_unref((fdk_object *)x2);
    }

    /* --- 8. queued signal emissions --------------------------------- */
    {
        fdk_main_context *ctx = fdk_main_context_default();
        fdk_object *q = fdk_object_new(box_t);
        assert(fdk_signal_connect(q, "notify", on_queued, NULL) != 0);
        queued_runs = 0;
        queued_name[0] = '\0';

        assert(fdk_signal_emit_queue(NULL, "notify::level", NULL, 0,
                                     ctx) == -1);
        fdk_value v;
        memset(&v, 0, sizeof(v));
        fdk_value_set_int(&v, 3);
        assert(fdk_object_set_property(q, "level", &v) == 0);
        fdk_value_clear(&v);
        queued_runs = 0;   /* that notify was immediate; the queued
                            * one below has NOT run yet */
        assert(fdk_signal_emit_queue(q, "notify::level", NULL, 0,
                                     ctx) == 0);
        assert(queued_runs == 0);
        fdk_main_context_iterate(ctx, false);
        assert(queued_runs == 1);
        assert(strcmp(queued_name, "level") == 0);

        /* the queue holds a reference: emit, THEN drop ours */
        fdk_value_set_int(&v, 4);
        /* NULL ctx = the default; the emission carries no event */
        assert(fdk_signal_emit_queue(q, "notify::title", NULL, 0,
                                     NULL) == 0);
        fdk_object_unref(q);            /* alive via the queue only */
        fdk_main_context_iterate(ctx, false);
        assert(queued_runs == 2);  /* the event-less emission ran */
        /* the delivery dropped the last reference: q is gone now */
    }

    printf("property_regression: ok (%d box finalizes, %d other "
           "finalizes)\n", box_finalizes, other_finalizes);
    return 0;
}
