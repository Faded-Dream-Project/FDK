/*
 * fuzz.c — the mutation fuzzer for the image and font decoders
 * (`make fuzz`).
 *
 * Seeds: the generated test fixtures (tests/gen_test_images.py — every
 * PNG colour type/depth, the 1-bpp/4-bpp BMP stride cases, the hostile
 * headers — and tests/gen_test_font.py) plus one system TTF. Each
 * iteration applies 1-6 random mutations (byte flips, a truncation,
 * or a header tweak) to a seed, writes it to a temp file and loads it
 * through fdk_image_load / fdk_font_load (and fdk_anim_image_load,
 * rendering every frame), then frees the result.
 *
 * Built with -fsanitize=address,undefined against a sanitizer-built
 * copy of the library (see the Makefile's fuzz target); any decoder
 * error — overread, overflow, UB — is a crash, not a pass. It found
 * the BMP header shift UB; the BMP stride fixtures extend the seed set
 * through the new stride cases.
 *
 * An index.theme seed is also written into a private icon tree
 * (/tmp/fdk-fuzz-icons: HOME and XDG_DATA_DIRS point there, so the
 * installed themes are never read) and looked up and loaded through the
 * icon theme code.
 *
 * Usage: build/fuzz [--iters N] seed-file...
 * Deterministic per seed (the PRNG is seeded from the seed index and
 * size), so a crash reproduces by re-running the same command.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../src/fdk_internal.h"

static unsigned long long rng_state = 88172645463325252ull;

static unsigned long long rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}

int main(int argc, char **argv)
{
    long iters = 3000;
    int first_seed = 1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            iters = strtol(argv[++i], NULL, 10);
            first_seed = i + 1;
        }
    }
    if (argc - first_seed < 1) {
        fprintf(stderr, "usage: %s [--iters N] seed-file...\n", argv[0]);
        return 2;
    }
    const char *tmp = "/tmp/fdk-fuzz-input";
    /* the private icon tree of the index.theme seeds */
    const char *icons = "/tmp/fdk-fuzz-icons";
    char theme_path[256], dir[256];
    snprintf(dir, sizeof dir, "%s/home", icons);
    mkdir(icons, 0700);
    mkdir(dir, 0700);
    snprintf(dir, sizeof dir, "%s/icons", icons);
    mkdir(dir, 0700);
    snprintf(dir, sizeof dir, "%s/icons/FDKFuzz", icons);
    mkdir(dir, 0700);
    snprintf(dir, sizeof dir, "%s/icons/FDKFuzz/48x48", icons);
    mkdir(dir, 0700);
    snprintf(dir, sizeof dir, "%s/icons/FDKFuzz/48x48/apps", icons);
    mkdir(dir, 0700);
    snprintf(theme_path, sizeof theme_path, "%s/icons/FDKFuzz/index.theme", icons);
    setenv("HOME", icons, 1); /* the tree has no .icons */
    snprintf(dir, sizeof dir, "%s/home", icons);
    setenv("XDG_DATA_HOME", dir, 1);
    setenv("XDG_DATA_DIRS", icons, 1);
    int total_finds = 0;
    for (int s = first_seed; s < argc; s++) {
        FILE *f = fopen(argv[s], "rb");
        if (!f) {
            perror(argv[s]);
            return 2;
        }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 4 || sz > 16 * 1024 * 1024) {
            fclose(f);
            continue; /* skip empty/huge seeds */
        }
        unsigned char *seed = malloc((size_t)sz);
        unsigned char *buf = malloc((size_t)sz);
        if (!seed || !buf) {
            fclose(f);
            return 2;
        }
        if (fread(seed, 1, (size_t)sz, f) != (size_t)sz) {
            fclose(f);
            free(seed);
            free(buf);
            return 2;
        }
        fclose(f);
        /* deterministic per seed */
        rng_state = 88172645463325252ull
                    ^ (unsigned long long)(s - first_seed) * 1000003ull
                    ^ (unsigned long long)sz;

        char name[512];
        snprintf(name, sizeof(name), "%s", argv[s]);
        const char *base = strrchr(name, '/');
        base = base ? base + 1 : name;

        int loads = 0, accepted = 0;
        for (long it = 0; it < iters; it++) {
            size_t n = (size_t)sz;
            memcpy(buf, seed, n);
            int muts = 1 + (int)(rnd() % 6);
            for (int m = 0; m < muts; m++) {
                switch (rnd() % 4) {
                case 0: /* flip a byte */
                    if (n)
                        buf[rnd() % n] ^= (unsigned char)(1 + rnd() % 255);
                    break;
                case 1: /* set a byte 0x00/0xFF */
                    if (n)
                        buf[rnd() % n] =
                            (rnd() & 1) ? 0x00 : 0xFF;
                    break;
                case 2: /* truncate the tail */
                    n = 1 + (size_t)(rnd() % n);
                    break;
                case 3: /* header tweak: first 32 bytes */
                    if (n > 32)
                        buf[rnd() % 32] ^= (unsigned char)(1 + rnd() % 255);
                    break;
                }
            }
            FILE *out = fopen(tmp, "wb");
            if (!out)
                return 2;
            fwrite(buf, 1, n, out);
            fclose(out);

            if (strstr(base, ".fdktheme")) {
                fdk_design design;
                fdk_design_init(&design, FDK_STYLE_LIGHT, 0);
                fdk_design_load(&design, tmp);
                loads++;
            } else if (strstr(base, ".xsettings")) {
                fdk_preferences p = {0};
                fdk__xsettings(&p, buf, n);
                loads++;
            } else if (strstr(base, ".portal")) {
                fdk_preferences p = {0};
                unsigned pending = 7;
                fdk__portal_parse(&p, &pending, buf, n);
                loads++;
            } else if (strstr(base, ".svg")) {
                /* an animated SVG: the document is validated, then drawn
                 * at a few times and turned into frames */
                char *text = malloc(n + 1); /* the document as a C string */
                fdk_svg_animation *anim = NULL;
                if (text) {
                    memcpy(text, buf, n);
                    text[n] = 0;
                    anim = fdk_svg_animation_load(text);
                    free(text);
                }
                if (anim) {
                    accepted++;
                    fdk_canvas *cv = fdk_canvas_create(32, 32);
                    for (int k = 0; k < 4; k++) {
                        fdk_svg_animation_draw(anim, cv, 0, 0, 32, 0xff102030, k * 0.37);
                        fdk_svg_hit_test(anim, 0, 0, 32, k * 9, k * 7, k * 0.37);
                    }
                    fdk_svg_shape_count(anim);
                    free(fdk_svg_shape_id(anim, 1));
                    fdk_anim_image *frames = fdk_svg_animation_frames(anim, 16, 0xff102030, 8);
                    if (frames) {
                        for (int f = 0; f < fdk_anim_image_frame_count(frames); f++)
                            fdk_anim_image_render(frames, f);
                        fdk_anim_image_free(frames);
                    }
                    fdk_canvas_destroy(cv);
                    fdk_svg_animation_free(anim);
                }
                loads++;
            } else if (strstr(base, ".theme")) {
                /* an index.theme in the private tree: the lookup and
                 * the load, accepted or rejected, never a crash */
                FILE *theme = fopen(theme_path, "wb");
                if (!theme)
                    return 2;
                fwrite(buf, 1, n, theme);
                fclose(theme);
                char *path = fdk_icon_theme_lookup("FDKFuzz", "fuzz", 48);
                if (path) {
                    accepted++;
                    free(path);
                }
                fdk_image icon;
                if (fdk_icon_theme_load("FDKFuzz", "fuzz", 48, 0xff000000, &icon) == 0) {
                    accepted++;
                    fdk_image_free(&icon);
                }
                if (fdk_icon_theme_load_symbolic("FDKFuzz", "fuzz", 48, 0xff000000, 0xff00ff00,
                                                 0xffff8800, 0xffff0000, &icon) == 0) {
                    accepted++;
                    fdk_image_free(&icon);
                }
                loads++;
            } else if (strstr(base, ".xcur")) {
                /* the Xcursor container parse: accepted or rejected,
                 * never a crash (fdk__cursor_parse_mem) */
                fdk_cursor_image *cur = fdk__cursor_parse_mem(buf, n, 24);
                if (cur) {
                    accepted++;
                    free(cur->argb);
                    free(cur);
                }
                loads++;
            }
            /* image decode: accepted or rejected, never a crash */
            fdk_image img;
            if (fdk_image_load(tmp, &img) == 0) {
                accepted++;
                fdk_image_free(&img);
            }
            loads++;
            /* the animated loader (GIF and WebP): every frame is rendered
             * in order and one frame out of order, which replays from the
             * first */
            fdk_anim_image *anim = fdk_anim_image_load(tmp);
            if (anim) {
                int count = fdk_anim_image_frame_count(anim);
                for (int f = 0; f < count; f++)
                    fdk_anim_image_render(anim, f);
                fdk_anim_image_render(anim, count > 1 ? (int)(it * 7 % (unsigned)count) : 0);
                accepted++;
            }
            fdk_anim_image_free(anim);
            loads++;
            /* font decode on the same mutated bytes */
            fdk_font *font = fdk_font_load(tmp, 0, 16);
            if (font) {
                accepted++;
                fdk_font_destroy(font);
            }
            loads++;
        }
        printf("fuzz: %-24s %5ld iterations, %d loads, "
               "%d decoded clean\n", base, iters, loads, accepted);
        total_finds += accepted;
        free(seed);
        free(buf);
    }
    remove(tmp);
    printf("fuzz: done (%d accepted decodes, no crashes)\n", total_finds);
    return 0;
}
