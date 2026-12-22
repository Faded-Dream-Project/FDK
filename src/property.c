/* property.c — Phase 1 continuation: typed values, properties,
 * "notify" signals with grouped notifications, and bindings.
 *
 * The property slots live in fdk_object_priv (object_internal.h):
 * one fdk_value per chain-canonical property, defaults copied in
 * fdk_object_new before the instance_init chain. Writes go through
 * fdk_object_set_property (type check -> validate -> store ->
 * notify); freeze/thaw groups the notifications; bindings keep two
 * properties in sync through the same machinery.
 *
 * The binding is itself an fdk_object: it holds NO references to
 * the endpoints, only destroy notifications and signal connections,
 * so an endpoint dying mid-iteration of its own notification list
 * (object.c snapshots that list) can unbind and drop the binding's
 * internal self-reference safely.
 */

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fdk_internal.h"
#include "object_internal.h"

/* ---------------------------------------------------------------- values */

void fdk_value_clear(fdk_value *v)
{
    if (!v)
        return;
    if (v->type == FDK_VALUE_STRING)
        free(v->v.s);
    else if (v->type == FDK_VALUE_OBJECT && v->v.o)
        fdk_object_unref(v->v.o);
    memset(v, 0, sizeof(*v));
}

int fdk_value_copy(fdk_value *dst, const fdk_value *src)
{
    if (!dst || !src) {
        fdk__set_error("fdk_value_copy: bad argument");
        return -1;
    }
    fdk_value_clear(dst);
    switch (src->type) {
    case FDK_VALUE_STRING:
        if (src->v.s) {
            dst->v.s = strdup(src->v.s);
            if (!dst->v.s) {
                fdk__set_error("fdk_value_copy: out of memory");
                return -1;
            }
            dst->type = FDK_VALUE_STRING;
        }
        break;
    case FDK_VALUE_OBJECT:
        if (src->v.o) {
            dst->v.o = fdk_object_ref(src->v.o);
            dst->type = FDK_VALUE_OBJECT;
        }
        break;
    default:
        dst->type = src->type;
        dst->v = src->v;
    }
    return 0;
}

bool fdk_value_equal(const fdk_value *a, const fdk_value *b)
{
    if (!a || !b || a->type != b->type)
        return false;
    switch (a->type) {
    case FDK_VALUE_BOOL:
        return a->v.b == b->v.b;
    case FDK_VALUE_INT:
        return a->v.i == b->v.i;
    case FDK_VALUE_DOUBLE:
        return a->v.d == b->v.d;
    case FDK_VALUE_STRING:
        return (a->v.s == NULL && b->v.s == NULL) ||
               (a->v.s && b->v.s && strcmp(a->v.s, b->v.s) == 0);
    case FDK_VALUE_OBJECT:
        return a->v.o == b->v.o;
    default:
        return true;
    }
}

void fdk_value_set_bool(fdk_value *v, bool b)
{
    if (!v)
        return;
    fdk_value_clear(v);
    v->type = FDK_VALUE_BOOL;
    v->v.b = b;
}

void fdk_value_set_int(fdk_value *v, int64_t i)
{
    if (!v)
        return;
    fdk_value_clear(v);
    v->type = FDK_VALUE_INT;
    v->v.i = i;
}

void fdk_value_set_double(fdk_value *v, double d)
{
    if (!v)
        return;
    fdk_value_clear(v);
    v->type = FDK_VALUE_DOUBLE;
    v->v.d = d;
}

int fdk_value_set_string(fdk_value *v, const char *utf8)
{
    if (!v)
        return -1;
    fdk_value_clear(v);
    if (!utf8)
        return 0;  /* FDK_VALUE_NONE, as documented */
    v->v.s = strdup(utf8);
    if (!v->v.s) {
        fdk__set_error("fdk_value_set_string: out of memory");
        return -1;
    }
    v->type = FDK_VALUE_STRING;
    return 0;
}

int fdk_value_set_object(fdk_value *v, fdk_object *obj)
{
    if (!v)
        return -1;
    fdk_value_clear(v);
    if (!obj)
        return 0;  /* FDK_VALUE_NONE, as documented */
    v->v.o = fdk_object_ref(obj);
    v->type = FDK_VALUE_OBJECT;
    return 0;
}

