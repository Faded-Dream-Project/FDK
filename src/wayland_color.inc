/* wp_color_manager_v1 — Wayland's colour management protocol (staging,
 * version 1). FDK tells the compositor the colour space of every window's
 * content (an image description per space, shared by the surfaces that
 * show it: sRGB for an ordinary window, the space of a canvas made in
 * one) and reads each output's image description for
 * fdk_window_output_color. The descriptions are parametric (named
 * transfer function and primaries), which a compositor must support to
 * offer the protocol. The wire tables follow the protocol XML
 * (color-management-v1.xml); the helpers are libwayland's, loaded with
 * the rest (platform_wayland.c).
 *
 * A window whose canvas is in a wide space shows its samples as they
 * are (8 bits per channel of the space) while its description is set:
 * `color_native` on the window says so, and the present copies that
 * view. Without the protocol, or when the compositor refuses the
 * description, the window shows the sRGB view instead (clipped). */

enum {
    CM_PRIMARIES_SRGB = 1, CM_PRIMARIES_BT2020 = 6,
    CM_PRIMARIES_DISPLAY_P3 = 9, CM_PRIMARIES_ADOBE_RGB = 10,
    CM_TF_BT1886 = 1, CM_TF_GAMMA22 = 2, CM_TF_EXT_LINEAR = 5,
    CM_TF_SRGB = 9, CM_TF_ST2084_PQ = 11, CM_TF_HLG = 13,
    CM_INTENT_PERCEPTUAL = 0,
    CM_FEATURE_PARAMETRIC = 1, CM_FEATURE_SET_LUMINANCES = 4,
    CM_CAUSE_LOW_VERSION = 0,
};

static const struct wl_interface wp_image_description_v1_interface,
    wp_image_description_info_v1_interface, wp_color_management_output_v1_interface;

static const struct wl_message cm_output_requests[] = {
    {"destroy", "", NULL},
    {"get_image_description", "n", (const struct wl_interface *[]){ &wp_image_description_v1_interface }},
};
static const struct wl_message cm_output_events[] = {
    {"image_description_changed", "", NULL},
};
static const struct wl_interface wp_color_management_output_v1_interface = {
    "wp_color_management_output_v1", 1, 2, cm_output_requests, 1, cm_output_events
};

static const struct wl_message cm_surface_requests[] = {
    {"destroy", "", NULL},
    {"set_image_description", "ou", (const struct wl_interface *[]){ &wp_image_description_v1_interface, NULL }},
    {"unset_image_description", "", NULL},
};
static const struct wl_interface wp_color_management_surface_v1_interface = {
    "wp_color_management_surface_v1", 1, 3, cm_surface_requests, 0, NULL
};

static const struct wl_message desc_requests[] = {
    {"destroy", "", NULL},
    {"get_information", "n", (const struct wl_interface *[]){ &wp_image_description_info_v1_interface }},
};
static const struct wl_message desc_events[] = {
    {"failed", "us", NULL},
    {"ready", "u", NULL},
};
static const struct wl_interface wp_image_description_v1_interface = {
    "wp_image_description_v1", 1, 2, desc_requests, 2, desc_events
};

static const struct wl_message creator_requests[] = {
    {"create", "n", (const struct wl_interface *[]){ &wp_image_description_v1_interface }},
    {"set_tf_named", "u", NULL},
    {"set_tf_power", "uu", NULL},
    {"set_primaries_named", "u", NULL},
    {"set_primaries", "ffffffff", NULL},
    {"set_luminances", "uuu", NULL},
    {"set_mastering_display_primaries", "iiiiiiii", NULL},
    {"set_mastering_luminance", "uu", NULL},
    {"set_max_cll", "uu", NULL},
    {"set_max_fall", "uu", NULL},
};
static const struct wl_interface wp_image_description_creator_params_v1_interface = {
    "wp_image_description_creator_params_v1", 1, 10, creator_requests, 0, NULL
};

static const struct wl_message info_events[] = {
    {"done", "", NULL},
    {"icc_file", "hu", NULL},
    {"primaries", "iiiiiiii", NULL},
    {"primaries_named", "u", NULL},
    {"tf_power", "u", NULL},
    {"tf_named", "u", NULL},
    {"luminances", "uuu", NULL},
    {"target_primaries", "iiiiiiii", NULL},
    {"target_luminance", "uu", NULL},
    {"target_max_cll", "u", NULL},
    {"target_max_fall", "u", NULL},
};
static const struct wl_interface wp_image_description_info_v1_interface = {
    "wp_image_description_info_v1", 1, 0, NULL, 11, info_events
};

