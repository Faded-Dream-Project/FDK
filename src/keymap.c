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
 * Resolve up to four groups, with Shift, Lock and Level3. The
 * compositor supplies the effective layout and modifier states.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

#define FDK_MAX_SYMS 16
#define FDK_MAX_ALIASES 512

typedef struct {
    uint32_t syms[FDK_MAX_SYMS];
    int nsyms;
    unsigned type;
} kkey;

typedef struct {
    char name[64];
    uint8_t mask,level[256];
} key_type;

struct fdk_keymap {
    key_type types[256];
    unsigned ntypes;
    kkey keys[256][4]; /* indexed by xkb keycode (evdev + 8), 0 = empty */
    unsigned groups[256];
    bool no_repeat[256];
    int nkeys;
    uint32_t shift_mask;  /* canonical 0x01, overridable by keymap */
    uint32_t lock_mask;   /* 0x02 */
    uint32_t level5_mask, num_mask;
    uint32_t level3_mask; /* usually Mod5 0x80 */
};

/* ---------------------------------------------------------- keysym names --- */

typedef struct {
    const char *name;
    uint32_t sym, unicode, upper;
} ks_name;

static const ks_name ks_names[] = {
#include "keysym_data.inc"
};

static int compare_name(const void *key, const void *entry)
{
    return strcmp(key, ((const ks_name *)entry)->name);
}

uint32_t fdk__keysym_unicode(uint32_t sym)
{
    if (sym >= 32 && sym < 256) return sym;
    if (sym >= 0x01000020 && sym <= 0x0110ffff) return sym & 0xffffff;
    if (!sym || sym >= 0xfe00) return 0;
    for (size_t i = 0; i < sizeof ks_names / sizeof *ks_names; i++)
        if (ks_names[i].sym == sym) return ks_names[i].unicode;
    return 0;
}

