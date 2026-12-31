/*
 * widget_containers.c — the containers of the widget set's second
 * batch: the stack (one child at a time), the revealer (its child's
 * size while shown, nothing while hidden) and the form (rows of a
 * label and a field). They lay their children out themselves, as the
 * overlay and the flow do.
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------------- stack --- */

bool fdk_widget_stack_set_current(fdk_widget *stack, int index)
{
    if (!stack || stack->type != FDK_W_STACK || index < 0 || index >= stack->n_children)
        return false;
    for (int i = 0; i < stack->n_children; i++)
        stack->children[i]->visible = i == index;
    stack->selected_tab = index; /* the stack's current child */
    fdk__w_mark_dirty(stack);
    fdk__w_layout_root(stack->win);
    return true;
}

int fdk_widget_stack_current(const fdk_widget *stack)
{
    return stack && stack->type == FDK_W_STACK ? stack->selected_tab : -1;
}

int fdk_widget_stack_count(const fdk_widget *stack)
{
    return stack && stack->type == FDK_W_STACK ? stack->n_children : 0;
}

/* the stack's size: the largest child, the current one's when the
 * others are hidden by the stack itself */
static void stack_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    *mw = w->pad * 2;
    *mh = w->pad * 2;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible && i != w->selected_tab)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (cw + w->pad * 2 > *mw)
            *mw = cw + w->pad * 2;
        if (ch + w->pad * 2 > *mh)
            *mh = ch + w->pad * 2;
    }
}

static void stack_assign(fdk_widget *w)
{
    widget_win *ws = fdk__w_wstate(w->win);
    fdk_theme t = fdk__w_theme_of(ws);
    for (int i = 0; i < w->n_children; i++) {
        w->children[i]->visible = i == w->selected_tab; /* one page at a time */
        if (i == w->selected_tab)
            fdk__w_layout_child(w->children[i], w->x + w->pad, w->y + w->pad,
                                w->w - w->pad * 2, w->h - w->pad * 2);
    }
    (void)t;
}

/* ------------------------------------------------------------ revealer --- */

void fdk_widget_revealer_set_reveal_child(fdk_widget *revealer, bool reveal)
{
    if (!revealer || revealer->type != FDK_W_REVEALER)
        return;
    for (int i = 0; i < revealer->n_children; i++)
        revealer->children[i]->visible = reveal;
    revealer->checked = reveal; /* the revealed flag */
    fdk__w_mark_dirty(revealer);
    fdk__w_layout_root(revealer->win);
}

bool fdk_widget_revealer_reveal_child(const fdk_widget *revealer)
{
    return revealer && revealer->type == FDK_W_REVEALER && revealer->checked;
}

static void revealer_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    *mw = 0;
    *mh = 0;
    if (!w->checked)
        return;
    for (int i = 0; i < w->n_children; i++) {
        int cw = 0, ch = 0;
        fdk__w_widget_measure(w->children[i], t, &cw, &ch);
        if (cw > *mw)
            *mw = cw;
        if (ch > *mh)
            *mh = ch;
    }
}

/* ---------------------------------------------------------------- form --- */

int fdk_widget_form_add(fdk_widget *form, const char *label, fdk_widget *field)
{
    if (!form || form->type != FDK_W_FORM || !label) {
        fdk__set_error("form: not a form, or no label");
        return -1;
    }
    int n = form->n_children;
    if (field && (field->parent != form || n < 1 || form->children[n - 1] != field)) {
        fdk__set_error("form: the field must be the form's latest child");
        return -1;
    }
    fdk_widget *l = fdk_widget_add(form, FDK_W_LABEL);
    if (!l)
        return -1;
    fdk_widget_set_text(l, label);
    if (field) { /* the label goes before the field that was just added */
        form->children[n - 1] = l;
        form->children[n] = field;
    }
    fdk__w_layout_root(form->win);
    return n / 2;
}

