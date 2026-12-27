/* Compile the level maps in compositor-provided, expanded XKB text.
 * Actions are applied once by the compositor. Its modifier event supplies
 * depressed, latched and locked masks, including group actions. */
static bool type_name(cursor_t *c,char *name)
{
    if (!eat(c,'"')) return false;
    const char *begin=c->p;
    while (c->p<c->end && *c->p!='"') c->p++;
    size_t n=c->p-begin;
    if (!eat(c,'"') || n>=64) return false;
    memcpy(name,begin,n);
    name[n]=0;
    return true;
}

static unsigned type_mods(cursor_t *c,const fdk_keymap *km)
{
    static const struct { const char *name; unsigned mask; } mods[]={
        {"Shift",1},{"Lock",2},{"Control",4},{"Mod1",8},{"Mod2",16},
        {"Mod3",32},{"Mod4",64},{"Mod5",128},
        {"Super",64},{"Alt",8},
        {"Meta",8},{"Hyper",64},{"ScrollLock",32},{"none",0},{"None",0}
    };
    unsigned out=0;
    do {
        skip_ws(c);
        const char *start=c->p;
        while (c->p<c->end && ((*c->p>='a' && *c->p<='z') ||
               (*c->p>='A' && *c->p<='Z') || (*c->p>='0' && *c->p<='9'))) c->p++;
        size_t n=c->p-start;
        for (size_t j=0;j<sizeof mods/sizeof *mods;j++)
            if (n==strlen(mods[j].name) && !memcmp(start,mods[j].name,n))
                out|=mods[j].mask;
        if (n==10 && !memcmp(start,"LevelThree",10)) out|=km->level3_mask;
        if (n==9 && !memcmp(start,"LevelFive",9)) out|=km->level5_mask;
        if (n==7 && !memcmp(start,"NumLock",7)) out|=km->num_mask;
    } while (eat(c,'+'));
    return out;
}

/* Expanded maps usually declare the physical modifier bindings after
 * the types which refer to them. Resolve those bindings first. */
static void modifier_bindings(cursor_t c,fdk_keymap *km)
{
    while (c.p<c.end) {
        if (!word_is(&c,"modifier_map")) { c.p++; continue; }
        c.p+=12;
        unsigned bit=type_mods(&c,km);
        if (!bit || !eat(&c,'{')) continue;
        char key[16];
        while (read_alias(&c,key,sizeof key)) {
            if (!strcmp(key,"LVL3")) km->level3_mask|=bit;
            if (!strcmp(key,"LVL5")) km->level5_mask|=bit;
            if (!strcmp(key,"NMLK")) km->num_mask|=bit;
            if (!eat(&c,',')) break;
        }
    }
    if (!km->level3_mask) km->level3_mask=128;
    if (!km->level5_mask) km->level5_mask=32;
    if (!km->num_mask) km->num_mask=16;
}

static void parse_types(cursor_t *c,fdk_keymap *km)
{
    while (c->p<c->end && *c->p!='{') c->p++;
    if (!eat(c,'{')) return;
    while (c->p<c->end) {
        if (eat(c,'}')) return;
        if (!word_is(c,"type")) { if (c->p<c->end) c->p++; continue; }
        c->p+=4;
        key_type t={0};
        if (!type_name(c,t.name) || !eat(c,'{')) continue;
        while (c->p<c->end && !eat(c,'}')) {
            if (word_is(c,"modifiers")) {
                c->p+=9;
                if (eat(c,'=')) t.mask=type_mods(c,km);
            } else if (word_is(c,"map")) {
                c->p+=3;
                if (eat(c,'[')) {
                    unsigned mods=type_mods(c,km),level;
                    if (eat(c,']') && eat(c,'=')) {
                        skip_ws(c);
                        if (word_is(c,"Level")) c->p+=5;
                        if (read_number(c,&level) && level>0 && level<=FDK_MAX_SYMS)
                            t.level[mods]=level-1;
                    }
                }
            }
            while (c->p<c->end && *c->p!=';' && *c->p!='}') c->p++;
            eat(c,';');
        }
        if (km->ntypes<256) km->types[km->ntypes++]=t;
    }
}

static void assign_type(cursor_t *c,fdk_keymap *km,unsigned code)
{
    unsigned first=1,last=4;
    c->p+=4;
    if (eat(c,'[')) {
        skip_ws(c);
        if (word_is(c,"Group")) c->p+=5;
        if (!read_number(c,&first) || first<1 || first>4 || !eat(c,']')) return;
        last=first;
    }
    char name[64];
    if (!eat(c,'=') || !type_name(c,name)) return;
    for (unsigned i=0;i<km->ntypes;i++)
        if (!strcmp(km->types[i].name,name))
            for (unsigned g=first;g<=last;g++) km->keys[code][g-1].type=i+1;
}
