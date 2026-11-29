/*
 * FDK — built-in XKB keymap compiler, no libxkbcommon.
 *
 * Wayland compositors deliver the keyboard map as XKB keymap text over
 * wl_keyboard.keymap; this parser reads the subset that matters for
 * delivering text and key events:
 *
 *   xkb_keycodes { <AD01> = 24; ... }
 *   xkb_symbols { key <AD01> { [ q, Q ] }; modifier_map Shift { ... }; }
 *
 * Levels are resolved for group 1: 2-level keys follow Shift (and Caps
 * Lock swaps case pairs), 4-level keys follow Shift + Level3 (the
 * modifier carrying ISO_Level3_Shift, Mod5 in practice). Modifier bits
 * use the canonical X11 order (Shift, Lock, Control, Mod1..Mod5), which
 * is what text keymaps built by xkbcommon use.
 *
 * Not handled (deliberately, later phases): dead keys, other groups,
 * actions like ISO_Next_Group. Wayland clients get the modifier state
 * from wl_keyboard.modifiers, so no key-press modifier tracking is
 * needed here.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

#define FDK_MAX_SYMS 4
#define FDK_MAX_ALIASES 512

typedef struct {
    uint32_t syms[FDK_MAX_SYMS];
    int nsyms;
} kkey;

struct fdk_keymap {
    kkey keys[256]; /* indexed by xkb keycode (evdev + 8), 0 = empty */
    int nkeys;
    uint32_t shift_mask;  /* canonical 0x01, overridable by keymap */
    uint32_t lock_mask;   /* 0x02 */
    uint32_t level3_mask; /* usually Mod5 0x80 */
};

/* ---------------------------------------------------------- keysym names --- */

typedef struct {
    const char *name;
    uint32_t sym;
} ks_name;

static const ks_name ks_names[] = {
    { "Escape", 0xff1b },     { "Return", 0xff0d },
    { "Tab", 0xff09 },        { "BackSpace", 0xff08 },
    { "space", 0x20 },        { "Delete", 0xffff },
    { "Insert", 0xff63 },
    { "Shift_L", 0xffe1 },    { "Shift_R", 0xffe2 },
    { "Caps_Lock", 0xffe5 },  { "Control_L", 0xffe3 },
    { "Control_R", 0xffe4 },  { "Alt_L", 0xffe9 },
    { "Alt_R", 0xffea },     { "Super_L", 0xffeb },
    { "Super_R", 0xffec },   { "Meta_L", 0xffe7 },
    { "Meta_R", 0xffe8 },    { "Num_Lock", 0xff7f },
    { "ISO_Level3_Shift", 0xfe13 },
    { "Home", 0xff50 },       { "Left", 0xff51 },
    { "Up", 0xff52 },         { "Right", 0xff53 },
    { "Down", 0xff54 },       { "Prior", 0xff55 },
    { "Page_Up", 0xff55 },    { "Next", 0xff56 },
    { "Page_Down", 0xff56 },  { "End", 0xff57 },
    { "F1", 0xffbe },        { "F2", 0xffbf },
    { "F3", 0xffc0 },        { "F4", 0xffc1 },
    { "F5", 0xffc2 },        { "F6", 0xffc3 },
    { "F7", 0xffc4 },        { "F8", 0xffc5 },
    { "F9", 0xffc6 },        { "F10", 0xffc7 },
    { "F11", 0xffc8 },       { "F12", 0xffc9 },
    { "exclam", 0x21 },      { "quotedbl", 0x22 },
    { "numbersign", 0x23 },  { "dollar", 0x24 },
    { "percent", 0x25 },     { "ampersand", 0x26 },
    { "apostrophe", 0x27 },  { "parenleft", 0x28 },
    { "parenright", 0x29 },  { "asterisk", 0x2a },
    { "plus", 0x2b },        { "comma", 0x2c },
    { "minus", 0x2d },       { "period", 0x2e },
    { "slash", 0x2f },       { "colon", 0x3a },
    { "semicolon", 0x3b },   { "less", 0x3c },
    { "equal", 0x3d },       { "greater", 0x3e },
    { "question", 0x3f },    { "at", 0x40 },
    { "bracketleft", 0x5b }, { "backslash", 0x5c },
    { "bracketright", 0x5d }, { "asciicircum", 0x5e },
    { "underscore", 0x5f },  { "grave", 0x60 },
    { "braceleft", 0x7b },    { "bar", 0x7c },
    { "braceright", 0x7d },  { "asciitilde", 0x7e },
    { "Multi_key", 0xff20 }, { "NoSymbol", 0 },
};