static const struct wl_message cm_manager_requests[] = {
    {"destroy", "", NULL},
    {"get_output", "no", (const struct wl_interface *[]){ &wp_color_management_output_v1_interface, &wl_output_interface }},
    {"get_surface", "no", (const struct wl_interface *[]){ &wp_color_management_surface_v1_interface, &wl_surface_interface }},
    {"get_surface_feedback", "no", (const struct wl_interface *[]){ NULL, &wl_surface_interface }},
    {"create_icc_creator", "n", NULL},
    {"create_parametric_creator", "n", (const struct wl_interface *[]){ &wp_image_description_creator_params_v1_interface }},
    {"create_windows_scrgb", "n", NULL},
};
static const struct wl_message cm_manager_events[] = {
    {"supported_intent", "u", NULL},
    {"supported_feature", "u", NULL},
    {"supported_tf_named", "u", NULL},
    {"supported_primaries_named", "u", NULL},
    {"done", "", NULL},
};
static const struct wl_interface wp_color_manager_v1_interface = {
    "wp_color_manager_v1", 1, 7, cm_manager_requests, 5, cm_manager_events
};

/* ------------------------------------------------------------- the state ---
 * wl.color_manager: bound while the global exists; the advertised sets
 * arrive before wl.color_done. wl.color_desc[s]: the image description
 * of space s, shared by every surface that shows it. The data of a
 * description's listener tells an output's (CM_TAG_OUTPUT + slot) from a
 * space's (CM_TAG_SPACE + space). */

#define CM_TAG_SPACE 0x100
#define CM_TAG_OUTPUT 0x200

static void cm_manager_supported_intent(void *data, struct wl_proxy *proxy, uint32_t intent)
{
    (void)data; (void)proxy;
    if (intent <= 31)
        wl.color_intents |= 1u << intent;
}

static void cm_manager_supported_feature(void *data, struct wl_proxy *proxy, uint32_t feature)
{
    (void)data; (void)proxy;
    if (feature == CM_FEATURE_PARAMETRIC)
        wl.color_parametric = true;
    else if (feature == CM_FEATURE_SET_LUMINANCES)
        wl.color_luminances = true;
}

static void cm_manager_supported_tf(void *data, struct wl_proxy *proxy, uint32_t tf)
{
    (void)data; (void)proxy;
    if (tf > 0 && tf <= 31)
        wl.color_tfs |= 1u << tf;
}

static void cm_manager_supported_primaries(void *data, struct wl_proxy *proxy, uint32_t primaries)
{
    (void)data; (void)proxy;
    if (primaries > 0 && primaries <= 31)
        wl.color_primaries_set |= 1u << primaries;
}

static void cm_manager_done(void *data, struct wl_proxy *proxy)
{
    (void)data; (void)proxy;
    wl.color_done = true;
}

static const struct {
    void (*supported_intent)(void *data, struct wl_proxy *proxy, uint32_t intent);
    void (*supported_feature)(void *data, struct wl_proxy *proxy, uint32_t feature);
    void (*supported_tf_named)(void *data, struct wl_proxy *proxy, uint32_t tf);
    void (*supported_primaries_named)(void *data, struct wl_proxy *proxy, uint32_t primaries);
    void (*done)(void *data, struct wl_proxy *proxy);
} cm_manager_listener = {
    cm_manager_supported_intent, cm_manager_supported_feature,
    cm_manager_supported_tf, cm_manager_supported_primaries, cm_manager_done
};

/* the protocol's names for an FDK space; false for a space the protocol
 * has no names for */
static bool cm_names_of(fdk_color_space space, uint32_t *primaries, uint32_t *tf)
{
    switch (space) {
    case FDK_COLOR_SRGB:        *primaries = CM_PRIMARIES_SRGB; *tf = CM_TF_SRGB; return true;
    case FDK_COLOR_LINEAR_SRGB: *primaries = CM_PRIMARIES_SRGB; *tf = CM_TF_EXT_LINEAR; return true;
    case FDK_COLOR_DISPLAY_P3:  *primaries = CM_PRIMARIES_DISPLAY_P3; *tf = CM_TF_SRGB; return true;
    case FDK_COLOR_ADOBE_RGB:   *primaries = CM_PRIMARIES_ADOBE_RGB; *tf = CM_TF_GAMMA22; return true;
    case FDK_COLOR_REC2020:     *primaries = CM_PRIMARIES_BT2020; *tf = CM_TF_BT1886; return true;
    case FDK_COLOR_REC2100_PQ:  *primaries = CM_PRIMARIES_BT2020; *tf = CM_TF_ST2084_PQ; return true;
    default: return false;
    }
}