bool fdk_value_get_bool(const fdk_value *v)
{
    return v && v->type == FDK_VALUE_BOOL ? v->v.b : false;
}

int64_t fdk_value_get_int(const fdk_value *v)
{
    return v && v->type == FDK_VALUE_INT ? v->v.i : 0;
}

double fdk_value_get_double(const fdk_value *v)
{
    return v && v->type == FDK_VALUE_DOUBLE ? v->v.d : 0.0;
}

const char *fdk_value_get_string(const fdk_value *v)
{
    return v && v->type == FDK_VALUE_STRING ? v->v.s : NULL;
}

fdk_object *fdk_value_get_object(const fdk_value *v)
{
    return v && v->type == FDK_VALUE_OBJECT ? v->v.o : NULL;
}

/* ------------------------------------------------------------- conversions */

bool fdk_value_as_bool(const fdk_value *v)
{
    if (!v)
        return false;
    switch (v->type) {
    case FDK_VALUE_BOOL:
        return v->v.b;
    case FDK_VALUE_INT:
        return v->v.i != 0;
    case FDK_VALUE_DOUBLE:
        return v->v.d != 0.0;
    case FDK_VALUE_STRING:
        return v->v.s && v->v.s[0] != '\0';
    case FDK_VALUE_OBJECT:
        return v->v.o != NULL;
    default:
        return false;
    }
}

int64_t fdk_value_as_int(const fdk_value *v)
{
    if (!v)
        return 0;
    switch (v->type) {
    case FDK_VALUE_BOOL:
        return v->v.b ? 1 : 0;
    case FDK_VALUE_INT:
        return v->v.i;
    case FDK_VALUE_DOUBLE:
        return (int64_t)llround(v->v.d);
    case FDK_VALUE_STRING:
        return v->v.s ? strtoll(v->v.s, NULL, 10) : 0;
    default:
        return 0;
    }
}

double fdk_value_as_double(const fdk_value *v)
{
    if (!v)
        return 0.0;
    switch (v->type) {
    case FDK_VALUE_BOOL:
        return v->v.b ? 1.0 : 0.0;
    case FDK_VALUE_INT:
        return (double)v->v.i;
    case FDK_VALUE_DOUBLE:
        return v->v.d;
    case FDK_VALUE_STRING:
        return v->v.s ? strtod(v->v.s, NULL) : 0.0;
    default:
        return 0.0;
    }
}

int fdk_value_as_string(const fdk_value *v, char *buf, size_t cap)
{
    if (!v || !buf || cap == 0)
        return -1;
    switch (v->type) {
    case FDK_VALUE_NONE:
        return (snprintf(buf, cap, "%s", "") < (int)cap) ? 0 : -1;
    case FDK_VALUE_BOOL:
        return (snprintf(buf, cap, "%s", v->v.b ? "true" : "false")
                    < (int)cap)
                   ? (int)strlen(buf)
                   : -1;
    case FDK_VALUE_INT:
        return (snprintf(buf, cap, "%" PRId64, v->v.i) < (int)cap)
                   ? (int)strlen(buf)
                   : -1;
    case FDK_VALUE_DOUBLE:
        return (snprintf(buf, cap, "%.17g", v->v.d) < (int)cap)
                   ? (int)strlen(buf)
                   : -1;
    case FDK_VALUE_STRING:
        if (!v->v.s)
            return (snprintf(buf, cap, "%s", "") < (int)cap) ? 0 : -1;
        if (strlen(v->v.s) >= cap)
            return -1;
        return (int)strlen(strcpy(buf, v->v.s));
    case FDK_VALUE_OBJECT: {
        const char *name = v->v.o
                               ? fdk_type_name(
                                     fdk_object_type(v->v.o))
                               : "none";
        int need = snprintf(buf, cap, "object:%s", name);
        return (need >= 0 && (size_t)need < cap) ? need : -1;
    }
    }
    return -1;
}