static uint32_t keysym_from_name(const char *name, size_t len)
{
    for (size_t i = 0; i < sizeof(ks_names) / sizeof(ks_names[0]); i++)
        if (strlen(ks_names[i].name) == len &&
            strncmp(ks_names[i].name, name, len) == 0)
            return ks_names[i].sym;
    if (len == 1) /* single-character names: digits, letters */
        return (uint8_t)name[0];
    if (len > 1 && (name[0] == 'U' || name[0] == 'u')) {
        /* Uxxxx keysym names: Unicode codepoint 0x01000000 + hex */
        uint32_t v = 0;
        for (size_t i = 1; i < len; i++) {
            char c = name[i];
            v = v << 4;
            if (c >= '0' && c <= '9')
                v |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f')
                v |= (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                v |= (uint32_t)(c - 'A' + 10);
            else
                return 0;
        }
        if (v == 0 || v > 0x10FFFF)
            return 0;
        return 0x01000000u | v;
    }
    return 0;
}

/* --------------------------------------------------------------- parsing --- */

typedef struct {
    const char *p, *end;
} cursor_t;

static void skip_ws(cursor_t *c)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' ||
                             *c->p == '\r'))
        c->p++;
}

static bool eat(cursor_t *c, char ch)
{
    skip_ws(c);
    if (c->p < c->end && *c->p == ch) {
        c->p++;
        return true;
    }
    return false;
}

static bool word_is(cursor_t *c, const char *word)
{
    size_t n = strlen(word);
    return c->end - c->p >= (ptrdiff_t)n && strncmp(c->p, word, n) == 0;
}

static void skip_section(cursor_t *c, const char *name)
{
    /* with a name: position at its next occurrence (usually the cursor
     * already sits on it); then skip the following brace block */
    if (name) {
        while (c->p < c->end && !word_is(c, name))
            c->p++;
    }
    while (c->p < c->end && *c->p != '{')
        c->p++;
    int depth = 0;
    while (c->p < c->end) {
        if (*c->p == '{')
            depth++;
        else if (*c->p == '}')
            depth--;
        c->p++;
        if (depth == 0)
            break;
    }
}

/* parse "<NAME>" — returns false when the name table is full or format is
 * wrong; name length is validated by the caller's buffer */
static bool read_alias(cursor_t *c, char *out, size_t cap)
{
    skip_ws(c);
    if (c->p >= c->end || *c->p != '<')
        return false;
    c->p++;
    size_t n = 0;
    while (c->p < c->end && *c->p != '>') {
        if (n + 1 >= cap)
            return false;
        out[n++] = *c->p++;
    }
    if (c->p >= c->end)
        return false;
    c->p++; /* '>' */
    out[n] = '\0';
    return n > 0;
}

static bool read_number(cursor_t *c, uint32_t *out)
{
    skip_ws(c);
    if (c->p >= c->end)
        return false;
    bool any = false;
    uint32_t v = 0;
    while (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
        v = v * 10 + (uint32_t)(*c->p - '0');
        c->p++;
        any = true;
    }
    if (any)
        *out = v;
    return any;
}

/* one keysym name inside a bracket list */
static bool read_sym(cursor_t *c, uint32_t *out)
{
    skip_ws(c);
    if (c->p >= c->end)
        return false;
    const char *start = c->p;
    while (c->p < c->end && *c->p != ',' && *c->p != ']' && *c->p != '}' &&
           *c->p != '{' && *c->p != ' ' && *c->p != '\t' && *c->p != '\n' &&
           *c->p != ';')
        c->p++;
    if (c->p == start)
        return false;
    uint32_t sym = keysym_from_name(start, (size_t)(c->p - start));
    if (out)
        *out = sym;
    return true;
}

