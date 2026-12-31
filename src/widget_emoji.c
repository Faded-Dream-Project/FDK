/*
 * widget_emoji.c — the emoji chooser: a popup grid of the emoji this
 * build ships, eight to a row, with a name filter and a group filter.
 * The emoji are drawn as text through the default font (the text
 * engine's fallback finds an emoji font of the system; a colour font
 * shows them in colour). A choice fires on_menu with the emoji's index
 * into the full list and closes the popup.
 */
#include "widget_internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* the emoji: UTF-8 text, a name and a group */
typedef struct {
    const char *text;
    const char *name;
    fdk_emoji_group group;
} fdk_emoji;

static const fdk_emoji emoji_table[] = {
    { "\xF0\x9F\x98\x80", "grinning face", 0 },
    { "\xF0\x9F\x98\x82", "face with tears of joy", 0 },
    { "\xF0\x9F\x98\x8D", "smiling face with heart eyes", 0 },
    { "\xF0\x9F\x98\x8E", "smiling face with sunglasses", 0 },
    { "\xF0\x9F\x98\x8C", "winking face", 0 },
    { "\xF0\x9F\x98\xA0", "angry face", 0 },
    { "\xF0\x9F\x98\xB4", "sleeping face", 0 },
    { "\xF0\x9F\x98\x8C", "relieved face", 0 },
    { "\xF0\x9F\x98\xB1", "face screaming in fear", 0 },
    { "\xF0\x9F\xA4\x94", "thinking face", 0 },
    { "\xF0\x9F\x98\xB7", "face with medical mask", 0 },
    { "\xF0\x9F\xA4\xA2", "nauseated face", 0 },
    { "\xF0\x9F\x91\x8B", "waving hand", 1 },
    { "\xF0\x9F\x91\x8D", "thumbs up", 1 },
    { "\xF0\x9F\x91\x8E", "thumbs down", 1 },
    { "\xF0\x9F\x91\x8F", "clapping hands", 1 },
    { "\xF0\x9F\x99\x8F", "folded hands", 1 },
    { "\xF0\x9F\x92\xAA", "flexed biceps", 1 },
    { "\xF0\x9F\x91\xA4", "bust in silhouette", 1 },
    { "\xF0\x9F\x91\xAA", "family", 1 },
    { "\xF0\x9F\x91\xB6", "baby", 1 },
    { "\xF0\x9F\xA7\x92", "child", 1 },
    { "\xF0\x9F\x91\xA9", "woman", 1 },
    { "\xF0\x9F\x91\xA8", "man", 1 },
    { "\xF0\x9F\x90\xB6", "dog face", 2 },
    { "\xF0\x9F\x90\xB1", "cat face", 2 },
    { "\xF0\x9F\x90\xAD", "mouse face", 2 },
    { "\xF0\x9F\x90\xB9", "hamster face", 2 },
    { "\xF0\x9F\x90\xB0", "rabbit face", 2 },
    { "\xF0\x9F\x90\xBB", "bear face", 2 },
    { "\xF0\x9F\xA6\x85", "eagle", 2 },
    { "\xF0\x9F\x90\xAF", "cow face", 2 },
    { "\xF0\x9F\x90\xB7", "pig face", 2 },
    { "\xF0\x9F\xA6\x89", "eagle", 2 },
    { "\xF0\x9F\xA6\x89", "owl", 2 },
    { "\xF0\x9F\xA6\x8B", "butterfly", 2 },
    { "\xF0\x9F\x90\xA2", "turtle", 2 },
    { "\xF0\x9F\x90\x8D", "snake", 2 },
    { "\xF0\x9F\x90\x9F", "fish", 2 },
    { "\xF0\x9F\x90\x99", "octopus", 2 },
    { "\xF0\x9F\x8D\x8E", "red apple", 3 },
    { "\xF0\x9F\x8D\x8B", "lemon", 3 },
    { "\xF0\x9F\x8D\x8C", "banana", 3 },
    { "\xF0\x9F\x8D\x89", "watermelon", 3 },
    { "\xF0\x9F\x8D\x87", "grapes", 3 },
    { "\xF0\x9F\x8D\x93", "strawberry", 3 },
    { "\xF0\x9F\x8D\x9E", "bread", 3 },
    { "\xF0\x9F\xA7\x80", "cheese wedge", 3 },
    { "\xF0\x9F\x8D\x94", "hamburger", 3 },
    { "\xF0\x9F\x8D\x95", "pizza", 3 },
    { "\xF0\x9F\x8C\xAD", "hot dog", 3 },
    { "\xF0\x9F\x8C\xAE", "taco", 3 },
    { "\xF0\x9F\x8D\x9A", "cooked rice", 3 },
    { "\xF0\x9F\x8D\x9C", "noodles", 3 },
    { "\xE2\x98\x95", "hot beverage", 3 },
    { "\xF0\x9F\x8D\xB5", "teacup", 3 },
    { "\xF0\x9F\x8D\xBA", "beer mug", 3 },
    { "\xF0\x9F\x8D\xB7", "wine glass", 3 },
    { "\xF0\x9F\x8D\xA6", "ice cream", 3 },
    { "\xF0\x9F\x8D\xB0", "shortcake", 3 },
    { "\xE2\x9A\xBD", "soccer ball", 4 },
    { "\xF0\x9F\x8F\x80", "basketball", 4 },
    { "\xF0\x9F\x8E\xBE", "tennis", 4 },
    { "\xF0\x9F\x8F\x88", "american football", 4 },
    { "\xE2\x9A\xBE", "baseball", 4 },
    { "\xF0\x9F\x8E\xAF", "direct hit", 4 },
    { "\xF0\x9F\x8E\xAE", "video game", 4 },
    { "\xF0\x9F\x8E\xB9", "musical keyboard", 4 },
    { "\xF0\x9F\x8E\xB7", "saxophone", 4 },
    { "\xF0\x9F\x8E\xB8", "guitar", 4 },
    { "\xF0\x9F\x8E\xA7", "headphone", 4 },
    { "\xF0\x9F\x8E\xA4", "microphone", 4 },
    { "\xF0\x9F\x9A\x80", "rocket", 5 },
    { "\xE2\x9C\x88", "airplane", 5 },
    { "\xF0\x9F\x9A\x81", "helicopter", 5 },
    { "\xF0\x9F\x9A\x97", "automobile", 5 },
    { "\xF0\x9F\x9A\x95", "taxi", 5 },
    { "\xF0\x9F\x9A\x82", "locomotive", 5 },
    { "\xF0\x9F\x9A\xB2", "bicycle", 5 },
    { "\xF0\x9F\x9A\xA2", "ship", 5 },
    { "\xF0\x9F\x9B\xA3", "seat", 5 },
    { "\xE2\x9B\xBD", "fuel pump", 5 },
    { "\xF0\x9F\x97\xBA", "world map", 5 },
    { "\xE2\x9B\xB1", "umbrella", 5 },
    { "\xF0\x9F\x93\xB1", "mobile phone", 6 },
    { "\xF0\x9F\x92\xBB", "laptop computer", 6 },
    { "\xF0\x9F\x93\xB7", "camera", 6 },
    { "\xF0\x9F\x92\xA1", "light bulb", 6 },
    { "\xF0\x9F\x94\x92", "locked with key", 6 },
    { "\xF0\x9F\x94\x91", "key", 6 },
    { "\xF0\x9F\x92\xBC", "briefcase", 6 },
    { "\xF0\x9F\x93\x9D", "memo", 6 },
    { "\xE2\x9C\x82", "scissors", 6 },
    { "\xF0\x9F\x93\x8C", "pushpin", 6 },
    { "\xE2\x8F\xB0", "alarm clock", 6 },
    { "\xF0\x9F\x93\x9E", "telephone", 6 },
    { "\xF0\x9F\x92\x8E", "gem stone", 7 },
    { "\xE2\x9D\xA4", "red heart", 7 },
    { "\xF0\x9F\x92\x9B", "yellow heart", 7 },
    { "\xF0\x9F\x92\x99", "blue heart", 7 },
    { "\xF0\x9F\x92\x9A", "green heart", 7 },
    { "\xE2\xAD\x90", "star", 7 },
    { "\xE2\x9A\xA0", "warning", 7 },
    { "\xE2\x9C\x94", "check mark", 7 },
    { "\xE2\x9D\x8C", "cross mark", 7 },
    { "\xE2\x9D\x93", "question mark", 7 },
    { "\xE2\x9D\x95", "exclamation mark", 7 },
    { "\xF0\x9F\x92\xAF", "hundred points", 7 },
};

