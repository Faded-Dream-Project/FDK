/*
 * widget_internal.h — shared internals of the widget layer, for the
 * per-widget source files (src/widget_*.c) that build on the retained
 * tree defined in widget.c. NOT public API; not installed.
 */
#ifndef FDK_WIDGET_INTERNAL_H
#define FDK_WIDGET_INTERNAL_H

#include "fdk_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ------------------------------------------------------------- the tree ---
 * The struct and the per-window state must be visible to every widget_*.c
 * that paints, measures or dispatches a widget type. The definitions are
 * kept in this header (single source of truth) and widget.c builds on
 * them; A1/A2 replaced the inline buffers with heap storage.
 */

#define W_TEXT_MAX 256

typedef struct event_hook event_hook;

typedef struct {
    fdk_widget *root;
    fdk_widget *hover, *focus; /* hover and focused widgets */
    fdk_widget *grab;         /* motion goes here while pressed */
    fdk_widget *press;        /* the widget the button press hit */
    int ptr_x, ptr_y;         /* last pointer position (window px) */
    fdk_theme theme;
    bool custom_theme, reduce_motion;
    double scale;              /* metric scale over the theme */
    /* B1: last entry press time+position for double-click words */
    double last_press_time;
    int last_press_x, last_press_y;
    int press_count;           /* consecutive clicks in the same spot */
    fdk_app *app;              /* Phase 1: bound app (borrowed) — its
                                * accelerators run in key dispatch */
    /* coordinated layout changes (widget.c): the setting and the one
     * animation of the widgets a relayout moved or resized */
    unsigned la_duration_ms; /* 0: a relayout jumps (the default) */
    fdk_curve la_curve;
    bool la_active, la_any;
    uint64_t la_start_us, la_frame;
} widget_win;

/* one capture/bubble event hook (Phase 1 event propagation) */
struct event_hook {
    uint64_t id;
    fdk_event_hook_fn fn;
    void *user;
    bool capture;
    event_hook *next;
};

/* gl_area.c: release a GL area widget's state and GL objects */
void fdk__gl_area_destroy(fdk_widget *w);

struct fdk_widget {
    unsigned accessible_id;
    fdk_custom_hooks custom;
    void *custom_user;
    struct fdk_gl_area *gl_area; /* gl_area.c state of a GL area widget */
    struct fdk_layout_manager *layout_manager; /* Phase 1: custom layout */
    bool in_layout_hook;      /* a manager hook is running (reentrancy
                               * guard: no tree mutation, no fdk_widget_rect
                               * of a moving widget) */
    fdk_window *win;
    fdk_widget *parent;
    fdk_widget **children; /* heap-grown (A2); NULL until first child */
    int n_children, cap_children;

    fdk_widget_type type;
    int x, y, w, h;      /* assigned rect (window coords) */
    int fixed_w, fixed_h; /* 0 = content size */
    bool expand;          /* shares the stack's leftover main-axis space */
    bool visible, enabled, dirty, hover, pressed, checked;
    char *selection_copy;
    char *text;           /* heap text, unlimited length (A1) */
    int caret;            /* entry: byte offset into text */
    char preedit[64];     /* entry: the IME preedit at the caret */