static void parse_keycodes(cursor_t *c, char aliases[][8],
                           uint32_t codes[FDK_MAX_ALIASES], int *nalias)
{
    while (c->p < c->end) {
        skip_ws(c);
        if (word_is(c, "};")) {
            c->p += 2;
            break;
        }
        if (*c->p == '<') {
            char name[8];
            uint32_t code = 0;
            if (read_alias(c, name, sizeof(name)) && eat(c, '=') &&
                read_number(c, &code)) {
                if (*nalias < FDK_MAX_ALIASES && code >= 8 && code < 256) {
                    memcpy(aliases[*nalias], name, strlen(name) + 1);
                    codes[*nalias] = code;
                    (*nalias)++;
                }
            }
            /* skip to end of statement */
            while (c->p < c->end && *c->p != ';')
                c->p++;
            if (c->p < c->end)
                c->p++;
        } else if (word_is(c, "alias")) {
            c->p += 5;
        } else {
            c->p++; /* skip unknown token start */
        }
    }
}

/* collect keysym names until '}' for modifier_map entries */
static void parse_mod_map(cursor_t *c, fdk_keymap *km, const char *modname)
{
    uint32_t bit = 0;
    if (strcmp(modname, "Shift") == 0)
        bit = 0x01u;
    else if (strcmp(modname, "Lock") == 0)
        bit = 0x02u;
    else if (strcmp(modname, "Control") == 0)
        bit = 0x04u;
    else if (strcmp(modname, "Mod1") == 0)
        bit = 0x08u;
    else if (strcmp(modname, "Mod2") == 0)
        bit = 0x10u;
    else if (strcmp(modname, "Mod3") == 0)
        bit = 0x20u;
    else if (strcmp(modname, "Mod4") == 0)
        bit = 0x40u;
    else if (strcmp(modname, "Mod5") == 0)
        bit = 0x80u;
    if (!bit)
        return;

    for (;;) {
        skip_ws(c);
        if (c->p >= c->end || *c->p == '}' || *c->p == ';')
            break;
        uint32_t sym = 0;
        if (read_sym(c, &sym)) {
            if (sym) {
                if (strcmp(modname, "Shift") == 0)
                    km->shift_mask |= bit;
                else if (strcmp(modname, "Lock") == 0)
                    km->lock_mask |= bit;
                else if (sym == 0xfe13) /* ISO_Level3_Shift */
                    km->level3_mask |= bit;
            }
        } else {
            c->p++; /* stray character read_sym cannot tokenise */
        }
        /* separators between symbols are optional commas */
        skip_ws(c);
        if (c->p < c->end && *c->p == ',')
            c->p++;
    }
    while (c->p < c->end && *c->p != ';')
        c->p++;
    if (c->p < c->end)
        c->p++;
}

static void parse_symbols(cursor_t *c, char aliases[][8],
                          uint32_t codes[FDK_MAX_ALIASES], int nalias,
                          fdk_keymap *km)
{
    while (c->p < c->end) {
        skip_ws(c);
        if (word_is(c, "};")) {
            c->p += 2;
            break;
        }
        if (word_is(c, "key")) {
            c->p += 3;
            char name[8];
            if (!read_alias(c, name, sizeof(name)))
                continue;
            uint32_t code = 0;
            for (int i = 0; i < nalias; i++) {
                if (strcmp(aliases[i], name) == 0) {
                    code = codes[i];
                    break;
                }
            }
            /* scan to the first '[' and collect group 1 symbols */
            int nsyms = 0;
            while (c->p < c->end && *c->p != ';' && *c->p != '[')
                c->p++;
            if (c->p < c->end && *c->p == '[') {
                c->p++;
                while (c->p < c->end && *c->p != ']' &&
                       nsyms < FDK_MAX_SYMS) {
                    uint32_t sym;
                    if (read_sym(c, &sym)) {
                        if (nsyms < FDK_MAX_SYMS)
                            km->keys[code].syms[nsyms++] = sym;
                        skip_ws(c);
                        if (c->p < c->end && *c->p == ',')
                            c->p++;
                    } else if (c->p < c->end) {
                        c->p++;
                    }
                }
            }
            if (code >= 8) {
                km->keys[code].nsyms = nsyms;
                if (nsyms)
                    km->nkeys++;
            }
            /* skip the rest of the key block (closing ']'s, further
             * groups, '}' — nothing nests braces inside a key block) */
            while (c->p < c->end && *c->p != ';')
                c->p++;
            if (c->p < c->end)
                c->p++;
        } else if (word_is(c, "modifier_map")) {
            c->p += 13;
            skip_ws(c);
            const char *n = c->p;
            while (c->p < c->end && *c->p != ' ' && *c->p != '{')
                c->p++;
            char modname[16];
            size_t ml = (size_t)(c->p - n);
            if (ml < sizeof(modname)) {
                memcpy(modname, n, ml);
                modname[ml] = '\0';
                parse_mod_map(c, km, modname);
            }
        } else if (word_is(c, "name")) {
            while (c->p < c->end && *c->p != ';')
                c->p++;
            if (c->p < c->end)
                c->p++;
        } else {
            c->p++;
        }
    }
}

