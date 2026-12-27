/*
 * shortcut.c — the Phase 2 shortcut engine.
 *
 * The accelerator list in app.c (fdk_app_add_accelerator) handles one
 * stroke per binding at application scope. This engine is the full
 * retrofit: chains of strokes ("Ctrl+X Ctrl+S"), alternative bindings
 * for one action (add the action again with a different spec),
 * application, window and widget scopes with widget > window >
 * application precedence (later registrations shadow earlier ones
 * within the same scope), exact-duplicate conflict reporting,
 * removal and rebinding for user remapping, a key recorder that
 * turns live presses into a binding spec, and platform-specific key
 * names for display (Ctrl is "Cmd" on Apple, "Ctrl" on X11/Win32;
 * Logo is "Cmd" on Apple, "Win" on Windows, "Super" on X11).
 *
 * Dispatch is a pure state machine: no platform round trips, no
 * event loop. A chain stays alive until the timeout (default 1s,
 * settable), the next stroke misses every live candidate (that key
 * then falls through to single-stroke bindings) or an explicit reset
 * (focus loss). out_action tells the caller what happened: consumed
 * with no action means a chain is in progress.
 *
 * Actions are strings, so the map works standalone; when created
 * with an app, dispatch activates the bound action on the app's
 * action group directly (the public fdk_action_group API).
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct stroke {
    unsigned mods;
    uint32_t codepoint;   /* printable key, lowercase */
    fdk_key sym;          /* non-printable key */
} stroke;

typedef struct binding {
    char *action;
    fdk_shortcut_scope scope;
    fdk_window *window;   /* FDK_SCOPE_WINDOW target */
    fdk_widget *widget;   /* FDK_SCOPE_WIDGET target */
    unsigned n;
    stroke strokes[FDK_SHORTCUT_MAX_STROKES];
    struct binding *next; /* append order: newest last */
    struct binding *chain_next; /* the live chain's transient list */
} binding;

struct fdk_shortcut_map {
    fdk_app *app;         /* optional: activate actions on dispatch */
    binding *head, *tail;
    /* the live chain: bindings matching the fed strokes, in
     * registration order through chain_next */
    binding *pending;
    unsigned pending_len; /* strokes matched so far */
    uint64_t deadline;
    unsigned timeout_ms;
};

struct fdk_shortcut_recorder {
    bool multi;
    stroke strokes[FDK_SHORTCUT_MAX_STROKES];
    unsigned n;
    bool done;           /* a completed recording: the next feed
                          * starts a fresh one */
    uint64_t deadline;
    unsigned timeout_ms;
};

/* ------------------------------------------------------------ parsing -- */

static const struct {
    const char *name;
    fdk_key key;
} key_names[] = {
    { "Escape", FDK_KEY_ESCAPE }, { "Return", FDK_KEY_ENTER },
    { "Enter", FDK_KEY_ENTER }, { "BackSpace", FDK_KEY_BACKSPACE },
    { "Tab", FDK_KEY_TAB }, { "Space", FDK_KEY_SPACE },
    { "Left", FDK_KEY_LEFT }, { "Up", FDK_KEY_UP },
    { "Right", FDK_KEY_RIGHT }, { "Down", FDK_KEY_DOWN },
    { "Home", FDK_KEY_HOME }, { "End", FDK_KEY_END },
    { "PageUp", FDK_KEY_PAGE_UP }, { "PageDown", FDK_KEY_PAGE_DOWN },
    { "Delete", FDK_KEY_DELETE },
    { "F1", FDK_KEY_F1 }, { "F2", FDK_KEY_F2 }, { "F3", FDK_KEY_F3 },
    { "F4", FDK_KEY_F4 }, { "F5", FDK_KEY_F5 }, { "F6", FDK_KEY_F6 },
    { "F7", FDK_KEY_F7 }, { "F8", FDK_KEY_F8 }, { "F9", FDK_KEY_F9 },
    { "F10", FDK_KEY_F10 }, { "F11", FDK_KEY_F11 }, { "F12", FDK_KEY_F12 },
};

