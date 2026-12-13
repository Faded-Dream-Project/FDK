/*
 * widget_entry.c — B1: the entry's missing interactions, implemented on
 * the same primitives the TEXTEDIT uses (heap text, undo snapshots,
 * clipboard) rather than duplicated logic: caret placement by click,
 * drag selection, double-click word select, Shift+arrow selection,
 * Ctrl+A select-all, Ctrl+C/X/V, Ctrl+arrow word moves, undo/redo,
 * max length, password mode (display only), placeholder, Enter
 * activating on_activate, and horizontal scrolling of the caret into
 * view. Dispatch happens through fdk__entry_* hooks called from
 * widget.c's shared paths (press/motion/key).
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

/* byte offsets on UTF-8 boundaries (shared logic with widget.c's) */
static int e_prev_utf8(const char *s, int i)
{
    while (i > 0 && (s[i - 1] & 0xC0) == 0x80)
        i--;
    return i > 0 ? i - 1 : 0;
}

static int e_next_utf8(const char *s, int i)
{
    if (!s[i])
        return i;
    do {
        i++;
    } while (s[i] && (s[i] & 0xC0) == 0x80);
    return i;
}

/* word boundaries: skip the run of the same class (space / other) */
static int e_word_left(const char *s, int i)
{
    while (i > 0 && s[i - 1] == ' ')
        i--;
    while (i > 0 && s[i - 1] != ' ')
        i = e_prev_utf8(s, i - 1) == i - 1 ? i - 1 : e_prev_utf8(s, i);
    return i;
}

static int e_word_right(const char *s, int i)
{
    while (s[i] == ' ')
        i++;
    while (s[i] && s[i] != ' ')
        i = e_next_utf8(s, i);
    return i;
}

/* ----------------------------------------------------------- undo ------ */

static void e_push_undo(fdk_widget *e)
{
    if (e->eundo_n == 64) { /* drop the oldest */
        free(e->eundo[0]);
        memmove(e->eundo, e->eundo + 1, sizeof e->eundo - sizeof *e->eundo);
        memmove(e->eundo_caret, e->eundo_caret + 1,
                sizeof e->eundo_caret - sizeof *e->eundo_caret);
        e->eundo_n--;
    }
    char *snap = strdup(e->text);
    if (!snap)
        return;
    e->eundo[e->eundo_n] = snap;
    e->eundo_caret[e->eundo_n] = e->caret;
    e->eundo_n++;
    /* new edit clears the redo stack */
    for (int i = 0; i < e->eredo_n; i++)
        free(e->eredo[i]);
    e->eredo_n = 0;
}

static bool e_restore(fdk_widget *e, const char *snap, int caret)
{
    fdk_widget_set_text(e, snap); /* void; failure keeps the old text */
    e->caret = caret;
    return true;
}

bool fdk__entry_undo(fdk_widget *e);
bool fdk__entry_undo(fdk_widget *e)
{
    if (!e->eundo_n)
        return false;
    int top = e->eundo_n - 1;
    char *snap = e->eundo[top];
    int caret = e->eundo_caret[top];
    /* the current state goes to redo */
    if (e->eredo_n < 64) {
        char *cur = strdup(e->text);
        if (cur) {
            e->eredo[e->eredo_n] = cur;
            e->eredo_caret[e->eredo_n] = e->caret;
            e->eredo_n++;
        }
    }
    e->eundo_n--;
    bool ok = e_restore(e, snap, caret);
    free(snap);
    fdk__w_mark_dirty(e);
    fdk__w_layout_root(e->win);
    return ok;
}

bool fdk__entry_redo(fdk_widget *e);
bool fdk__entry_redo(fdk_widget *e)
{
    if (!e->eredo_n)
        return false;
    int top = e->eredo_n - 1;
    char *snap = e->eredo[top];
    int caret = e->eredo_caret[top];
    if (e->eundo_n < 64) {
        char *cur = strdup(e->text);
        if (cur) {
            e->eundo[e->eundo_n] = cur;
            e->eundo_caret[e->eundo_n] = e->caret;
            e->eundo_n++;
        }
    }
    e->eredo_n--;
    bool ok = e_restore(e, snap, caret);
    free(snap);
    fdk__w_mark_dirty(e);
    fdk__w_layout_root(e->win);
    return ok;
}

