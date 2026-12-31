/*
 * mvar_regression — the metric variations (MVAR) of the generated
 * variable font fixture (tests/gen_varfont_fixture.py): the ascent, the
 * descent and the line gap (the hhea values with the 'hasc', 'hdsc' and
 * 'hlgp' deltas), the x and cap heights, the underline and the strikeout
 * line follow the coordinates. The values at the default, the peak and
 * half way are checked against hand-computed numbers (fontTools'
 * instancer gives the same at the peak) and every one of them against
 * libharfbuzz shaping the same font at the same coordinates; a corrupt
 * MVAR table leaves the static metrics.
 */
#include <fdk/fdk.h>

#include "hbref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FDK_VARFIX_FIXTURE
#define FDK_VARFIX_FIXTURE "build/varfix_fixture.ttf"
#endif

static int fails, skipped;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fails++;                                                       \
            printf("mvar_regression: FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* 26.6 px at 200 px per em and 1000 units: 12.8 per unit */
#define U(v) ((int)((v) * 12.8))

static bool near(int a, int b)
{
    return a - b <= 1 && b - a <= 1;
}

/* the metrics of a weight: the hand-computed values (full deltas at 900,
 * half of them at 650) and libharfbuzz's */
static void check_weight(fdk_font *font, double wght, double scalar)
{
    static const char *const names[] = {"ascent", "descent", "line gap", "x height", "cap height",
                                        "underline position", "underline thickness",
                                        "strikeout position", "strikeout thickness"};
    CHECK(fdk_font_set_variation(font, FDK_OT_TAG('w', 'g', 'h', 't'), wght), "wght %g is set", wght);
    fdk_font_metrics m;
    fdk_font_get_metrics(font, &m);
    /* the static values and the deltas of the fixture, scaled */
    int want[9] = {
        U(900 + 100 * scalar), U(100 + 50 * scalar), U(20 * scalar),
        U(500 + 30 * scalar), U(700 + 40 * scalar),
        U(100 + 10 * scalar), U(50 + 15 * scalar),
        -(int)(U(250 - 8 * scalar)), U(50 + 5 * scalar),
    };
    int got[9] = {m.ascent, m.descent, m.line_gap, m.x_height, m.cap_height,
                  m.underline_position, m.underline_thickness,
                  m.strikeout_position, m.strikeout_thickness};
    for (int i = 0; i < 9; i++)
        CHECK(near(got[i], want[i]), "wght %g: %s is %d, %d expected", wght, names[i], got[i],
              want[i]);
    /* the line metrics follow */
    CHECK(near(fdk_font_ascent_266(font), want[0]) && near(fdk_font_descent_266(font), want[1]) &&
              near(fdk_font_line_height_266(font), want[0] + want[1] + want[2]),
          "wght %g: the ascent, descent and line height %d %d %d", wght, fdk_font_ascent_266(font),
          fdk_font_descent_266(font), fdk_font_line_height_266(font));
    /* libharfbuzz on the same file */
    fdk_font_metrics ref;
    if (!hbref_metrics(FDK_VARFIX_FIXTURE, 0, 200, &wght, 1, &ref)) {
        skipped++;
        return;
    }
    int rgot[9] = {ref.ascent, ref.descent, ref.line_gap, ref.x_height, ref.cap_height,
                   ref.underline_position, ref.underline_thickness,
                   ref.strikeout_position, ref.strikeout_thickness};
    for (int i = 0; i < 9; i++)
        CHECK(near(got[i], rgot[i]), "wght %g: %s is %d, libharfbuzz %d", wght, names[i], got[i],
              rgot[i]);
}

/* the table directory entry of a tag in an sfnt file */
static bool table_at(const uint8_t *data, size_t size, uint32_t tag, size_t *off, size_t *len)
{
    if (size < 12 || data[0] != 0 || data[1] != 1 || data[2] != 0)
        return false;
    uint16_t n = (uint16_t)(data[4] << 8 | data[5]);
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t *e = data + 12 + 16 * i;
        if (size < 12 + 16 * (size_t)i + 16)
            return false;
        uint32_t t = (uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3];
        if (t == tag) {
            *off = (uint32_t)e[8] << 24 | (uint32_t)e[9] << 16 | (uint32_t)e[10] << 8 | e[11];
            *len = (uint32_t)e[12] << 24 | (uint32_t)e[13] << 16 | (uint32_t)e[14] << 8 | e[15];
            return *off < size && *len <= size - *off;
        }
    }
    return false;
}