int fdk_value_parse(fdk_value_type type, const char *text, fdk_value *out)
{
    if (!out) {
        fdk__set_error("fdk_value_parse: bad argument");
        return -1;
    }
    fdk_value_clear(out);
    if (type == FDK_VALUE_OBJECT) {
        fdk__set_error("fdk_value_parse: object identity is not "
                       "serializable");
        return -1;
    }
    if (!text) {
        if (type == FDK_VALUE_NONE)
            return 0;
        fdk__set_error("fdk_value_parse: NULL text");
        return -1;
    }
    /* trim both ends */
    const char *b = text;
    while (*b == ' ' || *b == '\t' || *b == '\n')
        b++;
    size_t len = strlen(b);
    while (len > 0 && (b[len - 1] == ' ' || b[len - 1] == '\t' ||
                       b[len - 1] == '\n'))
        len--;
    if (len == 0) {
        if (type == FDK_VALUE_NONE || type == FDK_VALUE_STRING)
            return 0;
        fdk__set_error("fdk_value_parse: empty text");
        return -1;
    }
    /* strndup stays out: MinGW's libc lacks it, so copy by hand */
    char *trimmed = malloc(len + 1);
    if (trimmed) {
        memcpy(trimmed, b, len);
        trimmed[len] = '\0';
    }
    if (!trimmed) {
        fdk__set_error("fdk_value_parse: out of memory");
        return -1;
    }
    int rc = -1;
    switch (type) {
    case FDK_VALUE_NONE:
        fdk__set_error("fdk_value_parse: FDK_VALUE_NONE parses only "
                       "empty text");
        break;
    case FDK_VALUE_BOOL:
        if (strcmp(trimmed, "true") == 0) {
            fdk_value_set_bool(out, true);
            rc = 0;
        } else if (strcmp(trimmed, "false") == 0) {
            fdk_value_set_bool(out, false);
            rc = 0;
        } else {
            fdk__set_error("fdk_value_parse: not a bool: \"%s\"",
                           trimmed);
        }
        break;
    case FDK_VALUE_INT: {
        errno = 0;
        char *end = NULL;
        long long parsed = strtoll(trimmed, &end, 10);
        if (end && *end == '\0' && errno == 0) {
            fdk_value_set_int(out, (int64_t)parsed);
            rc = 0;
        } else {
            fdk__set_error("fdk_value_parse: not an int: \"%s\"",
                           trimmed);
        }
        break;
    }
    case FDK_VALUE_DOUBLE: {
        errno = 0;
        char *end = NULL;
        double parsed = strtod(trimmed, &end);
        if (end && *end == '\0') {
            fdk_value_set_double(out, parsed);
            rc = 0;
        } else {
            fdk__set_error("fdk_value_parse: not a double: \"%s\"",
                           trimmed);
        }
        break;
    }
    case FDK_VALUE_STRING:
        rc = fdk_value_set_string(out, trimmed);
        break;
    default:
        fdk__set_error("fdk_value_parse: bad type %d", (int)type);
        break;
    }
    free(trimmed);
    return rc;
}

/* ------------------------------------------------------------ properties */

/* emit "notify::name" (a plain "notify" connection receives it too,
 * through the detail rule) */
static void emit_notify(fdk_object *obj, int index, const char *name)
{
    char sig[110];
    snprintf(sig, sizeof(sig), "notify::%s", name);
    fdk_property_event ev = { .index = index, .name = name };
    fdk_signal_emit(obj, sig, &ev);
}

/* index-based read, shared with the bindings */
static int prop_get_index(const fdk_object *obj, int index,
                          fdk_value *out)
{
    if (!obj || !out || index < 0)
        return -1;
    fdk_object_priv *p = fdk__obj_priv(obj);
    const fdk_property_info *pi =
        fdk__type_prop(obj->_class->type, index);
    if (!p->props || !pi)
        return -1;
    if (!(pi->flags & FDK_PROP_READ)) {
        fdk__set_error("fdk_object_get_property: %s is not readable",
                       pi->name);
        return -1;
    }
    return fdk_value_copy(out, &p->props[index]);
}

