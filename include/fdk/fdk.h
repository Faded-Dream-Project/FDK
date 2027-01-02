/*
 * FDK — Faded Dream Toolkit
 * Public C API. Phases 1–7 plus the widget-system sessions: heap text,
 * dynamic children, layout (margin/min-max/weights/overlay/flow/
 * scrolled), entry/list/tree/table/calendar and the C widget set,
 * plus window management (fullscreen/icon/position/outputs — the
 * D2 additions) and the focus/enter/leave/click-count/key-repeat
 * events. The version string reports the real library version.
 *
 * Design contract (see README "Design rules"):
 *   - raw C11 only, no C++, one library, minimal dependencies;
 *   - one header exposes the whole toolkit;
 *   - everything is pull-based: draw into a canvas, then present.
 *
 * Typical application loop:
 *
 *     fdk_init(FDK_PLATFORM_AUTO);
 *     fdk_window *win = fdk_window_create(&desc);
 *     fdk_event ev;
 *     while (!fdk_window_should_close(win)) {
 *         fdk_canvas *cv = fdk_window_canvas(win);
 *         ... draw ...
 *         fdk_window_present(win);
 *         if (!fdk_wait_event(&ev, -1)) break;
 *     }
 *     fdk_window_destroy(win);
 *     fdk_shutdown();
 */
#ifndef FDK_H
#define FDK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* FDK_API marks the public ABI (the fdk_* functions below): the
 * library is compiled with -fvisibility=hidden, so nothing outside
 * this list is exported from libfdk.so. Before that rule the toolkit's
 * dlsym'd libwayland pointers (named exactly wl_display_connect and
 * friends) were exported and silently interposed the real
 * libwayland-client in any process that linked both — see
 * tests/wl_clash.c. */
#if defined(_WIN32)
#  if defined(FDK_BUILD)        /* building the DLL: export */
#    define FDK_API __declspec(dllexport)
#  elif defined(FDK_USE_DLL)    /* consuming the DLL: import */
#    define FDK_API __declspec(dllimport)
#  else                         /* the static .a: nothing needed */
#    define FDK_API
#  endif
#else
#  define FDK_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- version */

#define FDK_VERSION_MAJOR 0
#define FDK_VERSION_MINOR 3
#define FDK_VERSION_PATCH 0

/* "FDK 0.1.0 (x11)" style string, static storage. */
FDK_API const char *fdk_version_string(void);
/* (major << 16) | (minor << 8) | patch */
FDK_API uint32_t fdk_version_number(void);

/* ---------------------------------------------------------------- platform */

typedef enum {
    FDK_PLATFORM_AUTO = 0, /* the platform's native path: Win32 on
                            * Windows, Wayland when WAYLAND_DISPLAY is
                            * set, else X11 */
    FDK_PLATFORM_X11,
    FDK_PLATFORM_WAYLAND,
    FDK_PLATFORM_WIN32,
} fdk_platform;

/*
 * Client-side decorations (CSD). FDK draws its own window chrome — a
 * title bar with the title text and minimize/maximize/close buttons,
 * drag-to-move, and edge/corner resize zones with the right cursors —
 * instead of taking whatever the window manager paints around the
 * window. X11 asks the WM not to decorate (the Motif hints Openbox
 * honors) and moves/resizes through the EWMH _NET_WM_MOVERESIZE
 * protocol, with a direct move/resize drag when no WM answers; Wayland
 * requests client-side mode through zxdg_decoration_manager_v1 and
 * drives interactive move/resize through xdg_toplevel, as the protocol
 * requires. DEFAULT follows the FDK_CSD environment variable (CSD is
 * on unless it is "0"); on Windows DEFAULT always selects FDK's chrome
 * because the native caption cannot be styled to match it.
 */
typedef enum {
    FDK_CSD_DEFAULT = 0, /* follow FDK_CSD (on unless it is "0") */
    FDK_CSD_OFF,         /* no chrome: the canvas is the whole window  */
    FDK_CSD_ON,          /* FDK draws the title bar and resize edges    */
} fdk_csd_mode;

/*
 * Initialize FDK. Returns 0 on success, -1 on failure (see fdk_last_error()).
 * `preferred` selects a backend; FDK_PLATFORM_AUTO probes Wayland first and
 * falls back to X11. The FDK_BACKEND=x11|wayland environment variable
 * overrides the argument. Calling twice is a no-op.
 */
FDK_API int fdk_init(fdk_platform preferred);

/* Destroy all windows and tear down the backend. Always safe to call. */
FDK_API void fdk_shutdown(void);

/* "x11", "wayland" or "none" before fdk_init(). */
FDK_API const char *fdk_backend_name(void);

/* B10: what the current backend can do — the audit in one call. Ask
 * before using a native feature; an unsupported one fails honestly
 * (fdk_last_error names the backend and the operation), and this
 * answers the same question without trying. macOS is the Phase 9
 * skeleton and reports nothing. The current matrix:
 *
 *                         X11    Wayland   Win32
 *   NATIVE_WRAP            y       y        y
 *   NATIVE_EMBED           y       n        y
 *   ACTIVATION             y       y        y
 *   PRIMARY_SELECTION      y       y        n
 *   DND                    y       y        y
 *   DND_ACTIONS            y       y        n
 *   DRAG_PREVIEW           y       y        n
 *   FILE_PROMISES          y       n        n   (X11 XDS; no wl equivalent)
 *   CLIPBOARD_MANAGER      y       n        n   (wl: the compositor owns it)
 *   OCCLUSION_EVENTS       y       y        n
 *   DISPLAY_RECONNECT      y       n        n
 *   STACKING               y       n        y
 *   WINDOW_GROUPING        y       n        y
 *   WORK_AREAS             y       n        y
 *   PER_MONITOR_SCALE      y       y        n   (X11 requires RandR 1.5)
 */
typedef enum {
    FDK_CAP_NATIVE_WRAP = 0,
    FDK_CAP_NATIVE_EMBED,
    FDK_CAP_ACTIVATION,
    FDK_CAP_PRIMARY_SELECTION,
    FDK_CAP_DND,
    FDK_CAP_DND_ACTIONS,
    FDK_CAP_DRAG_PREVIEW,
    FDK_CAP_CLIPBOARD_MANAGER,
    FDK_CAP_OCCLUSION_EVENTS,
    FDK_CAP_DISPLAY_RECONNECT,
    FDK_CAP_STACKING,
    FDK_CAP_WINDOW_GROUPING,
    FDK_CAP_WORK_AREAS,
    FDK_CAP_PER_MONITOR_SCALE,
    FDK_CAP_FILE_PROMISES,
    FDK_CAP_COUNT_
} fdk_capability;

FDK_API bool fdk_backend_supports(fdk_capability cap);

/* B11: how many seats the session exposed (the Wayland registry may
 * name several; X11 and Windows have exactly one). Input events
 * carry their seat in fdk_event.seat. FDK tracks one pointer and one
 * keyboard focus at a time — the last seat to act owns them — which
 * matches the single-widget interaction model; the seat field is the
 * full per-event truth. */
FDK_API int fdk_input_seat_count(void);

/* Description of the most recent failure; "" when there was none. */
FDK_API const char *fdk_last_error(void);

/* Monotonic milliseconds since fdk_init(); use for animation timing. */
FDK_API uint64_t fdk_time_ms(void);
/* The same clock in microseconds: frame timing (fdk_frame_times). */
FDK_API uint64_t fdk_time_us(void);

/* ------------------------------------------------------------- object ---
 * Phase 1 core architecture: the object system (docs/abi.md §6).
 *
 * A runtime type registry lets applications define subclasses of
 * fdk_object without macros or code generation:
 *
 *     typedef struct { fdk_object object; int level; } counter_obj;
 *     typedef struct { void (*changed)(fdk_object *, int); } counter_class;
 *
 *     fdk_type_id counter_type = fdk_type_register(&(fdk_type_info){
 *         .abi_version = FDK_TYPE_INFO_VERSION,
 *         .name = "Counter",
 *         .parent = FDK_TYPE_OBJECT,
 *         .instance_size = sizeof(counter_obj),
 *         .class_size = sizeof(counter_class),
 *         .class_init = counter_class_init,
 *         .instance_init = counter_init,
 *         .finalize = counter_fini,
 *     });
 *     fdk_object *o = fdk_object_new(counter_type);
 *
 * Instances start with one reference. fdk_object_unref releases it;
 * when it reaches zero the destruction sequence runs (below). The
 * system works without fdk_init() — it is foundation, not backend.
 *
 * The registry also registers interfaces (types with no instances,
 * just a vtable): a class lists them in `implements` and every
 * instance is queryable through fdk_object_interface().
 *
 * Threading: fdk_object_ref/unref are safe from any thread (the
 * counter is atomic); the thread that drops the last reference runs
 * the destruction sequence, so arrange final unrefs on the main
 * thread when teardown touches main-thread state. Type registration
 * and everything else (signals, parents, data) is main-thread API.
 */

/* runtime type handle: small, stable for the process lifetime */
typedef uint32_t fdk_type_id;
#define FDK_TYPE_INVALID 0u
#define FDK_TYPE_OBJECT  1u /* the pre-registered root class */

typedef struct fdk_object fdk_object; /* below; callbacks need it */

/* the registration descriptor (docs/abi.md §1.2: append-only, the
 * first member is the version, tail members may be added by the
 * library — initialize with designated initializers). FDK copies
 * everything, including the name and the implements array. */
#define FDK_TYPE_INFO_VERSION 1u
typedef struct {
    unsigned abi_version; /* FDK_TYPE_INFO_VERSION */
    const char *name;     /* unique, case-sensitive; "" and NULL invalid */
    /* FDK_TYPE_OBJECT for a class; 0 registers an interface (then
     * instance_size must be 0 and class_size is the vtable size) */
    fdk_type_id parent;
    size_t instance_size; /* sizeof(subclass struct), >= sizeof(fdk_object) */
    size_t class_size;    /* the type's own class members; 0 is fine */
    /* ---- v1 tail; all optional ---- */
    const fdk_type_id *implements; /* interface ids, NULL when none */
    unsigned n_implements;         /* <= 64 */
    /* fills the type's own class members once, before the first
     * instance; `class` points at the type's own (zeroed) area */
    void (*class_init)(void *class, void *user);
    void *class_user; /* passed to class_init and interface_init */
    /* fills one implemented interface's vtable (the vtable of the
     * most-derived type that listed it); runs after every
     * class_init of the chain */
    void (*interface_init)(fdk_type_id iface, void *vtable, void *user);
    /* runs for each instance, root type first, most-derived last;
     * `class` is the type's own class area as in class_init */
    void (*instance_init)(fdk_object *obj, void *class, void *user);
    void *instance_user;
    /* runs at destruction, most-derived first, before the memory is
     * freed; `class` is the type's own class area */
    void (*finalize)(fdk_object *obj, void *class);
} fdk_type_info;

/* Register a type. Returns the new id, or FDK_TYPE_INVALID on a bad
 * descriptor (see fdk_last_error()). Types stay registered for the
 * process lifetime. Registering the same name again returns the
 * existing id (the static-initializer pattern). */
FDK_API fdk_type_id fdk_type_register(const fdk_type_info *info);

/* type queries (no lock; types never unregister) */
FDK_API const char *fdk_type_name(fdk_type_id type);
FDK_API fdk_type_id fdk_type_parent(fdk_type_id type);
/* true when `type` is `ancestor` or derives from it */
FDK_API bool fdk_type_is_a(fdk_type_id type, fdk_type_id ancestor);
/* true when the type (or an ancestor) implements `iface` */
FDK_API bool fdk_type_implements(fdk_type_id type, fdk_type_id iface);
/* the class-side area of `ancestor` (its own members, zeroed tail
 * when the ancestor declared none); NULL for an unregistered type */
FDK_API void *fdk_type_class_data(fdk_type_id type, fdk_type_id ancestor);
/* the resolved interface vtable for `type` (most-derived
 * implementation wins); NULL when not implemented */
FDK_API void *fdk_type_interface_data(fdk_type_id type, fdk_type_id iface);

/*
 * fdk_object is a frozen public struct (docs/abi.md §1.3): one
 * pointer, forever. Subclasses embed it by value as their first
 * member; everything else the object needs lives in a private area
 * the library appends after the subclass's own fields (one
 * allocation, freed together). Applications never write these
 * members.
 */
typedef struct fdk_object {
    const struct fdk_object_class *_class; /* internal */
} fdk_object;

/* the class root header (frozen, docs/abi.md §1.3), offset 0 of
 * every class allocation; read it through fdk_object_get_class() */
typedef struct fdk_object_class {
    fdk_type_id type;         /* this class's type id */
    fdk_type_id parent;       /* FDK_TYPE_INVALID at the root */
    const char *name;         /* owned by the library */
    size_t instance_size;     /* allocation size of instances */
} fdk_object_class;

/* Create an instance of a registered class type (refcount 1). NULL
 * for an interface type, an unregistered id or a too-small
 * instance_size (fdk_last_error() says which). */
FDK_API fdk_object *fdk_object_new(fdk_type_id type);
/* the instance's registered type */
FDK_API fdk_type_id fdk_object_type(const fdk_object *obj);

/* Take another reference (returns the object, NULL-safe). */
FDK_API fdk_object *fdk_object_ref(fdk_object *obj);
/*
 * Drop a reference. The thread that drops the last one runs the
 * destruction sequence, in this order:
 *   1. destruction notifications run, reverse registration order —
 *      a notification may take a reference and resurrect the object
 *      (then nothing else runs and the object stays alive);
 *   2. the object detaches from its parent and releases its
 *      children (each child loses the reference this object held);
 *   3. weak handles report NULL from now on;
 *   4. the finalize chain runs, most-derived type first; per-object
 *      data destroy callbacks run, then the memory is freed.
 * If a signal emission on this object is still running (a handler
 * unref'd the sender), the finalize step waits for it — the last
 * emission to finish frees the object (deferred disposal).
 */
FDK_API void fdk_object_unref(fdk_object *obj);

/* checked cast: `instance` unchanged when its type derives from
 * `type`, NULL otherwise. Passing anything but a live fdk_object is
 * undefined (there is no magic to detect it). */
FDK_API fdk_object *fdk_object_cast(void *instance, fdk_type_id type);
/* the class root header; NULL for a non-object */
FDK_API const fdk_object_class *fdk_object_get_class(const fdk_object *obj);
/* the class area of `ancestor` for this instance (NULL when the
 * instance is not an `ancestor`); cast it to the ancestor's own
 * class-member struct. Works with interface ids: the value is the
 * resolved interface vtable. */
FDK_API void *fdk_object_class_data(fdk_object *obj, fdk_type_id ancestor);
/* sugar for fdk_object_class_data with an interface id (the
 * resolved vtable, most-derived implementation) */
FDK_API void *fdk_object_interface(fdk_object *obj, fdk_type_id iface);

/* ------------------------------------------------------ object parents ---
 * Parent ownership: a parent holds one reference to each child.
 * set_parent(child, parent) takes that reference; detaching (a NULL
 * parent, a new parent, or the child's destruction) drops it. When
 * the parent is destroyed it releases every child. Creating a cycle
 * (parenting an object to its own descendant) fails with -1.
 * Returns 0, or -1 on a bad argument or a cycle. */
FDK_API int fdk_object_set_parent(fdk_object *child, fdk_object *parent);
FDK_API fdk_object *fdk_object_parent(const fdk_object *obj);
/* the number of owned children; NULL-safe */
FDK_API int fdk_object_n_children(const fdk_object *obj);
/* child at `index` (0..n-1), a borrowed reference; NULL when out of
 * range — children of a dying parent report 0 */
FDK_API fdk_object *fdk_object_child(const fdk_object *obj, int index);

/* --------------------------------------------------- weak and notify ---
 * Weak handles outlive the object: fdk_weak_get() returns the object
 * while it lives and NULL from the moment its destruction sequence
 * reaches step 3 (above). Safe from any thread. */
typedef struct fdk_weak fdk_weak;
FDK_API fdk_weak *fdk_weak_new(fdk_object *obj);
FDK_API fdk_object *fdk_weak_get(fdk_weak *w);
FDK_API void fdk_weak_destroy(fdk_weak *w); /* free the handle itself */

/* destruction notifications run at step 1 (above), reverse
 * registration order, on the object itself. Returns an id, or 0 on
 * a bad argument. */
typedef void (*fdk_destroy_notify)(fdk_object *dead, void *user);
FDK_API uint64_t fdk_object_add_destroy_notify(fdk_object *obj,
                                               fdk_destroy_notify fn,
                                               void *user);
FDK_API void fdk_object_remove_destroy_notify(fdk_object *obj, uint64_t id);

/* ----------------------------------------------------- per-object data ---
 * Keyed storage for pointers, with an optional destroy callback.
 * The key is copied. Setting a key again replaces the value (the
 * old destroy runs); a NULL value removes the entry. Destroy
 * callbacks run at teardown (reverse insertion order). */
FDK_API int fdk_object_set_data(fdk_object *obj, const char *key, void *data,
                                fdk_destroy_notify destroy);
FDK_API void *fdk_object_get_data(const fdk_object *obj, const char *key);

/* -------------------------------------------------------------- signals ---
 * Signals deliver to handlers in connection order. The detail
 * syntax is GTK's: connect "changed" to receive every "changed" and
 * "changed::level" emission; connect "changed::level" to receive
 * only that detail. A handler may disconnect itself, block or
 * unblock others, connect new handlers (they do not fire for the
 * emission in flight), emit again (nested emissions are safe) and
 * unref the sender (the object outlives the emission).
 *
 * IDs are unique per object. Main-thread API. */
typedef void (*fdk_signal_fn)(fdk_object *sender, void *event, void *user);
FDK_API uint64_t fdk_signal_connect(fdk_object *obj,
                                    const char *detailed_signal,
                                    fdk_signal_fn fn, void *user);
FDK_API void fdk_signal_disconnect(fdk_object *obj, uint64_t id);
/* block: nestable — block twice, unblock twice. Returns 0, or -1
 * when the id is unknown or not blocked (fdk_last_error()). */
FDK_API int fdk_signal_handler_block(fdk_object *obj, uint64_t id);
FDK_API int fdk_signal_handler_unblock(fdk_object *obj, uint64_t id);
/* emit and deliver (NULL obj or signal: false). Returns true when at
 * least one unblocked handler ran. */
FDK_API bool fdk_signal_emit(fdk_object *obj, const char *detailed_signal,
                             void *event);
FDK_API bool fdk_signal_has_handler(fdk_object *obj,
                                    const char *detailed_signal);
/* the number of live connections (blocked ones included) */
FDK_API int fdk_signal_n_handlers(fdk_object *obj);

/*
 * Scoped connections: one scope groups connections across many
 * objects and disconnects them all when the scope is destroyed.
 * The scope holds weak handles to the senders, so objects that died
 * first are simply pruned. An object may belong to many scopes.
 */
typedef struct fdk_signal_scope fdk_signal_scope;
FDK_API fdk_signal_scope *fdk_signal_scope_new(void);
FDK_API void fdk_signal_scope_destroy(fdk_signal_scope *scope);
/* connect through the scope; the id is the per-object connection id
 * (0 on failure). Disconnecting by id leaves the scope entry dead
 * until the next prune or scope destruction. */
FDK_API uint64_t fdk_signal_scope_connect(fdk_signal_scope *scope,
                                          fdk_object *obj,
                                          const char *detailed_signal,
                                          fdk_signal_fn fn, void *user);
/* drop dead entries now (also happens on scope destruction) */
FDK_API void fdk_signal_scope_prune(fdk_signal_scope *scope);
/* the number of connections still tracked (dead-but-unpruned
 * included) */
FDK_API int fdk_signal_scope_n(fdk_signal_scope *scope);

/* ------------------------------------------------- values and properties ---
 * Phase 1 continuation: the typed-value layer (docs/abi.md §6.4).
 * An fdk_value is a variant holding one of a small set of types;
 * properties are named fdk_value slots installed on a TYPE (before
 * its first instance), every instance carries them with defaults,
 * and setting one emits "notify::name" through the signal system
 * above — connect "notify" for every property, "notify::level" for
 * one. Bindings keep two properties in sync.
 *
 * fdk_value is a plain value struct (docs/abi.md §1.3): callers
 * allocate it, but a value holding a string or an object OWNS that
 * pointer — copy with fdk_value_copy, release with fdk_value_clear,
 * never by struct assignment while it holds one.
 */

typedef enum {
    FDK_VALUE_NONE = 0,
    FDK_VALUE_BOOL,
    FDK_VALUE_INT,     /* int64_t */
    FDK_VALUE_DOUBLE,
    FDK_VALUE_STRING,  /* owned NUL-terminated UTF-8 copy */
    FDK_VALUE_OBJECT,  /* strong reference to an fdk_object */
} fdk_value_type;

typedef struct fdk_value {
    fdk_value_type type;
    union {
        bool b;
        int64_t i;
        double d;
        char *s;           /* FDK_VALUE_STRING: owned, NULL = NONE */
        fdk_object *o;     /* FDK_VALUE_OBJECT: owned reference */
    } v;
} fdk_value;

/* release what the value owns and make it FDK_VALUE_NONE */
FDK_API void fdk_value_clear(fdk_value *v);
/* deep copy (strings copied, objects re-referenced). dst must be a
 * fresh or cleared value. Returns 0, or -1 on a bad argument or
 * allocation failure (dst left cleared). */
FDK_API int fdk_value_copy(fdk_value *dst, const fdk_value *src);
/* type-sensitive: different types are unequal, strings compare with
 * strcmp, objects by identity */
FDK_API bool fdk_value_equal(const fdk_value *a, const fdk_value *b);

/* typed setters clear the old content first; the string setter
 * copies (NULL is FDK_VALUE_NONE), the object setter takes a
 * reference (NULL is FDK_VALUE_NONE). 0 on success, -1 on bad
 * arguments or allocation failure. */
FDK_API void fdk_value_set_bool(fdk_value *v, bool b);
FDK_API void fdk_value_set_int(fdk_value *v, int64_t i);
FDK_API void fdk_value_set_double(fdk_value *v, double d);
FDK_API int fdk_value_set_string(fdk_value *v, const char *utf8);
FDK_API int fdk_value_set_object(fdk_value *v, fdk_object *obj);

/* raw getters: the value when the type matches, the zero default of
 * the requested kind otherwise (never an error — check .type when
 * it matters) */
FDK_API bool fdk_value_get_bool(const fdk_value *v);
FDK_API int64_t fdk_value_get_int(const fdk_value *v);
FDK_API double fdk_value_get_double(const fdk_value *v);
FDK_API const char *fdk_value_get_string(const fdk_value *v);
FDK_API fdk_object *fdk_value_get_object(const fdk_value *v);

/* honest conversions: as_bool is numeric != 0 / non-empty string /
 * non-NULL object; as_int takes bool 0/1, double rounded to
 * nearest, string via strtoll (0 when unparsable); as_double
 * likewise. Wrong-type values convert, they do not fail. */
FDK_API bool fdk_value_as_bool(const fdk_value *v);
FDK_API int64_t fdk_value_as_int(const fdk_value *v);
FDK_API double fdk_value_as_double(const fdk_value *v);

/* serialization: "true"/"false", "%lld", "%.17g" (round-trip safe),
 * the string verbatim, objects as "object:<type-name>". Returns the
 * length written, or -1 when it does not fit cap (nothing written).
 * fdk_value_parse is the strict inverse: the WHOLE text must parse
 * into the requested type or it fails with -1 and leaves out
 * cleared. OBJECT never parses — object identity is not
 * serializable (the as_string form is informational). */
FDK_API int fdk_value_as_string(const fdk_value *v, char *buf,
                                size_t cap);
FDK_API int fdk_value_parse(fdk_value_type type, const char *text,
                            fdk_value *out);

/* ------------------------------------------------------------ properties ---
 * Install on a registered class type BEFORE its first instance (a
 * property adds per-instance storage; once an instance of the type
 * or a subtype exists, install fails with -1). Names are unique
 * along the whole inheritance chain — a subclass cannot redeclare a
 * parent name. Everything the descriptor references is copied
 * (including the string/object default and the doc).
 */
#define FDK_PROPERTY_VERSION 1u
enum {
    FDK_PROP_READ = 1,    /* get_property works on it */
    FDK_PROP_WRITE = 2,   /* set_property works on it */
};
typedef struct {
    unsigned abi_version;   /* FDK_PROPERTY_VERSION */
    const char *name;       /* unique along the chain, non-empty */
    fdk_value_type type;    /* the one type this property holds */
    unsigned flags;         /* FDK_PROP_READ and/or FDK_PROP_WRITE
                             * — at least one is required */
    fdk_value def;          /* the default: .type must equal type,
                             * or be FDK_VALUE_NONE for the type's
                             * zero value (0 / false / 0.0 / an
                             * owned empty string / no object) */
    /* optional: called with the candidate value BEFORE storing; it
     * may clamp in place, returning false rejects the write with
     * -1 (the stored value is untouched) */
    bool (*validate)(fdk_value *inout, void *user);
    void *user;             /* passed to validate */
    const char *doc;        /* optional; copied, kept for introspection */
} fdk_property_info;

FDK_API int fdk_type_install_property(fdk_type_id type,
                                      const fdk_property_info *info);
/* the whole chain's properties, root type first, install order
 * within a type; fdk_type_property returns the library-owned
 * descriptor (NULL for a bad index) */
FDK_API int fdk_type_n_properties(fdk_type_id type);
FDK_API const fdk_property_info *fdk_type_property(fdk_type_id type,
                                                   int index);
FDK_API int fdk_type_find_property(fdk_type_id type, const char *name);

/* the event passed to "notify" handlers: event points at one of
 * these for the duration of the handler call only */
typedef struct {
    int index;            /* the canonical property index */
    const char *name;     /* the property name */
} fdk_property_event;

/* Write a property: the value type must match the property type
 * (an OBJECT property also accepts FDK_VALUE_NONE, which clears
 * it), the value is deep-copied, validate runs first, equal writes
 * are no-ops (no notify), and a change emits "notify::name" —
 * unless notifications are frozen (below). Returns 0, or -1 with
 * fdk_last_error() for an unknown name, a type/flag mismatch or a
 * rejected validation. */
FDK_API int fdk_object_set_property(fdk_object *obj, const char *name,
                                    const fdk_value *v);
/* Read a property: out receives a deep copy the caller owns
 * (fdk_value_clear it; out is cleared first). 0, or -1 for an
 * unknown name or a write-only property. */
FDK_API int fdk_object_get_property(const fdk_object *obj,
                                    const char *name, fdk_value *out);

/* Grouped notifications (freeze/thaw): while frozen, property
 * writes change the value immediately but their "notify" emissions
 * wait. The first thaw at depth zero emits one "notify::name" per
 * changed property, in first-change order. freeze nests. Returns 0,
 * or -1 on a NULL object / unbalanced thaw (fdk_last_error()). */
FDK_API int fdk_object_freeze_notify(fdk_object *obj);
FDK_API int fdk_object_thaw_notify(fdk_object *obj);

/* -------------------------------------------------------------- bindings ---
 * Keep two properties in sync. The binding holds no references to
 * the endpoints: it survives them through destroy notifications and
 * unbinds itself when either dies (an unbound binding is inert but
 * still a live object — unref it when done). The returned binding
 * carries the application's reference; an internal one keeps it
 * alive across endpoint death, so unref it exactly once.
 *
 * The initial sync happens at creation (source -> target). Without
 * a transform the property types must match; with one, it receives
 * the source value and fills out (already cleared) — return false
 * to skip that update. bidirectional also syncs target -> source;
 * update loops are suppressed internally. Setting a property that
 * fails validation on the far side simply drops that update (see
 * fdk_last_error()).
 */
typedef struct fdk_binding fdk_binding;
typedef bool (*fdk_binding_transform)(const fdk_value *in,
                                      fdk_value *out, void *user);
FDK_API fdk_binding *fdk_binding_new(fdk_object *source,
                                     const char *source_property,
                                     fdk_object *target,
                                     const char *target_property,
                                     bool bidirectional,
                                     fdk_binding_transform transform,
                                     void *user);
/* disconnect and neutralize the binding; idempotent, also run
 * automatically at endpoint death and at the binding's finalize */
FDK_API void fdk_binding_unbind(fdk_binding *b);

/* ------------------------------------------------------------ expressions ---
 * A property computed from other properties (the GBinding
 * expression chain). The expression watches source properties and
 * writes the evaluated value to one target property — a many-to-one
 * binding. Ownership mirrors the binding's: the returned
 * expression carries the application's reference plus an internal
 * one dropped at unbind (or endpoint death), sources and the target
 * are borrowed through destroy notifications, and unref exactly
 * once. Every add_source re-evaluates, so adding the sources one by
 * one converges. evaluate fills out (already cleared) from the
 * source values and returns false to skip that update.
 */
typedef struct fdk_expression fdk_expression;
typedef bool (*fdk_expression_fn)(const fdk_value *const *sources,
                                  int n_sources, fdk_value *out,
                                  void *user);
FDK_API fdk_expression *fdk_expression_new(fdk_object *target,
                                           const char *target_property,
                                           fdk_expression_fn evaluate,
                                           void *user);
/* a source property must be readable; the target must be writable.
 * -1 (fdk_last_error()) for a bad argument, an unknown property,
 * wrong flags or a source added after unbind. Sources are watched
 * the moment they are added. */
FDK_API int fdk_expression_add_source(fdk_expression *expr,
                                      fdk_object *source,
                                      const char *source_property);
/* stop watching and neutralize; idempotent, also run at endpoint
 * death and at finalize */
FDK_API void fdk_expression_unbind(fdk_expression *expr);

/* ---------------------------------------------------------------- models ---
 * Shared data models (Phase 1): an ordered list of fdk_object items
 * behind one interface, so stores and proxy chains compose. Items
 * are plain fdk_objects; their PROPERTIES are the typed roles a
 * view reads. Every model emits "items-changed" (the event below)
 * with one emission per contiguous change hunk. Mutations are
 * main-thread; a background producer posts them through a main
 * context (see mainctx_demo).
 */

/* the interface vtable every list model implements */
#define FDK_LIST_MODEL_VERSION 1u
typedef struct {
    unsigned abi_version;
    int (*n_items)(fdk_object *self);
    fdk_object *(*item_at)(fdk_object *self, int position); /* borrowed */
    /* the item's persistent id: never reused, stable across
     * removals and reordering — the stable-identity handle */
    uint64_t (*id_at)(fdk_object *self, int position);
    int (*position_of)(fdk_object *self, uint64_t item_id);
} fdk_list_model_iface;

typedef struct {
    int position;    /* the hunk starts here */
    int removed;     /* how many went away */
    int added;       /* how many arrived */
    bool batch;      /* closing an edit transaction */
} fdk_list_change_event;

/* the shared interface type id (register your own models against
 * it: implements + interface_init filling the vtable) */
FDK_API fdk_type_id fdk_list_model_type(void);
/* the accessors: work on every implementer (store and proxies);
 * -1 / NULL with fdk_last_error() when the object does not
 * implement the interface */
FDK_API int fdk_list_n_items(fdk_object *model);
FDK_API fdk_object *fdk_list_item_at(fdk_object *model, int position);
FDK_API uint64_t fdk_list_id_at(fdk_object *model, int position);
FDK_API int fdk_list_position_of(fdk_object *model, uint64_t item_id);

/* ------------------------------------------------------------ list store ---
 * The concrete store: item references are taken and released, ids
 * are never reused, and mutations outside a batch each emit one
 * "items-changed". Drag moves preserve identity (the id travels
 * with the item).
 */
FDK_API fdk_object *fdk_list_store_new(void);
/* -1 (fdk_last_error()) for a bad position; item may not be NULL */
FDK_API int fdk_list_store_insert(fdk_object *store, int position,
                                  fdk_object *item);
FDK_API int fdk_list_store_append(fdk_object *store, fdk_object *item);
/* removes one item (its reference is dropped); -1 out of range */
FDK_API int fdk_list_store_remove(fdk_object *store, int position);
/* moves one item (identity preserved); -1 out of range */
FDK_API int fdk_list_store_move(fdk_object *store, int from, int to);
/* the batch primitive: replaces n_removed items at position with
 * the n_added new ones (their references are taken) */
FDK_API int fdk_list_store_splice(fdk_object *store, int position,
                                  int n_removed, fdk_object **added,
                                  int n_added);
/* edit transactions: mutations between begin and end are folded
 * into ONE combined "items-changed" at end (the smallest single
 * position/removed/added covering them, batch = true). Nesting is
 * allowed; the outermost end emits. */
FDK_API int fdk_list_store_begin(fdk_object *store);
FDK_API int fdk_list_store_end(fdk_object *store);

/* fetch-on-demand: append more items when a view needs them.
 * fetch returns false when the producer is exhausted (has_more
 * then stays false). fetch may post mutations to a main context
 * instead of appending synchronously — the model only needs the
 * mutations to arrive on its own thread. batch is a hint for how
 * many items one fetch call should add. */
typedef bool (*fdk_list_fetch_fn)(fdk_object *store, void *user);
FDK_API int fdk_list_store_set_fetch(fdk_object *store,
                                     fdk_list_fetch_fn fetch, int batch,
                                     void *user);
/* grow until at least min_items are present or the producer is
 * exhausted; returns the item count now */
FDK_API int fdk_list_store_need_more(fdk_object *store, int min_items);
FDK_API bool fdk_list_store_has_more(fdk_object *store);

/* ------------------------------------------------------------ list proxies ---
 * Composable models: each implements the list-model interface and
 * holds a STRONG reference to its base (the chain lives as long as
 * the top proxy). Base changes re-derive the mapping and emit
 * per-hunk "items-changed" diffs. Setting NULL fn/cmp detaches the
 * mapping (a pass-through). */
typedef bool (*fdk_list_filter_fn)(fdk_object *item, void *user);
FDK_API fdk_object *fdk_filter_model_new(fdk_object *base,
                                         fdk_list_filter_fn fn,
                                         void *user);
typedef int (*fdk_list_compare_fn)(fdk_object *a, fdk_object *b,
                                   void *user);
FDK_API fdk_object *fdk_sort_model_new(fdk_object *base,
                                       fdk_list_compare_fn cmp,
                                       void *user);
/* a fixed window over the base (offset..offset+n, clamped) */
FDK_API fdk_object *fdk_slice_model_new(fdk_object *base, int offset,
                                        int n);
FDK_API int fdk_slice_model_set_range(fdk_object *slice, int offset,
                                      int n);
/* the concatenation of n base models (flattening); the bases array
 * is copied, NULL entries skipped */
FDK_API fdk_object *fdk_join_model_new(fdk_object **bases, int n_bases);

/* --------------------------------------------------------------- selection ---
 * An independent selection over a list model: positions, not items
 * (it tracks the model's changes, shifting and dropping selections
 * as items come and go). "selection-changed" carries the event
 * below per op. */
typedef struct {
    int position;    /* the extent's start (0 when all) */
    int count;       /* positions in the extent */
    bool all;        /* a clear-all / select-all happened */
} fdk_selection_event;
FDK_API fdk_object *fdk_selection_new(fdk_object *model);
/* single mode: setting a position clears every other (the default
 * is multiple) */
FDK_API int fdk_selection_set_single(fdk_object *sel, bool single);
FDK_API bool fdk_selection_single(fdk_object *sel);
FDK_API int fdk_selection_set(fdk_object *sel, int position,
                              bool selected);
FDK_API int fdk_selection_toggle(fdk_object *sel, int position);
FDK_API int fdk_selection_select_range(fdk_object *sel, int from,
                                       int to, bool selected);
FDK_API int fdk_selection_clear(fdk_object *sel);
FDK_API int fdk_selection_all(fdk_object *sel);
FDK_API bool fdk_selection_is_selected(fdk_object *sel, int position);
FDK_API int fdk_selection_n_selected(fdk_object *sel);
/* iterate the selected positions in order: start with cookie 0;
 * returns the next cookie (0 = done) or -1 on a bad argument */
FDK_API int64_t fdk_selection_next(fdk_object *sel, int64_t cookie,
                                   int *position);

/* ------------------------------------------------------------ tree store ---
 * Hierarchical data: opaque nodes owned by the tree (handles are
 * borrowed — never freed by the app). "tree-changed" fires per
 * child-list change of one node, with the event below. Expansion
 * is data (the view honors it). */
typedef struct fdk_tree_node fdk_tree_node;
typedef struct {
    fdk_tree_node *node;   /* whose children changed (NULL = root */
    int position;          /* list) */
    int removed;
    int added;
} fdk_tree_change_event;
FDK_API fdk_object *fdk_tree_store_new(void);
FDK_API fdk_tree_node *fdk_tree_root(fdk_object *tree);
FDK_API fdk_tree_node *fdk_tree_insert_child(fdk_object *tree,
                                             fdk_tree_node *parent,
                                             int position,
                                             fdk_object *item);
FDK_API int fdk_tree_remove_child(fdk_object *tree,
                                  fdk_tree_node *parent, int position);
FDK_API int fdk_tree_n_children(fdk_object *tree, fdk_tree_node *node);
FDK_API fdk_tree_node *fdk_tree_child(fdk_object *tree,
                                      fdk_tree_node *node, int position);
FDK_API fdk_object *fdk_tree_item(fdk_object *tree, fdk_tree_node *node);
FDK_API fdk_tree_node *fdk_tree_parent(fdk_object *tree,
                                       fdk_tree_node *node);
FDK_API int fdk_tree_set_expanded(fdk_object *tree, fdk_tree_node *node,
                                  bool expanded);
FDK_API bool fdk_tree_expanded(fdk_object *tree, fdk_tree_node *node);

/* ---------------------------------------------------------- item factory ---
 * Recycled cells for views: acquire returns a bound cell (pooled
 * when available, created when not); release unbinds it and pools
 * it; flush runs teardown on every pooled cell. The cell type is
 * the view's (a widget struct, a row handle...). Variable row
 * heights and scroll anchors are view-side state — the factory
 * only owns the cell lifecycle. */
typedef struct fdk_item_factory fdk_item_factory;
typedef void *(*fdk_factory_create_fn)(void *user);
typedef void (*fdk_factory_bind_fn)(void *cell, fdk_object *item,
                                    int position, void *user);
typedef void (*fdk_factory_unbind_fn)(void *cell, void *user);
typedef void (*fdk_factory_teardown_fn)(void *cell, void *user);
FDK_API fdk_item_factory *fdk_item_factory_new(fdk_factory_create_fn create,
                                               fdk_factory_bind_fn bind,
                                               fdk_factory_unbind_fn unbind,
                                               fdk_factory_teardown_fn teardown,
                                               void *user);
/* a bound cell (created or recycled); NULL on failure */
FDK_API void *fdk_item_factory_acquire(fdk_item_factory *f,
                                       fdk_object *item, int position);
