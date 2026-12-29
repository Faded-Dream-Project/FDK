/* Icon theme lookup against a theme tree built for the test: the
 * Directories of a theme are searched by distance from the size (Fixed,
 * Scalable, Threshold, ties in Directories order), icon files may come
 * from any root, then the Inherits chain, then hicolor, then the
 * unthemed directories; .png before .svg before .xpm. Names that could
 * leave the icon directories are refused and inheritance loops end. */
#include <fdk/fdk.h>
#include "../src/fdk_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[512];

/* remove the tree the test built */
static void rm_tree(const char *path)
{
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            char child[1024];
            snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            rm_tree(child);
        }
        closedir(d);
    }
    unlink(path);
    rmdir(path);
}

static void mk(const char *rel)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    char *p = path + 1;
    while (*p) {
        char *next = strchr(p, '/');
        if (next)
            *next = 0;
        mkdir(path, 0700);
        if (!next)
            break;
        *next++ = '/';
        p = next;
    }
}

static void put(const char *rel, const char *text)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *f = fopen(path, "wb");
    if (!f)
        fprintf(stderr, "cannot write %s\n", path);
    assert(f);
    assert(fputs(text, f) >= 0);
    fclose(f);
}

/* a one-pixel PNG is not needed: the lookup only reads the file */
#define ICON(rel) put(rel, "x")

static void expect(const char *theme, const char *icon, int size, const char *rel)
{
    char *found = fdk_icon_theme_lookup(theme, icon, size);
    if (!rel) {
        if (found)
            fprintf(stderr, "lookup(%s, %s, %d): unexpectedly found %s\n", theme, icon, size, found);
        assert(!found);
        assert(fdk_last_error() && *fdk_last_error());
        return;
    }
    if (!found)
        fprintf(stderr, "lookup(%s, %s, %d): not found: %s\n", theme, icon, size, fdk_last_error());
    assert(found);
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    if (strcmp(found, path)) {
        fprintf(stderr, "lookup(%s, %s, %d):\n  got %s\n  want %s\n", theme, icon, size, found, path);
        assert(0);
    }
    free(found);
}