/* one stroke: "Ctrl+Shift+X" -> mods + key. False when unparsable. */
static bool parse_stroke(const char *spec, stroke *out,
                         char *err, size_t err_cap)
{
    out->mods = 0;
    out->codepoint = 0;
    out->sym = FDK_KEY_NONE;
    char *copy = strdup(spec);
    if (!copy)
        return false;
    bool ok = false;
    char *save = NULL;
    for (char *tok = strtok_r(copy, "+", &save); tok;
         tok = strtok_r(NULL, "+", &save)) {
        if (!strcmp(tok, "Ctrl") || !strcmp(tok, "Control"))
            out->mods |= FDK_MOD_CTRL;
        else if (!strcmp(tok, "Shift"))
            out->mods |= FDK_MOD_SHIFT;
        else if (!strcmp(tok, "Alt") || !strcmp(tok, "Option"))
            out->mods |= FDK_MOD_ALT;
        else if (!strcmp(tok, "Super") || !strcmp(tok, "Logo")
                 || !strcmp(tok, "Cmd"))
            out->mods |= FDK_MOD_LOGO;
        else if (strlen(tok) == 1 && tok[0] >= 'a' && tok[0] <= 'z')
            out->codepoint = (uint32_t)tok[0];
        else if (strlen(tok) == 1 && tok[0] >= 'A' && tok[0] <= 'Z')
            out->codepoint = (uint32_t)(tok[0] - 'A' + 'a');
        else if (strlen(tok) == 1 && tok[0] >= '0' && tok[0] <= '9')
            out->codepoint = (uint32_t)tok[0];
        else {
            bool found = false;
            for (size_t i = 0; i < sizeof key_names
                 / sizeof key_names[0]; i++)
                if (!strcmp(tok, key_names[i].name)) {
                    out->sym = key_names[i].key;
                    found = true;
                    break;
                }
            if (!found) {
                snprintf(err, err_cap, "unknown key \"%s\"", tok);
                goto out;
            }
        }
    }
    ok = out->codepoint != 0 || out->sym != FDK_KEY_NONE;
    if (!ok)
        snprintf(err, err_cap, "no key in \"%s\"", spec);
out:
    free(copy);
    return ok;
}

/* render one stroke back to a spec ("Ctrl+Shift+X"); modifiers in a
 * stable order, the platform's names when display is set */
static size_t render_stroke(const stroke *s, bool display, char *out,
                            size_t cap)
{
#if defined(_WIN32) && !defined(__APPLE__)
    (void)display; /* every modifier has a fixed name there */
#endif
    if (!cap)
        return 0;
    size_t o = 0;
    if (s->mods & FDK_MOD_CTRL) {
#if defined(__APPLE__)
        const char *n = display ? "Cmd" : "Ctrl";
#else
        const char *n = "Ctrl";
#endif
        o += (size_t)snprintf(out + o, cap - o, "%s+", n);
    }
    if (s->mods & FDK_MOD_ALT) {
#if defined(__APPLE__)
        const char *n = display ? "Option" : "Alt";
#else
        const char *n = "Alt";
#endif
        o += (size_t)snprintf(out + o, cap - o, "%s+", n);
    }
    if (s->mods & FDK_MOD_SHIFT)
        o += (size_t)snprintf(out + o, cap - o, "Shift+");
    if (s->mods & FDK_MOD_LOGO) {
#if defined(__APPLE__)
        const char *n = "Cmd";
#elif defined(_WIN32)
        const char *n = "Win";
#else
        const char *n = display ? "Super" : "Logo";
#endif
        o += (size_t)snprintf(out + o, cap - o, "%s+", n);
    }
    if (s->codepoint)
        o += (size_t)snprintf(out + o, cap - o, "%c",
                              (int)s->codepoint);
    else
        for (size_t i = 0; i < sizeof key_names / sizeof key_names[0];
             i++)
            if (s->sym == key_names[i].key) {
                o += (size_t)snprintf(out + o, cap - o, "%s",
                                      key_names[i].name);
                break;
            }
    return o;
}

/* split a spec into strokes on whitespace; false when any stroke is
 * bad or the chain is too long */