/* unbind and pool; idempotent per cell is the caller's job */
FDK_API void fdk_item_factory_release(fdk_item_factory *f, void *cell);
/* teardown every pooled cell (the pool empties) */
FDK_API void fdk_item_factory_flush(fdk_item_factory *f);
FDK_API int fdk_item_factory_pooled(fdk_item_factory *f);

/* ----------------------------------------------------------------- colors */

/* fdk_color is 0xAARRGGBB, always alpha-first regardless of display. */
typedef uint32_t fdk_color;

#define FDK_RGB(r, g, b)                                                    \
    ((fdk_color)(255u) << 24 | (fdk_color)(uint8_t)(r) << 16 |              \
     (fdk_color)(uint8_t)(g) << 8 | (fdk_color)(uint8_t)(b))
#define FDK_RGBA(r, g, b, a)                                                 \
    ((fdk_color)(uint8_t)(a) << 24 | (fdk_color)(uint8_t)(r) << 16 |        \
     (fdk_color)(uint8_t)(g) << 8 | (fdk_color)(uint8_t)(b))

static inline uint8_t fdk_color_a(fdk_color c) { return (uint8_t)(c >> 24); }
static inline uint8_t fdk_color_r(fdk_color c) { return (uint8_t)(c >> 16); }
static inline uint8_t fdk_color_g(fdk_color c) { return (uint8_t)(c >> 8); }
static inline uint8_t fdk_color_b(fdk_color c) { return (uint8_t)c; }

/* Colour spaces. The canvas works in sRGB (IEC 61966-2-1) and every
 * fdk_color is an sRGB value; these functions bring colours and images
 * described in another space into it.
 *
 * fdk_color_in converts components in 0..1 of `space` (alpha in 0..1)
 * to the sRGB fdk_color: decoded to linear light with the space's
 * transfer function, mapped through the space's primaries and white
 * point (all below use D65) to the sRGB primaries, clipped to the sRGB
 * gamut channel by channel, and encoded with the sRGB curve. Clipping
 * is the documented limit: an out-of-gamut colour becomes the nearest
 * sRGB colour by channel, which can change its hue; there is no
 * perceptual gamut mapping.
 *
 * FDK_COLOR_REC2100_PQ carries HDR (BT.2020 primaries, SMPTE ST 2084
 * perceptual quantiser, 0..1 covering 0..10,000 cd/m²). It is tone
 * mapped for an SDR output: linear light is scaled so that the
 * reference diffuse white of ITU-R BT.2408 (203 cd/m²) becomes sRGB
 * white, and anything brighter clips to white — an 8-bit SDR canvas
 * has no headroom for highlights, so their detail is lost (a display
 * with HDR output would show it; FDK has none). fdk_color_out is the
 * inverse for the non-HDR spaces only (false for PQ: the tone map is
 * not reversible).
 *
 * Images are straight-alpha ARGB8888 in sRGB. fdk_image_convert takes
 * an image whose pixels are in `from` and rewrites them in sRGB in
 * place (the alpha is untouched), so the canvas draws it with the
 * colours the space describes. Wide-gamut and HDR output (a compositor
 * colour management protocol, a wide-gamut or HDR display) is not part
 * of this: FDK shows everything as sRGB, and that is unverified. */
typedef enum {
    FDK_COLOR_SRGB = 0,     /* the canvas's space */
    FDK_COLOR_LINEAR_SRGB,  /* sRGB primaries, linear light */
    FDK_COLOR_DISPLAY_P3,  /* DCI-P3 primaries, the sRGB curve */
    FDK_COLOR_ADOBE_RGB,   /* Adobe RGB (1998), gamma 2.19921875 */
    FDK_COLOR_REC2020,     /* BT.2020 primaries, BT.1886 gamma 2.4 */
    FDK_COLOR_REC2100_PQ,  /* BT.2020 primaries, ST 2084 PQ (HDR) */
    FDK_COLOR_COUNT
} fdk_color_space;
/* "sRGB", "linear sRGB", "Display P3", "Adobe RGB", "Rec. 2020",
 * "Rec. 2100 PQ"; false for an unknown space */
FDK_API bool fdk_color_space_name(fdk_color_space space, const char **name);
FDK_API fdk_color fdk_color_in(fdk_color_space space, double r, double g,
                               double b, double a);
/* an sRGB fdk_color as components of `space` (alpha 0..1) */
FDK_API bool fdk_color_out(fdk_color c, fdk_color_space space, double *r,
                           double *g, double *b, double *a);
/* rewrite the image's pixels from `from` into sRGB; 0 on success */
struct fdk_image;
FDK_API int fdk_image_convert(struct fdk_image *img, fdk_color_space from);

/* ----------------------------------------------------------------- window */

typedef struct fdk_window fdk_window;

/* B11: grab (or release) the server pointer for this window: all
 * pointer events go to it, even outside its bounds, until the
 * release or the window dies. X11 wraps XGrabPointer; Windows has
 * SetCapture; Wayland clients cannot grab (the compositor owns
 * grabs — drags and popups get implicit ones), so it fails honestly
 * there with fdk_last_error naming the backend. */
FDK_API int fdk_pointer_grab(fdk_window *win, bool grab);

/* B11: pointer constraints. LOCK pins the cursor to a point,
 * CONFINE keeps it inside the window's bounds; FDK_CONSTRAINT_NONE
 * releases. Wayland implements both through
 * zwp_pointer_constraints_v1 (activated and deactivated surface as
 * locked/unlocked and confined/unconfined events). X11 has no
 * protocol equivalent — it fails honestly with fdk_last_error
 * naming the backend (a grab is the nearest thing there). */
#define FDK_CONSTRAINT_NONE 0
#define FDK_CONSTRAINT_LOCK 1
#define FDK_CONSTRAINT_CONFINE 2
FDK_API int fdk_pointer_constraint(fdk_window *win, int mode);

/* B11: opt into relative pointer motion (raw deltas, no cursor
 * position — camera-style input). Wayland wires
 * zwp_relative_pointer_v1; its events arrive as
 * FDK_EVENT_POINTER_RELATIVE with as.motion.x/y carrying the dx/dy
 * in window-content pixels. X11 has no relative protocol here —
 * the call fails honestly with fdk_last_error naming the backend. */
FDK_API int fdk_pointer_relative(fdk_window *win, bool enable);

/* B11: the server's physical button map — buttons[i] is the
 * logical button the physical button i+1 produces (FDK_BUTTON_*).
 * fdk_pointer_button_map fills up to cap entries and returns the
 * map's length (0 when the backend does not know one; Xvfb's
 * default is 1,2,3). fdk_pointer_set_button_map writes it (X11
 * only, leniently — the server may refuse a map while buttons are
 * held); Wayland's buttons are the compositor's business, so set
 * fails honestly there with fdk_last_error naming the backend. */
FDK_API int fdk_pointer_button_map(unsigned char *buttons, int cap);
FDK_API int fdk_pointer_set_button_map(const unsigned char *buttons,
                                       int n);

/* B11: what the compositor actually activated — FDK_CONSTRAINT_NONE,
 * LOCK or CONFINE (the events update it; on X11 always NONE). */
FDK_API int fdk_pointer_constraint_state(fdk_window *win);
typedef struct fdk_widget fdk_widget; /* defined in the widgets section */
typedef struct fdk_canvas fdk_canvas;

typedef struct {
    int width;             /* initial content size, >= 1 (default 640)      */
    int height;            /* >= 1 (default 480)                            */
    const char *title;     /* UTF-8; NULL -> "FDK"                           */
    const char *app_id;    /* Wayland app-id / X11 WM_CLASS; NULL -> none   */
    int min_width;         /* 0 = no constraint (content pixels)            */
    int min_height;        /* 0 = no constraint                             */
    bool resizable;        /* default true                                   */
    fdk_csd_mode csd;      /* FDK-drawn title bar; default follows FDK_CSD  */
    /* A non-NULL parent requests a native popup. Anchor coordinates
     * are parent surface logical pixels, measured from its top left. */
    fdk_window *popup_parent;
    int anchor_x, anchor_y, anchor_width, anchor_height;
    /* The colour space of the window's canvas: FDK_COLOR_SRGB (the
     * default) or a wider one. On a Wayland compositor with the colour
     * management protocol that supports the space, the canvas then
     * stores its samples in that space (16 bits per channel, see the
     * canvases in a space section) and the compositor is told so; it
     * tone maps and maps to each output. Anywhere else the canvas is
     * the sRGB one and a colour outside its gamut clips: ask
     * fdk_window_color_space what the window got. Such a window draws
     * through the canvas, never through GL. */
    fdk_color_space color_space;
} fdk_window_desc;

/*
 * Create and show a window. Returns NULL on failure (fdk_last_error()).
 * The window starts with an all-black canvas sized width x height.
 */
FDK_API fdk_window *fdk_window_create(const fdk_window_desc *desc);

/* Destroy a window. NULL is a no-op. Windows are also destroyed by
 * fdk_shutdown(). */
FDK_API void fdk_window_destroy(fdk_window *win);

FDK_API void fdk_window_set_title(fdk_window *win, const char *title);
FDK_API void fdk_window_get_size(fdk_window *win, int *width, int *height);

/*
 * Turn FDK's client-side decorations on or off for an existing window.
 * The content keeps its size; the canvas (and the window on screen)
 * grows or shrinks by the chrome around it, and the app gets
 * FDK_EVENT_WINDOW_RESIZE. Also documents the desc.csd choice made at
 * creation. The default (FDK_CSD_DEFAULT) follows FDK_CSD: CSD is on
 * unless the variable is "0".
 */
FDK_API void fdk_window_set_csd(fdk_window *win, bool csd);
FDK_API bool fdk_window_csd(const fdk_window *win);

/*
 * The rectangle of the window's content (everything that is not FDK's
 * own chrome — the title bar and the resize edges), in canvas
 * coordinates. With CSD off this is the whole canvas. Apps that draw
 * the canvas directly should stay inside it; the widget tree fills it
 * automatically.
 */
FDK_API void fdk_window_content_rect(const fdk_window *win, int *x, int *y, int *w,
                             int *h);

/* True once the user (or the window manager) asked the window to close. */
FDK_API bool fdk_window_should_close(fdk_window *win);
/* the programmatic close (a menu's Quit, an app-initiated shutdown):
 * sets the same flag the window manager's close request sets. */
FDK_API void fdk_window_set_should_close(fdk_window *win);

/* Ask the window to close, as if the user clicked the close button. */
FDK_API void fdk_window_request_close(fdk_window *win);
/* Clear a delivered close request after a cancelled confirmation. */
FDK_API void fdk_window_cancel_close(fdk_window *win);

/*
 * Minimize (iconify) the window, and maximize / un-maximize it — the
 * same requests the CSD title bar's buttons make (X11: XIconifyWindow
 * and the EWMH _NET_WM_STATE message; Wayland: xdg_toplevel).
 * fdk_window_maximized() reports the platform-confirmed state.
 */
FDK_API void fdk_window_minimize(fdk_window *win);
FDK_API void fdk_window_set_maximized(fdk_window *win, bool maximize);
FDK_API bool fdk_window_maximized(const fdk_window *win);

/* ---------------------------------------------------------------- D2 ----
 * Window management beyond create/resize — all optional per platform
 * and every function RETURNS 0 on success, -1 when the platform
 * cannot do it (the reason sits in fdk_last_error()).
 *
 * fullscreen(): EWMH _NET_WM_STATE_FULLSCREEN on X11 (the geometry is
 *   remembered so toggling back restores it); on Wayland
 *   xdg_toplevel.set_fullscreen — the compositor configures the new
 *   size, so the next FDK_EVENT_WINDOW_RESIZE reports it.
 * set_icon(): 32-bit ARGB pixels, any size; X11 _NET_WM_ICON; the
 *   Wayland side is set through the freedesktop icon-controller
 *   protocol when the compositor offers it (no-op failure otherwise).
 * set_min_size()/set_max_size(): after creation; X11 applies ICCCM
 *   size hints; Wayland xdg_toplevel.set_min/max_size (the next
 *   configure respects them).
 * position()/get_position(): X11 moves the window; on Wayland the
 *   compositor owns the placement — fdk_last_error() says so and -1
 *   is returned (honest failure, never a pretend success).
 * set_always_on_top(): X11 _NET_WM_STATE_ABOVE; Wayland: failure
 *   (the compositor decides stacking).
 * set_transient_for(): the modal/transient-parent link — X11
 *   XSetTransientForHint, Wayland xdg_toplevel.set_parent; the modal
 *   grab is the toolkit's focus routing, so a dialog's parent stays
 *   interactive-free while the transient child runs.
 * set_opacity(): 0..1; X11 _NET_WM_WINDOW_OPACITY on ARGB-capable
 *   visuals (compositing WM) or a per-window opacity property the WM
 *   honors; failure with the reason otherwise.
 * outputs()/output_count()/output_at(): the monitor list with size
 *   and scale (wl_output on Wayland, Xinerama/RandR-free X11 via the
 *   root window geometry — one output on plain X11).
 * system_theme(): FDK_THEME_DARK, FDK_THEME_LIGHT or _UNKNOWN when
 *   the platform exposes no preference (X11: the resource/
 *   _NET color scheme; Wayland: read from the settings protocol if
 *   present).
 */
FDK_API int fdk_window_fullscreen(fdk_window *win, bool fullscreen);
FDK_API bool fdk_window_is_fullscreen(const fdk_window *win);
FDK_API int fdk_window_set_icon(fdk_window *win, const uint32_t *argb, int width,
                        int height);
FDK_API int fdk_window_set_min_size(fdk_window *win, int width, int height);
FDK_API int fdk_window_set_max_size(fdk_window *win, int width, int height);
FDK_API int fdk_window_set_position(fdk_window *win, int x, int y);
FDK_API int fdk_window_get_position(const fdk_window *win, int *x, int *y);
FDK_API int fdk_window_set_always_on_top(fdk_window *win, bool on_top);
enum { FDK_STATE_FOCUSED=1, FDK_STATE_MINIMIZED=2, FDK_STATE_MAXIMIZED=4,
       FDK_STATE_TILED=8, FDK_STATE_FULLSCREEN=16, FDK_STATE_SUSPENDED=32 };
FDK_API unsigned fdk_window_state(const fdk_window *win);
FDK_API int fdk_window_set_modal(fdk_window *dialog, fdk_window *parent);
/* Logical surface coordinates. Zero width and height clear the effect. */
FDK_API int fdk_window_set_blur(fdk_window *win,int x,int y,int width,int height);
FDK_API int fdk_window_set_transient_for(fdk_window *win, fdk_window *parent);
FDK_API int fdk_window_set_opacity(fdk_window *win, double opacity);

typedef struct {
    int x, y, width, height;
    int scale;  /* the compositor's scale factor (1 = none) */
} fdk_output;
/* Wayland surface membership by current output index, -1 if unavailable. */
FDK_API int fdk_window_on_output(const fdk_window *win, int index);
FDK_API int fdk_window_output_count(const fdk_window *win);
FDK_API int fdk_window_output_at(const fdk_window *win, int index, fdk_output *out);
/* The colour space of the window's canvas: the one it was created in
 * (fdk_window_desc) when the compositor took it, otherwise
 * FDK_COLOR_SRGB. */
FDK_API fdk_color_space fdk_window_color_space(const fdk_window *win);

typedef struct {
    size_t size;            /* sizeof(fdk_output_color); set it before the call */
    fdk_color_space space;  /* the output's space when it is one FDK knows
                             * (sRGB, Display P3, Adobe RGB, Rec. 2020,
                             * Rec. 2100 PQ); FDK_COLOR_COUNT otherwise or
                             * when the compositor tells nothing */
    uint32_t primaries, transfer; /* the compositor's own names (the Wayland
                             * colour management protocol's enums; 0 when
                             * unnamed or unknown) */
    double min_luminance, max_luminance; /* cd/m²; 0 when not reported */
    bool hdr;               /* the transfer function is PQ or HLG */
} fdk_output_color;
/* The colour space of an output, as the compositor reports it through
 * Wayland's colour management protocol: 0 with the fields filled, -1
 * (and fdk_last_error) when the backend or compositor does not tell. */
FDK_API int fdk_window_output_color(const fdk_window *win, int index,
                                    fdk_output_color *out);

/* B8 — window management beyond the D2 set. Everything that needs a
 * cooperating party returns -1 with fdk_last_error when the platform
 * cannot do it: X11 gates the EWMH interactions on a running
 * window manager, and the Wayland compositor owns stacking and
 * placement outright. */
/* the interactive resize edges (clockwise from top) */
typedef enum {
    FDK_RESIZE_N = 0, FDK_RESIZE_NE, FDK_RESIZE_E, FDK_RESIZE_SE,
    FDK_RESIZE_S, FDK_RESIZE_SW, FDK_RESIZE_W, FDK_RESIZE_NW,
} fdk_resize_edge;
/* place the window below its siblings / directly above or below a
 * sibling in the stacking order */
FDK_API int fdk_window_lower(fdk_window *win);
FDK_API int fdk_window_restack(fdk_window *win, fdk_window *sibling,
                               bool above);
/* the input region: clicks inside the rects reach the window, clicks
 * outside fall through to whatever is below. n == 0 and a non-NULL
 * rects pointer is the empty region (everywhere falls through);
 * fdk_window_reset_input_region restores the whole window. */
FDK_API int fdk_window_set_input_region(fdk_window *win,
                                        const int *rects, unsigned n);
FDK_API int fdk_window_reset_input_region(fdk_window *win);
/* hand an ongoing pointer drag to the window manager: system-driven
 * interactive move / resize from the current pointer position */
FDK_API int fdk_window_system_move(fdk_window *win);
FDK_API int fdk_window_system_resize(fdk_window *win,
                                     fdk_resize_edge edge);
/* the usable desktop area (what remains of the monitor after panels
 * and docks — the full monitor geometry when the platform cannot
 * tell) and the margins to keep clear of notches and system bars
 * (zeros on desktop platforms today) */
FDK_API int fdk_monitor_work_area(const fdk_output *out, int *x,
                                  int *y, int *w, int *h);
FDK_API int fdk_monitor_safe_margins(const fdk_output *out, int *top,
                                     int *right, int *bottom,
                                     int *left);
/* fullscreen the window on one chosen output (the monitor's own
 * geometry decides where it lands) */
FDK_API int fdk_window_fullscreen_on(fdk_window *win,
                                     const fdk_output *out);
/* group the window under a leader: taskbars collapse the group and
 * dialogs follow the leader */
FDK_API int fdk_window_set_group(fdk_window *win, fdk_window *leader);
/* make the window the active (focused, raised) one */
FDK_API int fdk_window_activate(fdk_window *win);

/* B8 foreign handles. The native id of an FDK window (the X11 window,
 * the HWND on Win32; 0 on Wayland — wl_surface has no integer id) and
 * the inverse: adopt a foreign native window into an FDK handle and
 * render into it through the canvas. Wrapping takes no ownership:
 * destroying the handle never destroys the native window and its
 * properties are left alone. X11 and Win32 implement it; Wayland has
 * no foreign-window protocol in this build and fails honestly. */
FDK_API uintptr_t fdk_window_native_id(fdk_window *win);
FDK_API fdk_window *fdk_window_wrap_native(uintptr_t native_id);
/* embed a foreign native window as a child of an FDK window (X11
 * reparenting, Win32 SetParent; the child keeps its own input and
 * rendering). Unembed puts it back on the root / desktop. Wayland
 * fails honestly (xdg-foreign is not advertised). */
FDK_API int fdk_window_embed(fdk_window *parent, uintptr_t native_id);
FDK_API int fdk_window_unembed(fdk_window *parent, uintptr_t native_id);
typedef enum {
    FDK_THEME_UNKNOWN = 0,
    FDK_THEME_LIGHT,
    FDK_THEME_DARK,
} fdk_system_theme;
FDK_API fdk_system_theme fdk_system_theme_get(void);

/*
 * Mouse cursor shapes, loaded from the system cursor themes (no bundled
 * cursors — same policy as fonts). XCURSOR_THEME / XCURSOR_SIZE select
 * the theme and size, exactly like Xcursor; Inheritance= chains are
 * followed. Returns 0, or -1 on a bad argument. Takes effect from the
 * next pointer motion; per-widget cursors arrive with Phase 3.
 */
typedef enum {
    FDK_CURSOR_DEFAULT = 0,  /* left arrow      */
    FDK_CURSOR_NONE,          /* hidden          */
    FDK_CURSOR_TEXT,          /* I-beam          */
    FDK_CURSOR_POINTER,       /* hand (links)    */
    FDK_CURSOR_CROSSHAIR,     /* +               */
    FDK_CURSOR_WAIT,          /* busy            */
    FDK_CURSOR_MOVE,          /* 4-way move      */
    FDK_CURSOR_RESIZE_NS,     /* up-down         */
    FDK_CURSOR_RESIZE_EW,     /* left-right      */
    FDK_CURSOR_RESIZE_NWSE,   /* ↘               */
    FDK_CURSOR_RESIZE_NESW,   /* ↗               */
    FDK_CURSOR_NOT_ALLOWED,   /* slashed circle  */
    FDK_CURSOR_COUNT
} fdk_cursor;

/* Straight ARGB, contiguous frames, copied. A named cursor stops animation. */
FDK_API int fdk_window_set_cursor_frames(fdk_window *win, const uint32_t *pixels,
    int width, int height, int hot_x, int hot_y, int frames, int interval_ms);
FDK_API int fdk_window_set_cursor(fdk_window *win, fdk_cursor cursor);

/* The drawable canvas of this window; valid until the window is destroyed
 * or resized (fetch it again after FDK_EVENT_WINDOW_RESIZE). */
FDK_API fdk_canvas *fdk_window_canvas(fdk_window *win);

/* Current display scale, including fractional Wayland preferences. */
FDK_API double fdk_window_scale(const fdk_window *win);
/* Push the current canvas contents to the screen. */
FDK_API void fdk_window_present(fdk_window *win);

/* ----------------------------------------------------------------- events */

typedef enum {
    FDK_EVENT_NONE = 0,
    FDK_EVENT_WINDOW_CLOSE,    /* user requested close; should_close is set */
    FDK_EVENT_WINDOW_RESIZE,   /* canvas was resized; refetch fdk_window_canvas */
    FDK_EVENT_WINDOW_EXPOSE,   /* content needs redrawing                    */
    FDK_EVENT_POINTER_MOTION,
    FDK_EVENT_POINTER_BUTTON,
    FDK_EVENT_KEY,
    FDK_EVENT_POINTER_WHEEL,
    FDK_EVENT_IME,           /* input method: preedit or committed text */
    /* A timer fired or a job's callback ran while the loop waited for
     * events, and queued no event of its own; the window is NULL. One
     * per wait, so a loop that draws on every event animates on a timer. */
    FDK_EVENT_TICK,
    /* D1: window focus gained/lost (the keyboard focus follows it on
     * both backends); pointer enter/leave per window; the struct
     * payloads carry no extra data (the window field says which). */
    FDK_EVENT_WINDOW_FOCUS_IN,
    FDK_EVENT_WINDOW_FOCUS_OUT,
    /* B8: the window stopped or resumed being presented (as.occlusion.
     * occluded). Wayland infers it from frame callbacks that stop
     * arriving while a frame is pending; X11 reports it on unmap/map. */
    FDK_EVENT_WINDOW_OCCLUSION,
    FDK_EVENT_POINTER_ENTER,
    FDK_EVENT_POINTER_LEAVE,
    /* B8: the display-server connection dropped (window is NULL; the
     * event is display-wide). The X11 backend keeps retrying and
     * reports FDK_EVENT_DISPLAY_REGAINED after it lands on a live
     * server again: every window is re-created and receives EXPOSE,
     * so apps redraw. Apps that would rather quit can close their
     * windows on LOST. Wayland has no client-side reconnect (the
     * compositor owns the session); its loss is fatal as before. */
    FDK_EVENT_DISPLAY_LOST,
    FDK_EVENT_DISPLAY_REGAINED,
    /* B9: another client took the clipboard (or cleared it) while we
     * owned it; window is NULL. X11 reports SelectionClear, Wayland
     * the data source's cancelled event. */
    FDK_EVENT_CLIPBOARD_LOST,
    /* D3: a drag-and-drop gesture ended (as.drag.cancelled: the user
     * dropped on nothing that accepts, or cancelled with Escape) */
    FDK_EVENT_DRAG_END,
    FDK_EVENT_SCROLL, FDK_EVENT_TOUCH, FDK_EVENT_GESTURE, FDK_EVENT_TABLET,
    /* B11: a relative pointer delta (opt-in through
     * fdk_pointer_relative): as.motion.x/y carry dx/dy */
    FDK_EVENT_POINTER_RELATIVE,
    FDK_EVENT_TABLET_PAD,
    FDK_EVENT_WINDOW_STATE, FDK_EVENT_MONITORS_CHANGED,
    FDK_EVENT_SESSION_SAVE,
    /* The window's GL context was lost (the GPU reset, the driver was
     * reloaded, the display server reconnected): every GL object made
     * through fdk_window_gl_proc or fdk_gl_area_proc is gone. The
     * window draws through the CPU until FDK could make a new context,
     * which it reports with FDK_EVENT_GL_CONTEXT_REGAINED (the window's
     * GL areas render again on it; an application recreates its own
     * objects then, before drawing). as.gl.areas says whether the
     * window has GL areas. Without GL the events never come. */
    FDK_EVENT_GL_CONTEXT_LOST,
    FDK_EVENT_GL_CONTEXT_REGAINED,
} fdk_event_type;

/* Linux input node metadata. Snapshot only, no event stream is opened.
 * Returns total available, even when capacity is smaller, or -1 on error. */
typedef struct {
    char node[32], name[128];
    unsigned vendor, product;
} fdk_input_device;
FDK_API int fdk_input_devices(fdk_input_device *out, int capacity);

enum { FDK_TOOL_PEN = 0x140, FDK_TOOL_ERASER = 0x141 };
enum { FDK_PAD_BUTTON, FDK_PAD_RING, FDK_PAD_STRIP, FDK_PAD_MODE };
typedef enum { FDK_CONTACT_BEGIN, FDK_CONTACT_UPDATE, FDK_CONTACT_END,
               FDK_CONTACT_CANCEL } fdk_contact_phase;

/* the smooth-scroll sources (fdk_event.as.scroll.source) */
#define FDK_SCROLL_WHEEL 0     /* a physical wheel notch (X11 wheels,
                               * Wayland axis_source wheel) */
#define FDK_SCROLL_FINGER 1    /* a touchpad finger drag */
#define FDK_SCROLL_CONTINUOUS 2 /* a touchpad fling / free momentum */
#define FDK_SCROLL_TILT 3      /* a tilt switch */

/* Normalized pointer buttons (X11 buttons and Wayland evdev codes map here). */
enum {
    FDK_BUTTON_LEFT = 1,
    FDK_BUTTON_MIDDLE = 2,
    FDK_BUTTON_RIGHT = 3,
};

/* Portable key symbols for the non-printable keys; printable keys deliver
 * their Unicode codepoint in `key.codepoint` (Latin-1 under X11, the base
 * US layout under Wayland until Phase 2 ships real keymaps). */
typedef enum {
    FDK_KEY_NONE = 0,
    FDK_KEY_ESCAPE,
    FDK_KEY_ENTER,
    FDK_KEY_BACKSPACE,
    FDK_KEY_TAB,
    FDK_KEY_SPACE,
    FDK_KEY_LEFT,
    FDK_KEY_UP,
    FDK_KEY_RIGHT,
    FDK_KEY_DOWN,
    FDK_KEY_HOME,
    FDK_KEY_END,
    FDK_KEY_PAGE_UP,
    FDK_KEY_PAGE_DOWN,
    FDK_KEY_DELETE,
    FDK_KEY_F1,
    FDK_KEY_F2,
    FDK_KEY_F3,
    FDK_KEY_F4,
    FDK_KEY_F5,
    FDK_KEY_F6,
    FDK_KEY_F7,
    FDK_KEY_F8,
    FDK_KEY_F9,
    FDK_KEY_F10,
    FDK_KEY_F11,
    FDK_KEY_F12,
} fdk_key;

/* modifier flags delivered with key events (as.key.mods) */
#define FDK_MOD_SHIFT (1u << 0)
#define FDK_MOD_CTRL  (1u << 1)
#define FDK_MOD_ALT   (1u << 2)
#define FDK_MOD_LOGO  (1u << 3)

/* IME event kinds: the preedit text updates (empty string = the
 * preedit ended), the final commit that replaces it, and a deletion
 * the input method requested around the caret (before/after count
 * characters: the focused entry deletes them before the next
 * commit). */
#define FDK_IME_PREEDIT 1
#define FDK_IME_COMMIT 2
#define FDK_IME_DELETE 3

/* input purposes (the zwp_text_input_v3 order, so the Wayland backend
 * passes them through untranslated). PASSWORD and PIN are privacy
 * modes: their surrounding text is never sent to an input method. */
typedef enum {
    FDK_IME_NORMAL = 0, FDK_IME_ALPHA, FDK_IME_DIGITS,
    FDK_IME_NUMBER, FDK_IME_PHONE, FDK_IME_URL, FDK_IME_EMAIL,
    FDK_IME_NAME, FDK_IME_PASSWORD, FDK_IME_PIN, FDK_IME_TERMINAL,
} fdk_ime_purpose;

typedef struct {
    fdk_event_type type;
    fdk_window *window; /* the window this event belongs to */
    /* B11: the input's timestamp in ms (Wayland's compositor clock,
     * X11's server time; 0 when the platform provides none) and the
     * Wayland serial of the event where the protocol carries one
     * (pointer enter/buttons, keys, touch down, gesture begin) — the
     * serial to activate popups or start drags with. 0 otherwise;
     * X11 has no serials. Only input events carry these. */
    uint32_t time, serial;
    uint8_t seat; /* B11: which seat the input came from (0 = the
                     only seat; see fdk_input_seat_count) */
    union {
        struct { int width, height; } resize;
        struct { int x, y; } motion;
        struct { int x, y; int button; bool down;
                 int count;  /* D1: consecutive clicks at this spot:
                                1 = single, 2 = double, ... */ } button;
        struct { uint32_t codepoint; /* Unicode, 0 when non-printable */
                 uint32_t sym;       /* fdk_key value, FDK_KEY_NONE when printable */
                 bool down;
                 uint32_t mods;      /* FDK_MOD_* flags held at the key */
                 bool repeat;        /* D1: the platform's key repeat */ } key;
        struct { int dx, dy; bool smooth; } wheel; /* notches; dy > 0 = wheel up */
        struct { uint8_t kind; /* PREEDIT / COMMIT / DELETE */
                 char utf8[64]; /* NUL-terminated */
                 /* XIM feedback flags per preedit character (reverse=1,
                  * underline=2, highlight=4), zero when unavailable. */
                 uint32_t feedback[64];
                 unsigned before, after; /* FDK_IME_DELETE:
                                          * characters around the
                                          * caret to delete */ } ime;
        struct { bool cancelled; } drag; /* FDK_EVENT_DRAG_END */
        struct { bool areas; } gl; /* FDK_EVENT_GL_CONTEXT_LOST, _REGAINED */
        struct { unsigned flags, changed; } state;
        struct { bool occluded; } occlusion; /* FDK_EVENT_WINDOW_OCCLUSION */
        /* fractional notches, positive up/right. source: what
         * produced it (wheel, touchpad finger, continuous fling —
         * FDK_SCROLL_*); stopped marks the axis_stop that ends a
         * smooth-scroll sequence (dx/dy are 0 on it) */
        struct { float dx, dy; uint8_t source, stopped; } scroll;
        struct { int32_t id; float x, y; fdk_contact_phase phase; } touch;
        /* incremental, radians; the final event of a cancelled
         * gesture carries cancelled with zeroed deltas */
        struct { float dx, dy, scale, rotation; bool cancelled; } gesture;
        struct { float x, y, pressure, tilt_x, tilt_y; uint32_t tool, button;
                 bool down, proximity, button_down; } tablet;
        struct { unsigned kind, index, mode; float value; bool stopped; } pad;
    } as;
} fdk_event;

/* Pop the next event. Returns false when the queue is empty (pending
 * platform events are drained once, non-blocking). */
FDK_API bool fdk_next_event(fdk_event *out);

/* Pop the next event, waiting up to timeout_ms (-1 = forever) for one to
 * arrive. Returns false on timeout or backend failure. Due timers and
 * finished jobs' callbacks run first, on the calling thread; when they
 * ran and queued nothing, an FDK_EVENT_TICK is returned instead of
 * waiting on. */
FDK_API bool fdk_wait_event(fdk_event *out, int timeout_ms);

/* ----------------------------------------------------------- application ---
 * The application object (Phase 1): lifecycle hooks, single instance
 * with command-line forwarding and file opening, background holds,
 * session state, inhibition, action groups with accelerators, undo
 * stacks with command merging, and hierarchical state machines with
 * history. Foundation-compatible: the app drives the DEFAULT main
 * context; windows are optional.
 */

typedef struct fdk_app fdk_app;
/* the signals: "startup" (no event), "activate" (no event), "open"
 * (fdk_app_open_event), "command-line" (fdk_app_args_event — a
 * forwarded invocation), "shutdown" (no event) */
typedef struct {
    int n_paths;
    const char **paths;   /* borrowed, valid during the handler */
} fdk_app_open_event;
typedef struct {
    int argc;
    char **argv;          /* owned copies, freed after the handler */
} fdk_app_args_event;

/* The id doubles as the single-instance key: a socket at
 * $XDG_RUNTIME_DIR/<sanitized id>.sock (fallback /tmp). NULL or an
 * empty id disables the single-instance machinery. */
FDK_API fdk_app *fdk_app_new(const char *app_id);
/* Startup (once), open/activate per the argv, run the default main
 * context, shutdown — returns fdk_app_quit's code. argv arguments
 * that are not options (or that follow a bare "--") are documents.
 * When another instance already owns the id, argv is FORWARDED to it
 * ("command-line" there) and run returns 0 without activating. */
FDK_API int fdk_app_run(fdk_app *app, int argc, char **argv);
FDK_API void fdk_app_quit(fdk_app *app, int code);
/* false while fdk_app_run is forwarding to the primary instance
 * (and before run) */
FDK_API bool fdk_app_is_primary(fdk_app *app);

/* background holds: quit stays pending until the last release (0
 * when nothing holds) */
FDK_API int fdk_app_hold(fdk_app *app);
FDK_API int fdk_app_release(fdk_app *app);
FDK_API int fdk_app_holds(fdk_app *app);

/* session recovery: FDK stores the opaque state string under
 * $XDG_CONFIG_HOME/<id>/session.conf. save overwrites (NULL or an
 * empty state removes it); load returns a heap copy the app owns
 * (free it) or NULL when none exists. */
/* The checkpoint occupies the app session slot. Restore before showing
 * the first frame. Placement is applied where the window system allows. */
FDK_API int fdk_window_session_save(fdk_app *app, fdk_window *win);
FDK_API fdk_window *fdk_window_session_restore(fdk_app *app, const fdk_window_desc *fallback);
FDK_API int fdk_app_session_save(fdk_app *app, const char *state);
FDK_API char *fdk_app_session_load(fdk_app *app);

/* inhibition: a cookie registry. The state and API are here; the
 * session-backend integration (portal/dbus) is pending — see
 * KNOWN.md. -1 on a bad argument, a cookie > 0 otherwise. */
typedef enum {
    FDK_INHIBIT_SLEEP = 1,
    FDK_INHIBIT_IDLE = 2,
    FDK_INHIBIT_LOGOUT = 4,
} fdk_inhibit_flags;
FDK_API int fdk_app_inhibit(fdk_app *app, fdk_inhibit_flags flags,
                            const char *reason);
/* unknown cookies are ignored; returns the remaining hold count */
FDK_API int fdk_app_uninhibit(fdk_app *app, int cookie);
/* the OR of the active flags */
FDK_API unsigned fdk_app_inhibited(fdk_app *app);

/* --------------------------------------------------------- action groups ---
 * Named, toggleable callbacks an application routes through (menus,
 * accelerators, buttons). A group emits "changed" when an action is
 * added or its enabled state flips (no event payload).
 */
typedef struct fdk_action_group fdk_action_group;
typedef void (*fdk_action_fn)(fdk_action_group *group,
                              const char *name, void *user);
FDK_API fdk_action_group *fdk_action_group_new(void);
/* -1 (fdk_last_error()) for a bad argument or a duplicate name */
FDK_API int fdk_action_group_add(fdk_action_group *group,
                                 const char *name,
                                 fdk_action_fn activate, void *user);
FDK_API bool fdk_action_group_has(fdk_action_group *group,
                                  const char *name);
FDK_API int fdk_action_group_activate(fdk_action_group *group,
                                      const char *name);
FDK_API int fdk_action_group_set_enabled(fdk_action_group *group,
                                         const char *name,
                                         bool enabled);
FDK_API bool fdk_action_group_enabled(fdk_action_group *group,
                                      const char *name);
FDK_API int fdk_action_group_n(fdk_action_group *group);
/* the i-th name (insertion order), NULL for a bad index */
FDK_API const char *fdk_action_group_name(fdk_action_group *group,
                                          int index);

/* accelerators: "Ctrl+S", "Ctrl+Shift+O", "Alt+F4", "F5", "Delete"…
 * registered per action name on the app's action group. */
FDK_API fdk_action_group *fdk_app_actions(fdk_app *app);
FDK_API int fdk_app_add_accelerator(fdk_app *app, const char *action,
                                    const char *accel);
/* dispatch one key press (the event's codepoint/sym/mods) through
 * the accelerators: activates the bound action (true) or nothing
 * (false). Apps wire this into their key handling; the widget-layer
 * integration is the Phase 2 retrofit. */
FDK_API bool fdk_app_accelerator_handle(fdk_app *app,
                                        uint32_t codepoint,
                                        fdk_key sym, unsigned mods);

/* ------------------------------------------------------- shortcut maps ---
 * The Phase 2 shortcut engine: multi-stroke chains ("Ctrl+X Ctrl+S"),
 * alternative bindings (add an action more than once), application,
 * window and widget scopes (widget wins over window over application;
 * later registrations shadow earlier ones inside a scope), conflict
 * reporting, removal/rebinding for user remapping, a key recorder,
 * and platform-specific display names (Ctrl is "Cmd" on Apple, Logo
 * is "Super" on X11 and "Win" on Windows).
 *
 * Dispatch is a state machine fed one key press at a time: consumed
 * with out_action set means the action fired; consumed with a NULL
 * out_action means a chain is in progress (see
 * fdk_shortcut_map_pending); false means the key is not ours. A
 * chain dies on the timeout (default 1s), when the next stroke
 * matches no live candidate (that key then falls through to the
 * single-stroke bindings) or on fdk_shortcut_map_reset (focus loss).
 * Maps work standalone (out_action names the action to run); bound
 * to an app, dispatch activates the action on its action group.
 */
