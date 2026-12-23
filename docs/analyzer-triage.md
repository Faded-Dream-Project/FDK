# GCC -fanalyzer triage — 22 December 2026 sweep (gcc 14.2, -O2)

Every warning from a full `src/*.c` sweep (`-fanalyzer`, the project's
flags). Verdicts: FIXED (a real bug, fixed with a regression) or FP
(false positive, with the reason). `src/platform_xcb.c` produced no
warnings — the Roadmap's `platform_x11.c` reference predates the Xlib
removal.

## FIXED — real bugs

| Site | Bug | Fix + test |
| --- | --- | --- |
| `async.c:1054` (`fdk_future_after`) | `future_finish(outer)` frees a non-manual future; `outer->manual` is read afterwards — use-after-free on the zero-live-deps path with an `on_done` | read `manual` before the finish; `oom_regression` D drives the path (the sanitizer run is the oracle) |
| `async.c:1204` (`map_common`) | same pattern on the `fdk_post` OOM path | same fix |
| `dnd.c:65` | unchecked `fdopen` → `fwrite(data,1,len,NULL)`; the fd leaks too | check + `close(fd)` + `unlink(path)`; `oom_regression` A injects the fdopen failure |
| `clipboard_formats.c:179` | same | check + close + unlink + `free(png)` + error; `oom_regression` B |
| `widget_menu.c:900/1027` family | `fdk_widget_menu_add`/`fdk_menu_create` append the widget BEFORE `menu_state_new`; on failure (deterministic: the `g_menus[128]` registry cap, or calloc OOM) a state-less MENUBAR child stays in the bar and `menu_of()` derefs crash (`fdk__menubar_any_open`, the bar's button path) | destroy the child on failure; `any_open` and the button path skip state-less children; `menu_oom_regression` |
| `widget_list.c:261` family | the Ctrl-toggle growth path never checks the `realloc` result (write through NULL after doubling `cap_sel`); the shift path stores `NULL` over the live set (leak) and leaves `cap_sel` doubled | grow only on success, keep the old set; `oom_regression` C |
| `model.c:916` | `memcpy(j->visible, visible, 0)` with `visible == NULL` on an empty join — UB per the standard even at size 0 | guarded by `n > 0` |

## FP — false positives (with reasons)

| Site | Warning | Why it is a false positive |
| --- | --- | --- |
| `widget.c:111` (theme_of) and `392/424/981` (`wstate(w->win)->scale`) | dereference of NULL | A live widget always belongs to a window with a live `widget_win`: creation assigns `w->win`, children inherit it, and only the ROOT's destroy clears `win->widgets` — after freeing the whole subtree first. The analyzer cannot prove the tree invariant. |
| `widget_menu.c:91` | use of uninitialized `strdup(...)` | gcc's analyzer does not model `strdup` (its buffer shows as a 1-byte uninitialized region); the `n > sizeof pre - 2` bound is checked before the `memcpy`. |
| `widget_menu.c:826`, `1134` | dereference of NULL (`sm`) | `fdk_widget_menu_item_submenu` refuses a submenu without state (asserted in `menu_oom_regression`), so an item's submenu always has one. |
| `model.c:97` | dereference of NULL `new` | `emit_sequence_diff` derefs `new[p]` only while `p < n_new`; the NULL/`n_new==0` pair never enters the loop. |
| `model.c:884` | double-free of `map` | analyzer realloc-move modeling artifact: on every path exactly one live buffer is freed (realloc failure leaves the old block owned by the caller). |
| `widget_list.c:261` | use of uninitialized `sel_set[i]` | `sel_set[0..n_sel)` is always written before being read (the set is reused, `n_sel` reset on clear). Only the (now fixed) realloc failure could manufacture the corrupt state. |
| `widget_data.c:734` | use of uninitialized `map[parent]` | tree invariants: `fdk_widget_tree_row_add` only accepts `parent < n_items` at add time, so a parent's index is always smaller than the child's, and `map[parent]` was written in an earlier iteration. |
| `platform_wayland.c:2678` | use of NULL `text` | `n = text ? strlen(text) : 0`; the `memcpy` is guarded by `if (n)`. |
| `effects.c:192` | imprecise fp arithmetic | the monotonic `stamp` clock compared with `<` is the intended semantics; this heuristic lint is not part of the project's warning set. |
| `dbus.h:34` (via `tray.c`) | leak of `p` | `wb_put` stores the realloc result into `b->p` on every success path; on failure the old block stays owned by the buffer. |

Reproduce the sweep:

```sh
for f in src/*.c; do
  cc -std=c17 -Wall -Wextra -O2 -fanalyzer -fvisibility=hidden \
     -fno-strict-aliasing -fPIC -Iinclude -Ivendor -D_GNU_SOURCE \
     -pthread -DFDK_HAVE_THREADS=1 -DFDK_HAVE_XCB=1 \
     -DFDK_HAVE_WAYLAND=1 -Isrc -c "$f" -o /dev/null
done 2> analyzer.log
```