void fdk__entry_forget_undo(fdk_widget *e);
void fdk__entry_forget_undo(fdk_widget *e)
{
    for (int i = 0; i < e->eundo_n; i++)
        free(e->eundo[i]);
    for (int i = 0; i < e->eredo_n; i++)
        free(e->eredo[i]);
    e->eundo_n = e->eredo_n = 0;
}

/* ---------------------------------------------------- selection state --- */

static void e_sel_range(fdk_widget *e, int *from, int *to)
{
    if (e->esel_anchor < 0) {
        *from = *to = e->caret;
        return;
    }
    *from = e->esel_anchor;
    *to = e->caret;
    if (*from > *to) {
        int t = *from;
        *from = *to;
        *to = t;
    }
}

void fdk_widget_entry_select(fdk_widget *entry, int from, int to)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return;
    int len = (int)strlen(entry->text);
    if (from < 0)
        from = 0;
    if (to < 0 || to > len)
        to = len;
    entry->esel_anchor = from;
    entry->caret = to;
    fdk__w_mark_dirty(entry);
}

const char *fdk_widget_entry_selected_text(fdk_widget *entry)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return NULL;
    int from, to;
    e_sel_range(entry, &from, &to);
    if (from == to)
        return NULL;
    static char selbuf[4096]; /* sized by copy length below */
    int n = to - from;
    if ((size_t)n + 1 > sizeof selbuf)
        n = (int)sizeof selbuf - 1;
    memcpy(selbuf, entry->text + from, (size_t)n);
    selbuf[n] = '\0';
    return selbuf;
}

void fdk_widget_entry_clear_selection(fdk_widget *entry)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return;
    entry->esel_anchor = -1;
    fdk__w_mark_dirty(entry);
}

/* delete the selected range (no undo: the caller snapshots) */
static void e_delete_sel(fdk_widget *e)
{
    int from, to;
    e_sel_range(e, &from, &to);
    if (from == to)
        return;
    memmove(e->text + from, e->text + to, strlen(e->text) - (size_t)to + 1);
    e->caret = from;
    e->esel_anchor = -1;
}

/* ------------------------------------------------------- public modes --- */

void fdk_widget_set_placeholder(fdk_widget *entry, const char *text)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return;
    free(entry->placeholder);
    entry->placeholder = text ? strdup(text) : NULL;
    fdk__w_mark_dirty(entry);
}

void fdk_widget_set_password_mode(fdk_widget *entry, bool password)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return;
    entry->password = password;
    fdk__w_mark_dirty(entry);
}

void fdk_widget_set_max_length(fdk_widget *entry, int bytes)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return;
    entry->max_length = bytes > 0 ? bytes : 0;
}

/* ---------------------------------------------------------- painting ---- */

/* password display: a copy of the text as N bullets (UTF-8 ×) */
static const char *e_display_text(fdk_widget *e, char *buf, size_t cap)
{
    if (!e->password)
        return e->text;
    size_t n = 0;
    for (const char *p = e->text; *p && n + 2 < cap; p = e->text + e_next_utf8(e->text, (int)(p - e->text))) {
        buf[n++] = '\xE2'; /* U+25CF BLACK CIRCLE */
        buf[n++] = '\x97';
        buf[n++] = '\x8F';
    }
    buf[n] = '\0';
    return buf;
}

/* caret x position in widget-local px (font metrics) */
int fdk__entry_caret_x(fdk_widget *e, fdk_font *f);
int fdk__entry_caret_x(fdk_widget *e, fdk_font *f)
{
    char disp[512];
    const char *s = e_display_text(e, disp, sizeof disp);
    return fdk_text_width(f, s, e->caret);
}

/* ---------------------------------------------------------- dispatch ---- */

/* caret at a click x (widget-local, font metrics; password display
 * is not interactive — clicks map onto the logical text) */
int fdk__entry_caret_at(fdk_widget *e, fdk_font *f, int px);
int fdk__entry_caret_at(fdk_widget *e, fdk_font *f, int px)
{
    int len = (int)strlen(e->text);
    int best = 0, bestdiff = 1 << 30;
    for (int i = 0; i <= len; i = i < len ? e_next_utf8(e->text, i) : len + 1) {
        int wx = fdk_text_width(f, e->text, i);
        int diff = px > wx ? px - wx : wx - px;
        if (diff < bestdiff) {
            bestdiff = diff;
            best = i;
        }
        if (i == len)
            break; /* the after-last-byte boundary was measured */
    }
    return best;
}

