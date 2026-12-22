# FDK ABI design

This document is the design record the Phase 1 roadmap item asks for:
*write an ABI design document before implementing: opaque types, versioned
structs.* It describes the rules the existing public interface already
follows, the rules new API must follow, and the exact mechanisms available
when a contract has to change. It is normative for everything declared in
`include/fdk/`.

The goals, in order:

1. An application compiled against one FDK 0.x release keeps running
   against a later 0.x shared library without recompiling, wherever the
   roadmap marks the API stable.
2. Bindings stay trivial: the whole surface is plain C17, no runtime
   type introspection required to call it.
3. Changes are visible in the headers by inspection — a reviewer can
   tell, reading a declaration, whether it may change.

## 1. Object model

Every FDK object falls in exactly one of three classes. The class decides
what may change between releases.

### 1.1 Opaque types

`fdk_window`, `fdk_canvas`, `fdk_font`, `fdk_image`, `fdk_widget`,
`fdk_theme_file` handles and every `fdk_*_create` result are opaque:
`typedef struct fdk_window fdk_window;` — the definition lives in the
library (`src/`), never in an installed header.

Rules for opaque types:

- Size, fields and layout are private. The library may add fields at any
  time; the ABI cost is zero because callers never allocate or copy the
  struct themselves.
- Callers hold pointers, pass them back and destroy them with the
  matching `fdk_*_destroy` / `fdk_*_close`. Only the library allocates.
- Functions taking a `const` pointer of an opaque type never mutate it
  and never invalidate other pointers held by the caller.
- Lifetime: destroying an object invalidates pointers to it and, where
  documented, to owned subobjects (a destroyed window invalidates its
  canvas pointer; `fdk_window_canvas` must be fetched again after a
  resize event).

### 1.2 Versioned descriptor structs

Structs the caller allocates on its side are the input contracts of the
API: `fdk_window_desc`, `fdk_custom_hooks`, `fdk_widget_handlers`,
`fdk_layout_manager` (below). These obey:

- **Prefix rule**: the first member is always `unsigned abi_version;`
  for structs that may grow. The caller zeroes the struct, sets
  `abi_version` to the value of the documented macro (or leaves the
  recommended-designated-initializer pattern to do it), and the library
  reads only fields it knows. When a version macro is absent from an
  old binary's compile-time header, the library still honours the old
  field set. New fields may only be appended at the end.
- **Copy-in semantics**: the library copies what it needs during the
  call. `fdk_widget_set_custom(w, &hooks, user)` copies the whole
  `fdk_custom_hooks` value; the caller's struct may go out of scope
  after the call. The `void *user` pointers are the exception — they are
  borrowed for the object's lifetime (the existing header documents
  this for `set_custom` and `set_handlers`).
- **No function pointers inside data structs** except the documented
  callback vtables (`*_hooks`, `*_manager`), whose member order is
  append-only for the same `abi_version` discipline.

Where a descriptor today still lacks an `abi_version` (the historical
`fdk_window_desc`, `fdk_a11y_node`, `fdk_theme`), the extension rule is
**append-only**: a release may add fields only at the tail, and a
caller that compiled with an older header passes a shorter struct than
the library might read. For those historical structs the library
therefore reads new tail fields only when their default (zero) value
signals absence — the same discipline as versioning, expressed by
value instead of by a version word. `fdk_window_desc` grew this way
(`min_width` … `csd` after the original four fields). `fdk_a11y_node`
is an output struct the library fills entirely, so it needs no
version word; its growth is tail-only and the caller's buffer must be
the size from its own header, which the library never writes past
because output structs are filled by the library compiled from the
same headers the application will recompile with. Recompiling on
upgrade is required for output structs; the 1.0 ABI freeze makes their
layouts permanent.

### 1.3 Plain value structs

`fdk_color` (uint32), `fdk_output`, `fdk_rect`, `fdk_font_info`,
`fdk_event`, point/size pairs: immutable value semantics, passed and
returned by value, no version word ever. They may not grow. A larger
event contract requires a new struct name (`fdk_event_v2`) plus a new
entry point, never an edit of `fdk_event` itself. `fdk_event`'s union
is exactly this: the contract is frozen at 1.0, additions arrive as
documented new members of the *enum* plus union arm, which is ABI-safe
because the union's size is that of its largest current member and a
new arm may only fit if it does not change that size — any bigger
payload gets a pointer to a side struct.

