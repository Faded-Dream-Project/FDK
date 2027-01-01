/*
 * hbref.h — libharfbuzz as the independent reference for the built-in
 * shaper, in the tests only: the library is dlopen'd here, never by
 * libfdk (it is outside FDK's dependency rule). A test includes this
 * header, calls hbref_available() and shapes through hbref_shape();
 * without the library the comparisons are skipped and said so.
 */
#ifndef FDK_TEST_HBREF_H
#define FDK_TEST_HBREF_H

#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fdk/fdk.h>

typedef struct hb_blob_t hb_blob_t;
typedef struct hb_face_t hb_face_t;
typedef struct hb_font_t hb_font_t;
typedef struct hb_buffer_t hb_buffer_t;

typedef struct {
    uint32_t codepoint, mask, cluster, var1, var2;
} hbref_glyph_info_t;
typedef struct {
    int32_t x_advance, y_advance, x_offset, y_offset;
    uint32_t var;
} hbref_glyph_position_t;

#define HBREF_MEMORY_MODE_READONLY 1
#define HBREF_DIRECTION_LTR 4

typedef struct {
    void *(*blob_create)(const void *, unsigned int, int, void *, void (*)(void *));
    void *(*face_create)(void *, unsigned int);
    void *(*font_create)(void *);
    void (*font_set_scale)(void *, int, int);
    void (*set_ppem)(void *, unsigned int, unsigned int);
    void *(*buffer_create)(void);
    void (*buffer_add_utf8)(void *, const char *, int, unsigned int, int);
    void (*guess)(void *);
    void *(*language_from_string)(const char *, int);
    void (*set_language)(void *, void *);
    void (*set_var_coords)(void *, const float *, unsigned int);
    void (*set_direction)(void *, int);
    int (*shape)(void *, void *, const void *, unsigned int);
    unsigned int (*get_length)(const void *);
    const hbref_glyph_info_t *(*get_infos)(void *, unsigned int *);
    const hbref_glyph_position_t *(*get_positions)(void *, unsigned int *);
    void (*buffer_destroy)(void *);
    void (*font_destroy)(void *);
    void (*face_destroy)(void *);
    void (*blob_destroy)(void *);
    int (*font_h_extents)(void *, int32_t *);
    int (*ot_metrics_position)(void *, uint32_t, int32_t *);
    int (*glyph_extents)(void *, uint32_t, int32_t *);
    int32_t (*v_advance)(void *, uint32_t);
    int (*v_origin)(void *, uint32_t, int32_t *, int32_t *);
} hbref_api;

typedef struct {
    void *lib;
    hbref_api api;
    /* the last face stays loaded: a test shapes the same font many times */
    uint8_t *data;
    size_t size;
    int face;
    void *blob, *face_obj, *font;
} hbref;

static hbref hbref_state = { NULL, { 0 }, NULL, 0, -1, NULL, NULL, NULL };

