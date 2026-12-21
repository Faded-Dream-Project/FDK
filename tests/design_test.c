#include "fdk_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "%s:%d %s\n", __FILE__, __LINE__, #test); return 1; } } while (0)

static double channel(unsigned c)
{
    double x = c / 255.;
    return x <= .04045 ? x / 12.92 : pow((x + .055) / 1.055, 2.4);
}

static double light(fdk_color c)
{
    return .05 + .2126 * channel(fdk_color_r(c)) + .7152 * channel(fdk_color_g(c))
           + .0722 * channel(fdk_color_b(c));
}

static int pairs;
static double minimum = 100;
static int check_pair(fdk_color a, fdk_color b, double threshold)
{
    double ratio = light(a) / light(b);
    if (ratio < 1)
        ratio = 1 / ratio;
    if (threshold == 4.5 && ratio < minimum)
        minimum = ratio;
    pairs++;
    if (ratio >= threshold)
        return 1;
    fprintf(stderr, "%08x on %08x = %.4f\n", a, b, ratio);
    return 0;
}

static int palettes(const char *file)
{
    fdk_design d;
    const unsigned accents[] = {0, 0xff000000, 0xffffffff, 0xff757575,
                                0xff00ff00, 0xfffd3624, 0xff2e50ee, 0xfffdee00};
    for (int s = 0; s < 3; s++) {
        for (size_t i = 0; i < sizeof accents / sizeof *accents; i++) {
            fdk_design_init(&d, s, accents[i]);
            const unsigned surfaces[] = {d.theme.window_bg, d.view_bg, d.headerbar,
                d.card, d.theme.widget_bg, d.theme.widget_bg_hover, d.theme.widget_bg_active};
            const unsigned text[] = {d.theme.text, d.theme.text_dim, d.disabled,
                d.success, d.warning, d.error, d.destructive};
            for (size_t j = 0; j < sizeof surfaces / sizeof *surfaces; j++) {
                for (size_t k = 0; k < sizeof text / sizeof *text; k++)
                    CHECK(check_pair(text[k], surfaces[j], 4.5));
                CHECK(check_pair(d.focus_ring, surfaces[j], 3));
                CHECK(check_pair(d.scrollbar, surfaces[j], 3));
            }
            CHECK(check_pair(d.accent_fg, d.theme.accent, 4.5));
            CHECK(check_pair(d.accent_fg, d.accent_hover, 4.5));
            CHECK(check_pair(d.accent_fg, d.accent_active, 4.5));
            CHECK(check_pair(d.accent_fg, d.selection, 4.5));
            CHECK(d.accent_active != d.accent_hover && d.theme.accent != d.accent_hover);
        }
    }
    CHECK(fdk_design_load(&d, file) == 0);
    CHECK(d.theme.pad == 12 && d.card == 0xffc0ffee && d.theme.accent == 0xff112233);
    CHECK(d.theme.font_size == 16 && d.accent_fg == 0xffffffff);
    printf("contrast pairs=%d minimum text=%.3f\n", pairs, minimum);
    return 0;
}

static int desktop(const char *path)
{
    unsigned char data[4096];
    FILE *f = fopen(path, "rb");
    CHECK(f);
    size_t n = fread(data, 1, sizeof data, f);
    fclose(f);
    fdk_preferences p = {0};
    for (size_t i = 0; i < n; i++) {
        CHECK(!fdk__xsettings(&p, data, i));
        CHECK(!p.scheme && !p.dpi && !p.scale && !p.motion && !p.accent);
    }
    CHECK(fdk__xsettings(&p, data, n));
    CHECK(p.dpi == 144 * 1024 && p.scale == 2 && p.motion == 1
          && p.scheme == FDK_THEME_DARK && p.accent == 0xff336699);
    CHECK(fdk_init(FDK_PLATFORM_X11) == 0);
    Display *d = XOpenDisplay(NULL);
    CHECK(d);
    Atom sel = XInternAtom(d, "_XSETTINGS_S0", False);
    Atom prop = XInternAtom(d, "_XSETTINGS_SETTINGS", False);
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
    XChangeProperty(d, w, prop, prop, 8, PropModeReplace, data, (int)n);
    XSetSelectionOwner(d, sel, w, CurrentTime);
    XSync(d, False);
    fdk_design design;
    fdk_design_current(&design);
    CHECK(design.desktop_scale == 2 && design.reduce_motion
          && design.theme.accent == 0xff336699 && fdk_system_theme_get() == FDK_THEME_DARK);
    fdk_window_desc desc = { .width=200, .height=100, .csd=FDK_CSD_OFF };
    fdk_window *scaled = fdk_window_create(&desc);
    CHECK(scaled && fdk_window_scale(scaled)==2);
    CHECK(fdk_canvas_width(fdk_window_canvas(scaled))==400);
    CHECK(fdk_widget_create(scaled));
    XDeleteProperty(d, w, prop);
    XSync(d, False);
    fdk_design_current(&design);
    CHECK(design.desktop_scale == 1 && !design.reduce_motion);
    CHECK(fdk__design_refresh());
    CHECK(fdk_window_scale(scaled)==1);
    fdk_window_destroy(scaled);
    XCloseDisplay(d);
    fdk_shutdown();
    return 0;
}

static int live(const char *backend, const char *dir)
{
    CHECK(fdk_init(!strcmp(backend, "x11") ? FDK_PLATFORM_X11 : FDK_PLATFORM_WAYLAND) == 0);
    fdk_window_desc desc = {.title="Preference probe", .width=320, .height=200};
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win && fdk_widget_create(win));
    for (int i = 0; i < 3; i++) {
        const fdk_color expected[] = {0xfff6f6f8, 0xff202126, 0xff000000};
        if (i == 2) {
            setenv("FDK_THEME", "high-contrast", 1);
            setenv("FDK_ACCENT", "#123456", 1);
            setenv("FDK_REDUCE_MOTION", "0", 1);
        }
        uint64_t deadline = fdk_time_ms() + 5000;
        fdk_design d;
        for (;;) {
            fdk_event ev;
            fdk_wait_event(&ev, 25);
            fdk_design_current(&d);
            if (d.theme.window_bg == expected[i] && d.reduce_motion == (i != 2)
                && d.theme.accent == (i == 2 ? 0xff123456u : 0xff4080bfu)) {
                fdk_widget_frame(win);
                if (fdk_canvas_pixels(fdk_window_canvas(win))[0] == expected[i])
                    break;
            }
            CHECK(fdk_time_ms() < deadline);
        }
        CHECK(d.duration_ms[1] == (i == 2 ? 150 : 0));
        char path[4096];
        snprintf(path, sizeof path, "%s/%d.ppm", dir, i);
        CHECK(fdk_canvas_write_ppm(fdk_window_canvas(win), path) == 0);
        printf("frame %d\n", i);
        fflush(stdout);
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc == 3);
    if (!strcmp(argv[1], "palette"))
        return palettes(argv[2]);
    if (!strcmp(argv[1], "xsettings"))
        return desktop(argv[2]);
    return live(argv[1], argv[2]);
}