/* the space the compositor can show as the canvas's: the protocol's
 * parametric descriptions, and the names of the space */
static bool wl_color_space_supported(fdk_color_space space)
{
    uint32_t primaries, tf;
    if (!wl.color_manager || !wl.color_done || !wl.color_parametric)
        return false;
    if (!cm_names_of(space, &primaries, &tf))
        return false;
    return (wl.color_tfs & (1u << tf)) && (wl.color_primaries_set & (1u << primaries));
}

static void color_manager_bind(uint32_t name)
{
    wl.color_manager = fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.registry,
        WL_REGISTRY_BIND, &wp_color_manager_v1_interface, name, "wp_color_manager_v1", 1u, NULL);
    wl.color_manager_name = name;
    if (wl.color_manager)
        fdk__wl_proxy_add_listener(wl.color_manager, (void (**)(void))&cm_manager_listener, NULL);
}

/* an image description became ready or failed: a space's is kept for
 * every surface, an output's is asked for its information */
/* the listener's data is the tag (wl_proxy_add_listener sets the user
 * data to it) */
static void cm_desc_failed(void *data, struct wl_proxy *proxy, uint32_t cause, const char *msg)
{
    (void)cause; (void)msg;
    uintptr_t tag = (uintptr_t)data;
    if (tag >= CM_TAG_OUTPUT) {
        int slot = (int)(tag - CM_TAG_OUTPUT);
        if (slot < wl.n_outputs)
            wl.outputs[slot].cm_desc = NULL;
    } else if (tag >= CM_TAG_SPACE) {
        int space = (int)(tag - CM_TAG_SPACE);
        if (space < FDK_COLOR_COUNT) {
            wl.color_desc[space] = NULL;
            wl.color_desc_state[space] = 3;
        }
    }
    fdk__wl_proxy_marshal(proxy, 0 /* destroy */);
    fdk__wl_proxy_destroy(proxy);
}

struct cm_info_listener {
    void (*done)(void *data, struct wl_proxy *proxy);
    void (*icc_file)(void *data, struct wl_proxy *proxy, int fd, uint32_t size);
    void (*primaries)(void *data, struct wl_proxy *proxy, int32_t rx, int32_t ry,
                      int32_t gx, int32_t gy, int32_t bx, int32_t by, int32_t wx, int32_t wy);
    void (*primaries_named)(void *data, struct wl_proxy *proxy, uint32_t primaries);
    void (*tf_power)(void *data, struct wl_proxy *proxy, uint32_t eexp);
    void (*tf_named)(void *data, struct wl_proxy *proxy, uint32_t tf);
    void (*luminances)(void *data, struct wl_proxy *proxy, uint32_t min_lum,
                       uint32_t max_lum, uint32_t reference);
    void (*target_primaries)(void *data, struct wl_proxy *proxy, int32_t rx, int32_t ry,
                             int32_t gx, int32_t gy, int32_t bx, int32_t by, int32_t wx, int32_t wy);
    void (*target_luminance)(void *data, struct wl_proxy *proxy, uint32_t min_lum, uint32_t max_lum);
    void (*target_max_cll)(void *data, struct wl_proxy *proxy, uint32_t max_cll);
    void (*target_max_fall)(void *data, struct wl_proxy *proxy, uint32_t max_fall);
};
static const struct cm_info_listener cm_info_listener;

static void cm_desc_ready(void *data, struct wl_proxy *proxy, uint32_t identity)
{
    (void)identity;
    uintptr_t tag = (uintptr_t)data;
    if (tag >= CM_TAG_OUTPUT) {
        /* the output's description: its information says the space */
        /* the description lives until the information ends (done) */
        struct wl_proxy *info = fdk__wl_proxy_marshal_constructor(proxy, 1 /* get_information */,
                                                                 &wp_image_description_info_v1_interface, NULL);
        if (info)
            fdk__wl_proxy_add_listener(info, (void (**)(void))&cm_info_listener, (void *)(uintptr_t)tag);
        return;
    }
    int space = (int)(tag - CM_TAG_SPACE);
    if (space >= 0 && space < FDK_COLOR_COUNT)
        wl.color_desc_state[space] = 2;
}

