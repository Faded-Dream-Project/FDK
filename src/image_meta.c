/*
 * image_meta.c — what an image file says about itself besides its pixels:
 * the embedded ICC profile and the text an author or a program left in
 * it, read from the four containers that can carry them (PNG's iCCP and
 * text chunks, JPEG's APP2 profile markers and comments, WebP's ICCP and
 * EXIF chunks, TIFF's profile and ASCII tags; the EXIF of a JPEG or a
 * WebP is TIFF too and is read the same way). fdk_image_info holds it
 * for fdk_image_info_load; the loader asks for the profile to convert
 * the pixels through it.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *key, *value;
} text_entry;

struct fdk_image_info {
    uint8_t *icc;
    size_t icc_len;
    text_entry *text;
    int n_text, cap_text;
};

static uint16_t rd16(const uint8_t *p, int be)
{
    return be ? (uint16_t)((p[0] << 8) | p[1]) : (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p, int be)
{
    return be ? ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]
              : (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool add_text(fdk_image_info *info, const char *key, const char *value, size_t len)
{
    if (!value || !len)
        return true;
    while (len && (value[len - 1] == 0 || value[len - 1] == ' ' || value[len - 1] == '\t' ||
                   value[len - 1] == '\n' || value[len - 1] == '\r'))
        len--;
    if (!len)
        return true;
    if (info->n_text == info->cap_text) {
        int cap = info->cap_text ? info->cap_text * 2 : 8;
        text_entry *t = realloc(info->text, (size_t)cap * sizeof *t);
        if (!t)
            return false;
        info->text = t;
        info->cap_text = cap;
    }
    char *v = malloc(len + 1), *k = strdup(key);
    if (!v || !k) {
        free(v);
        free(k);
        return false;
    }
    memcpy(v, value, len);
    v[len] = 0;
    info->text[info->n_text].key = k;
    info->text[info->n_text].value = v;
    info->n_text++;
    return true;
}

static void set_icc(fdk_image_info *info, uint8_t *p, size_t n)
{
    free(info->icc);
    info->icc = p;
    info->icc_len = n;
}

/* ---- TIFF tags --------------------------------------------------------- */

static void tiff_tags(fdk_image_info *info, const uint8_t *t, size_t n)
{
    if (n < 8)
        return;
    int be = t[0] == 'M';
    if (!((t[0] == 'I' && t[1] == 'I') || (t[0] == 'M' && t[1] == 'M')))
        return;
    if (rd16(t + 2, be) != 42)
        return;
    uint64_t at = rd32(t + 4, be);
    if (at + 2 > n)
        return;
    uint16_t count = rd16(t + at, be);
    if (count > 512 || at + 2 + 12u * count > n)
        return;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *e = t + at + 2 + 12 * i;
        uint16_t tag = rd16(e, be), type = rd16(e + 2, be);
        uint32_t nitems = rd32(e + 4, be);
        static const uint8_t sizes[13] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
        if (type == 0 || type > 12)
            continue;
        uint64_t len = (uint64_t)nitems * sizes[type];
        const uint8_t *data = len <= 4 ? e + 8 : t + rd32(e + 8, be);
        if ((len > 4 && (uint64_t)rd32(e + 8, be) > n) || (uint64_t)(data - t) + len > n)
            continue;
        switch (tag) {
        case 34675:
            if (type == 7 && len >= 128) {
                uint8_t *copy = malloc(len);
                if (copy) {
                    memcpy(copy, data, len);
                    set_icc(info, copy, len);
                }
            }
            break;
        case 270: add_text(info, "Description", (const char *)data, len); break;
        case 269: add_text(info, "Title", (const char *)data, len); break;
        case 315: add_text(info, "Author", (const char *)data, len); break;
        case 33432: add_text(info, "Copyright", (const char *)data, len); break;
        case 305: add_text(info, "Software", (const char *)data, len); break;
        case 306: add_text(info, "DateTime", (const char *)data, len); break;
        case 36867: add_text(info, "DateTimeOriginal", (const char *)data, len); break;
        default: break;
        }
    }
}

/* the TIFF of an EXIF payload: the "Exif\0\0" prefix is optional */
static void exif_payload(fdk_image_info *info, const uint8_t *p, size_t n)
{
    if (n >= 6 && !memcmp(p, "Exif\0\0", 6))
        tiff_tags(info, p + 6, n - 6);
    else if (n >= 8 && (!memcmp(p, "II", 2) || !memcmp(p, "MM", 2)))
        tiff_tags(info, p, n);
}