/* index-based write: validate -> equal-check -> store -> notify */
static int prop_set_index(fdk_object *obj, int index, const fdk_value *v)
{
    if (!obj || !v || index < 0)
        return -1;
    fdk_object_priv *p = fdk__obj_priv(obj);
    const fdk_property_info *pi =
        fdk__type_prop(obj->_class->type, index);
    if (!p->props || !pi)
        return -1;
    if (!(pi->flags & FDK_PROP_WRITE)) {
        fdk__set_error("fdk_object_set_property: %s is not writable",
                       pi->name);
        return -1;
    }
    if (pi->type != v->type &&
        !(pi->type == FDK_VALUE_OBJECT && v->type == FDK_VALUE_NONE)) {
        fdk__set_error("fdk_object_set_property: %s holds type %d, "
                       "got %d", pi->name, (int)pi->type,
                       (int)v->type);
        return -1;
    }
    fdk_value candidate = { 0 };
    if (fdk_value_copy(&candidate, v) != 0)
        return -1;
    if (pi->validate && !pi->validate(&candidate, pi->user)) {
        fdk_value_clear(&candidate);
        fdk__set_error("fdk_object_set_property: %s rejected the "
                       "value", pi->name);
        return -1;
    }
    if (fdk_value_equal(&candidate, &p->props[index])) {
        fdk_value_clear(&candidate);  /* an equal write is a no-op */
        return 0;
    }
    fdk_value_clear(&p->props[index]);
    p->props[index] = candidate;

    if (p->freeze > 0) {
        /* grouped: queue the first change of this property */
        for (int i = 0; i < p->n_queued; i++)
            if (p->notify_queue[i] == index)
                return 0;
        if (p->n_queued == p->cap_queued) {
            int cap = p->cap_queued ? p->cap_queued * 2 : 8;
            int *grown =
                realloc(p->notify_queue, sizeof(int) * (size_t)cap);
            if (!grown) {  /* the value changed; the notify is lost —
                            * say so instead of failing the write */
                fdk__set_error("fdk_object_set_property: the notify "
                               "queue is out of memory");
                return 0;
            }
            p->notify_queue = grown;
            p->cap_queued = cap;
        }
        p->notify_queue[p->n_queued++] = index;
        return 0;
    }
    emit_notify(obj, index, pi->name);
    return 0;
}

int fdk_object_set_property(fdk_object *obj, const char *name,
                            const fdk_value *v)
{
    if (!obj || !name || !v) {
        fdk__set_error("fdk_object_set_property: bad argument");
        return -1;
    }
    int index = fdk_type_find_property(obj->_class->type, name);
    if (index < 0) {
        fdk__set_error("fdk_object_set_property: %s has no property "
                       "\"%s\"", fdk_type_name(obj->_class->type),
                       name);
        return -1;
    }
    return prop_set_index(obj, index, v);
}

int fdk_object_get_property(const fdk_object *obj, const char *name,
                            fdk_value *out)
{
    if (!obj || !name || !out) {
        fdk__set_error("fdk_object_get_property: bad argument");
        return -1;
    }
    int index = fdk_type_find_property(obj->_class->type, name);
    if (index < 0) {
        fdk__set_error("fdk_object_get_property: %s has no property "
                       "\"%s\"", fdk_type_name(obj->_class->type),
                       name);
        return -1;
    }
    return prop_get_index(obj, index, out);
}

int fdk_object_freeze_notify(fdk_object *obj)
{
    if (!obj) {
        fdk__set_error("fdk_object_freeze_notify: bad argument");
        return -1;
    }
    fdk__obj_priv(obj)->freeze++;
    return 0;
}

int fdk_object_thaw_notify(fdk_object *obj)
{
    if (!obj) {
        fdk__set_error("fdk_object_thaw_notify: bad argument");
        return -1;
    }
    fdk_object_priv *p = fdk__obj_priv(obj);
    if (p->freeze == 0) {
        fdk__set_error("fdk_object_thaw_notify: not frozen");
        return -1;
    }
    if (--p->freeze > 0)
        return 0;  /* only the outermost thaw emits */

    /* take the queue first: a handler may freeze again and start a
     * fresh queue while these emit */
    int n = p->n_queued;
    int *queue = p->notify_queue;
    p->notify_queue = NULL;
    p->n_queued = p->cap_queued = 0;

    for (int i = 0; i < n; i++) {
        const fdk_property_info *pi =
            fdk__type_prop(obj->_class->type, queue[i]);
        if (pi)
            emit_notify(obj, queue[i], pi->name);
    }
    free(queue);
    return 0;
}