/* corrupt MVAR tables: the static metrics stay, nothing crashes */
static void check_corrupt(const uint8_t *data, size_t size)
{
    static const struct {
        const char *what;
        size_t at; /* the byte in the MVAR table */
        uint8_t value;
    } cases[] = {
        {"a zero record size", 7, 0},        /* valueRecordSize */
        {"a huge record count", 9, 0xFF},    /* valueRecordCount */
        {"a store past the table", 11, 0xFF}, /* the store offset */
        {"a store offset of zero", 11, 0},
        {"a record size past the table", 7, 0x7F},
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        uint8_t *copy = malloc(size);
        CHECK(copy != NULL, "memory for a corrupt copy");
        if (!copy)
            return;
        memcpy(copy, data, size);
        size_t off, len;
        if (!table_at(copy, size, 0x4D564152u /* 'MVAR' */, &off, &len)) {
            CHECK(false, "the fixture has an MVAR table");
            free(copy);
            return;
        }
        copy[off + cases[c].at] = cases[c].value;
        fdk_font *font = fdk_font_load_mem(copy, size, 0, 200);
        CHECK(font, "the font loads with %s: %s", cases[c].what, fdk_last_error());
        if (font) {
            CHECK(fdk_font_set_variation(font, FDK_OT_TAG('w', 'g', 'h', 't'), 900),
                  "wght 900 with %s", cases[c].what);
            fdk_font_metrics m;
            fdk_font_get_metrics(font, &m);
            CHECK(near(m.ascent, U(900)) && near(m.descent, U(100)) && near(m.x_height, U(500)),
                  "%s: the static metrics (ascent %d, descent %d, x height %d)", cases[c].what,
                  m.ascent, m.descent, m.x_height);
            fdk_font_destroy(font);
        }
        free(copy);
    }
}

int main(void)
{
    /* the file's bytes, for the corrupt copies */
    uint8_t *data = NULL;
    size_t size = 0;
    data = hbref_read(FDK_VARFIX_FIXTURE, &size);
    CHECK(data != NULL, "the fixture reads");
    fdk_font *font = fdk_font_load_px(FDK_VARFIX_FIXTURE, 0, 200);
    CHECK(font, "the fixture loads: %s", fdk_last_error());
    if (!font) {
        free(data);
        return 1;
    }
    check_weight(font, 400, 0);
    check_weight(font, 650, 0.5);
    check_weight(font, 900, 1);
    /* back to the default: the static metrics */
    check_weight(font, 400, 0);
    /* the named instance (Black, wght 900) carries the full deltas */
    CHECK(fdk_font_set_named_instance(font, 0), "the named instance is set");
    fdk_font_metrics m;
    fdk_font_get_metrics(font, &m);
    CHECK(near(m.ascent, U(1000)) && near(m.descent, U(150)) && near(m.line_gap, U(20)),
          "the named instance: ascent %d, descent %d, gap %d", m.ascent, m.descent, m.line_gap);
    /* a size change keeps the deltas */
    CHECK(fdk_font_set_size_px(font, 100) == 0, "the size changes");
    fdk_font_get_metrics(font, &m);
    CHECK(near(m.ascent, U(1000) / 2) && near(m.cap_height, U(740) / 2),
          "at 100 px: ascent %d, cap height %d", m.ascent, m.cap_height);
    fdk_font_destroy(font);
    if (data) {
        check_corrupt(data, size);
        free(data);
    }
    printf(fails ? "mvar_regression: %d failure(s)\n"
                 : "mvar_regression: all checks passed (%d skipped)\n",
           fails ? fails : skipped);
    return fails ? 1 : 0;
}