/* ---- the containers ---------------------------------------------------- */

static void png_meta(fdk_image_info *info, const uint8_t *p, size_t n)
{
    size_t at = 8;
    while (at + 12 <= n) {
        uint32_t len = rd32(p + at, 1);
        const uint8_t *type = p + at + 4, *data = p + at + 8;
        if (len > n - at - 12)
            break;
        if (!memcmp(type, "iCCP", 4)) {
            const uint8_t *z = memchr(data, 0, len);
            if (z && (size_t)(z - data) + 2 <= len) {
                unsigned char *out = NULL;
                size_t out_n = 0;
                if (fdk__inflate_zlib(z + 2, len - (size_t)(z - data) - 2, &out, &out_n) && out) {
                    free(info->icc);
                    info->icc = out;
                    info->icc_len = out_n;
                }
            }
        } else if (!memcmp(type, "tEXt", 4)) {
            const uint8_t *z = memchr(data, 0, len);
            if (z)
                add_text(info, (const char *)data, (const char *)z + 1, len - (size_t)(z - data) - 1);
        } else if (!memcmp(type, "zTXt", 4)) {
            const uint8_t *z = memchr(data, 0, len);
            if (z && (size_t)(z - data) + 2 <= len) {
                unsigned char *out = NULL;
                size_t out_n = 0;
                if (fdk__inflate_zlib(z + 2, len - (size_t)(z - data) - 2, &out, &out_n) && out) {
                    add_text(info, (const char *)data, (const char *)out, out_n);
                    free(out);
                }
            }
        } else if (!memcmp(type, "iTXt", 4)) {
            const uint8_t *z = memchr(data, 0, len);
            if (z && (size_t)(z - data) + 3 <= len) {
                int compressed = z[1];
                const uint8_t *lang = z + 3;
                const uint8_t *lend = memchr(lang, 0, len - (size_t)(lang - data));
                if (lend) {
                    const uint8_t *trans = lend + 1;
                    const uint8_t *tend = memchr(trans, 0, len - (size_t)(trans - data));
                    if (tend && (size_t)(tend - data) + 1 < len) {
                        const uint8_t *text = tend + 1;
                        size_t text_n = len - (size_t)(text - data);
                        if (!compressed) {
                            add_text(info, (const char *)data, (const char *)text, text_n);
                        } else {
                            unsigned char *out = NULL;
                            size_t out_n = 0;
                            if (fdk__inflate_zlib(text, text_n, &out, &out_n) && out) {
                                add_text(info, (const char *)data, (const char *)out, out_n);
                                free(out);
                            }
                        }
                    }
                }
            }
        } else if (!memcmp(type, "eXIf", 4)) {
            exif_payload(info, data, len);
        } else if (!memcmp(type, "IEND", 4))
            break;
        at += 12u + len;
    }
}

static void jpeg_meta(fdk_image_info *info, const uint8_t *p, size_t n)
{
    uint8_t *icc[255] = { 0 };
    size_t icc_len[255] = { 0 };
    int icc_total = 0;
    size_t at = 2;
    while (at + 4 <= n) {
        if (p[at] != 0xFF) {
            at++;
            continue;
        }
        uint8_t marker = p[at + 1];
        if (marker == 0 || marker == 0xFF) {
            at++;
            continue;
        }
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) {
            at += 2;
            continue;
        }
        if (marker == 0xDA || marker == 0xD9)
            break; /* the coded data: the markers that follow are its */
        if (at + 4 > n)
            break;
        size_t len = ((size_t)p[at + 2] << 8) | p[at + 3];
        if (len < 2 || at + 2 + len > n)
            break;
        const uint8_t *data = p + at + 4;
        size_t dlen = len - 2;
        if (marker == 0xE2 && dlen >= 14 && !memcmp(data, "ICC_PROFILE\0", 12)) {
            int seq = data[12], total = data[13];
            if (seq > 0 && total > 0 && seq <= total && total <= 255) {
                icc_total = total;
                free(icc[seq - 1]);
                icc[seq - 1] = malloc(dlen - 14);
                if (icc[seq - 1]) {
                    memcpy(icc[seq - 1], data + 14, dlen - 14);
                    icc_len[seq - 1] = dlen - 14;
                }
            }
        } else if (marker == 0xFE) {
            add_text(info, "Comment", (const char *)data, dlen);
        } else if (marker == 0xE1 && dlen >= 6 && !memcmp(data, "Exif\0\0", 6)) {
            exif_payload(info, data, dlen);
        }
        at += 2 + len;
    }
    if (icc_total) {
        size_t total = 0;
        for (int i = 0; i < icc_total; i++)
            total += icc_len[i];
        uint8_t *join = total ? malloc(total) : NULL;
        if (join) {
            size_t off = 0;
            for (int i = 0; i < icc_total; i++) {
                memcpy(join + off, icc[i], icc_len[i]);
                off += icc_len[i];
            }
            set_icc(info, join, total);
        }
        for (int i = 0; i < 255; i++)
            free(icc[i]);
    }
}