static bool parse_spec(const char *spec, stroke strokes[],
                       unsigned *n, char *err, size_t err_cap)
{
    *n = 0;
    char *copy = strdup(spec);
    if (!copy)
        return false;
    bool ok = false;
    char *save = NULL;
    for (char *tok = strtok_r(copy, " \t", &save); tok;
         tok = strtok_r(NULL, " \t", &save)) {
        if (*n == FDK_SHORTCUT_MAX_STROKES) {
            snprintf(err, err_cap, "more than %d strokes",
                     FDK_SHORTCUT_MAX_STROKES);
            goto out;
        }
        if (!parse_stroke(tok, &strokes[(*n)++], err, err_cap))
            goto out;
    }
    ok = *n > 0;
    if (!ok)
        snprintf(err, err_cap, "empty binding");
out:
    free(copy);
    return ok;
}

static bool stroke_matches(const stroke *s, uint32_t codepoint,
                           fdk_key sym, unsigned mods)
{
    if (s->mods != mods)
        return false;
    if (s->codepoint) {
        uint32_t cp = codepoint;
        if (cp >= 'A' && cp <= 'Z')
            cp = cp - 'A' + 'a';
        return cp == s->codepoint;
    }
    return s->sym != FDK_KEY_NONE && s->sym == sym;
}

static bool stroke_equal(const stroke *a, const stroke *b)
{
    return a->mods == b->mods && a->codepoint == b->codepoint
           && a->sym == b->sym;
}

/* --------------------------------------------------------------- life -- */

fdk_shortcut_map *fdk_shortcut_map_new(fdk_app *app)
{
    fdk_shortcut_map *map = calloc(1, sizeof(*map));
    if (!map)
        return NULL;
    map->app = app;
    map->timeout_ms = 1000;
    return map;
}

void fdk_shortcut_map_free(fdk_shortcut_map *map)
{
    if (!map)
        return;
    binding *b = map->head;
    while (b) {
        binding *next = b->next;
        free(b->action);
        free(b);
        b = next;
    }
    free(map);
}

void fdk_shortcut_map_set_timeout(fdk_shortcut_map *map,
                                  unsigned ms)
{
    if (map && ms > 0)
        map->timeout_ms = ms;
}

static int scope_rank(fdk_shortcut_scope scope)
{
    return scope == FDK_SCOPE_WIDGET ? 2
         : scope == FDK_SCOPE_WINDOW ? 1 : 0;
}

/* the binding applies to this dispatch context? */
static bool scope_covers(const binding *b, fdk_window *win,
                        fdk_widget *widget)
{
    if (b->scope == FDK_SCOPE_WIDGET)
        return widget != NULL && b->widget == widget;
    if (b->scope == FDK_SCOPE_WINDOW)
        return win != NULL && b->window == win;
    return true; /* application scope */
}

int fdk_shortcut_map_add(fdk_shortcut_map *map, const char *action,
                         const char *spec, fdk_shortcut_scope scope,
                         fdk_window *window, fdk_widget *widget)
{
    if (!map || !action || !spec || !*action) {
        fdk__set_error("fdk_shortcut_map_add: bad argument");
        return -1;
    }
    if (scope == FDK_SCOPE_WINDOW && !window) {
        fdk__set_error("fdk_shortcut_map_add: window scope needs a "
                       "window");
        return -1;
    }
    if (scope == FDK_SCOPE_WIDGET && !widget) {
        fdk__set_error("fdk_shortcut_map_add: widget scope needs a "
                       "widget");
        return -1;
    }
    char err[128];
    stroke strokes[FDK_SHORTCUT_MAX_STROKES];
    unsigned n;
    if (!parse_spec(spec, strokes, &n, err, sizeof err)) {
        fdk__set_error("fdk_shortcut_map_add: %s in \"%s\"", err,
                       spec);
        return -1;
    }
    binding *b = calloc(1, sizeof(*b));
    if (!b || !(b->action = strdup(action))) {
        free(b);
        fdk__set_error("fdk_shortcut_map_add: out of memory");
        return -1;
    }
    b->scope = scope;
    b->window = window;
    b->widget = widget;
    b->n = n;
    memcpy(b->strokes, strokes, sizeof strokes);
    if (map->tail)
        map->tail->next = b;
    else
        map->head = b;
    map->tail = b;
    return 0;
}

/* drop the bindings of an action (optionally only one exact spec);
 * returns how many were removed, or -1 on a bad argument */