fdk_keymap *fdk__keymap_parse(const char *text, size_t len)
{
    fdk_keymap *km = calloc(1, sizeof(*km));
    if (!km)
        return NULL;
    km->shift_mask = 0x01;
    km->lock_mask = 0x02;

    char al[FDK_MAX_ALIASES][8] = { { 0 } };
    uint32_t cd[FDK_MAX_ALIASES] = { 0 };
    int nalias = 0;

    cursor_t c = { text, text + len };
    while (c.p < c.end) {
        if (word_is(&c, "xkb_keycodes")) {
            c.p += 12;
            while (c.p < c.end && *c.p != '{')
                c.p++;
            if (c.p < c.end)
                c.p++;
            parse_keycodes(&c, al, cd, &nalias);
        } else if (word_is(&c, "xkb_symbols")) {
            c.p += 12;
            while (c.p < c.end && *c.p != '{')
                c.p++;
            if (c.p < c.end)
                c.p++;
            parse_symbols(&c, al, cd, nalias, km);
        } else if (word_is(&c, "xkb_types") || word_is(&c, "xkb_compat") ||
                   word_is(&c, "xkb_geometry")) {
            /* sections FDK does not need: skip the whole brace block */
            skip_section(&c, NULL);
        } else {
            c.p++;
        }
    }
    return km;
}

void fdk__keymap_free(fdk_keymap *km)
{
    free(km);
}

int fdk__keymap_key_count(const fdk_keymap *km)
{
    return km ? km->nkeys : 0;
}

static bool is_case_pair(uint32_t lo, uint32_t hi)
{
    if (lo < 'a' || lo > 'z' || hi < 'A' || hi > 'Z')
        return false;
    return hi == (uint32_t)(lo - 'a' + 'A');
}

uint32_t fdk__keymap_lookup(const fdk_keymap *km, uint32_t evdev_keycode,
                            uint32_t mods_depressed, uint32_t mods_locked)
{
    if (!km || evdev_keycode + 8 >= 256)
        return 0;
    const kkey *k = &km->keys[evdev_keycode + 8];
    if (k->nsyms == 0)
        return 0;

    bool shift = (mods_depressed & km->shift_mask) != 0;
    bool lock = (mods_locked & km->lock_mask) != 0;
    bool level3 = ((mods_depressed | mods_locked) & km->level3_mask) != 0;

    int level = 0;
    if (k->nsyms >= 4) {
        level = (shift ? 1 : 0) + (level3 ? 2 : 0);
    } else if (k->nsyms >= 2) {
        level = shift ? 1 : 0;
        /* caps lock swaps case pairs (letters only) */
        if (lock && level == 0 &&
            is_case_pair(k->syms[0], k->syms[1]))
            level = 1;
        else if (lock && level == 1 &&
                 is_case_pair(k->syms[0], k->syms[1]))
            level = 0;
    }
    if (level >= k->nsyms)
        level = 0;
    return k->syms[level];
}