/* the chooser's state: the emoji it shows, by index into the table */
typedef struct fdk_emoji {
    int *shown;
    int n_shown;
    char *filter;
    int group;          /* -1: every group */
    int hover, current; /* the cell under the pointer, the keyboard's */
    int pressed;
} fdk_emoji_state;

#define EMOJI_PER_ROW 8

int fdk_widget_emoji_count(void)
{
    return (int)(sizeof emoji_table / sizeof emoji_table[0]);
}

const char *fdk_widget_emoji_text(int index)
{
    return index >= 0 && index < fdk_widget_emoji_count() ? emoji_table[index].text : "";
}

const char *fdk_widget_emoji_name(int index)
{
    return index >= 0 && index < fdk_widget_emoji_count() ? emoji_table[index].name : "";
}

fdk_emoji_group fdk_widget_emoji_group_of(int index)
{
    return index >= 0 && index < fdk_widget_emoji_count() ? emoji_table[index].group
                                                          : FDK_EMOJI_SMILEYS;
}

static fdk_emoji_state *emoji_of(const fdk_widget *w)
{
    if (!w || !w->emoji)
        return NULL;
    return w->emoji;
}

static fdk_emoji_state *emoji_new(fdk_widget *w)
{
    if (w->emoji)
        return w->emoji;
    fdk_emoji_state *e = calloc(1, sizeof *e);
    if (!e)
        return NULL;
    e->group = -1;
    e->hover = e->current = -1;
    w->emoji = e;
    return e;
}