#define FDK_SHORTCUT_MAX_STROKES 4

typedef enum {
    FDK_SCOPE_APPLICATION = 0, /* every window, any focus */
    FDK_SCOPE_WINDOW,          /* the window given at add() */
    FDK_SCOPE_WIDGET,          /* the widget given at add() */
} fdk_shortcut_scope;

typedef struct fdk_shortcut_map fdk_shortcut_map;
typedef struct fdk_shortcut_recorder fdk_shortcut_recorder;

FDK_API fdk_shortcut_map *fdk_shortcut_map_new(fdk_app *app);
FDK_API void fdk_shortcut_map_free(fdk_shortcut_map *map);
/* how long an open chain waits for its next stroke (default 1s) */
FDK_API void fdk_shortcut_map_set_timeout(fdk_shortcut_map *map,
                                           unsigned ms);
/* 0 on success; -1 with fdk_last_error for a bad spec or a window/
 * widget scope without its target */
FDK_API int fdk_shortcut_map_add(fdk_shortcut_map *map,
                                 const char *action, const char *spec,
                                 fdk_shortcut_scope scope,
                                 fdk_window *window,
                                 fdk_widget *widget);
/* removes every binding of an action: how many, or -1 */
FDK_API int fdk_shortcut_map_remove(fdk_shortcut_map *map,
                                    const char *action);
/* user remapping: drop the action's bindings, add the new spec */
FDK_API int fdk_shortcut_map_rebind(fdk_shortcut_map *map,
                                    const char *action,
                                    const char *new_spec,
                                    fdk_shortcut_scope scope,
                                    fdk_window *window,
                                    fdk_widget *widget);
/* exact-duplicate shadowing between actions whose scopes overlap:
 * 1 when a conflict exists (count is the total; the first is
 * reported by spec/owner/shadowed), 0 when clean, -1 on error */
FDK_API int fdk_shortcut_map_conflicts(const fdk_shortcut_map *map,
                                       size_t *count, char *out_spec,
                                       size_t cap,
                                       const char **out_owner,
                                       const char **out_shadowed);
FDK_API bool fdk_shortcut_map_dispatch(fdk_shortcut_map *map,
                                       uint32_t codepoint, fdk_key sym,
                                       unsigned mods, fdk_window *win,
                                       fdk_widget *widget,
                                       const char **out_action);
FDK_API void fdk_shortcut_map_reset(fdk_shortcut_map *map);
/* the matched prefix of the open chain ("Ctrl+X "), and how many
 * strokes matched; 0 when no chain is open */
FDK_API int fdk_shortcut_map_pending(const fdk_shortcut_map *map,
                                     char *out, size_t cap);
/* the action's bindings as spec strings, up to cap; caller frees */
FDK_API size_t fdk_shortcut_map_bindings(const fdk_shortcut_map *map,
                                         const char *action,
                                         char **specs,
                                         size_t cap);
/* record live presses into a spec: feed returns 1 with the complete
 * spec, 0 while a multi-stroke chain is open (finish it with poll
 * after the timeout), -1 cancelled (bare Escape) or full, -2 when
 * the press is only modifiers (ignored) */
FDK_API fdk_shortcut_recorder *fdk_shortcut_recorder_new(
    bool multi_stroke);
FDK_API void fdk_shortcut_recorder_free(fdk_shortcut_recorder *rec);
FDK_API void fdk_shortcut_recorder_set_timeout(
    fdk_shortcut_recorder *rec, unsigned ms);
FDK_API int fdk_shortcut_recorder_feed(fdk_shortcut_recorder *rec,
                                       uint32_t codepoint, fdk_key sym,
                                       unsigned mods, char *out,
                                       size_t cap);
FDK_API int fdk_shortcut_recorder_poll(fdk_shortcut_recorder *rec,
                                       char *out, size_t cap);
/* platform display names: "Ctrl+X Ctrl+S" rendered for the running
 * platform; 0 and an empty string when the spec is unparsable */
FDK_API size_t fdk_shortcut_platform(const char *spec, char *out,
                                     size_t cap);

/* ------------------------------------------------------------- undo stack ---
 * Undoable commands and the stack that merges them. A command owns
 * its own state (freed in destroy); execute and undo get the user
 * pointer; merge may absorb the NEXT command (true) instead of
 * pushing it — that is command merging.
 */
typedef struct fdk_command fdk_command;
typedef void (*fdk_command_fn)(fdk_command *cmd, void *user);
typedef bool (*fdk_command_merge_fn)(fdk_command *cmd,
                                     fdk_command *next, void *user);
typedef void (*fdk_command_destroy_fn)(void *user);
FDK_API fdk_command *fdk_command_new(const char *label,
                                     fdk_command_fn execute,
                                     fdk_command_fn undo,
                                     fdk_command_merge_fn merge,
                                     fdk_command_destroy_fn destroy,
                                     void *user);
FDK_API const char *fdk_command_label(const fdk_command *cmd);

typedef struct fdk_undo_stack fdk_undo_stack;
FDK_API fdk_undo_stack *fdk_undo_stack_new(int limit);
/* executes the command (or merges it into the top) and stacks it;
 * -1 (fdk_last_error()) only on a bad argument or OOM. A positive
 * limit drops the OLDEST command when exceeded (0 or less =
 * unlimited). Pushing clears the redo side. Emits "changed". */
FDK_API int fdk_undo_stack_push(fdk_undo_stack *stack,
                                fdk_command *cmd);
FDK_API int fdk_undo_stack_undo(fdk_undo_stack *stack);
FDK_API int fdk_undo_stack_redo(fdk_undo_stack *stack);
FDK_API bool fdk_undo_stack_can_undo(fdk_undo_stack *stack);
FDK_API bool fdk_undo_stack_can_redo(fdk_undo_stack *stack);
FDK_API int fdk_undo_stack_n_undo(fdk_undo_stack *stack);
FDK_API int fdk_undo_stack_n_redo(fdk_undo_stack *stack);
FDK_API const char *fdk_undo_stack_label(fdk_undo_stack *stack,
                                         bool redo);
/* clears both sides (commands are freed); emits "changed" */
FDK_API void fdk_undo_stack_clear(fdk_undo_stack *stack);

/* --------------------------------------------------------- state machines ---
 * A string-state machine: transitions (from, event) -> to, a
 * history stack, and a "transition" signal carrying the event
 * below. The wildcard from "*" matches any state (registered
 * transitions win over it).
 */
typedef struct fdk_state_machine fdk_state_machine;
typedef struct {
    const char *from;
    const char *event;
    const char *to;
} fdk_machine_event;
FDK_API fdk_state_machine *fdk_state_machine_new(const char *initial);
/* -1 (fdk_last_error()) for a bad argument */
FDK_API int fdk_state_machine_add(fdk_state_machine *machine,
                                  const char *from, const char *event,
                                  const char *to);
/* 0 = transitioned (the signal fired), 1 = no transition (the
 * state is unchanged), -1 on a bad argument */
FDK_API int fdk_state_machine_send(fdk_state_machine *machine,
                                   const char *event);
FDK_API const char *fdk_state_machine_state(fdk_state_machine *m);
/* history: every transition pushes the old state; return pops it
 * (a "back" transition). 0 = returned, 1 = the history is empty,
 * -1 on a bad argument */
FDK_API int fdk_state_machine_return(fdk_state_machine *machine);
FDK_API int fdk_state_machine_history_depth(fdk_state_machine *m);

/* Assignments and animated transitions: see "animated state machines"
 * with the animation API below (they take an fdk_curve). */

/* ----------------------------------------------------------------- canvas */

/*
 * Offscreen canvas: pure software, no backend or fdk_init() required.
 * Useful for render-to-image and for tests.
 */
FDK_API fdk_canvas *fdk_canvas_create(int width, int height);
FDK_API void fdk_canvas_destroy(fdk_canvas *cv);

FDK_API int fdk_canvas_width(const fdk_canvas *cv);
FDK_API int fdk_canvas_height(const fdk_canvas *cv);
/* Row length in fdk_color units (bytes / 4). */
FDK_API size_t fdk_canvas_stride(const fdk_canvas *cv);
/* Direct pixel access; ARGB8888, row stride as above. */
FDK_API fdk_color *fdk_canvas_pixels(fdk_canvas *cv);

/* Fill everything (ignores the clip rect) with an opaque or blended color. */
FDK_API void fdk_canvas_clear(fdk_canvas *cv, fdk_color color);

/* All primitives clip to the current clip rectangle. */
FDK_API void fdk_canvas_fill_rect(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color);
FDK_API void fdk_canvas_draw_rect(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color); /* 1 px outline */
FDK_API void fdk_canvas_draw_line(fdk_canvas *cv, int x0, int y0, int x1, int y1,
                          fdk_color color);
FDK_API void fdk_canvas_draw_circle(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color); /* 1 px outline */
FDK_API void fdk_canvas_fill_circle(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color);

/* Fractional pixel coordinates. Corner radii run clockwise from top
 * left and are clamped to half the smaller dimension. Stroke zero
 * fills a box, positive widths stroke it from the inside. */
/* An integer rectangle in pixels (damage, clips, scene damage). */
typedef struct {
    int x, y, w, h;
} fdk_rect;

typedef struct {
    double x, y, w, h;
    double radius[4];
} fdk_round_box;

FDK_API void fdk_canvas_paint_box(fdk_canvas *cv, fdk_round_box box,
                                  double stroke, fdk_color color);
FDK_API bool fdk_box_contains(fdk_round_box box, double x, double y);
/* Pair every successful push with a pop before reading or presenting
 * the canvas. A rounded clip masks the composed group once, at pop. */
FDK_API bool fdk_canvas_push_clip(fdk_canvas *cv, fdk_round_box box);
FDK_API bool fdk_canvas_pop_clip(fdk_canvas *cv);

/* Gradient endpoints are in canvas coordinates. Radial gradients
 * use the first point as centre and the distance between points as
 * radius. Stops are interpolated in premultiplied linear sRGB. */
typedef struct {
    double x0, y0, x1, y1;
    fdk_color from, to;
    bool radial;
} fdk_gradient;
FDK_API void fdk_canvas_gradient(fdk_canvas *cv, fdk_round_box box,
                                  fdk_gradient gradient);
/* Three separable box passes. Blur is the total support radius, 0..128.
 * Outer shadows include the area beneath the box. Paint the box last. */
FDK_API bool fdk_canvas_shadow(fdk_canvas *cv, fdk_round_box box,
                              int dx, int dy, int blur, bool inner,
                              fdk_color color);

/* A ring is stroke pixels wide around r. Line caps are round. */
FDK_API void fdk_canvas_fill_disc(fdk_canvas *cv, double cx, double cy, double r,
                          fdk_color color);
FDK_API void fdk_canvas_draw_ring(fdk_canvas *cv, double cx, double cy, double r,
                          double stroke, fdk_color color);
FDK_API void fdk_canvas_fill_round_rect(fdk_canvas *cv, double x, double y,
                                double w, double h, double radius,
                                fdk_color color);
FDK_API void fdk_canvas_draw_round_rect(fdk_canvas *cv, double x, double y,
                                double w, double h, double radius,
                                double stroke, fdk_color color);
FDK_API void fdk_canvas_stroke_line(fdk_canvas *cv, double x0, double y0,
                            double x1, double y1, double width,
                            fdk_color color);

/* ------------------------------------------------------------ canvas paths ---
 * Explicit, reusable vector paths: moveto/lineto, quadratic and cubic
 * curves and closepath, filled and stroked in fractional pixel
 * coordinates (y grows down, like every canvas API). A path owns its
 * geometry; build it once and fill or stroke it any number of times,
 * on any canvas. Coordinates must be finite and within +-65536; every
 * builder returns false (fdk_last_error() explains) and leaves the
 * path unchanged on a bad argument. A draw command before the first
 * move is an error; after close_path the current point is the subpath
 * start, so a following line_to continues from there as a new open
 * subpath. Fills treat an open subpath as closed; strokes leave it
 * open (end caps apply).
 */
typedef struct fdk_path fdk_path;

FDK_API fdk_path *fdk_path_create(void);
FDK_API void fdk_path_destroy(fdk_path *path);
/* Drop every subpath (the storage is kept for reuse). */
FDK_API void fdk_path_reset(fdk_path *path);
FDK_API bool fdk_path_move_to(fdk_path *path, double x, double y);
FDK_API bool fdk_path_line_to(fdk_path *path, double x, double y);
FDK_API bool fdk_path_quadratic_to(fdk_path *path, double cx, double cy,
                                   double x, double y);
FDK_API bool fdk_path_cubic_to(fdk_path *path, double c1x, double c1y,
                              double c2x, double c2y, double x, double y);
FDK_API bool fdk_path_close(fdk_path *path);
/* Bounding box of the stored geometry (curve control points included,
 * so the true curve never leaves it). All zeros for an empty path. */
FDK_API void fdk_path_bounds(const fdk_path *path, double *x, double *y,
                            double *w, double *h);
/* The number of stored commands (move/line/quadratic/cubic/close). */
FDK_API int fdk_path_command_count(const fdk_path *path);

typedef enum {
    FDK_FILL_NONZERO, /* the default everywhere: winding order matters */
    FDK_FILL_EVEN_ODD /* holes wherever an odd number of edges wraps */
} fdk_fill_rule;

/* Fill the path's geometry with a color. Anti-aliased, clipped to the
 * clip rectangle, damage-tracked. An empty path draws nothing. */
FDK_API void fdk_canvas_fill_path(fdk_canvas *cv, const fdk_path *path,
                                 fdk_fill_rule rule, fdk_color color);

typedef enum {
    FDK_JOIN_MITER, /* within the miter limit, else bevel */
    FDK_JOIN_ROUND,
    FDK_JOIN_BEVEL
} fdk_stroke_join;

typedef enum {
    FDK_CAP_BUTT,
    FDK_CAP_ROUND,
    FDK_CAP_SQUARE /* extends half the stroke width */
} fdk_stroke_cap;

/* One stroke description. width > 0 (at most 4096). miter_limit is
 * the largest allowed ratio of the join tip distance to half the
 * stroke width (SVG default 4; 1 turns every miter into a bevel).
 * dash is an array of dash_count on/off lengths (the first is ink, the
 * second a gap, alternating); an odd count is used twice in a row like
 * SVG does. An array whose entries are all zero strokes solid;
 * a negative or non-finite entry is rejected. dash_offset shifts the
 * phase into the pattern (negative values wrap like a modulus). */
typedef struct {
    double width;
    fdk_stroke_join join;
    fdk_stroke_cap cap;
    double miter_limit;
    const double *dash;
    int dash_count;
    double dash_offset;
} fdk_stroke_style;

/* A 2 px miter/butt solid stroke: { FDK_STROKE_STYLE_INIT } initializes
 * a struct that then only needs the fields you care about. */
#define FDK_STROKE_STYLE_INIT \
    { 2.0, FDK_JOIN_MITER, FDK_CAP_BUTT, 4.0, NULL, 0, 0.0 }

/* Append the stroke of `path` to `out` as closed contours (the
 * stroke's outer shape, reusable like any other path: fill it with a
 * gradient, transform it, measure it). The appended contours all wind
 * the same way, so filling `out` with FDK_FILL_NONZERO is the stroke's
 * exact coverage. Returns false (fdk_last_error()) on a bad style,
 * leaving `out` unchanged. */
FDK_API bool fdk_path_stroke(const fdk_path *path, const fdk_stroke_style *style,
                             fdk_path *out);

/* Stroke the path directly: equivalent to building the stroke shape
 * and filling it nonzero, but in one call. Anti-aliased, clipped and
 * damage-tracked like every canvas primitive. */
FDK_API void fdk_canvas_stroke_path(fdk_canvas *cv, const fdk_path *path,
                                   const fdk_stroke_style *style,
                                   fdk_color color);

/* Intersect the clip rect with the given rectangle (canvas bounds when
 * w/h <= 0). Every canvas starts fully clipped-in. The rectangle is in
 * canvas pixels and is never transformed. */
FDK_API void fdk_canvas_set_clip(fdk_canvas *cv, int x, int y, int w, int h);
FDK_API void fdk_canvas_get_clip(fdk_canvas *cv, int *x, int *y, int *w, int *h);

/* ------------------------------------------------------- canvas transforms ---
 * An affine transform maps user coordinates (the numbers every drawing
 * call takes) to canvas pixels. A canvas starts with the identity. The
 * row-major matrix follows SVG, HTML canvas and Cairo:
 *
 *     x' = a*x + c*y + e
 *     y' = b*x + d*y + f
 *
 * translate/scale/rotate/transform multiply the current transform from
 * the right, so the new operation applies first, in the user space that
 * existed before the call (translate then scale scales the translation;
 * scale then translate moves by scaled units). Rotation angles are in
 * radians; a positive angle turns clockwise on screen because y grows
 * down. Every primitive honours the transform: paths, strokes (built
 * with their width in user units, then transformed, as SVG and Cairo
 * do), the integer and fractional shape helpers, gradients (evaluated
 * in user space), shadows, rounded clips (push_clip boxes are user
 * coordinates), images and text. With the identity every primitive
 * keeps its exact pixel output; under a transform the shape helpers
 * draw through the anti-aliased path engine, where the one-pixel
 * integer helpers become one-unit strokes. Damage is tracked in canvas
 * pixels. A non-finite matrix is rejected without changing the state;
 * a singular matrix (scale 0) makes drawing collapse to nothing.
 */
typedef struct {
    double a, b, c, d, e, f;
} fdk_matrix;

#define FDK_MATRIX_IDENTITY { 1.0, 0.0, 0.0, 1.0, 0.0, 0.0 }

FDK_API fdk_matrix fdk_matrix_identity(void);
FDK_API fdk_matrix fdk_matrix_translation(double tx, double ty);
FDK_API fdk_matrix fdk_matrix_scaling(double sx, double sy);
FDK_API fdk_matrix fdk_matrix_rotation(double radians);
/* The product a*b: the result applies b first, then a. */
FDK_API fdk_matrix fdk_matrix_multiply(fdk_matrix a, fdk_matrix b);
/* False (and an error) when the matrix is singular or not finite. */
FDK_API bool fdk_matrix_invert(fdk_matrix m, fdk_matrix *out);
FDK_API double fdk_matrix_determinant(fdk_matrix m);
FDK_API bool fdk_matrix_is_identity(fdk_matrix m);
/* Map a point, or a direction (without the translation), in place. */
FDK_API void fdk_matrix_transform_point(fdk_matrix m, double *x, double *y);
FDK_API void fdk_matrix_transform_distance(fdk_matrix m, double *dx, double *dy);

/* Replace or read the canvas transform. reset_matrix restores the identity. */
FDK_API void fdk_canvas_set_matrix(fdk_canvas *cv, fdk_matrix m);
FDK_API fdk_matrix fdk_canvas_get_matrix(const fdk_canvas *cv);
FDK_API void fdk_canvas_reset_matrix(fdk_canvas *cv);
/* Post-multiply onto the canvas transform. False (and an error, state
 * unchanged) on a non-finite argument. */
FDK_API bool fdk_canvas_translate(fdk_canvas *cv, double tx, double ty);
FDK_API bool fdk_canvas_scale(fdk_canvas *cv, double sx, double sy);
FDK_API bool fdk_canvas_rotate(fdk_canvas *cv, double radians);
FDK_API bool fdk_canvas_transform(fdk_canvas *cv, fdk_matrix m);
/* Map a user point to canvas pixels and back. device_to_user returns
 * false for a singular transform. */
FDK_API void fdk_canvas_user_to_device(fdk_canvas *cv, double x, double y,
                                       double *out_x, double *out_y);
FDK_API bool fdk_canvas_device_to_user(fdk_canvas *cv, double x, double y,
                                       double *out_x, double *out_y);

/* Save and restore the drawing state: the transform, the clip
 * rectangle and the compositing state (blend mode and opacity). Up to
 * 64 nested saves; restore without a save returns false. Clip groups
 * pushed with fdk_canvas_push_clip are not saved: pair every push with
 * its pop as before. Resizing a canvas resets the transform and drops
 * every saved state. */
FDK_API bool fdk_canvas_save(fdk_canvas *cv);
FDK_API bool fdk_canvas_restore(fdk_canvas *cv);
FDK_API int fdk_canvas_save_depth(const fdk_canvas *cv);

/* Transform every stored point of the path in place (the current point
 * included). Unlike the builders this accepts results beyond +-65536,
 * like stroke output; a non-finite result is rejected without changing
 * the path. */
FDK_API bool fdk_path_transform(fdk_path *path, fdk_matrix m);

/* ---------------------------------------------------------- compositing ---
 * How new pixels combine with what is already there. The default is
 * source-over at full opacity; any other state applies the formulas of
 * the W3C Compositing and Blending specification to every pixel a
 * primitive writes (fills, strokes, shapes, gradients, shadows, images,
 * text), on encoded sRGB channels with straight alpha. Opacity scales
 * the alpha of each source pixel first, like HTML canvas globalAlpha.
 * Both belong to the saved state (fdk_canvas_save).
 */
typedef enum {
    FDK_BLEND_SOURCE_OVER, /* the default everywhere */
    /* Porter-Duff modes */
    FDK_BLEND_CLEAR,
    FDK_BLEND_SOURCE,
    FDK_BLEND_DESTINATION,
    FDK_BLEND_DESTINATION_OVER,
    FDK_BLEND_SOURCE_IN,
    FDK_BLEND_DESTINATION_IN,
    FDK_BLEND_SOURCE_OUT,
    FDK_BLEND_DESTINATION_OUT,
    FDK_BLEND_SOURCE_ATOP,
    FDK_BLEND_DESTINATION_ATOP,
    FDK_BLEND_XOR,
    /* separable blend modes (composed source-over) */
    FDK_BLEND_MULTIPLY,
    FDK_BLEND_SCREEN,
    FDK_BLEND_OVERLAY,
    FDK_BLEND_DARKEN,
    FDK_BLEND_LIGHTEN,
    FDK_BLEND_COLOR_DODGE,
    FDK_BLEND_COLOR_BURN,
    FDK_BLEND_HARD_LIGHT,
    FDK_BLEND_SOFT_LIGHT,
    FDK_BLEND_DIFFERENCE,
    FDK_BLEND_EXCLUSION,
    FDK_BLEND_PLUS, /* additive, clamped */
    /* non-separable blend modes */
    FDK_BLEND_HUE,
    FDK_BLEND_SATURATION,
    FDK_BLEND_COLOR,
    FDK_BLEND_LUMINOSITY
} fdk_blend_mode;

FDK_API bool fdk_canvas_set_blend(fdk_canvas *cv, fdk_blend_mode mode);
FDK_API fdk_blend_mode fdk_canvas_get_blend(const fdk_canvas *cv);
/* 0..1; values outside are clamped, NaN is rejected. */
FDK_API bool fdk_canvas_set_opacity(fdk_canvas *cv, double opacity);
FDK_API double fdk_canvas_get_opacity(const fdk_canvas *cv);

/* A layer is a transparent offscreen buffer. Drawing between
 * fdk_canvas_push_layer and fdk_canvas_pop_layer goes to the buffer in
 * the same user coordinates; the push saves the drawing state and the
 * pop composites the buffer back with the state current at the pop
 * (fdk_canvas_pop_layer) or with an explicit description
 * (fdk_canvas_pop_layer_ex). The bounds are user coordinates and are
 * transformed; w or h <= 0 covers the whole clip. Drawing inside the
 * layer starts from the saved transform and clip with source-over at
 * full opacity, and nothing set inside leaks out. Up to 16 layers nest;
 * pair every push with a pop before presenting or reading the canvas,
 * and close everything opened inside a layer before popping it: a pop
 * under a save made inside the layer fails, like a restore under an
 * open layer, and balancing the stacks recovers. Where nothing is
 * drawn (a transparent layer pixel, or one that the opacity or a mask
 * leaves with nothing) the backdrop stays as it is under source-over
 * and the other operators that keep it; under clear, source and the
 * in/out operators the formula applies to nothing as well, so source
 * clears the backdrop there. */
typedef struct fdk_image fdk_image; /* decoded pixels; see images below */

typedef enum {
    FDK_MASK_ALPHA,     /* the mask's alpha channel */
    FDK_MASK_LUMINOSITY /* its luminance, weighted by its alpha */
} fdk_mask_kind;

typedef struct {
    fdk_blend_mode blend;  /* how the layer combines with the backdrop */
    double opacity;        /* 0..1, applied to the layer first */
    const fdk_image *mask; /* borrowed; NULL for no mask */
    fdk_mask_kind mask_kind;
    /* where the mask's pixel (0, 0) lands: a user point, mapped through
     * the canvas transform at the pop; the mask itself is not rotated
     * or scaled. Mask pixels outside the layer hide it. */
    double mask_x, mask_y;
} fdk_composite;

#define FDK_COMPOSITE_INIT \
    { FDK_BLEND_SOURCE_OVER, 1.0, NULL, FDK_MASK_ALPHA, 0.0, 0.0 }

FDK_API bool fdk_canvas_push_layer(fdk_canvas *cv, double x, double y,
                                   double w, double h);
FDK_API bool fdk_canvas_pop_layer(fdk_canvas *cv);
FDK_API bool fdk_canvas_pop_layer_ex(fdk_canvas *cv, const fdk_composite *how);
FDK_API int fdk_canvas_layer_depth(const fdk_canvas *cv);

/* A mask group is a layer whose visibility comes from a path: the
 * group's pixels are scaled by the path's coverage (under the canvas
 * transform, in the fill rule given) at pop. Pair every push with a
 * pop_mask. */
FDK_API bool fdk_canvas_push_mask(fdk_canvas *cv, const fdk_path *path,
                                  fdk_fill_rule rule);
FDK_API bool fdk_canvas_pop_mask(fdk_canvas *cv);

/* Standalone blur: three separable box passes (the shadow kernel) over
 * premultiplied channels. radius is the total support radius in
 * pixels, 0..128. fdk_image_blur blurs an image in place with zero
 * outside it; fdk_canvas_blur blurs a rectangle of the canvas given in
 * canvas pixels (not transformed, like the clip rectangle; the whole
 * canvas when w or h <= 0) in place and damages it. A
 * part of the canvas keeps its border: the pixels around the rectangle
 * take part in the blur, so the rim of a blurred region does not
 * darken. Inside a layer the rectangle names the layer's own pixels,
 * like the clip rectangle, so a layer at (2, 2) holds device (8, 8) at
 * its (6, 6). */
FDK_API bool fdk_image_blur(fdk_image *img, int radius);
FDK_API bool fdk_canvas_blur(fdk_canvas *cv, int x, int y, int w, int h,
                             int radius);

/* Write the canvas as a binary PPM (P6). Returns 0 on success.
 * Lets any FDK app prove its own rendering with zero dependencies. */
FDK_API int fdk_canvas_write_ppm(const fdk_canvas *cv, const char *path);

/* ------------------------------------------------------------------ fonts */

/*
 * Fonts and text. FDK ships no fonts of its own — it renders with the
 * fonts already installed on the system, discovered on its own (no
 * fontconfig needed): standard font directories, XDG data dirs, and the
 * FDK_FONT_PATH environment variable (colon-separated directories,
 * searched first). Parsing and rasterization are built into FDK as raw C
 * (TrueType 'glyf', OpenType/CFF Type 2 and .ttc collections; no
 * FreeType). Every glyph is rasterized with exact area coverage at its
 * quarter-pixel position, grid-fitted at text sizes (vertical stems to
 * pixel columns, baselines and flat strokes to pixel rows) and blended
 * through a gamma/contrast table (plain coverage by default), so text
 * is placed exactly and its edges are sharp.
 *
 * Layout runs in 26.6 fixed point (1/64 px): advances accumulate without
 * rounding, so a string's width, a caret's position and the pen after
 * the last glyph always agree. The classic whole-pixel API rounds the
 * result; the *_266 variants keep the fraction.
 */

/* 26.6 fixed point helpers */
#define FDK_26_6_ONE 64
#define FDK_26_6(v) ((int)((v) * 64.0 + 0.5)) /* px -> 26.6 */
#define FDK_INT_TO_26_6(v) ((v) * 64)
#define FDK_26_6_ROUND(v) (((v) + 32) >> 6) /* nearest px */
#define FDK_26_6_FLOOR(v) ((v) >> 6)
#define FDK_26_6_TO_DBL(v) ((v) / 64.0)

typedef struct fdk_font fdk_font;

typedef struct {
    char path[512];    /* font file (symlinks resolved)                    */
    char family[96];   /* e.g. "DejaVu Sans"                               */
    char style[32];    /* e.g. "Regular", "Bold"                           */
    int weight;        /* OS/2 usWeightClass (400 = regular), 0 = unknown  */
    bool italic_face;  /* OS/2 fsSelection ITALIC bit                      */
    bool pictorial;    /* PANOSE says symbols/emoji, not text              */
} fdk_font_info;

/* Enumerate the system fonts (recursive, deterministic order, capped at
 * max_out entries; returns the total found). */
FDK_API int fdk_font_enumerate(fdk_font_info *out, int max_out);

/* Load a font face at a pixel height (size in px per em). face_index
 * selects a face inside a .ttc/.otc collection (use 0 otherwise).
 * Returns NULL and sets fdk_last_error() on failure. */
FDK_API fdk_font *fdk_font_load(const char *path, int face_index, int pixel_height);

/* Same, with a fractional size (a 1.5x scaled UI asks for 18.75 px, and
 * rounding it to 19 makes every line 1/64 px too wide per glyph). */
FDK_API fdk_font *fdk_font_load_px(const char *path, int face_index, double px);

/* The best text font found on the system: well-known families first
 * (DejaVu Sans, Liberation Sans, Noto Sans, ...), then any family that
 * names itself Sans/Serif/Mono. Candidates must actually render basic
 * latin text — symbols, emoji and pictorial fonts are never picked, and
 * if no text font exists the call fails with a clear error instead of
 * silently rendering garbage. */
FDK_API fdk_font *fdk_font_load_default(int pixel_height);
FDK_API fdk_font *fdk_font_load_default_px(double px);

/* Identify a loaded font (family, style, file) — what the default picker
 * chose, for diagnostics and font browsers. */
FDK_API void fdk_font_get_info(const fdk_font *font, fdk_font_info *out);

FDK_API void fdk_font_destroy(fdk_font *font);

/* Change the pixel height; clears the glyph cache. */
FDK_API int fdk_font_set_size(fdk_font *font, int pixel_height);
FDK_API int fdk_font_set_size_px(fdk_font *font, double px);
FDK_API double fdk_font_pixel_height(const fdk_font *font);

/* Grid fitting (light autohinting): on by default. It snaps vertical
 * stems to whole pixel columns and baselines, x-height and flat strokes
 * to whole pixel rows below 36 px, and is bypassed above that (display
 * sizes keep their exact outlines). */
FDK_API void fdk_font_set_grid_fit(fdk_font *font, bool on);
FDK_API bool fdk_font_grid_fit(const fdk_font *font);

/* Embedded bitmap strikes (the EBLC/EBDT tables, with the scaled strikes
 * of EBSC), on by default. A font with outlines draws a glyph from a
 * strike only when the font's pixel size (rounded) is the strike's, and
 * takes the glyph's advance from the bitmap, as FreeType and the desktop
 * rasterizers do; a bitmap-only font (no outlines) takes the strike
 * nearest its size and scales its bitmaps between strikes. A variable
 * font away from its default coordinates always draws its outlines.
 * Off, the outlines draw at every size (a bitmap-only font then draws
 * nothing). Setting it clears the glyph cache. */
FDK_API void fdk_font_set_embedded_bitmaps(fdk_font *font, bool on);
FDK_API bool fdk_font_embedded_bitmaps(const fdk_font *font);

FDK_API int fdk_font_ascent(const fdk_font *font);   /* px above the baseline */
FDK_API int fdk_font_descent(const fdk_font *font);   /* px below the baseline */
FDK_API int fdk_font_line_height(const fdk_font *font);
/* the same metrics unrounded (26.6 px) */
FDK_API int fdk_font_ascent_266(const fdk_font *font);
FDK_API int fdk_font_descent_266(const fdk_font *font);
FDK_API int fdk_font_line_height_266(const fdk_font *font);

/* A font's vertical metrics at its size, 26.6 px: the ascent and
 * descent (hhea), the line gap, the x and cap heights (OS/2, 0 when the
 * font does not say), the underline (post) and the strikeout line
 * (OS/2). The positions are offsets from the baseline, positive down;
 * a thickness or position the font lacks is 0. */
typedef struct {
    int ascent, descent, line_gap;
    int x_height, cap_height;
    int underline_position, underline_thickness;
    int strikeout_position, strikeout_thickness;
} fdk_font_metrics;
FDK_API void fdk_font_get_metrics(const fdk_font *font, fdk_font_metrics *out);

/* Draw UTF-8 text with the baseline at (x, y). len < 0 means NUL-
 * terminated. Returns the pen position after the last glyph (rounded
 * to whole pixels; see fdk_canvas_draw_text_266 for the exact pen). */
FDK_API int fdk_canvas_draw_text(fdk_canvas *cv, const fdk_font *font, int x, int y,
                         const char *utf8, int len, fdk_color color);

/* The exact-pen variants: x and the return value are 26.6 px. Draw a
 * line in several calls and the pieces join where the pen left off; the
 * returned pen equals fdk_text_width_266 of the text plus x. */
FDK_API int fdk_canvas_draw_text_266(fdk_canvas *cv, const fdk_font *font, int x266,
                             int y, const char *utf8, int len,
                             fdk_color color);

/* One shaped glyph: the glyph id, its placement in 26.6 px (x_advance,
 * x_offset, y_offset) and the byte index it came from. */
typedef struct {
    uint32_t gid;
    int x_advance, x_offset, y_offset;
    uint32_t cluster;
} fdk_shaped_glyph;

/* Shape UTF-8 into glyphs with the built-in engine (src/otlayout.c):
 * the characters through the font's cmap (a combining mark composes
 * with the glyph before it when the font has the composed character,
 * a character the font lacks is drawn through its canonical
 * decomposition), then the font's GSUB (the default features of the
 * script, the Unicode joining forms of the cursive scripts, the
 * features set with fdk_font_set_feature) and GPOS (ligature, pair,
 * cursive and mark positioning), then the legacy kern table when GPOS
 * positions nothing. The glyphs come back in logical order (the text
 * pipeline reorders right-to-left runs when drawing).
 * Returns the glyph count, or 0 on error / max too small.
 * FDK_SHAPE_VISUAL: the input is already in visual order (an RTL
 * line FDK reordered before). */
#define FDK_SHAPE_VISUAL 1
FDK_API size_t fdk_font_shape(const fdk_font *font, const char *utf8, int len,
                      fdk_shaped_glyph *out, size_t max, int flags);

/* OpenType features of the built-in shaper (see fdk_set_shaper). It
 * applies the font's default features — ccmp, locl, rlig, liga, clig,
 * calt, and for Arabic scripts isol, fina, medi, init; kern and dist in
 * GPOS — and the features set here. A value of 0 switches a default
 * feature off, 1 switches one on, a value above 1 selects that
 * alternate of an alternate substitution (the first by default). A
 * feature the font lacks changes nothing. */
#define FDK_OT_TAG(a, b, c, d)                                                  \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
FDK_API bool fdk_font_set_feature(fdk_font *font, uint32_t tag, uint32_t value);
/* The feature tags a script's language systems define in the font's
 * GSUB and GPOS tables (script: an FDK_OT_TAG; a font without it answers
 * for DFLT): at most `cap` into `tags`; the number found, -1 on error. */
FDK_API int fdk_font_features(const fdk_font *font, uint32_t script, uint32_t *tags,
                              int cap);
/* The language the font's language systems are chosen for, as a BCP 47
 * tag ("mk", "tr", "zh-Hant"): the font's `locl` feature then gives the
 * language its own glyphs where it defines them (Liberation Sans draws
 * the Cyrillic б the Macedonian way under "mk"). The tag is mapped to
 * the OpenType language system tags of the registered list; a tag the
 * list lacks, NULL or "" selects the font's default language system.
 * Returns false on a bad argument (a tag longer than 15 bytes). */
FDK_API bool fdk_font_set_language(fdk_font *font, const char *language);
FDK_API const char *fdk_font_language(const fdk_font *font);

/* Variable fonts. A variable font interpolates its outlines and
 * advances between the extremes of its axes (wght 200..900, for one);
 * the default coordinate of every axis is the font's static outlines.
 * A coordinate is set in design units and clamped to the axis range; a
 * static font has no axes and refuses every coordinate. */
#define FDK_VAR_AXES_MAX 8
typedef struct {
    uint32_t tag;     /* an FDK_OT_TAG, e.g. FDK_OT_TAG('w', 'g', 'h', 't') */
    double minimum;   /* the axis range in design units */
    double def;
    double maximum;
    double value;     /* the coordinate in effect */
} fdk_variation_axis;
/* The axes, at most `cap`; their number (0 for a static font). */
FDK_API int fdk_font_variation_axes(const fdk_font *font, fdk_variation_axis *out,
                                    int cap);
/* Set one axis; the outlines and advances follow at once. Returns false
 * for a static font or an axis the font lacks. */
FDK_API bool fdk_font_set_variation(fdk_font *font, uint32_t tag, double value);
/* The coordinate of an axis; `def` when the axis is not set, NaN when
 * the font lacks the axis. */
FDK_API double fdk_font_variation(const fdk_font *font, uint32_t tag);
typedef struct {
    char name[64];    /* the instance's name from the font */
    int n_coords;
    uint32_t tags[FDK_VAR_AXES_MAX];
    double values[FDK_VAR_AXES_MAX];
} fdk_named_instance;
/* The named instances the font defines (Regular, Bold, ...), at most
 * `cap`; their number (0 for a static font). */
FDK_API int fdk_font_named_instances(const fdk_font *font, fdk_named_instance *out,
                                     int cap);
/* Set every axis to a named instance's coordinates (the index into
 * fdk_font_named_instances). Returns false for a bad index. */
FDK_API bool fdk_font_set_named_instance(fdk_font *font, int index);
/* The shaper behind fdk_font_shape and the text drawing. Every value
 * selects the built-in engine: it applies the font's own GSUB and GPOS
 * (ligatures, contextual and alternate substitutions, GDEF glyph
 * classes and lookup flags, pair, single, cursive and mark
 * adjustments), the Unicode joining of the cursive scripts, and the
 * legacy kern table when GPOS positions nothing. The HarfBuzz bridge
 * (libharfbuzz loaded at run time) was retired; FDK_SHAPER_HARFBUZZ
 * stays in the enumeration for compatibility and selects the built-in
 * engine like the others. Returns 0, -1 on an unknown shaper. */