static const struct {
    void (*failed)(void *data, struct wl_proxy *proxy, uint32_t cause, const char *msg);
    void (*ready)(void *data, struct wl_proxy *proxy, uint32_t identity);
} cm_desc_listener = { cm_desc_failed, cm_desc_ready };

/* the information of an output's image description: the named
 * transfer function and primaries, else the chromaticities nearest to a
 * named set, and the luminances; `done` ends it (a destructor) */
static void cm_info_primaries_named(void *data, struct wl_proxy *proxy, uint32_t primaries)
{
    (void)proxy;
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot < wl.n_outputs)
        wl.outputs[slot].cm_primaries = primaries;
}

static void cm_info_tf_named(void *data, struct wl_proxy *proxy, uint32_t tf)
{
    (void)proxy;
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot < wl.n_outputs)
        wl.outputs[slot].cm_tf = tf;
}

static void cm_info_tf_power(void *data, struct wl_proxy *proxy, uint32_t eexp)
{
    (void)proxy;
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot < wl.n_outputs) {
        /* Adobe RGB's gamma 2.19921875 rounds to 2.2 in the protocol's
         * fixed point: a power curve of 2.2 is that name here */
        if (eexp >= 21900 && eexp <= 22100)
            wl.outputs[slot].cm_tf = CM_TF_GAMMA22;
    }
}

static void cm_info_primaries(void *data, struct wl_proxy *proxy, int32_t rx, int32_t ry,
                              int32_t gx, int32_t gy, int32_t bx, int32_t by,
                              int32_t wx, int32_t wy)
{
    (void)proxy;
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot >= wl.n_outputs)
        return;
    /* the chromaticities of the named sets (x, y of red, green, blue and
     * white, times a million): the nearest within 0.001 is the name */
    static const int32_t sets[][8] = {
        { 640000, 330000, 300000, 600000, 150000, 60000, 312700, 329000 },  /* sRGB / BT.709 */
        { 708000, 292000, 170000, 797000, 131000, 46000, 312700, 329000 },  /* BT.2020 */
        { 680000, 320000, 265000, 690000, 150000, 60000, 312700, 329000 },  /* DCI-P3 D65 (display P3) */
        { 640000, 330000, 210000, 710000, 150000, 60000, 312700, 329000 },  /* Adobe RGB (1998) */
    };
    static const uint32_t names[] = { CM_PRIMARIES_SRGB, CM_PRIMARIES_BT2020,
                                      CM_PRIMARIES_DISPLAY_P3, CM_PRIMARIES_ADOBE_RGB };
    int32_t c[8] = { rx, ry, gx, gy, bx, by, wx, wy };
    for (size_t s = 0; s < sizeof sets / sizeof sets[0]; s++) {
        bool near = true;
        for (int k = 0; k < 8; k++)
            if (c[k] - sets[s][k] > 1000 || sets[s][k] - c[k] > 1000)
                near = false;
        if (near) {
            wl.outputs[slot].cm_primaries = names[s];
            return;
        }
    }
}

static void cm_info_luminances(void *data, struct wl_proxy *proxy, uint32_t min_lum,
                               uint32_t max_lum, uint32_t reference)
{
    (void)proxy; (void)reference;
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot < wl.n_outputs) {
        wl.outputs[slot].cm_min_lum = min_lum / 10000.0;
        wl.outputs[slot].cm_max_lum = max_lum;
    }
}

static void cm_info_done(void *data, struct wl_proxy *proxy)
{
    (void)data;
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot < wl.n_outputs) {
        wl.outputs[slot].cm_known = true;
        push_event(NULL, FDK_EVENT_MONITORS_CHANGED);
        if (wl.outputs[slot].cm_desc) {
            fdk__wl_proxy_marshal(wl.outputs[slot].cm_desc, 0 /* destroy */);
            fdk__wl_proxy_destroy(wl.outputs[slot].cm_desc);
            wl.outputs[slot].cm_desc = NULL;
        }
    }
    fdk__wl_proxy_destroy(proxy); /* done is a destructor */
}

static const struct cm_info_listener cm_info_listener = {
    cm_info_done, NULL, cm_info_primaries, cm_info_primaries_named, cm_info_tf_power,
    cm_info_tf_named, cm_info_luminances, NULL, NULL, NULL, NULL
};