    fdk_direction dir;
    fdk_align align;
    int pad, spacing;
    int margin;              /* A3: per-child margin around this widget */
    int min_w, min_h;        /* A3: 0 = no constraint */
    int max_w, max_h;        /* A3: 0 = no constraint */
    int expand_weight;       /* A3: 0 = plain expand rules */
    bool scrolled;           /* A3: viewport scrollbars (container) */
    int grid_cols;         /* FDK_DIR_GRID: cells per row */
    int old_x, old_y, old_w, old_h; /* pre-layout rect: union damage */
    int la_x, la_y, la_w, la_h;     /* the rect a layout change animates from */
    int la_tx, la_ty, la_tw, la_th; /* the real rect while the drawn one
                                     * is interpolated (paint only) */
    bool la_moving, la_overridden;
    int content_h;         /* scrolled widgets: painted content height */
    bool abs;              /* positioned by set_pos, not layout */
    bool popup;            /* hides when a press hits elsewhere */
    double value;          /* scrollbar: 0..1 */
    int thumb_grab;        /* pointer offset within a dragged thumb */
    double thumb;          /* scrollbar: visible fraction */
    fdk_timer inertia;
    uint64_t inertia_time;
    uint32_t scroll_time;
    double velocity, fraction;
    int scroll;            /* list/textview: vertical px offset */
    char **items;          /* list rows */
    int n_items, cap_items;
    int selected;          /* list row (-1 = none) */
    bool multiselect;       /* B2: Ctrl/Shift click semantics */
    int *sel_set;           /* B2: the multi-selected row indices */
    int n_sel, cap_sel;
    bool builtin_sb, builtin_hsb; /* B2: auto-attached scrollbars */
    fdk_widget *sb, *hsb;   /* the attached scrollbar widgets */
    int hscroll;            /* B2: horizontal scroll of wide lists */
    /* textedit (FDK_W_TEXTEDIT): the document lives on the heap —
     * w->text's 256 bytes are for labels and entries */
    /* B1 entry extras */
    char *placeholder;      /* hint while text is empty (heap) */
    bool password;           /* render bullets, keep exact text */
    int max_length;          /* bytes; 0 = unlimited */
    char *eundo[64];         /* entry undo snapshots (text copies) */
    int eundo_caret[64];
    int eundo_n;
    char *eredo[64];
    int eredo_caret[64];
    int eredo_n;
    /* entry features of the second batch (widget_entry.c) */
    char *mask;             /* the input mask (NULL: free text) */
    bool valid;             /* the validator's verdict (true without one) */
    bool (*validator)(fdk_widget *, const char *, void *);
    void *validator_user;
    struct fdk_entry_completion *completion;
    bool line_numbers;       /* textedit: a gutter with line numbers */
    int marks[64];           /* textedit marks 1..64: byte offsets (-1: unset) */
    int esel_anchor;         /* selection anchor byte offset (-1) */
    char *etext;             /* NUL-terminated UTF-8 document */
    size_t elen, ecap;
    bool wrap;               /* soft wrap (on) */
    bool modified;           /* changed since the last set_modified(false) */
    int sel_anchor;          /* byte offset of the selection anchor (-1) */
    char **undo;             /* undo stack: malloc'd snapshots */
    size_t *undo_lens;
    int *undo_carets;
    int undo_n, undo_cap;
    char **redo;
    size_t *redo_lens;
    int *redo_carets;
    int redo_n, redo_cap;
    /* tabs (FDK_W_TABS): labels in items, pages alongside */
    fdk_widget **pages;    /* the page widget of each tab (or NULL) */
    int n_pages, cap_pages;
    bool *closable;
    int selected_tab;
    /* D3 drop target: the mimes this widget accepts + the callback */
    char drop_mimes[8][40];
    int n_drop_mimes;
    fdk_drop_cb on_drop;
    /* the drag-OUT side (a press that drags a selection/row out) */
    char drag_mimes[4][40];
    int n_drag_mimes;
    fdk_clipboard_provider drag_payload;
    void *drag_user;
    bool drag_pending; /* the press that may become a drag */
    int drag_press_x, drag_press_y;
    char drag_sel[256]; /* the selection text at press time */
    void *drop_user;
    int tab_scroll;          /* the strip's left scroll offset (px) */

    int cursor;              /* fdk_cursor override, -1 = natural */
    int radio_group_id;      /* B3: explicit radio group (0 = siblings) */
    /* C-rest widget state */
    double split_frac;       /* FDK_W_SPLIT: first pane fraction */
    /* tree rows: parent index + expansion; the flat array is the
     * visible order after a rebuild */
    int *tree_parent;        /* parent row of each row (-1 = root) */
    bool *tree_open;         /* subtree expanded */
    int tree_vis;            /* visible row count */
    int *tree_map;           /* visible row -> flat row */
    /* table */
    char **cols;             /* column titles */
    int n_cols, cap_cols, *col_w; /* widths (px) per column */
    char ***cells;            /* rows of cell strings */
    int n_rows, cap_rows;
    int sort_col;            /* active sort column (-1 none) */
    bool sort_desc;
    int *row_order;          /* display order (sorted) */
    /* calendar */
    int cal_year, cal_month, cal_day; /* chosen day (0 = none) */
    bool label_wrap, ellipsize, label_selectable; /* label upgrades */
    fdk_align label_align;   /* label line alignment */
    /* C widgets */
    double min_v, max_v;     /* slider/spin range */
    double val;               /* slider/spin value (val repurposed) */
    bool vertical;            /* slider/separator orientation */
    bool indeterminate;       /* progress/spinner mode */
    char *tooltip;            /* hover hint (heap) */
    int combo_sel;            /* the combo's chosen row */
    fdk_widget_handlers handlers;
    void *user;               /* the handlers' context (set_handlers) */
    void *user_data;          /* the app's own pointer (set_user_data):
                               * a SEPARATE field so set_handlers can
                               * never clobber it */
    event_hook *hooks;        /* Phase 1 capture/bubble hooks */
    uint64_t next_hook_id;
    struct fdk_gesture_impl *gestures; /* recognizers owned by this
                                        * widget (freed with it) */
    struct fdk_anim_playback *anim;  /* FDK_W_IMAGE: an animated picture
                                       * being played (widget_image.c) */
    int img_fit;             /* FDK_W_IMAGE: fdk_image_fit; -1 until a
                              * fit is set (the default, FILL) */
    struct fdk_display *disp; /* the display widgets' own state
                               * (widget_display.c) */
    struct fdk_buttons *btn; /* the button family's own state
                              * (widget_buttons.c) */
    struct fdk_input *inp;  /* the input widgets' own state
                             * (widget_input.c) */
    struct fdk_emoji *emoji; /* the emoji chooser's own state (widget_emoji.c) */
};

