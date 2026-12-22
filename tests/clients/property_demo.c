/* property_demo — Phase 1's value/property/binding layer as a
 * runnable program, headless (no window, no fdk_init: foundation).
 *
 * Defines a Level type with three properties (an int with a clamp
 * validator, a string, a bool), a Display type bound to it, and
 * walks: typed values and their conversions, defaults, "notify"
 * with the detail syntax, grouped notifications (freeze/thaw), a
 * bidirectional binding, a transform binding, validation on the
 * far side, and the teardown order. Run it and read the trace.
 */
#include "fdk/fdk.h"
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------- the app types */

typedef struct {
    fdk_object object;
} level_obj;

typedef struct {
    fdk_object object;
} display_obj;

static fdk_type_id level_t, display_t;
static void assert_ok(int rc);

/* the level property never goes above 100 */
static bool clamp_level(fdk_value *inout, void *user)
{
    (void)user;
    if (inout->type == FDK_VALUE_INT && inout->v.i > 100)
        inout->v.i = 100;
    return true;
}

static void register_types(void)
{
    level_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Level",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(level_obj),
    });
    assert_ok(fdk_type_install_property(level_t,
        &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "level",
            .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { .type = FDK_VALUE_INT, .v = { .i = 10 } },
            .validate = clamp_level,
            .doc = "the level, clamped to 100",
        }));
    assert_ok(fdk_type_install_property(level_t,
        &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "title",
            .type = FDK_VALUE_STRING,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { 0 },   /* the zero default: an owned "" */
        }));
    assert_ok(fdk_type_install_property(level_t,
        &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "armed",
            .type = FDK_VALUE_BOOL,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { .type = FDK_VALUE_BOOL, .v = { .b = false } },
        }));

    display_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Display",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(display_obj),
    });
    assert_ok(fdk_type_install_property(display_t,
        &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "readout",
            .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { .type = FDK_VALUE_INT, .v = { .i = 0 } },
        }));
    assert_ok(fdk_type_install_property(display_t,
        &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION,
            .name = "caption",
            .type = FDK_VALUE_STRING,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE,
            .def = { 0 },
        }));
}

static void assert_ok(int rc)
{
    if (rc != 0) {
        fprintf(stderr, "property_demo: %s\n", fdk_last_error());
    }
}

/* ------------------------------------------------------------ callbacks */

static void on_notify(fdk_object *sender, void *event, void *user)
{
    (void)user;
    const fdk_property_event *ev = event;
    fdk_value v = { 0 };
    fdk_object_get_property(sender, ev->name, &v);
    char text[64];
    fdk_value_as_string(&v, text, sizeof(text));
    printf("  notify: %s = %s\n", ev->name, text);
    fdk_value_clear(&v);
}

static bool to_caption(const fdk_value *in, fdk_value *out, void *user)
{
    (void)user;
    char buf[32];
    snprintf(buf, sizeof(buf), "level is %lld", (long long)in->v.i);
    return fdk_value_set_string(out, buf) == 0;
}