static void cm_output_changed(void *data, struct wl_proxy *proxy)
{
    int slot = (int)((uintptr_t)data - CM_TAG_OUTPUT);
    if (slot < 0 || slot >= wl.n_outputs)
        return;
    wl.outputs[slot].cm_known = false;
    struct wl_proxy *desc = fdk__wl_proxy_marshal_constructor(proxy, 1 /* get_image_description */,
                                                              &wp_image_description_v1_interface, NULL);
    if (!desc)
        return;
    fdk__wl_proxy_add_listener(desc, (void (**)(void))&cm_desc_listener,
                               (void *)(uintptr_t)(CM_TAG_OUTPUT + (unsigned)slot));
    wl.outputs[slot].cm_desc = desc;
}

static const struct {
    void (*image_description_changed)(void *data, struct wl_proxy *proxy);
} cm_output_listener = { cm_output_changed };

/* the colour object of a bound output: its description is read now and
 * again whenever it changes */
static void color_output_attach(int slot)
{
    if (!wl.color_manager || wl.outputs[slot].cm)
        return;
    struct wl_proxy *out = fdk__wl_proxy_marshal_constructor(wl.color_manager, 1 /* get_output */,
        &wp_color_management_output_v1_interface, NULL, wl.outputs[slot].proxy);
    if (!out)
        return;
    void *tag = (void *)(uintptr_t)(CM_TAG_OUTPUT + (unsigned)slot);
    fdk__wl_proxy_add_listener(out, (void (**)(void))&cm_output_listener, tag);
    wl.outputs[slot].cm = out;
    cm_output_changed(tag, out);
}

/* the image description of a space, created on first use; 2 once the
 * compositor says ready, 3 when it failed, 1 while pending */
static int color_desc_state(fdk_color_space space)
{
    if (space < 0 || space >= FDK_COLOR_COUNT || !wl.color_manager)
        return 3;
    if (wl.color_desc_state[space] != 0)
        return wl.color_desc_state[space];
    uint32_t primaries, tf;
    if (!cm_names_of(space, &primaries, &tf) || !wl.color_parametric)
        return wl.color_desc_state[space] = 3;
    wl.color_desc_state[space] = 1;
    struct wl_proxy *creator = fdk__wl_proxy_marshal_constructor(wl.color_manager,
        5 /* create_parametric_creator */, &wp_image_description_creator_params_v1_interface, NULL);
    if (!creator)
        return wl.color_desc_state[space] = 3;
    fdk__wl_proxy_marshal(creator, 1 /* set_tf_named */, tf);
    fdk__wl_proxy_marshal(creator, 3 /* set_primaries_named */, primaries);
    if (space == FDK_COLOR_REC2100_PQ && wl.color_luminances) {
        /* the PQ curve's own range: 0..10,000 cd/m², 203 cd/m² the
         * reference white (ITU-R BT.2408) FDK maps sRGB white to */
        fdk__wl_proxy_marshal(creator, 5 /* set_luminances */, 1u, 10000u, 2030000u);
    }
    struct wl_proxy *desc = fdk__wl_proxy_marshal_constructor(creator, 0 /* create */,
                                                             &wp_image_description_v1_interface, NULL);
    fdk__wl_proxy_destroy(creator); /* create is a destructor */
    if (!desc)
        return wl.color_desc_state[space] = 3;
    fdk__wl_proxy_add_listener(desc, (void (**)(void))&cm_desc_listener,
                               (void *)(uintptr_t)(CM_TAG_SPACE + (unsigned)space));
    wl.color_desc[space] = desc;
    return 1;
}

/* the colour object of a window's surface with the description of its
 * canvas's space set on it; the window waits for the compositor's answer
 * once (a roundtrip), so the first frame already carries it. A canvas in
 * a wide space is shown as it is only while the description is set */
static void color_surface_attach(fdk_window *win, wl_window *st)
{
    if (!wl.color_manager)
        return;
    st->cm_surface = fdk__wl_proxy_marshal_constructor(wl.color_manager, 2 /* get_surface */,
        &wp_color_management_surface_v1_interface, NULL, st->surface);
    if (!st->cm_surface)
        return;
    fdk_color_space space = fdk_canvas_get_color_space(&win->canvas);
    if (color_desc_state(space) == 1) {
        if (fdk__wl_display_roundtrip(wl.display) < 0)
            return;
        if (wl.color_desc_state[space] == 1)
            return; /* no answer: nothing is set */
    }
    if (wl.color_desc_state[space] != 2 || !wl.color_desc[space])
        return;
    uint32_t intent = (wl.color_intents & (1u << CM_INTENT_PERCEPTUAL))
                          ? CM_INTENT_PERCEPTUAL : 0;
    for (uint32_t i = 0; i < 32; i++)
        if (wl.color_intents & (1u << i)) {
            intent = i;
            break;
        }
    fdk__wl_proxy_marshal(st->cm_surface, 1 /* set_image_description */, wl.color_desc[space], intent);
    st->color_native = space != FDK_COLOR_SRGB;
}