/* ------------------------------------------------------------- helpers ---
 * Implemented in widget.c (they were static there); the non-static
 * copies live in widget.c under the fdk__w_ prefix.
 */

/* per-window widget state, keyed off win->widgets */
int fdk__append_item(fdk_widget *w, const char *utf8);
widget_win *fdk__w_wstate(fdk_window *win);
/* layout and paint see the theme with its metrics scaled */
fdk_theme fdk__w_theme_of(widget_win *ws);
/* damage: the widget and its ancestors repaint */
void fdk__w_mark_dirty(fdk_widget *w);
void fdk__w_mark_dirty_rect(fdk_widget *w, int x, int y, int ww, int hh);
/* the cached default UI font at the theme's size */
fdk_font *fdk__w_default_font(int size);
/* text extent (w) and line height (h) with the default font */
void fdk__w_text_size(const fdk_theme *t, const char *text, int *w, int *h);
int fdk__w_line_height(const fdk_theme *t, fdk_font *f);
/* logical-px -> device px under the metric scale */
int fdk__w_fix_px(int v, double scale);
/* relayout the whole tree to the window's content rect */
void fdk__w_layout_root(fdk_window *win);
int fdk__w_grow_text_for_insert(fdk_widget *w, size_t n);
/* measure one widget (the shared switch in widget.c); layout_assign is
 * the recursive assign — both exported for the per-widget files */
void fdk__w_widget_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh);
void fdk__w_layout_assign(fdk_widget *w, int x, int y, int width,
                          int height);
/* the current layout-pass theme (scaled), for fdk_layout_measure_child */
const fdk_theme *fdk__w_layout_theme(fdk_widget *any);
/* the child-assign helper shared by the built-in and custom layouts */
void fdk__w_layout_child(fdk_widget *child, int x, int y, int width,
                         int height);
/* custom layout manager dispatch (widget_layoutmgr.c), called from
 * container_measure / layout_assign when layout_manager is set */
void fdk__lm_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh);
void fdk__lm_assign(fdk_widget *w);
/* the built-in stack/box/grid algorithms as the interface's vtable
 * (widget.c defines the hooks; the default path and
 * fdk_layout_builtin_new share it) */
extern const fdk_layout_vtable fdk__builtin_layout_vt;

/* the display widgets (widget_display.c) */
void fdk__display_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh);
void fdk__display_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font);
bool fdk__display_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev);
void fdk__display_assign_children(fdk_widget *w, const fdk_theme *t);
void fdk__display_destroy(fdk_widget *w);
void fdk__display_text_changed(fdk_widget *w);
void fdk__display_animate(fdk_widget *w, bool on);
/* entry features of the second batch (widget_entry.c) */
void fdk__entry_mask_type(fdk_widget *e, const char *utf8, size_t n);
void fdk__entry_mask_delete(fdk_widget *e, bool forward);
void fdk__entry_mask_fill(fdk_widget *e, const char *utf8);
void fdk__entry_edited(fdk_widget *e);
bool fdk__entry_completion_key(fdk_widget *e, const fdk_event *ev);
void fdk__entry_completion_hide(fdk_widget *e);
void fdk__entry_completion_free(fdk_widget *e);
/* the input widgets of the second batch (widget_input.c) */
void fdk__input_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh);
void fdk__input_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font);
bool fdk__input_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev);
bool fdk__input_key(fdk_widget *w, const fdk_event *ev);
void fdk__input_release(fdk_window *win, fdk_widget *w);
void fdk__input_destroy(fdk_widget *w);
int fdk__table_resize_column(const fdk_widget *w, int x, int y);
/* the containers of the second batch (widget_containers.c) */
void fdk__containers_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh);
void fdk__containers_assign(fdk_widget *w);
/* the emoji chooser (widget_emoji.c) */
void fdk__emoji_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh);
void fdk__emoji_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font);
bool fdk__emoji_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev);
void fdk__emoji_destroy(fdk_widget *w);
void fdk__table_set_column_width(fdk_widget *w, int col, int px);
/* the button family (widget_buttons.c) */
void fdk__buttons_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh);
void fdk__buttons_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font);
bool fdk__buttons_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev);
bool fdk__buttons_release(fdk_window *win, fdk_widget *w, const fdk_event *ev);
void fdk__buttons_assign_children(fdk_widget *w, const fdk_theme *t);
void fdk__buttons_destroy(fdk_widget *w);
bool fdk__buttons_key(fdk_widget *w, const fdk_event *ev);
void fdk__menu_close(fdk_widget *menu);

#endif /* FDK_WIDGET_INTERNAL_H */