/* -------------------------------------------------------------- bindings */

static void binding_finalize(fdk_object *obj, void *class);

/* the binding object: struct fdk_binding IS this layout (fdk_object
 * first), so fdk_binding* casts straight to it */
struct fdk_binding {
    fdk_object object;      /* must be first */
    fdk_object *src, *tgt;  /* borrowed: lifetime via the destroy
                             * notifications below */
    int src_prop, tgt_prop; /* chain-canonical indexes */
    uint64_t src_conn, tgt_conn;  /* "notify" connection ids */
    uint64_t src_note, tgt_note;  /* destroy notification ids */
    fdk_binding_transform fn;
    void *user;
    bool bidi, busy, unbound;
};
typedef struct fdk_binding binding_obj;

static fdk_type_id binding_type(void)
{
    static fdk_type_id id;
    if (id == FDK_TYPE_INVALID) {
        id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_binding",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(binding_obj),
            .finalize = binding_finalize,
        });
    }
    return id;
}

static void binding_finalize(fdk_object *obj, void *class)
{
    (void)class;
    fdk_binding_unbind((fdk_binding *)obj);
}

/* one direction: from -> to. Failures (a transform declining, the
 * far side's validation) drop the update; the error string says
 * why. The busy flag keeps a bidirectional pair from ping-ponging. */
static void binding_sync(binding_obj *b, fdk_object *from,
                         fdk_object *to, int from_prop, int to_prop)
{
    if (b->busy || b->unbound)
        return;
    b->busy = true;
    fdk_value in = { 0 }, out = { 0 };
    if (prop_get_index(from, from_prop, &in) == 0) {
        const fdk_value *send = &in;
        bool owned = false;
        if (b->fn) {
            if (b->fn(&in, &out, b->user))
                send = &out;  /* the transform filled out */
            else
                send = NULL;  /* declined this update */
            owned = true;
        }
        if (send && prop_set_index(to, to_prop, send) != 0) {
            /* the far side refused: the update is dropped, the
             * error string says why */
            (void)0;
        }
        if (owned)
            fdk_value_clear(&out);
        fdk_value_clear(&in);
    }
    b->busy = false;
}

static void on_src_notify(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)event;
    binding_obj *b = user;
    if (b->unbound)
        return;
    binding_sync(b, b->src, b->tgt, b->src_prop, b->tgt_prop);
}

static void on_tgt_notify(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)event;
    binding_obj *b = user;
    if (b->unbound || !b->bidi)
        return;
    binding_sync(b, b->tgt, b->src, b->tgt_prop, b->src_prop);
}

/* an endpoint died: unbind. That disconnects both sides — including
 * from this dying endpoint, whose lists are intact and whose
 * notification iteration object.c snapshots — and drops the
 * binding's internal self-reference */
static void endpoint_died(fdk_object *dead, void *user)
{
    (void)dead;
    fdk_binding_unbind((fdk_binding *)user);
}

void fdk_binding_unbind(fdk_binding *b)
{
    if (!b)
        return;
    binding_obj *bo = (binding_obj *)b;
    if (bo->unbound)
        return;
    bo->unbound = true;
    if (bo->src) {
        fdk_signal_disconnect(bo->src, bo->src_conn);
        fdk_object_remove_destroy_notify(bo->src, bo->src_note);
        bo->src = NULL;
    }
    if (bo->tgt) {
        fdk_signal_disconnect(bo->tgt, bo->tgt_conn);
        fdk_object_remove_destroy_notify(bo->tgt, bo->tgt_note);
        bo->tgt = NULL;
    }
    /* drop the internal self-reference: an unbound binding is
     * inert, so nothing (endpoint death) will ever release it. The
     * application's reference remains the only one; when unbind is
     * called from the finalize path the unref is absorbed by the
     * running destruction sequence (refs == 0 there). */
    fdk_object_unref((fdk_object *)b);
}