void fdk__emoji_destroy(fdk_widget *w);
void fdk__emoji_destroy(fdk_widget *w)
{
    if (!w->emoji)
        return;
    free(w->emoji->shown);
    free(w->emoji->filter);
    free(w->emoji);
    w->emoji = NULL;
}

/* a case-insensitive substring search (portable: no strcasestr) */
static bool name_has(const char *name, const char *part)
{
    for (; *name; name++) {
        size_t i = 0;
        while (part[i] && tolower((unsigned char)name[i]) == tolower((unsigned char)part[i])
               && name[i])
            i++;
        if (!part[i])
            return true;
    }
    return !*part;
}

/* which emoji the chooser shows now: every one, a group's, or the
 * names containing the filter */
static void emoji_refilter(fdk_widget *w)
{
    fdk_emoji_state *e = emoji_new(w);
    if (!e)
        return;
    int total = fdk_widget_emoji_count();
    int *shown = realloc(e->shown, (size_t)total * sizeof *shown);
    if (!shown) {
        e->n_shown = 0;
        return;
    }
    e->shown = shown;
    e->n_shown = 0;
    for (int i = 0; i < total; i++) {
        if (e->group >= 0 && (int)emoji_table[i].group != e->group)
            continue;
        if (e->filter && *e->filter && !name_has(emoji_table[i].name, e->filter))
            continue;
        shown[e->n_shown++] = i;
    }
    if (e->current >= e->n_shown)
        e->current = e->n_shown - 1;
    fdk__w_mark_dirty(w);
}