static void webp_meta(fdk_image_info *info, const uint8_t *p, size_t n)
{
    size_t at = 12;
    while (at + 8 <= n) {
        uint32_t len = rd32(p + at + 4, 0);
        const uint8_t *type = p + at, *data = p + at + 8;
        if (len > n - at - 8)
            break;
        if (!memcmp(type, "ICCP", 4) && len >= 128) {
            uint8_t *copy = malloc(len);
            if (copy) {
                memcpy(copy, data, len);
                set_icc(info, copy, len);
            }
        } else if (!memcmp(type, "EXIF", 4)) {
            exif_payload(info, data, len);
        }
        at += 8u + len + (len & 1);
    }
}

static void scan(fdk_image_info *info, const uint8_t *p, size_t n)
{
    if (n >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8))
        png_meta(info, p, n);
    else if (n >= 2 && p[0] == 0xFF && p[1] == 0xD8)
        jpeg_meta(info, p, n);
    else if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4))
        webp_meta(info, p, n);
    else if (n >= 4 && (!memcmp(p, "II*\0", 4) || !memcmp(p, "MM\0*", 4)))
        tiff_tags(info, p, n);
}

/* the profile of a file's bytes for the loader: NULL when there is none
 * (the caller frees) */
uint8_t *fdk__image_profile(const uint8_t *p, size_t n, size_t *len)
{
    fdk_image_info *info = calloc(1, sizeof *info);
    if (!info)
        return NULL;
    scan(info, p, n);
    uint8_t *icc = info->icc;
    *len = info->icc_len;
    info->icc = NULL;
    fdk_image_info_free(info);
    return icc;
}

fdk_image_info *fdk_image_info_load(const char *path)
{
    if (!path)
        return NULL;
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fdk__set_error("image info: cannot read %s", path);
        return NULL;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char *buf = size > 0 && size <= 0x40000000L ? malloc((size_t)size) : NULL;
    size_t n = 0;
    if (buf && fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        buf = NULL;
    }
    fclose(fp);
    if (!buf) {
        fdk__set_error("image info: cannot read %s", path);
        return NULL;
    }
    n = (size_t)size;
    fdk_image_info *info = calloc(1, sizeof *info);
    if (info)
        scan(info, buf, n);
    free(buf);
    return info;
}

void fdk_image_info_free(fdk_image_info *info)
{
    if (!info)
        return;
    for (int i = 0; i < info->n_text; i++) {
        free(info->text[i].key);
        free(info->text[i].value);
    }
    free(info->text);
    free(info->icc);
    free(info);
}

const uint8_t *fdk_image_info_icc(const fdk_image_info *info, size_t *len)
{
    if (len)
        *len = info ? info->icc_len : 0;
    return info ? info->icc : NULL;
}

bool fdk_image_info_icc_summary(const fdk_image_info *info, fdk_icc_summary *out)
{
    if (!info || !info->icc || !out)
        return false;
    return fdk__icc_summary(info->icc, info->icc_len, out);
}

int fdk_image_info_text_count(const fdk_image_info *info)
{
    return info ? info->n_text : 0;
}

bool fdk_image_info_text(const fdk_image_info *info, int index, const char **key, const char **value)
{
    if (!info || index < 0 || index >= info->n_text || !key || !value)
        return false;
    *key = info->text[index].key;
    *value = info->text[index].value;
    return true;
}