fdk_binding *fdk_binding_new(fdk_object *source,
                             const char *source_property,
                             fdk_object *target,
                             const char *target_property,
                             bool bidirectional,
                             fdk_binding_transform transform,
                             void *user)
{
    if (!source || !target || !source_property || !target_property) {
        fdk__set_error("fdk_binding_new: bad argument");
        return NULL;
    }
    fdk_object_priv *sp = fdk__obj_priv(source);
    fdk_object_priv *tp = fdk__obj_priv(target);
    if ((sp->flags | tp->flags) & OF_DYING) {
        fdk__set_error("fdk_binding_new: an endpoint is being "
                       "destroyed");
        return NULL;
    }
    int src_prop =
        fdk_type_find_property(source->_class->type, source_property);
    int tgt_prop =
        fdk_type_find_property(target->_class->type, target_property);
    if (src_prop < 0 || tgt_prop < 0) {
        fdk__set_error("fdk_binding_new: unknown property \"%s\" or "
                       "\"%s\"", source_property, target_property);
        return NULL;
    }
    const fdk_property_info *spi =
        fdk__type_prop(source->_class->type, src_prop);
    const fdk_property_info *tpi =
        fdk__type_prop(target->_class->type, tgt_prop);
    /* the sync directions the flags must allow */
    if (!(spi->flags & FDK_PROP_READ) ||
        !(tpi->flags & FDK_PROP_WRITE) ||
        (bidirectional && (!(tpi->flags & FDK_PROP_READ) ||
                           !(spi->flags & FDK_PROP_WRITE)))) {
        fdk__set_error("fdk_binding_new: the flags of \"%s\"/\"%s\" "
                       "do not allow the sync direction(s)",
                       source_property, target_property);
        return NULL;
    }
    if (!transform && spi->type != tpi->type) {
        fdk__set_error("fdk_binding_new: \"%s\" (type %d) and \"%s\" "
                       "(type %d) need a transform to sync",
                       source_property, (int)spi->type,
                       target_property, (int)tpi->type);
        return NULL;
    }

    binding_obj *b = (binding_obj *)fdk_object_new(binding_type());
    if (!b)
        return NULL;
    /* the internal self-reference, taken up front so the failure
     * path below can unbind (which drops it) and unref without
     * underflowing; it keeps an unbound binding alive across
     * endpoint death until the application unrefs it */
    fdk_object_ref(&b->object);
    b->src = source;
    b->tgt = target;
    b->src_prop = src_prop;
    b->tgt_prop = tgt_prop;
    b->fn = transform;
    b->user = user;
    b->bidi = bidirectional;
    char sig[110];
    snprintf(sig, sizeof(sig), "notify::%s", source_property);
    b->src_conn = fdk_signal_connect(source, sig, on_src_notify, b);
    b->src_note = fdk_object_add_destroy_notify(source, endpoint_died,
                                                &b->object);
    if (bidirectional) {
        char tsig[110];
        snprintf(tsig, sizeof(tsig), "notify::%s", target_property);
        b->tgt_conn = fdk_signal_connect(target, tsig, on_tgt_notify, b);
        b->tgt_note =
            fdk_object_add_destroy_notify(target, endpoint_died,
                                          &b->object);
    }
    if (!b->src_conn || !b->src_note ||
        (bidirectional && (!b->tgt_conn || !b->tgt_note))) {
        fdk__set_error("fdk_binding_new: connection failed");
        fdk_binding_unbind((fdk_binding *)b);  /* drops the internal */
        fdk_object_unref(&b->object);           /* and the creation's */
        return NULL;
    }

    /* the initial sync: target <- source */
    binding_sync(b, source, target, src_prop, tgt_prop);
    return (fdk_binding *)b;  /* &b->object: the first member */
}

/* ------------------------------------------------------------- expressions */