static void color_surface_detach(wl_window *st)
{
    if (!st->cm_surface)
        return;
    fdk__wl_proxy_marshal(st->cm_surface, 0 /* destroy */);
    fdk__wl_proxy_destroy(st->cm_surface);
    st->cm_surface = NULL;
    st->color_native = false;
}

/* the protocol objects are gone (the global was removed, or the display
 * closes): every window shows its sRGB view from now on */
static void color_manager_drop(void)
{
    for (int s = 0; s < FDK_COLOR_COUNT; s++) {
        if (wl.color_desc[s])
            fdk__wl_proxy_destroy(wl.color_desc[s]);
        wl.color_desc[s] = NULL;
        wl.color_desc_state[s] = 0;
    }
    for (int i = 0; i < wl.n_outputs; i++) {
        if (wl.outputs[i].cm_desc)
            fdk__wl_proxy_destroy(wl.outputs[i].cm_desc);
        wl.outputs[i].cm_desc = NULL;
        if (wl.outputs[i].cm)
            fdk__wl_proxy_destroy(wl.outputs[i].cm);
        wl.outputs[i].cm = NULL;
        wl.outputs[i].cm_known = false;
    }
    if (wl.color_manager)
        fdk__wl_proxy_destroy(wl.color_manager);
    wl.color_manager = NULL;
    wl.color_done = false;
    wl.color_parametric = false;
    wl.color_luminances = false;
    wl.color_intents = 0;
    wl.color_tfs = 0;
    wl.color_primaries_set = 0;
    for (fdk_window *win = fdk__window_list; win; win = win->next)
        wl_state(win)->color_native = false;
}

/* the FDK space of an output's description: the pairs FDK knows */
static fdk_color_space cm_space_of(uint32_t primaries, uint32_t tf)
{
    if (tf == CM_TF_ST2084_PQ || tf == CM_TF_HLG) {
        if (primaries == CM_PRIMARIES_BT2020 && tf == CM_TF_ST2084_PQ)
            return FDK_COLOR_REC2100_PQ;
        return FDK_COLOR_COUNT;
    }
    switch (primaries) {
    case CM_PRIMARIES_SRGB:
        if (tf == CM_TF_SRGB) return FDK_COLOR_SRGB;
        if (tf == CM_TF_EXT_LINEAR) return FDK_COLOR_LINEAR_SRGB;
        return FDK_COLOR_COUNT;
    case CM_PRIMARIES_DISPLAY_P3:
        return tf == CM_TF_SRGB ? FDK_COLOR_DISPLAY_P3 : FDK_COLOR_COUNT;
    case CM_PRIMARIES_ADOBE_RGB:
        return tf == CM_TF_GAMMA22 ? FDK_COLOR_ADOBE_RGB : FDK_COLOR_COUNT;
    case CM_PRIMARIES_BT2020:
        return tf == CM_TF_BT1886 ? FDK_COLOR_REC2020 : FDK_COLOR_COUNT;
    default:
        return FDK_COLOR_COUNT;
    }
}

int fdk__wl_output_color(int index, fdk_output_color *out)
{
    if (!out || out->size < sizeof *out || index < 0 || index >= (wl.n_outputs > 0 ? wl.n_outputs : 1)) {
        fdk__set_error("output colour space: bad argument");
        return -1;
    }
    if (!wl.color_manager) {
        fdk__set_error("output colour space: the compositor has no colour management protocol");
        return -1;
    }
    out->space = FDK_COLOR_COUNT;
    out->primaries = out->transfer = 0;
    out->min_luminance = out->max_luminance = 0;
    out->hdr = false;
    if (wl.n_outputs == 0)
        return 0;
    if (wl.outputs[index].cm_known) {
        out->primaries = wl.outputs[index].cm_primaries;
        out->transfer = wl.outputs[index].cm_tf;
        out->space = cm_space_of(out->primaries, out->transfer);
        out->min_luminance = wl.outputs[index].cm_min_lum;
        out->max_luminance = wl.outputs[index].cm_max_lum;
        out->hdr = out->transfer == CM_TF_ST2084_PQ || out->transfer == CM_TF_HLG;
    }
    return 0;
}