typedef enum {
    FDK_SHAPER_AUTO = 0,
    FDK_SHAPER_BUILTIN,
    FDK_SHAPER_HARFBUZZ
} fdk_shaper;
FDK_API int fdk_set_shaper(fdk_shaper shaper);
FDK_API fdk_shaper fdk_get_shaper(void);
/* the shaper that shaped the last run: always FDK_SHAPER_BUILTIN */
FDK_API fdk_shaper fdk_shaper_last(void);

/* Font fallback. A font maps the characters it was made for; the ones
 * it lacks (a CJK ideograph in Latin text, an emoji) are drawn by
 * fallback fonts, tried in this order: the explicit list below, then
 * the system's fonts. Every font starts with the system search on and
 * an empty list. A character nothing covers stays with the font itself
 * (.notdef). Combining marks, variation selectors and the joiners stay
 * with the font of the character before them. All text drawing and
 * measuring (fdk_canvas_draw_text, fdk_text_width, the widgets) goes
 * through the fallbacks. */
FDK_API bool fdk_font_set_fallbacks(fdk_font *font, fdk_font *const *fallbacks,
                                    int count);
/* The fallback fonts are borrowed: the caller keeps them alive for as
 * long as the font draws. At most FDK_FALLBACK_MAX; count 0 clears the
 * list. Returns false (and changes nothing) on a bad argument. */
#define FDK_FALLBACK_MAX 8
FDK_API int fdk_font_fallback_count(const fdk_font *font);
/* The system search reads each font file of the system font
 * directories once per process, the first time a character needs a
 * script no loaded font covers, and keeps at most 32 of the files that
 * covered something loaded. It is what a default font owes a text in
 * any script; switch it off for drawing that must show only the font's
 * own glyphs. Returns false on a bad argument. */
FDK_API bool fdk_font_set_system_fallback(fdk_font *font, bool on);
FDK_API bool fdk_font_system_fallback(const fdk_font *font);
/* Does a glyph other than .notdef exist for the code point in the font
 * or one of its fallbacks? The system search runs when it has to. */
FDK_API bool fdk_font_covers(const fdk_font *font, uint32_t codepoint);
/* The font that draws the code point: the font itself when nothing
 * covers it. The pointer stays valid until the font it names is
 * destroyed or fdk_shutdown; copy what is needed in between. */
FDK_API const fdk_font *fdk_font_for(const fdk_font *font, uint32_t codepoint);

/* Draw a shaped run (the baseline at x, y). Returns the new pen. */
FDK_API int fdk_canvas_draw_shaped(fdk_canvas *cv, const fdk_font *font, int x,
                           int y, const fdk_shaped_glyph *glyphs,
                           size_t n, fdk_color color);
FDK_API int fdk_canvas_draw_shaped_266(fdk_canvas *cv, const fdk_font *font,
                               int x266, int y,
                               const fdk_shaped_glyph *glyphs, size_t n,
                               fdk_color color);

/* Retired with the HarfBuzz bridge: always false (libharfbuzz is the
 * reference of the test suite only, never loaded by the library). */
FDK_API bool fdk_harfbuzz_available(void);

/* Advance width of UTF-8 text in pixels (no drawing). */
FDK_API int fdk_text_width(const fdk_font *font, const char *utf8, int len);
FDK_API int fdk_text_width_266(const fdk_font *font, const char *utf8, int len);
/* One visual line, with each span shaped independently. */
typedef struct {
    const fdk_font *font;
    const char *text;
    fdk_color foreground, background;
    bool underline, strike;
} fdk_text_span;
FDK_API int fdk_canvas_draw_spans(fdk_canvas *, int x, int baseline,
                                  const fdk_text_span *, size_t count);

/* Unicode text segmentation over UTF-8 (Unicode 16.0): grapheme
 * clusters and word boundaries (UAX #29), line break opportunities
 * (UAX #14) and scripts (UAX #24). A boundary predicate tells whether
 * a boundary falls at byte `at`; the ends of the string (0 and len)
 * are grapheme and word boundaries, and len is a line break; a
 * position inside a character is never one. A step returns the next
 * or previous boundary from `at` (len at the end, 0 at the start of
 * the text), or -1 for a bad argument. An invalid byte is a segment of
 * its own. */
FDK_API bool fdk_utf8_grapheme_boundary(const char *utf8, int len, int at);
FDK_API int fdk_utf8_next_grapheme(const char *utf8, int len, int at);
FDK_API int fdk_utf8_prev_grapheme(const char *utf8, int len, int at);
FDK_API bool fdk_utf8_word_boundary(const char *utf8, int len, int at);
FDK_API int fdk_utf8_next_word(const char *utf8, int len, int at);
FDK_API int fdk_utf8_prev_word(const char *utf8, int len, int at);
/* Line breaks by the Unicode rules: breaks at spaces, after hyphens,
 * between ideographs, never inside a word, a number, a quotation of
 * the word it quotes or an emoji sequence. Mandatory breaks (newline,
 * U+2028/U+2029, U+0085) are reported like any other break; the
 * caller tells them apart by the character before. flags:
 * FDK_LINE_BREAK_CHINESE treats the small kana class as ideographs
 * (CJKV text: a line may start anywhere). */
#define FDK_LINE_BREAK_CHINESE 1
FDK_API bool fdk_utf8_line_break_boundary(const char *utf8, int len, int at, int flags);
FDK_API int fdk_utf8_next_line_break(const char *utf8, int len, int at, int flags);
FDK_API int fdk_utf8_prev_line_break(const char *utf8, int len, int at, int flags);
/* The script of the character at byte `at` as an ISO 15924 code
 * packed big-endian (FDK_SCRIPT('L', 'a', 't', 'n') is Latin,
 * FDK_SCRIPT('Z', 'y', 'y', 'y') Common); Common and Inherited
 * characters (spaces, digits, punctuation, marks) take the script of
 * the text around them. fdk_utf8_next_script_run returns the byte
 * where the script changes after `at` (len when it does not). */
#define FDK_SCRIPT(a, b, c, d) \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
FDK_API uint32_t fdk_utf8_script(const char *utf8, int len, int at);
FDK_API int fdk_utf8_next_script_run(const char *utf8, int len, int at);

/* ---- Hyphenation ------------------------------------------------------- */

/* A hyphenator holds hyphenation patterns and applies Liang's algorithm:
 * a word is wrapped in dots, every pattern that matches a part of it
 * raises the values of the gaps between its letters, and a hyphen may go
 * into a gap whose value is odd, as far from both ends of the word as
 * the minima ask. Two file formats are read, both as UTF-8: TeX's — the
 * \patterns{...} block of a pattern file such as hyph-en-us.tex with
 * the \hyphenation{...} exceptions, the minima defaulting to TeX's 2
 * and 3 unless \lefthyphenmin and \righthyphenmin or
 * fdk_hyphenator_set_minima say otherwise — and the dictionary format
 * of hunspell and libhyphen (an encoding name on the first line,
 * LEFTHYPHENMIN and RIGHTHYPHENMIN lines, one pattern per line; the
 * minima default to libhyphen's 2 and 2). No patterns ship with the
 * toolkit: an application loads those of its language. The lookup is
 * case-insensitive; a word is a run of letters (its combining marks
 * stay with their letter), words with a digit are left alone and a gap
 * at an apostrophe is never a point. */
typedef struct fdk_hyphenator fdk_hyphenator;

/* Load the patterns of a file; NULL when the file cannot be read, is
 * not UTF-8 (a dictionary in another encoding names it in the error),
 * has no patterns or is too large (fdk_last_error says which). The same
 * bytes from memory. */
FDK_API fdk_hyphenator *fdk_hyphenator_load(const char *path);
FDK_API fdk_hyphenator *fdk_hyphenator_load_mem(const void *data, size_t size);
FDK_API void fdk_hyphenator_destroy(fdk_hyphenator *h);
/* The number of patterns and of exceptions loaded. */
FDK_API bool fdk_hyphenator_stats(const fdk_hyphenator *h, int *patterns, int *exceptions);
/* The fewest letters before and after a hyphen; both at least 1. */
FDK_API bool fdk_hyphenator_set_minima(fdk_hyphenator *h, int left, int right);
FDK_API void fdk_hyphenator_minima(const fdk_hyphenator *h, int *left, int *right);
/* The byte offsets of the letters a hyphen may go before (where the next
 * line would start), in increasing order: at most cap of them are stored
 * in out and the total count is returned, so cap 0 counts the points.
 * -1 when the text is not UTF-8 (fdk_last_error). */
FDK_API int fdk_hyphenator_points(const fdk_hyphenator *h, const char *utf8, int len, int *out,
                                  int cap);

/* ---- Rich paragraphs --------------------------------------------------- */

/* A paragraph lays UTF-8 text with runs of attributes out at a wrap
 * width: lines broken by the Unicode rules, ordered by the bidi
 * algorithm, aligned or justified, with tab stops and elision. It
 * answers where the lines, the carets and the selected ranges are,
 * and draws itself onto a canvas. Fonts are borrowed; the text is
 * copied. Positions and sizes are 26.6 pixels unless a name says px. */
typedef struct fdk_paragraph fdk_paragraph;

typedef enum { FDK_TEXT_AUTO, FDK_TEXT_LTR, FDK_TEXT_RTL } fdk_text_direction;
typedef enum {
    FDK_TEXT_ALIGN_START,   /* at the base direction's start edge */
    FDK_TEXT_ALIGN_CENTER,
    FDK_TEXT_ALIGN_END,
    FDK_TEXT_ALIGN_JUSTIFY  /* the spaces of every line but the last stretch */
} fdk_text_align;
/* Which character a caret at a byte offset sticks to: the one before
 * the offset (AFTER) or the one after it (BEFORE). The two draw at the
 * same place except where a line holds runs of opposite direction. */
typedef enum { FDK_AFFINITY_AFTER = 0, FDK_AFFINITY_BEFORE = 1 } fdk_caret_affinity;

/* Attributes over a byte range; the latest style covering a byte wins
 * for it. A NULL font is the paragraph's font; a background with no
 * alpha draws none. */
typedef struct {
    int start, end; /* end < 0: to the end of the text */
    const fdk_font *font;
    fdk_color foreground, background;
    bool underline, strike;
    int rise; /* the baseline shift, 26.6 px */
} fdk_run_style;

typedef enum { FDK_TAB_LEFT, FDK_TAB_RIGHT, FDK_TAB_CENTER } fdk_tab_align;
typedef struct {
    int position; /* from the line's start edge, 26.6 px */
    fdk_tab_align align;
} fdk_tab_stop;

/* An integer box in 26.6 px. */
typedef struct { int x, y, w, h; } fdk_rect_266;

typedef struct {
    int start, end; /* the line's bytes; end excludes its line break */
    int x, y;       /* where the line's content starts, in paragraph
                     * coordinates (the alignment's shift) */
    int width, height; /* the content's extent along the line and across
                        * it (a vertical line is a column) */
    int baseline;   /* the baseline's y (horizontal writing) or x */
    int ascent;     /* from the line's top edge to the baseline */
} fdk_line_info;

typedef enum {
    FDK_MOVE_LEFT,        /* the previous caret position visually */
    FDK_MOVE_RIGHT,
    FDK_MOVE_UP,
    FDK_MOVE_DOWN,
    FDK_MOVE_LINE_START,  /* the visual start of the line */
    FDK_MOVE_LINE_END,
    FDK_MOVE_START,
    FDK_MOVE_END,
    FDK_MOVE_CHAR_FORWARD,  /* the next grapheme cluster in logical order */
    FDK_MOVE_CHAR_BACKWARD,
    FDK_MOVE_WORD_RIGHT,  /* the next word boundary in logical order */
    FDK_MOVE_WORD_LEFT
} fdk_caret_move;

FDK_API fdk_paragraph *fdk_paragraph_create(const char *utf8, int len);
FDK_API void fdk_paragraph_destroy(fdk_paragraph *p);
/* Returns the style's index, or -1 for a bad range (nothing is added). */
FDK_API int fdk_paragraph_add_style(fdk_paragraph *p, const fdk_run_style *style);
FDK_API void fdk_paragraph_clear_styles(fdk_paragraph *p);
FDK_API void fdk_paragraph_set_font(fdk_paragraph *p, const fdk_font *font);
FDK_API const fdk_font *fdk_paragraph_font(const fdk_paragraph *p);
/* The wrap width; 0 puts a hard line break between every line only. */
FDK_API void fdk_paragraph_set_width(fdk_paragraph *p, int width266);
/* The line height of every line (0: the fonts' own). */
FDK_API void fdk_paragraph_set_line_height(fdk_paragraph *p, int height266);
/* An indent of the first line. */
FDK_API void fdk_paragraph_set_indent(fdk_paragraph *p, int indent266);
/* Keep at most this many lines; a longer paragraph ends in an
 * ellipsis (fdk_paragraph_ellipsized tells). 0 keeps every line. */
FDK_API void fdk_paragraph_set_max_lines(fdk_paragraph *p, int lines);
/* The ellipsis text (a copy; NULL: U+2026). */
FDK_API void fdk_paragraph_set_ellipsis(fdk_paragraph *p, const char *utf8);
FDK_API void fdk_paragraph_set_direction(fdk_paragraph *p, fdk_text_direction dir);
FDK_API void fdk_paragraph_set_align(fdk_paragraph *p, fdk_text_align align);
/* Vertical writing: the lines become columns from right to left;
 * ideographs and kana stand upright (in their vertical forms where the
 * font has them, placed by its vertical metrics — vmtx, VORG and VVAR —
 * or, without those, centered by their horizontal advance), the rest
 * turns 90 degrees. */
FDK_API void fdk_paragraph_set_vertical(fdk_paragraph *p, bool vertical);
/* Hyphenation: a word that does not fit its line is cut at the last of
 * its points (fdk_hyphenator_points) that fits, and a hyphen is drawn
 * after the line. The hyphenator is borrowed, not owned; NULL turns
 * hyphenation off (the default). Horizontal text only. */
FDK_API void fdk_paragraph_set_hyphenator(fdk_paragraph *p, const fdk_hyphenator *h);
FDK_API const fdk_hyphenator *fdk_paragraph_hyphenator(const fdk_paragraph *p);
/* The line breaking flags: FDK_LINE_BREAK_CHINESE lets a line start
 * before the small kana (Japanese text set tightly). */
FDK_API void fdk_paragraph_set_line_break_flags(fdk_paragraph *p, int flags);
/* A tab stop at a position from the line's start edge; a tab advances
 * to the next stop (without stops: a grid of 8 spaces). With a right
 * or center stop the text after the tab ends at, or centers on, the
 * stop. Returns the stop's index, or -1 for a duplicate or bad one. */
FDK_API int fdk_paragraph_add_tab_stop(fdk_paragraph *p, int position266, fdk_tab_align align);
FDK_API void fdk_paragraph_clear_tabs(fdk_paragraph *p);

FDK_API int fdk_paragraph_line_count(const fdk_paragraph *p);
/* The extent of the laid-out paragraph. */
FDK_API int fdk_paragraph_width_266(const fdk_paragraph *p);
FDK_API int fdk_paragraph_height_266(const fdk_paragraph *p);
FDK_API bool fdk_paragraph_ellipsized(const fdk_paragraph *p);
FDK_API bool fdk_paragraph_line(const fdk_paragraph *p, int index, fdk_line_info *out);

/* Draw the paragraph with its top-left corner at (x266, y266). */
FDK_API void fdk_canvas_draw_paragraph(fdk_canvas *cv, const fdk_paragraph *p, int x266,
                                       int y266);

/* The byte offset of the caret nearest to a point in paragraph
 * coordinates (a point above or below every line is the start or the
 * end); affinity tells which character it sticks to. -1 for a bad
 * argument. */
FDK_API int fdk_paragraph_hit_test(const fdk_paragraph *p, int x266, int y266,
                                   fdk_caret_affinity *affinity);
/* The caret at an offset in paragraph coordinates: a line one pixel
 * thick as tall as its line (as wide as its column in vertical
 * writing). False when the offset is out of range. */
FDK_API bool fdk_paragraph_caret_rect(const fdk_paragraph *p, int byte,
                                      fdk_caret_affinity affinity, fdk_rect_266 *out);
/* The line holding an offset (the offset after a line break is the
 * next line's). */
FDK_API int fdk_paragraph_caret_line(const fdk_paragraph *p, int byte);
/* Boxes in paragraph coordinates covering a logical byte range: one
 * per visual run piece on each line it touches. Returns how many boxes
 * the range has; at most cap are written (a caller retries with room
 * when the count is larger). -1 for a bad range. */
FDK_API int fdk_paragraph_selection_rects(const fdk_paragraph *p, int start, int end,
                                          fdk_rect_266 *out, int cap);
/* The caret offset after a movement; out_affinity (may be NULL) gets
 * its side. Movement stays within the text. */
FDK_API int fdk_paragraph_move_caret(const fdk_paragraph *p, int byte,
                                    fdk_caret_affinity affinity, fdk_caret_move move,
                                    fdk_caret_affinity *out_affinity);
/* Small, self-contained SVG icons. Supports viewBox, rect, circle,
 * line and filled paths (every SVG 1.1 command: M L H V C S Q T A Z and
 * their relative forms), with #RRGGBB and currentColor, and a transform
 * attribute on every shape (matrix, translate, scale, rotate, skewX,
 * skewY). Rejects unsupported elements. */
FDK_API bool fdk_canvas_draw_svg(fdk_canvas *, int x, int y, int size,
                                const char *svg, fdk_color current_color);
/* A symbolic icon: every shape is filled with fg whatever its own fill
 * or currentColor, and a shape whose class lists success, warning or
 * error takes that colour instead (a colour of 0 keeps the shape's own
 * fill). A foreground with less alpha gives the disabled look. The same
 * grammar and the same refusals as fdk_canvas_draw_svg. */
FDK_API bool fdk_canvas_draw_svg_symbolic(fdk_canvas *, int x, int y, int size,
                                          const char *svg, fdk_color fg, fdk_color success,
                                          fdk_color warning, fdk_color error);

/* An animated SVG: the same grammar with animate, animateTransform and
 * set elements as children of a shape (begin, dur, repeatCount,
 * fill="freeze"|"remove", calcMode="linear"|"discrete", from/to or a
 * values list, additive="sum" for transforms; x y width height rx cx cy
 * r x1 y1 x2 y2 stroke-width opacity fill stroke transform). The static
 * drawing functions show the document at time 0. fdk_svg_animation_load
 * validates the whole document once (NULL with fdk_last_error() set);
 * the draw functions render it at a time in seconds. The duration is
 * the end of the last finite animation (0 for a document without
 * animation); a document with an animation repeating indefinitely loops,
 * and its frames cover the longest repeat (or the end of the finite
 * animations when that is later; the finite parts then restart with
 * every loop). fdk_svg_animation_frames renders the frames for the image
 * widget (fdk_widget_set_anim_image) at fps per second, up to 3600
 * frames and 128 MiB of pixels; a finite document ends on its last
 * state. */
typedef struct fdk_anim_image fdk_anim_image; /* the animated picture type, defined below */
typedef struct fdk_svg_animation fdk_svg_animation;
FDK_API fdk_svg_animation *fdk_svg_animation_load(const char *svg);
FDK_API void fdk_svg_animation_free(fdk_svg_animation *a);
FDK_API double fdk_svg_animation_duration(const fdk_svg_animation *a);
FDK_API bool fdk_svg_animation_loops(const fdk_svg_animation *a);
FDK_API bool fdk_svg_animation_draw(const fdk_svg_animation *a, fdk_canvas *, int x, int y,
                                    int size, fdk_color current_color, double seconds);
FDK_API bool fdk_svg_animation_draw_symbolic(const fdk_svg_animation *a, fdk_canvas *, int x, int y,
                                             int size, fdk_color fg, fdk_color success,
                                             fdk_color warning, fdk_color error, double seconds);
FDK_API fdk_anim_image *fdk_svg_animation_frames(const fdk_svg_animation *a, int size,
                                                 fdk_color current_color, int fps);
/* Click targets: the shapes of a document in order. fdk_svg_hit_test
 * gives the index of the topmost shape whose filled area (a line's
 * stroke; rounded corners count as square) contains the canvas pixel
 * (px, py) of the icon drawn at (x, y, size) in its state at `seconds`,
 * or -1 when the point is on no shape. fdk_svg_shape_count gives the
 * number of shapes and fdk_svg_shape_id the id attribute of one (a
 * malloc'd string, empty when it has none; free it), so an application
 * can react to clicks on named parts of an icon. */
FDK_API int fdk_svg_hit_test(const fdk_svg_animation *a, int x, int y, int size, int px, int py,
                             double seconds);
FDK_API int fdk_svg_shape_count(const fdk_svg_animation *a);
FDK_API char *fdk_svg_shape_id(const fdk_svg_animation *a, int index);

/*
 * Antialiasing gamma correction. A 50% covered pixel of black text on
 * white is 50% of the pixel voltage, but only about 22% of the light —
 * so raw coverage blends make dark text look smeared and light text on
 * a dark background look thin. FDK builds a per-text-color coverage
 * table (the model Skia uses): gamma is the display's transfer exponent
 * (2.2 ≈ sRGB), contrast in 0..1 boosts the mid tones of dark text.
 * The default is the identity table (gamma 1, contrast 0): plain
 * coverage, as FreeType, GTK and Qt blend it — the darker, sharper
 * look on a 1x display. Both values can be overridden per process with
 * FDK_TEXT_GAMMA and FDK_TEXT_CONTRAST and changed at run time
 * (Skia's look is gamma 2.2, contrast 0.5).
 */
FDK_API void fdk_text_set_gamma(double gamma);
FDK_API void fdk_text_set_contrast(double contrast);
FDK_API double fdk_text_gamma(void);
FDK_API double fdk_text_contrast(void);

/*
 * Subpixel (LCD) antialiasing. A grayscale render takes one coverage
 * sample per pixel, so the edge of a steep diagonal steps a whole pixel
 * at a time and its fringes swap sides every other row — the "waves" a
 * bold V shows at text sizes. An LCD render samples three times per
 * pixel in x, once per sub-pixel, and low-pass filters the rows
 * (FreeType's default filter, what GTK and Qt use with fontconfig's
 * lcdfilter), which makes an edge step at a third of the resolution.
 * The colour fringes this trades in fuse on a panel whose sub-pixels
 * run red, green, blue from the left (FDK_SUBPIXEL_RGB) or the other
 * way (FDK_SUBPIXEL_BGR); on a panel with another order, or when the
 * canvas is scaled after rendering, they show, and grayscale is the
 * safe choice.
 *
 * The default follows the platform: the sub-pixel order the Wayland
 * compositor reports for the output, else the Xft.rgba X resource on
 * X11, else grayscale. FDK_TEXT_RGBA=rgb|bgr|none overrides that per
 * process and fdk_text_set_subpixel() at run time; glyphs drawn stay
 * as they are, the next draw re-renders them.
 */
typedef enum {
    FDK_SUBPIXEL_NONE = 0, /* grayscale antialiasing */
    FDK_SUBPIXEL_RGB,      /* LCD, red sub-pixel leftmost */
    FDK_SUBPIXEL_BGR,      /* LCD, blue sub-pixel leftmost */
} fdk_subpixel;

FDK_API void fdk_text_set_subpixel(fdk_subpixel mode);
FDK_API fdk_subpixel fdk_text_subpixel(void);

/* -------------------------------------------------------------- clipboard */

/*
 * UTF-8 text clipboard. set_text claims CLIPBOARD. Use the dedicated
 * PRIMARY API for X11 selection handling. get_text reads the
 * current selection, waiting up to timeout_ms. Text can exceed
 * FDK_CLIPBOARD_MAX, a legacy buffer size. Counts must fit in int.
 */
#define FDK_CLIPBOARD_MAX (256 * 1024)

/* Returns 0 on success. */
FDK_API int fdk_clipboard_set_text(const char *utf8);

/* Copy the current selection into buf (NUL-terminated). Returns the byte
 * length copied, 0 when the clipboard is empty or unavailable. */
FDK_API int fdk_clipboard_get_text(char *buf, size_t cap, int timeout_ms);
/* A nonempty UTF-8 selection, or NULL. The caller must free the result. */
FDK_API char *fdk_clipboard_read_text(int timeout_ms);

/* ---------------------------------------------------------------- widgets ---
 * Phase 3: a retained widget tree with damage-driven redraw, a small
 * layout engine and the core interactive widgets. Every window owns one
 * root widget (created with fdk_widget_create); children are added to
 * containers. fdk_widget_dispatch() feeds events into the tree from the
 * app's event loop, and fdk_widget_frame() repaints what is dirty and
 * presents — no manual drawing needed.
 */

typedef struct fdk_widget fdk_widget;

typedef enum {
    FDK_W_CONTAINER, /* lays out its children (the root is one)  */
    FDK_W_BUTTON,    /* label + click                            */
    FDK_W_LABEL,     /* non-interactive text                     */
    FDK_W_ENTRY,     /* one-line text editor with a caret        */
    FDK_W_CHECKBOX,  /* label + toggle box                       */
    FDK_W_RADIO,     /* label + radio dot; radios in the same
                        parent form a group                      */
    FDK_W_TEXTVIEW,  /* multi-line read-only text, wraps, scrolls */
    FDK_W_LIST,      /* selectable rows, scrolled                */
    FDK_W_SCROLLBAR, /* vertical scrollbar (drag with grab)      */
    FDK_W_TEXTEDIT,  /* multi-line text editor (see Phase 7)      */
    FDK_W_MENUBAR,   /* a row of menus (fdk_widget_menu_add)      */
    FDK_W_IMAGE,     /* shows an fdk_image (fdk_widget_set_image)  */
    FDK_W_OVERLAY,   /* stack: children paint over each other (A3)   */
    FDK_W_FLOW,      /* wraps children into rows (A3)                */
    FDK_W_SLIDER,    /* drag handle on a track (C)                   */
    FDK_W_PROGRESS,  /* determinate + indeterminate bar (C)          */
    FDK_W_SPIN,      /* numeric entry with +/- steppers (C)           */
    FDK_W_COMBO,     /* dropdown over a list of choices (C)          */
    FDK_W_SWITCH,    /* on/off toggle (C)                            */
    FDK_W_SPINNER,   /* busy animation (C)                          */
    FDK_W_SEPARATOR, /* visual rule (C)                              */
    FDK_W_GROUPBOX,  /* frame with a title (C)                       */
    FDK_W_STATUSBAR, /* bottom message strip (C)                     */
    FDK_W_TOOLBAR,   /* button row container (C)                     */
    FDK_W_EXPANDER,  /* disclosure triangle + child (C)              */
    FDK_W_LINK,      /* hyperlink-looking button (C)                 */
    FDK_W_SPLIT,    /* two panes + a draggable divider (C)          */
    FDK_W_TREE,     /* nested rows, expand/collapse (C)             */
    FDK_W_TABLE,    /* columns, sortable headers, resizable (C)      */
    FDK_W_CALENDAR, /* month grid + navigation (C)                  */
    FDK_W_TABS,      /* a row of tabs (fdk_widget_tabs_add)       */
    FDK_W_CUSTOM,
    /* display widgets of the second batch (docs/rendering.md) */
    FDK_W_LEVELBAR,  /* a value in a range, continuous or in blocks   */
    FDK_W_LCD,       /* a number on seven-segment cells              */
    FDK_W_INFOBAR,   /* a message strip with buttons and a close box */
    FDK_W_RICHTEXT,  /* styled text with clickable links             */
    /* the button family of the second batch (docs/rendering.md) */
    FDK_W_TOGGLE,    /* a button that stays down (checked)            */
    FDK_W_MENUBUTTON, /* a button that opens a popup menu below it   */
    FDK_W_SPLITBUTTON, /* a button with a separate arrow part opening a menu */
    FDK_W_BUTTONBOX, /* a row of buttons with responses              */
    FDK_W_COLORBUTTON, /* a swatch that opens the colour dialog     */
    FDK_W_FONTBUTTON, /* a font name that opens the font dialog     */
    FDK_W_FILEBUTTON, /* a file name that opens the file dialog     */
    /* the input widgets of the second batch (docs/rendering.md) */
    FDK_W_DIAL,      /* a rotary knob dragged up and down            */
    FDK_W_RANGESLIDER, /* a track with two handles (a low and a high value) */
    FDK_W_KEYSEQ,    /* a keyboard shortcut shown and recorded       */
    /* the containers of the second batch (docs/rendering.md) */
    FDK_W_STACK,     /* one of its children at a time                 */
    FDK_W_REVEALER,  /* shows or hides its child with the layout      */
    FDK_W_FORM,      /* rows of a label and a field                    */
    FDK_W_EMOJICHOOSER, /* a popup grid of emoji                       */
} fdk_widget_type;

/* theme: the default is a clean flat theme; a .fdktheme file is
 * "key = #rrggbb" / "key = number" lines over a default theme */
typedef struct {
    fdk_color window_bg;  /* app background           */
    fdk_color widget_bg;  /* button/entry background  */
    fdk_color widget_bg_hover;
    fdk_color widget_bg_active;
    fdk_color border;     /* 1px widget outline       */
    fdk_color text;       /* normal text              */
    fdk_color text_dim;   /* disabled text            */
    fdk_color accent;     /* focus, selection, radio  */
    int font_size;        /* px per em                */
    int pad;              /* inner widget padding     */
    int spacing;          /* between laid-out children */
} fdk_theme;

FDK_API void fdk_theme_default(fdk_theme *t);
FDK_API int fdk_theme_load(fdk_theme *t, const char *path); /* .fdktheme, 0 on ok */

/* Design tokens in logical pixels. The original theme remains the
 * widget-facing subset so callers compiled with older headers stay valid. */
typedef enum {
    FDK_STYLE_LIGHT, FDK_STYLE_DARK, FDK_STYLE_HIGH_CONTRAST
} fdk_style;
typedef struct { int size, weight, line_height; } fdk_type_style;
typedef struct { int y, blur, opacity_percent; } fdk_elevation;
typedef struct { double x1, y1, x2, y2; } fdk_curve;
typedef struct {
    fdk_theme theme;
    fdk_color view_bg, headerbar, card, accent_fg, accent_hover, accent_active;
    fdk_color destructive, success, warning, error, disabled, focus_ring;
    fdk_color selection, scrollbar, shadow;
    int space[5], radius[3], duration_ms[4];
    fdk_type_style type[5]; /* caption, body, heading, title, display */
    fdk_elevation elevation[4];
    fdk_curve standard, decelerate, accelerate;
    bool reduce_motion;
    double desktop_scale;
} fdk_design;

/* accent == 0 selects the style default. Current reads desktop preferences
 * on the UI thread. Load applies .fdktheme overrides to an initialized design. */
FDK_API void fdk_design_init(fdk_design *out, fdk_style style, fdk_color accent);
FDK_API void fdk_design_current(fdk_design *out);
FDK_API int fdk_design_load(fdk_design *out, const char *path);

/* widget callbacks: fire from fdk_widget_dispatch and fdk_widget_frame */
typedef struct {
    void (*on_click)(fdk_widget *w, void *user);   /* button         */
    void (*on_change)(fdk_widget *w, void *user);  /* check/radio, text edit */
    void (*on_edit)(fdk_widget *w, void *user);    /* entry text edit */
    void (*on_menu)(fdk_widget *w, int item, void *user);   /* menu item, tab */
    void (*on_close)(fdk_widget *w, int item, void *user);  /* a tab's close box */
    /* B1: fires when the user presses Enter in an entry (the caret
     * position does not matter) or activates a list row via double
     * click or Enter. */
    void (*on_activate)(fdk_widget *w, void *user);
} fdk_widget_handlers;

/* layout: a container stacks its children vertically or horizontally,
 * or fills a grid (children in row-major cell order) */
typedef enum { FDK_DIR_V, FDK_DIR_H, FDK_DIR_GRID } fdk_direction;
typedef enum {
    FDK_ALIGN_START, /* children at the leading edge   */
    FDK_ALIGN_CENTER,
    FDK_ALIGN_END,
    FDK_ALIGN_FILL   /* children fill the cross axis  */
} fdk_align;

/* the window's root widget (fills the window; a vertical container) */
FDK_API fdk_widget *fdk_widget_create(fdk_window *win);

FDK_API fdk_widget *fdk_widget_add(fdk_widget *parent, fdk_widget_type type);
FDK_API void fdk_widget_destroy(fdk_widget *w); /* unlinks + frees the subtree */

FDK_API fdk_widget_type fdk_widget_get_type(const fdk_widget *w);

/* the assigned rectangle (window coordinates, after layout) */
FDK_API void fdk_widget_rect(const fdk_widget *w, int *x, int *y, int *width,
                     int *height);
FDK_API fdk_widget *fdk_widget_parent(fdk_widget *w);
FDK_API void fdk_widget_set_text(fdk_widget *w, const char *utf8);
FDK_API const char *fdk_widget_text(fdk_widget *w);

/* Focus a widget (keyboard focus; entries open their input method —
 * Wayland enables the text-input protocol and X11 uses Compose). */
FDK_API void fdk_widget_focus(fdk_widget *w);

/* Ask the platform for an input method on this window (Wayland:
 * zwp_text_input_v3 enable + commit; X11: no-op, Compose runs independently).
 * FDK calls this itself when an entry gains focus; apps with custom
 * text surfaces call it around their focus changes. */
FDK_API void fdk_ime_enable(fdk_window *win);
/* the input purpose (content hints) and the text around the caret,
 * pushed to the input method: Wayland sends set_content_type and
 * set_surrounding_text; XIM has no surrounding-text or content-type
 * concept, so the calls only prime the state there. Privacy modes
 * (PASSWORD, PIN) never send surrounding text. */
FDK_API void fdk_ime_set_hint(fdk_window *win,
                              fdk_ime_purpose purpose);
FDK_API void fdk_ime_set_surrounding(fdk_window *win, const char *text,
                                     unsigned cursor, unsigned anchor);
/* Candidate anchor in canvas pixels. The Wayland backend converts
 * to surface coordinates. Entry/textedit send their caret automatically. */
FDK_API void fdk_ime_set_cursor_rect(fdk_window *win, int x, int y, int w, int h);
/* In-process input methods. Start reconversion on a selection, preview
 * replacements and commit one through the normal editor pipeline. */
FDK_API bool fdk_ime_reconvert(fdk_widget *editor);
FDK_API bool fdk_ime_virtual_key(fdk_widget *editor, fdk_key key, const char *text);
typedef struct { float x, y, pressure; bool stroke_start; } fdk_ink_point;
/* The recognizer returns borrowed UTF-8. NULL rejects the strokes. */
typedef const char *(*fdk_ink_recognizer)(const fdk_ink_point *, size_t, void *);
FDK_API bool fdk_ime_handwrite(fdk_widget *editor, const fdk_ink_point *points,
                                size_t count, fdk_ink_recognizer recognize, void *user);
FDK_API void fdk_ime_disable(fdk_window *win);

/* The widget tree as an accessibility outline (Phase 4): one node per
 * visible widget, depth-first in layout order — the surface a screen
 * reader (or any assistive bridge) consumes. TAB cycles focus through
 * the interactive widgets; ENTER/SPACE work the focused button,
 * checkbox and radio like a click — the keyboard path works everywhere
 * even with no assistive tech installed (list arrows stay with the
 * app's own key handling). */
typedef struct {
    int depth;            /* tree depth (root = 0) */
    fdk_widget_type type;
    char name[256];        /* the text (lists: the selected row) */
    bool visible, enabled, focused, checked, selected;
    int x, y, w, h;       /* window geometry */
    int n_children;
} fdk_a11y_node;
/* Custom widget callbacks are copied. The user pointer is borrowed.
 * Draw and input use window coordinates. Draw inside the supplied clip.
 * Set the accessible name with set_text or fill the node in describe.
 *
 * The vtable is append-only under the ABI rules (docs/abi.md §1.2):
 * callers initialize it with designated initializers and the library
 * treats absent (zero) tail members as "not provided". */
typedef struct {
    void (*measure)(fdk_widget *, int *width, int *height, void *);
    void (*draw)(fdk_widget *, fdk_canvas *, bool focused, void *);
    bool (*input)(fdk_widget *, const fdk_event *, void *);
    void (*describe)(fdk_widget *, fdk_a11y_node *, void *);
    /* Phase 1 custom allocation hook: called with the widget's own
     * assigned rectangle whenever the tree relayouts — after measure,
     * before draw. Window coordinates, same as draw. Use it to move
     * sub-content (e.g. derived children) with the widget; returning
     * nothing. NULL = the assigned rect is enough (the common case).
     * Reentrancy: no tree mutation (add/destroy) from the hook. */
    void (*assign)(fdk_widget *, int x, int y, int width, int height,
                   void *);
    /* Phase 1 size requests in both directions: preferred (natural)
     * AND minimum sizes, optionally separated. NULL (or leaving the
     * outputs untouched) = the measure hook's single size is both.
     * Reentrancy: no tree mutation. */
    void (*size_request)(fdk_widget *, int *min_w, int *min_h,
                         int *nat_w, int *nat_h, void *);
    /* Phase 1 baseline: the y offset of this widget's first text
     * line, in widget coordinates; -1 = no baseline. NULL = -1. */
    int (*baseline)(fdk_widget *, void *);
} fdk_custom_hooks;
FDK_API void fdk_widget_set_custom(fdk_widget *, const fdk_custom_hooks *, void *);
FDK_API void fdk_widget_invalidate(fdk_widget *);

/* ------------------------------------------------------- event phases ---
 * Phase 1 event propagation: every pointer, wheel/scroll, touch,
 * tablet, gesture and key event walks the chain from the root down
 * to the target (CAPTURE), runs the target's normal handling, and
 * then climbs back to the root (BUBBLE). A hook returning true
 * CONSUMES the event — nothing further sees it. That is the
 * arbitration rule: an outer capture beats the target, the target
 * beats the bubble, and the first hook to claim a gesture (or any
 * event) wins it.
 */
typedef bool (*fdk_event_hook_fn)(fdk_widget *w, const fdk_event *ev,
                                  void *user);
/* install on any widget; the id removes it. Key events travel the
 * FOCUS chain (the focused widget to the root); pointer events the
 * hit-test chain. Hooks run before (capture) or after (bubble) the
 * built-in target handling — a consumed capture skips the target
 * and the bubble entirely. */
FDK_API uint64_t fdk_widget_add_capture(fdk_widget *w,
                                        fdk_event_hook_fn fn,
                                        void *user);
FDK_API uint64_t fdk_widget_add_bubble(fdk_widget *w,
                                       fdk_event_hook_fn fn,
                                       void *user);
FDK_API void fdk_widget_remove_hook(fdk_widget *w, uint64_t id);

/* ------------------------------------------------------ size negotiation ---
 * Phase 1 size requests in both directions: the minimum and natural
 * (preferred) size of one widget, the way the layout engine sees
 * it. For built-ins min equals natural today (they do not
 * distinguish); custom widgets separate them through the
 * size_request hook. False (fdk_last_error()) for a bad argument. */