/* A property computed from other properties: a many-to-one binding.
 * Modeled on the binding's ownership (no endpoint references, a
 * stable per-source watch node so the destroy notifications never
 * go stale through a realloc, an internal self-reference dropped at
 * unbind), with one difference: a SOURCE dying only removes that
 * source — the expression keeps watching the others. */

typedef struct expr_watch expr_watch;

typedef struct {
    fdk_object object;    /* must be first */
    fdk_object *target;   /* borrowed */
    int target_prop;
    uint64_t target_note;
    fdk_expression_fn evaluate;
    void *user;
    expr_watch *watches;  /* newest first */
    int n_watches;
    bool busy, unbound;
} expr_obj;

/* the stable per-source node: its address never changes, so the
 * destroy notifications registered against it never go stale */
struct expr_watch {
    struct expr_watch *next;
    expr_obj *x;          /* back pointer */
    fdk_object *obj;      /* borrowed: lifetime via note */
    int prop;             /* chain-canonical index */
    uint64_t conn;        /* the "notify::prop" connection */
    uint64_t note;        /* the destroy notification */
};

static void expr_finalize(fdk_object *obj, void *class);
static void expr_recompute(expr_obj *x);

static fdk_type_id expr_type(void)
{
    static fdk_type_id id;
    if (id == FDK_TYPE_INVALID) {
        id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION,
            .name = "fdk_expression",
            .parent = FDK_TYPE_OBJECT,
            .instance_size = sizeof(expr_obj),
            .finalize = expr_finalize,
        });
    }
    return id;
}

static void expr_finalize(fdk_object *obj, void *class)
{
    (void)class;
    fdk_expression_unbind((fdk_expression *)obj);
}

static void expr_watch_free(expr_obj *x, expr_watch *w)
{
    /* disconnect from a possibly-dying source: object.c snapshots
     * the notification iteration, and the signal list is intact */
    fdk_signal_disconnect(w->obj, w->conn);
    fdk_object_remove_destroy_notify(w->obj, w->note);
    for (expr_watch **pp = &x->watches; *pp; pp = &(*pp)->next)
        if (*pp == w) {
            *pp = w->next;
            break;
        }
    x->n_watches--;
    free(w);
}

/* one source died: only that source goes, the others keep
 * watching (object.c snapshots the notification iteration, so the
 * disconnect inside expr_watch_free is safe) */
static void expr_source_died(fdk_object *dead, void *user)
{
    (void)dead;
    expr_watch *w = user;
    expr_watch_free(w->x, w);
}

/* the target died: the whole expression unbinds */
static void expr_target_died(fdk_object *dead, void *user)
{
    (void)dead;
    fdk_expression_unbind((fdk_expression *)user);
}

static void on_source_notify(fdk_object *sender, void *event,
                             void *user)
{
    (void)sender; (void)event;
    expr_obj *x = user;
    if (!x->unbound)
        expr_recompute(x);
}

static void expr_recompute(expr_obj *x)
{
    if (x->busy || x->unbound)
        return;
    x->busy = true;
    int n = x->n_watches;
    if (n > 0) {
        fdk_value *vals = calloc((size_t)n, sizeof(*vals));
        const fdk_value **ptrs = calloc((size_t)n, sizeof(*ptrs));
        if (vals && ptrs) {
            int i = 0;
            for (expr_watch *w = x->watches; w; w = w->next, i++) {
                ptrs[i] = &vals[i];
                if (prop_get_index(w->obj, w->prop, &vals[i]) != 0)
                    memset(&vals[i], 0, sizeof(vals[i]));  /* NONE */
            }
            fdk_value out;
            memset(&out, 0, sizeof(out));
            if (x->evaluate(ptrs, n, &out, x->user))
                prop_set_index(x->target, x->target_prop, &out);
            fdk_value_clear(&out);
            for (i = 0; i < n; i++)
                fdk_value_clear(&vals[i]);
        } else {
            fdk__set_error("fdk_expression: out of memory");
        }
        free(vals);
        free(ptrs);
    } else {
        /* no sources yet: evaluate over an empty array */
        fdk_value out;
        memset(&out, 0, sizeof(out));
        if (x->evaluate(NULL, 0, &out, x->user))
            prop_set_index(x->target, x->target_prop, &out);
        fdk_value_clear(&out);
    }
    x->busy = false;
}