/* the file's bytes (free them) or NULL */
static inline uint8_t *hbref_read(const char *path, size_t *size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (n <= 0) {
        fclose(fp);
        return NULL;
    }
    uint8_t *data = malloc((size_t)n);
    if (!data || fread(data, 1, (size_t)n, fp) != (size_t)n) {
        free(data);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *size = (size_t)n;
    return data;
}

static inline bool hbref_load(void)
{
    if (hbref_state.lib)
        return true;
    void *lib = dlopen("libharfbuzz.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        lib = dlopen("libharfbuzz.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return false;
    hbref_api *api = &hbref_state.api;
#define HBREF_TRY(field, name) api->field = dlsym(lib, name)
    HBREF_TRY(blob_create, "hb_blob_create");
    HBREF_TRY(face_create, "hb_face_create");
    HBREF_TRY(font_create, "hb_font_create");
    HBREF_TRY(font_set_scale, "hb_font_set_scale");
    HBREF_TRY(set_ppem, "hb_font_set_ppem");
    HBREF_TRY(buffer_create, "hb_buffer_create");
    HBREF_TRY(buffer_add_utf8, "hb_buffer_add_utf8");
    HBREF_TRY(guess, "hb_buffer_guess_segment_properties");
    HBREF_TRY(language_from_string, "hb_language_from_string");
    HBREF_TRY(set_language, "hb_buffer_set_language");
    HBREF_TRY(set_var_coords, "hb_font_set_var_coords_design");
    HBREF_TRY(set_direction, "hb_buffer_set_direction");
    HBREF_TRY(shape, "hb_shape");
    HBREF_TRY(get_length, "hb_buffer_get_length");
    HBREF_TRY(get_infos, "hb_buffer_get_glyph_infos");
    HBREF_TRY(get_positions, "hb_buffer_get_glyph_positions");
    HBREF_TRY(buffer_destroy, "hb_buffer_destroy");
    HBREF_TRY(font_destroy, "hb_font_destroy");
    HBREF_TRY(face_destroy, "hb_face_destroy");
    HBREF_TRY(blob_destroy, "hb_blob_destroy");
    HBREF_TRY(font_h_extents, "hb_font_get_h_extents");
    HBREF_TRY(ot_metrics_position, "hb_ot_metrics_get_position");
    HBREF_TRY(glyph_extents, "hb_font_get_glyph_extents");
    HBREF_TRY(v_advance, "hb_font_get_glyph_v_advance");
    HBREF_TRY(v_origin, "hb_font_get_glyph_v_origin_with_fallback");
#undef HBREF_TRY
    if (!api->shape || !api->buffer_create || !api->blob_create || !api->face_create ||
        !api->font_create) {
        memset(api, 0, sizeof *api);
        return false;
    }
    hbref_state.lib = lib;
    return true;
}

/* The face `face` of the font file `path` as a HarfBuzz font at `px`
 * pixels with the variable coordinates `coords` (design coordinates):
 * the font stays loaded for the next call. NULL when the library is
 * absent or the font does not load. */
static inline void *hbref_font_data(const uint8_t *data, size_t size, int face, double px,
                                   const double *coords, int n_coords)
{
    if (!hbref_load())
        return NULL;
    hbref *hb = &hbref_state;
    hbref_api *api = &hb->api;
    int same = hb->font && hb->size == size && hb->face == face &&
               !memcmp(hb->data, data, size);
    if (!same) {
        if (hb->font)
            api->font_destroy(hb->font);
        if (hb->face_obj)
            api->face_destroy(hb->face_obj);
        if (hb->blob)
            api->blob_destroy(hb->blob);
        free(hb->data);
        hb->font = hb->face_obj = hb->blob = NULL;
        hb->data = NULL;
        hb->size = 0;
        hb->face = -1;
        hb->data = malloc(size);
        if (!hb->data)
            return NULL;
        memcpy(hb->data, data, size);
        hb->size = size;
        hb->blob = api->blob_create(hb->data, (unsigned int)hb->size, HBREF_MEMORY_MODE_READONLY,
                                    NULL, NULL);
        hb->face_obj = hb->blob ? api->face_create(hb->blob, (unsigned int)face) : NULL;
        hb->font = hb->face_obj ? api->font_create(hb->face_obj) : NULL;
        hb->face = face;
        if (!hb->font)
            return NULL;
    }
    if (api->set_var_coords) {
        float c[32];
        int n = coords ? (n_coords < 32 ? n_coords : 32) : 0;
        for (int i = 0; i < n; i++)
            c[i] = (float)coords[i];
        api->set_var_coords(hb->font, n ? c : NULL, (unsigned int)n); /* none: the default */
    }
    int scale26 = (int)(px * 64.0 + 0.5);
    api->font_set_scale(hb->font, scale26, scale26);
    /* the pixel size, as the toolkits set it from FreeType's size: with it
     * HarfBuzz applies the hinting device tables of GPOS */
    if (api->set_ppem)
        api->set_ppem(hb->font, (unsigned int)((scale26 + 32) >> 6), (unsigned int)((scale26 + 32) >> 6));
    return hb->font;
}

static inline void *hbref_font(const char *path, int face, double px, const double *coords,
                               int n_coords)
{
    size_t size = 0;
    uint8_t *data = hbref_read(path, &size);
    if (!data)
        return NULL;
    void *font = hbref_font_data(data, size, face, px, coords, n_coords);
    free(data);
    return font;
}

/* The font-wide metrics of a face at `px` pixels and the coordinates,
 * as HarfBuzz reports them (26.6 px, FDK's signs: the descent, the
 * underline and the strikeout positions positive down): the ascent,
 * the descent and the line gap (hb_font_get_h_extents), the underline,
 * the x and cap heights and the strikeout line (hb_ot_metrics_get_position,
 * 0 when HarfBuzz has no answer). False when the library is absent or
 * the font does not load. */
static inline bool hbref_metrics(const char *path, int face, double px, const double *coords,
                                 int n_coords, fdk_font_metrics *out)
{
    void *font = hbref_font(path, face, px, coords, n_coords);
    if (!font)
        return false;
    hbref_api *api = &hbref_state.api;
    int32_t ext[3] = { 0, 0, 0 };
    memset(out, 0, sizeof *out);
    if (api->font_h_extents && api->font_h_extents(font, ext)) {
        out->ascent = ext[0];
        out->descent = -ext[1];
        out->line_gap = ext[2];
    }
    int32_t pos = 0;
    if (api->ot_metrics_position) {
        if (api->ot_metrics_position(font, UINT32_C(0x756E646F) /* 'undo' */, &pos))
            out->underline_position = -pos;
        if (api->ot_metrics_position(font, UINT32_C(0x756E6473) /* 'unds' */, &pos))
            out->underline_thickness = pos;
        if (api->ot_metrics_position(font, UINT32_C(0x78686774) /* 'xhgt' */, &pos))
            out->x_height = pos;
        if (api->ot_metrics_position(font, UINT32_C(0x63706874) /* 'cpht' */, &pos))
            out->cap_height = pos;
        if (api->ot_metrics_position(font, UINT32_C(0x73747273) /* 'strs' */, &pos))
            out->strikeout_thickness = pos;
        if (api->ot_metrics_position(font, UINT32_C(0x7374726F) /* 'stro' */, &pos))
            out->strikeout_position = -pos;
    }
    return true;
}

/* The extents of a glyph (by id) of the face at `px` pixels and the
 * coordinates, as HarfBuzz reports them (26.6 px): x_bearing, y_bearing,
 * width and height (y up). False when the library is absent, the font
 * does not load or the glyph has no extents. */
static inline bool hbref_glyph_extents(const char *path, int face, double px, const double *coords,
                                       int n_coords, uint32_t gid, int32_t out[4])
{
    void *font = hbref_font(path, face, px, coords, n_coords);
    if (!font || !hbref_state.api.glyph_extents)
        return false;
    return hbref_state.api.glyph_extents(font, gid, out) != 0;
}

/* Shape `utf8` with the face `face` of the font file `path` at `px`
 * pixels: the glyphs into `out` (at most `max`), their positions exact
 * 26.6 pixels as HarfBuzz reports them. `language` (a BCP 47 tag or
 * NULL) chooses the font's language system, `coords` the variable
 * font's design coordinates. `visual` keeps HarfBuzz from reversing a
 * string the caller already reordered. Returns the glyph count, -1
 * when the library is absent or the font does not load, -2 when `out`
 * is too small. */
/* Shapes `utf8` with the buffer's direction set to top to bottom (the
 * vertical writing of the CJK scripts): HarfBuzz's y_advance (negative,
 * up the column) comes back as x_advance. Otherwise as
 * hbref_shape_data. */
static inline int hbref_shape_vertical(const uint8_t *data, size_t size, int face, double px,
                                       const char *utf8, const double *coords, int n_coords,
                                       fdk_shaped_glyph *out, size_t max)
{
    if (!hbref_font_data(data, size, face, px, coords, n_coords))
        return -1;
    hbref_api *api = &hbref_state.api;
    void *buf = api->buffer_create();
    if (!buf)
        return -1;
    int len = (int)strlen(utf8);
    api->buffer_add_utf8(buf, utf8, len, 0, (unsigned int)len);
    api->guess(buf);
    api->set_direction(buf, 6 /* HB_DIRECTION_TTB */);
    api->shape(hbref_state.font, buf, NULL, 0);
    unsigned int ni = 0, np = 0;
    const hbref_glyph_info_t *infos = api->get_infos(buf, &ni);
    const hbref_glyph_position_t *pos = api->get_positions(buf, &np);
    int result = ni > max ? -2 : (int)ni;
    if (!infos || !pos || ni != np)
        result = -1;
    else
        for (unsigned int i = 0; i < ni && i < max; i++) {
            out[i].gid = infos[i].codepoint;
            out[i].x_advance = pos[i].y_advance;
            out[i].x_offset = pos[i].x_offset;
            out[i].y_offset = pos[i].y_offset;
            out[i].cluster = infos[i].cluster;
        }
    api->buffer_destroy(buf);
    return result;
}

static inline int hbref_shape_data(const uint8_t *data, size_t size, int face, double px,
                                  const char *utf8, const char *language,
                                  const double *coords, int n_coords, bool visual,
                                  fdk_shaped_glyph *out, size_t max)
{
    if (!hbref_font_data(data, size, face, px, coords, n_coords))
        return -1;
    hbref_api *api = &hbref_state.api;
    void *buf = api->buffer_create();
    if (!buf)
        return -1;
    int len = (int)strlen(utf8);
    api->buffer_add_utf8(buf, utf8, len, 0, (unsigned int)len);
    if (visual)
        api->set_direction(buf, HBREF_DIRECTION_LTR);
    else
        api->guess(buf);
    if (language && *language && api->language_from_string && api->set_language) {
        void *lang = api->language_from_string(language, -1);
        if (lang)
            api->set_language(buf, lang);
    }
    api->shape(hbref_state.font, buf, NULL, 0);
    unsigned int count = api->get_length(buf);
    unsigned int ni = 0, np = 0;
    const hbref_glyph_info_t *infos = api->get_infos(buf, &ni);
    const hbref_glyph_position_t *pos = api->get_positions(buf, &np);
    int result = (int)ni;
    if (count == 0 || !infos || !pos || ni != np)
        result = count == 0 ? 0 : -1;
    else if (ni > max)
        result = -2;
    else
        for (unsigned int i = 0; i < ni; i++) {
            out[i].gid = infos[i].codepoint;
            out[i].x_advance = pos[i].x_advance;
            out[i].x_offset = pos[i].x_offset;
            out[i].y_offset = pos[i].y_offset;
            out[i].cluster = infos[i].cluster;
        }
    api->buffer_destroy(buf);
    return result;
}

static inline int hbref_shape(const char *path, int face, double px, const char *utf8,
                              const char *language, const double *coords, int n_coords,
                              bool visual, fdk_shaped_glyph *out, size_t max)
{
    size_t size = 0;
    uint8_t *data = hbref_read(path, &size);
    if (!data)
        return -1;
    int r = hbref_shape_data(data, size, face, px, utf8, language, coords, n_coords, visual, out,
                             max);
    free(data);
    return r;
}

static inline bool hbref_available(void)
{
    return hbref_load();
}

#endif /* FDK_TEST_HBREF_H */