static int map_remove(fdk_shortcut_map *map, const char *action,
                      const char *only_spec)
{
    if (!map || !action)
        return -1;
    stroke only[FDK_SHORTCUT_MAX_STROKES];
    unsigned only_n = 0;
    if (only_spec) {
        char err[128];
        if (!parse_spec(only_spec, only, &only_n, err, sizeof err))
            return -1;
    }
    int removed = 0;
    binding **link = &map->head;
    while (*link) {
        binding *b = *link;
        bool match = !strcmp(b->action, action);
        if (match && only_spec) {
            match = b->n == only_n;
            for (unsigned i = 0; match && i < only_n; i++)
                match = stroke_equal(&b->strokes[i], &only[i]);
        }
        if (match) {
            *link = b->next;
            free(b->action);
            free(b);
            removed++;
        } else {
            link = &b->next;
        }
    }
    map->tail = NULL;
    for (binding *b = map->head; b; b = b->next)
        map->tail = b;
    return removed;
}

int fdk_shortcut_map_remove(fdk_shortcut_map *map, const char *action)
{
    return map_remove(map, action, NULL);
}

int fdk_shortcut_map_rebind(fdk_shortcut_map *map, const char *action,
                            const char *new_spec,
                            fdk_shortcut_scope scope,
                            fdk_window *window, fdk_widget *widget)
{
    if (!map || !action || !new_spec)
        return -1;
    map_remove(map, action, NULL);
    return fdk_shortcut_map_add(map, action, new_spec, scope, window,
                                widget);
}

/* --------------------------------------------------------- conflicts -- */

/* do the two bindings trigger on the same strokes in scopes that
 * overlap (either is the application, or the same window/widget)? */
static bool bindings_conflict(const binding *a, const binding *b)
{
    if (a->n != b->n)
        return false;
    for (unsigned i = 0; i < a->n; i++)
        if (!stroke_equal(&a->strokes[i], &b->strokes[i]))
            return false;
    if (a->scope == FDK_SCOPE_APPLICATION
        || b->scope == FDK_SCOPE_APPLICATION)
        return true;
    if (a->scope == FDK_SCOPE_WINDOW)
        return b->scope == FDK_SCOPE_WINDOW
                   && a->window == b->window;
    if (a->scope == FDK_SCOPE_WIDGET)
        return b->scope == FDK_SCOPE_WIDGET
                   && a->widget == b->widget;
    return false;
}

int fdk_shortcut_map_conflicts(const fdk_shortcut_map *map,
                               size_t *count, char *out_spec,
                               size_t cap, const char **out_owner,
                               const char **out_shadowed)
{
    if (!map || !count)
        return -1;
    *count = 0;
    if (out_spec && cap)
        out_spec[0] = '\0';
    /* every pair where a later binding shadows an earlier one owned
     * by another action; the first pair is reported in detail */
    const binding *first = NULL, *second = NULL;
    for (const binding *b = map->head; b; b = b->next)
        for (const binding *c = map->head; c != b; c = c->next)
            if (strcmp(c->action, b->action)
                && bindings_conflict(c, b)) {
                (*count)++;
                if (!first) {
                    first = c;
                    second = b;
                }
            }
    if (first && out_owner && out_shadowed) {
        *out_owner = second->action;
        *out_shadowed = first->action;
    }
    if (first && out_spec && cap) {
        size_t o = 0;
        for (unsigned i = 0; i < second->n && o + 1 < cap; i++) {
            o += (size_t)snprintf(out_spec + o, cap - o, "%s",
                                  i ? " " : "");
            o += render_stroke(&second->strokes[i], false,
                               out_spec + o, cap - o);
        }
    }
    return *count > 0;
}

/* ---------------------------------------------------------- dispatch -- */

void fdk_shortcut_map_reset(fdk_shortcut_map *map)
{
    if (map) {
        map->pending = NULL;
        map->pending_len = 0;
    }
}

/* activate: with an app, through its action group; without, the
 * caller learns the action name. Always returns "consumed". */
static bool fire(fdk_shortcut_map *map, binding *b,
                 const char **out_action)
{
    if (out_action)
        *out_action = b->action;
    if (map->app) {
        fdk_action_group *group = fdk_app_actions(map->app);
        return group
                   && fdk_action_group_activate(group, b->action) == 0;
    }
    return true;
}