static uint32_t keysym_from_name(const char *name, size_t len)
{
    char buf[128];
    if (!len || len >= sizeof buf) return 0;
    memcpy(buf, name, len);
    buf[len] = 0;
    const ks_name *entry = bsearch(buf, ks_names, sizeof ks_names / sizeof *ks_names,
                                   sizeof *ks_names, compare_name);
    if (entry) return entry->sym;
    if (len == 1) /* single-character names: digits, letters */
        return (uint8_t)name[0];
    if (len > 1 && len <= 7 && (name[0] == 'U' || name[0] == 'u')) {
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
        if (v == 0 || (v >= 0xd800 && v <= 0xdfff) || v > 0x10FFFF)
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

#include "key_types.inc"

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
            unsigned group = 0;
            while (c->p < c->end && *c->p != ';') {
                if (word_is(c, "symbols")) {
                    c->p += 7;
                    if (eat(c, '[')) {
                        skip_ws(c);
                        if (word_is(c, "Group")) c->p += 5;
                        unsigned index;
                        if (!read_number(c, &index)) break;
                        group = index - 1;
                        if (!eat(c, ']')) break;
                    }
                    if (!eat(c, '=')) break;
                } else if (word_is(c, "repeat")) {
                    c->p += 6;
                    if (eat(c, '=')) {
                        skip_ws(c);
                        km->no_repeat[code] = word_is(c, "no") || word_is(c, "false");
                    }
                    continue;
                } else if (word_is(c,"type")) {
                    assign_type(c,km,code);
                    continue;
                } else if (word_is(c,"actions")) {
                    /* Do not interpret commas in action lists as symbols. */
                    while (c->p<c->end && *c->p!='=' && *c->p!=';') c->p++;
                    if (eat(c,'=')) {
                        while (c->p<c->end && *c->p!=']' && *c->p!=';') c->p++;
                        eat(c,']');
                    }
                    continue;
                } else if (*c->p != '[') {
                    c->p++;
                    continue;
                }
                if (!eat(c, '[') || group >= 4) break;
                kkey *key = &km->keys[code][group++];
                while (c->p < c->end && *c->p != ']' && *c->p != ';') {
                    uint32_t sym;
                    if (read_sym(c, &sym)) {
                        if (key->nsyms < FDK_MAX_SYMS)
                            key->syms[key->nsyms++] = sym;
                    } else if (c->p < c->end && *c->p != ']' && *c->p != ';')
                        c->p++;
                }
                eat(c, ']');
                if (code && key->nsyms && group > km->groups[code]) {
                    if (!km->groups[code]) km->nkeys++;
                    km->groups[code] = group;
                }
            }
            while (c->p < c->end && *c->p != ';') c->p++;
            eat(c, ';');
        } else if (word_is(c, "modifier_map")) {
            c->p += 12;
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
    modifier_bindings(c,km);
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
        } else if (word_is(&c,"xkb_types")) {
            c.p+=9;
            parse_types(&c,km);
        } else if (word_is(&c, "xkb_compat") ||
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
    if (lo == hi) return false;
    for (size_t i = 0; i < sizeof ks_names / sizeof *ks_names; i++)
        if (ks_names[i].sym == lo) return ks_names[i].upper == hi;
    return false;
}

uint32_t fdk__keymap_resolve(const char *name)
{
    return keysym_from_name(name, strlen(name));
}

bool fdk__keymap_repeats(const fdk_keymap *km, unsigned key, unsigned sym)
{
    if (key >= 248 || (km && km->no_repeat[key + 8])) return false;
    return sym && !(sym >= 0xffe1 && sym <= 0xffee) &&
           !(sym >= 0xfe00 && sym <= 0xfeff) && sym != 0xff20 &&
           sym != 0xff7f && sym != 0xff14;
}

uint32_t fdk__keymap_group(const fdk_keymap *km, unsigned key,
                           unsigned mods, unsigned group)
{
    if (!km || key >= 248) return 0;
    unsigned code = key + 8, count = km->groups[code];
    if (!count) return 0;
    const kkey *k = &km->keys[code][group % count];
    if (k->type && k->type<=km->ntypes) {
        const key_type *type=&km->types[k->type-1];
        unsigned level=type->level[mods & type->mask];
        return level<(unsigned)k->nsyms ? k->syms[level] : 0;
    }
    unsigned level = k->nsyms >= 3 && (mods & km->level3_mask) ? 2 : 0;
    if (level + 1 < (unsigned)k->nsyms) {
        bool shift = (mods & km->shift_mask) != 0;
        if ((mods & km->lock_mask) && is_case_pair(k->syms[level], k->syms[level+1]))
            shift = !shift;
        if (shift) level++;
    }
    return k->syms[level];
}

uint32_t fdk__keymap_lookup(const fdk_keymap *km, uint32_t key,
                            uint32_t depressed, uint32_t locked)
{
    return fdk__keymap_group(km, key, depressed | locked, 0);
}

/* X11-style keysym -> FDK symbol + printable codepoint */
uint32_t fdk__keysym_key(uint32_t ks)
{
    switch (ks) {
    case 0xff1b: return FDK_KEY_ESCAPE;
    case 0xff0d: return FDK_KEY_ENTER;
    case 0xff08: return FDK_KEY_BACKSPACE;
    case 0xff09: return FDK_KEY_TAB;
    case 0xff50: return FDK_KEY_HOME;
    case 0xff57: return FDK_KEY_END;
    case 0xff55: return FDK_KEY_PAGE_UP;
    case 0xff56: return FDK_KEY_PAGE_DOWN;
    case 0xffff: return FDK_KEY_DELETE;
    case 0xff51: return FDK_KEY_LEFT;
    case 0xff52: return FDK_KEY_UP;
    case 0xff53: return FDK_KEY_RIGHT;
    case 0xff54: return FDK_KEY_DOWN;
    case 0xffbe: return FDK_KEY_F1;
    case 0xffbf: return FDK_KEY_F2;
    case 0xffc0: return FDK_KEY_F3;
    case 0xffc1: return FDK_KEY_F4;
    case 0xffc2: return FDK_KEY_F5;
    case 0xffc3: return FDK_KEY_F6;
    case 0xffc4: return FDK_KEY_F7;
    case 0xffc5: return FDK_KEY_F8;
    case 0xffc6: return FDK_KEY_F9;
    case 0xffc7: return FDK_KEY_F10;
    case 0xffc8: return FDK_KEY_F11;
    case 0xffc9: return FDK_KEY_F12;
    default: return FDK_KEY_NONE;
    }
}

/* XKB GetMap with only KeySyms requested. Every map record describes
 * one key, with the same padded width for each group. */
fdk_keymap *fdk__keymap_xkb_symbols(const unsigned char *p,size_t bytes,
                                     unsigned first,unsigned count)
{
    if (!p || first>=256 || count>256-first) return NULL;
    fdk_keymap *map=calloc(1,sizeof *map);
    if (!map) return NULL;
    map->shift_mask=1;
    map->lock_mask=2;
    map->level3_mask=128;
    for (unsigned key=first;key<first+count;key++) {
        if (bytes<8) goto fail;
        unsigned groups=p[4]&15,width=p[5];
        uint16_t n;
        memcpy(&n,p+6,2);
        p+=8;
        bytes-=8;
        if (groups>4 || n!=groups*width || bytes<(size_t)n*4) goto fail;
        map->groups[key]=groups;
        for (unsigned g=0;g<groups;g++) {
            kkey *k=&map->keys[key][g];
            k->type=(p-8)[g]+1;
            k->nsyms=width>FDK_MAX_SYMS ? FDK_MAX_SYMS : (int)width;
            memcpy(k->syms,p+4*width*g,4*(size_t)k->nsyms);
            while (k->nsyms && !k->syms[k->nsyms-1]) k->nsyms--;
        }
        p+=n*4;
        bytes-=n*4;
    }
    return map;
fail:
    free(map);
    return NULL;
}

/* GetMap places variable-length key types before the symbol records.
 * The server has already resolved virtual modifier bindings. */
fdk_keymap *fdk__keymap_xkb_map(const unsigned char *p,size_t bytes,
                               unsigned ntypes,unsigned first,unsigned count)
{
    const unsigned char *records=p;
    if (ntypes>256) return NULL;
    for (unsigned i=0;i<ntypes;i++) {
        if (bytes<8) return NULL;
        size_t len=8+p[5]*(p[6] ? 12 : 8);
        if (len>bytes) return NULL;
        bytes-=len;
        p+=len;
    }
    fdk_keymap *map=fdk__keymap_xkb_symbols(p,bytes,first,count);
    if (!map) return NULL;
    map->ntypes=ntypes;
    p=records;
    for (unsigned i=0;i<ntypes;i++) {
        key_type *t=&map->types[i];
        t->mask=p[0];
        unsigned n=p[5],preserve=p[6];
        p+=8;
        for (unsigned j=0;j<n;j++,p+=8)
            if (p[0]) t->level[p[1]]=p[2];
        if (preserve) p+=4*n;
    }
    return map;
}
