/* Optional libharfbuzz shaping bridge: dlopen'd at first use, never
 * linked, never required. When the library is present, fdk_font_shape
 * gets full OpenType shaping (script itemization, contextual forms,
 * mark attachment, ligatures, GPOS positioning) for every script the
 * font covers; when it is not, the caller falls back to the built-in
 * per-code-point path. */
#include "fdk/fdk.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

/* HarfBuzz is dlopen()'d by soname; Windows has no dlopen and the
 * library is not shipped there, so the built-in shaper is the whole
 * story until a LoadLibrary("libharfbuzz-0.dll") path lands. */

bool fdk_harfbuzz_available(void)
{
    return false;
}

int fdk__hb_shape(const void *data, size_t size, int face, double px,
                  const char *utf8, int len, bool visual,
                  fdk_shaped_glyph *out, size_t max, const char *language,
                  const double *coords, int n_coords)
{
    (void)data;
    (void)size;
    (void)face;
    (void)px;
    (void)utf8;
    (void)len;
    (void)visual;
    (void)out;
    (void)max;
    (void)language;
    (void)coords;
    (void)n_coords;
    return -1;
}

#else /* !_WIN32 */

#include <dlfcn.h>

/* the small ABI surface we use — all stable since harfbuzz 0.9 */
typedef struct hb_blob_t hb_blob_t;
typedef struct hb_face_t hb_face_t;
typedef struct hb_font_t hb_font_t;
typedef struct hb_buffer_t hb_buffer_t;

typedef struct {
    uint32_t codepoint, mask, cluster, var1, var2;
} hb_glyph_info_t;
typedef struct {
    int32_t x_advance, y_advance, x_offset, y_offset;
    uint32_t var;
} hb_glyph_position_t;

#define HB_MEMORY_MODE_READONLY 1
#define HB_DIRECTION_LTR 4

typedef hb_blob_t *(*hb_blob_create_fn)(const void *data,
                                        unsigned int length,
                                        int mode, void *user_data,
                                        void (*destroy)(void *));
typedef hb_face_t *(*hb_face_create_fn)(hb_blob_t *, unsigned int);
typedef hb_font_t *(*hb_font_create_fn)(hb_face_t *);
typedef void (*hb_font_set_scale_fn)(hb_font_t *, int, int);
typedef hb_buffer_t *(*hb_buffer_create_fn)(void);
typedef void (*hb_buffer_add_utf8_fn)(hb_buffer_t *, const char *,
                                      int, unsigned int, int);
typedef void (*hb_buffer_guess_segment_properties_fn)(hb_buffer_t *);
typedef void *(*hb_language_from_string_fn)(const char *, int);
typedef void (*hb_buffer_set_language_fn)(hb_buffer_t *, void *);
typedef void (*hb_font_set_var_coords_design_fn)(hb_font_t *, const float *, unsigned int);
typedef void (*hb_buffer_set_direction_fn)(hb_buffer_t *, int);
typedef int (*hb_shape_fn)(hb_font_t *, hb_buffer_t *, const void *,
                           unsigned int);
typedef unsigned int (*hb_buffer_get_length_fn)(const hb_buffer_t *);
typedef const hb_glyph_info_t *(*hb_buffer_get_glyph_infos_fn)(
    hb_buffer_t *, unsigned int *);
typedef const hb_glyph_position_t *(*hb_buffer_get_glyph_positions_fn)(
    hb_buffer_t *, unsigned int *);
typedef void (*hb_buffer_destroy_fn)(hb_buffer_t *);
typedef void (*hb_font_destroy_fn)(hb_font_t *);
typedef void (*hb_face_destroy_fn)(hb_face_t *);
typedef void (*hb_blob_destroy_fn)(hb_blob_t *);

typedef struct {
    hb_blob_create_fn blob_create;
    hb_face_create_fn face_create;
    hb_font_create_fn font_create;
    hb_font_set_scale_fn font_set_scale;
    hb_buffer_create_fn buffer_create;
    hb_buffer_add_utf8_fn buffer_add_utf8;
    hb_buffer_guess_segment_properties_fn guess;
    hb_language_from_string_fn language_from_string;
    hb_buffer_set_language_fn set_language;
    hb_font_set_var_coords_design_fn set_var_coords;
    hb_buffer_set_direction_fn set_direction;
    hb_shape_fn shape;
    hb_buffer_get_length_fn get_length;
    hb_buffer_get_glyph_infos_fn get_infos;
    hb_buffer_get_glyph_positions_fn get_positions;
    hb_buffer_destroy_fn buffer_destroy;
    hb_font_destroy_fn font_destroy;
    hb_face_destroy_fn face_destroy;
    hb_blob_destroy_fn blob_destroy;
} hb_api_t;

static hb_api_t hb;
static bool hb_tried = false;