## 2. Enumerations

- Values are append-only. `fdk_widget_type`, `fdk_cursor`, `fdk_key`,
  `fdk_event_type` gain members only at the end of their range; the
  numeric value of an existing member never changes and removed
  members never have their numbers reused.
- `*_COUNT` sentinels exist precisely so new members can be appended;
  code that switches on an enum must have a default arm (the widget
  switch already does).
- Flags (`FDK_MOD_*`, `FDK_SUBPIXEL_*`) occupy documented bit ranges;
  new flags take free bits inside the range, never bits outside it.

## 3. Function contracts

- Every function returning a pointer returns NULL on failure and sets
  `fdk_last_error()`; integer returns use 0/-1 (or a count ≥ 0) exactly
  as the header documents. This convention is already uniform and is
  binding on all new API.
- String returns are borrowed unless a comment says otherwise
  (`fdk_widget_entry_selected_text` documents its borrow window).
  UTF-8 everywhere, no encoding parameters.
- Allocation: the library allocates through its own allocator. It
  never frees memory the caller allocated (widgets own their text; a
  `set` copies in) and never retains a caller pointer unless the
  header says *borrowed*.
- Callback order, reentrancy and thread affinity must be written in
  the header comment wherever they are constrained. Today's rule:
  every callback fires on the main thread from `fdk_wait_event` /
  `fdk_async_poll` (threaded builds deliver posted callbacks exactly
  there — the model regression asserts it).

## 4. Symbol visibility

- The entire public API is declared `FDK_API` in the installed headers
  and exported from `libfdk.so`. Everything else — every `fdk__w_*`,
  `fdk__*` internal, every file in `src/` — is private linkage; the
  shared library exports one `FDK` symbol set and the `.pc` file is
  the discovery mechanism (`docs/api-reference.md` is generated from
  the installed headers only).
- The SONAME discipline in the Makefile install target
  (`libfdk.so.$(FDK_MAJOR)` …) is the mechanical half of the promise:
  0.x may break ABI within a major, 1.0 freezes it, 2.x is a new
  major. Distro packaging reads the SONAME, applications record it.

## 5. The layout-manager interface (the worked example)

The Phase 1 layout manager interface applies all of the above:

```c
typedef struct fdk_layout_manager fdk_layout_manager;   /* opaque */

typedef struct {
    /* measure the container's content: natural size */
    void (*measure)(fdk_widget *owner, const fdk_theme *t,
                    int *width, int *height, void *user);
    /* assign children inside the assigned rectangle */
    void (*assign)(fdk_widget *owner, int inner_x, int inner_y,
                   int inner_w, int inner_h, void *user);
    /* optional: name for diagnostics */
    const char *(*name)(void *user);
} fdk_layout_vtable;

FDK_API fdk_layout_manager *fdk_layout_custom_new(const fdk_layout_vtable *vt,
                                                  void *user);
FDK_API void fdk_layout_manager_unref(fdk_layout_manager *m);
FDK_API int fdk_widget_set_layout_manager(fdk_widget *container, fdk_layout_manager *m);
```

What makes this ABI-safe under this document:

- The handle is opaque; the vtable is the only public shape.
- The vtable follows the append-only rule: new hooks are appended;
  `fdk_layout_custom_new` copies the vtable value, so a caller
  compiled with an older header (fewer tail members) passes a shorter
  struct — therefore the library reads vtable members beyond what the
  caller's header declared as **absent when the copy pattern zeroes
  them**. `fdk_layout_custom_new` documents the size the caller must
  pass: `sizeof(fdk_layout_vtable)` from the caller's own header. The
  library consults a documented `abi_version` word at the head of the
  vtable before reading any tail member. Callers using designated
  initializers get this right by construction.
- All hooks receive plain scalars, borrowed pointers and the caller's
  `void *user`; nothing the library owns escapes through the boundary.