fdk_expression *fdk_expression_new(fdk_object *target,
                                   const char *target_property,
                                   fdk_expression_fn evaluate,
                                   void *user)
{
    if (!target || !target_property || !evaluate) {
        fdk__set_error("fdk_expression_new: bad argument");
        return NULL;
    }
    if (fdk__obj_priv(target)->flags & OF_DYING) {
        fdk__set_error("fdk_expression_new: the target is being "
                       "destroyed");
        return NULL;
    }
    int target_prop =
        fdk_type_find_property(target->_class->type, target_property);
    const fdk_property_info *tpi =
        fdk__type_prop(target->_class->type, target_prop);
    if (target_prop < 0 || !tpi || !(tpi->flags & FDK_PROP_WRITE)) {
        fdk__set_error("fdk_expression_new: \"%s\" is not a writable "
                       "property of the target", target_property);
        return NULL;
    }
    expr_obj *x = (expr_obj *)fdk_object_new(expr_type());
    if (!x)
        return NULL;
    fdk_object_ref(&x->object);  /* the internal self-reference */
    x->target = target;
    x->target_prop = target_prop;
    x->evaluate = evaluate;
    x->user = user;
    x->target_note = fdk_object_add_destroy_notify(target,
                                                   expr_target_died,
                                                   &x->object);
    if (!x->target_note) {
        fdk__set_error("fdk_expression_new: connection failed");
        fdk_object_unref(&x->object);
        fdk_object_unref(&x->object);
        return NULL;
    }
    return (fdk_expression *)x;
}

int fdk_expression_add_source(fdk_expression *expr, fdk_object *source,
                              const char *source_property)
{
    if (!expr || !source || !source_property) {
        fdk__set_error("fdk_expression_add_source: bad argument");
        return -1;
    }
    expr_obj *x = (expr_obj *)expr;
    if (x->unbound) {
        fdk__set_error("fdk_expression_add_source: the expression "
                       "is unbound");
        return -1;
    }
    if (fdk__obj_priv(source)->flags & OF_DYING) {
        fdk__set_error("fdk_expression_add_source: the source is "
                       "being destroyed");
        return -1;
    }
    int prop =
        fdk_type_find_property(source->_class->type, source_property);
    const fdk_property_info *pi =
        fdk__type_prop(source->_class->type, prop);
    if (prop < 0 || !pi || !(pi->flags & FDK_PROP_READ)) {
        fdk__set_error("fdk_expression_add_source: \"%s\" is not a "
                       "readable property of the source",
                       source_property);
        return -1;
    }
    expr_watch *w = calloc(1, sizeof(*w));
    if (!w) {
        fdk__set_error("fdk_expression_add_source: out of memory");
        return -1;
    }
    w->x = x;
    w->obj = source;
    w->prop = prop;
    w->next = x->watches;
    x->watches = w;
    x->n_watches++;

    char sig[110];
    snprintf(sig, sizeof(sig), "notify::%s", source_property);
    w->conn = fdk_signal_connect(source, sig, on_source_notify, x);
    w->note = fdk_object_add_destroy_notify(source, expr_source_died,
                                            w);
    if (!w->conn || !w->note) {
        fdk__set_error("fdk_expression_add_source: connection "
                       "failed");
        expr_watch_free(x, w);  /* frees the node, restores the list */
        return -1;
    }
    /* converge: re-evaluate with the new source included */
    expr_recompute(x);
    return 0;
}

void fdk_expression_unbind(fdk_expression *expr)
{
    if (!expr)
        return;
    expr_obj *x = (expr_obj *)expr;
    if (x->unbound)
        return;
    x->unbound = true;
    while (x->watches)
        expr_watch_free(x, x->watches);
    if (x->target) {
        fdk_object_remove_destroy_notify(x->target, x->target_note);
        x->target = NULL;
    }
    /* drop the internal self-reference: nothing would ever release
     * an unbound expression otherwise (absorbed when unbind runs
     * from the finalize path) */
    fdk_object_unref(&x->object);
}