void fdk_widget_emoji_chooser_set_filter(fdk_widget *w, const char *text)
{
    if (!w || w->type != FDK_W_EMOJICHOOSER)
        return;
    fdk_emoji_state *e = emoji_new(w);
    if (!e)
        return;
    char *copy = text && *text ? strdup(text) : NULL;
    free(e->filter);
    e->filter = copy;
    emoji_refilter(w);
    fdk__w_layout_root(w->win);
}

void fdk_widget_emoji_chooser_set_group(fdk_widget *w, int group)
{
    if (!w || w->type != FDK_W_EMOJICHOOSER)
        return;
    fdk_emoji_state *e = emoji_new(w);
    if (!e)
        return;
    e->group = group >= 0 && group <= FDK_EMOJI_FLAGS ? group : -1;
    emoji_refilter(w);
    fdk__w_layout_root(w->win);
}

int fdk_widget_emoji_chooser_count(const fdk_widget *w)
{
    fdk_emoji_state *e = w && w->type == FDK_W_EMOJICHOOSER ? emoji_of(w) : NULL;
    return e ? e->n_shown : 0;
}

const char *fdk_widget_emoji_chooser_emoji(int index)
{
    return fdk_widget_emoji_text(index);
}

const char *fdk_widget_emoji_chooser_name(int index)
{
    return fdk_widget_emoji_name(index);
}

/* the cell's square for a shown position */
static void emoji_cell(fdk_widget *w, const fdk_theme *t, int pos, int *x, int *y, int *size)
{
    *size = t->font_size * 2 + 8;
    int col = pos % EMOJI_PER_ROW, row = pos / EMOJI_PER_ROW;
    *x = w->x + t->pad + col * *size;
    *y = w->y + t->pad + row * *size;
}

static int emoji_rows(int n)
{
    return (n + EMOJI_PER_ROW - 1) / EMOJI_PER_ROW;
}

/* the shown position at a point (-1: none) */
static int emoji_at(fdk_widget *w, const fdk_theme *t, int px, int py)
{
    fdk_emoji_state *e = emoji_of(w);
    if (!e)
        return -1;
    int size = t->font_size * 2 + 8;
    int col = (px - w->x - t->pad) / size, row = (py - w->y - t->pad) / size;
    if (col < 0 || col >= EMOJI_PER_ROW || row < 0)
        return -1;
    int pos = row * EMOJI_PER_ROW + col;
    return pos < e->n_shown ? pos : -1;
}

void fdk__emoji_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    fdk_emoji_state *e = emoji_new(w);
    if (e && !e->shown)
        emoji_refilter(w);
    int n = e ? e->n_shown : 0;
    int size = t->font_size * 2 + 8;
    *mw = w->fixed_w ? w->fixed_w : EMOJI_PER_ROW * size + t->pad * 2;
    *mh = emoji_rows(n) * size + t->pad * 2;
}

void fdk__emoji_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font)
{
    fdk_emoji_state *e = emoji_of(w);
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
    fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
    if (!e || !font)
        return;
    int rows = (w->h - t->pad * 2) / (t->font_size * 2 + 8);
    int size = t->font_size * 2 + 8;
    for (int pos = 0; pos < e->n_shown; pos++) {
        int x, y, s;
        emoji_cell(w, t, pos, &x, &y, &s);
        if ((y - w->y - t->pad) / size >= rows)
            break;
        bool hot = pos == e->hover || (e->current >= 0 && pos == e->current
                                       && fdk__w_wstate(w->win)
                                       && fdk__w_wstate(w->win)->focus == w);
        if (hot)
            fdk_canvas_fill_rect(cv, x, y, s, s, pos == e->pressed ? t->widget_bg_active
                                                                     : t->widget_bg_hover);
        fdk_canvas_draw_text(cv, font, x + 4, y + s / 2 + fdk_font_ascent(font) / 2,
                             emoji_table[e->shown[pos]].text, -1, t->text);
    }
}