/* collect the bindings matching the next stroke of a chain, in
 * registration order; returns the list head through chain_next */
static binding *chain_narrow(fdk_shortcut_map *map, uint32_t codepoint,
                             fdk_key sym, unsigned mods)
{
    binding *head = NULL, **link = &head;
    for (binding *b = map->pending; b; b = b->chain_next)
        if (b->n > map->pending_len
            && stroke_matches(&b->strokes[map->pending_len],
                              codepoint, sym, mods)) {
            *link = b;
            link = &b->chain_next;
        }
    *link = NULL;
    return head;
}

bool fdk_shortcut_map_dispatch(fdk_shortcut_map *map,
                               uint32_t codepoint, fdk_key sym,
                               unsigned mods, fdk_window *win,
                               fdk_widget *widget,
                               const char **out_action)
{
    if (out_action)
        *out_action = NULL;
    if (!map)
        return false;
    /* the chain expires */
    if (map->pending && fdk_time_ms() > map->deadline)
        fdk_shortcut_map_reset(map);

    if (map->pending) {
        binding *alive = chain_narrow(map, codepoint, sym, mods);
        if (!alive) {
            /* no candidate takes this stroke: the chain dies and the
             * key falls through to the single-stroke bindings */
            fdk_shortcut_map_reset(map);
        } else {
            /* a completion is a candidate whose last stroke this is;
             * the best scope rank (then the newest, as the list is in
             * registration order and we keep >=) fires */
            binding *best = NULL;
            for (binding *b = alive; b; b = b->chain_next)
                if (b->n == map->pending_len + 1
                    && (!best || scope_rank(b->scope)
                                  >= scope_rank(best->scope)))
                    best = b;
            map->pending_len++;
            if (best && best->n == map->pending_len) {
                fdk_shortcut_map_reset(map);
                return fire(map, best, out_action);
            }
            map->pending = alive;
            map->deadline = fdk_time_ms() + map->timeout_ms;
            return true; /* mid-chain: consumed, no action yet */
        }
    }

    /* single strokes: in-scope candidates, highest scope rank, then
     * the newest registration wins */
    binding *best = NULL;
    for (binding *b = map->head; b; b = b->next) {
        if (b->n != 1 || !scope_covers(b, win, widget))
            continue;
        if (!stroke_matches(&b->strokes[0], codepoint, sym, mods))
            continue;
        if (!best || scope_rank(b->scope) >= scope_rank(best->scope))
            best = b;
    }
    if (best)
        return fire(map, best, out_action);

    /* chain starters: every in-scope binding sharing this first
     * stroke enters the chain together */
    binding *start = NULL, **link = &start;
    for (binding *b = map->head; b; b = b->next) {
        if (b->n < 2 || !scope_covers(b, win, widget))
            continue;
        if (!stroke_matches(&b->strokes[0], codepoint, sym, mods))
            continue;
        *link = b;
        link = &b->chain_next;
    }
    *link = NULL;
    if (start) {
        map->pending = start;
        map->pending_len = 1;
        map->deadline = fdk_time_ms() + map->timeout_ms;
        return true; /* consumed: the chain is open */
    }
    return false;
}

/* the matched prefix of the live chain, for status feedback; the
 * number of matched strokes, 0 when no chain is open */
int fdk_shortcut_map_pending(const fdk_shortcut_map *map, char *out,
                             size_t cap)
{
    if (!map || !out || !cap)
        return -1;
    out[0] = '\0';
    if (!map->pending)
        return 0;
    size_t o = 0;
    for (unsigned i = 0; i < map->pending_len && o + 1 < cap; i++) {
        char stroke_buf[64];
        render_stroke(&map->pending->strokes[i], false, stroke_buf,
                      sizeof stroke_buf);
        o += (size_t)snprintf(out + o, cap - o, "%s%s", i ? " " : "",
                              stroke_buf);
    }
    return (int)map->pending_len;
}

/* ------------------------------------------------------------ listing -- */