int main(void)
{
    register_types();
    printf("property demo — Level owns level/title/armed, Display "
           "owns readout/caption\n");

    /* --- typed values ----------------------------------------------- */
    fdk_value v;
    memset(&v, 0, sizeof(v));
    fdk_value_set_int(&v, 42);
    char text[64];
    fdk_value_as_string(&v, text, sizeof(text));
    printf("values: int %s, as_bool %s, as_double %.1f\n", text,
           fdk_value_as_bool(&v) ? "true" : "false",
           fdk_value_as_double(&v));
    fdk_value parsed;
    memset(&parsed, 0, sizeof(parsed));
    fdk_value_parse(FDK_VALUE_INT, text, &parsed);
    printf("        round trip: %s\n",
           fdk_value_equal(&v, &parsed) ? "equal" : "BROKEN");
    fdk_value_clear(&v);
    fdk_value_clear(&parsed);

    /* --- defaults + notify ------------------------------------------ */
    fdk_object *lvl = fdk_object_new(level_t);
    fdk_object *disp = fdk_object_new(display_t);
    fdk_signal_connect(lvl, "notify", on_notify, NULL);
    fdk_object_get_property(lvl, "level", &v);
    fdk_value_as_string(&v, text, sizeof(text));
    printf("properties: level starts at %s (the default)\n", text);
    fdk_value_clear(&v);
    fdk_object_get_property(lvl, "title", &v);
    printf("            title starts as \"%s\" (the zero default)\n",
           fdk_value_get_string(&v));
    fdk_value_clear(&v);

    fdk_value_set_int(&v, 55);
    printf("writing level 55 and 56 (the second notifies too):\n");
    fdk_object_set_property(lvl, "level", &v);
    fdk_value_set_int(&v, 56);
    fdk_object_set_property(lvl, "level", &v);
    fdk_value_set_int(&v, 56);
    printf("writing level 56 again (equal: silent):\n");
    fdk_object_set_property(lvl, "level", &v);
    fdk_value_set_int(&v, 999);
    printf("writing level 999 (the validator clamps to 100):\n");
    fdk_object_set_property(lvl, "level", &v);
    fdk_value_clear(&v);

    /* --- grouped notifications -------------------------------------- */
    printf("frozen writes (three changes, two properties):\n");
    fdk_object_freeze_notify(lvl);
    fdk_value_set_int(&v, 20);
    fdk_object_set_property(lvl, "level", &v);
    fdk_value_set_int(&v, 25);
    fdk_object_set_property(lvl, "level", &v);   /* deduped */
    fdk_value_set_string(&v, "grouped");
    fdk_object_set_property(lvl, "title", &v);
    fdk_value_clear(&v);
    printf("thaw (one notify per property, the final values):\n");
    fdk_object_thaw_notify(lvl);

    /* --- a bidirectional binding ------------------------------------ */
    printf("binding: Display.readout <-> Level.level "
           "(bidirectional):\n");
    fdk_binding *sync = fdk_binding_new(lvl, "level", disp, "readout",
                                        true, NULL, NULL);
    fdk_object_get_property(disp, "readout", &v);
    fdk_value_as_string(&v, text, sizeof(text));
    printf("  the initial sync moved %s to the display\n", text);
    fdk_value_clear(&v);
    fdk_value_set_int(&v, 31);
    fdk_object_set_property(lvl, "level", &v);
    fdk_value_clear(&v);
    fdk_object_get_property(disp, "readout", &v);
    fdk_value_as_string(&v, text, sizeof(text));
    printf("  after writing the level: the readout is %s\n", text);
    fdk_value_clear(&v);
    fdk_value_set_int(&v, 12);
    fdk_object_set_property(disp, "readout", &v);
    fdk_value_clear(&v);
    fdk_object_get_property(lvl, "level", &v);
    fdk_value_as_string(&v, text, sizeof(text));
    printf("  and the far side flows back: level = %s\n", text);
    fdk_value_clear(&v);
    fdk_object_unref((fdk_object *)sync);

    /* --- a transform binding ---------------------------------------- */
    printf("binding with a transform: Level.level -> "
           "Display.caption:\n");
    fdk_binding *cap = fdk_binding_new(lvl, "level", disp, "caption",
                                       false, to_caption, NULL);
    fdk_object_get_property(disp, "caption", &v);
    printf("  caption now \"%s\"\n", fdk_value_get_string(&v));
    fdk_value_clear(&v);
    fdk_object_unref((fdk_object *)cap);

    /* --- the teardown order ----------------------------------------- */
    printf("closing (values release after the finalize chain; the "
           "display dies first, then the level):\n");
    fdk_object_unref(disp);
    fdk_object_unref(lvl);
    printf("done — properties, values and bindings are foundation: "
           "no fdk_init, no backend, no window.\n");
    return 0;
}
