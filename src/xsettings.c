#include "fdk_internal.h"
#include <string.h>

static unsigned number(const unsigned char *p, int n, bool be)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++)
        v = (v << 8) | p[be ? i : n - 1 - i];
    return v;
}

static bool key(const unsigned char *p, size_t n, const char *s)
{
    return strlen(s) == n && !memcmp(p, s, n);
}

/* Parse into a copy. Invalid trailing records invalidate the whole update. */
bool fdk__xsettings(fdk_preferences *out, const unsigned char *p, size_t n)
{
    if (!p || n < 12 || n > 1024 * 1024 || p[0] > 1)
        return false;
    fdk_preferences prefs = *out;
    bool be = p[0] == 1;
    unsigned count = number(p + 8, 4, be);
    size_t i = 12;
    while (count--) {
        if (n - i < 4)
            return false;
        int type = p[i];
        unsigned len = number(p + i + 2, 2, be);
        const unsigned char *name = p + i + 4;
        i += 4 + ((len + 3) & ~3u);
        if (i > n || n - i < 8)
            return false;
        i += 4; /* last-change serial */
        unsigned v = number(p + i, 4, be);
        if (type == 0) {
            if (key(name, len, "Gtk/EnableAnimations"))
                prefs.motion = v ? 2 : 1;
            if (key(name, len, "Gtk/ApplicationPreferDarkTheme"))
                prefs.scheme = v ? FDK_THEME_DARK : FDK_THEME_LIGHT;
            if (key(name, len, "Gdk/WindowScalingFactor") && v && v <= 8)
                prefs.scale = (int)v;
            if (key(name, len, "Xft/DPI") && v >= 48 * 1024 && v <= 768 * 1024)
                prefs.dpi = (int)v;
            i += 4;
        } else if (type == 1) {
            i += 4;
            if (v > n - i)
                return false;
            if (key(name, len, "Net/ThemeName") && v) {
                bool dark = false;
                for (unsigned j = 0; j + 4 <= v; j++) {
                    const unsigned char *s = p + i + j;
                    if ((s[0] | 32) == 'd' && (s[1] | 32) == 'a'
                        && (s[2] | 32) == 'r' && (s[3] | 32) == 'k')
                        dark = true;
                }
                prefs.scheme = dark ? FDK_THEME_DARK : FDK_THEME_LIGHT;
            }
            i += (v + 3) & ~3u;
        } else if (type == 2 && n - i >= 8) {
            if (key(name, len, "Gtk/AccentColor"))
                prefs.accent = FDK_RGB(number(p+i, 2, be) >> 8,
                                       number(p+i+2, 2, be) >> 8,
                                       number(p+i+4, 2, be) >> 8);
            i += 8;
        } else {
            return false;
        }
        if (i > n)
            return false;
    }
    if (i != n)
        return false;
    *out = prefs;
    return true;
}
