/*
 * FDK keymap unit test — parses the same XKB keymap text the mock
 * compositor delivers and checks shift/caps/level3 level resolution.
 * Compiled and run by tests/selftest.py.
 */
#include "fdk_internal.h"
#include <stdio.h>
#include <string.h>

static const char *KEYMAP = "\
xkb_keymap {\n\
    xkb_keycodes {\n\
        minimum = 8;\n\
        maximum = 255;\n\
        <ESC> = 9;\n\
        <AE01> = 10;\n\
        <RTRN> = 36;\n\
        <AD01> = 24;\n\
        <AD02> = 25;\n\
        <LFSH> = 50;\n\
        <RTSH> = 62;\n\
        <SPCE> = 65;\n\
        <CAPS> = 66;\n\
    };\n\
    xkb_types {\n\
        virtual_modifiers NumLock,AltGr;\n\
        type \"TWO_LEVEL\" { modifiers = Shift; map[Shift] = 2; };\n\
    };\n\
    xkb_compat { };\n\
    xkb_symbols {\n\
        name[Group1]= \"US/ASCII\";\n\
        key <ESC> { [ Escape ] };\n\
        key <AE01> { [ 1, exclam ] };\n\
        key <AD01> { [ q, Q ] };\n\
        key <AD02> { [ w, W, U00E9, U00C9 ] };\n\
        key <SPCE> { [ space ] };\n\
        key <RTRN> { [ Return ] };\n\
        key <LFSH> { [ Shift_L ] };\n\
        key <RTSH> { [ Shift_R ] };\n\
        modifier_map Shift { Shift_L, Shift_R };\n\
        modifier_map Lock { Caps_Lock };\n\
        modifier_map Mod5 { ISO_Level3_Shift };\n\
    };\n\
};\n";

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                      \
            fprintf(stderr, "keymap_test: FAILED at %s:%d: %s\n", __FILE__, \
                    __LINE__, #cond);                                       \
            return 1;                                                       \
        }                                                                  \
    } while (0)

int main(void)
{
    fdk_keymap *km = fdk__keymap_parse(KEYMAP, strlen(KEYMAP));
    CHECK(km);
    CHECK(fdk__keymap_key_count(km) >= 8);

    /* wire keycodes are raw evdev (xkb = evdev + 8) */
    CHECK(fdk__keymap_lookup(km, 16, 0, 0) == 'q');       /* q */
    CHECK(fdk__keymap_lookup(km, 16, 0x01, 0) == 'Q');    /* q + Shift */
    CHECK(fdk__keymap_lookup(km, 16, 0, 0x02) == 'Q');    /* q + CapsLock */
    CHECK(fdk__keymap_lookup(km, 2, 0, 0) == '1');        /* 1 */
    CHECK(fdk__keymap_lookup(km, 2, 0x01, 0) == '!');    /* 1 + Shift */
    CHECK(fdk__keymap_lookup(km, 2, 0, 0x02) == '1');    /* 1 + CapsLock */
    CHECK(fdk__keymap_lookup(km, 17, 0, 0) == 'w');       /* w */
    CHECK(fdk__keymap_lookup(km, 17, 0x01, 0) == 'W');   /* w + Shift */
    /* level3 picks the Unicode keysym 0x0100xxxx (XKB convention) */
    CHECK(fdk__keymap_lookup(km, 17, 0x80, 0) == 0x010000e9u);
    CHECK(fdk__keymap_lookup(km, 17, 0x81, 0) == 0x010000c9u);
    CHECK(fdk__keymap_lookup(km, 57, 0, 0) == ' ');      /* space */
    CHECK(fdk__keymap_lookup(km, 1, 0, 0) == 0xff1b);    /* Escape */
    CHECK(fdk__keymap_lookup(km, 200, 0, 0) == 0);       /* unmapped */

    fdk__keymap_free(km);
    printf("keymap_test: OK\n");
    return 0;
}