int fdk_widget_form_add_row(fdk_widget *form, fdk_widget *widget)
{
    if (!form || form->type != FDK_W_FORM || !widget || widget->parent != form) {
        fdk__set_error("form: not a form, or the widget is not its child");
        return -1;
    }
    fdk_widget_set_user_data(widget, (void *)(intptr_t)1); /* spans the row */
    fdk__w_layout_root(form->win);
    return (form->n_children - 1) / 2;
}

/* the widest label */
static int form_label_width(fdk_widget *w, const fdk_theme *t)
{
    int width = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (fdk_widget_get_user_data(c))
            continue; /* a row that spans */
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (cw > width)
            width = cw;
    }
    return width;
}

static void form_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    int labels = form_label_width(w, t);
    int y = w->pad, x = 0, row_h = 0, widest = 0;
    *mh = w->pad;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        bool spans = fdk_widget_get_user_data(c) != NULL;
        if (spans) {
            if (x) { /* the row before ends */
                y += row_h + t->spacing;
                row_h = 0;
                x = 0;
            }
            y += ch + t->spacing;
            if (cw > widest)
                widest = cw;
            continue;
        }
        /* a label starts a row; a field ends it */
        if (c->type == FDK_W_LABEL && !x) {
            x = labels;
            row_h = ch;
        } else {
            x += cw + t->spacing;
            if (ch > row_h)
                row_h = ch;
            if (x > widest)
                widest = x;
            x = 0;
            y += row_h + t->spacing;
        }
    }
    *mh = y + w->pad;
    *mw = widest + labels + w->pad * 2 + t->spacing;
}

static void form_assign(fdk_widget *w)
{
    widget_win *ws = fdk__w_wstate(w->win);
    fdk_theme t = fdk__w_theme_of(ws);
    int labels = form_label_width(w, &t);
    int inner_w = w->w - w->pad * 2;
    int label_col = labels + t.spacing < inner_w - 60 ? labels : (inner_w * 2 / 5);
    int y = w->y + w->pad;
    int row_h = 0, open = 0; /* the field of an open row */
    fdk_widget *field = NULL;
    int field_x = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, &t, &cw, &ch);
        if (fdk_widget_get_user_data(c)) { /* a spanning row */
            if (open) {
                fdk__w_layout_child(field, field_x, y, w->x + w->w - w->pad - field_x, row_h);
                y += row_h + t.spacing;
                open = 0;
            }
            fdk__w_layout_child(c, w->x + w->pad, y, inner_w, ch);
            y += ch + t.spacing;
            continue;
        }
        if (c->type == FDK_W_LABEL && !open) {
            fdk__w_layout_child(c, w->x + w->pad, y, label_col, ch);
            row_h = ch;
            field = NULL;
            field_x = w->x + w->pad + label_col + t.spacing;
            open = 1;
            continue;
        }
        if (open) { /* the field */
            if (ch > row_h)
                row_h = ch;
            fdk__w_layout_child(c, field_x, y, w->x + w->w - w->pad - field_x, ch);
            y += row_h + t.spacing;
            open = 0;
        }
    }
    (void)field;
}

/* ------------------------------------------------------ measure/assign --- */

void fdk__containers_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    switch (w->type) {
    case FDK_W_STACK:
        stack_measure(w, t, mw, mh);
        break;
    case FDK_W_REVEALER:
        revealer_measure(w, t, mw, mh);
        break;
    case FDK_W_FORM:
        form_measure(w, t, mw, mh);
        break;
    default:
        break;
    }
}

void fdk__containers_assign(fdk_widget *w)
{
    switch (w->type) {
    case FDK_W_STACK:
        stack_assign(w);
        break;
    case FDK_W_REVEALER:
        for (int i = 0; i < w->n_children; i++) {
            w->children[i]->visible = w->checked;
            if (w->checked)
                fdk__w_layout_child(w->children[i], w->x, w->y, w->w, w->h);
        }
        break;
    case FDK_W_FORM:
        form_assign(w);
        break;
    default:
        break;
    }
}
