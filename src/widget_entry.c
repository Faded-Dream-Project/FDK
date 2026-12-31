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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
    if (from>len) from=len;
    while (from>0 && (entry->text[from]&0xc0)==0x80) from--;
    while (to>0 && (entry->text[to]&0xc0)==0x80) to--;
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
    size_t n=(size_t)(to-from);
    char *copy=realloc(entry->selection_copy,n+1);
    if (!copy) return NULL;
    entry->selection_copy=copy;
    memcpy(copy,entry->text+from,n);
    copy[n]=0;
    return copy;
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
    widget_win *ws=fdk__w_wstate(entry->win);
    if (ws && ws->focus==entry)
        fdk_ime_set_hint(entry->win,password ? FDK_IME_PASSWORD : FDK_IME_NORMAL);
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
    if (e->mask) { /* the mask decides what the characters fill */
        fdk__entry_mask_type(e, utf8, n);
        return;
    }
    int from, to;
    e_sel_range(e, &from, &to);
    size_t kept = strlen(e->text) - (size_t)(to - from);
    if (e->max_length > 0) {
        size_t limit = (size_t)e->max_length;
        if (kept >= limit)
            return;
        if (n > limit - kept) {
            n = limit - kept;
            while (n && ((unsigned char)utf8[n] & 0xc0) == 0x80)
                n--;
        }
    }
    if (!n || fdk__w_grow_text_for_insert(e, n) != 0)
        return;
    e_push_undo(e);
    e_delete_sel(e);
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
    if (e->mask) { /* a slot is emptied, the text keeps its length */
        fdk__entry_mask_delete(e, forward);
        if (e->handlers.on_edit)
            e->handlers.on_edit(e, e->user);
        return;
    }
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
    fdk__entry_edited(e);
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
    if (fdk__entry_completion_key(e, ev))
        return true; /* the completion list has the arrows, Enter and Escape */
    fdk_key sym = ev->as.key.sym;
    uint32_t mods = ev->as.key.mods;
    uint32_t cp = ev->as.key.codepoint;
    int len = (int)strlen(e->text);

    if (mods & FDK_MOD_CTRL) {
        if (cp>=1 && cp<=26) cp+=96;
        switch (cp ? (char)cp : 0) {
        case 'a': case 'A': /* select all */
            e->esel_anchor = 0;
            e->caret = len;
            fdk__w_mark_dirty(e);
            return true;
        case 'c': case 'C':
        case 'x': case 'X': {
            const char *selected=fdk_widget_entry_selected_text(e);
            if (selected && !fdk_clipboard_set_text(selected) && (cp=='x' || cp=='X'))
                fdk__entry_delete(e,false);
            return true;
        }
        case 'v': case 'V': {
            char *clip=fdk_clipboard_read_text(2000);
            if (clip) {
                fdk__entry_insert(e, clip, strlen(clip));
                free(clip);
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
        fdk__entry_edited(e);
        if (e->handlers.on_edit)
            e->handlers.on_edit(e, e->user);
        return true;
    }
    return false;
}

/* ------------------------------------------- entry features (second batch) ---
 * The input mask, the validator and the completions. The mask keeps the
 * text at the mask's length: a slot ('#' digit, 'A' letter, '*' any
 * printable character) holds a space until it is filled and a literal
 * is typed by itself. The validator runs after every edit. The
 * completions drop down as a popup list under the entry while it has
 * the keyboard focus.
 */

static bool mask_slot(char c)
{
    return c == '#' || c == 'A' || c == '*';
}

static bool mask_fits(char slot, char c)
{
    if (c == 0)
        return false;
    if (slot == '#')
        return c >= '0' && c <= '9';
    if (slot == 'A')
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return c >= 0x20 && c < 0x7f; /* '*' */
}

/* the empty text of a mask: its literals and a space per slot */
static void mask_reset(fdk_widget *e)
{
    size_t n = strlen(e->mask);
    if (fdk__w_grow_text_for_insert(e, n) != 0)
        return;
    for (size_t i = 0; i < n; i++)
        e->text[i] = mask_slot(e->mask[i]) ? ' ' : e->mask[i];
    e->text[n] = 0;
    e->caret = 0;
    e->esel_anchor = -1;
}

int fdk_widget_entry_set_mask(fdk_widget *entry, const char *mask)
{
    if (!entry || entry->type != FDK_W_ENTRY) {
        fdk__set_error("entry mask: not an entry");
        return -1;
    }
    if (mask && strpbrk(mask, "\n\r\t")) {
        fdk__set_error("entry mask: a mask has no line breaks or tabs");
        return -1;
    }
    if (mask && strlen(mask) > 200) {
        fdk__set_error("entry mask: longer than 200 characters");
        return -1;
    }
    free(entry->mask);
    entry->mask = mask ? strdup(mask) : NULL;
    if (mask && !entry->mask) {
        fdk__set_error("entry mask: out of memory");
        return -1;
    }
    if (entry->mask)
        mask_reset(entry);
    else
        fdk_widget_set_text(entry, "");
    fdk__entry_forget_undo(entry);
    fdk__entry_edited(entry);
    fdk__w_mark_dirty(entry);
    fdk__w_layout_root(entry->win);
    return 0;
}

const char *fdk_widget_entry_mask(const fdk_widget *entry)
{
    return entry && entry->type == FDK_W_ENTRY && entry->mask ? entry->mask : NULL;
}

bool fdk_widget_entry_mask_complete(const fdk_widget *entry)
{
    if (!entry || !entry->mask)
        return false;
    for (size_t i = 0; entry->mask[i]; i++)
        if (mask_slot(entry->mask[i]) && entry->text[i] == ' ')
            return false;
    return true;
}

/* a typed literal: consumed when it is the literal just passed, or it
 * jumps over the empty slots to the next such literal (the position
 * after it); otherwise the caret stays */
static int mask_literal(fdk_widget *e, int pos, char c)
{
    if (pos > 0 && !mask_slot(e->mask[pos - 1]) && e->mask[pos - 1] == c)
        return pos; /* the literal just passed: consumed */
    for (int i = pos; e->mask[i]; i++) {
        if (mask_slot(e->mask[i])) {
            if (e->text[i] != ' ')
                return pos; /* a filled slot is in the way */
            continue;
        }
        if (e->mask[i] == c) {
            i++;
            while (e->mask[i] && !mask_slot(e->mask[i]))
                i++;
            return i;
        }
        return pos;
    }
    return pos;
}

/* step the caret over the literals from a position */
static void mask_skip_literals(fdk_widget *e, int *pos)
{
    while (e->mask[*pos] && !mask_slot(e->mask[*pos]))
        (*pos)++;
}

/* type characters into a masked entry: each fills the next slot it
 * fits, literals step aside by themselves */
void fdk__entry_mask_type(fdk_widget *e, const char *utf8, size_t n)
{
    if (e->esel_anchor >= 0) { /* a selection is emptied first */
        int from, to;
        e_sel_range(e, &from, &to);
        for (int i = from; i < to; i++)
            if (mask_slot(e->mask[i]))
                e->text[i] = ' ';
        e->esel_anchor = -1;
        e->caret = from;
    }
    int pos = e->caret;
    mask_skip_literals(e, &pos);
    bool any = false;
    for (size_t i = 0; i < n && e->mask[pos]; i++) {
        char c = utf8[i];
        if (!mask_fits(e->mask[pos], c)) {
            pos = mask_literal(e, pos, c);
            continue;
        }
        if (!any) {
            e_push_undo(e);
            any = true;
        }
        e->text[pos++] = c;
        mask_skip_literals(e, &pos);
    }
    if (any) {
        e->caret = pos;
        fdk__w_mark_dirty(e);
    }
}

/* Backspace empties the slot before the caret (over the literals),
 * Delete the slot at it */
void fdk__entry_mask_delete(fdk_widget *e, bool forward)
{
    if (e->esel_anchor >= 0) {
        fdk__entry_mask_type(e, "", 0); /* empties the selection */
        fdk__w_mark_dirty(e);
        return;
    }
    int pos = e->caret;
    if (!forward) {
        if (pos == 0)
            return;
        pos--;
        while (pos > 0 && !mask_slot(e->mask[pos]))
            pos--;
    } else {
        mask_skip_literals(e, &pos);
    }
    if (!mask_slot(e->mask[pos]))
        return;
    e_push_undo(e);
    e->text[pos] = ' ';
    if (!forward)
        e->caret = pos;
    fdk__w_mark_dirty(e);
}

/* fill the slots from the characters of a string (the literals are
 * stepped over; a character that fits nothing is dropped) */
void fdk__entry_mask_fill(fdk_widget *e, const char *utf8)
{
    mask_reset(e);
    int pos = 0;
    for (size_t i = 0; utf8[i]; i++) {
        char c = utf8[i];
        mask_skip_literals(e, &pos);
        if (!e->mask[pos])
            break;
        if (mask_fits(e->mask[pos], c)) {
            e->text[pos++] = c;
            mask_skip_literals(e, &pos);
        } else {
            pos = mask_literal(e, pos, c);
        }
    }
    e->caret = pos;
}

void fdk_widget_entry_set_validator(fdk_widget *entry, fdk_entry_validator validate,
                                    void *user)
{
    if (!entry || entry->type != FDK_W_ENTRY)
        return;
    entry->validator = validate;
    entry->validator_user = user;
    fdk__entry_edited(entry);
    fdk__w_mark_dirty(entry);
}

bool fdk_widget_entry_valid(const fdk_widget *entry)
{
    return !entry || entry->type != FDK_W_ENTRY ? true : entry->valid;
}

/* ---- completions: a popup list under the entry ---- */

struct fdk_entry_completion {
    char **items;        /* the candidates (copies) */
    int n;
    fdk_widget *popup;   /* an FDK_W_LIST popup, or NULL */
    int *matches;        /* the candidates shown, by index */
    int n_matches;
};

static void completion_clear_popup(fdk_widget *e)
{
    struct fdk_entry_completion *c = e->completion;
    if (!c || !c->popup)
        return;
    fdk_widget_list_clear(c->popup);
    c->popup->visible = false;
    fdk__w_mark_dirty_rect(e, c->popup->x, c->popup->y, c->popup->w, c->popup->h);
}

void fdk__entry_completion_hide(fdk_widget *e)
{
    if (e && e->completion)
        completion_clear_popup(e);
}

static void completion_take(fdk_widget *e, int index)
{
    struct fdk_entry_completion *c = e->completion;
    if (!c || index < 0 || index >= c->n_matches)
        return;
    fdk_widget_set_text(e, c->items[c->matches[index]]);
    e->caret = (int)strlen(e->text);
    fdk__w_mark_dirty(e);
    completion_clear_popup(e);
    fdk__w_layout_root(e->win);
}

/* a click on the popup's row takes that candidate */
static void completion_clicked(fdk_widget *list, void *user)
{
    fdk_widget *e = user;
    struct fdk_entry_completion *c = e->completion;
    if (!c || list != c->popup)
        return;
    completion_take(e, fdk_widget_selected(list));
    if (e->win) {
        widget_win *ws = fdk__w_wstate(e->win);
        if (ws)
            ws->focus = e; /* the entry keeps the keyboard */
    }
}

/* the candidates that start with the text (either case) */
static void completion_update(fdk_widget *e)
{
    struct fdk_entry_completion *c = e->completion;
    if (!c)
        return;
    completion_clear_popup(e);
    widget_win *ws = fdk__w_wstate(e->win);
    if (!ws || !ws->focus || ws->focus->type != FDK_W_ENTRY)
        return;
    const char *typed = e->text;
    size_t len = strlen(typed);
    if (!len)
        return;
    int n = 0;
    for (int i = 0; i < c->n; i++)
        if (strncasecmp(c->items[i], typed, len) == 0 && strlen(c->items[i]) > len)
            n++;
    if (!n)
        return;
    if (!c->popup) {
        c->popup = fdk_widget_add(ws->root, FDK_W_LIST);
        if (!c->popup)
            return;
        fdk_widget_set_popup(c->popup, true);
        fdk_widget_handlers h = { 0 };
        h.on_click = completion_clicked;
        fdk_widget_set_handlers(c->popup, &h, e);
    }
    int *matches = realloc(c->matches, (size_t)n * sizeof *matches);
    if (!matches)
        return;
    c->matches = matches;
    c->n_matches = 0;
    fdk_widget_list_clear(c->popup);
    for (int i = 0; i < c->n; i++)
        if (strncasecmp(c->items[i], typed, len) == 0 && strlen(c->items[i]) > len) {
            matches[c->n_matches++] = i;
            fdk_widget_list_add(c->popup, c->items[i]);
        }
    fdk_widget_set_selected(c->popup, 0);
    /* under the entry, as wide as it, at most six rows */
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    int row = (f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16) + t.pad * 2;
    int rows = n < 6 ? n : 6;
    fdk_widget_set_pos(c->popup, e->x, e->y + e->h + 1);
    fdk_widget_set_size(c->popup, e->w > 120 ? e->w : 120, rows * row + 2);
    c->popup->visible = true;
    fdk__w_layout_root(e->win);
}

/* the keyboard of the completion list; true when the key was consumed */
bool fdk__entry_completion_key(fdk_widget *e, const fdk_event *ev)
{
    struct fdk_entry_completion *c = e->completion;
    if (!c || !c->popup || !c->popup->visible || ev->type != FDK_EVENT_KEY
        || !ev->as.key.down)
        return false;
    int sel = fdk_widget_selected(c->popup);
    switch (ev->as.key.sym) {
    case FDK_KEY_DOWN:
        if (sel < c->n_matches - 1)
            fdk_widget_set_selected(c->popup, sel + 1);
        return true;
    case FDK_KEY_UP:
        if (sel > 0)
            fdk_widget_set_selected(c->popup, sel - 1);
        return true;
    case FDK_KEY_ENTER:
        completion_take(e, sel);
        return true;
    case FDK_KEY_ESCAPE:
        completion_clear_popup(e);
        return true;
    default:
        return false;
    }
}

int fdk_widget_entry_set_completions(fdk_widget *entry, const char *const *items,
                                     int count)
{
    if (!entry || entry->type != FDK_W_ENTRY || (count < 0) || (count > 0 && !items)) {
        fdk__set_error("entry completions: not an entry, or a bad list");
        return -1;
    }
    struct fdk_entry_completion *c = entry->completion;
    if (!c) {
        c = calloc(1, sizeof *c);
        if (!c) {
            fdk__set_error("entry completions: out of memory");
            return -1;
        }
        entry->completion = c;
    }
    completion_clear_popup(entry);
    for (int i = 0; i < c->n; i++)
        free(c->items[i]);
    free(c->items);
    c->items = count ? calloc((size_t)count, sizeof *c->items) : NULL;
    c->n = 0;
    for (int i = 0; i < count; i++) {
        if (!c->items || !items[i])
            continue;
        char *copy = strdup(items[i]);
        if (!copy)
            continue;
        c->items[c->n++] = copy;
    }
    completion_update(entry);
    return 0;
}

bool fdk_widget_entry_completing(const fdk_widget *entry)
{
    struct fdk_entry_completion *c = entry ? entry->completion : NULL;
    return c && c->popup && c->popup->visible;
}

/* after every edit: the validator's verdict and the completions */
void fdk__entry_edited(fdk_widget *e)
{
    e->valid = !e->validator || e->validator(e, e->text, e->validator_user);
    completion_update(e);
}

/* ---- the search field and the date and time entries ---- */

static void search_cleared(fdk_widget *button, void *user)
{
    (void)button;
    fdk_widget *entry = user;
    fdk_widget_set_text(entry, "");
    fdk_widget_focus(entry);
}

fdk_widget *fdk_widget_search_field_new(fdk_widget *parent, const char *placeholder)
{
    if (!parent) {
        fdk__set_error("search field: no parent");
        return NULL;
    }
    fdk_widget *row = fdk_widget_add(parent, FDK_W_FLOW);
    if (!row)
        return NULL;
    fdk_widget *entry = fdk_widget_add(row, FDK_W_ENTRY);
    if (!entry)
        return NULL;
    fdk_widget_set_placeholder(entry, placeholder ? placeholder : "Search\xE2\x80\xA6");
    fdk_widget_set_size(entry, 180, 0);
    fdk_widget *clear = fdk_widget_add(row, FDK_W_BUTTON);
    if (clear) {
        fdk_widget_set_text(clear, "Clear");
        fdk_widget_handlers h = { 0 };
        h.on_click = search_cleared;
        fdk_widget_set_handlers(clear, &h, entry);
    }
    return entry;
}

static bool date_valid(fdk_widget *entry, const char *text, void *user)
{
    (void)entry;
    (void)user;
    if (!fdk_widget_entry_mask_complete(entry))
        return true; /* still being typed: no verdict yet */
    int y, m, d;
    if (sscanf(text, "%4d-%2d-%2d", &y, &m, &d) != 3)
        return false;
    static const int days[] = { 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12 || d < 1)
        return false;
    if (d > days[m - 1])
        return false;
    if (m == 2 && d == 29 && (y % 4 != 0 || (y % 100 == 0 && y % 400 != 0)))
        return false;
    return true;
}

static bool time_valid(fdk_widget *entry, const char *text, void *user)
{
    (void)entry;
    (void)user;
    if (!fdk_widget_entry_mask_complete(entry))
        return true;
    int h, m, s;
    if (sscanf(text, "%2d:%2d:%2d", &h, &m, &s) != 3)
        return false;
    return h < 24 && m < 60 && s < 60;
}

fdk_widget *fdk_widget_date_entry_new(fdk_widget *parent)
{
    fdk_widget *entry = parent ? fdk_widget_add(parent, FDK_W_ENTRY) : NULL;
    if (!entry) {
        fdk__set_error("date entry: no parent");
        return NULL;
    }
    fdk_widget_entry_set_mask(entry, "####-##-##");
    fdk_widget_entry_set_validator(entry, date_valid, NULL);
    fdk_widget_set_size(entry, 120, 0);
    return entry;
}

fdk_widget *fdk_widget_time_entry_new(fdk_widget *parent)
{
    fdk_widget *entry = parent ? fdk_widget_add(parent, FDK_W_ENTRY) : NULL;
    if (!entry) {
        fdk__set_error("time entry: no parent");
        return NULL;
    }
    fdk_widget_entry_set_mask(entry, "##:##:##");
    fdk_widget_entry_set_validator(entry, time_valid, NULL);
    fdk_widget_set_size(entry, 100, 0);
    return entry;
}

/* the entry is going: its popup and candidates go with it */
void fdk__entry_completion_free(fdk_widget *e);
void fdk__entry_completion_free(fdk_widget *e)
{
    struct fdk_entry_completion *c = e->completion;
    if (!c)
        return;
    if (c->popup)
        fdk_widget_destroy(c->popup);
    for (int i = 0; i < c->n; i++)
        free(c->items[i]);
    free(c->items);
    free(c->matches);
    free(c);
    e->completion = NULL;
}