static void hb_load(void)
{
    if (hb_tried)
        return;
    hb_tried = true;
    /* debug/testing switch: FDK_DISABLE_HARFBUZZ=1 keeps every
     * fdk_font_shape call on the built-in fallback path */
    if (getenv("FDK_DISABLE_HARFBUZZ"))
        return;
    void *lib = dlopen("libharfbuzz.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        lib = dlopen("libharfbuzz.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return;
#define HB_TRY(field, type, name) \
    hb.field = (hb_##type##_fn)dlsym(lib, name)
    HB_TRY(blob_create, blob_create, "hb_blob_create");
    HB_TRY(face_create, face_create, "hb_face_create");
    HB_TRY(font_create, font_create, "hb_font_create");
    HB_TRY(font_set_scale, font_set_scale, "hb_font_set_scale");
    HB_TRY(buffer_create, buffer_create, "hb_buffer_create");
    HB_TRY(buffer_add_utf8, buffer_add_utf8, "hb_buffer_add_utf8");
    HB_TRY(guess, buffer_guess_segment_properties,
           "hb_buffer_guess_segment_properties");
    HB_TRY(language_from_string, language_from_string, "hb_language_from_string");
    HB_TRY(set_language, buffer_set_language, "hb_buffer_set_language");
    HB_TRY(set_var_coords, font_set_var_coords_design, "hb_font_set_var_coords_design");
    HB_TRY(set_direction, buffer_set_direction,
           "hb_buffer_set_direction");
    HB_TRY(shape, shape, "hb_shape");
    HB_TRY(get_length, buffer_get_length, "hb_buffer_get_length");
    HB_TRY(get_infos, buffer_get_glyph_infos,
           "hb_buffer_get_glyph_infos");
    HB_TRY(get_positions, buffer_get_glyph_positions,
           "hb_buffer_get_glyph_positions");
    HB_TRY(buffer_destroy, buffer_destroy, "hb_buffer_destroy");
    HB_TRY(font_destroy, font_destroy, "hb_font_destroy");
    HB_TRY(face_destroy, face_destroy, "hb_face_destroy");
    HB_TRY(blob_destroy, blob_destroy, "hb_blob_destroy");
#undef HB_TRY
    if (!hb.shape || !hb.buffer_create) {
        memset(&hb, 0, sizeof hb); /* unusable: stay on the fallback */
    }
}

/* the last face stays cached: widgets re-shape the same font every
 * frame. Scale is set per call (the cache is per font data + face, not
 * per pixel size). */
static struct {
    const void *data;
    size_t size;
    int face;
    hb_blob_t *blob;
    hb_face_t *face_obj;
    hb_font_t *font;
} face_cache;

bool fdk_harfbuzz_available(void)
{
    hb_load();
    return hb.shape != NULL;
}

/* Shape with harfbuzz. Returns the glyph count, -1 when the library is
 * unavailable (the caller uses its built-in fallback) and -2 when the
 * output buffer is too small (an error, never a silent fallback).
 * Positions are exact 26.6 pixels, as harfbuzz reports them. */
int fdk__hb_shape(const void *data, size_t size, int face, double px,
                  const char *utf8, int len, bool visual,
                  fdk_shaped_glyph *out, size_t max, const char *language,
                  const double *coords, int n_coords)
{
    hb_load();
    if (!hb.shape)
        return -1;
    if (face_cache.data != data || face_cache.size != size ||
        face_cache.face != face) {
        if (face_cache.font)
            hb.font_destroy(face_cache.font);
        if (face_cache.face_obj)
            hb.face_destroy(face_cache.face_obj);
        if (face_cache.blob)
            hb.blob_destroy(face_cache.blob);
        memset(&face_cache, 0, sizeof face_cache);
        face_cache.blob = hb.blob_create(data, (unsigned int)size,
                                         HB_MEMORY_MODE_READONLY, NULL,
                                         NULL);
        if (!face_cache.blob)
            return -1;
        face_cache.face_obj = hb.face_create(face_cache.blob, (unsigned)face);
        face_cache.font = face_cache.face_obj
                              ? hb.font_create(face_cache.face_obj)
                              : NULL;
        if (!face_cache.font) {
            hb.blob_destroy(face_cache.blob);
            memset(&face_cache, 0, sizeof face_cache);
            return -1;
        }
        face_cache.data = data;
        face_cache.size = size;
        face_cache.face = face;
    }
    hb_buffer_t *buf = hb.buffer_create();
    if (!buf)
        return -1;
    hb.buffer_add_utf8(buf, utf8, len, 0, len);
    if (visual) {
        /* already visual order (an RTL line FDK reordered before):
         * pin LTR so harfbuzz does not reverse it again */
        hb.set_direction(buf, HB_DIRECTION_LTR);
    } else {
        hb.guess(buf);
    }
    /* the language chooses the font's language system (locl) */
    if (language && *language && hb.language_from_string && hb.set_language) {
        void *lang = hb.language_from_string(language, -1);
        if (lang)
            hb.set_language(buf, lang);
    }
    /* the variable font's coordinates (design units) */
    if (coords && n_coords > 0 && hb.set_var_coords) {
        float c[32];
        int n = n_coords < 32 ? n_coords : 32;
        for (int i = 0; i < n; i++)
            c[i] = (float)coords[i];
        hb.set_var_coords(face_cache.font, c, (unsigned int)n);
    }
    /* output scale: 26.6 pixels, kept exact — rounding here once made
     * every glyph a whole pixel wide and the pen drift from the width
     * the caret was drawn at */
    int scale26 = (int)(px * 64.0 + 0.5);
    hb.font_set_scale(face_cache.font, scale26, scale26);
    hb.shape(face_cache.font, buf, NULL, 0);
    unsigned int count = hb.get_length(buf);
    if (count == 0) {
        hb.buffer_destroy(buf);
        return 0;
    }
    unsigned int ni = 0, np = 0;
    const hb_glyph_info_t *infos = hb.get_infos(buf, &ni);
    const hb_glyph_position_t *pos = hb.get_positions(buf, &np);
    if (!infos || !pos || ni != np || ni > max) {
        hb.buffer_destroy(buf);
        return ni > max ? -2 : -1;
    }
    for (unsigned int i = 0; i < ni; i++) {
        out[i].gid = infos[i].codepoint;
        out[i].x_advance = pos[i].x_advance;
        out[i].x_offset = pos[i].x_offset;
        out[i].y_offset = pos[i].y_offset;
        out[i].cluster = infos[i].cluster;
    }
    hb.buffer_destroy(buf);
    return (int)ni;
}

#endif /* !_WIN32 */