FDK_API bool fdk_widget_size_request(fdk_widget *w, int *min_w,
                                     int *min_h, int *nat_w,
                                     int *nat_h);
/* the baseline (the first text line's y offset in widget
 * coordinates) of one widget: labels, entries, buttons and text
 * views have one; everything else reports -1; custom widgets
 * through the baseline hook */
FDK_API int fdk_widget_baseline(fdk_widget *w);

/* bind an application to a window: its accelerators dispatch
 * during the window's key handling (before the menus). The app is
 * borrowed — outlive the window or unbind with NULL. */
FDK_API int fdk_window_set_app(fdk_window *win, fdk_app *app);

/* --------------------------------------------------------- gesture recognizer ---
 * A pinch recognizer over FDK_EVENT_GESTURE (Wayland pinch events,
 * synthetic or real): attached to a widget as a CAPTURE hook, it
 * accumulates the gesture's scale and fires on_pinch once the
 * accumulated scale crosses the threshold (either direction), then
 * resets. scale is relative (1.0 = none). The recognizer is owned
 * by the widget (freed with it); NULL on a bad argument. Because it
 * claims in the capture phase, it also demonstrates the
 * arbitration rule: an outer widget's recognizer wins over inner
 * ones. */
typedef struct fdk_gesture fdk_gesture;
typedef void (*fdk_pinch_fn)(fdk_widget *w, double scale, void *user);
FDK_API fdk_gesture *fdk_gesture_pinch_new(fdk_widget *w,
                                           double threshold,
                                           fdk_pinch_fn on_pinch,
                                           void *user);

/* ---------------------------------------------------- layout managers ---
 * Phase 1 public custom layouts: a container can delegate its
 * measure/assign to application code instead of the built-in
 * stack/box/grid. The manager handle is opaque (docs/abi.md §1.1):
 * the library owns the struct, the application passes the vtable.
 *
 * The vtable is versioned by shape (docs/abi.md §1.2): this layout is
 * append-only, every member is optional (NULL = not provided), and
 * the library never reads past what the caller's header declared.
 * Initialize with designated initializers.
 *
 * Contract of the hooks (main thread, during a layout pass only —
 * fdk_widget_frame or a relayout-triggering setter):
 *   measure: set width/height to the container's natural content
 *     size (theme metrics included: the theme arrives scaled).
 *   assign: place the children. The rectangle is the container's
 *     inner content area (after the container's own padding, which
 *     the built-in layouts also honor). Assign children with
 *     fdk_layout_child(); the manager owns nothing else.
 * Both hooks must not add or destroy widgets. The user pointer is
 * borrowed for the manager's lifetime. */
typedef struct fdk_layout_manager fdk_layout_manager;

typedef struct {
    /* natural content size of the owner container (before padding) */
    void (*measure)(fdk_widget *owner, const fdk_theme *t,
                    int *width, int *height, void *user);
    /* place the children inside the inner rectangle */
    void (*assign)(fdk_widget *owner, int inner_x, int inner_y,
                   int inner_w, int inner_h, void *user);
} fdk_layout_vtable;

/* Copy the vtable and take ownership of nothing. user is borrowed. */
FDK_API fdk_layout_manager *fdk_layout_custom_new(const fdk_layout_vtable *vt,
                                                  void *user);
/* The built-in stack/box/grid algorithms AS a manager: installable
 * like a custom one, with IDENTICAL results to the container's
 * default layout (the default path calls the same vtable — this is
 * the built-in layouts living on the interface). The direction
 * (V/H/GRID) still comes from the container's layout settings. */
FDK_API fdk_layout_manager *fdk_layout_builtin_new(void);
FDK_API void fdk_layout_manager_unref(fdk_layout_manager *m);
/* Install on a container (FDK_W_CONTAINER only); NULL detaches and
 * restores the built-in layout. The container keeps the reference
 * until detached or destroyed; unref only what you created and have
 * not installed. Returns 0, or -1 on a bad argument/container. */
FDK_API int fdk_widget_set_layout_manager(fdk_widget *container,
                                          fdk_layout_manager *m);

/* Inside an assign hook: assign one child's rectangle (window
 * coordinates — inner_x/inner_y already include the container
 * origin). Honors the child's fixed size, margin and min/max exactly
 * like the built-in layouts. Only valid inside a manager's assign
 * hook. Returns 0, or -1 on a bad argument. */
FDK_API int fdk_layout_child(fdk_widget *child, int x, int y,
                             int width, int height);
/* Measure one child the way the built-in layouts do (natural size,
 * fixed size applied). Only valid inside a manager's measure or
 * assign hook. */
FDK_API void fdk_layout_measure_child(fdk_widget *child, int *width,
                                      int *height);


/* node count (0..count-1 for fdk_a11y_get) */
/* Export one window on the AT-SPI bus at a unix:path= address.
 * Returns its borrowed bus name, or NULL. Stops on window destruction. */
FDK_API const char *fdk_atspi_export(fdk_window *, const char *address);
FDK_API int fdk_a11y_count(fdk_window *win);
/* fetch one node; false when index is out of range */
FDK_API bool fdk_a11y_get(fdk_window *win, int index, fdk_a11y_node *out);
FDK_API void fdk_widget_set_checked(fdk_widget *w, bool checked);
FDK_API bool fdk_widget_checked(const fdk_widget *w);
FDK_API void fdk_widget_set_enabled(fdk_widget *w, bool enabled);
FDK_API void fdk_widget_set_visible(fdk_widget *w, bool visible);
FDK_API void fdk_widget_set_handlers(fdk_widget *w, const fdk_widget_handlers *h,
                              void *user);
/* Per-widget cursor: overrides the window cursor while the pointer is
 * over this widget. fdk_cursor_default (0) means "the widget's
 * natural cursor": entries and textedits get the I-beam, buttons get
 * the hand, everything else the arrow. Takes effect from the next
 * pointer motion over the widget. Returns 0, or -1 on a bad
 * argument/widget. */
FDK_API int fdk_widget_set_cursor(fdk_widget *w, fdk_cursor cursor);

/* A2 — child enumeration and per-widget state:
 * child_count/child_at walk the children in add order (child_at
 * returns NULL when index is out of range); the getters report the
 * enabled/visible flags and keyboard focus; set_user_data stores the
 * app's own pointer (kept in a field separate from the handlers'
 * context — fdk_widget_set_handlers never touches it);
 * remove_all_children destroys and frees every child subtree in one
 * call (the container itself stays). */
FDK_API int fdk_widget_child_count(const fdk_widget *w);
FDK_API fdk_widget *fdk_widget_child_at(fdk_widget *w, int index);
FDK_API bool fdk_widget_enabled(const fdk_widget *w);
FDK_API bool fdk_widget_visible(const fdk_widget *w);
FDK_API bool fdk_widget_has_focus(const fdk_widget *w);
FDK_API void fdk_widget_set_user_data(fdk_widget *w, void *data);
FDK_API void *fdk_widget_get_user_data(const fdk_widget *w);
FDK_API void fdk_widget_remove_all_children(fdk_widget *w);

/* fixed size (px); 0 keeps the automatic (content) size */
FDK_API void fdk_widget_set_size(fdk_widget *w, int width, int height);
/* let the widget take a share of its stack's leftover main-axis space
 * (a text page fills the window under a toolbar; fixed rows do not) */
FDK_API void fdk_widget_set_expand(fdk_widget *w, bool expand);

/* A3 — per-child layout extras, all optional (defaults keep today's
 * behavior):
 * margin: extra space kept around this child inside its cell (both
 *   axes; reduces the child's assigned rect, keeps hit-testing exact);
 * min/max size: clamps the assigned rect after measurement (0 = no
 *   constraint; a fixed size set with fdk_widget_set_size still wins
 *   over both);
 * expand weight: like set_expand(true) but weighted — children with
 *   weights share the leftover main-axis space proportionally (a plain
 *   expand child counts as weight 1 alongside them).
 * Containers: FDK_W_OVERLAY stacks its children over the full rect
 * (last added paints on top; children usually set their own alignment
 * inside); FDK_W_FLOW wraps children into rows like text; the
 * ScrolledContainer (fdk_widget_add(root, FDK_W_CONTAINER) +
 * fdk_widget_set_scrolled) is a viewport that scrolls ANY child tree
 * with built-in scrollbars. */
FDK_API void fdk_widget_set_margin(fdk_widget *w, int pixels);
FDK_API void fdk_widget_set_min_size(fdk_widget *w, int width, int height);
FDK_API void fdk_widget_set_max_size(fdk_widget *w, int width, int height);
FDK_API void fdk_widget_set_expand_weight(fdk_widget *w, int weight);
FDK_API void fdk_widget_set_scrolled(fdk_widget *container, bool scrolled);

/* B1 — the entry's missing interactions (all through the widget loop,
 * no app-side code): fdk_widget_set_placeholder draws the hint while
 * the text is empty; set_password_mode renders bullets (the text
 * itself stays exact — get it with fdk_widget_text); set_max_length
 * caps typing/pasting (0 = unlimited, the default). Selection helpers
 * mirror the textedit's: select(from..to in bytes), selected text,
 * clear. Undo/redo, Ctrl+A/C/X/V, Shift+arrows, word moves
 * (Ctrl+arrows) and caret placement by click are built in. */
FDK_API void fdk_widget_set_placeholder(fdk_widget *entry, const char *text);
FDK_API void fdk_widget_set_password_mode(fdk_widget *entry, bool password);
FDK_API void fdk_widget_set_max_length(fdk_widget *entry, int bytes);
/* Entry features of the second batch. An input mask fixes the text's
 * shape: '#' takes a digit, 'A' a letter, '*' any printable character
 * and every other character is a literal that typing fills in by
 * itself; an unfilled slot holds a space. Typing fills the slot at
 * the caret (literals are stepped over; typing a literal jumps over
 * the literals up to it), Backspace and Delete empty a slot, a paste
 * fills slot after slot, and fdk_widget_set_text fills the slots from
 * the characters that fit (the text's own literals step over the
 * mask's). The text always has the mask's length;
 * fdk_widget_entry_mask_complete tells whether every slot is filled.
 * set_mask returns 0 or -1 (a bad argument); NULL removes the mask.
 *
 * A validator runs after every edit and after set_text: the entry
 * draws its border in the error colour while the text is not valid,
 * and fdk_widget_entry_valid reports it (true without a validator).
 *
 * Completions: fdk_widget_entry_set_completions copies a list of
 * candidate strings; while the entry has the keyboard focus, the
 * candidates that start with the typed text (either case) drop down
 * under the entry, Down and Up move through them, Enter takes the
 * one selected (or closes an empty choice), Escape closes the list,
 * and a click on a row takes it. The list is a popup of the entry's
 * window; fdk_widget_entry_completing tells whether it is showing.
 *
 * A search field is an entry with a placeholder and a clear button
 * in a flow row (the function adds the row to the parent and returns
 * the entry; the button empties it and gives it the focus). A date
 * entry is an entry with the mask "####-##-##" and a validator of
 * the month and day; a time entry one with "##:##:##" and a validator
 * of the hours, minutes and seconds. */
typedef bool (*fdk_entry_validator)(fdk_widget *entry, const char *text, void *user);
FDK_API int fdk_widget_entry_set_mask(fdk_widget *entry, const char *mask);
FDK_API const char *fdk_widget_entry_mask(const fdk_widget *entry);
FDK_API bool fdk_widget_entry_mask_complete(const fdk_widget *entry);
FDK_API void fdk_widget_entry_set_validator(fdk_widget *entry, fdk_entry_validator validate,
                                            void *user);
FDK_API bool fdk_widget_entry_valid(const fdk_widget *entry);
FDK_API int fdk_widget_entry_set_completions(fdk_widget *entry, const char *const *items,
                                             int count);
FDK_API bool fdk_widget_entry_completing(const fdk_widget *entry);
FDK_API fdk_widget *fdk_widget_search_field_new(fdk_widget *parent, const char *placeholder);
FDK_API fdk_widget *fdk_widget_date_entry_new(fdk_widget *parent);
FDK_API fdk_widget *fdk_widget_time_entry_new(fdk_widget *parent);

/* The input widgets of the second batch. Dial (FDK_W_DIAL): a knob
 * over [min, max] (0..1 by default; fdk_widget_slider_set_range
 * sets it) swept over 270 degrees; drag it up and down to turn it,
 * the arrow keys step by a twentieth of the range (Shift: a
 * hundredth). dial_set_value/dial_value.
 *
 * Range slider (FDK_W_RANGESLIDER): a track with two handles over
 * [min, max] (0..1 by default); the handle a press lands nearest
 * follows the pointer. range_set/range_get give the low and the high
 * value; the arrow keys move the low handle and Shift plus an arrow
 * the high one.
 *
 * Key sequence editor (FDK_W_KEYSEQ): shows a shortcut as
 * "Ctrl+Shift+S"; a click starts recording ("New shortcut..."), the
 * next key press with its modifiers becomes the shortcut and fires
 * on_change (Escape cancels). keyseq_set/keyseq_get give the
 * modifiers and the key (a printable key is its codepoint). */
FDK_API void fdk_widget_dial_set_value(fdk_widget *w, double value);
FDK_API double fdk_widget_dial_value(const fdk_widget *w);
FDK_API void fdk_widget_range_set(fdk_widget *w, double low, double high);
FDK_API void fdk_widget_range_get(const fdk_widget *w, double *low, double *high);
FDK_API void fdk_widget_keyseq_set(fdk_widget *w, uint32_t mods, fdk_key key,
                                   uint32_t codepoint);
FDK_API void fdk_widget_keyseq_get(const fdk_widget *w, uint32_t *mods, fdk_key *key,
                                   uint32_t *codepoint);
FDK_API bool fdk_widget_keyseq_recording(const fdk_widget *w);

/* The containers of the second batch. Stack (FDK_W_STACK): every
 * child gets the stack's rect and only the current one is shown;
 * stack_set_current shows child `index` (the others are hidden, as
 * fdk_widget_set_visible(false) would), stack_current is the index
 * shown and stack_count the number of children. A switcher is a row of
 * buttons or tabs whose choice calls stack_set_current.
 *
 * Revealer (FDK_W_REVEALER): a container of one child whose size is
 * its child's while revealed and nothing while not;
 * revealer_set_reveal_child shows or hides the child (revealer_reveal_child
 * reads it). With the window's layout animation on, the other widgets
 * move to their new places.
 *
 * Form (FDK_W_FORM): rows of a label and a field. Add the field as
 * the form's child, then fdk_widget_form_add(form, "Name", field)
 * puts the label before it and returns the row's index (the label
 * column is as wide as its widest label, the fields take the rest);
 * a NULL field appends the label alone, and the child added next
 * becomes its field. fdk_widget_form_add_row(form, widget) makes the
 * form's latest child span its row. */
FDK_API bool fdk_widget_stack_set_current(fdk_widget *stack, int index);
FDK_API int fdk_widget_stack_current(const fdk_widget *stack);
FDK_API int fdk_widget_stack_count(const fdk_widget *stack);
FDK_API void fdk_widget_revealer_set_reveal_child(fdk_widget *revealer, bool reveal);
FDK_API bool fdk_widget_revealer_reveal_child(const fdk_widget *revealer);
FDK_API int fdk_widget_form_add(fdk_widget *form, const char *label, fdk_widget *field);
FDK_API int fdk_widget_form_add_row(fdk_widget *form, fdk_widget *widget);

/* The emoji chooser (FDK_W_EMOJICHOOSER): a popup grid of the emoji
 * the build ships (eight a row, in nine groups from smileys to
 * symbols; fdk_widget_emoji_count). fdk_emoji_chooser_popup(win, x, y)
 * shows one at a position clamped to the window and returns it; a
 * click, Enter on the keyboard's cell or a call to
 * fdk_widget_emoji_chooser_choose fires on_menu with the emoji's
 * index (fdk_widget_emoji_chooser_emoji gives its UTF-8 text and
 * fdk_widget_emoji_chooser_name its name) and closes the popup;
 * Escape or a click elsewhere closes it. set_filter keeps only the
 * emoji whose name contains a text ("heart" leaves the hearts);
 * set_group keeps one group (fdk_emoji_group, -1: every group). The
 * emoji draw in the default font and fall back to an emoji font of
 * the system, as all text does; a colour emoji font shows them in
 * colour. */
typedef enum {
    FDK_EMOJI_SMILEYS, FDK_EMOJI_PEOPLE, FDK_EMOJI_ANIMALS, FDK_EMOJI_FOOD,
    FDK_EMOJI_ACTIVITIES, FDK_EMOJI_TRAVEL, FDK_EMOJI_OBJECTS, FDK_EMOJI_SYMBOLS,
    FDK_EMOJI_FLAGS
} fdk_emoji_group;
FDK_API int fdk_widget_emoji_count(void);
FDK_API const char *fdk_widget_emoji_text(int index);
FDK_API const char *fdk_widget_emoji_name(int index);
FDK_API fdk_emoji_group fdk_widget_emoji_group_of(int index);
FDK_API fdk_widget *fdk_emoji_chooser_popup(fdk_window *win, int x, int y);
FDK_API const char *fdk_widget_emoji_chooser_emoji(int index);
FDK_API const char *fdk_widget_emoji_chooser_name(int index);
FDK_API int fdk_widget_emoji_chooser_count(const fdk_widget *w);
FDK_API void fdk_widget_emoji_chooser_set_filter(fdk_widget *w, const char *text);
FDK_API void fdk_widget_emoji_chooser_set_group(fdk_widget *w, int group);
FDK_API bool fdk_widget_emoji_chooser_choose(fdk_widget *w, int index);

FDK_API void fdk_widget_entry_select(fdk_widget *entry, int from, int to);
/* Borrowed until the next selection query on this entry or its destruction. */
FDK_API const char *fdk_widget_entry_selected_text(fdk_widget *entry);
FDK_API void fdk_widget_entry_clear_selection(fdk_widget *entry);
FDK_API void fdk_widget_set_layout(fdk_widget *w, fdk_direction dir, fdk_align align,
                           int pad, int spacing);
/* grid layout: cols cells per row, pad/spacing between cells; column
 * widths and row heights start at each cell's natural size and share
 * the container's extra space equally */
FDK_API void fdk_widget_set_grid(fdk_widget *w, int cols, int pad, int spacing);

/* absolute position (window coordinates), outside the parent's
 * layout — for popups (menus): a popup hides when a press lands on
 * any other widget; added last to the root it paints on top */
FDK_API void fdk_widget_set_pos(fdk_widget *w, int x, int y);
FDK_API void fdk_widget_set_popup(fdk_widget *w, bool popup);
/* the theme in effect for the tree (the default theme until changed;
 * fdk_theme_load()s a .fdktheme over the defaults) */
FDK_API void fdk_widget_set_theme(fdk_window *win, const fdk_theme *theme);
/* metric scale (>= 0.25, <= 4.0; 1.0 = none): font size, padding and
 * spacing of the theme scale by it — the widget answer to HiDPI (the
 * per-monitor Wayland buffer scale remains protocol work) */
FDK_API void fdk_widget_set_scale(fdk_window *win, double scale);

/* scrolling widgets (list, text view, text editor, scrolled container): vertical offset in pixels */
FDK_API void fdk_widget_set_scroll(fdk_widget *w, int px);
FDK_API int fdk_widget_scroll(fdk_widget *w);
/* the largest useful scroll offset (content height - view height); pair
 * a scrollbar with a scrolling widget by mapping its 0..1 value over
 * fdk_widget_scroll_max() */
FDK_API int fdk_widget_scroll_max(fdk_widget *w);
/* scrollbar: value 0..1 (top..bottom), drag with the pointer;
 * thumb = visible fraction (0.05..1.0, default 0.25) */
FDK_API void fdk_widget_set_value(fdk_widget *w, double value);
FDK_API double fdk_widget_value(fdk_widget *w);
FDK_API void fdk_widget_set_thumb(fdk_widget *w, double ratio);

/* list rows (in order); returns the row index */
FDK_API int fdk_widget_list_add(fdk_widget *w, const char *utf8);
/* the number of rows; the row's text (NULL on a bad index). */
/* B3 — radio groups: by default sibling radios in one container form
 * a group. fdk_radio_group makes the grouping explicit instead: give
 * every member the same id (any int); a checked member unchecks the
 * others with the same id regardless of their container. id 0 puts the
 * radio back to the sibling rule. */
FDK_API void fdk_radio_group(fdk_widget *radio, int id);

FDK_API int fdk_widget_list_count(const fdk_widget *w);
FDK_API const char *fdk_widget_list_item(const fdk_widget *w, int index);

/* B2 — the list's item management and interactions:
 * clear empties; remove deletes one row (shifting the rest, keeping
 * the selection on the same index when possible); insert adds a row
 * at an index (0..n; n = append); set_item replaces a row's text;
 * set_selected picks a row (-1 = none) and scrolls it into view;
 * ensure_visible scrolls the viewport so the row is on screen;
 * rows can be reordered by dragging with drag_reorder(true).
 * Keyboard: arrows/Page/Home/End move the selection (the widget
 * takes the keys when focused); Enter or a double click fires
 * on_activate. fdk_widget_set_multiselect(true) switches to
 * multi-select (Ctrl/Shift click semantics); the selected set is
 * read with selected_count/selected_at. The built-in scrollbar
 * (set_built_in_scrollbar, also for text views and editors) attaches a real
 * FDK_W_SCROLLBAR to the widget's right edge and syncs it; the
 * horizontal variant scrolls wide lists (wheel over the list shifts
 * it when the content is wider than the view). */
FDK_API int fdk_widget_list_clear(fdk_widget *list);
FDK_API int fdk_widget_list_remove(fdk_widget *list, int index);
FDK_API int fdk_widget_list_insert(fdk_widget *list, int index, const char *utf8);
FDK_API int fdk_widget_list_set_item(fdk_widget *list, int index, const char *utf8);
FDK_API void fdk_widget_set_selected(fdk_widget *list, int index);
FDK_API void fdk_widget_list_ensure_visible(fdk_widget *list, int index);
FDK_API void fdk_widget_set_multiselect(fdk_widget *list, bool multi);
FDK_API int fdk_widget_selected_count(const fdk_widget *list);
FDK_API int fdk_widget_selected_at(const fdk_widget *list, int occurrence);
FDK_API void fdk_widget_set_built_in_scrollbar(fdk_widget *w, bool on);
FDK_API void fdk_widget_set_built_in_hscrollbar(fdk_widget *w, bool on);

/* C — new widgets (src/widget_controls.c). All themed, keyboard
 * accessible (arrows/Enter where they apply) and in the a11y tree.
 *
 * Slider: set_range(min,max), set_value; on_change fires on drag and
 * keys; vertical via set_vertical. Progress: set_progress(0..1), or
 * set_indeterminate(true) for the moving bar. Spin: set_range +
 * set_value, steppers and Up/Down keys, on_change. Combo: items via
 * the list API (fdk_widget_list_add on the combo), open shows a
 * popup, selection fires on_menu(index) and on_activate; the editable
 * variant types (edit_mode). Switch: set_checked, on_change.
 * Spinner: an indeterminate busy animation (set_active). Separator:
 * a rule (set_vertical for the vertical form). GroupBox: a titled
 * frame container (children via fdk_widget_add). StatusBar: a label
 * strip with set_text. Toolbar: a horizontal button container with
 * item_add(text) creating buttons that fire on_menu(index).
 * Expander: set_expanded toggles its single child's visibility; the
 * child is added with fdk_widget_add. Link: a hyperlink-styled
 * button; fdk_open_uri opens it (returns -1 when the system has no
 * opener). Tooltips: set_tooltip on ANY widget; shows after a hover
 * pause, any type. */
FDK_API void fdk_widget_slider_set_range(fdk_widget *w, double min, double max);
FDK_API void fdk_widget_set_vertical(fdk_widget *w, bool vertical);
FDK_API void fdk_widget_set_progress(fdk_widget *w, double fraction);
FDK_API void fdk_widget_set_indeterminate(fdk_widget *w, bool indeterminate);
FDK_API void fdk_widget_spin_set_range(fdk_widget *w, double min, double max);
FDK_API void fdk_widget_combo_set_editable(fdk_widget *w, bool editable);
FDK_API fdk_widget *fdk_widget_toolbar_item_add(fdk_widget *toolbar,
                                        const char *text);
FDK_API void fdk_widget_set_expanded(fdk_widget *expander, bool expanded);
FDK_API bool fdk_widget_expanded(const fdk_widget *expander);
FDK_API void fdk_widget_set_tooltip(fdk_widget *w, const char *text);
FDK_API void fdk_widget_set_active(fdk_widget *w, bool active);

/* C (rest) — split pane, label upgrades, dialogs, tree, table,
 * calendar.
 *
 * Split pane: FDK_W_SPLIT is a container of exactly two children (the
 * panes). set_split_position takes the FRACTION 0..1 of the first
 * pane along the axis; set_vertical picks the axis; the divider
 * between the panes drags with the pointer (drag re-fires
 * on_change). The keyboard (Left/Right or Up/Down + Ctrl) moves the
 * divider in steps.
 *
 * Label upgrades (additive, defaults keep the plain single line):
 * set_label_wrap(true) wraps at the widget width (the height grows);
 * set_label_ellipsize(true) keeps one line and draws '...' when the
 * text overflows; set_label_align positions the lines horizontally
 * (START/CENTER/END); set_label_selectable(true) makes clicks and
 * drags select ranges of the text (the selection copies with
 * Ctrl+C through the entry's selection logic).
 *
 * Dialogs: see the standard-dialogs block above — the message box,
 * confirm, About, colour chooser and font chooser are implemented in
 * src/dialogs.c (real widgets, keyboard-driven, blocking loops).
 *
 * Tree view (FDK_W_TREE): rows with parent/child nesting,
 * expand/collapse on double-click or the arrow keys, one selected
 * row, scrolling, on_menu(row) on selection. Table (FDK_W_TABLE):
 * columns with titles, rows of cells (text), header clicks sort
 * ascending/descending, keyboard navigation between cells, resizable
 * column widths (drag the header edges). Calendar (FDK_W_CALENDAR):
 * a month grid, month/year navigation, a chosen day, keyboard
 * arrows/Home/End. All three are full widgets in the a11y tree. */
FDK_API void fdk_widget_set_split_position(fdk_widget *split, double fraction);
FDK_API double fdk_widget_split_position(const fdk_widget *split);
FDK_API void fdk_widget_set_label_wrap(fdk_widget *label, bool wrap);
FDK_API void fdk_widget_set_label_ellipsize(fdk_widget *label, bool ellipsize);
FDK_API void fdk_widget_set_label_align(fdk_widget *label, fdk_align align);
FDK_API void fdk_widget_set_label_selectable(fdk_widget *label, bool selectable);

/* tree view: rows are added flat with tree_row_add(parent_row, text);
 * a row of -1 is the root. expand/collapse on the selected row
 * (double-click, +/-, Left/Right); fdk_widget_selected gives the
 * visible row index; tree_row_text reads a row. table: columns with
 * table_add_column(title), rows with table_add_row("cell", "cell",
 * ..., NULL); header click sorts by that column (ascending, then
 * descending); fdk_table_cell reads back a cell; table_sort_column
 * reads the active sort (column + direction). calendar:
 * calendar_set(year, month), calendar_day reads the chosen day
 * (0 = none); arrows move the day, PageUp/PageDown the month. */
FDK_API int fdk_widget_tree_row_add(fdk_widget *tree, int parent_row,
                            const char *text);
FDK_API const char *fdk_widget_tree_row_text(fdk_widget *tree, int row);
FDK_API bool fdk_widget_tree_row_expanded(fdk_widget *tree, int row);
FDK_API void fdk_widget_tree_set_expanded(fdk_widget *tree, int row, bool open);
/* Table edits use display order. Tree removal includes descendants and
 * compacts flat indices. Clear retains table columns. */
FDK_API bool fdk_widget_table_set_cell(fdk_widget *, int row, int col, const char *);
FDK_API bool fdk_widget_table_remove_row(fdk_widget *, int row);
FDK_API void fdk_widget_table_clear(fdk_widget *);
FDK_API bool fdk_widget_tree_rename(fdk_widget *, int row, const char *);
FDK_API bool fdk_widget_tree_remove(fdk_widget *, int row);
FDK_API void fdk_widget_tree_clear(fdk_widget *);
FDK_API int fdk_widget_table_add_column(fdk_widget *table, const char *title);
/* Column widths: dragging a header's edge resizes its column (24 px at
 * the least); set_column_width does the same from code (0, or -1 on a
 * bad column) and column_width reads one. */
FDK_API int fdk_widget_table_set_column_width(fdk_widget *table, int col, int px);
FDK_API int fdk_widget_table_column_width(const fdk_widget *table, int col);
FDK_API int fdk_widget_table_add_row(fdk_widget *table, ...);
FDK_API const char *fdk_widget_table_cell(fdk_widget *table, int row, int col);
FDK_API void fdk_widget_table_get_sort(fdk_widget *table, int *column,
                               bool *descending);
FDK_API void fdk_widget_calendar_set(fdk_widget *cal, int year, int month);
FDK_API int fdk_widget_calendar_day(const fdk_widget *cal);

/* tab-strip overflow scrolling: when the tabs do not fit, the strip
 * scrolls — the wheel anywhere over the strip scrolls it, the
 * scroll arrows at the strip's ends click-scroll it, and selecting a
 * tab scrolls it into view. fdk_widget_tab_scroll reads the current
 * offset. */
FDK_API int fdk_widget_tab_scroll(const fdk_widget *tabs);
FDK_API void fdk_widget_tab_scroll_by(fdk_widget *tabs, int pixels);
FDK_API void fdk_widget_calendar_get(const fdk_widget *cal, int *year,
                             int *month);
/* the selected row of a list (-1 = none) */
FDK_API int fdk_widget_selected(fdk_widget *w);

/* feed one event into the tree; returns true when a widget consumed it */
FDK_API bool fdk_widget_dispatch(fdk_window *win, const fdk_event *ev);
/* repaint dirty widgets and present the window; call from the app loop */
FDK_API void fdk_widget_frame(fdk_window *win);

/* Coordinated layout changes: with an animation set, a relayout that
 * moves or resizes widgets draws every changed widget on its way from
 * its old rectangle to the new one over duration_ms, all of them on
 * the window's frame clock (a sidebar narrowing and the content beside
 * it widening move together); the widgets take input at their final
 * rectangles from the start. A relayout during the animation continues
 * from the rectangles drawn now. A live resize of the window is not
 * animated. Reduced motion lays out at once. 0 turns it off (the
 * default). */
FDK_API void fdk_window_set_layout_animation(fdk_window *win,
                                              unsigned duration_ms,
                                              fdk_curve curve);
/* true while a layout change of the window animates */
FDK_API bool fdk_window_layout_animating(fdk_window *win);

/* --------------------------------------------------------------- Phase 5 ---
 * CPU acceleration. Every canvas primitive marks the rectangle it touched
 * (its damage) and fdk_window_present() sends only the damaged rectangles
 * to the server — X11: one XPutImage per rectangle, through MIT-SHM
 * shared memory when the server has it; Wayland: wl_surface.damage_buffer
 * on a reused buffer. Writes made directly through fdk_canvas_pixels()
 * bypass the primitives and must be marked with fdk_canvas_invalidate().
 * The fill, copy and glyph-blend kernels are written in C intrinsics
 * (SSE2, AVX2, AVX-512 on x86-64, NEON on aarch64) and chosen once at
 * start-up from the CPU — fdk_cpu_features() names the choice. */

/* Mark a rectangle damaged (the whole canvas when w or h is <= 0). */
FDK_API void fdk_canvas_invalidate(fdk_canvas *cv, int x, int y, int w, int h);
/* The damaged rectangles since the last present (merged when they
 * overlap, at most 64 — more become their union). */
FDK_API int fdk_canvas_damage_count(const fdk_canvas *cv);
FDK_API void fdk_canvas_damage_rect(const fdk_canvas *cv, int index, int *x, int *y,
                            int *w, int *h);
/* Pixels FDK sent in the last fdk_window_present() of this window (0 when
 * nothing had changed): a 1x1 change in a 1080p window reads 1. */
FDK_API unsigned long fdk_window_last_present_pixels(fdk_window *win);

/* Phase 6, the OpenGL present path. fdk_set_gpu(1) before window
 * creation asks every new window to present through EGL on XCB or Wayland.
 * Then the canvas is uploaded (damage-aware) into a texture and
 * composited by the GPU. Everything loads at runtime; when no usable
 * context can be created the window silently keeps the CPU present
 * path — fdk_gpu_active() reports what actually happened. The
 * environment variable FDK_GPU=1 is the process-wide equivalent. */
FDK_API void fdk_set_gpu(int enable);
FDK_API bool fdk_gpu_active(const fdk_window *win);
/* Direct GL drawing on a GPU window. On the UI thread, make current,
 * obtain functions, draw and swap. Use a dedicated window with CSD off. */
typedef void (*fdk_gl_proc)(void);
FDK_API bool fdk_window_gl_make_current(fdk_window *);
FDK_API fdk_gl_proc fdk_window_gl_proc(fdk_window *, const char *name);
FDK_API bool fdk_window_gl_swap(fdk_window *);
/* Wait for the GPU to finish everything drawn before the call: a fence
 * after the last command, then a wait of at most timeout_ms (-1: as
 * long as it takes; 0: a poll). Returns true when the commands are
 * done, false on a timeout, a lost context or without one. A readback
 * (fdk_scene_readback, a GL area's pixels) already waits for its own
 * frame; the fence is for drawing the application adds itself. */
FDK_API bool fdk_window_gl_sync(fdk_window *, int timeout_ms);

/* GL areas: OpenGL content inside a widget window, on any presentation
 * path (CPU or GL presented; X11, Wayland). An area is a widget
 * (fdk_widget_get_type: FDK_W_CUSTOM) with an offscreen framebuffer of
 * its own, sized to its widget rectangle, with a depth/stencil buffer.
 * fdk_widget_frame renders it: FDK makes a GL context current, binds
 * the framebuffer, clears it to transparent and calls the render
 * callback; the pixels are then composited into the canvas at the
 * widget's rectangle under the canvas clip and reach the screen through
 * the window's normal present path. One render is one readback of the
 * area's size — the price of compositing with the widgets around it.
 * The window renders the area when it is dirty: after
 * fdk_gl_area_render, on the next fdk_widget_frame, and whenever the
 * tree relayouts or the window resizes.
 *
 * The context is the window's area context: one per window, shared by
 * its areas, sharing GL objects (textures, shaders, buffers) with the
 * window's presentation context when it has one (fdk_gpu_active). Its
 * GL state is its own, so nothing the callback leaves behind reaches
 * FDK's drawing, and FDK sets nothing of it up for the callback except
 * the framebuffer binding and the viewport: enable blending, the depth
 * test and whatever else the drawing needs on every render. GL
 * functions come from fdk_gl_area_proc. The framebuffer holds what GL
 * blending produces (premultiplied colour); FDK un-premultiplies the
 * pixels it composites. The first GL error of a render is cleared and
 * reported by fdk_gl_area_last_error. Everything runs on the UI thread.
 *
 * fdk_gl_area_create returns NULL when no context can be made on the
 * window's display (fdk_last_error says why); fdk_gl_area_available
 * reports it later (a context the platform lost). */
typedef void (*fdk_gl_area_render_fn)(fdk_widget *area, int width, int height,
                                      void *user);
typedef bool (*fdk_gl_area_input_fn)(fdk_widget *area, const fdk_event *event,
                                     void *user);
/* width and height: the preferred size in pixels; a layout may assign
 * another (the framebuffer follows the assigned rectangle). */
FDK_API fdk_widget *fdk_gl_area_create(fdk_widget *parent, int width, int height);
FDK_API bool fdk_gl_area_set_render(fdk_widget *area, fdk_gl_area_render_fn render,
                                    void *user);
/* events reaching the area (pointer, key, ...); true consumes one */
FDK_API bool fdk_gl_area_set_input(fdk_widget *area, fdk_gl_area_input_fn input,
                                   void *user);
FDK_API bool fdk_gl_area_available(const fdk_widget *area);
/* outside the render callback: to create textures or shaders once.
 * The context is released again by fdk_gl_area_release. */
FDK_API bool fdk_gl_area_make_current(fdk_widget *area);
FDK_API void fdk_gl_area_release(fdk_widget *area);
FDK_API fdk_gl_proc fdk_gl_area_proc(const fdk_widget *area, const char *name);
FDK_API unsigned fdk_gl_area_last_error(const fdk_widget *area);
/* render on the window's next frame */
FDK_API void fdk_gl_area_render(fdk_widget *area);
/* the fence of fdk_window_gl_sync on the area's context */
FDK_API bool fdk_gl_area_sync(const fdk_widget *area, int timeout_ms);
/* Texture import and export on the area's context. A picture becomes a
 * texture the application owns (premultiplied RGBA8, linear filtering,
 * clamped to its edges; delete it with glDeleteTextures through
 * fdk_gl_area_proc, and make it again after FDK_EVENT_GL_CONTEXT_REGAINED);
 * a texture of the given size (RGBA8, 2D) becomes a picture, its rows
 * un-premultiplied as the area's own pixels are (opaque and transparent
 * pixels come back exact; the others within the premultiplied
 * quantization). */
FDK_API bool fdk_gl_area_texture_from_image(const fdk_widget *area, const fdk_image *img,
                                            unsigned *name);
FDK_API bool fdk_gl_area_image_from_texture(const fdk_widget *area, unsigned name, int w, int h,
                                            fdk_image *out);