- Hook reentrancy rule: hooks fire only during a layout pass (from
  `fdk_widget_frame` or a setter that triggers relayout), on the main
  thread. A hook must not destroy widgets or change the tree; it may
  call `fdk_widget_rect` (the pre-layout rectangle) and the public
  measure helpers.

## 6. The object system (Phase 1)

The object system (`fdk_object`, `fdk_type_register`, signals, weak
handles — see include/fdk/fdk.h) adds three ABI classes of its own.

### 6.1 The frozen instance header

`fdk_object` is a public struct with exactly one member, the class
pointer:

```c
typedef struct fdk_object {
    const struct fdk_object_class *_class;   /* internal */
} fdk_object;
```

Subclasses embed it **by value as their first member** and register
`instance_size = sizeof(struct theirs)`. This is a plain value struct
(§1.3) with the strongest freeze in the toolkit: the member set may
never grow, shrink or reorder, because every subclass struct in every
application compiles its own copy of the layout. The private
per-instance state (reference count, connections, weak list, data)
lives in a separate area the library appends after the subclass's
own fields inside the same allocation — derived by a private offset
computation, never through a public field. `fdk_object_class`, the
root class header, is frozen the same way.

### 6.2 Class allocation layout

A class allocation is one block: the root header, then each type's
own class members along the inheritance chain, then the resolved
interface vtables at the tail:

```
[fdk_object_class][Counter's members][LoudCounter's members][vtables...]
```

Consequences:

- `fdk_object_class_data(obj, T)` returns the pointer to T's own
  members — the struct a subclass declares in `class_size`, without
  embedded headers. Cast it to that struct.
- Interfaces always resolve at the tail so the member chain stays
  contiguous; the most-derived type that lists an interface wins its
  vtable slot (a re-listed interface overrides, an unlisted one
  inherits).
- `fdk_type_info` is a versioned descriptor struct (§1.2): the first
  member is `abi_version`, tail members may be appended by the
  library, and the library **copies everything** — the name and the
  `implements` array included, because callers pass compound
  literals that live on their stack.

### 6.3 Registration and lifetime contracts

- Type ids are runtime values, stable for the process lifetime, and
  never reused. `FDK_TYPE_OBJECT` is the pre-registered root.
- Registering an already-registered name returns the existing id
  (the static-initializer pattern); a second descriptor under the
  same name is an application bug, not a second type.
- The destruction order (notifications, parent/children, weak
  handles, finalize chain) is a documented public contract in
  fdk.h — see `fdk_object_unref`. Changing that order is a breaking
  change under §7 below.
- Signals: per-object connection ids are `uint64_t` and never reused;
  the detail syntax is GTK's (`"changed::level"`).

### 6.4 Values, properties and bindings

`fdk_value` is a plain value struct (§1.3) with a union inside —
copying it by assignment while it holds a string or an object
duplicates the owned pointer, so the copy/ clear pair is the only
supported way to move one. Its member set is frozen: a new value
type (a variant enum member plus a union arm) is a breaking change
under §7, because applications initialize values with designated
initializers against this exact layout.

`fdk_property_info` is a versioned descriptor (§1.2) like
`fdk_type_info`: the library copies everything it references — the
name, the doc and the default value including its string or object.
Properties are installed on a type before its first instance (the
per-instance storage is sized at creation); the canonical index
order is root type first, install order within a type, and it never
changes once an instance exists. The `"notify::name"` signal rides
on the detail rule of §6.3's signal layer — no second emission path
exists. Bindings are plain fdk_objects: they hold no endpoint
references, only destroy notifications and signal connections, so
endpoint death and unbind are the same code path.

## 7. What changes require a new major

- Renaming or removing any `FDK_API` symbol or enum member.
- Changing the meaning, ownership or thread affinity of any parameter.
- Editing the field set of a non-appendable value struct (`fdk_event`,
  `fdk_theme`, `fdk_a11y_node` once 1.0 freezes them).
- Touching the frozen `fdk_object` / `fdk_object_class` headers
  (§6.1) or the documented destruction order (§6.3).
- A different allocator or a changed error convention.

Everything else — appending enum members, appending tail fields with
zero-default signalling, new symbols, new opaque types — is a minor
version. The 1.0 review (Phase 10) walks this list against the real
headers before freezing.