int main(void)
{
    char tmpl[] = "/tmp/fdk-icon-theme-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    assert(tmp);
    snprintf(root, sizeof root, "%s", tmp);
    mk("home/.icons");
    mk("home/.local/share/icons");
    mk("a/icons/TestTheme/16x16/apps");
    mk("a/icons/TestTheme/48x48/apps");
    mk("a/icons/TestTheme/32x32/apps");
    mk("a/icons/TestTheme/scalable/apps");
    mk("a/icons/TestTheme/48x48@2/apps");
    mk("a/icons/TestTheme/48x48/devices");
    mk("a/pixmaps");
    mk("b/icons/OtherTheme/64x64/apps");
    mk("b/icons/TestTheme/16x16/apps");
    mk("b/icons/hicolor/48x48/apps");
    mk("b/icons/hicolor/scalable/apps");
    mk("b/icons/Minimal/48x48/apps");
    mk("b/icons/LoopA/48x48/apps");
    mk("b/icons/LoopB");
    mk("b/icons/LoopC");
    mk("b/icons/Odd/odd-dir");
    mk("b/pixmaps");

    /* spaces around the keys, comments, CRLF line ends and a long
     * directory list, as the installed themes have */
    put("a/icons/TestTheme/index.theme",
        "[Icon Theme]\r\n"
        "Name=Test\r\n"
        "Comment=A theme for the regression\r\n"
        "# a comment\r\n"
        "Directories=16x16/apps,48x48/apps, scalable/apps,32x32/apps,48x48@2/apps,../escape,48x48/devices\r\n"
        "Inherits=OtherTheme ,\r\n"
        "\r\n"
        "[16x16/apps]\r\n"
        "Size=16\r\n"
        "Context=Apps\r\n"
        "Type=Fixed\r\n"
        "\r\n"
        "[48x16/apps]\r\n"
        "Size=40\r\n"
        "\r\n"
        "[ 48x48/apps ]\r\n"
        "Size = 48\r\n"
        "Type=Fixed\r\n"
        "\r\n"
        "[32x32/apps]\r\n"
        "Size=32\r\n"
        "Type=Threshold\r\n"
        "Threshold=3\r\n"
        "\r\n"
        "[scalable/apps]\r\n"
        "Size=48\r\n"
        "Type=Scalable\r\n"
        "MinSize=8\r\n"
        "MaxSize=256\r\n"
        "\r\n"
        "[48x48@2/apps]\r\n"
        "Size=48\r\n"
        "Scale=2\r\n"
        "\r\n"
        "[48x48/devices]\r\n"
        "Size=48\r\n"
        "Type=Fixed\r\n");

    ICON("a/icons/TestTheme/16x16/apps/fixed.png");
    ICON("a/icons/TestTheme/16x16/apps/sized.png");
    ICON("a/icons/TestTheme/16x16/apps/order.svg");
    ICON("a/icons/TestTheme/48x48/apps/sized.png");
    ICON("a/icons/TestTheme/48x48/apps/order.png");
    ICON("a/icons/TestTheme/48x48/apps/order.svg");
    ICON("a/icons/TestTheme/48x48/apps/thresh.png");
    ICON("a/icons/TestTheme/48x48/apps/both.png");
    ICON("a/icons/TestTheme/48x48/apps/twin.png");
    ICON("a/icons/TestTheme/48x48/apps/ext.svg");
    ICON("a/icons/TestTheme/48x48/devices/device.png");
    ICON("a/icons/TestTheme/48x48@2/apps/atsign.png");
    ICON("a/icons/TestTheme/scalable/apps/sized.svg");
    ICON("a/icons/TestTheme/scalable/apps/twin.svg");
    ICON("a/icons/TestTheme/32x32/apps/thresh.png");
    ICON("a/icons/escape.png");
    ICON("a/icons/TestTheme/index.theme~");
    ICON("b/icons/TestTheme/16x16/apps/anyroot.png");
    ICON("a/pixmaps/pix.png");
    ICON("home/.icons/legacy.xpm");

    put("b/icons/OtherTheme/index.theme",
        "[Icon Theme]\n"
        "Directories=64x64/apps\n");
    ICON("b/icons/OtherTheme/64x64/apps/other.svg");
    ICON("b/icons/OtherTheme/64x64/apps/thresh.svg");

    put("b/icons/hicolor/index.theme",
        "[Icon Theme]\n"
        "Name=Hicolor\n"
        "Hidden=true\n"
        "Directories=48x48/apps,scalable/apps\n"
        "\n"
        "[48x48/apps]\n"
        "Size=48\n"
        "Type=Fixed\n"
        "\n"
        "[scalable/apps]\n"
        "Size=48\n"
        "Type=Scalable\n"
        "MinSize=8\n"
        "MaxSize=512\n");
    ICON("b/icons/hicolor/48x48/apps/both.png");
    ICON("b/icons/hicolor/48x48/apps/fallback.png");
    ICON("b/icons/hicolor/scalable/apps/fallback.svg");
    ICON("b/icons/hicolor/scalable/apps/twin.svg");

    put("b/icons/Minimal/index.theme", "[Icon Theme]\nDirectories=48x48/apps\n");
    ICON("b/icons/Minimal/48x48/apps/only.png");

    put("b/icons/LoopA/index.theme", "[Icon Theme]\nDirectories=48x48/apps\nInherits=LoopB\n");
    put("b/icons/LoopB/index.theme", "[Icon Theme]\nInherits=LoopA\n");
    put("b/icons/LoopC/index.theme", "[Icon Theme]\nInherits=LoopC\n");
    ICON("b/icons/LoopA/48x48/apps/looped.png");
    ICON("b/pixmaps/pix.png");

    /* a directory without a section: the size defaults to 48 and the
     * type to Threshold with a threshold of 2 */
    put("b/icons/Odd/index.theme", "[Icon Theme]\nDirectories=odd-dir\n");
    ICON("b/icons/Odd/odd-dir/odd.png");

    char home[1200];
    snprintf(home, sizeof home, "%s/home", root);
    setenv("HOME", home, 1);
    snprintf(home, sizeof home, "%s/a:%s/b", root, root);
    setenv("XDG_DATA_DIRS", home, 1);
    unsetenv("XDG_DATA_HOME");
    unsetenv("FDK_ICON_THEME");

    /* the sizes pick the directory: the closest one wins and equal
     * distances keep the Directories order */
    expect("TestTheme", "fixed", 48, "a/icons/TestTheme/16x16/apps/fixed.png");
    expect("TestTheme", "sized", 48, "a/icons/TestTheme/48x48/apps/sized.png");
    expect("TestTheme", "sized", 20, "a/icons/TestTheme/scalable/apps/sized.svg");
    expect("TestTheme", "sized", 8, "a/icons/TestTheme/scalable/apps/sized.svg");
    expect("TestTheme", "sized", 300, "a/icons/TestTheme/scalable/apps/sized.svg");
    expect("TestTheme", "sized", 1000, "a/icons/TestTheme/scalable/apps/sized.svg");
    expect("TestTheme", "sized", 1, "a/icons/TestTheme/scalable/apps/sized.svg");
    /* a threshold directory: inside Size +- Threshold it is exact */
    expect("TestTheme", "thresh", 32, "a/icons/TestTheme/32x32/apps/thresh.png");
    expect("TestTheme", "thresh", 35, "a/icons/TestTheme/32x32/apps/thresh.png");
    expect("TestTheme", "thresh", 29, "a/icons/TestTheme/32x32/apps/thresh.png");
    expect("TestTheme", "thresh", 40, "a/icons/TestTheme/32x32/apps/thresh.png");
    expect("TestTheme", "thresh", 42, "a/icons/TestTheme/48x48/apps/thresh.png");
    expect("TestTheme", "thresh", 48, "a/icons/TestTheme/48x48/apps/thresh.png");
    /* a directory the index does not describe is not searched: the
     * "48x16/apps" section names no listed directory */
    expect("TestTheme", "device", 16, "a/icons/TestTheme/48x48/devices/device.png");
    expect("TestTheme", "atsign", 48, "a/icons/TestTheme/48x48@2/apps/atsign.png");
    /* the extensions: png, then svg, then xpm; a file with another
     * extension is not an icon */
    expect("TestTheme", "order", 48, "a/icons/TestTheme/48x48/apps/order.png");
    expect("TestTheme", "ext", 48, "a/icons/TestTheme/48x48/apps/ext.svg");
    expect("TestTheme", "index.theme", 48, NULL);
    /* icon files may come from any root, in root order */
    expect("TestTheme", "anyroot", 48, "b/icons/TestTheme/16x16/apps/anyroot.png");
    /* the Inherits chain, then hicolor, then the unthemed directories;
     * the theme's own icons win over the inherited ones */
    expect("TestTheme", "other", 48, "b/icons/OtherTheme/64x64/apps/other.svg");
    expect("TestTheme", "other", 16, "b/icons/OtherTheme/64x64/apps/other.svg");
    expect("OtherTheme", "thresh", 48, "b/icons/OtherTheme/64x64/apps/thresh.svg");
    expect("TestTheme", "fallback", 48, "b/icons/hicolor/48x48/apps/fallback.png");
    expect("TestTheme", "fallback", 64, "b/icons/hicolor/scalable/apps/fallback.svg");
    expect("TestTheme", "both", 48, "a/icons/TestTheme/48x48/apps/both.png");
    expect("TestTheme", "twin", 48, "a/icons/TestTheme/48x48/apps/twin.png");
    expect("TestTheme", "legacy", 48, "home/.icons/legacy.xpm");
    expect("TestTheme", "pix", 48, "a/pixmaps/pix.png");
    expect("hicolor", "both", 48, "b/icons/hicolor/48x48/apps/both.png");
    expect("hicolor", "fixed", 48, NULL);
    expect("OtherTheme", "fixed", 48, NULL);
    /* a theme without Inherits still falls back to hicolor */
    expect("Minimal", "only", 48, "b/icons/Minimal/48x48/apps/only.png");
    expect("Minimal", "fallback", 48, "b/icons/hicolor/48x48/apps/fallback.png");
    /* inheritance loops end */
    expect("LoopA", "looped", 48, "b/icons/LoopA/48x48/apps/looped.png");
    expect("LoopA", "fallback", 48, "b/icons/hicolor/48x48/apps/fallback.png");
    expect("LoopA", "nothing", 48, NULL);
    expect("LoopB", "nothing", 48, NULL);
    expect("LoopC", "nothing", 48, NULL);
    /* the default size and type of an undocumented directory */
    expect("Odd", "odd", 48, "b/icons/Odd/odd-dir/odd.png");
    expect("Odd", "odd", 50, "b/icons/Odd/odd-dir/odd.png");
    /* a missing theme and a missing icon are errors */
    expect("NoSuchTheme", "fallback", 48, "b/icons/hicolor/48x48/apps/fallback.png");
    expect("NoSuchTheme", "nothing", 48, NULL);
    expect("TestTheme", "nothing", 48, NULL);
    expect("", "nothing", 48, NULL);
    /* names that could leave the icon directories are refused, and so
     * are sizes outside 1..4096 */
    const char *bad[] = { "../escape", "a/b", "", ".hidden", "..", "x/y", "evidence/" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        expect("TestTheme", bad[i], 48, NULL);
        if (*bad[i]) /* an empty theme name means hicolor */
            expect(bad[i], "fallback", 48, NULL);
    }
    char long_name[80];
    memset(long_name, 'a', 79);
    long_name[79] = 0;
    expect("TestTheme", long_name, 48, NULL);
    expect("TestTheme", "fallback", 0, NULL);
    expect("TestTheme", "fallback", -1, NULL);
    expect("TestTheme", "fallback", 4097, NULL);
    expect("TestTheme", "fallback", 4096, "b/icons/hicolor/scalable/apps/fallback.svg");
    assert(fdk_icon_theme_lookup("TestTheme", NULL, 48) == NULL);
    /* the convenience lookup follows FDK_ICON_THEME */
    char *found = fdk_icon_lookup("twin", 48);
    assert(found && strstr(found, "hicolor/scalable/apps/twin.svg"));
    free(found);
    setenv("FDK_ICON_THEME", "TestTheme", 1);
    found = fdk_icon_lookup("twin", 48);
    assert(found && strstr(found, "TestTheme/48x48/apps/twin.png"));
    free(found);
    setenv("FDK_ICON_THEME", "", 1);
    found = fdk_icon_lookup("twin", 48);
    assert(found && strstr(found, "hicolor/scalable/apps/twin.svg"));
    free(found);

    /* the user's roots come first: the same theme and icon there win */
    mk("home/.local/share/icons/hicolor/48x48/apps");
    ICON("home/.local/share/icons/hicolor/48x48/apps/fallback.png");
    expect("hicolor", "fallback", 48, "home/.local/share/icons/hicolor/48x48/apps/fallback.png");
    /* and $XDG_DATA_HOME replaces ~/.local/share */
    mk("xdg/icons/hicolor/48x48/apps");
    ICON("xdg/icons/hicolor/48x48/apps/fallback.png");
    snprintf(home, sizeof home, "%s/xdg", root);
    setenv("XDG_DATA_HOME", home, 1);
    expect("hicolor", "fallback", 48, "xdg/icons/hicolor/48x48/apps/fallback.png");

    /* loading: a bitmap keeps its size, an SVG renders at the requested
     * size with currentColor, a file FDK cannot decode is skipped for
     * the next candidate, and nothing decodable is an error */
    fdk_image bitmap;
    bitmap.w = bitmap.h = 4;
    bitmap.pixels = malloc(16 * sizeof *bitmap.pixels);
    for (int i = 0; i < 16; i++)
        bitmap.pixels[i] = i == 5 ? 0xff00ff00 : 0xff112233;
    char png[1024];
    snprintf(png, sizeof png, "%s/a/icons/TestTheme/16x16/apps/bitmap.png", root);
    assert(fdk_image_save(&bitmap, png) == 0);
    put("a/icons/TestTheme/48x48/apps/vector.svg",
        "<svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='10' fill='currentColor'/></svg>");
    ICON("a/icons/TestTheme/32x32/apps/legacyicon.xpm");
    put("a/icons/TestTheme/16x16/apps/legacyicon.svg",
        "<svg viewBox='0 0 8 8'><rect width='8' height='8'/></svg>");
    put("a/icons/TestTheme/48x48/apps/broken.svg", "<svg><rect");
    ICON("a/icons/TestTheme/16x16/apps/broken.png");
    setenv("FDK_ICON_THEME", "", 1);
    fdk_image img;
    memset(&img, 0, sizeof img);
    assert(fdk_icon_theme_load("TestTheme", "bitmap", 48, 0, &img) == 0);
    assert(img.w == 4 && img.h == 4 && img.pixels[5] == 0xff00ff00 && img.pixels[0] == 0xff112233);
    fdk_image_free(&img);
    assert(fdk_icon_theme_load("TestTheme", "vector", 48, 0xff123456, &img) == 0);
    assert(img.w == 48 && img.h == 48);
    assert(img.pixels[24 * 48 + 24] == 0xff123456);
    assert(img.pixels[0] == 0 && img.pixels[47 * 48 + 47] == 0);
    fdk_image_free(&img);
    assert(fdk_icon_theme_load("TestTheme", "legacyicon", 48, 0xff000000, &img) == 0);
    assert(img.w == 48 && img.h == 48 && img.pixels[0] == 0xff000000);
    fdk_image_free(&img);
    assert(fdk_icon_theme_load("TestTheme", "broken", 48, 0, &img) == -1);
    assert(fdk_last_error() && *fdk_last_error());
    assert(fdk_icon_theme_load("TestTheme", "nothing", 48, 0, &img) == -1);
    assert(fdk_icon_theme_load(NULL, NULL, 0, 0, NULL) == -1);
    assert(fdk_icon_theme_load("TestTheme", "vector", 0, 0, &img) == -1);
    setenv("FDK_ICON_THEME", "TestTheme", 1);
    assert(fdk_icon_load("vector", 24, 0xffabcdef, &img) == 0);
    assert(img.w == 24 && img.h == 24 && img.pixels[12 * 24 + 12] == 0xffabcdef);
    fdk_image_free(&img);
    /* a symbolic load recolours an SVG whatever its fill, tries the
     * -symbolic name when the plain one is missing, and keeps a bitmap */
    put("a/icons/TestTheme/48x48/apps/sym.svg",
        "<svg viewBox='0 0 8 8'><rect width='8' height='8' fill='#00ff00'/></svg>");
    put("a/icons/TestTheme/48x48/apps/only-symbolic.svg",
        "<svg viewBox='0 0 8 8'><rect width='8' height='8' class='error'/></svg>");
    assert(fdk_icon_theme_load_symbolic("TestTheme", "sym", 16, 0xff123456, 0, 0, 0, &img) == 0);
    assert(img.w == 16 && img.h == 16 && img.pixels[0] == 0xff123456);
    fdk_image_free(&img);
    assert(fdk_icon_theme_load_symbolic("TestTheme", "only", 16, 0xff123456, 0xff00aa00, 0xffaa8800,
                                        0xffcc0000, &img) == 0);
    assert(img.w == 16 && img.h == 16 && img.pixels[0] == 0xffcc0000);
    fdk_image_free(&img);
    assert(fdk_icon_theme_load("TestTheme", "only", 16, 0, &img) == -1);
    assert(fdk_icon_theme_load_symbolic("TestTheme", "bitmap", 48, 0xff123456, 0, 0, 0, &img) == 0);
    assert(img.w == 4 && img.h == 4 && img.pixels[5] == 0xff00ff00 && img.pixels[0] == 0xff112233);
    fdk_image_free(&img);
    assert(fdk_icon_theme_load_symbolic("TestTheme", "nothing", 16, 0, 0, 0, 0, &img) == -1);
    assert(fdk_icon_theme_load_symbolic("TestTheme", "sym", 0, 0, 0, 0, 0, &img) == -1);
    assert(fdk_icon_theme_load_symbolic("TestTheme", "sym", 16, 0, 0, 0, 0, NULL) == -1);
    setenv("FDK_ICON_THEME", "TestTheme", 1);
    assert(fdk_icon_load_symbolic("sym", 8, 0xffabcdef, 0, 0, 0, &img) == 0);
    assert(img.w == 8 && img.h == 8 && img.pixels[0] == 0xffabcdef);
    fdk_image_free(&img);
    setenv("FDK_ICON_THEME", "", 1);
    fdk_image_free(&bitmap);

    /* a theme whose index is cut off inside a section or a value still
     * gives what it described before the cut */
    mk("b/icons/Cut/48x48/apps");
    put("b/icons/Cut/index.theme",
        "[Icon Theme]\nDirectories=48x48/apps\n[48x48/apps]\nSize=24\nType=Fi");
    ICON("b/icons/Cut/48x48/apps/cut.png");
    expect("Cut", "cut", 48, "b/icons/Cut/48x48/apps/cut.png");

    /* --- a large theme: what the filesystem said is remembered, and
     * changes are still seen at once --- */
    {
        /* 200 directories, each with an icon; the other roots do not
         * carry the theme */
        enum { BIG = 200 };
        size_t text_size = 64 + (size_t)BIG * 64;
        char *text = malloc(text_size);
        assert(text);
        size_t n = (size_t)snprintf(text, text_size, "[Icon Theme]\nDirectories=");
        for (int i = 0; i < BIG; i++) {
            char dir[64];
            snprintf(dir, sizeof dir, "b/icons/Big/d%d", i);
            char icon[96];
            snprintf(icon, sizeof icon, "%s/icon%d.png", dir, i);
            mk(dir);
            ICON(icon);
            n += (size_t)snprintf(text + n, text_size - n, "%sd%d", i ? "," : "", i);
        }
        n += (size_t)snprintf(text + n, text_size - n, "\n");
        for (int i = 0; i < BIG; i++)
            n += (size_t)snprintf(text + n, text_size - n, "[d%d]\nSize=%d\n", i, 8 + i);
        put("b/icons/Big/index.theme", text);
        free(text);

        /* cold: each directory is looked at once, and no icon file is
         * opened for a miss */
        unsigned long o0 = fdk__icon_theme_opens(), s0 = fdk__icon_theme_stats();
        expect("Big", "absent", 48, NULL);
        unsigned long cold_opens = fdk__icon_theme_opens() - o0;
        unsigned long cold_stats = fdk__icon_theme_stats() - s0;
        assert(cold_opens == 0);
        assert(cold_stats >= BIG);
        /* warm: still no icon file opened for a miss, and a directory
         * costs one stat at the most (not three opens) */
        o0 = fdk__icon_theme_opens();
        s0 = fdk__icon_theme_stats();
        expect("Big", "absent", 48, NULL);
        unsigned long warm_opens = fdk__icon_theme_opens() - o0;
        unsigned long warm_stats = fdk__icon_theme_stats() - s0;
        assert(warm_opens == 0);
        assert(warm_stats <= (unsigned long)BIG + 64);
        assert(warm_stats <= cold_stats);
        /* a hit opens the one file it returns */
        o0 = fdk__icon_theme_opens();
        s0 = fdk__icon_theme_stats();
        expect("Big", "icon7", 48, "b/icons/Big/d7/icon7.png");
        assert(fdk__icon_theme_opens() - o0 == 1);
        assert(fdk__icon_theme_stats() - s0 <= (unsigned long)BIG + 64);
        /* the second size of a hit is the same */
        expect("Big", "icon199", 48, "b/icons/Big/d199/icon199.png");

        /* an icon installed after the lookup is found by the next one,
         * even in the same clock tick as the listing, and its removal
         * is seen too */
        ICON("b/icons/Big/d7/late.png");
        expect("Big", "late", 48, "b/icons/Big/d7/late.png");
        char late[1024];
        snprintf(late, sizeof late, "%s/b/icons/Big/d7/late.png", root);
        assert(unlink(late) == 0);
        expect("Big", "late", 48, NULL);
        expect("Big", "late", 48, NULL);
        /* a directory of the theme that appears later */
        mk("b/icons/Big/d7/deeper");
        ICON("b/icons/Big/d7/deeper/new.png");
        put("b/icons/Big/index.theme",
            "[Icon Theme]\nDirectories=d7/deeper\n[d7/deeper]\nSize=48\n");
        expect("Big", "new", 48, "b/icons/Big/d7/deeper/new.png");
        expect("Big", "icon7", 48, NULL); /* no longer listed */
        /* the theme moved away and back */
        char moved[1024];
        snprintf(moved, sizeof moved, "%s/b/icons/Big", root);
        char aside[1024];
        snprintf(aside, sizeof aside, "%s/b/icons/Big-aside", root);
        assert(rename(moved, aside) == 0);
        expect("Big", "new", 48, NULL);
        assert(rename(aside, moved) == 0);
        expect("Big", "new", 48, "b/icons/Big/d7/deeper/new.png");
        /* the cache released: everything is read again, with the same
         * answers */
        fdk__icon_theme_cache_free();
        expect("Big", "new", 48, "b/icons/Big/d7/deeper/new.png");
        expect("Big", "icon7", 48, NULL);
        expect("Big", "late", 48, NULL);
    }

    /* the installed themes: the lookup reads the real index files when
     * they exist (the result only needs to be inside the theme) */
    FILE *probe = fopen("/usr/share/icons/hicolor/index.theme", "rb");
    if (probe) {
        fclose(probe);
        char *sys = fdk_icon_theme_lookup("hicolor", "image-missing", 48);
        if (sys) {
            assert(strstr(sys, "/hicolor/"));
            free(sys);
        }
    }
    rm_tree(root);
    printf("icon_theme_regression: OK\n");
    return 0;
}