size_t fdk_shortcut_map_bindings(const fdk_shortcut_map *map,
                                 const char *action,
                                 char **specs, size_t cap)
{
    if (!map || !action || !specs)
        return 0;
    size_t n = 0;
    for (const binding *b = map->head; b && n < cap; b = b->next) {
        if (strcmp(b->action, action))
            continue;
        char *spec = malloc(256);
        if (!spec)
            break;
        size_t o = 0;
        for (unsigned i = 0; i < b->n; i++) {
            o += (size_t)snprintf(spec + o, 256 - o, "%s",
                                  i ? " " : "");
            o += render_stroke(&b->strokes[i], false, spec + o,
                               256 - o);
        }
        specs[n++] = spec;
    }
    return n;
}

/* ---------------------------------------------------------- recording -- */

fdk_shortcut_recorder *fdk_shortcut_recorder_new(bool multi_stroke)
{
    fdk_shortcut_recorder *rec = calloc(1, sizeof(*rec));
    if (!rec)
        return NULL;
    rec->multi = multi_stroke;
    rec->timeout_ms = 1000;
    return rec;
}

void fdk_shortcut_recorder_free(fdk_shortcut_recorder *rec)
{
    free(rec);
}

void fdk_shortcut_recorder_set_timeout(fdk_shortcut_recorder *rec,
                                       unsigned ms)
{
    if (rec && ms > 0)
        rec->timeout_ms = ms;
}

/* render the recorded chain into a spec; 1 = complete */
static int recorder_render(const fdk_shortcut_recorder *rec,
                           char *out, size_t cap)
{
    size_t o = 0;
    for (unsigned i = 0; i < rec->n && o + 1 < cap; i++) {
        o += (size_t)snprintf(out + o, cap - o, "%s", i ? " " : "");
        o += render_stroke(&rec->strokes[i], false, out + o, cap - o);
    }
    return 1;
}

int fdk_shortcut_recorder_feed(fdk_shortcut_recorder *rec,
                               uint32_t codepoint, fdk_key sym,
                               unsigned mods, char *out, size_t cap)
{
    if (!rec || !out || !cap)
        return -2;
    out[0] = '\0';
    if (rec->done) { /* the previous recording stands: start over */
        rec->n = 0;
        rec->done = false;
    }
    /* a press that is only modifiers is not a stroke yet */
    if (codepoint == 0 && sym == FDK_KEY_NONE)
        return -2;
    if (sym == FDK_KEY_ESCAPE && !mods) {
        rec->n = 0; /* cancelled */
        return -1;
    }
    if (rec->n == FDK_SHORTCUT_MAX_STROKES)
        return -1;
    stroke s = { .mods = mods, .codepoint = 0, .sym = FDK_KEY_NONE };
    if (codepoint) {
        s.codepoint = codepoint >= 'A' && codepoint <= 'Z'
                          ? codepoint - 'A' + 'a'
                          : codepoint;
    } else {
        s.sym = sym;
    }
    rec->strokes[rec->n++] = s;
    rec->deadline = fdk_time_ms() + rec->timeout_ms;
    /* single mode: any key finishes; multi mode: a modifier-bearing
     * stroke finishes, a bare key opens the chain for the timeout */
    if (!rec->multi || mods != 0) {
        int rc = recorder_render(rec, out, cap);
        rec->done = true;
        return rc;
    }
    return 0;
}

int fdk_shortcut_recorder_poll(fdk_shortcut_recorder *rec, char *out,
                               size_t cap)
{
    if (!rec || !out || !cap)
        return 0;
    out[0] = '\0';
    if (!rec->multi || rec->n == 0)
        return 0;
    if (fdk_time_ms() <= rec->deadline)
        return 0;
    int rc = recorder_render(rec, out, cap);
    rec->done = true;
    return rc;
}

/* ------------------------------------------------------ platform names -- */

size_t fdk_shortcut_platform(const char *spec, char *out, size_t cap)
{
    if (!out || !cap)
        return 0;
    out[0] = '\0';
    if (!spec)
        return 0;
    char err[128];
    stroke strokes[FDK_SHORTCUT_MAX_STROKES];
    unsigned n;
    if (!parse_spec(spec, strokes, &n, err, sizeof err))
        return 0; /* unparsable: empty result, never a guess */
    size_t o = 0;
    for (unsigned i = 0; i < n; i++) {
        o += (size_t)snprintf(out + o, cap - o, "%s", i ? " " : "");
        o += render_stroke(&strokes[i], true, out + o, cap - o);
    }
    return o;
}
