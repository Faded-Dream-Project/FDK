/* Exercise the actual listener and queue without a display. Optional input
 * is xkbcli compile-keymap --layout us,ru,de,ro */
#include "../src/platform_wayland.c"
static int failures;
#define EXPECT(x) do { if (!(x)) { fprintf(stderr,"FAIL %s\n",#x); failures++; } } while (0)
static fdk_event press(unsigned key, unsigned depressed, unsigned latched, unsigned group)
{
    keyboard_modifiers(NULL,NULL,1,depressed,latched,0,group);
    keyboard_key(NULL,NULL,2,0,key,1);
    fdk_event e = {0};
    fdk_next_event(&e);
    return e;
}
int main(int argc, char **argv)
{
    const char typed[] =
        "xkb_keycodes { <AC01> = 38; };"
        "xkb_types { type \"CUSTOM\" { modifiers=Shift+Mod3+Control;"
        "map[Control]=2; map[Mod3+Shift]=Level5; }; };"
        "xkb_symbols { key <AC01> { type[Group1]=\"CUSTOM\", [ a,b,c,d,e ] }; };";
    fdk_keymap *types=fdk__keymap_parse(typed,strlen(typed));
    EXPECT(fdk__keymap_group(types,30,4,0)=='b');
    EXPECT(fdk__keymap_group(types,30,33,0)=='e');
    EXPECT(fdk__keymap_group(types,30,1,0)=='a');
    fdk__keymap_free(types);
    const char rebound[] =
        "xkb_keycodes { <AC01> = 38; <LVL3> = 92; };"
        "xkb_types { type \"ALTGR\" { modifiers=LevelThree; map[LevelThree]=2; }; };"
        "xkb_symbols { key <AC01> { type=\"ALTGR\", [ a,b ] }; modifier_map Mod3 { <LVL3> }; };";
    types=fdk__keymap_parse(rebound,strlen(rebound));
    EXPECT(fdk__keymap_group(types,30,32,0)=='b');
    EXPECT(fdk__keymap_group(types,30,128,0)=='a');
    fdk__keymap_free(types);
    static char data[1024*1024] =
        "xkb_keycodes { <AC01> = 38; <AE12> = 21; <AD01> = 24; <AD03> = 26; <AB01> = 52; };"
        "xkb_symbols { key <AC01> { symbols[Group1]= [ a, A ], symbols[Group2]= [ Cyrillic_ef, Cyrillic_EF ], symbols[Group3]= [ a,A ], symbols[Group4]= [ a,A,abreve,Abreve ] };"
        "key <AD01> { [ q,Q,at ] }; key <AD03> { [ e,E ] }; key <AE12> { [ dead_acute ] }; key <AB01> { [ scircumflex ] }; };";
    size_t n = strlen(data);
    if (argc > 1) {
        FILE *fp = fopen(argv[1],"r");
        if (!fp) return 2;
        n = fread(data,1,sizeof data,fp);
        fclose(fp);
    }
    fdk_window win = {0};
    wl.kbd_focus = &win;
    wl_kbd.map = fdk__keymap_parse(data,n);
    EXPECT(press(30,8,0,0).as.key.mods == FDK_MOD_ALT);
    EXPECT(press(30,64,0,0).as.key.mods == FDK_MOD_LOGO);
    EXPECT(press(30,2,0,0).as.key.mods == 0);
    EXPECT(press(30,0,1,0).as.key.codepoint == 'A');
    EXPECT(press(30,0,0,1).as.key.codepoint == 0x444);
    EXPECT(press(30,128,0,3).as.key.codepoint == 0x103);
    EXPECT(press(16,0,128,2).as.key.codepoint == '@');
    if (argc == 1) EXPECT(press(44,0,0,0).as.key.codepoint == 0x15d);
    EXPECT(!press(13,0,0,2).type);
    EXPECT(press(18,0,0,2).as.key.codepoint == 0xe9);
    EXPECT(keyboard_listener_impl.repeat_info != NULL);
    EXPECT(wl_seat_interface.version >= 4);
    EXPECT(!strcmp(seat_events[0].name,"capabilities"));
    keyboard_repeat_info(NULL,NULL,25,400);
    press(30,0,0,0);
    EXPECT(wl_kbd.due != 0);
    keyboard_repeat(wl_kbd.due - 1);
    EXPECT(!fdk__events_pending());
    keyboard_repeat(wl_kbd.due);
    fdk_event e;
    EXPECT(fdk_next_event(&e) && e.as.key.repeat && e.as.key.codepoint == 97);
    keyboard_key(NULL,NULL,1,0,30,0);
    EXPECT(!wl_kbd.due);
    fdk_next_event(&e);
    keyboard_repeat_info(NULL,NULL,0,0);
    press(30,0,0,0);
    EXPECT(!wl_kbd.due);
    keyboard_reset();
    fdk__keymap_free(wl_kbd.map);
    return failures != 0;
}