/* ------------------------------------------------------- scene graph ---
 * A retained scene graph: the application builds a tree of nodes once
 * and changes nodes as things move; a window the scene is attached to
 * (fdk_window_set_scene) then redraws it on every frame it presents,
 * through GL when the window has a context (fdk_set_gpu(1)) and through
 * the immediate-mode canvas otherwise. The canvas API is unchanged and
 * remains available; a scene is another way to drive a window. The
 * scene's pixels are the window's content area (fdk_window_content_rect:
 * the whole window without client-side decorations, the area under the
 * title bar with them); the window draws its own chrome over nothing
 * of the scene.
 *
 * A scene owns its nodes and their content (a node keeps its own copy
 * of a path or an image). Nodes are created in a scene, added under a
 * parent (the root by default) and removed with their subtree; a node
 * pointer stays valid until its node is destroyed with the scene, or
 * by fdk_node_destroy, or by destroying an ancestor. A node cannot
 * become its own descendant.
 *
 * Every node has a local transform (user coordinates of its parent),
 * an opacity (0..1, multiplied down the tree), a blend mode (source-over
 * by default), an optional clip rectangle (its own user coordinates), a
 * visibility flag and a layer flag. The layer flag makes the subtree
 * compose as a unit, drawn then with the node's opacity and blend; a
 * node with a blend mode of its own composites the same way (its
 * subtree is composed first, then blended over what is under it, as a
 * layer or a CSS mix-blend-mode does), so inside such a node the
 * children draw source-over until they set a mode of their own. A clip
 * on a layer node bounds it. The content of a node is one of: a group
 * (children only), a rectangle (with optional corner radius), a
 * circle, a path (filled and/or stroked) or an image (drawn into a
 * rectangle). A content node may also have children.
 *
 * A tree may be nested at most 256 levels deep (the root counts):
 * fdk_node_create_child and fdk_node_add refuse a deeper one with an
 * error, since the drawing walks the tree recursively.
 *
 * Changing a node marks it changed; the scene remembers where the node
 * was and where it is now, so the next frame redraws only those places
 * (fdk_scene_damage tells them; a window with a scene presents them).
 * fdk_scene_invalidate_all asks for a whole frame, as after a resize.
 *
 * What the GPU draws: rectangles and circles analytically (the exact
 * part of each pixel covered), images as textured quads filtered
 * premultiplied like the canvas, paths rasterised with the canvas in
 * device pixels and kept as textures, and layers or nodes with a blend
 * mode in offscreen buffers composited by a shader applying the
 * canvas's own compositing and blending formulas. A clip under a
 * rotated or skewed transform makes the frame drawn by the CPU
 * instead, and so does a buffer or texture that cannot be made (the
 * canvas then draws the whole frame, so nothing is lost); a window
 * without a GL context draws every frame by the CPU. fdk_scene_capabilities
 * reports this for a window (all false when it has no GL context), and
 * fdk_scene_last_path tells which way the last frame went.
 */
typedef struct fdk_scene fdk_scene;
typedef struct fdk_node fdk_node;

typedef enum {
    FDK_NODE_GROUP,
    FDK_NODE_RECT,   /* x, y, w, h, radius, fill */
    FDK_NODE_CIRCLE, /* x, y = centre, radius, fill */
    FDK_NODE_PATH,   /* a copy of a path; fill and/or stroke */
    FDK_NODE_IMAGE   /* a copy of an image drawn into x, y, w, h */
} fdk_node_kind;

typedef enum {
    FDK_SCENE_CPU, /* drawn through the immediate-mode canvas */
    FDK_SCENE_GPU  /* drawn through the window's GL context */
} fdk_scene_path;

typedef struct {
    bool gpu;             /* the window has a GL context */
    bool shapes;          /* rectangles, rounded rectangles, circles */
    bool images;          /* images as textured quads */
    bool layers;          /* offscreen buffers (framebuffer objects) */
    bool raster_paths;    /* paths rasterised into textures */
    bool blend_modes;     /* nodes with a blend mode of their own (every
                           * mode of fdk_blend_mode) composited on the GPU */
    bool clip_transformed; /* a clip under any transform (always false
                            * in this version: such a frame goes to the CPU) */
} fdk_scene_caps;

FDK_API fdk_scene *fdk_scene_create(void);
FDK_API void fdk_scene_destroy(fdk_scene *scene);
FDK_API fdk_node *fdk_scene_root(fdk_scene *scene);

FDK_API fdk_node *fdk_node_create(fdk_scene *scene, fdk_node_kind kind);
FDK_API fdk_node *fdk_node_create_child(fdk_node *parent, fdk_node_kind kind);
/* Remove the node and its subtree from the scene and destroy them.
 * NULL and the root (destroyed with its scene) do nothing. */
FDK_API void fdk_node_destroy(fdk_node *node);
/* Make child a child of parent (taken out of its current parent first);
 * false, changing nothing, when parent is child itself or one of its
 * descendants, or when the nodes belong to different scenes. */
FDK_API bool fdk_node_add(fdk_node *parent, fdk_node *child);
/* Take the node out of its parent (the node stays alive, unattached,
 * until it is added again or destroyed). */
FDK_API void fdk_node_remove(fdk_node *node);
FDK_API fdk_node *fdk_node_parent(const fdk_node *node);
FDK_API fdk_node *fdk_node_first_child(const fdk_node *node);
FDK_API fdk_node *fdk_node_next(const fdk_node *node);
FDK_API fdk_node *fdk_node_previous(const fdk_node *node);
FDK_API int fdk_node_child_count(const fdk_node *node);
FDK_API fdk_node_kind fdk_node_kind_of(const fdk_node *node);
/* the scene a node belongs to (NULL for NULL) */
FDK_API fdk_scene *fdk_node_scene(const fdk_node *node);

FDK_API bool fdk_node_set_transform(fdk_node *node, fdk_matrix m);
FDK_API fdk_matrix fdk_node_get_transform(const fdk_node *node);
/* The opacity, clamped to 0..1 (false only for a non-finite value). */
FDK_API bool fdk_node_set_opacity(fdk_node *node, double opacity);
FDK_API double fdk_node_get_opacity(const fdk_node *node);
FDK_API bool fdk_node_set_blend(fdk_node *node, fdk_blend_mode mode);
FDK_API fdk_blend_mode fdk_node_get_blend(const fdk_node *node);
/* A clip in the node's own user coordinates; w or h <= 0 removes it. */
FDK_API bool fdk_node_set_clip(fdk_node *node, double x, double y, double w, double h);
FDK_API bool fdk_node_get_clip(const fdk_node *node, double *x, double *y,
                               double *w, double *h);
FDK_API bool fdk_node_set_visible(fdk_node *node, bool visible);
FDK_API bool fdk_node_is_visible(const fdk_node *node);
FDK_API bool fdk_node_set_layer(fdk_node *node, bool layer);
FDK_API bool fdk_node_is_layer(const fdk_node *node);

FDK_API bool fdk_node_set_rect(fdk_node *node, double x, double y, double w,
                               double h, double radius, fdk_color fill);
FDK_API bool fdk_node_set_circle(fdk_node *node, double cx, double cy,
                                 double radius, fdk_color fill);
/* The node keeps its own copy of the path (NULL clears it). A fill or a
 * stroke with zero alpha draws nothing; stroke_width 0 draws no stroke. */
FDK_API bool fdk_node_set_path(fdk_node *node, const fdk_path *path,
                               fdk_color fill, fdk_color stroke,
                               double stroke_width);
/* The node keeps its own copy of the image, drawn into the rectangle
 * (w or h <= 0: the image's own size); NULL, or an image without
 * pixels, clears it. */
FDK_API bool fdk_node_set_image(fdk_node *node, const fdk_image *image,
                                double x, double y, double w, double h);

/* The rectangle the node's subtree covers in the root's user
 * coordinates (false when it is empty or infinite). */
FDK_API bool fdk_node_bounds(const fdk_node *node, double *x, double *y,
                             double *w, double *h);

/* The places changed since the last frame, in the pixels of an area of
 * the given size (a window's content area; the canvas of fdk_scene_draw)
 * with the root's transform applied; at most n rectangles, their union
 * clipped to that area. Returns the count, or
 * -1 when every pixel must be redrawn (the first frame, after
 * fdk_scene_invalidate_all, or when no rectangle can be given). The
 * list is emptied by the frame that uses it (fdk_scene_draw,
 * fdk_window_present of a window the scene is attached to). */
FDK_API int fdk_scene_damage(fdk_scene *scene, int width, int height,
                             fdk_rect *rects, int n);
FDK_API void fdk_scene_invalidate_all(fdk_scene *scene);
/* Redraw the node's place at the next frame, as if it had changed:
 * for a picture updated behind the scene's back. */
FDK_API void fdk_node_invalidate(fdk_node *node);
/* The colour of a place no node covers (opaque white at first). */
FDK_API bool fdk_scene_set_background(fdk_scene *scene, fdk_color color);
FDK_API fdk_color fdk_scene_get_background(const fdk_scene *scene);

/* Draw the whole scene into any canvas (the root's user coordinates
 * are the canvas pixels), within the canvas's clip rectangle, by the
 * canvas; the scene's list of changes is emptied by the frame. Returns
 * false on a failure (fdk_last_error()). */
FDK_API bool fdk_scene_draw(fdk_scene *scene, fdk_canvas *cv);

/* Present the window with the scene (attached first when it is not
 * yet): the same as fdk_window_present after fdk_window_set_scene,
 * through the window's GL context or its canvas (see the
 * capabilities), which fdk_scene_last_path tells. The window's canvas
 * holds the picture after a CPU frame; after a GPU frame
 * fdk_scene_readback gives it. */
FDK_API bool fdk_scene_draw_window(fdk_scene *scene, fdk_window *win);
/* The window's picture of the scene after its last frame, into an image
 * of the window's size (ARGB8888, free it with fdk_image_free): read
 * back from the GPU after a GPU frame, copied from the canvas after a
 * CPU one. False when the window has no picture yet. */
FDK_API bool fdk_scene_readback(const fdk_scene *scene, fdk_window *win, fdk_image *out);
FDK_API fdk_scene_path fdk_scene_last_path(const fdk_scene *scene);
FDK_API void fdk_scene_capabilities(const fdk_scene *scene, fdk_window *win,
                                    fdk_scene_caps *caps);

/* What a window's GL did for its scene since the context was made (or
 * since the last read: reading resets the counters): frames by path,
 * the shape batches flushed and the quads in them (rectangles and
 * circles of one frame are few batches whatever their number), the
 * textures made and the image uploads, the bytes of the textures held
 * (images and rasterised paths), and the passes into a layer's or a
 * blended node's offscreen buffer. frames_cpu counts since the scene
 * was attached. Without GL the counters are zero. */
typedef struct {
    uint64_t frames_gl, frames_cpu;
    uint64_t batches, quads;
    uint64_t textures_created, texture_uploads, texture_bytes;
    uint64_t offscreen_passes;
    /* the atlas of small path rasters (rasters up to 254 x 254 in pages
     * of one texture, their quads drawn per page): the sub-image uploads
     * into the pages, and the calls that drew the quads waiting in a
     * page. FDK_SCENE_ATLAS=0 turns the atlas off. */
    uint64_t atlas_uploads, texture_batches;
} fdk_scene_stats;
FDK_API bool fdk_scene_get_stats(const fdk_window *, fdk_scene_stats *out);

/* Attach the scene to a window: from now on every fdk_window_present of
 * the window draws the scene first (into its canvas, or through GL).
 * NULL detaches. A scene may be attached to several windows; a window
 * has one scene. Destroying the scene detaches it from its windows. */
FDK_API bool fdk_window_set_scene(fdk_window *win, fdk_scene *scene);
FDK_API fdk_scene *fdk_window_get_scene(const fdk_window *win);

/*
 * Frame pacing. A Wayland compositor reports every frame it shows; while
 * one is still on its way (fdk_window_frame_pending()) a present() is
 * only remembered and is sent once the frame is shown, so a loop that
 * draws every iteration never renders ahead of the display, and a loop
 * with nothing to change sends nothing at all. X11 reports nothing: a
 * frame is never pending there.
 */
FDK_API bool fdk_window_frame_pending(fdk_window *win);

/* "sse2", "avx2", "avx512" or "neon" — "scalar" when none; the
 * FDK_SIMD=<name> environment variable pins one (for tests). */
FDK_API const char *fdk_cpu_features(void);

/*
 * Worker-thread presentation (optional; the single-threaded path stays
 * the default). With threads > 0, fdk_window_present() hands the damaged
 * rectangles to a worker that copies them into the upload buffer while
 * the application already draws the next frame; the next present() waits
 * for that copy at most once. Returns the previous thread count. The
 * canvas itself is never touched by a worker while present() runs.
 */
FDK_API int fdk_set_render_threads(int threads);

/* --------------------------------------------------------------- Phase 6 ---
 * OpenGL presentation. The application keeps the same 2D API and the
 * same CPU canvas; with the GPU backend the damaged rectangles of a
 * frame are uploaded into a texture (glTexSubImage2D) and the frame is
 * drawn by GL via EGL on XCB and Wayland, with libraries
 * dlopen'd at run time, never linked, no GL headers needed to build FDK.
 * Fractional HiDPI scaling is filtered on the GPU and the swap paces the
 * frames. When no usable GL 2.1 / GL ES 2.0 class context can be made
 * (no driver, no libGL, no EGL platform support), FDK falls back to the CPU
 * path by itself; fdk_render_backend_name() says which one is active.
 */
typedef enum {
    FDK_RENDER_AUTO = 0, /* GPU when a context can be made, else CPU */
    FDK_RENDER_CPU,      /* never GL */
    FDK_RENDER_GPU,      /* window creation fails when GL is unavailable */
} fdk_render_backend;

/* The one rule for which present path a NEW window gets:
 *   FDK_RENDER_AUTO — try the GPU (EGL on XCB or Wayland), keep
 *                     the CPU path silently when no context comes up
 *                     (this is what fdk_set_gpu(1) / FDK_GPU=1 asked
 *                     for all along)
 *   FDK_RENDER_CPU  — never GL (same as fdk_set_gpu(0))
 *   FDK_RENDER_GPU  — like AUTO today: a missing context still falls
 *                     back (window creation does not fail; the honest
 *                     per-window answer is fdk_gpu_active(win))
 * The environment FDK_RENDER=auto|cpu|gpu overrides any call, and
 * wins over FDK_GPU=1 when both are set; while it is pinned, API
 * calls are no-ops so a test's choice cannot be overridden by the app.
 * fdk_set_gpu() remains as the legacy alias. Returns 0, -1 on a bad
 * value. Applies to windows created after the call. */
FDK_API int fdk_set_render_backend(fdk_render_backend backend);
/* "gpu" or "cpu": the effective path for new windows. */
FDK_API const char *fdk_render_backend_name(void);

/* ------------------------------------------------------- foundation (7) ---
 * The containers a real application needs, so that building one needs no
 * second library: a UTF-8 string, a generic vector, a string-keyed map
 * and an arena. Every function that can fail returns 0 or -1 (out of
 * memory); a container that failed stays valid and unchanged. */

typedef struct {
    char *data;   /* NUL-terminated; data == NULL until first use */
    size_t len;   /* bytes, without the NUL */
    size_t cap;
} fdk_str;

FDK_API void fdk_str_init(fdk_str *s);
FDK_API void fdk_str_free(fdk_str *s);
FDK_API void fdk_str_clear(fdk_str *s);
FDK_API int fdk_str_reserve(fdk_str *s, size_t cap);
/* len = (size_t)-1 means strlen(utf8). */
FDK_API int fdk_str_set(fdk_str *s, const char *utf8, size_t len);
FDK_API int fdk_str_append(fdk_str *s, const char *utf8, size_t len);
FDK_API int fdk_str_append_str(fdk_str *s, const fdk_str *other);
FDK_API int fdk_str_appendf(fdk_str *s, const char *fmt, ...);
/* One code point, encoded as UTF-8. */
FDK_API int fdk_str_append_char(fdk_str *s, uint32_t cp);
/* Remove len bytes at byte position pos; false when out of range. */
FDK_API bool fdk_str_erase(fdk_str *s, size_t pos, size_t len);
FDK_API int fdk_str_insert(fdk_str *s, size_t pos, const char *utf8, size_t len);

typedef struct fdk_arena fdk_arena;
/* Chunks of `chunk` bytes (minimum 4096) are allocated as needed. */
FDK_API fdk_arena *fdk_arena_create(size_t chunk);
FDK_API void *fdk_arena_alloc(fdk_arena *a, size_t size, size_t align);
FDK_API char *fdk_arena_strdup(fdk_arena *a, const char *s);
/* Keep the first chunk, free the rest. */
FDK_API void fdk_arena_reset(fdk_arena *a);
FDK_API void fdk_arena_destroy(fdk_arena *a);

typedef struct {
    void *data;
    size_t len, cap;
    size_t elem; /* bytes per element */
} fdk_vec;

FDK_API void fdk_vec_init(fdk_vec *v, size_t elem_size);
FDK_API void fdk_vec_free(fdk_vec *v);
FDK_API int fdk_vec_reserve(fdk_vec *v, size_t cap);
FDK_API int fdk_vec_push(fdk_vec *v, const void *elem); /* copies elem_size bytes */
FDK_API int fdk_vec_insert(fdk_vec *v, size_t index, const void *elem);
FDK_API void fdk_vec_remove(fdk_vec *v, size_t index);
FDK_API void fdk_vec_remove_range(fdk_vec *v, size_t index, size_t count);
FDK_API void fdk_vec_clear(fdk_vec *v);
/* NULL when index is out of range. */
FDK_API void *fdk_vec_at(const fdk_vec *v, size_t index);
FDK_API void fdk_vec_sort(fdk_vec *v, int (*cmp)(const void *, const void *));

typedef struct fdk_map fdk_map;
/* Values are the caller's: removing or destroying never frees them. */
FDK_API fdk_map *fdk_map_create(void);
FDK_API void fdk_map_destroy(fdk_map *m);
FDK_API int fdk_map_set(fdk_map *m, const char *key, void *value);
FDK_API void *fdk_map_get(const fdk_map *m, const char *key); /* NULL when absent */
FDK_API bool fdk_map_remove(fdk_map *m, const char *key);     /* true when it existed */
FDK_API size_t fdk_map_count(const fdk_map *m);
typedef bool (*fdk_map_visit)(const char *key, void *value, void *user);
FDK_API void fdk_map_foreach(fdk_map *m, fdk_map_visit visit, void *user);

/* --------------------------------------------------------------- async ---
 * Jobs run on worker threads (C11 threads); their completion callbacks
 * and the timers run on the thread that calls fdk_async_poll() — the
 * main thread of an event loop, because fdk_wait_event() and
 * fdk_next_event() poll before they touch the platform. A wait in which
 * callbacks ran returns FDK_EVENT_TICK when they queued no event, so a
 * loop that draws on every event keeps running on a timer by itself.
 */
typedef struct fdk_job fdk_job;
typedef void (*fdk_job_fn)(void *user);     /* worker thread */
typedef void (*fdk_job_done_fn)(void *user); /* main thread */
/* Thread-safe FIFO submission. Poll on the UI thread, join producers
 * and drain before shutdown. The caller owns user until delivery. */
FDK_API bool fdk_post(void (*fn)(void *), void *user);

/* Queue fn(user) on a worker; done (may be NULL) runs from fdk_async_poll()
 * once the work finished. Returns the job, NULL when nothing could be
 * queued (fdk_last_error()).
 *
 * Ownership: FDK frees a job that has a done callback right after that
 * callback returned — clear your pointer inside the callback and never
 * touch the handle after it. A job without a callback is never freed by
 * FDK: release it with fdk_job_free() once fdk_job_finished() is true. */
FDK_API fdk_job *fdk_job_run(fdk_job_fn fn, fdk_job_done_fn done, void *user);
/* Whether the work finished (not whether its callback ran yet). Valid
 * until the callback ran. */
FDK_API bool fdk_job_finished(const fdk_job *job);
/* Cancel a job that has not started (true when it did); free the handle.
 * A running job is waited for; its done callback never runs after this.
 * NULL is a no-op; false when the job was not cancelled (it had started,
 * or its callback is running — FDK frees it then). */
FDK_API bool fdk_job_free(fdk_job *job);

typedef int fdk_timer;
#define FDK_TIMER_NONE 0 /* what a failed fdk_timer_after/every returns */
/* Call fn(user) from fdk_async_poll() once, delay_ms from now (0 = on the
 * next poll), or after every interval_ms (at least 1). A callback may
 * cancel its own timer. */
FDK_API fdk_timer fdk_timer_after(int delay_ms, void (*fn)(void *user), void *user);
FDK_API fdk_timer fdk_timer_every(int interval_ms, void (*fn)(void *user), void *user);
/* Unknown and expired ids are ignored. */
FDK_API void fdk_timer_cancel(fdk_timer id);
/* Zero initialize and keep alive until completion or cancel. UI thread only.
 * Starting again replaces a running animation. Each tick samples elapsed
 * time, and reduced motion delivers the end value on the next poll. */
typedef struct {
    fdk_timer timer;
    uint64_t start;
    unsigned duration;
    double from, to;
    fdk_curve curve;
    void (*update)(double value, bool finished, void *user);
    void *user;
} fdk_animation;
FDK_API bool fdk_animation_start(fdk_animation *, double from, double to,
                                 unsigned duration_ms, fdk_curve curve,
                                 void (*update)(double, bool, void *), void *user);
FDK_API void fdk_animation_cancel(fdk_animation *);
FDK_API double fdk_curve_sample(fdk_curve curve, double progress);

/* ---------------------------------------------------- frame clock ---
 * One clock per window, aligned with the display's refresh: a frame
 * callback runs once per frame, before the frame is drawn, and is
 * where an animation advances and marks what it changed. Under
 * Wayland the next frame waits for the compositor's frame callback of
 * the frame before (the callback runs right after the previous frame
 * reached the screen); under X11 and Windows it runs on a timer at the
 * estimated refresh interval (60 Hz unless the platform reports
 * another). A window that is occluded (Wayland) runs no frames until
 * it is shown again. With no callback registered the clock stops.
 *
 * The callback returns true to run again on the next frame, false to
 * remove itself. It may add or remove callbacks (a removal during the
 * frame takes effect at the next frame). Callbacks run on the thread
 * that pumps events (fdk_wait_event / fdk_async_poll / the main
 * context), in registration order; after a frame ran, a FDK_EVENT_TICK
 * event wakes a loop that waits, so the frame's damage is presented.
 */
typedef struct {
    uint64_t frame_counter;       /* frames of this window so far, this one included */
    int64_t frame_time_us;        /* fdk_time_us() when the frame started */
    int64_t presentation_time_us; /* when the frame before reached the
                                   * screen (fdk_time_us() clock); 0 when
                                   * the platform cannot tell */
    int64_t refresh_interval_us;  /* the estimated refresh interval; 0
                                   * when the platform cannot tell */
} fdk_frame_times;
/* return: true = keep running; false = remove */
typedef bool (*fdk_frame_fn)(fdk_window *win, const fdk_frame_times *times,
                             void *user);
/* 0 on a bad argument (fdk_last_error()); ids are unique per window */
FDK_API uint64_t fdk_window_add_frame_callback(fdk_window *win,
                                               fdk_frame_fn fn, void *user);
/* an unknown id is ignored */
FDK_API void fdk_window_remove_frame_callback(fdk_window *win, uint64_t id);
/* The times of the window's last frame (0: no frame ran yet — *out is
 * zeroed). 1 = filled, 0 = none, -1 on a bad argument. */
FDK_API int fdk_window_frame_times(const fdk_window *win,
                                   fdk_frame_times *out);

/* ------------------------------------------------------- springs ---
 * A physical spring: a mass on a spring with damping, solved exactly
 * for any step, so a late frame or a long one changes neither the
 * shape nor the stability. The state is a value and a velocity; a new
 * target keeps both, which is what makes a retargeted spring continue
 * from where it is (interruptible). Units: value in whatever you
 * animate, time in seconds.
 */
typedef struct {
    double value, velocity;    /* the state in flight */
    double target;             /* where the spring comes to rest */
    double mass;               /* kg */
    double stiffness;          /* N/m */
    double damping;            /* N·s/m */
} fdk_spring;
/* a spring at rest at value: mass 1, stiffness 170, damping 26
 * (a settled, slightly bouncy response of about 0.5 s) */
FDK_API void fdk_spring_init(fdk_spring *s, double value);
FDK_API void fdk_spring_target(fdk_spring *s, double target);
FDK_API bool fdk_spring_set_physical(fdk_spring *s, double mass,
                                     double stiffness, double damping);
/* The same spring from a response and a damping fraction: response is
 * the period the undamped spring would have (seconds), damping 0
 * oscillates forever, 1 is critically damped, in between bounces.
 * stiffness = (2π / response)² · mass; damping = 4π · fraction ·
 * mass / response. */
FDK_API bool fdk_spring_set_response(fdk_spring *s, double response_s,
                                     double damping_fraction);
/* Advance by dt seconds (a negative or non-finite dt does nothing);
 * returns the new value. */
FDK_API double fdk_spring_step(fdk_spring *s, double dt_s);
/* true when the value is within epsilon of the target and the velocity
 * could not move it further than epsilon within 1/ω0 seconds (about a
 * sixth of the spring's own period). */
FDK_API bool fdk_spring_settled(const fdk_spring *s, double epsilon);

/* ------------------------------------------- tracks, players, groups ---
 * A track maps a time in seconds to n values: a timeline of keyframes
 * (each key holds the values at its time and the curve into the next
 * key; the first key's time is 0, the keys are sorted; outside the
 * keys the first and last values hold), or the two-key special case
 * of a tween between two value vectors (n = 1 is a scalar animation,
 * n > 1 animates several values on one clock — the points of a path,
 * a colour's channels). A player runs a track on a clock: a window's
 * frame clock when it has a window, otherwise the core timers. The
 * callback receives the values of every step and finished = true once
 * at the end (and immediately when reduced motion ends the animation).
 *
 * Interruption: fdk_player_retarget keeps the player and its callback
 * and continues from the values in flight towards new ones. Reversal:
 * fdk_player_reverse plays the track backwards from the current
 * position; reversing again plays forward. A group runs players
 * together (parallel) or one after the other (sequential) on one clock.
 */
typedef struct {
    double time_s;          /* from the start of the track */
    const double *values;   /* n values at this time */
    fdk_curve curve;       /* the curve from this key to the next */
} fdk_keyframe;
typedef struct fdk_track fdk_track;
/* the keys are copied; returns NULL (fdk_last_error()) for no key, a
 * key time below 0, times out of order, a non-finite value or n < 1 */
FDK_API fdk_track *fdk_track_timeline(const fdk_keyframe *keys, int n_keys,
                                      int n_values);
FDK_API fdk_track *fdk_track_tween(const double *from, const double *to,
                                   int n_values, double duration_s,
                                   fdk_curve curve);
FDK_API void fdk_track_free(fdk_track *track);
FDK_API int fdk_track_n_values(const fdk_track *track);
FDK_API double fdk_track_duration(const fdk_track *track);
/* the values at time_s into out (n values); the time is clamped to the
 * track. Returns n, or -1 on a bad argument. */
FDK_API int fdk_track_sample(const fdk_track *track, double time_s,
                             double *out);

typedef struct fdk_player fdk_player;
typedef void (*fdk_player_fn)(const double *values, int n, bool finished,
                              void *user);
/* A player holds its own copy of the track. win may be NULL (core
 * timers). The player is idle until fdk_player_play. */
FDK_API fdk_player *fdk_player_new(const fdk_track *track, fdk_window *win,
                                   fdk_player_fn fn, void *user);
/* Start or restart from the beginning (a running player restarts). */
FDK_API void fdk_player_play(fdk_player *player);
FDK_API void fdk_player_pause(fdk_player *player);
/* Stop and deliver finished = true once (a paused player too). */
FDK_API void fdk_player_cancel(fdk_player *player);
/* Continue from the values in flight towards `to` over duration_s
 * (the track becomes a tween from the current values); 0, or -1 on a
 * bad argument (the player keeps running). */
FDK_API int fdk_player_retarget(fdk_player *player, const double *to,
                                int n_values, double duration_s,
                                fdk_curve curve);
/* 0 = reversed, 1 = nothing to reverse (not playing), -1 on a bad
 * argument */
FDK_API int fdk_player_reverse(fdk_player *player);
FDK_API bool fdk_player_playing(const fdk_player *player);
FDK_API bool fdk_player_finished(const fdk_player *player);
FDK_API double fdk_player_time(const fdk_player *player);
FDK_API void fdk_player_free(fdk_player *player);

typedef struct fdk_group fdk_group;
FDK_API fdk_group *fdk_group_new(fdk_window *win, bool sequential);
/* the group runs the player on its own clock from then on; 0 or -1 */
FDK_API int fdk_group_add(fdk_group *group, fdk_player *player);
/* parallel: every player starts now; sequential: the first starts now
 * and each next one when the one before finished. */
FDK_API void fdk_group_play(fdk_group *group);
FDK_API void fdk_group_cancel(fdk_group *group);
FDK_API bool fdk_group_finished(const fdk_group *group);
/* frees the group; the players stay alive (free them separately) */
FDK_API void fdk_group_free(fdk_group *group);

/* ------------------------------------------------------------ tweens ---
 * Property animation: a tween moves numeric properties (INT, DOUBLE,
 * BOOL) of fdk_objects towards destinations on one clock, through a
 * player and a tween track. Every step is written with
 * fdk_object_set_property, so validators, "notify" signals and bindings
 * take part as in any write; an INT property receives the nearest
 * integer, a BOOL one turns true from half the way. The last write is
 * the exact destination.
 *
 * Running again starts from the values the properties hold now, so a
 * retargeted tween continues from where it is. Reduced motion writes
 * every destination at once and finishes. The objects are referenced
 * for the tween's lifetime. Callbacks run on the thread that pumps
 * events (the frame clock of the window, or fdk_async_poll).
 */
typedef struct fdk_tween fdk_tween;
typedef void (*fdk_tween_fn)(fdk_tween *tween, void *user);
/* clock: the window whose frame clock steps the tween (NULL: the core
 * timers). The tween is idle until fdk_tween_run. */
FDK_API fdk_tween *fdk_tween_new(fdk_window *clock);
/* a destination for a property: the property must be writable and hold
 * INT, DOUBLE or BOOL. The same property again replaces its
 * destination. 0, or -1 (fdk_last_error()). */
FDK_API int fdk_tween_to(fdk_tween *tween, fdk_object *obj,
                         const char *property, double to);
/* animate from the current values to the destinations over duration_s
 * (0: the destinations at once); a running tween restarts from the
 * values now. 0, or -1 for no destination or a bad argument. */
FDK_API int fdk_tween_run(fdk_tween *tween, double duration_s, fdk_curve curve);
/* stop where it is (the properties keep their values); the tween can
 * run again. */
FDK_API void fdk_tween_cancel(fdk_tween *tween);
FDK_API bool fdk_tween_playing(const fdk_tween *tween);
/* true once a run ended (reached its destinations or reduced motion) */
FDK_API bool fdk_tween_finished(const fdk_tween *tween);
FDK_API int fdk_tween_count(const fdk_tween *tween);
/* called once when a run ends; the callback may free, cancel or rerun
 * the tween. NULL clears. */
FDK_API void fdk_tween_on_done(fdk_tween *tween, fdk_tween_fn done, void *user);
/* stops the tween and releases its objects */
FDK_API void fdk_tween_free(fdk_tween *tween);

/* ------------------------------------------------- animated state machines ---
 * A state gives properties their values whenever the machine enters it
 * (fdk_state_machine_assign; a state entered now is written at once),
 * and a transition animates the numeric values that change — every
 * other assigned value is written at once, as is every value under
 * reduced motion or without an animation. The animation of the
 * transition before is replaced: a value the next state does not assign
 * keeps what it reached (assign it there to bring it back). The machine
 * references the objects.
 */
/* 0, or -1 (fdk_last_error()) for an unknown or read-only property */
FDK_API int fdk_state_machine_assign(fdk_state_machine *machine,
                                     const char *state, fdk_object *obj,
                                     const char *property,
                                     const fdk_value *value);
/* the animation of every transition of the machine: the assigned
 * numeric values tween over duration_s (0: written at once) on the
 * window's frame clock (NULL: the core timers). */
FDK_API int fdk_state_machine_set_animation(fdk_state_machine *machine,
                                             double duration_s, fdk_curve curve,
                                             fdk_window *clock);
/* the animation of the transitions (from, event) — "*" as from: every
 * transition of the event — in place of the machine's. A transition
 * registered for the current state uses its own rule, else the "*" rule
 * of its event, else the machine's. */
FDK_API int fdk_state_machine_animate(fdk_state_machine *machine,
                                      const char *from, const char *event,
                                      double duration_s, fdk_curve curve,
                                      fdk_window *clock);
/* true while a transition's animation runs */
FDK_API bool fdk_state_machine_animating(const fdk_state_machine *machine);
/* Run due timers (earliest first) and finished jobs' callbacks on the
 * calling thread. Returns how many ran. Never blocks. */
FDK_API int fdk_async_poll(void);
/* Block until no job is queued or running, at most timeout_ms (-1: no
 * limit). Polls on the way, so due timers and callbacks run here too. */
FDK_API void fdk_async_wait_all(int timeout_ms);

/* ------------------------------------------------- main context ---
 * The GMainContext equivalent (foundation: no fdk_init, no backend,
 * no window). A context owns event sources with priorities —
 * custom sources, file descriptor watches, idle handlers and
 * timeouts on the monotonic clock — plus a thread-safe post queue.
 * One iteration (fdk_main_context_iterate) prepares the sources,
 * waits at most as long as the sources allow, then dispatches
 * everything that became ready, lowest priority number first
 * (registration order breaks ties). Dispatches may run nested
 * iterations, attach or destroy sources, post, or quit the run.
 *
 * Thread model: any thread may post, wake or unref a context; only
 * the owning thread (acquire below, or whoever runs iterate/run)
 * attaches or destroys sources and runs dispatches.
 */

typedef struct fdk_main_context fdk_main_context;
typedef struct fdk_main_source fdk_main_source;

/* priorities: lower numbers dispatch first (the GLib convention) */
#define FDK_PRIORITY_HIGH (-100)
#define FDK_PRIORITY_DEFAULT 0
#define FDK_PRIORITY_HIGH_IDLE 100
#define FDK_PRIORITY_DEFAULT_IDLE 200
#define FDK_PRIORITY_LOW 300

/* the custom source phases. prepare may set *timeout_ms to how
 * long the context may sleep (leave it for "no opinion"; -1 = the
 * source never limits the wait). check runs after the wait.
 * dispatch runs once per ready cycle; returning false removes and
 * destroys the source. */
typedef bool (*fdk_source_prepare_fn)(void *user, int *timeout_ms);
typedef bool (*fdk_source_check_fn)(void *user);
typedef bool (*fdk_source_dispatch_fn)(void *user);

/* release user when the source is destroyed (detach, self-remove
 * or context teardown); may be NULL */
typedef void (*fdk_source_destroy_fn)(void *user);
FDK_API fdk_main_source *fdk_source_new(fdk_source_prepare_fn prepare,
                                        fdk_source_check_fn check,
                                        fdk_source_dispatch_fn dispatch,
                                        fdk_source_destroy_fn destroy,
                                        void *user);
/* attach with a priority (an attached source fails with -1).
 * fdk_source_destroy detaches and destroys, from the owning
 * thread. Both are owner-thread-only. */
FDK_API int fdk_source_attach(fdk_main_context *ctx,
                              fdk_main_source *source, int priority);
FDK_API void fdk_source_destroy(fdk_main_source *source);

typedef enum {
    FDK_WATCH_IN = 0x1,   /* readable */
    FDK_WATCH_OUT = 0x2,  /* writable */
    FDK_WATCH_ERR = 0x4,
    FDK_WATCH_HUP = 0x8,
} fdk_watch_cond;
/* watch a file descriptor: fn runs on the owning thread with the
 * conditions poll() reported. POSIX only (fd watches fail with
 * NULL and fdk_last_error() on Windows). */
typedef void (*fdk_watch_fn)(int fd, fdk_watch_cond ready, void *user);
FDK_API fdk_main_source *fdk_main_watch_fd(fdk_main_context *ctx,
                                           int fd, unsigned mask,
                                           fdk_watch_fn fn, void *user);

/* idle: dispatched when nothing of a lower priority number is
 * pending. fn returning false removes the source (the common
 * run-once idiom: return false). */
typedef bool (*fdk_idle_fn)(void *user);
FDK_API fdk_main_source *fdk_main_idle_add(fdk_main_context *ctx,
                                           int priority, fdk_idle_fn fn,
                                           void *user);

/* monotonic timeouts: first fire at first_ms (>= 0) from now, then
 * every interval_ms (0 = one shot). fn returning false stops a
 * repeating timeout. Never drifts: the deadline is absolute on the
 * monotonic clock. */
typedef bool (*fdk_timeout_fn)(void *user);
FDK_API fdk_main_source *fdk_main_timeout_add(fdk_main_context *ctx,
                                              int priority, int first_ms,
                                              int interval_ms,
                                              fdk_timeout_fn fn,
                                              void *user);

/* post fn(user) to the context from ANY thread: it dispatches at
 * the priority, in post order, waking a waiting iterate. Returns a
 * cancellable id (0 on failure). fdk_main_post_cancel forgets the
 * callback if it has not run yet; unknown ids are ignored. */
typedef void (*fdk_dispatch_fn)(void *user);
FDK_API uint64_t fdk_main_post(fdk_main_context *ctx,
                               fdk_dispatch_fn fn, void *user);
FDK_API uint64_t fdk_main_post_priority(fdk_main_context *ctx,
                                        int priority, fdk_dispatch_fn fn,
                                        void *user);
FDK_API void fdk_main_post_cancel(fdk_main_context *ctx, uint64_t id);

FDK_API fdk_main_context *fdk_main_context_new(void);
/* the process default (never freed); posting to it works before
 * anyone runs it */
FDK_API fdk_main_context *fdk_main_context_default(void);
FDK_API fdk_main_context *fdk_main_context_ref(fdk_main_context *ctx);
FDK_API void fdk_main_context_unref(fdk_main_context *ctx);
/* the wake fd (read end): include it in your own poll to notice
 * posts; iterate drains it itself. -1 when unavailable (Windows,
 * or no pipe). */
FDK_API int fdk_main_context_wake_fd(const fdk_main_context *ctx);
/* thread affinity: acquire makes the calling thread the owner
 * (false when another thread owns it); release lets go. run()
 * acquires for its duration. */
FDK_API bool fdk_main_context_acquire(fdk_main_context *ctx);
FDK_API bool fdk_main_context_is_owner(const fdk_main_context *ctx);
FDK_API void fdk_main_context_release(fdk_main_context *ctx);
/* one cycle (see the section comment): prepare, wait, check,
 * dispatch — returns true when anything dispatched. may_block
 * only waits when no source is ready now. */
FDK_API bool fdk_main_context_iterate(fdk_main_context *ctx,
                                      bool may_block);
/* iterate until fdk_main_quit; returns the code passed to quit. A
 * dispatch may run nested (fdk_main_context_run re-enters safely).
 * Quitting is sticky for the innermost run only. */
FDK_API int fdk_main_context_run(fdk_main_context *ctx);
FDK_API void fdk_main_quit(fdk_main_context *ctx, int code);

/* A deferred signal emission (queued call): the object is
 * referenced and the event copied byte-wise (events are value
 * types by the ABI rules) until the context dispatches the
 * emission — from ANY thread. Deliveries run at
 * FDK_PRIORITY_DEFAULT, in post order; the object is kept alive
 * until its delivery ran. event may be NULL (the handler sees a
 * handler sees a NULL event). ctx NULL = the default context.
 * Returns 0, or -1 (fdk_last_error()) on a bad argument or when
 * the post failed. */
FDK_API int fdk_signal_emit_queue(fdk_object *obj,
                                  const char *detailed_signal,
                                  const void *event, size_t event_size,
                                  fdk_main_context *ctx);

