/*
 * exif.c — the EXIF orientation of a stored image, and the turn that
 * makes it upright.
 *
 * The orientation is the tag 0x0112 of the first IFD of a TIFF
 * structure: inside an APP1 segment of a JPEG (after "Exif\0\0"), in
 * the eXIf chunk of a PNG, in the EXIF chunk of a WebP (with or without
 * the same prefix), or the first IFD of a TIFF file itself. A loaded
 * image is turned as browsers and image libraries turn it: 1 is as
 * stored, 2 to 4 are flips, 5 to 8 rotations combined with a flip. No
 * other metadata is read.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t *p, bool little)
{
    return little ? (uint16_t)(p[0] | p[1] << 8) : (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t rd32(const uint8_t *p, bool little)
{
    return little ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                        (uint32_t)p[3] << 24
                  : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
                        p[3];
}

/* the orientation tag of the first IFD of the TIFF structure at t (n
 * bytes); 0 when there is none or the structure is bad */
static int tiff_orientation(const uint8_t *t, size_t n)
{
    if (n < 8)
        return 0;
    bool little;
    if (t[0] == 'I' && t[1] == 'I')
        little = true;
    else if (t[0] == 'M' && t[1] == 'M')
        little = false;
    else
        return 0;
    if (rd16(t + 2, little) != 42)
        return 0;
    uint32_t ifd = rd32(t + 4, little);
    if (ifd > n || n - ifd < 2)
        return 0;
    uint32_t count = rd16(t + ifd, little);
    if (count > (n - ifd - 2) / 12)
        return 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = t + ifd + 2 + 12 * i;
        if (rd16(e, little) == 0x0112 && rd16(e + 2, little) == 3) { /* SHORT */
            uint32_t v = rd16(e + 8, little);
            return v >= 1 && v <= 8 ? (int)v : 0;
        }
    }
    return 0;
}

static int jpeg_orientation(const uint8_t *p, size_t n)
{
    size_t pos = 2;
    while (pos + 4 <= n) {
        if (p[pos] != 0xff)
            break;
        uint8_t m = p[pos + 1];
        if (m == 0xff) {
            pos++;
            continue;
        }
        if (m == 0xd8 || m == 0x01 || (m >= 0xd0 && m <= 0xd7)) {
            pos += 2;
            continue;
        }
        if (m == 0xd9 || m == 0xda) /* the end, or the scan: no metadata after */
            break;
        size_t len = (size_t)p[pos + 2] << 8 | p[pos + 3];
        if (len < 2 || len > n - pos - 2)
            break;
        if (m == 0xe1 && len >= 8 && !memcmp(p + pos + 4, "Exif\0\0", 6))
            return tiff_orientation(p + pos + 10, len - 8);
        pos += 2 + len;
    }
    return 0;
}

static int png_orientation(const uint8_t *p, size_t n)
{
    size_t pos = 8;
    while (pos + 12 <= n) {
        uint32_t len = rd32(p + pos, false);
        if (len > n - pos - 12)
            break;
        if (!memcmp(p + pos + 4, "eXIf", 4))
            return tiff_orientation(p + pos + 8, len);
        if (!memcmp(p + pos + 4, "IEND", 4))
            break;
        pos += 12 + len;
    }
    return 0;
}

static int webp_orientation(const uint8_t *p, size_t n)
{
    size_t pos = 12;
    while (pos + 8 <= n) {
        uint32_t len = rd32(p + pos + 4, true);
        if (len > n - pos - 8)
            break;
        if (!memcmp(p + pos, "EXIF", 4)) {
            const uint8_t *d = p + pos + 8;
            if (len >= 6 && !memcmp(d, "Exif\0\0", 6))
                return tiff_orientation(d + 6, len - 6);
            return tiff_orientation(d, len);
        }
        pos += 8 + len + (len & 1);
    }
    return 0;
}

int fdk__image_orientation(const uint8_t *p, size_t n)
{
    if (!p || n < 8)
        return 0;
    if (p[0] == 0xff && p[1] == 0xd8)
        return jpeg_orientation(p, n);
    if (!memcmp(p, "\x89PNG\r\n\x1a\n", 8))
        return png_orientation(p, n);
    if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4))
        return webp_orientation(p, n);
    if (!memcmp(p, "II*\0", 4) || !memcmp(p, "MM\0*", 4))
        return tiff_orientation(p, n);
    return 0;
}

/* the pixels of a picture turned as the orientation says, whatever
 * their pixel size (a new allocation; the old one is not freed) */
bool fdk__pixels_orient(const void *pixels, int w, int h, int orientation, size_t pixel_size, void **out_pixels,
                        int *out_w, int *out_h)
{
    *out_pixels = NULL;
    if (!pixels || orientation < 2 || orientation > 8)
        return false;
    bool turn = orientation >= 5; /* the axes swap */
    int ow = turn ? h : w, oh = turn ? w : h;
    unsigned char *out = malloc(pixel_size * (size_t)ow * (size_t)oh);
    if (!out)
        return false;
    const unsigned char *src = pixels;
    for (int y = 0; y < oh; y++) {
        for (int x = 0; x < ow; x++) {
            int sx, sy;
            switch (orientation) {
            case 2: sx = w - 1 - x; sy = y; break;             /* flipped left to right */
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;     /* turned 180 */
            case 4: sx = x; sy = h - 1 - y; break;             /* flipped top to bottom */
            case 5: sx = y; sy = x; break;                     /* the main diagonal as mirror */
            case 6: sx = y; sy = h - 1 - x; break;             /* turned 90 clockwise */
            case 7: sx = w - 1 - y; sy = h - 1 - x; break;     /* the other diagonal */
            default: sx = w - 1 - y; sy = x; break;            /* turned 90 counter-clockwise */
            }
            memcpy(out + ((size_t)y * ow + x) * pixel_size, src + ((size_t)sy * w + sx) * pixel_size,
                   pixel_size);
        }
    }
    *out_pixels = out;
    *out_w = ow;
    *out_h = oh;
    return true;
}

bool fdk__image_orient(fdk_image *img, int orientation)
{
    if (!img || !img->pixels || orientation < 2 || orientation > 8)
        return true;
    void *out;
    int ow, oh;
    if (!fdk__pixels_orient(img->pixels, img->w, img->h, orientation, sizeof(uint32_t), &out, &ow, &oh))
        return false;
    free(img->pixels);
    img->pixels = out;
    img->w = ow;
    img->h = oh;
    return true;
}