/* a press over the entry: click places the caret (double-click picks
 * the word); the drag that follows selects. Returns true always (the
 * entry consumed it). */
bool fdk__entry_press(fdk_widget *e, fdk_font *f, int px, int py,
                      int click_count);
bool fdk__entry_press(fdk_widget *e, fdk_font *f, int px, int py,
                      int click_count)
{
    (void)py;
    if (!f)
        return true;
    if (click_count >= 2) {
        /* double-click: select the word under the caret */
        int at = fdk__entry_caret_at(e, f, px);
        int s = e_word_left(e->text, at);
        int t = e_word_right(e->text, s);
        e->esel_anchor = s;
        e->caret = t;
    } else {
        e->caret = fdk__entry_caret_at(e, f, px);
        e->esel_anchor = e->caret; /* drag from here selects */
    }
    fdk__w_mark_dirty(e);
    return true;
}

/* motion while pressed: drag extends the selection */
bool fdk__entry_drag(fdk_widget *e, fdk_font *f, int px);
bool fdk__entry_drag(fdk_widget *e, fdk_font *f, int px)
{
    if (!f || e->esel_anchor < 0)
        return false;
    e->caret = fdk__entry_caret_at(e, f, px);
    fdk__w_mark_dirty(e);
    return true;
}

/* the shared edit mutations (undo snapshots around each) */

void fdk__entry_insert(fdk_widget *e, const char *utf8, size_t n);
void fdk__entry_insert(fdk_widget *e, const char *utf8, size_t n)
{
    e_push_undo(e);
    e_delete_sel(e);
    int len = (int)strlen(e->text);
    if (e->max_length > 0 && len + (int)n > e->max_length) {
        if (len >= e->max_length) {
            e->eundo_n--; /* nothing changed; drop the snapshot */
            free(e->eundo[e->eundo_n]);
            return;
        }
        n = (size_t)(e->max_length - len);
    }
    if (w_grow_text_for_insert_public(e, n) != 0)
        return;
    memmove(e->text + e->caret + (int)n, e->text + e->caret,
            strlen(e->text) - (size_t)e->caret + 1);
    memcpy(e->text + e->caret, utf8, n);
    e->caret += (int)n;
    fdk__w_mark_dirty(e);
}

/* backspace/delete honoring the selection first */
void fdk__entry_delete(fdk_widget *e, bool forward);
void fdk__entry_delete(fdk_widget *e, bool forward)
{
    int from, to;
    e_sel_range(e, &from, &to);
    if (from == to) {
        if (!forward && e->caret > 0)
            from = e_prev_utf8(e->text, e->caret);
        else if (forward && e->text[e->caret])
            to = e_next_utf8(e->text, e->caret);
        if (from == to)
            return;
    }
    e_push_undo(e);
    memmove(e->text + from, e->text + to,
            strlen(e->text) - (size_t)to + 1);
    e->caret = from;
    e->esel_anchor = -1;
    fdk__w_mark_dirty(e);
    if (e->handlers.on_edit)
        e->handlers.on_edit(e, e->user);
}

/* the key handler: returns true when the key was consumed */
bool fdk__entry_key(fdk_widget *e, const fdk_event *ev,
                      fdk_font *f);