/* --------------------------------------------- threading primitives ---
 * Thin wrappers over C11 threads (no-ops that always succeed in
 * non-threaded builds, where lock contention cannot exist). Use
 * them for the MinGW/Linux parity of the primitives the roadmap
 * names; plain C11 atomics need no wrapper.
 */
typedef struct fdk_mutex fdk_mutex;
FDK_API fdk_mutex *fdk_mutex_new(void);
FDK_API void fdk_mutex_lock(fdk_mutex *m);
FDK_API bool fdk_mutex_try_lock(fdk_mutex *m);
FDK_API void fdk_mutex_unlock(fdk_mutex *m);
FDK_API void fdk_mutex_free(fdk_mutex *m);

typedef struct fdk_cond fdk_cond;
FDK_API fdk_cond *fdk_cond_new(void);
/* unlock m, wait (or wait at most timeout_ms, -1 = no limit),
 * relock. Returns 0, or -1 on a timeout or bad argument. */
FDK_API int fdk_cond_wait(fdk_cond *c, fdk_mutex *m, int timeout_ms);
FDK_API void fdk_cond_signal(fdk_cond *c);
FDK_API void fdk_cond_broadcast(fdk_cond *c);
FDK_API void fdk_cond_free(fdk_cond *c);

/* run fn(user) once per process, thread-safe */
FDK_API void fdk_once(int *state, void (*fn)(void *user), void *user);

/* thread-local storage slots (destructor runs at thread exit when
 * a value is set; slots are never auto-freed) */
typedef struct fdk_tls fdk_tls;
FDK_API fdk_tls *fdk_tls_new(void (*destructor)(void *value));
FDK_API void *fdk_tls_get(const fdk_tls *slot);
FDK_API int fdk_tls_set(fdk_tls *slot, void *value);
FDK_API void fdk_tls_free(fdk_tls *slot);

/* ----------------------------------------------------------- futures ---
 * A future is a job (fdk_job_run above) with cooperative
 * cancellation, progress, a result pointer and completion
 * dependencies. Work runs on a worker thread; on_done runs from
 * fdk_async_poll() (or a future's wait) on the polling thread.
 * FDK frees the future right after on_done returned — clear your
 * pointer inside the callback and never touch the handle after it.
 */
typedef struct fdk_future fdk_future;
/* work runs on a worker; return the result (or NULL). Check
 * fdk_future_cancelled() cooperatively and bail out early. */
typedef void *(*fdk_future_work_fn)(void *user, fdk_future *f);
typedef void (*fdk_future_done_fn)(fdk_future *f, void *user);

FDK_API fdk_future *fdk_future_run(fdk_future_work_fn work, void *user,
                                   fdk_future_done_fn on_done,
                                   void *done_user);
/* cooperative cancellation: request it from any thread; the work
 * observes it through fdk_future_cancelled. A cancelled future's
 * on_done still runs (with result NULL and cancelled() true). */
FDK_API void fdk_future_request_cancel(fdk_future *f);
FDK_API bool fdk_future_cancelled(const fdk_future *f);
/* progress: the work reports 0..1 (or steps: done of total); any
 * thread may read the snapshot */
FDK_API void fdk_future_set_progress(fdk_future *f, double progress);
FDK_API double fdk_future_progress(const fdk_future *f);
/* the result, once complete (NULL while running) */
FDK_API void *fdk_future_take_result(fdk_future *f);
/* block until complete (polling on the calling thread so timers
 * and other callbacks run); -1 on a bad argument */
FDK_API int fdk_future_wait(fdk_future *f);
/* a future that completes when every future in deps completes
 * (cancelled counts as complete); NULL on a bad argument or OOM.
 * The deps array is copied; NULL entries are skipped. */
FDK_API fdk_future *fdk_future_after(fdk_future **deps, int n_deps,
                                     fdk_future_done_fn on_done,
                                     void *done_user);

/* run map_fn(item i) for each of n items across the workers, then
 * reduce_fn over the results (left to right, acc starts at seed),
 * and complete the returned future with the reduced result. items
 * and n must stay valid until on_done. NULL on a bad argument or
 * OOM. Cancellation drops the un-started items (reduce still runs
 * over what finished; cancelled() reports). */
typedef void *(*fdk_map_fn)(void *item, int index, void *user);
typedef void *(*fdk_reduce_fn)(void *acc, void *item_result, int index,
                               void *user);
FDK_API fdk_future *fdk_future_map_reduce(void **items, int n,
                                          fdk_map_fn map_fn,
                                          fdk_reduce_fn reduce_fn,
                                          void *seed, void *user,
                                          fdk_future_done_fn on_done,
                                          void *done_user);
/* the common map-only shape: on_done receives the future whose
 * take_result is the results array (n pointers, FDK frees it) */
FDK_API fdk_future *fdk_future_map(void **items, int n, fdk_map_fn map_fn,
                                   void *user,
                                   fdk_future_done_fn on_done,
                                   void *done_user);

/* ------------------------------------------------------------ settings ---
 * A tiny key-value store for application settings, one file per app:
 * $XDG_CONFIG_HOME/<app_id>/settings.conf ("key = value" lines, UTF-8,
 * '#' starts a comment). Values are kept in memory and written on
 * fdk_settings_save() and fdk_settings_close(). */
typedef struct fdk_settings fdk_settings;
FDK_API fdk_settings *fdk_settings_open(const char *app_id); /* NULL on failure */
FDK_API void fdk_settings_close(fdk_settings *s);
FDK_API const char *fdk_settings_get(fdk_settings *s, const char *key,
                             const char *def);
FDK_API int fdk_settings_get_int(fdk_settings *s, const char *key, int def);
FDK_API double fdk_settings_get_double(fdk_settings *s, const char *key, double def);
FDK_API bool fdk_settings_get_bool(fdk_settings *s, const char *key, bool def);
/* value NULL or "" removes the key. */
FDK_API int fdk_settings_set(fdk_settings *s, const char *key, const char *value);
FDK_API int fdk_settings_set_int(fdk_settings *s, const char *key, int value);
FDK_API int fdk_settings_set_double(fdk_settings *s, const char *key, double value);
FDK_API int fdk_settings_set_bool(fdk_settings *s, const char *key, bool value);
FDK_API int fdk_settings_save(fdk_settings *s);

/* --------------------------------------------------------------- images ---
 * Decoded images (straight, non-premultiplied ARGB8888, row-major, no row
 * padding) loaded by FDK itself: PNG (all colour types, no interlace),
 * JPEG (baseline and progressive Huffman coding, 8-bit, grayscale,
 * 4:4:4/4:2:2/4:2:0 and other sampling factors, restart markers, YCbCr,
 * RGB, CMYK and YCCK), WebP (lossless VP8L, lossy VP8 key frames, the
 * alpha chunk; an animation loads as its first frame), BMP,
 * TGA and binary PPM/PGM. No libpng, no libjpeg, no libwebp. */
struct fdk_image {
    int w, h;
    uint32_t *pixels;
};

/* 0 on success; -1 with fdk_last_error() on an unsupported or broken file.
 * A JPEG cut inside its coded data still loads: the blocks decoded before
 * the cut are kept and the rest of the picture is grey. Lossless and
 * arithmetic-coded JPEG, and 12-bit samples, are refused. An animated
 * GIF or WebP loads as its first frame; use fdk_anim_image_load for the
 * animation. A TIFF loads through its strips or tiles (uncompressed,
 * PackBits, LZW, deflate or JPEG; 1 to 16 bits; grey, palette, RGB,
 * CMYK, YCbCr; an extra sample as alpha); BigTIFF, fax, floating point
 * and subsampled YCbCr outside JPEG are refused, and a strip cut short
 * decodes the samples present. An icon or cursor file loads its largest
 * image (a PNG entry or a BMP entry with its AND mask as the alpha
 * channel). A JPEG, PNG, WebP or TIFF with an EXIF orientation loads
 * upright: its pixels are turned as the orientation says (1 to 8, as
 * image viewers show them); other metadata is not read. */
FDK_API int fdk_image_load(const char *path, fdk_image *out);
FDK_API void fdk_image_free(fdk_image *img);
/* The same decoders on a buffer (an embedded resource, a downloaded
 * file): 0 on success, -1 with fdk_last_error() set. The data is copied,
 * so the buffer may be released afterwards. */
FDK_API int fdk_image_load_mem(const void *data, size_t size, fdk_image *out);
/* A loading flag (fdk_image_load_ex). */
#define FDK_IMAGE_KEEP_PROFILE 1 /* leave the samples as the file has them, even when it carries a colour profile */
/* fdk_image_load and fdk_image_load_mem with flags. */
FDK_API int fdk_image_load_ex(const char *path, fdk_image *out, int flags);
FDK_API int fdk_image_load_mem_ex(const void *data, size_t size, fdk_image *out, int flags);

/* Colour profiles and text. A PNG (an iCCP chunk), JPEG (APP2
 * ICC_PROFILE markers), WebP (an ICCP chunk) or TIFF (the profile tag)
 * with an embedded ICC profile of the common matrix/TRC RGB shape (sRGB,
 * Adobe RGB, Display P3, Rec. 2020, most camera and display profiles)
 * loads converted to sRGB — through the tone reproduction curves, the
 * matrix to XYZ and a Bradford adaptation of the white point, as
 * colour-managed viewers show it — so that the canvas keeps its sRGB
 * blending space. FDK_IMAGE_KEEP_PROFILE loads the samples as they are.
 * A profile of another shape (lookup tables, grey, CMYK) is reported by
 * the functions below but not applied; an image without a profile loads
 * as it is. fdk_image_info holds what a file says about itself besides
 * its pixels; it is loaded from the file again, independently of the
 * image. */
typedef struct fdk_image_info fdk_image_info;
/* What an ICC profile says of itself. */
typedef struct {
    uint32_t size;             /* the profile's size in bytes */
    uint32_t version;          /* 0x02100000 is version 2.1 */
    uint32_t device_class;     /* 'mntr' a display, 'scnr' an input, 'prtr' an output, 'spac' a working space */
    uint32_t colour_space;     /* the data colour space: 'RGB ', 'CMYK', 'GRAY' */
    uint32_t pcs;              /* the connection space: 'XYZ ' or 'Lab ' */
    uint32_t rendering_intent; /* 0 perceptual, 1 relative colorimetric, 2 saturation, 3 absolute colorimetric */
    char description[64];      /* the profile's name, when it has one */
    bool has_primaries;        /* the three colours below were read */
    double red[3], green[3], blue[3]; /* the primaries, XYZ at the profile's D50 */
    bool has_white;            /* the white point below was read (else sRGB's is given) */
    double white[3];           /* the white point, XYZ */
    bool matrix_rgb;           /* a matrix/TRC RGB profile: loading converts through it */
} fdk_icc_summary;
/* The file's metadata (NULL with fdk_last_error() set when it cannot be
 * read; a file of no known kind gives an empty info). */
FDK_API fdk_image_info *fdk_image_info_load(const char *path);
FDK_API void fdk_image_info_free(fdk_image_info *info);
/* The embedded ICC profile (NULL and 0 without one); it stays the
 * info's. */
FDK_API const uint8_t *fdk_image_info_icc(const fdk_image_info *info, size_t *len);
/* The profile's description; false without a profile or with a broken one. */
FDK_API bool fdk_image_info_icc_summary(const fdk_image_info *info, fdk_icc_summary *out);
/* The text of the file in its order: PNG's text chunks (the keyword and
 * the text), JPEG's comments ("Comment"), the TIFF and EXIF description,
 * title, author, copyright, software and dates (in a TIFF, or in the
 * EXIF of a JPEG, a PNG or a WebP). */
FDK_API int fdk_image_info_text_count(const fdk_image_info *info);
FDK_API bool fdk_image_info_text(const fdk_image_info *info, int index, const char **key,
                                 const char **value);
FDK_API fdk_font *fdk_font_load_mem(const void *data, size_t size, int face_index,
                                    double pixel_height);
/* An animated GIF or WebP from memory (NULL with fdk_last_error() set). */
FDK_API fdk_anim_image *fdk_anim_image_load_mem(const void *data, size_t size);

/* Embedded resources: tools/fdkres turns files into a C table
 * ("fdkres out.c out.h name=file ...": an array fdk_resources of
 * fdk_resource and its length fdk_resource_count, to link into the
 * program). fdk_resource_find looks a name up in a table (NULL when
 * absent); the memory loaders above then decode it exactly as they
 * would a file. A name may hold any bytes (fdkres escapes them,
 * including '?' so C trigraphs cannot form) and is compared as a C
 * string. */
typedef struct {
    const char *name;
    const void *data;
    size_t size;
} fdk_resource;
FDK_API const fdk_resource *fdk_resource_find(const fdk_resource *table, size_t count,
                                              const char *name);

/* ------------------------------------------------------------- image streams ---
 * Incremental decoding: the bytes of an image are fed as they arrive
 * (a download, a pipe) and the picture becomes available as far as they
 * allow it. A PNG that is not interlaced shows its rows as they decode
 * — a preview in the stored orientation and colours; every format
 * decodes its complete picture, oriented and colour-managed as
 * fdk_image_load would: a PNG at its IEND chunk, a JPEG at its EOI
 * marker, a GIF at its trailer, a WebP when its RIFF length is reached,
 * the others when the stream is finished. A stream finished without a
 * complete picture decodes what it has (a JPEG cut inside its coded data
 * still loads; a PNG cut short keeps the rows it decoded and reports an
 * error).
 */
typedef struct fdk_image_stream fdk_image_stream;
typedef enum {
    FDK_STREAM_NEED_DATA, /* nothing decoded yet */
    FDK_STREAM_ROWS,      /* a PNG's first rows are decoded (the preview) */
    FDK_STREAM_DONE,      /* the complete picture is decoded */
    FDK_STREAM_ERROR      /* malformed or cut short: fdk_last_error() */
} fdk_stream_status;
FDK_API fdk_image_stream *fdk_image_stream_create(void);
FDK_API void fdk_image_stream_destroy(fdk_image_stream *stream);
/* Append the next bytes; false when they are malformed (fdk_last_error())
 * or the stream is complete or finished. */
FDK_API bool fdk_image_stream_push(fdk_image_stream *stream, const void *data, size_t size);
/* Say that no more bytes are coming: the picture is decoded from what
 * the stream has; false when that fails. */
FDK_API bool fdk_image_stream_finish(fdk_image_stream *stream);
FDK_API fdk_stream_status fdk_image_stream_status(const fdk_image_stream *stream);
/* The picture so far (borrowed until the next push, finish or the
 * stream's destruction; NULL before anything decoded): the complete
 * picture when the status is FDK_STREAM_DONE, otherwise a picture of the
 * width the header gave and the rows decoded so far. */
FDK_API const fdk_image *fdk_image_stream_image(const fdk_image_stream *stream);

/* ------------------------------------------------------------ 16-bit pictures ---
 * A picture with 16 bits per channel: the full depth of a PNG with
 * 16-bit samples (every colour type, interlaced too) and of a TIFF
 * with 16-bit samples (every layout the TIFF decoder reads). Pictures
 * with fewer bits — a PNG of another depth, any other format, or a
 * TIFF of another depth — load at 8 bits scaled to 16 (each sample v
 * becomes v * 257). The pixels are R, G, B, A per pixel, straight
 * alpha, 0..65535, in sRGB.
 */
typedef struct {
    int w, h;
    uint16_t *pixels; /* 4 samples per pixel: R, G, B, A */
} fdk_image16;
/* As fdk_image_load and fdk_image_load_mem, at 16 bits: the picture is
 * turned as its EXIF orientation says; a colour profile is not applied
 * (the conversion is 8-bit). */
FDK_API int fdk_image_load16(const char *path, fdk_image16 *out);
FDK_API int fdk_image_load_mem16(const void *data, size_t size, fdk_image16 *out);
FDK_API void fdk_image16_free(fdk_image16 *img);
/* The picture at 8 bits per channel, each sample rounded to v / 257
 * ((v + 128) / 257, so 65535 is 255); out->pixels is allocated
 * (fdk_image_free it). */
FDK_API int fdk_image16_to_image(const fdk_image16 *img, fdk_image *out);
/* The picture as a PNG with 16-bit samples (colour type 6). */
FDK_API int fdk_image16_save_png(const fdk_image16 *img, const char *path);
/* Draw the picture into the w x h pixels at (x, y): the samples are
 * resampled at 16 bits (bilinear for enlargements, the average of the
 * pixels under the destination for reductions), blended over the canvas
 * at 16 bits per channel under the canvas's opacity, and quantized to
 * the canvas's 8 bits once. The clip applies. Under a transform other
 * than a whole-pixel translation, or with a blend mode other than
 * source-over, the picture is drawn through the 8-bit path, rounded. A
 * record attached to the canvas receives the 8-bit picture. */
FDK_API void fdk_canvas_draw_image16_at(fdk_canvas *cv, const fdk_image16 *img,
                                        double x, double y, double w, double h);
FDK_API void fdk_canvas_draw_image16(fdk_canvas *cv, const fdk_image16 *img, int x, int y);

/* ------------------------------------------------------- 16-bit canvases ---
 * A canvas that stores 16 bits per channel (R, G, B and A samples of
 * 16 bits, straight alpha, 0..65535) and composites at that depth:
 * every drawing operation, layer, mask, blend mode and opacity acts on
 * the 16-bit samples, so a composition keeps the depth of its backdrop
 * (an 8-bit canvas rounds every intermediate result to 8 bits). The
 * sources keep their own depth: an 8-bit fill, gradient or text is an
 * 8-bit source, and a picture with 16-bit samples (fdk_image16) is
 * composited onto the samples unquantized. The blur runs over the
 * samples. Subpixel (LCD) text blends per channel as on an 8-bit canvas.
 * Inside a recorded canvas (fdk_canvas_attach_record) a 16-bit picture
 * is recorded as an 8-bit one, and so drawn. A 16-bit canvas is for
 * offscreen rendering: a window's canvas is 8-bit (show a 16-bit
 * composition through fdk_canvas_pixels' view or fdk_canvas_draw_image16
 * of fdk_canvas_to_image16's picture). fdk_canvas_pixels returns an
 * 8-bit view of the samples (each rounded to v / 257), refreshed when
 * it is called; writes to it do not reach the canvas.
 */
typedef enum { FDK_CANVAS_8 = 8, FDK_CANVAS_16 = 16 } fdk_canvas_depth;
/* As fdk_canvas_create, with 16 bits per channel. */
FDK_API fdk_canvas *fdk_canvas_create16(int width, int height);
/* ------------------------------------------------------- canvases in a space ---
 * A canvas in a colour space other than sRGB stores its samples in that
 * space (16 bits per channel), and every sRGB source drawn into it — an
 * fdk_color fill, stroke or gradient, text, an 8-bit picture, the
 * samples of a 16-bit picture — is converted into the space as it is
 * drawn. The same drawing therefore has the same colours on a display
 * of that space, and the canvas can hold what sRGB cannot: a colour of
 * the space outside the sRGB gamut, given as components
 * (fdk_canvas_fill16) or as the samples of a picture in that space
 * (fdk_canvas_draw_image16_as). Blends, layers, opacity and the blur act
 * on the samples in the space; the non-separable blend modes keep their
 * sRGB luminance coefficients, and a blur on a PQ canvas runs on the
 * encoded samples. fdk_canvas_pixels returns the samples converted to
 * sRGB — clipped channel by channel, PQ tone mapped as fdk_color_in
 * does — and the file writers write that; fdk_canvas_pixels16,
 * fdk_canvas_to_image16 and fdk_canvas_save_png16 give the samples in
 * the canvas's space (fdk_canvas_get_color_space). A window created in
 * the space (fdk_window_desc) shows the samples as they are on a
 * compositor that manages colour; anything else shows the sRGB view.
 * Converting a source costs per pixel: text and pictures draw several
 * times slower than on an sRGB canvas. */
FDK_API fdk_canvas *fdk_canvas_create16_space(int width, int height,
                                              fdk_color_space space);
/* The space of the canvas's samples: FDK_COLOR_SRGB unless it was made
 * by fdk_canvas_create16_space (or is a window's canvas in a space). */
FDK_API fdk_color_space fdk_canvas_get_color_space(const fdk_canvas *cv);
/* Fill a rectangle with a colour given as its components (0..1, values
 * outside clipped) in `from`, with straight alpha: converted into the
 * canvas's space, so a canvas in a wide space keeps a colour sRGB
 * cannot hold and a canvas in sRGB clips to its gamut and rounds to 8
 * bits, as fdk_color_in does. The clip applies; under a transform other
 * than a whole-pixel translation the 8-bit colour is drawn. A record
 * attached to the canvas receives the 8-bit colour. Returns false (and
 * fdk_last_error) for a bad canvas or an unknown space. */
FDK_API bool fdk_canvas_fill16(fdk_canvas *cv, int x, int y, int w, int h,
                               fdk_color_space from, double r, double g,
                               double b, double a);
/* As fdk_canvas_draw_image16, with the picture's samples read as
 * components of `from` and converted into the canvas's space (an sRGB
 * canvas clips to its gamut). The picture is drawn whole, at (x, y). */
FDK_API void fdk_canvas_draw_image16_as(fdk_canvas *cv, const fdk_image16 *img,
                                        int x, int y, fdk_color_space from);
/* FDK_CANVAS_16 for a canvas made by fdk_canvas_create16, else FDK_CANVAS_8. */
FDK_API int fdk_canvas_get_depth(const fdk_canvas *cv);
/* The samples themselves: 4 per pixel (R, G, B, A), w * h pixels of the
 * canvas or of the current layer (fdk_canvas_width and fdk_canvas_height
 * say which), valid until the canvas is destroyed or resized. They are
 * current at every call: each drawing operation composites into them
 * before it returns. NULL for an 8-bit canvas. */
FDK_API uint16_t *fdk_canvas_pixels16(fdk_canvas *cv);
/* A copy of the samples as a picture (free it with fdk_image16_free).
 * Returns 0 on success, -1 (and fdk_last_error) for an 8-bit canvas. */
FDK_API int fdk_canvas_to_image16(fdk_canvas *cv, fdk_image16 *out);
/* The canvas as a PNG with 16-bit samples (colour type 6). Returns 0 on
 * success, -1 (and fdk_last_error) for an 8-bit canvas or a failed write. */
FDK_API int fdk_canvas_save_png16(fdk_canvas *cv, const char *path);

/* Asynchronous loading: fdk_image_load_async decodes the file on a
 * thread of its own and reports on the main thread, from the event loop
 * (fdk_wait_event and fdk_next_event poll; fdk_async_poll runs the
 * reports by hand). progress (may be NULL) receives the fraction of the
 * decode (0..1) as the decoder reports it — PNG, JPEG, TIFF, TGA and PPM
 * do, the other formats report nothing until done; a report may be
 * skipped when the decode is fast. done receives the decoded image,
 * valid during the call: keep it by moving it (*mine = *image;
 * image->pixels = NULL), or let the request free it. On failure image is
 * NULL and error says why. The request handle (NULL when FDK was built
 * without threads: the callbacks then run before the call returns) is
 * released by the delivery; fdk_image_load_cancel marks it so that the
 * callbacks never run (a decode already running ends on its own and its
 * result is dropped). A request belongs to the FDK session that started
 * it: fdk_shutdown invalidates it immediately, so no callback runs after
 * shutdown (or in a later session), a result arriving after shutdown is
 * released, and shutdown does not wait for a decode blocked in I/O. */
typedef struct fdk_image_request fdk_image_request;
typedef void (*fdk_image_progress_fn)(void *user, double fraction);
typedef void (*fdk_image_loaded_fn)(void *user, fdk_image *image, const char *error);
FDK_API fdk_image_request *fdk_image_load_async(const char *path, fdk_image_loaded_fn done,
                                                fdk_image_progress_fn progress, void *user);
FDK_API void fdk_image_load_cancel(fdk_image_request *request);

/* Animated pictures (GIF87a/GIF89a and WebP): every image of the file
 * as a frame with its rectangle, its duration and its disposal method,
 * and the number of times the file asks for the animation to play (0:
 * for ever).
 * Frames composite onto a canvas the size of the logical screen (the
 * WebP canvas). Drawing a GIF frame paints its opaque pixels and
 * disposing of it then leaves its rectangle (GIF disposal "none" and
 * "do not dispose"), clears it ("restore to background", which means
 * transparent here) or restores what it held before the frame was drawn
 * ("restore to previous"). A WebP frame either replaces its rectangle or
 * alpha-blends over the canvas, as libwebp composes it, and disposing of
 * it leaves or clears its rectangle.
 * Rendering frames in order costs one frame; any other frame is reached
 * by replaying from the first. The returned image borrows the canvas and
 * stays valid until the next render or the free. A GIF cut inside an
 * image keeps the pixels decoded so far; a file without any image fails,
 * and so does a WebP frame that does not fit its canvas. GIF delays of a
 * hundredth of a second or less play as 100 ms, as browsers do; WebP
 * delays are the file's milliseconds. The logical screen and each frame
 * are limited to 64 MiB pixels and a picture to 4096 frames. */
typedef struct fdk_anim_image fdk_anim_image;
/* NULL with fdk_last_error() on an unsupported or broken file. */
FDK_API fdk_anim_image *fdk_anim_image_load(const char *path);
FDK_API void fdk_anim_image_free(fdk_anim_image *a);
FDK_API int fdk_anim_image_width(const fdk_anim_image *a);
FDK_API int fdk_anim_image_height(const fdk_anim_image *a);
FDK_API int fdk_anim_image_frame_count(const fdk_anim_image *a);
FDK_API int fdk_anim_image_loop_count(const fdk_anim_image *a);
/* The duration of a frame in milliseconds (0 for a bad index). */
FDK_API int fdk_anim_image_frame_delay_ms(const fdk_anim_image *a,
                                          int frame);
/* Composite `frame` (0 .. frame_count - 1) onto the canvas; NULL for a
 * bad index. */
FDK_API const fdk_image *fdk_anim_image_render(fdk_anim_image *a,
                                                int frame);
/* The image widget's current image (a borrowed pointer into the
 * widget; NULL when none was set). */
FDK_API const fdk_image *fdk_widget_get_image(const fdk_widget *w);
/* The ENCODER: a straight-ARGB image as a PNG byte stream — colour
 * type 6, per-row filter heuristic (none/sub/up/avg/paeth), zlib
 * stored-deflate wrapper (no third-party compressor: the decoder reads
 * it back byte-exact, and so does any other PNG decoder).
 * fdk_png_encode mallocs into *out (free it); returns 0 on failure.
 * fdk_image_save writes the PNG to path. */
FDK_API size_t fdk_png_encode(const fdk_image *img, unsigned char **out);
FDK_API int fdk_image_save(const fdk_image *img, const char *path);
/* Filter each axis in premultiplied colour. Enlargements use bilinear
 * sampling, reductions average the source footprint. Fractional edges
 * modulate coverage of the destination pixels. */
FDK_API void fdk_canvas_draw_image_at(fdk_canvas *cv, const fdk_image *img,
                                      double x, double y, double w, double h);
FDK_API void fdk_canvas_draw_image(fdk_canvas *cv, const fdk_image *img, int x, int y);
FDK_API void fdk_canvas_draw_image_scaled(fdk_canvas *cv, const fdk_image *img, int x,
                                  int y, int w, int h);

/* ------------------------------------------------------------ icons ---
 * The freedesktop.org icon theme lookup: the file of a named icon
 * ("edit-copy", "folder") for a size in pixels, following the theme's
 * index.theme (its Directories by distance from the size — Fixed,
 * Scalable and Threshold — then its Inherits chain, then "hicolor")
 * through the icon roots (~/.icons, ~/.local/share/icons or
 * $XDG_DATA_HOME/icons, $XDG_DATA_DIRS/icons) and, last, the unthemed
 * directories (~/.icons, $XDG_DATA_DIRS/pixmaps, /usr/share/pixmaps),
 * each for .png, then .svg, then .xpm. Directories with a Scale other
 * than 1 are not distinguished. The result is a malloc'd path (free
 * it), or NULL with fdk_last_error() set. What the filesystem said is
 * remembered between lookups (the parsed index.theme of a theme under
 * each root, and the names in each directory) and checked against the
 * modification times on the way, one stat per directory consulted: a
 * lookup costs no file opens beyond the icon it returns, and an icon
 * installed or removed, or a theme changed, is found by the next
 * lookup. The memory (bounded) is released by fdk_shutdown.
 * fdk_icon_theme_load decodes the icon instead: a .svg is rendered at
 * the requested size (up to 2048) with current_color for currentColor
 * and its own colours kept; anything else goes through fdk_image_load
 * and keeps its size (the nearest directory was chosen). A file FDK
 * cannot decode (.xpm, a broken file) is skipped for the next
 * candidate. Returns 0 with *out filled (free it with fdk_image_free),
 * -1 with fdk_last_error() set. The fdk_icon_* functions use the theme
 * named by the FDK_ICON_THEME environment variable, or "hicolor". */
FDK_API char *fdk_icon_theme_lookup(const char *theme, const char *icon, int size);
FDK_API int fdk_icon_theme_load(const char *theme, const char *icon, int size,
                                fdk_color current_color, fdk_image *out);
/* A symbolic icon: the name is tried, then name-symbolic. An SVG is
 * drawn with fdk_canvas_draw_svg_symbolic (fg, and the success, warning
 * and error colours for the shapes of those classes); a bitmap is
 * returned as it is, since it carries no symbolic information. Returns
 * 0 with *out filled, -1 with fdk_last_error() set. */
FDK_API int fdk_icon_theme_load_symbolic(const char *theme, const char *icon, int size,
                                         fdk_color fg, fdk_color success, fdk_color warning,
                                         fdk_color error, fdk_image *out);
FDK_API char *fdk_icon_lookup(const char *icon, int size);
FDK_API int fdk_icon_load(const char *icon, int size, fdk_color current_color,
                          fdk_image *out);
FDK_API int fdk_icon_load_symbolic(const char *icon, int size, fdk_color fg, fdk_color success,
                                   fdk_color warning, fdk_color error, fdk_image *out);

/* -------------------------------------------------- clipboard formats ---
 * Beyond UTF-8 text: offer several MIME types at once with a provider
 * callback (the callback is invoked when SOMEONE ELSE pastes from
 * us), and read a specific format back as raw bytes. The built-in
 * helpers cover the three desktop staples:
 *   text/plain;charset=utf-8     — the classic
 *   image/png                   — fdk_png_encode's stream
 *   text/uri-list                — "file://...\r\n" lines (file lists)
 * The primary selection is a separate, older X11 convention (the
 * middle-click paste); FDK exposes it as its own API pair.
 *
 * The provider fills a malloc'd buffer and returns its size (0 on
 * failure); ownership of the buffer stays with the caller's copy.
 * 'fdk_clipboard_set_formats' takes ownership of nothing: the mimes
 * array and any user pointer are copied/referenced until the next
 * set call or shutdown.
 *
 * Reading: 'fdk_clipboard_get_format' requests one MIME type as raw
 * bytes (malloc'd, NUL-safe; free the result). The backends
 * negotiate: X11 converts the selection to the target atom and reads
 * the property (INCR when the owner insists); Wayland picks the mime
 * from the offer's list and reads the pipe. A timeout in ms bounds
 * the wait (-1: 1000 ms default). Returns NULL (and fdk_last_error()
 * says why) when the format is not offered or nobody owns the
 * selection.
 */
typedef size_t (*fdk_clipboard_provider)(const char *mime, void *user,
                                         unsigned char **out);

FDK_API int fdk_clipboard_set_formats(const char *const *mimes, int n_mimes,
                              fdk_clipboard_provider provider, void *user);
/* Completion runs on the event loop. Data is borrowed until callback return.
 * A NULL pointer signals timeout, cancellation or failure. One pending read. */
typedef void (*fdk_clipboard_done)(const unsigned char *data,size_t size,void *user);
FDK_API int fdk_clipboard_get_async(const char *mime,int timeout_ms,
                                     fdk_clipboard_done done,void *user);
FDK_API unsigned char *fdk_clipboard_get_format(const char *mime, size_t *out_len,
                                         int timeout_ms);

/* the three staples, built on the generic pair above */
FDK_API int fdk_clipboard_set_image(const fdk_image *img);
FDK_API unsigned char *fdk_clipboard_get_image(fdk_image *out, int timeout_ms);
FDK_API int fdk_clipboard_set_file_list(const char *const *paths, int n_paths);
FDK_API unsigned char *fdk_clipboard_get_file_list(char ***out_paths, int *out_n,
                                           int timeout_ms);

/* ------------------------------------------------------ drag and drop ---
 * Widget-level DnD (D3): a widget can become a drop target for a list
 * of MIME types — fdk_widget_set_drop_mimes arranges that the
 * backend's drop gesture (X11 XDND v5 or wl_data_device) delivers
 * the offered bytes to on_drop(mime, data, len, x, y) when the user
 * releases over it. The same mimes become a drag SOURCE through
 * fdk_drag_start (payload rendered by the provider set through the
 * clipboard-formats API, or the payload pointer given here): the
 * backend runs the gesture and calls on_drag_end(cancelled).
 * The entry accepts text drops; the image widget accepts image/png;
 * a list row can be dragged out (the widget's on_drag_start fills
 * the payload).
 */
typedef void (*fdk_drop_cb)(fdk_widget *w, const char *mime,
                            const unsigned char *data, size_t len,
                            int x, int y);
typedef void (*fdk_drag_end_cb)(fdk_window *win, bool cancelled);

/* IMPLEMENTED (both Linux backends, selftest-covered): the widget-level
 * state (set_drop_mimes) with built-in drops for the standard widgets,
 * the X11 XDND v5 wire protocol (enter/position/status/drop/finished,
 * both sides, verified one-process AND cross-process), and the Wayland
 * wl_data_device drag source + target (the mock-compositor 'dnd'
 * scenario is in the suite). Windows has no drag support yet —
 * fdk_drag_start returns -1 with fdk_last_error() naming the backend
 * there. */
FDK_API void fdk_widget_set_drop_mimes(fdk_widget *w, const char *const *mimes,
                                int n_mimes, fdk_drop_cb on_drop,
                                void *user);

/* The drag-OUT side: mark a widget as a drag source (list rows, a
 * selected text range). A press that drags more than
 * FDK_DRAG_THRESHOLD pixels past a selected range (or any list row)
 * starts an XDND/wl_data_device drag with the payload the callback
 * renders for the given mimes; Ctrl at the drop copies instead of
 * moving (the backend relays the modifier through the action).
 * Without the callback the built-ins apply: an entry/textedit
 * selection drags its text, list rows drag the row's text. */
FDK_API void fdk_widget_set_drag_source(fdk_widget *w, const char *const *mimes,
                                int n_mimes,
                                fdk_clipboard_provider payload,
                                void *user);
FDK_API int fdk_drag_start(fdk_window *win, fdk_widget *source,
                   const char *const *mimes, int n_mimes,
                   fdk_clipboard_provider provider, void *user,
                   fdk_drag_end_cb on_end);

/* the drag actions, as bit flags for what a drag SOURCE may do */
#define FDK_DND_COPY 1u
#define FDK_DND_MOVE 2u
#define FDK_DND_LINK 4u

/* Declare the actions the NEXT drag (fdk_drag_start, or a widget
 * drag source gesture) may perform; preferred is what the target
 * should pick when it accepts several (0 means COPY). Without a
 * call the backend allows COPY only. Wayland negotiates through
 * wl_data_source/offer set_actions + the action events; X11 through
 * the XDND action atoms (the position carries the preferred action,
 * the target's choice is echoed, and an action outside the declared
 * set aborts the drag — never a silent substitution). Windows has no
 * drag support: this call itself succeeds, but fdk_drag_start fails
 * there with fdk_last_error() naming the backend. */
FDK_API int fdk_drag_set_actions(unsigned allowed, unsigned preferred);

/* Give the NEXT drag an image to travel with: Wayland attaches it
 * as the wl_data_device drag icon (a surface with a shm buffer,
 * destroyed when the drag ends). X11 moves a separate preview
 * window with the pointer. Windows lacks drag support. NULL clears a
 * previous preview. The pixels are copied. */
FDK_API int fdk_drag_set_preview(const fdk_image *img);

/* B9 file promises on X11 (the X Direct Save protocol, XdndDirectSave0).
 * fdk_drag_set_filename names the suggested destination basename for the
 * next drag and advertises XdndDirectSave0 alongside the declared mimes;
 * the drag source puts the name in the XdndDirectSave0 property with type
 * text/plain and format 8, and positions with XdndActionDirectSave. When
 * a target accepts and writes a destination file:// URI back into that
 * property, the source saves its payload atomically there (temp file in
 * the destination directory, then rename) and answers S on success, F on
 * a write failure and E on refusal (for example no payload or an invalid
 * URI) with STRING/8 one-byte replies. The suggested name must be a
 * single safe basename: non-empty, at most 255 bytes, no '/' or '\\',
 * no control/NUL bytes and not "." or "..". NULL clears it; an invalid
 * name returns -1 leaving the previous setting unchanged. Wayland has no
 * equivalent of XDS and rejects the call with fdk_last_error() naming
 * the backend (see FDK_CAP_FILE_PROMISES).
 *
 * fdk_drop_set_save_dir selects the application's directory for XDS
 * drops on X11. It must be an existing writable directory; the canonical
 * absolute path is kept and used to resolve the source's basename into a
 * file:// URI written to the source property before requesting the
 * XdndDirectSave0 selection target. Unsafe source names are refused and
 * destination paths are confined to this directory. The target receives
 * S/F/E in the source reply property (STRING, format 8, one byte) and
 * sends XdndFinished (on F it may fall back to application/octet-stream
 * if the source offered it, otherwise the source property is cleared to
 * length zero). NULL clears the directory. Wayland (FDK_CAP_FILE_PROMISES
 * false) rejects the call naming the backend. */
FDK_API int fdk_drag_set_filename(const char *name);
FDK_API int fdk_drop_set_save_dir(const char *path);

/* The action negotiated for the last finished drag: 0 when it was
 * cancelled or rejected, FDK_DND_COPY/MOVE/LINK otherwise. Valid for
 * both sides (the source's dnd end callback and the target's drop
 * handler); call it from there or right after. */
FDK_API unsigned fdk_drag_last_action(void);

/* ------------------------------------------------- primary selection ---
 * The X11 PRIMARY selection / Wayland zwp_primary_selection_v1: the
 * selection users make by SELECTING text and paste with the MIDDLE
 * button. The same provider model as the clipboard. fdk_primary_get
 * mirrors fdk_clipboard_get_text. When the backend has no primary
 * selection support it fails with fdk_last_error() saying so.
 */
