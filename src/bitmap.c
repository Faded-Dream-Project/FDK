#include "fdk_internal.h"

void fdk__x11_pack_bitmap(uint8_t *dst, int dst_stride, int order,
                          const uint8_t *bits, int w, int h)
{
    for (int y = 0; y < h; y++) {
        char *row = (char *)dst + (size_t)y * dst_stride;
        for (int x = 0; x < w; x++) {
            if (!bits[y * w + x])
                continue;
            if (order == 0)
                row[x / 8] |= (char)(1u << (x % 8));
            else
                row[x / 8] |= (char)(0x80u >> (x % 8));
        }
    }
}
