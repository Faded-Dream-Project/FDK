#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static double linear(int c)
{
    double s = c / 255.0;
    return s <= .04045 ? s / 12.92 : pow((s + .055) / 1.055, 2.4);
}

static int encode(double l)
{
    double s = l <= .0031308 ? 12.92 * l : 1.055 * pow(l, 1 / 2.4) - .055;
    return (int)(255 * s + .5);
}

static fdk_color mix(fdk_color a, fdk_color b, double t)
{
    fdk_color out = 0xff000000u;
    for (int i = 0; i <= 16; i += 8) {
        double x = linear((a >> i) & 255), y = linear((b >> i) & 255);
        out |= (unsigned)encode(x + (y - x) * t) << i;
    }
    return out;
}

static double luminance(fdk_color a)
{
    return .2126 * linear(fdk_color_r(a)) + .7152 * linear(fdk_color_g(a))
           + .0722 * linear(fdk_color_b(a));
}

static double contrast(fdk_color a, fdk_color b)
{
    double x = luminance(a) + .05, y = luminance(b) + .05;
    return x > y ? x / y : y / x;
}

fdk_color fdk__accent_ink(fdk_color accent)
{
    return luminance(accent)>.179 ? 0xff000000 : 0xffffffff;
}

void fdk__design_accent(fdk_design *d, fdk_color accent)
{
    const fdk_color black = 0xff000000, white = 0xffffffff;
    fdk_color fg = fdk__accent_ink(accent);
    fdk_color end = fg == black ? white : black;
    d->theme.accent = d->selection = accent;
    d->accent_fg = fg;
    d->accent_hover = mix(accent, end, .11);
    d->accent_active = mix(accent, end, .23);
    /* At the black/white endpoints, tint toward the other pole. */
    if (d->accent_hover == accent || d->accent_hover == d->accent_active) {
        d->accent_hover = mix(accent, fg, .025);
        d->accent_active = mix(accent, fg, .06);
    }
    d->disabled = mix(d->theme.text, accent, .08);
    d->focus_ring = accent;
    for (int i = 1; i <= 20; i++) {
        if (contrast(d->focus_ring, d->theme.window_bg) >= 3
            && contrast(d->focus_ring, d->theme.widget_bg_active) >= 3
            && contrast(d->focus_ring, d->view_bg) >= 3)
            break;
        d->focus_ring = mix(accent, d->theme.text, i / 20.);
    }
}

void fdk_design_init(fdk_design *out, fdk_style style, fdk_color accent)
{
    if (!out)
        return;
    bool light = style == FDK_STYLE_LIGHT;
    bool high = style == FDK_STYLE_HIGH_CONTRAST;
    *out = (fdk_design){
        .space = {4, 8, 12, 16, 24}, .radius = {6, 10, 16},
        .duration_ms = {100, 150, 200, 300},
        .type = {{13,400,18}, {16,400,22}, {16,600,22}, {22,700,28}, {34,700,42}},
        .elevation = {{0,0,0}, {1,4,12}, {4,12,20}, {10,28,28}},
        .standard = {.2,0,0,1}, .decelerate = {0,0,0,1}, .accelerate = {.4,0,1,1},
        .desktop_scale = 1,
        .view_bg = light ? 0xffffffff : high ? 0xff000000 : 0xff16171b,
        .headerbar = light ? 0xffebebef : high ? 0xff000000 : 0xff28292e,
        .card = light ? 0xffffffff : high ? 0xff000000 : 0xff303136,
        .destructive = light ? 0xffa51b36 : 0xffffa3ad,
        .success = light ? 0xff106338 : 0xff80e2a2,
        .warning = light ? 0xff794600 : 0xffffcf76,
        .error = light ? 0xff981a1a : 0xffffaba0,
        .scrollbar = light ? 0xff686871 : 0xffbcbcc6,
        .shadow = 0x47000000,
    };
    fdk_theme *t = &out->theme;
    t->font_size = out->type[1].size;
    t->pad = t->spacing = out->space[1];
    t->window_bg = light ? 0xfff6f6f8 : high ? 0xff000000 : 0xff202126;
    t->widget_bg = light ? 0xffe6e6ea : high ? 0xff000000 : 0xff34353a;
    t->widget_bg_hover = light ? 0xffdcdce2 : high ? 0xff161616 : 0xff3d3e44;
    t->widget_bg_active = light ? 0xffd0d0d8 : high ? 0xff292929 : 0xff44454c;
    t->border = light ? 0xffbdbdc6 : high ? 0xffffffff : 0xff53545b;
    t->text = light ? 0xff202126 : high ? 0xffffffff : 0xfffafafd;
    t->text_dim = light ? 0xff494951 : high ? 0xffffffff : 0xffc7c7cf;
    if (!accent)
        accent = light ? 0xff2458af : high ? 0xffffff00 : 0xff96c2ff;
    fdk__design_accent(out, accent);
}

int fdk_design_load(fdk_design *d, const char *path)
{
    return d ? fdk__theme_parse(&d->theme, d, path) : -1;
}

void fdk_design_current(fdk_design *out)
{
    if (!out)
        return;
    fdk_preferences p = {0};
    fdk__desktop_read(&p);
    fdk__portal_read(&p);
    const char *name = getenv("FDK_THEME");
    const char *accent = getenv("FDK_ACCENT");
    const char *motion = getenv("FDK_REDUCE_MOTION");
    if (accent && accent[0] == '#' && strlen(accent) == 7
        && strspn(accent+1, "0123456789abcdefABCDEF") == 6)
        p.accent = 0xff000000u | (unsigned)strtoul(accent+1, NULL, 16);
    fdk_style style = p.scheme == FDK_THEME_LIGHT ? FDK_STYLE_LIGHT : FDK_STYLE_DARK;
    /* The portal's first ReadOne reply arrives asynchronously. Start
     * with the same dark palette as an explicit prefer-dark response,
     * so a pending preference does not recolor a mapped window. */
    const char *bus = getenv("DBUS_SESSION_BUS_ADDRESS");
    bool unspecified = p.scheme == FDK_THEME_UNKNOWN && (!bus || !*bus);
    if (name && !strcmp(name, "light")) {
        style = FDK_STYLE_LIGHT;
        unspecified = false;
    } else if (name && !strcmp(name, "dark")) {
        style = FDK_STYLE_DARK;
        unspecified = false;
    } else if (name && !strcmp(name, "high-contrast")) {
        style = FDK_STYLE_HIGH_CONTRAST;
        unspecified = false;
    }
    fdk_design_init(out, style, p.accent);
    if (unspecified) {
        /* Preserve the original dark defaults on unconfigured desktops. */
        fdk_theme_default(&out->theme);
        fdk__design_accent(out, p.accent ? p.accent : out->theme.accent);
    }
    out->reduce_motion = p.motion == 1;
    if (motion && (!strcmp(motion, "1") || !strcmp(motion, "0")))
        out->reduce_motion = *motion == '1';
    if (p.scale > 1)
        out->desktop_scale = p.scale;
    else if (p.dpi)
        out->desktop_scale = p.dpi / (96. * 1024);
    if (out->reduce_motion)
        memset(out->duration_ms, 0, sizeof out->duration_ms);
}