/* The MIME types on the clipboard RIGHT NOW, as NUL-separated names
 * ending in a double NUL ("text/plain\0image/png\0\0"). Returns
 * the count, 0 for an empty clipboard, -1 on error (no owner answer
 * in time, or the backend lists no formats). X11 asks the current
 * owner for TARGETS; Wayland lists the data offer it announced. The
 * lazy half of MIME negotiation: apps enumerate first, fetch what
 * they can use with fdk_clipboard_get_format. */
FDK_API int fdk_clipboard_formats(char *buf, size_t cap, int timeout_ms);

/* Abort an in-flight fdk_clipboard_get_format / get_text /
 * get_image / clipboard_formats wait — safe from another thread.
 * The wait returns -1/NULL with fdk_last_error() naming the cancel.
 * It takes effect at the next poll iteration of the waiting thread:
 * pass a finite timeout_ms, an unbounded wait cannot be interrupted
 * before its own deadline. */
FDK_API int fdk_clipboard_cancel(void);

/* B9: hand the clipboard to a clipboard manager (the freedesktop
 * SaveTargets handshake) so the content survives this process's exit.
 * Called automatically by fdk_shutdown on X11 when a manager is
 * running and this process owns the clipboard; explicit for apps
 * that want control. Wayland has no client-side manager: the
 * compositor owns the session's selections (zwp_data_control is not
 * spoken). Returns 0 when a manager took it, -1 when none runs or
 * the handshake timed out. */
FDK_API int fdk_clipboard_offer_manager(int timeout_ms);

FDK_API int fdk_primary_set_text(const char *utf8);
FDK_API int fdk_primary_get_text(char *buf, size_t cap, int timeout_ms);

/* --------------------------------------------------- system integration ---
 * Everything a desktop application expects from its platform, drawn or
 * spoken by FDK itself — no other toolkit. D-Bus (the session bus) is
 * implemented in raw C for the parts of the desktop that are D-Bus
 * (file chooser portal, notifications); the rest are FDK windows. */

typedef struct {
    const char *title;      /* NULL -> "Open" / "Save as" */
    const char *start_dir;  /* NULL -> the current directory */
    /* "Text\t*.txt;*.md\0Images\t*.png;*.jpg\0\0": name, tab, patterns
     * separated by ';', NUL between filters, empty string at the end.
     * NULL -> every file. */
    const char *filters;
    const char *suggested;  /* save dialog: the default file name */
} fdk_dialog_desc;

/* ---- Standard dialogs (src/dialogs.c) ----
 * All are modal transient windows built from real widgets, keyboard
 * driven (Enter = the default button, Escape = cancel), closing through
 * the normal window-close path, drawn identically on X11 and Wayland
 * (the same pattern the file chooser in system.c uses). They block in
 * their own loop until the user decides; no nested event loops.
 *
 * fdk_dialog_message(): an information / question / warning / error
 * box with an OK button (or Yes/No/Cancel for questions — the chosen
 * button index comes back: 0 = Yes/OK, 1 = No, 2 = Cancel, -1 = the
 * window was closed / Escape).
 * fdk_dialog_confirm(): a yes/no question — true only for Yes.
 * fdk_dialog_about(): the classic About box: app name, version,
 * description, a link.
 * fdk_dialog_color(): the colour chooser: an HSV saturation/value
 * square + hue strip + RGB sliders + a hex entry + a live preview;
 * returns the chosen colour (false = cancelled).
 * fdk_dialog_font(): the font chooser: fdk_font_enumerate's list as
 * a sortable table, a preview text with the selected font, size
 * chooser; returns the chosen family (false = cancelled). */
typedef enum {
    FDK_ICON_INFO = 0,
    FDK_ICON_QUESTION,
    FDK_ICON_WARNING,
    FDK_ICON_ERROR,
} fdk_dialog_icon;

FDK_API int fdk_dialog_message(fdk_window *parent, const char *title,
                       const char *text, fdk_dialog_icon icon);
FDK_API bool fdk_dialog_confirm(fdk_window *parent, const char *title,
                        const char *question);
FDK_API bool fdk_dialog_about(fdk_window *parent, const char *app,
                      const char *version, const char *description,
                      const char *link);
FDK_API bool fdk_dialog_color(fdk_window *parent, const char *title,
                      fdk_color initial, fdk_color *out);
FDK_API bool fdk_dialog_font(fdk_window *parent, const char *title,
                     int initial_size, char *family_out, size_t cap,
                     int *size_out);

/* Modal file dialogs: FDK's self-drawn chooser (directory list,
 * places, name entry, filter choice — works with and without a
 * desktop; X11 and Wayland render it identically). Blocks in its own
 * loop until the user decides. The chosen absolute path is copied into
 * out. Returns false on cancel or error (fdk_last_error()).
 *
 * The freedesktop file-chooser portal is NOT used today: talking to it
 * needs the full xdg-desktop-portal request/response protocol over
 * D-Bus (AddMatch + a Request object + a{sv} marshaling) beyond the
 * one-shot client src/notify.c has; until that lands, FDK_FILE_DIALOG
 * is ignored and the self-drawn chooser is always used — stated here
 * plainly so the header claims nothing false. */
FDK_API bool fdk_dialog_open_file(fdk_window *parent, const fdk_dialog_desc *desc,
                          char *out, size_t cap);
FDK_API bool fdk_dialog_save_file(fdk_window *parent, const fdk_dialog_desc *desc,
                          char *out, size_t cap);

/* Non-blocking variants: the dialog runs as a source on a main
 * context (the default when ctx is NULL) while the rest of the app
 * keeps dispatching — no nested loop. The result arrives through
 * on_done on the context's thread, then the dialog window closes.
 * message/confirm deliver the same result code the blocking form
 * returns (confirm: 1 = yes, 0 = no, -1 = dismissed); the file
 * dialogs deliver a heap path the callback OWNS (free it) or NULL
 * for a cancel/dismiss/filter refusal. -1 / false (fdk_last_error())
 * when the dialog could not be created. */
typedef void (*fdk_dialog_done_fn)(int result, void *user);
FDK_API int fdk_dialog_message_async(fdk_window *parent, const char *title,
                             const char *text, fdk_dialog_icon icon,
                             fdk_dialog_done_fn on_done, void *user,
                             fdk_main_context *ctx);
FDK_API int fdk_dialog_confirm_async(fdk_window *parent, const char *title,
                             const char *question,
                             fdk_dialog_done_fn on_done, void *user,
                             fdk_main_context *ctx);
FDK_API bool fdk_dialog_open_file_async(fdk_window *parent,
                              const fdk_dialog_desc *desc,
                              void (*on_path)(char *path, void *user),
                              void *user, fdk_main_context *ctx);
FDK_API bool fdk_dialog_save_file_async(fdk_window *parent,
                              const fdk_dialog_desc *desc,
                              void (*on_path)(char *path, void *user),
                              void *user, fdk_main_context *ctx);

/* A desktop notification: org.freedesktop.Notifications when a daemon
 * owns the name, else a self-drawn toast window for timeout_ms (0: the
 * daemon default, 8 s for a toast; -1: until dismissed). Returns 0 on
 * delivery or fallback, -1 for a malformed or missing bus reply. */
FDK_API int fdk_notify(fdk_window *parent, const char *summary, const char *body,
               int timeout_ms);

/* Hand a URI (or a path) to the desktop's handler — xdg-open, started
 * detached. Returns 0 when it was started, -1 when there is none. */
FDK_API int fdk_open_uri(const char *uri);


/* A system-tray icon: X11's freedesktop tray (XEmbed) or, on Wayland,
 * the StatusNotifierItem D-Bus protocol. The icon canvas is copied.
 * `on_activate` runs on the main thread when the user clicks the icon
 * (an application then shows its menu with fdk_widget_set_popup widgets
 * on a borderless window). NULL when the desktop has no tray. */
typedef struct fdk_tray_icon fdk_tray_icon;
FDK_API fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon, const char *tooltip,
                                    void (*on_activate)(void *user),
                                    void *user);
FDK_API void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon);
FDK_API void fdk_tray_icon_destroy(fdk_tray_icon *tray);

/* ------------------------------------------------------- application widgets
 * Menus, tabs and the multi-line editor the example applications are
 * built from. */

/* How a picture is placed in the rect of an image widget
 * (fdk_widget_image_set_fit). The widget's natural size is the
 * picture's own in every mode, so a container that honours it shows
 * the picture unscaled; the fit decides what happens when the assigned
 * rect differs from the picture (a fixed size, an expanding or
 * cross-axis-filling child, a pane of a split view). */
typedef enum fdk_image_fit {
    FDK_IMAGE_FIT_FILL,       /* stretch to the rect, aspect ratio ignored
                               * (the default) */
    FDK_IMAGE_FIT_CONTAIN,    /* the whole picture inside the rect, aspect
                               * ratio kept, centred */
    FDK_IMAGE_FIT_COVER,      /* the rect covered, aspect ratio kept, centred,
                               * the overflow clipped */
    FDK_IMAGE_FIT_SCALE_DOWN, /* the natural size, or CONTAIN when the
                               * picture is larger than the rect */
    FDK_IMAGE_FIT_CENTER      /* the natural size, centred; clipped when it
                               * is larger than the rect */
} fdk_image_fit;

/* Image widget (FDK_W_IMAGE): shows an image loaded with fdk_image_load.
 * The widget keeps its own copy (fdk_widget_set_image copies; the
 * caller's fdk_image may be freed right after). set_image_scaled(true)
 * stretches it to the widget's assigned rect (the default fit,
 * FDK_IMAGE_FIT_FILL); set_image_scaled(false) shows it at its natural
 * size, centred (FDK_IMAGE_FIT_CENTER). fdk_widget_image_set_fit
 * selects any fit. Returns 0, or -1 on a copy failure, a wrong widget
 * or an unknown fit. */
FDK_API int fdk_widget_set_image(fdk_widget *w, const fdk_image *img);
/* An animated picture: the widget copies it and plays its frames with
 * their durations until the loop count is used up (then it rests on the
 * last frame). Reduced motion shows the first frame only. Passing NULL
 * or fdk_widget_set_image stops the playback. */
FDK_API int fdk_widget_set_anim_image(fdk_widget *w, const fdk_anim_image *a);
FDK_API void fdk_widget_set_image_scaled(fdk_widget *w, bool scaled);
FDK_API int fdk_widget_image_set_fit(fdk_widget *w, fdk_image_fit fit);
FDK_API fdk_image_fit fdk_widget_image_fit(const fdk_widget *w);
FDK_API const fdk_image *fdk_widget_image(const fdk_widget *w);

/* Display widgets of the second batch. Level bar (FDK_W_LEVELBAR): a
 * trough filled to a value of [min, max] (0..1 by default), either
 * continuously or in blocks (fdk_widget_level_set_blocks; a block is
 * lit once the value has reached its end). fdk_widget_set_vertical
 * turns it upright; an inverted bar fills from the other end. */
FDK_API void fdk_widget_level_set_value(fdk_widget *w, double value);
FDK_API double fdk_widget_level_value(const fdk_widget *w);
FDK_API void fdk_widget_level_set_range(fdk_widget *w, double min, double max);
FDK_API void fdk_widget_level_set_blocks(fdk_widget *w, int blocks);
FDK_API int fdk_widget_level_blocks(const fdk_widget *w);
FDK_API void fdk_widget_level_set_inverted(fdk_widget *w, bool inverted);
FDK_API bool fdk_widget_level_inverted(const fdk_widget *w);

/* Seven-segment number (FDK_W_LCD): the value right-aligns into
 * `digits` cells with `decimals` of them after the point (1..16 cells,
 * fewer decimals than cells; 4 and 0 by default); a negative number
 * lights a minus cell. Lit segments take the accent colour over a dark
 * glass; a disabled number is dimmer. set_digits returns 0 or -1. */
FDK_API void fdk_widget_lcd_set_value(fdk_widget *w, double value);
FDK_API double fdk_widget_lcd_value(const fdk_widget *w);
FDK_API int fdk_widget_lcd_set_digits(fdk_widget *w, int digits, int decimals);
FDK_API int fdk_widget_lcd_digits(const fdk_widget *w, int *decimals);

typedef enum {
    FDK_INFOBAR_INFO,     /* an accent edge and an i in a circle */
    FDK_INFOBAR_WARNING,  /* the warning colour, a triangle with ! */
    FDK_INFOBAR_ERROR,    /* the error colour, a circle with an x */
    FDK_INFOBAR_QUESTION, /* an accent edge, a circle with ? */
    FDK_INFOBAR_OTHER     /* a plain edge, no icon */
} fdk_infobar_kind;

/* Info bar (FDK_W_INFOBAR): the message is the widget's text
 * (fdk_widget_set_text; one line, cut with an ellipsis when the
 * buttons leave no room). add_button appends a button and returns its
 * index; choosing one fires the bar's on_menu handler with the
 * button's response. The close box (show_close_button) fires on_close
 * with 0. set_revealed(false) hides the bar; the layout animation of
 * the window moves the other widgets when one is set. */
FDK_API void fdk_widget_infobar_set_kind(fdk_widget *w, fdk_infobar_kind kind);
FDK_API fdk_infobar_kind fdk_widget_infobar_kind(const fdk_widget *w);
FDK_API int fdk_widget_infobar_add_button(fdk_widget *w, const char *label, int response);
FDK_API int fdk_widget_infobar_response(fdk_widget *w, int button);
FDK_API void fdk_widget_infobar_set_show_close_button(fdk_widget *w, bool show);
FDK_API bool fdk_widget_infobar_show_close_button(const fdk_widget *w);
FDK_API void fdk_widget_infobar_set_revealed(fdk_widget *w, bool revealed);
FDK_API bool fdk_widget_infobar_revealed(const fdk_widget *w);

/* Rich text label (FDK_W_RICHTEXT): the text of a label with styles
 * and links from a markup string, a subset of Pango's:
 *   <b> <i> <u> <s>          bold, italic, underline, strikethrough
 *   <big> <small>            20% larger, 17% smaller
 *   <span foreground="#rrggbb" background="#rrggbb">
 *   <a href="uri">           a link (the accent colour, underlined)
 *   &amp; &lt; &gt; &quot; &apos;
 * Bold and italic use the faces of the default font's family when the
 * system has them, otherwise its regular face. Unknown tags and
 * attributes, mismatched closing tags and entities make set_markup
 * fail with -1 and leave the label as it was. fdk_widget_set_text
 * shows plain text without markup. The label wraps at its fixed width
 * when fdk_widget_set_label_wrap is on; fdk_widget_set_label_align
 * places the lines. A link under the pointer takes the hand cursor and
 * a click fires on_menu with the link's index (link_count, link_uri,
 * link_range describe the links); with the keyboard focus, Left and
 * Right move between the links and Enter activates one. */
FDK_API int fdk_widget_richtext_set_markup(fdk_widget *w, const char *markup);
FDK_API int fdk_widget_richtext_link_count(fdk_widget *w);
FDK_API const char *fdk_widget_richtext_link_uri(fdk_widget *w, int index);
FDK_API bool fdk_widget_richtext_link_range(fdk_widget *w, int index, int *start,
                                            int *end);

/* The button family of the second batch. Toggle button
 * (FDK_W_TOGGLE): a click or Enter/Space with the keyboard focus
 * turns it on and off (fdk_widget_checked) and fires on_change, as
 * fdk_widget_set_checked does.
 *
 * Menu button (FDK_W_MENUBUTTON): a button with an arrow that opens a
 * popup menu under itself; items are added with
 * fdk_widget_menu_button_add (the item's index, or -1). Choosing one
 * fires the button's on_menu with the index. Split button
 * (FDK_W_SPLITBUTTON): its label part fires on_click and its arrow
 * part opens the menu (fdk_widget_split_button_add; choosing an item
 * fires on_menu with its index).
 *
 * Button box (FDK_W_BUTTONBOX): a container of buttons;
 * fdk_widget_button_box_add appends one with a response and returns
 * its index. Choosing a button fires the box's on_menu with the
 * response. fdk_widget_set_label_align places the row: START (the
 * default), CENTER, END, or FILL (the buttons share the width);
 * fdk_widget_set_vertical stacks them.
 *
 * Picker buttons: a click opens the modal dialog, and a choice fires
 * on_change (the dialog blocks in its own loop, as the dialogs do).
 * Colour button (FDK_W_COLORBUTTON): a swatch and "#rrggbb";
 * set_color/color. Font button (FDK_W_FONTBUTTON): the family and the
 * size; set_font/font. File button (FDK_W_FILEBUTTON): the file's
 * name; set_path/path, set_filters (an fdk_dialog_desc's filters) and
 * set_save (a save dialog with the current name suggested). The
 * dialog's title is the widget's text unless set_title replaces it. */
FDK_API int fdk_widget_menu_button_add(fdk_widget *w, const char *label);
FDK_API int fdk_widget_split_button_add(fdk_widget *w, const char *label);
FDK_API int fdk_widget_button_box_add(fdk_widget *w, const char *label, int response);
FDK_API void fdk_widget_color_button_set_color(fdk_widget *w, fdk_color color);
FDK_API fdk_color fdk_widget_color_button_color(const fdk_widget *w);
FDK_API void fdk_widget_font_button_set_font(fdk_widget *w, const char *family, int size);
FDK_API bool fdk_widget_font_button_font(const fdk_widget *w, char *family,
                                         size_t cap, int *size);
FDK_API void fdk_widget_file_button_set_path(fdk_widget *w, const char *path);
FDK_API const char *fdk_widget_file_button_path(const fdk_widget *w);
FDK_API void fdk_widget_file_button_set_filters(fdk_widget *w, const char *filters);
FDK_API void fdk_widget_file_button_set_save(fdk_widget *w, bool save);
FDK_API void fdk_widget_picker_set_title(fdk_widget *w, const char *title);

/* Menu bar: a horizontal bar of menus. fdk_widget_menu_add(bar, "File")
 * adds one and returns it; fdk_widget_menu_item(menu, "&Open…", "Ctrl+O")
 * appends an item and returns its index; choosing one fires the menu's
 * on_menu handler (fdk_widget_handlers) with that index. Call
 * fdk_widget_dispatch for key events to activate shortcuts. */
FDK_API fdk_widget *fdk_widget_menu_add(fdk_widget *bar, const char *title);

/* Menu item variants: separators draw a rule and never fire; check
 * items toggle (on_menu still fires); radio items uncheck their run;
 * submenu items attach a nested menu widget created with
 * fdk_widget_menu_add on the same bar (or standalone). All append and
 * return the item index, -1 on error (fdk_last_error()). '&' in a
 * label marks the mnemonic: Alt+letter jumps there when the menu is
 * open, and a plain letter press activates it. */
FDK_API int fdk_widget_menu_item(fdk_widget *menu, const char *label, const char *shortcut);
FDK_API int fdk_widget_menu_item_check(fdk_widget *menu, const char *label,
                               const char *shortcut, bool checked);
FDK_API int fdk_widget_menu_item_radio(fdk_widget *menu, const char *label,
                               const char *shortcut);
FDK_API int fdk_widget_menu_item_separator(fdk_widget *menu);
FDK_API int fdk_widget_menu_item_submenu(fdk_widget *menu, const char *label,
                                 fdk_widget *submenu);
/* check state of a check/radio item; set_checked toggles or (radio)
 * checks it and unchecks its run */
FDK_API bool fdk_widget_menu_item_checked(fdk_widget *menu, int index);
FDK_API void fdk_widget_menu_item_set_checked(fdk_widget *menu, int index, bool checked);

/* A standalone context menu: create it on a window, add items with the
 * fdk_widget_menu_item* calls, then fdk_menu_context() pops it up at a
 * position (clamp to the window); on_menu fires from the widget loop
 * like a bar menu. Returns the popup widget or NULL on error. */
FDK_API fdk_widget *fdk_menu_create(fdk_window *win);
FDK_API fdk_widget *fdk_menu_context(fdk_window *win, int x, int y,
                             fdk_widget *menu);
/* The popup showing a menu's items, or NULL while the menu is closed
 * (its rect is the popup's; a row's height is its height over the
 * number of items). */
FDK_API fdk_widget *fdk_widget_menu_popup(fdk_widget *menu);

/* Tabs: one row of tabs (fdk_widget_tabs_add), the selected tab is
 * highlighted; choosing one fires on_menu with its index; a tab's close
 * box (when closable) fires on_close with the index. */
FDK_API int fdk_widget_tabs_add(fdk_widget *tabs, const char *label, bool closable);
/* Replace the copied label, retaining page, order and close policy. */
FDK_API bool fdk_widget_tabs_rename(fdk_widget *tabs, int index, const char *label);
FDK_API void fdk_widget_tabs_select(fdk_widget *tabs, int index);
FDK_API void fdk_widget_tabs_remove(fdk_widget *tabs, int index);
FDK_API int fdk_widget_tabs_selected(const fdk_widget *tabs);
/* Which widget a tab's page is: shown while its tab is selected. */
FDK_API void fdk_widget_tabs_set_page(fdk_widget *tabs, int index, fdk_widget *page);

/* Multi-line editor (FDK_W_TEXTEDIT): plain UTF-8 text in w->text with
 * '\n' line breaks, optional soft wrap (on by default), caret, selection
 * (Shift + arrows, Ctrl+A), typing, clipboard cut/copy/paste (Ctrl+X,
 * Ctrl+C, Ctrl+V), undo/redo (Ctrl+Z, Ctrl+Y) and wheel scrolling. */
/* The document as one NUL-terminated UTF-8 string (a copy is NOT
 * made: it points into the editor; valid until the next edit). NULL
 * when the widget is not a textedit. */
FDK_API const char *fdk_widget_textedit_text(fdk_widget *edit);
FDK_API void fdk_widget_textedit_set_wrap(fdk_widget *edit, bool wrap);
/* Clamp offsets to UTF-8 boundaries. Negative end selects through EOF.
 * selection returns true for a nonempty range and writes sorted offsets.
 * Replacement is a single undoable edit and copies the input string. */
FDK_API bool fdk_widget_textedit_selection(const fdk_widget *edit, int *start, int *end);
FDK_API bool fdk_widget_textedit_replace_selection(fdk_widget *edit, const char *utf8);
FDK_API void fdk_widget_textedit_select(fdk_widget *edit, int start_byte, int end_byte);
FDK_API void fdk_widget_textedit_caret(fdk_widget *edit, int *byte_pos, int *line, int *column);
/* whether the text changed since the last save mark */
FDK_API void fdk_widget_textedit_set_modified(fdk_widget *edit, bool modified);
FDK_API bool fdk_widget_textedit_modified(const fdk_widget *edit);

/* The editor commands of the second batch. undo/redo run the
 * editor's own stacks (the same steps Ctrl+Z and Ctrl+Y take) and
 * return false when there is nothing to undo or redo; can_undo and
 * can_redo tell without changing anything.
 *
 * Line numbers: set_line_numbers draws a gutter with the logical
 * line numbers at the left of the text (the wrapped parts of a line
 * share its number); the text area narrows by the gutter.
 *
 * find searches the byte range from `from` for `needle` and returns
 * the match's start (end receives the byte after it); with `wrap` the
 * search continues from the start of the text. replace_range replaces
 * a byte range with one undoable edit (the caret lands after the new
 * text); replace_all replaces every match of a needle, as one undo
 * step, and returns how many (0 when the needle is empty or absent).
 *
 * Marks: 64 named positions (ids 1..64) that edits keep in place: a
 * mark before an edit stays, one inside a replaced or deleted range
 * moves to its start, one at the end of a replaced range stays after
 * the replacement and one after it moves with the text. mark_set
 * returns false for a bad id or offset; mark reads a mark's byte (-1
 * when it was never set). Loading a text and undoing clamp the marks
 * to its length. */
FDK_API bool fdk_widget_textedit_undo(fdk_widget *edit);
FDK_API bool fdk_widget_textedit_redo(fdk_widget *edit);
FDK_API bool fdk_widget_textedit_can_undo(const fdk_widget *edit);
FDK_API bool fdk_widget_textedit_can_redo(const fdk_widget *edit);
FDK_API void fdk_widget_textedit_set_line_numbers(fdk_widget *edit, bool on);
FDK_API bool fdk_widget_textedit_line_numbers(const fdk_widget *edit);
FDK_API int fdk_widget_textedit_find(const fdk_widget *edit, const char *needle, int from,
                                     int *end, bool wrap);
FDK_API bool fdk_widget_textedit_replace_range(fdk_widget *edit, int start, int end,
                                               const char *utf8);
FDK_API int fdk_widget_textedit_replace_all(fdk_widget *edit, const char *needle,
                                            const char *replacement);
FDK_API bool fdk_widget_textedit_mark_set(fdk_widget *edit, int id, int byte);
FDK_API int fdk_widget_textedit_mark(const fdk_widget *edit, int id);

#ifdef __cplusplus
}
#endif

/* ------------------------------------------------------- path operations ---
 * Measurement, intersections, hit tests and boolean operations work on
 * the path's flattened geometry (the same flattening the fill uses), so
 * the answers agree with what the canvas draws. A point on the outline
 * counts as inside. */
typedef struct { double x, y; } fdk_point;

/* The total length of the flattened subpaths in user units (a closed
 * subpath includes its closing edge; 0 for an empty path). */
FDK_API double fdk_path_length(const fdk_path *path);
/* The point at `distance` along the flattened path (the subpaths in
 * order; past the end the last point) and the direction of the segment
 * there, in radians. False for an empty path or a bad argument. */
FDK_API bool fdk_path_point_at(const fdk_path *path, double distance, double *x,
                               double *y, double *angle);
/* The bounding box of the flattened geometry: unlike fdk_path_bounds
 * the curve control points are not included, so this is the true extent
 * of the ink. */
FDK_API bool fdk_path_bounds_exact(const fdk_path *path, double *x, double *y,
                                   double *w, double *h);
FDK_API bool fdk_path_hit_test(const fdk_path *path, fdk_fill_rule rule,
                               double x, double y);
/* the point is on the stroke of `path` (its width, joins, caps and
 * dashes as given) */
FDK_API bool fdk_path_stroke_hit_test(const fdk_path *path,
                                      const fdk_stroke_style *style,
                                      double x, double y);
/* The crossings of the flattened geometries of two paths, each once,
 * into out (at most max). Returns the number of crossings, or the
 * number there would be with max = 0; -1 on a bad argument. Collinear
 * overlaps give the shared endpoint only. */
FDK_API int fdk_path_intersect(const fdk_path *a, const fdk_path *b,
                               fdk_point *out, int max);

typedef enum {
    FDK_PATH_UNION,
    FDK_PATH_INTERSECTION,
    FDK_PATH_DIFFERENCE, /* a without b */
    FDK_PATH_XOR
} fdk_path_op;

/* The boolean combination of two filled paths (both under `rule`),
 * appended to `out` as closed polygonal contours: the curves are
 * flattened first, so the result is exact for polygons and within the
 * flattening tolerance elsewhere. Self-intersecting and overlapping
 * inputs follow the fill rule. False (fdk_last_error()) on a bad
 * argument or when the inputs have more than 65536 flattened segments
 * each; `out` is then unchanged. */
FDK_API bool fdk_path_boolean(fdk_path_op op, const fdk_path *a, const fdk_path *b,
                              fdk_fill_rule rule, fdk_path *out);

/* A one-device-pixel stroke whatever the canvas transform: the path is
 * mapped to device space and stroked there (joins miter, caps butt), so
 * the line never thickens under a scaled canvas. Clipped and
 * damage-tracked like every primitive. */
FDK_API void fdk_canvas_stroke_path_cosmetic(fdk_canvas *cv, const fdk_path *path,
                                             fdk_color color);

/* ------------------------------------------------------------ regions ---
 * A region is a set of pixels held as horizontal rectangles that do not
 * overlap; the operations return another such set (like X11 regions).
 * Coordinates are integers; a rectangle with w or h <= 0 is empty. */
typedef struct fdk_region fdk_region;
FDK_API fdk_region *fdk_region_create(int x, int y, int w, int h);
FDK_API fdk_region *fdk_region_create_empty(void);
FDK_API void fdk_region_destroy(fdk_region *region);
FDK_API bool fdk_region_union_rect(fdk_region *region, int x, int y, int w, int h);
FDK_API bool fdk_region_intersect_rect(fdk_region *region, int x, int y, int w, int h);
FDK_API bool fdk_region_subtract_rect(fdk_region *region, int x, int y, int w, int h);
/* dst = dst OP src (the operations return false only on a bad argument
 * or allocation failure; dst is then unchanged) */
FDK_API bool fdk_region_union(fdk_region *dst, const fdk_region *src);
FDK_API bool fdk_region_intersect(fdk_region *dst, const fdk_region *src);
FDK_API bool fdk_region_subtract(fdk_region *dst, const fdk_region *src);
FDK_API bool fdk_region_xor(fdk_region *dst, const fdk_region *src);
FDK_API void fdk_region_translate(fdk_region *region, int dx, int dy);
FDK_API bool fdk_region_contains_point(const fdk_region *region, int x, int y);
FDK_API bool fdk_region_is_empty(const fdk_region *region);
/* the rectangles, in y then x order */
FDK_API int fdk_region_rect_count(const fdk_region *region);
FDK_API int fdk_region_rect(const fdk_region *region, int index, int *x, int *y,
                            int *w, int *h);
FDK_API void fdk_region_bounds(const fdk_region *region, int *x, int *y,
                               int *w, int *h);
FDK_API bool fdk_region_equal(const fdk_region *a, const fdk_region *b);

/* ----------------------------------------------------- raster operations ---
 * Bitwise combinations of 32-bit pixels (Win32's raster operations) for
 * copying a rectangle of one canvas onto another; the blend state and
 * the opacity do not apply, the destination's clip does. The canvases
 * may be the same (the rectangles may overlap). */
typedef enum {
    FDK_ROP_COPY,        /* dst = src */
    FDK_ROP_AND,         /* dst = dst & src */
    FDK_ROP_OR,          /* dst = dst | src */
    FDK_ROP_XOR,         /* dst = dst ^ src */
    FDK_ROP_NOT_AND,     /* dst = ~(dst & src) */
    FDK_ROP_NOT_OR,      /* dst = ~(dst | src) */
    FDK_ROP_NOT_XOR,     /* dst = ~(dst ^ src) */
    FDK_ROP_NOT_COPY,    /* dst = ~src */
    FDK_ROP_COPY_INVERTED /* dst = ~dst */
} fdk_raster_op;
FDK_API bool fdk_canvas_blit(fdk_canvas *dst, const fdk_canvas *src, int sx, int sy,
                             int w, int h, int dx, int dy, fdk_raster_op op);

/* ------------------------------------------------------------- patterns ---
 * A fill source: a colour, a gradient of any number of stops, or an
 * image. fdk_canvas_fill_path_pattern and fdk_canvas_fill_rect_pattern
 * paint with one: the coverage of the path comes from the path engine
 * (the same anti-aliasing as a colour fill) and every covered pixel
 * takes the pattern's colour at its centre. Gradient stops are
 * interpolated in premultiplied linear sRGB like fdk_canvas_gradient's;
 * an image is sampled nearest (one pixel per pattern unit).
 *
 * The pattern's matrix maps pattern space to user space (the identity
 * by default): a linear gradient runs from (x0, y0) to (x1, y1) of the
 * pattern space, a radial one between the two circles, an image's pixel
 * (0, 0) covers the unit square at the origin. Beyond 0..1 (or the
 * image) the extend decides: nothing, repeat, mirror, or the edge. */
typedef enum {
    FDK_PATTERN_EXTEND_NONE,
    FDK_PATTERN_EXTEND_REPEAT,
    FDK_PATTERN_EXTEND_REFLECT,
    FDK_PATTERN_EXTEND_PAD
} fdk_pattern_extend;
typedef struct {
    double offset; /* 0..1, never decreasing */
    fdk_color color;
} fdk_pattern_stop;
typedef struct fdk_pattern fdk_pattern;
FDK_API fdk_pattern *fdk_pattern_create_solid(fdk_color color);
/* NULL (fdk_last_error()) for fewer than two stops or offsets out of
 * order; the stops are copied. */
FDK_API fdk_pattern *fdk_pattern_create_linear(double x0, double y0, double x1,
                                               double y1, const fdk_pattern_stop *stops,
                                               int n_stops, fdk_pattern_extend extend);
FDK_API fdk_pattern *fdk_pattern_create_radial(double cx0, double cy0, double r0,
                                               double cx1, double cy1, double r1,
                                               const fdk_pattern_stop *stops,
                                               int n_stops, fdk_pattern_extend extend);
/* a copy of the pixels is kept; the image may go */
FDK_API fdk_pattern *fdk_pattern_create_image(const fdk_image *image,
                                              fdk_pattern_extend extend);
FDK_API void fdk_pattern_destroy(fdk_pattern *pattern);
FDK_API bool fdk_pattern_set_matrix(fdk_pattern *pattern, fdk_matrix m);
FDK_API fdk_matrix fdk_pattern_get_matrix(const fdk_pattern *pattern);
FDK_API bool fdk_canvas_fill_path_pattern(fdk_canvas *cv, const fdk_path *path,
                                          fdk_fill_rule rule, const fdk_pattern *pattern);
FDK_API bool fdk_canvas_fill_rect_pattern(fdk_canvas *cv, int x, int y, int w, int h,
                                          const fdk_pattern *pattern);

/* -------------------------------------------------------- text outlines ---
 * Glyph outlines as paths (un-hinted: the outline as stored, without
 * grid fitting or subpixel placement), in the font's pixel size with y
 * growing down and the baseline at y = 0. The glyph of a code point is
 * the font's own (the .notdef outline when it has none); text advances
 * by the font's advances without shaping — for shaped text shape first
 * and place the glyphs yourself. */
FDK_API bool fdk_font_glyph_path(const fdk_font *font, uint32_t codepoint,
                                 fdk_path *out);
/* the glyphs of the text with their advances, the baseline through
 * (x, y), appended to out */
FDK_API bool fdk_canvas_text_path(const fdk_font *font, const char *utf8, int len,
                                  double x, double y, fdk_path *out);

/* ---------------------------------------------------- projective maps ---
 * A 3x3 projective map (row-major; the last row makes straight lines
 * stay straight while parallel lines may meet):
 *
 *     x' = (m0 x + m1 y + m2) / (m6 x + m7 y + m8)
 *     y' = (m3 x + m4 y + m5) / (m6 x + m7 y + m8)
 *
 * fdk_canvas_draw_image_projective draws an image through one (a
 * perspective view of a plane); fdk_path_transform_projective maps a
 * path through one by flattening its curves. The canvas transform
 * itself stays affine: it applies to the result as to every primitive.
 */
typedef struct { double m[9]; } fdk_matrix3;
FDK_API fdk_matrix3 fdk_matrix3_identity(void);
/* the product a*b: the result applies b first, then a */
FDK_API fdk_matrix3 fdk_matrix3_multiply(fdk_matrix3 a, fdk_matrix3 b);
FDK_API fdk_matrix3 fdk_matrix3_from_affine(fdk_matrix a);
FDK_API double fdk_matrix3_determinant(fdk_matrix3 m);
FDK_API bool fdk_matrix3_invert(fdk_matrix3 m, fdk_matrix3 *out);
/* the point is divided by w; false (and the point unchanged) when it
 * maps to infinity */
FDK_API bool fdk_matrix3_transform_point(fdk_matrix3 m, double *x, double *y);
/* The map that carries the unit square's corners (0,0), (1,0), (1,1),
 * (0,1) to dst in that order. False for a degenerate quad. */
FDK_API bool fdk_matrix3_from_quad(const double dst[8], fdk_matrix3 *out);
FDK_API bool fdk_path_transform_projective(fdk_path *path, fdk_matrix3 m);
/* The image's corners (0,0), (w,0), (w,h), (0,h) in image pixels land
 * where the map puts them (in user space); every destination pixel
 * takes the bilinear sample of the image point its centre maps back
 * to. Clipped like every primitive, drawn under the canvas's blend
 * state and opacity; the edges are not anti-aliased. False on a
 * singular map. */
FDK_API bool fdk_canvas_draw_image_projective(fdk_canvas *cv, const fdk_image *img,
                                              fdk_matrix3 m);

/* ------------------------------------------------------ recording and replay ---
 * A record holds the drawing commands a canvas received — shapes, paths
 * with their stroke styles, images, text, the transform, the clip and
 * the compositing state — in order, and fdk_canvas_replay draws them
 * again on a canvas (the same or another) through the public
 * primitives, under that canvas's own transform. Paths, dash arrays,
 * images and text are copied; a font is borrowed and must outlive the
 * record. A canvas records while a record is attached; a replay never
 * records. Not recorded: paragraphs, SVG, projective images, pattern
 * fills and the shape helpers that draw through paths under a transform
 * (rounded rectangles, discs and rings record as the paths they
 * become).
 */
typedef struct fdk_record fdk_record;
FDK_API fdk_record *fdk_record_create(void);
FDK_API void fdk_record_destroy(fdk_record *record);
FDK_API void fdk_record_clear(fdk_record *record);
FDK_API int fdk_record_count(const fdk_record *record);
/* record every primitive the canvas receives into `record` (appending);
 * NULL detaches. */
FDK_API bool fdk_canvas_attach_record(fdk_canvas *cv, fdk_record *record);
FDK_API void fdk_canvas_detach_record(fdk_canvas *cv);
FDK_API bool fdk_canvas_replay(fdk_canvas *cv, const fdk_record *record);

/* --------------------------------------------------------------- vector export ---
 * A record as an SVG 1.1 document that other programs draw as FDK drew
 * the record: the shapes and paths with their stroke styles, gradients,
 * images (embedded as PNG data), text (the font's family, style and
 * weight, its pixel height and the baseline), the transform, the clip,
 * masks, layers with their opacity and blend mode. The opacity and the
 * blend mode of the canvas are per paint (fill-opacity, stroke-opacity,
 * mix-blend-mode). `width` and `height` are the size of the canvas the
 * record was drawn on (the viewBox); the document asks for linear sRGB
 * colour interpolation, the space FDK interpolates and composites in (a
 * renderer without the property draws gradients in sRGB). Differences
 * SVG cannot express: FDK interpolates gradient stops in premultiplied
 * linear sRGB, so stops that differ in colour and alpha interpolate
 * differently; a Porter-Duff blend mode (clear, copy, in, out, atop,
 * xor) has
 * no SVG equivalent and is named in a data-fdk-blend attribute while
 * the element blends normally; a shadow is a Gaussian filter of the
 * standard deviation sqrt(r^2 + r) for FDK's box blur of radius r; a
 * clear, which ignores the clip and the transform, ends every open
 * group and opens them again after it.
 */
/* The document as a NUL-terminated string malloc'd for the caller
 * (free it); NULL and fdk_last_error() on failure. */
FDK_API char *fdk_record_to_svg(const fdk_record *record, int width, int height);
/* The document written to a file. */
FDK_API bool fdk_record_export_svg(const fdk_record *record, int width, int height, const char *path);

#endif /* FDK_H */