bool fdk__entry_key(fdk_widget *e, const fdk_event *ev, fdk_font *f)
{
    (void)f; /* the caret x math only needs the font at paint time */
    if (ev->type != FDK_EVENT_KEY || !ev->as.key.down)
        return false;
    fdk_key sym = ev->as.key.sym;
    uint32_t mods = ev->as.key.mods;
    uint32_t cp = ev->as.key.codepoint;
    int len = (int)strlen(e->text);

    if (mods & FDK_MOD_CTRL) {
        switch (cp ? (char)cp : 0) {
        case 'a': case 'A': /* select all */
            e->esel_anchor = 0;
            e->caret = len;
            fdk__w_mark_dirty(e);
            return true;
        case 'c': case 'C': {
            int from, to;
            e_sel_range(e, &from, &to);
            if (from < to) {
                char sel[4096];
                int n = to - from;
                if ((size_t)n + 1 > sizeof sel)
                    n = (int)sizeof sel - 1;
                memcpy(sel, e->text + from, (size_t)n);
                sel[n] = '\0';
                fdk_clipboard_set_text(sel);
            }
            return true;
        }
        case 'x': case 'X': {
            int from, to;
            e_sel_range(e, &from, &to);
            if (from < to) {
                char sel[4096];
                int n = to - from;
                if ((size_t)n + 1 > sizeof sel)
                    n = (int)sizeof sel - 1;
                memcpy(sel, e->text + from, (size_t)n);
                sel[n] = '\0';
                fdk_clipboard_set_text(sel);
                fdk__entry_delete(e, false);
            }
            return true;
        }
        case 'v': case 'V': {
            char clip[4096];
            if (fdk_clipboard_get_text(clip, sizeof clip, 200) == 0
                && clip[0]) {
                fdk__entry_insert(e, clip, strlen(clip));
                fdk__w_layout_root(e->win);
            }
            return true;
        }
        case 'z': case 'Z':
            if (mods & FDK_MOD_SHIFT)
                fdk__entry_redo(e);
            else
                fdk__entry_undo(e);
            return true;
        case 'y': case 'Y':
            fdk__entry_redo(e);
            return true;
        }
        /* Ctrl+arrows: word moves (with Shift: selecting) */
        if (sym == FDK_KEY_LEFT || sym == FDK_KEY_RIGHT) {
            if (e->esel_anchor < 0)
                e->esel_anchor = e->caret;
            if (sym == FDK_KEY_LEFT)
                e->caret = e_word_left(e->text, e->caret);
            else
                e->caret = e_word_right(e->text, e->caret);
            if (!(mods & FDK_MOD_SHIFT))
                e->esel_anchor = -1;
            fdk__w_mark_dirty(e);
            return true;
        }
        return false;
    }

    switch (sym) {
    case FDK_KEY_BACKSPACE:
        fdk__entry_delete(e, false);
        return true;
    case FDK_KEY_DELETE:
        fdk__entry_delete(e, true);
        return true;
    case FDK_KEY_LEFT:
        if (!(mods & FDK_MOD_SHIFT) && e->esel_anchor >= 0)
            e->esel_anchor = -1; /* a plain left collapses selection */
        else if (mods & FDK_MOD_SHIFT && e->esel_anchor < 0)
            e->esel_anchor = e->caret;
        e->caret = e_prev_utf8(e->text, e->caret);
        fdk__w_mark_dirty(e);
        return true;
    case FDK_KEY_RIGHT:
        if (!(mods & FDK_MOD_SHIFT) && e->esel_anchor >= 0)
            e->esel_anchor = -1;
        else if (mods & FDK_MOD_SHIFT && e->esel_anchor < 0)
            e->esel_anchor = e->caret;
        e->caret = e_next_utf8(e->text, e->caret);
        fdk__w_mark_dirty(e);
        return true;
    case FDK_KEY_HOME:
        if (mods & FDK_MOD_SHIFT && e->esel_anchor < 0)
            e->esel_anchor = e->caret;
        else if (!(mods & FDK_MOD_SHIFT))
            e->esel_anchor = -1;
        e->caret = 0;
        fdk__w_mark_dirty(e);
        return true;
    case FDK_KEY_END:
        if (mods & FDK_MOD_SHIFT && e->esel_anchor < 0)
            e->esel_anchor = e->caret;
        else if (!(mods & FDK_MOD_SHIFT))
            e->esel_anchor = -1;
        e->caret = len;
        fdk__w_mark_dirty(e);
        return true;
    case FDK_KEY_ENTER:
        if (e->handlers.on_activate) {
            e->handlers.on_activate(e, e->user);
            return true;
        }
        return false;
    default:
        break;
    }
    if (cp >= 0x20 && cp != 0x7F) {
        char tmp[5];
        int n = 0;
        if (cp < 0x80) {
            tmp[n++] = (char)cp;
        } else if (cp < 0x800) {
            tmp[n++] = (char)(0xC0 | cp >> 6);
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            tmp[n++] = (char)(0xE0 | cp >> 12);
            tmp[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            tmp[n++] = (char)(0xF0 | cp >> 18);
            tmp[n++] = (char)(0x80 | (cp >> 12 & 0x3F));
            tmp[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        }
        fdk__entry_insert(e, tmp, (size_t)n);
        fdk__w_layout_root(e->win);
        if (e->handlers.on_edit)
            e->handlers.on_edit(e, e->user);
        return true;
    }
    return false;
}