bool fdk_widget_emoji_chooser_choose(fdk_widget *w, int index)
{
    if (!w || w->type != FDK_W_EMOJICHOOSER || index < 0 || index >= fdk_widget_emoji_count())
        return false;
    w->visible = false; /* a choice closes the popup */
    fdk__w_mark_dirty(w);
    if (w->handlers.on_menu)
        w->handlers.on_menu(w, index, w->user);
    return true;
}

bool fdk__emoji_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev)
{
    (void)win;
    fdk_emoji_state *e = emoji_new(w);
    if (!e)
        return false;
    fdk_theme t = fdk__w_theme_of(fdk__w_wstate(w->win));
    if (ev->type == FDK_EVENT_POINTER_MOTION) {
        int at = emoji_at(w, &t, ev->as.motion.x, ev->as.motion.y);
        if (at != e->hover) {
            e->hover = at;
            fdk__w_mark_dirty(w);
        }
        return false;
    }
    if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.button == 1) {
        int at = emoji_at(w, &t, ev->as.button.x, ev->as.button.y);
        if (ev->as.button.down) {
            e->pressed = at;
            fdk__w_mark_dirty(w);
            return true;
        }
        e->pressed = -1;
        if (at >= 0 && e->hover == at)
            fdk_widget_emoji_chooser_choose(w, e->shown[at]);
        fdk__w_mark_dirty(w);
        return true;
    }
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
        int n = e->n_shown;
        if (!n)
            return false;
        int cur = e->current < 0 ? 0 : e->current;
        switch (ev->as.key.sym) {
        case FDK_KEY_LEFT: cur = cur > 0 ? cur - 1 : 0; break;
        case FDK_KEY_RIGHT: cur = cur < n - 1 ? cur + 1 : n - 1; break;
        case FDK_KEY_UP: cur = cur - EMOJI_PER_ROW >= 0 ? cur - EMOJI_PER_ROW : cur; break;
        case FDK_KEY_DOWN: cur = cur + EMOJI_PER_ROW < n ? cur + EMOJI_PER_ROW : n - 1; break;
        case FDK_KEY_HOME: cur = 0; break;
        case FDK_KEY_END: cur = n - 1; break;
        case FDK_KEY_ENTER:
            fdk_widget_emoji_chooser_choose(w, e->shown[cur]);
            return true;
        case FDK_KEY_ESCAPE:
            w->visible = false;
            fdk__w_mark_dirty(w);
            return true;
        default:
            return false;
        }
        e->current = cur;
        fdk__w_mark_dirty(w);
        return true;
    }
    return false;
}

fdk_widget *fdk_emoji_chooser_popup(fdk_window *win, int x, int y)
{
    if (!win)
        return NULL;
    widget_win *ws = fdk__w_wstate(win);
    if (!ws || !ws->root)
        return NULL;
    fdk_widget *chooser = fdk_widget_add(ws->root, FDK_W_EMOJICHOOSER);
    if (!chooser)
        return NULL;
    fdk_widget_set_popup(chooser, true);
    fdk_widget_set_pos(chooser, x, y);
    /* clamp inside the window, as a menu does */
    fdk_theme t = fdk__w_theme_of(ws);
    int size = t.font_size * 2 + 8;
    int pw = EMOJI_PER_ROW * size + t.pad * 2;
    int rows = emoji_rows(fdk_widget_emoji_count());
    int ph = rows * size + t.pad * 2;
    fdk_canvas *cv = fdk_window_canvas(win);
    if (x + pw > (int)cv->w)
        chooser->x = (int)cv->w - pw - 1;
    if (y + ph > (int)cv->h)
        chooser->y = (int)cv->h - ph - 1;
    if (chooser->x < 0)
        chooser->x = 0;
    if (chooser->y < 0)
        chooser->y = 0;
    fdk_widget_focus(chooser);
    fdk__w_layout_root(win);
    return chooser;
}
