/*
 * FDK — VP8 key frame decoder: the lossy half of WebP (RFC 6386).
 *
 * A "VP8 " chunk holds one frame: a ten-byte uncompressed header, the
 * first partition (colour space, segmentation, loop filter, quantisers,
 * the token probabilities and then the prediction mode of every
 * macroblock) and up to eight token partitions with the DCT
 * coefficients. Everything inside the partitions is a boolean-arithmetic
 * coded stream: every bit is decided by comparing the top of a 16-bit
 * value window with a split point of the current range; the range then
 * narrows to one side of the split and is renormalised to at least 128.
 *
 * Key frames are intra coded: each macroblock predicts its 16x16 luma
 * block (or sixteen 4x4 blocks) and its two 8x8 chroma blocks from the
 * reconstructed pixels above and to the left, then adds the dequantised
 * inverse transform of its coefficients. The in-loop deblocking filter
 * runs over a macroblock row once the row is reconstructed; predictions
 * only ever use unfiltered samples, so the last row of every macroblock
 * row is kept aside for the row below. Finally the 4:2:0 planes are
 * upsampled and converted to RGB with the same filters and constants as
 * libwebp, so the pixels match other WebP software.
 *
 * Every length is checked against the chunk; a stream that needs bits
 * past the end of its partition is refused. The scaling and clamping
 * hints are ignored: they describe the display, not the samples.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

#define VP8_MAX_PIXELS (64u << 20)
#define VP8_MAX_PARTS 8

/* ------------------------------------------------------ boolean decoder */

typedef struct {
    const uint8_t *start;
    long pos;        /* bits read into the window, zero padding included */
    long consumed;   /* bits decided; the window starts here */
    long total;      /* bits in the partition */
    uint32_t value;  /* the next 16 bits, most significant first */
    uint32_t range;  /* 128..255 at the start of every decision */
    bool eof;        /* a decision needed bits past the end */
} vbool;

static unsigned vb_raw(vbool *b)
{
    unsigned v = 0;
    if (b->pos < b->total)
        v = (b->start[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
    b->pos++;
    return v;
}

/* n (at most 8) new bits enter the window */
static void vb_shift(vbool *b, int n)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++)
        v = v << 1 | vb_raw(b);
    b->value = ((b->value << n) & 0xffff) | v;
}

/* The first byte of a partition is never 255. */
static bool vb_init(vbool *b, const uint8_t *p, size_t n)
{
    b->start = p;
    b->pos = 0;
    b->consumed = 0;
    b->total = (long)n * 8;
    b->value = 0;
    b->range = 255;
    b->eof = false;
    vb_shift(b, 16);
    return n == 0 || p[0] <= 254;
}

static int vb_get(vbool *b, unsigned prob)
{
    /* a decision whose eight comparison bits are not all in the
     * partition reads zero padding and marks the partition as ended */
    if (b->consumed + 8 > b->total)
        b->eof = true;
    uint32_t split = 1 + (((b->range - 1) * prob) >> 8);
    uint32_t bigsplit = split << 8;
    int bit;
    if (b->value >= bigsplit) {
        b->range -= split;
        b->value -= bigsplit;
        bit = 1;
    } else {
        b->range = split;
        bit = 0;
    }
    int shift = 0;
    while (b->range < 128) {
        b->range <<= 1;
        shift++;
    }
    b->consumed += shift;
    vb_shift(b, shift);
    return bit;
}

/* plain bits, most significant first */
static unsigned vb_bits(vbool *b, int n)
{
    unsigned v = 0;
    while (n-- > 0)
        v = v << 1 | (unsigned)vb_get(b, 128);
    return v;
}

/* the sign of a nonzero magnitude */
static int vb_signed(vbool *b, unsigned v)
{
    return vb_get(b, 128) ? -(int)v : (int)v;
}

static bool fail(const char *why)
{
    fdk__set_error("webp: %s", why);
    return false;
}

static const uint8_t vp8_default_probs[4][8][3][11] = {
    {
        {
            {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
            {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
            {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
        },
        {
            {253, 136, 254, 255, 228, 219, 128, 128, 128, 128, 128},
            {189, 129, 242, 255, 227, 213, 255, 219, 128, 128, 128},
            {106, 126, 227, 252, 214, 209, 255, 255, 128, 128, 128},
        },
        {
            {1, 98, 248, 255, 236, 226, 255, 255, 128, 128, 128},
            {181, 133, 238, 254, 221, 234, 255, 154, 128, 128, 128},
            {78, 134, 202, 247, 198, 180, 255, 219, 128, 128, 128},
        },
        {
            {1, 185, 249, 255, 243, 255, 128, 128, 128, 128, 128},
            {184, 150, 247, 255, 236, 224, 128, 128, 128, 128, 128},
            {77, 110, 216, 255, 236, 230, 128, 128, 128, 128, 128},
        },
        {
            {1, 101, 251, 255, 241, 255, 128, 128, 128, 128, 128},
            {170, 139, 241, 252, 236, 209, 255, 255, 128, 128, 128},
            {37, 116, 196, 243, 228, 255, 255, 255, 128, 128, 128},
        },
        {
            {1, 204, 254, 255, 245, 255, 128, 128, 128, 128, 128},
            {207, 160, 250, 255, 238, 128, 128, 128, 128, 128, 128},
            {102, 103, 231, 255, 211, 171, 128, 128, 128, 128, 128},
        },
        {
            {1, 152, 252, 255, 240, 255, 128, 128, 128, 128, 128},
            {177, 135, 243, 255, 234, 225, 128, 128, 128, 128, 128},
            {80, 129, 211, 255, 194, 224, 128, 128, 128, 128, 128},
        },
        {
            {1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128},
            {246, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128},
            {255, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
        },
    },
    {
        {
            {198, 35, 237, 223, 193, 187, 162, 160, 145, 155, 62},
            {131, 45, 198, 221, 172, 176, 220, 157, 252, 221, 1},
            {68, 47, 146, 208, 149, 167, 221, 162, 255, 223, 128},
        },
        {
            {1, 149, 241, 255, 221, 224, 255, 255, 128, 128, 128},
            {184, 141, 234, 253, 222, 220, 255, 199, 128, 128, 128},
            {81, 99, 181, 242, 176, 190, 249, 202, 255, 255, 128},
        },
        {
            {1, 129, 232, 253, 214, 197, 242, 196, 255, 255, 128},
            {99, 121, 210, 250, 201, 198, 255, 202, 128, 128, 128},
            {23, 91, 163, 242, 170, 187, 247, 210, 255, 255, 128},
        },
        {
            {1, 200, 246, 255, 234, 255, 128, 128, 128, 128, 128},
            {109, 178, 241, 255, 231, 245, 255, 255, 128, 128, 128},
            {44, 130, 201, 253, 205, 192, 255, 255, 128, 128, 128},
        },
        {
            {1, 132, 239, 251, 219, 209, 255, 165, 128, 128, 128},
            {94, 136, 225, 251, 218, 190, 255, 255, 128, 128, 128},
            {22, 100, 174, 245, 186, 161, 255, 199, 128, 128, 128},
        },
        {
            {1, 182, 249, 255, 232, 235, 128, 128, 128, 128, 128},
            {124, 143, 241, 255, 227, 234, 128, 128, 128, 128, 128},
            {35, 77, 181, 251, 193, 211, 255, 205, 128, 128, 128},
        },
        {
            {1, 157, 247, 255, 236, 231, 255, 255, 128, 128, 128},
            {121, 141, 235, 255, 225, 227, 255, 255, 128, 128, 128},
            {45, 99, 188, 251, 195, 217, 255, 224, 128, 128, 128},
        },
        {
            {1, 1, 251, 255, 213, 255, 128, 128, 128, 128, 128},
            {203, 1, 248, 255, 255, 128, 128, 128, 128, 128, 128},
            {137, 1, 177, 255, 224, 255, 128, 128, 128, 128, 128},
        },
    },
    {
        {
            {253, 9, 248, 251, 207, 208, 255, 192, 128, 128, 128},
            {175, 13, 224, 243, 193, 185, 249, 198, 255, 255, 128},
            {73, 17, 171, 221, 161, 179, 236, 167, 255, 234, 128},
        },
        {
            {1, 95, 247, 253, 212, 183, 255, 255, 128, 128, 128},
            {239, 90, 244, 250, 211, 209, 255, 255, 128, 128, 128},
            {155, 77, 195, 248, 188, 195, 255, 255, 128, 128, 128},
        },
        {
            {1, 24, 239, 251, 218, 219, 255, 205, 128, 128, 128},
            {201, 51, 219, 255, 196, 186, 128, 128, 128, 128, 128},
            {69, 46, 190, 239, 201, 218, 255, 228, 128, 128, 128},
        },
        {
            {1, 191, 251, 255, 255, 128, 128, 128, 128, 128, 128},
            {223, 165, 249, 255, 213, 255, 128, 128, 128, 128, 128},
            {141, 124, 248, 255, 255, 128, 128, 128, 128, 128, 128},
        },
        {
            {1, 16, 248, 255, 255, 128, 128, 128, 128, 128, 128},
            {190, 36, 230, 255, 236, 255, 128, 128, 128, 128, 128},
            {149, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128},
        },
        {
            {1, 226, 255, 128, 128, 128, 128, 128, 128, 128, 128},
            {247, 192, 255, 128, 128, 128, 128, 128, 128, 128, 128},
            {240, 128, 255, 128, 128, 128, 128, 128, 128, 128, 128},
        },
        {
            {1, 134, 252, 255, 255, 128, 128, 128, 128, 128, 128},
            {213, 62, 250, 255, 255, 128, 128, 128, 128, 128, 128},
            {55, 93, 255, 128, 128, 128, 128, 128, 128, 128, 128},
        },
        {
            {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
            {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
            {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128},
        },
    },
    {
        {
            {202, 24, 213, 235, 186, 191, 220, 160, 240, 175, 255},
            {126, 38, 182, 232, 169, 184, 228, 174, 255, 187, 128},
            {61, 46, 138, 219, 151, 178, 240, 170, 255, 216, 128},
        },
        {
            {1, 112, 230, 250, 199, 191, 247, 159, 255, 255, 128},
            {166, 109, 228, 252, 211, 215, 255, 174, 128, 128, 128},
            {39, 77, 162, 232, 172, 180, 245, 178, 255, 255, 128},
        },
        {
            {1, 52, 220, 246, 198, 199, 249, 220, 255, 255, 128},
            {124, 74, 191, 243, 183, 193, 250, 221, 255, 255, 128},
            {24, 71, 130, 219, 154, 170, 243, 182, 255, 255, 128},
        },
        {
            {1, 182, 225, 249, 219, 240, 255, 224, 128, 128, 128},
            {149, 150, 226, 252, 216, 205, 255, 171, 128, 128, 128},
            {28, 108, 170, 242, 183, 194, 254, 223, 255, 255, 128},
        },
        {
            {1, 81, 230, 252, 204, 203, 255, 192, 128, 128, 128},
            {123, 102, 209, 247, 188, 196, 255, 233, 128, 128, 128},
            {20, 95, 153, 243, 164, 173, 255, 203, 128, 128, 128},
        },
        {
            {1, 222, 248, 255, 216, 213, 128, 128, 128, 128, 128},
            {168, 175, 246, 252, 235, 205, 255, 255, 128, 128, 128},
            {47, 116, 215, 255, 211, 212, 255, 255, 128, 128, 128},
        },
        {
            {1, 121, 236, 253, 212, 214, 255, 255, 128, 128, 128},
            {141, 84, 213, 252, 201, 202, 255, 219, 128, 128, 128},
            {42, 80, 160, 240, 162, 185, 255, 205, 128, 128, 128},
        },
        {
            {1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128},
            {244, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128},
            {238, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128},
        },
    },
};

static const uint8_t vp8_update_probs[4][8][3][11] = {
    {
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {176, 246, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {223, 241, 252, 255, 255, 255, 255, 255, 255, 255, 255},
            {249, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 244, 252, 255, 255, 255, 255, 255, 255, 255, 255},
            {234, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 246, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {239, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {251, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {251, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 254, 253, 255, 254, 255, 255, 255, 255, 255, 255},
            {250, 255, 254, 255, 254, 255, 255, 255, 255, 255, 255},
            {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
    },
    {
        {
            {217, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {225, 252, 241, 253, 255, 255, 254, 255, 255, 255, 255},
            {234, 250, 241, 250, 253, 255, 253, 254, 255, 255, 255},
        },
        {
            {255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {223, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {238, 253, 254, 254, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {249, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {247, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {252, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255},
            {250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
    },
    {
        {
            {186, 251, 250, 255, 255, 255, 255, 255, 255, 255, 255},
            {234, 251, 244, 254, 255, 255, 255, 255, 255, 255, 255},
            {251, 251, 243, 253, 254, 255, 254, 255, 255, 255, 255},
        },
        {
            {255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {236, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {251, 253, 253, 254, 254, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
    },
    {
        {
            {248, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {250, 254, 252, 254, 255, 255, 255, 255, 255, 255, 255},
            {248, 254, 249, 253, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255},
            {246, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255},
            {252, 254, 251, 254, 254, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 254, 252, 255, 255, 255, 255, 255, 255, 255, 255},
            {248, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255},
            {253, 255, 254, 254, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {245, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {253, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 251, 253, 255, 255, 255, 255, 255, 255, 255, 255},
            {252, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 252, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {249, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255},
            {250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
        {
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
            {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255},
        },
    },
};

static const uint8_t vp8_bmode_probs[10][10][9] = {
    {
        {231, 120, 48, 89, 115, 113, 120, 152, 112},
        {152, 179, 64, 126, 170, 118, 46, 70, 95},
        {175, 69, 143, 80, 85, 82, 72, 155, 103},
        {56, 58, 10, 171, 218, 189, 17, 13, 152},
        {114, 26, 17, 163, 44, 195, 21, 10, 173},
        {121, 24, 80, 195, 26, 62, 44, 64, 85},
        {144, 71, 10, 38, 171, 213, 144, 34, 26},
        {170, 46, 55, 19, 136, 160, 33, 206, 71},
        {63, 20, 8, 114, 114, 208, 12, 9, 226},
        {81, 40, 11, 96, 182, 84, 29, 16, 36},
    },
    {
        {134, 183, 89, 137, 98, 101, 106, 165, 148},
        {72, 187, 100, 130, 157, 111, 32, 75, 80},
        {66, 102, 167, 99, 74, 62, 40, 234, 128},
        {41, 53, 9, 178, 241, 141, 26, 8, 107},
        {74, 43, 26, 146, 73, 166, 49, 23, 157},
        {65, 38, 105, 160, 51, 52, 31, 115, 128},
        {104, 79, 12, 27, 217, 255, 87, 17, 7},
        {87, 68, 71, 44, 114, 51, 15, 186, 23},
        {47, 41, 14, 110, 182, 183, 21, 17, 194},
        {66, 45, 25, 102, 197, 189, 23, 18, 22},
    },
    {
        {88, 88, 147, 150, 42, 46, 45, 196, 205},
        {43, 97, 183, 117, 85, 38, 35, 179, 61},
        {39, 53, 200, 87, 26, 21, 43, 232, 171},
        {56, 34, 51, 104, 114, 102, 29, 93, 77},
        {39, 28, 85, 171, 58, 165, 90, 98, 64},
        {34, 22, 116, 206, 23, 34, 43, 166, 73},
        {107, 54, 32, 26, 51, 1, 81, 43, 31},
        {68, 25, 106, 22, 64, 171, 36, 225, 114},
        {34, 19, 21, 102, 132, 188, 16, 76, 124},
        {62, 18, 78, 95, 85, 57, 50, 48, 51},
    },
    {
        {193, 101, 35, 159, 215, 111, 89, 46, 111},
        {60, 148, 31, 172, 219, 228, 21, 18, 111},
        {112, 113, 77, 85, 179, 255, 38, 120, 114},
        {40, 42, 1, 196, 245, 209, 10, 25, 109},
        {88, 43, 29, 140, 166, 213, 37, 43, 154},
        {61, 63, 30, 155, 67, 45, 68, 1, 209},
        {100, 80, 8, 43, 154, 1, 51, 26, 71},
        {142, 78, 78, 16, 255, 128, 34, 197, 171},
        {41, 40, 5, 102, 211, 183, 4, 1, 221},
        {51, 50, 17, 168, 209, 192, 23, 25, 82},
    },
    {
        {138, 31, 36, 171, 27, 166, 38, 44, 229},
        {67, 87, 58, 169, 82, 115, 26, 59, 179},
        {63, 59, 90, 180, 59, 166, 93, 73, 154},
        {40, 40, 21, 116, 143, 209, 34, 39, 175},
        {47, 15, 16, 183, 34, 223, 49, 45, 183},
        {46, 17, 33, 183, 6, 98, 15, 32, 183},
        {57, 46, 22, 24, 128, 1, 54, 17, 37},
        {65, 32, 73, 115, 28, 128, 23, 128, 205},
        {40, 3, 9, 115, 51, 192, 18, 6, 223},
        {87, 37, 9, 115, 59, 77, 64, 21, 47},
    },
    {
        {104, 55, 44, 218, 9, 54, 53, 130, 226},
        {64, 90, 70, 205, 40, 41, 23, 26, 57},
        {54, 57, 112, 184, 5, 41, 38, 166, 213},
        {30, 34, 26, 133, 152, 116, 10, 32, 134},
        {39, 19, 53, 221, 26, 114, 32, 73, 255},
        {31, 9, 65, 234, 2, 15, 1, 118, 73},
        {75, 32, 12, 51, 192, 255, 160, 43, 51},
        {88, 31, 35, 67, 102, 85, 55, 186, 85},
        {56, 21, 23, 111, 59, 205, 45, 37, 192},
        {55, 38, 70, 124, 73, 102, 1, 34, 98},
    },
    {
        {125, 98, 42, 88, 104, 85, 117, 175, 82},
        {95, 84, 53, 89, 128, 100, 113, 101, 45},
        {75, 79, 123, 47, 51, 128, 81, 171, 1},
        {57, 17, 5, 71, 102, 57, 53, 41, 49},
        {38, 33, 13, 121, 57, 73, 26, 1, 85},
        {41, 10, 67, 138, 77, 110, 90, 47, 114},
        {115, 21, 2, 10, 102, 255, 166, 23, 6},
        {101, 29, 16, 10, 85, 128, 101, 196, 26},
        {57, 18, 10, 102, 102, 213, 34, 20, 43},
        {117, 20, 15, 36, 163, 128, 68, 1, 26},
    },
    {
        {102, 61, 71, 37, 34, 53, 31, 243, 192},
        {69, 60, 71, 38, 73, 119, 28, 222, 37},
        {68, 45, 128, 34, 1, 47, 11, 245, 171},
        {62, 17, 19, 70, 146, 85, 55, 62, 70},
        {37, 43, 37, 154, 100, 163, 85, 160, 1},
        {63, 9, 92, 136, 28, 64, 32, 201, 85},
        {75, 15, 9, 9, 64, 255, 184, 119, 16},
        {86, 6, 28, 5, 64, 255, 25, 248, 1},
        {56, 8, 17, 132, 137, 255, 55, 116, 128},
        {58, 15, 20, 82, 135, 57, 26, 121, 40},
    },
    {
        {164, 50, 31, 137, 154, 133, 25, 35, 218},
        {51, 103, 44, 131, 131, 123, 31, 6, 158},
        {86, 40, 64, 135, 148, 224, 45, 183, 128},
        {22, 26, 17, 131, 240, 154, 14, 1, 209},
        {45, 16, 21, 91, 64, 222, 7, 1, 197},
        {56, 21, 39, 155, 60, 138, 23, 102, 213},
        {83, 12, 13, 54, 192, 255, 68, 47, 28},
        {85, 26, 85, 85, 128, 128, 32, 146, 171},
        {18, 11, 7, 63, 144, 171, 4, 4, 246},
        {35, 27, 10, 146, 174, 171, 12, 26, 128},
    },
    {
        {190, 80, 35, 99, 180, 80, 126, 54, 45},
        {85, 126, 47, 87, 176, 51, 41, 20, 32},
        {101, 75, 128, 139, 118, 146, 116, 128, 85},
        {56, 41, 15, 176, 236, 85, 37, 9, 62},
        {71, 30, 17, 119, 118, 255, 17, 18, 138},
        {101, 38, 60, 138, 55, 70, 43, 26, 142},
        {146, 36, 19, 30, 171, 255, 97, 27, 20},
        {138, 45, 61, 62, 219, 1, 81, 188, 64},
        {32, 41, 20, 117, 151, 142, 20, 21, 163},
        {112, 19, 12, 61, 195, 128, 48, 4, 24},
    },
};

static const uint8_t vp8_bands[17] = {
    0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0};
static const uint8_t vp8_zigzag[16] = {
    0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
static const uint8_t vp8_cat3[] = {173, 148, 140, 0};
static const uint8_t vp8_cat4[] = {176, 155, 140, 135, 0};
static const uint8_t vp8_cat5[] = {180, 157, 141, 134, 130, 0};
static const uint8_t vp8_cat6[] = {254, 254, 243, 230, 196, 177,
                                   153, 140, 133, 130, 129, 0};
static const uint8_t *const vp8_cat3456[] = {vp8_cat3, vp8_cat4, vp8_cat5, vp8_cat6};
static const uint8_t vp8_dc_table[128] = {
    4,   5,   6,   7,   8,   9,   10,  10,  11,  12,  13,  14,  15,  16,  17,
    17,  18,  19,  20,  20,  21,  21,  22,  22,  23,  23,  24,  25,  25,  26,
    27,  28,  29,  30,  31,  32,  33,  34,  35,  36,  37,  37,  38,  39,  40,
    41,  42,  43,  44,  45,  46,  46,  47,  48,  49,  50,  51,  52,  53,  54,
    55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  65,  66,  67,  68,  69,
    70,  71,  72,  73,  74,  75,  76,  76,  77,  78,  79,  80,  81,  82,  83,
    84,  85,  86,  87,  88,  89,  91,  93,  95,  96,  98,  100, 101, 102, 104,
    106, 108, 110, 112, 114, 116, 118, 122, 124, 126, 128, 130, 132, 134, 136,
    138, 140, 143, 145, 148, 151, 154, 157};
static const uint16_t vp8_ac_table[128] = {
    4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  15,  16,  17,  18,
    19,  20,  21,  22,  23,  24,  25,  26,  27,  28,  29,  30,  31,  32,  33,
    34,  35,  36,  37,  38,  39,  40,  41,  42,  43,  44,  45,  46,  47,  48,
    49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  60,  62,  64,  66,  68,
    70,  72,  74,  76,  78,  80,  82,  84,  86,  88,  90,  92,  94,  96,  98,
    100, 102, 104, 106, 108, 110, 112, 114, 116, 119, 122, 125, 128, 131, 134,
    137, 140, 143, 146, 149, 152, 155, 158, 161, 164, 167, 170, 173, 177, 181,
    185, 189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 234, 239, 245,
    249, 254, 259, 264, 269, 274, 279, 284};

/* Block modes: the 16x16 luma and the chroma modes are the first four. */
enum {
    B_DC_PRED, B_TM_PRED, B_VE_PRED, B_HE_PRED,
    B_RD_PRED, B_VR_PRED, B_LD_PRED, B_VL_PRED, B_HD_PRED, B_HU_PRED,
    DC_PRED = B_DC_PRED, TM_PRED = B_TM_PRED, V_PRED = B_VE_PRED, H_PRED = B_HE_PRED
};

typedef struct {
    uint8_t mode[16];      /* luma block modes, raster order */
    uint8_t uvmode;
    uint8_t kind[24];      /* 0: nothing, 1: DC only, 2: full transform */
    int16_t coeff[24][16]; /* 16 luma, 4 U, 4 V; dequantised */
    int segment;
    bool skip;
    bool i4x4;
    bool nonzero;   /* at least one coefficient is not zero */
} vp8_mb;

typedef struct {
    int limit, ilevel, hev;
    bool inner;
} vp8_finfo;

typedef struct {
    vbool mode_br;            /* the first partition: header and modes */
    vbool token_br[VP8_MAX_PARTS];
    int parts_minus_one;
    int mb_w, mb_h, w, h;

    /* segmentation and quantisers */
    bool use_segment, update_map, absolute_delta;
    int quantizer[4], filter_strength[4];
    unsigned seg_prob[3];
    int16_t y1_mat[4][2], y2_mat[4][2], uv_mat[4][2];
    bool use_skip;
    unsigned skip_prob;
    uint8_t probs[4][8][3][11];

    /* the loop filter */
    int filter_type; /* 0: none, 1: simple, 2: normal */
    int level;
    bool use_lf_delta;
    int ref_lf_delta[4], mode_lf_delta[4];
    int sharpness;
    vp8_finfo fstrength[4][2];
    vp8_finfo *finfo;         /* per macroblock column of the current row */

    /* planes with a one-sample border on the top and left; y, u and v
     * point at the first sample, mem_* at the allocations */
    uint8_t *y, *u, *v, *mem_y, *mem_u, *mem_v;
    int ys, uvs;
    /* the unfiltered last row of every macroblock row (for luma also the
     * four samples right of every macroblock): two buffers, one holding
     * the row above the macroblock row being reconstructed and one being
     * filled by it, swapped at the end of the row */
    uint8_t *top_y[2], *top_u[2], *top_v[2];
    int top_cur;              /* the buffer the current row fills */

    /* contexts carried across macroblocks */
    bool *nz_dc_top;          /* [mb_w] */
    bool (*nz_y_top)[4];      /* [mb_w][column] */
    bool (*nz_uv_top)[2][2];  /* [mb_w][plane][column] */
    uint8_t (*top_modes)[4];  /* [mb_w] */
    bool nz_dc_left, nz_y_left[4], nz_uv_left[2][2];
    uint8_t left_modes[4];
} vp8_dec;

/* --------------------------------------------------------------- header */

static bool parse_segment_header(vp8_dec *d)
{
    vbool *b = &d->mode_br;
    d->use_segment = vb_get(b, 128) != 0;
    if (d->use_segment) {
        d->update_map = vb_get(b, 128) != 0;
        if (vb_get(b, 128)) {
            d->absolute_delta = vb_get(b, 128) != 0;
            for (int i = 0; i < 4; i++)
                d->quantizer[i] = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 7)) : 0;
            for (int i = 0; i < 4; i++)
                d->filter_strength[i] = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 6)) : 0;
        }
        if (d->update_map) {
            for (int i = 0; i < 3; i++)
                d->seg_prob[i] = vb_get(b, 128) ? vb_bits(b, 8) : 255;
        }
    } else {
        d->update_map = false;
    }
    return !b->eof;
}

static bool parse_filter_header(vp8_dec *d)
{
    vbool *b = &d->mode_br;
    int simple = vb_get(b, 128);
    d->level = (int)vb_bits(b, 6);
    int level = d->level;
    d->sharpness = (int)vb_bits(b, 3);
    d->use_lf_delta = vb_get(b, 128) != 0;
    if (d->use_lf_delta && vb_get(b, 128)) {
        for (int i = 0; i < 4; i++)
            if (vb_get(b, 128))
                d->ref_lf_delta[i] = vb_signed(b, vb_bits(b, 6));
        for (int i = 0; i < 4; i++)
            if (vb_get(b, 128))
                d->mode_lf_delta[i] = vb_signed(b, vb_bits(b, 6));
    }
    d->filter_type = level == 0 ? 0 : simple ? 1 : 2;
    return !b->eof;
}

static int clip7(int v)
{
    return v < 0 ? 0 : v > 127 ? 127 : v;
}

static void parse_quant(vp8_dec *d)
{
    vbool *b = &d->mode_br;
    int base_q0 = (int)vb_bits(b, 7);
    int dqy1_dc = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 4)) : 0;
    int dqy2_dc = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 4)) : 0;
    int dqy2_ac = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 4)) : 0;
    int dquv_dc = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 4)) : 0;
    int dquv_ac = vb_get(b, 128) ? vb_signed(b, vb_bits(b, 4)) : 0;
    for (int i = 0; i < 4; i++) {
        int q;
        if (d->use_segment) {
            q = d->quantizer[i];
            if (!d->absolute_delta)
                q += base_q0;
        } else {
            if (i > 0) {
                memcpy(d->y1_mat[i], d->y1_mat[0], sizeof d->y1_mat[i]);
                memcpy(d->y2_mat[i], d->y2_mat[0], sizeof d->y2_mat[i]);
                memcpy(d->uv_mat[i], d->uv_mat[0], sizeof d->uv_mat[i]);
                continue;
            }
            q = base_q0;
        }
        d->y1_mat[i][0] = (int16_t)vp8_dc_table[clip7(q + dqy1_dc)];
        d->y1_mat[i][1] = (int16_t)vp8_ac_table[clip7(q)];
        d->y2_mat[i][0] = (int16_t)(vp8_dc_table[clip7(q + dqy2_dc)] * 2);
        int ac2 = (vp8_ac_table[clip7(q + dqy2_ac)] * 101581) >> 16;
        d->y2_mat[i][1] = (int16_t)(ac2 < 8 ? 8 : ac2);
        int qu = q + dquv_dc;
        qu = qu < 0 ? 0 : qu > 117 ? 117 : qu;
        d->uv_mat[i][0] = (int16_t)vp8_dc_table[qu];
        d->uv_mat[i][1] = (int16_t)vp8_ac_table[clip7(q + dquv_ac)];
    }
}

static void parse_proba(vp8_dec *d)
{
    vbool *b = &d->mode_br;
    for (int t = 0; t < 4; t++)
        for (int band = 0; band < 8; band++)
            for (int c = 0; c < 3; c++)
                for (int p = 0; p < 11; p++)
                    d->probs[t][band][c][p] = (uint8_t)(vb_get(b, vp8_update_probs[t][band][c][p])
                                                        ? vb_bits(b, 8)
                                                        : vp8_default_probs[t][band][c][p]);
    d->use_skip = vb_get(b, 128) != 0;
    if (d->use_skip)
        d->skip_prob = vb_bits(b, 8);
}

/* Strengths of the filter for every segment, with and without 4x4
 * prediction (the inner edges are only filtered for macroblocks that
 * carry at least one nonzero coefficient). */
static void precompute_filter_strengths(vp8_dec *d)
{
    if (d->filter_type == 0)
        return;
    for (int s = 0; s < 4; s++) {
        int base;
        if (d->use_segment) {
            base = d->filter_strength[s];
            if (!d->absolute_delta)
                base += d->level;
        } else {
            base = d->level;
        }
        for (int i4 = 0; i4 < 2; i4++) {
            vp8_finfo *f = &d->fstrength[s][i4];
            int level = base;
            if (d->use_lf_delta) {
                level += d->ref_lf_delta[0];
                if (i4)
                    level += d->mode_lf_delta[0];
            }
            level = level < 0 ? 0 : level > 63 ? 63 : level;
            f->inner = i4 != 0;
            if (level > 0) {
                int ilevel = level;
                if (d->sharpness > 0) {
                    ilevel >>= d->sharpness > 4 ? 2 : 1;
                    if (ilevel > 9 - d->sharpness)
                        ilevel = 9 - d->sharpness;
                }
                if (ilevel < 1)
                    ilevel = 1;
                f->ilevel = ilevel;
                f->limit = 2 * level + ilevel;
                f->hev = level >= 40 ? 2 : level >= 15 ? 1 : 0;
            } else {
                f->limit = 0;
            }
        }
    }
}

/* --------------------------------------------------- modes and tokens */

static void parse_modes(vp8_dec *d, int mb_x, vp8_mb *mb)
{
    vbool *b = &d->mode_br;
    if (d->update_map) {
        if (!vb_get(b, d->seg_prob[0]))
            mb->segment = vb_get(b, d->seg_prob[1]);
        else
            mb->segment = 2 + vb_get(b, d->seg_prob[2]);
    } else {
        mb->segment = 0;
    }
    mb->skip = d->use_skip && vb_get(b, d->skip_prob);
    mb->i4x4 = !vb_get(b, 145);
    uint8_t *top = d->top_modes[mb_x];
    uint8_t *left = d->left_modes;
    if (!mb->i4x4) {
        int ymode = vb_get(b, 156) ? (vb_get(b, 128) ? TM_PRED : H_PRED)
                                   : (vb_get(b, 163) ? V_PRED : DC_PRED);
        memset(mb->mode, ymode, sizeof mb->mode);
        memset(top, ymode, 4);
        memset(left, ymode, 4);
    } else {
        for (int y = 0; y < 4; y++) {
            int ymode = left[y];
            for (int x = 0; x < 4; x++) {
                const uint8_t *prob = vp8_bmode_probs[top[x]][ymode];
                ymode = !vb_get(b, prob[0])   ? B_DC_PRED
                        : !vb_get(b, prob[1]) ? B_TM_PRED
                        : !vb_get(b, prob[2]) ? B_VE_PRED
                        : !vb_get(b, prob[3])
                            ? (!vb_get(b, prob[4]) ? B_HE_PRED
                               : (!vb_get(b, prob[5]) ? B_RD_PRED : B_VR_PRED))
                            : (!vb_get(b, prob[6]) ? B_LD_PRED
                               : (!vb_get(b, prob[7]) ? B_VL_PRED
                                  : (!vb_get(b, prob[8]) ? B_HD_PRED : B_HU_PRED)));
                top[x] = (uint8_t)ymode;
                mb->mode[y * 4 + x] = (uint8_t)ymode;
            }
            left[y] = (uint8_t)ymode;
        }
    }
    mb->uvmode = (uint8_t)(!vb_get(b, 142) ? DC_PRED
                         : !vb_get(b, 114) ? V_PRED
                         : vb_get(b, 183) ? TM_PRED : H_PRED);
}

/* magnitudes above one */
static int get_large(vbool *b, const uint8_t *p)
{
    int v;
    if (!vb_get(b, p[3])) {
        if (!vb_get(b, p[4])) {
            v = 2;
        } else {
            v = 3 + vb_get(b, p[5]);
        }
    } else if (!vb_get(b, p[6])) {
        if (!vb_get(b, p[7])) {
            v = 5 + vb_get(b, 159);
        } else {
            v = 7 + 2 * vb_get(b, 165);
            v += vb_get(b, 145);
        }
    } else {
        int bit1 = vb_get(b, p[8]);
        int bit0 = vb_get(b, p[9 + bit1]);
        int cat = 2 * bit1 + bit0;
        const uint8_t *tab = vp8_cat3456[cat];
        v = 0;
        while (*tab)
            v = v + v + vb_get(b, *tab++);
        v += 3 + (8 << cat);
    }
    return v;
}

/* One block of coefficients. `first` is 1 when the DC coefficient lives
 * in the luma DC block (16x16 prediction) and 0 otherwise. Returns the
 * position just past the last nonzero coefficient, or `first`. */
static int get_coeffs(const vp8_dec *d, vbool *b, int type, int ctx,
                      const int16_t *dq, int first, int16_t *out)
{
    const uint8_t *p = d->probs[type][vp8_bands[first]][ctx];
    for (int n = first; n < 16; n++) {
        if (!vb_get(b, p[0]))
            return n;
        while (!vb_get(b, p[1])) {
            p = d->probs[type][vp8_bands[++n]][0];
            if (n == 16)
                return 16;
        }
        const uint8_t *next = d->probs[type][vp8_bands[n + 1]][0];
        int v;
        if (!vb_get(b, p[2])) {
            v = 1;
            p = next + 11;
        } else {
            v = get_large(b, p);
            p = next + 22;
        }
        out[vp8_zigzag[n]] = (int16_t)(vb_signed(b, (unsigned)v) * dq[n > 0]);
    }
    return 16;
}

/* The coefficients of one macroblock; false when its partition ends. */
static bool parse_residuals(vp8_dec *d, int mb_x, vp8_mb *mb, vbool *b)
{
    memset(mb->coeff, 0, sizeof mb->coeff);
    memset(mb->kind, 0, sizeof mb->kind);
    int seg = mb->segment;
    mb->nonzero = false;
    if (mb->skip) {
        d->nz_dc_left = false;
        d->nz_dc_top[mb_x] = false;
        memset(d->nz_y_left, 0, sizeof d->nz_y_left);
        memset(d->nz_y_top[mb_x], 0, sizeof d->nz_y_top[mb_x]);
        memset(d->nz_uv_left, 0, sizeof d->nz_uv_left);
        memset(d->nz_uv_top[mb_x], 0, sizeof d->nz_uv_top[mb_x]);
        return !b->eof;
    }
    int first = 1, type = 0;
    if (!mb->i4x4) {
        int16_t dc[16];
        memset(dc, 0, sizeof dc);
        int nz = get_coeffs(d, b, 1, d->nz_dc_left + d->nz_dc_top[mb_x], d->y2_mat[seg], 0, dc);
        d->nz_dc_left = d->nz_dc_top[mb_x] = nz > 0;
        /* the Walsh-Hadamard transform of the DC block gives the DC of
         * every 4x4 block */
        int tmp[16];
        for (int i = 0; i < 4; i++) {
            int a0 = dc[i] + dc[12 + i];
            int a1 = dc[4 + i] + dc[8 + i];
            int a2 = dc[4 + i] - dc[8 + i];
            int a3 = dc[i] - dc[12 + i];
            tmp[i] = a0 + a1;
            tmp[8 + i] = a0 - a1;
            tmp[4 + i] = a3 + a2;
            tmp[12 + i] = a3 - a2;
        }
        int dc0 = (dc[0] + 3) >> 3;
        for (int i = 0; i < 4; i++) {
            int rd = tmp[i * 4] + 3;
            int a0 = rd + tmp[3 + i * 4];
            int a1 = tmp[1 + i * 4] + tmp[2 + i * 4];
            int a2 = tmp[1 + i * 4] - tmp[2 + i * 4];
            int a3 = rd - tmp[3 + i * 4];
            mb->coeff[i * 4 + 0][0] = (int16_t)(nz > 1 ? (a0 + a1) >> 3 : dc0);
            mb->coeff[i * 4 + 1][0] = (int16_t)(nz > 1 ? (a3 + a2) >> 3 : dc0);
            mb->coeff[i * 4 + 2][0] = (int16_t)(nz > 1 ? (a0 - a1) >> 3 : dc0);
            mb->coeff[i * 4 + 3][0] = (int16_t)(nz > 1 ? (a3 - a2) >> 3 : dc0);
        }
        first = 1;
        type = 0;
    } else {
        first = 0;
        type = 3;
    }
    for (int y = 0; y < 4; y++) {
        bool l = d->nz_y_left[y];
        for (int x = 0; x < 4; x++) {
            bool t = d->nz_y_top[mb_x][x];
            int n = y * 4 + x;
            int nz = get_coeffs(d, b, type, l + t, d->y1_mat[seg], first, mb->coeff[n]);
            l = nz > first;
            d->nz_y_top[mb_x][x] = l;
            mb->kind[n] = (uint8_t)(nz > 1 ? 2 : mb->coeff[n][0] ? 1 : 0);
        }
        d->nz_y_left[y] = l;
    }
    for (int ch = 0; ch < 2; ch++) {
        for (int y = 0; y < 2; y++) {
            bool l = d->nz_uv_left[ch][y];
            for (int x = 0; x < 2; x++) {
                bool t = d->nz_uv_top[mb_x][ch][x];
                int n = 16 + ch * 4 + y * 2 + x;
                int nz = get_coeffs(d, b, 2, l + t, d->uv_mat[seg], 0, mb->coeff[n]);
                l = nz > 0;
                d->nz_uv_top[mb_x][ch][x] = l;
                mb->kind[n] = (uint8_t)(nz > 1 ? 2 : mb->coeff[n][0] ? 1 : 0);
            }
            d->nz_uv_left[ch][y] = l;
        }
    }
    for (int n = 0; n < 24; n++)
        mb->nonzero = mb->nonzero || mb->kind[n] != 0;
    return !b->eof;
}

/* --------------------------------------------------------- prediction */

static uint8_t clip8(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void put_rect(uint8_t *dst, int stride, int size, uint8_t v)
{
    for (int j = 0; j < size; j++)
        memset(dst + j * stride, v, (size_t)size);
}

/* The 16x16 luma or 8x8 chroma predictors. `top` is the row above the
 * block with the top-left sample at [0] (127 where there is no row
 * above); the left column is dst[-1] (129 where there is none). Only the
 * DC mode treats a missing side differently from a border. */
static void predict_big(int mode, uint8_t *dst, int stride, int size,
                        const uint8_t *top, bool has_left, bool has_top)
{
    switch (mode) {
    case DC_PRED: {
        int sum = 0, sides = 0;
        if (has_top) {
            for (int i = 0; i < size; i++)
                sum += top[1 + i];
            sides++;
        }
        if (has_left) {
            for (int j = 0; j < size; j++)
                sum += dst[-1 + j * stride];
            sides++;
        }
        int v;
        if (sides == 2)
            v = (sum + size) >> (size == 16 ? 5 : 4);
        else if (sides == 1)
            v = (sum + (size >> 1)) >> (size == 16 ? 4 : 3);
        else
            v = 128;
        put_rect(dst, stride, size, (uint8_t)v);
        break;
    }
    case TM_PRED:
        for (int j = 0; j < size; j++) {
            int left = dst[-1] - top[0];
            for (int i = 0; i < size; i++)
                dst[i] = clip8(top[1 + i] + left);
            dst += stride;
        }
        break;
    case V_PRED:
        for (int j = 0; j < size; j++)
            memcpy(dst + j * stride, top + 1, (size_t)size);
        break;
    default: /* H_PRED */
        for (int j = 0; j < size; j++)
            memset(dst + j * stride, dst[-1 + j * stride], (size_t)size);
        break;
    }
}

#define AVG2(a, b) (((a) + (b) + 1) >> 1)
#define AVG3(a, b, c) (((a) + 2 * (b) + (c) + 2) >> 2)

/* A 4x4 predictor. `top` is the row above the block with the top-left
 * sample at [0] and the four samples right of the block at [5..8]; the
 * left column is dst[-1] and the top-left corner dst[-1 - stride]. P(x, y)
 * names the sample at column x and row y of the block. */
static void predict4(int mode, uint8_t *dst, int stride, const uint8_t *top)
{
    const int A = top[1], B = top[2], C = top[3], D = top[4];
    const int E = top[5], F = top[6], G = top[7], H = top[8];
    const int I = dst[-1], J = dst[-1 + stride], K = dst[-1 + 2 * stride], L = dst[-1 + 3 * stride];
    const int X = top[0];
#define P(x, y) dst[(x) + (y) * stride]
    switch (mode) {
    case B_DC_PRED: {
        int dc = 4 + A + B + C + D + I + J + K + L;
        put_rect(dst, stride, 4, (uint8_t)(dc >> 3));
        break;
    }
    case B_TM_PRED:
        for (int y = 0; y < 4; y++) {
            int left = dst[-1 + y * stride] - X;
            P(0, y) = clip8(A + left);
            P(1, y) = clip8(B + left);
            P(2, y) = clip8(C + left);
            P(3, y) = clip8(D + left);
        }
        break;
    case B_VE_PRED: {
        uint8_t vals[4];
        vals[0] = (uint8_t)AVG3(X, A, B);
        vals[1] = (uint8_t)AVG3(A, B, C);
        vals[2] = (uint8_t)AVG3(B, C, D);
        vals[3] = (uint8_t)AVG3(C, D, E);
        for (int y = 0; y < 4; y++)
            memcpy(dst + y * stride, vals, 4);
        break;
    }
    case B_HE_PRED:
        memset(dst, (int)(uint8_t)AVG3(X, I, J), 4);
        memset(dst + stride, (int)(uint8_t)AVG3(I, J, K), 4);
        memset(dst + 2 * stride, (int)(uint8_t)AVG3(J, K, L), 4);
        memset(dst + 3 * stride, (int)(uint8_t)AVG3(K, L, L), 4);
        break;
    case B_RD_PRED: /* down-right */
        P(0, 3) = (uint8_t)AVG3(J, K, L);
        P(1, 3) = P(0, 2) = (uint8_t)AVG3(I, J, K);
        P(2, 3) = P(1, 2) = P(0, 1) = (uint8_t)AVG3(X, I, J);
        P(3, 3) = P(2, 2) = P(1, 1) = P(0, 0) = (uint8_t)AVG3(A, X, I);
        P(3, 2) = P(2, 1) = P(1, 0) = (uint8_t)AVG3(B, A, X);
        P(3, 1) = P(2, 0) = (uint8_t)AVG3(C, B, A);
        P(3, 0) = (uint8_t)AVG3(D, C, B);
        break;
    case B_VR_PRED: /* vertical-right */
        P(0, 0) = P(1, 2) = (uint8_t)AVG2(X, A);
        P(1, 0) = P(2, 2) = (uint8_t)AVG2(A, B);
        P(2, 0) = P(3, 2) = (uint8_t)AVG2(B, C);
        P(3, 0) = (uint8_t)AVG2(C, D);
        P(0, 3) = (uint8_t)AVG3(K, J, I);
        P(0, 2) = (uint8_t)AVG3(J, I, X);
        P(0, 1) = P(1, 3) = (uint8_t)AVG3(I, X, A);
        P(1, 1) = P(2, 3) = (uint8_t)AVG3(X, A, B);
        P(2, 1) = P(3, 3) = (uint8_t)AVG3(A, B, C);
        P(3, 1) = (uint8_t)AVG3(B, C, D);
        break;
    case B_LD_PRED: /* down-left */
        P(0, 0) = (uint8_t)AVG3(A, B, C);
        P(1, 0) = P(0, 1) = (uint8_t)AVG3(B, C, D);
        P(2, 0) = P(1, 1) = P(0, 2) = (uint8_t)AVG3(C, D, E);
        P(3, 0) = P(2, 1) = P(1, 2) = P(0, 3) = (uint8_t)AVG3(D, E, F);
        P(3, 1) = P(2, 2) = P(1, 3) = (uint8_t)AVG3(E, F, G);
        P(3, 2) = P(2, 3) = (uint8_t)AVG3(F, G, H);
        P(3, 3) = (uint8_t)AVG3(G, H, H);
        break;
    case B_VL_PRED: /* vertical-left */
        P(0, 0) = (uint8_t)AVG2(A, B);
        P(1, 0) = P(0, 2) = (uint8_t)AVG2(B, C);
        P(2, 0) = P(1, 2) = (uint8_t)AVG2(C, D);
        P(3, 0) = P(2, 2) = (uint8_t)AVG2(D, E);
        P(0, 1) = (uint8_t)AVG3(A, B, C);
        P(1, 1) = P(0, 3) = (uint8_t)AVG3(B, C, D);
        P(2, 1) = P(1, 3) = (uint8_t)AVG3(C, D, E);
        P(3, 1) = P(2, 3) = (uint8_t)AVG3(D, E, F);
        P(3, 2) = (uint8_t)AVG3(E, F, G);
        P(3, 3) = (uint8_t)AVG3(F, G, H);
        break;
    case B_HD_PRED: /* horizontal-down */
        P(0, 0) = P(2, 1) = (uint8_t)AVG2(I, X);
        P(0, 1) = P(2, 2) = (uint8_t)AVG2(J, I);
        P(0, 2) = P(2, 3) = (uint8_t)AVG2(K, J);
        P(0, 3) = (uint8_t)AVG2(L, K);
        P(3, 0) = (uint8_t)AVG3(A, B, C);
        P(2, 0) = (uint8_t)AVG3(X, A, B);
        P(1, 0) = P(3, 1) = (uint8_t)AVG3(I, X, A);
        P(1, 1) = P(3, 2) = (uint8_t)AVG3(J, I, X);
        P(1, 2) = P(3, 3) = (uint8_t)AVG3(K, J, I);
        P(1, 3) = (uint8_t)AVG3(L, K, J);
        break;
    default: /* B_HU_PRED: horizontal-up */
        P(0, 0) = (uint8_t)AVG2(I, J);
        P(2, 0) = P(0, 1) = (uint8_t)AVG2(J, K);
        P(2, 1) = P(0, 2) = (uint8_t)AVG2(K, L);
        P(1, 0) = (uint8_t)AVG3(I, J, K);
        P(3, 0) = P(1, 1) = (uint8_t)AVG3(J, K, L);
        P(3, 1) = P(1, 2) = (uint8_t)AVG3(K, L, L);
        P(3, 2) = P(2, 2) = P(0, 3) = P(1, 3) = P(2, 3) = P(3, 3) = (uint8_t)L;
        break;
    }
#undef P
}

/* ---------------------------------------------------------- transforms */

/* cos(pi/8) * sqrt(2) and (cos(pi/8) - sin(pi/8)) * sqrt(2) in 16.16 */
#define MUL1(a) ((int)(((int64_t)(a) * 20091 >> 16) + (a)))
#define MUL2(a) ((int)((int64_t)(a) * 35468 >> 16))

/* The inverse 4x4 DCT added to a predicted block. */
static void transform_add(const int16_t *in, uint8_t *dst, int stride)
{
    int c[16];
    for (int i = 0; i < 4; i++) {
        int a = in[i] + in[8 + i];
        int b = in[i] - in[8 + i];
        int m1 = MUL2(in[4 + i]) - MUL1(in[12 + i]);
        int m2 = MUL1(in[4 + i]) + MUL2(in[12 + i]);
        /* column i, rows 0..3 */
        c[4 * i + 0] = a + m2;
        c[4 * i + 1] = b + m1;
        c[4 * i + 2] = b - m1;
        c[4 * i + 3] = a - m2;
    }
    for (int i = 0; i < 4; i++) {
        int dc = c[i] + 4;
        int a = dc + c[8 + i];
        int b = dc - c[8 + i];
        int m1 = MUL2(c[4 + i]) - MUL1(c[12 + i]);
        int m2 = MUL1(c[4 + i]) + MUL2(c[12 + i]);
        dst[0] = clip8(dst[0] + ((a + m2) >> 3));
        dst[1] = clip8(dst[1] + ((b + m1) >> 3));
        dst[2] = clip8(dst[2] + ((b - m1) >> 3));
        dst[3] = clip8(dst[3] + ((a - m2) >> 3));
        dst += stride;
    }
}

static void add_residual(const vp8_mb *mb, int n, uint8_t *dst, int stride)
{
    if (mb->kind[n] == 2) {
        transform_add(mb->coeff[n], dst, stride);
    } else if (mb->kind[n] == 1) {
        int add = (mb->coeff[n][0] + 4) >> 3;
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++)
                dst[i + j * stride] = clip8(dst[i + j * stride] + add);
    }
}

/* -------------------------------------------------------- reconstruction */

static uint8_t *plane_row(const vp8_dec *d, int mb_y)
{
    return d->y + (size_t)mb_y * 16 * d->ys;
}

static void reconstruct_mb(vp8_dec *d, int mb_x, int mb_y, const vp8_mb *mb)
{
    const int ys = d->ys, uvs = d->uvs;
    uint8_t *y = plane_row(d, mb_y) + mb_x * 16;
    uint8_t *u = d->u + (size_t)mb_y * 8 * uvs + mb_x * 8;
    uint8_t *v = d->v + (size_t)mb_y * 8 * uvs + mb_x * 8;
    bool first_row = mb_y == 0, first_col = mb_x == 0;

    /* the row above: the top-left sample, sixteen samples and four more
     * to the right (the above-right of the 4x4 blocks in the last column) */
    uint8_t above[21];
    const uint8_t *ty = d->top_y[!d->top_cur] + 1 + mb_x * 16;
    above[0] = first_row ? 127 : first_col ? 129 : ty[-1];
    if (first_row) {
        memset(above + 1, 127, 20);
    } else {
        memcpy(above + 1, ty, 16);
        if (mb_x == d->mb_w - 1)
            memset(above + 17, above[16], 4);
        else
            memcpy(above + 17, ty + 16, 4);
    }

    if (mb->i4x4) {
        /* the above-right samples are also the "above" of the lower
         * 4x4 rows in the last column */
        for (int k = 3; k <= 11; k += 4)
            memcpy(y + k * ys + 16, above + 17, 4);
        for (int n = 0; n < 16; n++) {
            int sx = n & 3, sy = n >> 2;
            uint8_t *dst = y + sx * 4 + sy * 4 * ys;
            predict4(mb->mode[n], dst, ys, sy == 0 ? above + sx * 4 : dst - ys - 1);
            add_residual(mb, n, dst, ys);
        }
    } else {
        predict_big(mb->mode[0], y, ys, 16, above, !first_col, !first_row);
        for (int n = 0; n < 16; n++)
            add_residual(mb, n, y + (n & 3) * 4 + (n >> 2) * 4 * ys, ys);
    }

    uint8_t above_u[9], above_v[9];
    const uint8_t *tu = d->top_u[!d->top_cur] + 1 + mb_x * 8, *tv = d->top_v[!d->top_cur] + 1 + mb_x * 8;
    above_u[0] = first_row ? 127 : first_col ? 129 : tu[-1];
    above_v[0] = first_row ? 127 : first_col ? 129 : tv[-1];
    if (first_row) {
        memset(above_u + 1, 127, 8);
        memset(above_v + 1, 127, 8);
    } else {
        memcpy(above_u + 1, tu, 8);
        memcpy(above_v + 1, tv, 8);
    }
    predict_big(mb->uvmode, u, uvs, 8, above_u, !first_col, !first_row);
    predict_big(mb->uvmode, v, uvs, 8, above_v, !first_col, !first_row);
    for (int k = 0; k < 4; k++) {
        add_residual(mb, 16 + k, u + (k & 1) * 4 + (k >> 1) * 4 * uvs, uvs);
        add_residual(mb, 20 + k, v + (k & 1) * 4 + (k >> 1) * 4 * uvs, uvs);
    }

    /* keep the last row unfiltered for the macroblock row below */
    memcpy(d->top_y[d->top_cur] + 1 + mb_x * 16, y + 15 * ys, 16);
    memcpy(d->top_u[d->top_cur] + 1 + mb_x * 8, u + 7 * uvs, 8);
    memcpy(d->top_v[d->top_cur] + 1 + mb_x * 8, v + 7 * uvs, 8);
}

/* ---------------------------------------------------------- loop filter */

static int sclip1(int v)
{
    return v < -128 ? -128 : v > 127 ? 127 : v;
}

static int sclip2(int v)
{
    return v < -16 ? -16 : v > 15 ? 15 : v;
}

static int iabs(int v)
{
    return v < 0 ? -v : v;
}

/* p points at q0; the p side is before it in steps of `step` */
static void filter2(uint8_t *p, int step)
{
    int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    int a = 3 * (q0 - p0) + sclip1(p1 - q1);
    int a1 = sclip2((a + 4) >> 3);
    int a2 = sclip2((a + 3) >> 3);
    p[-step] = clip8(p0 + a2);
    p[0] = clip8(q0 - a1);
}

static void filter4(uint8_t *p, int step)
{
    int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
    int a = 3 * (q0 - p0);
    int a1 = sclip2((a + 4) >> 3);
    int a2 = sclip2((a + 3) >> 3);
    int a3 = (a1 + 1) >> 1;
    p[-2 * step] = clip8(p1 + a3);
    p[-step] = clip8(p0 + a2);
    p[0] = clip8(q0 - a1);
    p[step] = clip8(q1 - a3);
}

static void filter6(uint8_t *p, int step)
{
    int p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
    int q0 = p[0], q1 = p[step], q2 = p[2 * step];
    int a = sclip1(3 * (q0 - p0) + sclip1(p1 - q1));
    int a1 = (27 * a + 63) >> 7;
    int a2 = (18 * a + 63) >> 7;
    int a3 = (9 * a + 63) >> 7;
    p[-3 * step] = clip8(p2 + a3);
    p[-2 * step] = clip8(p1 + a2);
    p[-step] = clip8(p0 + a1);
    p[0] = clip8(q0 - a1);
    p[step] = clip8(q1 - a2);
    p[2 * step] = clip8(q2 - a3);
}

static bool high_variance(const uint8_t *p, int step, int thresh)
{
    return iabs(p[-2 * step] - p[-step]) > thresh || iabs(p[step] - p[0]) > thresh;
}

static bool needs_filter(const uint8_t *p, int step, int t)
{
    return 4 * iabs(p[-step] - p[0]) + iabs(p[-2 * step] - p[step]) <= t;
}

static bool needs_filter2(const uint8_t *p, int step, int t, int it)
{
    if (4 * iabs(p[-step] - p[0]) + iabs(p[-2 * step] - p[step]) > t)
        return false;
    return iabs(p[-4 * step] - p[-3 * step]) <= it && iabs(p[-3 * step] - p[-2 * step]) <= it &&
           iabs(p[-2 * step] - p[-step]) <= it && iabs(p[3 * step] - p[2 * step]) <= it &&
           iabs(p[2 * step] - p[step]) <= it && iabs(p[step] - p[0]) <= it;
}

/* `size` edges along vstride; `deep` picks the six-tap variant */
static void filter_edges(uint8_t *p, int hstep, int vstep, int size, int thresh,
                         int ithresh, int hev_thresh, bool deep)
{
    int t = 2 * thresh + 1;
    while (size-- > 0) {
        if (needs_filter2(p, hstep, t, ithresh)) {
            if (high_variance(p, hstep, hev_thresh))
                filter2(p, hstep);
            else if (deep)
                filter6(p, hstep);
            else
                filter4(p, hstep);
        }
        p += vstep;
    }
}

static void simple_edges(uint8_t *p, int hstep, int vstep, int size, int thresh)
{
    int t = 2 * thresh + 1;
    while (size-- > 0) {
        if (needs_filter(p, hstep, t))
            filter2(p, hstep);
        p += vstep;
    }
}

static void filter_mb(vp8_dec *d, int mb_x, int mb_y, const vp8_finfo *f)
{
    if (f->limit == 0)
        return;
    const int ys = d->ys, uvs = d->uvs;
    uint8_t *y = plane_row(d, mb_y) + mb_x * 16;
    uint8_t *u = d->u + (size_t)mb_y * 8 * uvs + mb_x * 8;
    uint8_t *v = d->v + (size_t)mb_y * 8 * uvs + mb_x * 8;
    int limit = f->limit, ilevel = f->ilevel, hev = f->hev;
    if (d->filter_type == 1) {
        if (mb_x > 0)
            simple_edges(y, 1, ys, 16, limit + 4);
        if (f->inner)
            for (int k = 4; k < 16; k += 4)
                simple_edges(y + k, 1, ys, 16, limit);
        if (mb_y > 0)
            simple_edges(y, ys, 1, 16, limit + 4);
        if (f->inner)
            for (int k = 4; k < 16; k += 4)
                simple_edges(y + k * ys, ys, 1, 16, limit);
        return;
    }
    if (mb_x > 0) {
        filter_edges(y, 1, ys, 16, limit + 4, ilevel, hev, true);
        filter_edges(u, 1, uvs, 8, limit + 4, ilevel, hev, true);
        filter_edges(v, 1, uvs, 8, limit + 4, ilevel, hev, true);
    }
    if (f->inner) {
        for (int k = 4; k < 16; k += 4)
            filter_edges(y + k, 1, ys, 16, limit, ilevel, hev, false);
        for (int k = 4; k < 8; k += 4) {
            filter_edges(u + k, 1, uvs, 8, limit, ilevel, hev, false);
            filter_edges(v + k, 1, uvs, 8, limit, ilevel, hev, false);
        }
    }
    if (mb_y > 0) {
        filter_edges(y, ys, 1, 16, limit + 4, ilevel, hev, true);
        filter_edges(u, uvs, 1, 8, limit + 4, ilevel, hev, true);
        filter_edges(v, uvs, 1, 8, limit + 4, ilevel, hev, true);
    }
    if (f->inner) {
        for (int k = 4; k < 16; k += 4)
            filter_edges(y + k * ys, ys, 1, 16, limit, ilevel, hev, false);
        for (int k = 4; k < 8; k += 4) {
            filter_edges(u + k * uvs, uvs, 1, 8, limit, ilevel, hev, false);
            filter_edges(v + k * uvs, uvs, 1, 8, limit, ilevel, hev, false);
        }
    }
}

/* -------------------------------------------------------- colour output */

/* libwebp's chroma upsampling and colour conversion, so that the pixels
 * match other WebP software. */
static int mult_hi(int v, int coeff)
{
    return (v * coeff) >> 8;
}

static int clip_yuv(int v)
{
    if ((v & ~16383) == 0)
        return v >> 6;
    return v < 0 ? 0 : 255;
}

static uint32_t yuv_to_pixel(int y, int u, int v, int a)
{
    int r = clip_yuv(mult_hi(y, 19077) + mult_hi(v, 26149) - 14234);
    int g = clip_yuv(mult_hi(y, 19077) - mult_hi(u, 6419) - mult_hi(v, 13320) + 8708);
    int b = clip_yuv(mult_hi(y, 19077) + mult_hi(u, 33050) - 17685);
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* One pair of luma rows with the chroma rows above (au, av) and on
 * (bu, bv) the pair. bot_dst is NULL for a single row, which then uses
 * its own chroma row twice. */
static void upsample_pair(const uint8_t *y_top, const uint8_t *y_bot,
                          const uint8_t *au, const uint8_t *av,
                          const uint8_t *bu, const uint8_t *bv, int len,
                          const uint8_t *alpha_top, const uint8_t *alpha_bot,
                          uint32_t *top_dst, uint32_t *bot_dst)
{
    int last_pair = (len - 1) >> 1;
    int tl_u = au[0], tl_v = av[0], l_u = bu[0], l_v = bv[0];
    {
        int u = (3 * tl_u + l_u + 2) >> 2;
        int vv = (3 * tl_v + l_v + 2) >> 2;
        top_dst[0] = yuv_to_pixel(y_top[0], u, vv, alpha_top ? alpha_top[0] : 255);
        if (bot_dst) {
            u = (3 * l_u + tl_u + 2) >> 2;
            vv = (3 * l_v + tl_v + 2) >> 2;
            bot_dst[0] = yuv_to_pixel(y_bot[0], u, vv, alpha_bot ? alpha_bot[0] : 255);
        }
    }
    for (int x = 1; x <= last_pair; x++) {
        int t_u = au[x], t_v = av[x], c_u = bu[x], c_v = bv[x];
        int avg_u = tl_u + t_u + l_u + c_u + 8;
        int avg_v = tl_v + t_v + l_v + c_v + 8;
        int diag12_u = (avg_u + 2 * (t_u + l_u)) >> 3;
        int diag03_u = (avg_u + 2 * (tl_u + c_u)) >> 3;
        int diag12_v = (avg_v + 2 * (t_v + l_v)) >> 3;
        int diag03_v = (avg_v + 2 * (tl_v + c_v)) >> 3;
        int u0 = (diag12_u + tl_u) >> 1, u1 = (diag03_u + t_u) >> 1;
        int v0 = (diag12_v + tl_v) >> 1, v1 = (diag03_v + t_v) >> 1;
        top_dst[2 * x - 1] = yuv_to_pixel(y_top[2 * x - 1], u0, v0, alpha_top ? alpha_top[2 * x - 1] : 255);
        top_dst[2 * x] = yuv_to_pixel(y_top[2 * x], u1, v1, alpha_top ? alpha_top[2 * x] : 255);
        if (bot_dst) {
            u0 = (diag03_u + l_u) >> 1;
            u1 = (diag12_u + c_u) >> 1;
            v0 = (diag03_v + l_v) >> 1;
            v1 = (diag12_v + c_v) >> 1;
            bot_dst[2 * x - 1] = yuv_to_pixel(y_bot[2 * x - 1], u0, v0, alpha_bot ? alpha_bot[2 * x - 1] : 255);
            bot_dst[2 * x] = yuv_to_pixel(y_bot[2 * x], u1, v1, alpha_bot ? alpha_bot[2 * x] : 255);
        }
        tl_u = t_u;
        tl_v = t_v;
        l_u = c_u;
        l_v = c_v;
    }
    if (!(len & 1)) {
        int u = (3 * tl_u + l_u + 2) >> 2;
        int vv = (3 * tl_v + l_v + 2) >> 2;
        top_dst[len - 1] = yuv_to_pixel(y_top[len - 1], u, vv, alpha_top ? alpha_top[len - 1] : 255);
        if (bot_dst) {
            u = (3 * l_u + tl_u + 2) >> 2;
            vv = (3 * l_v + tl_v + 2) >> 2;
            bot_dst[len - 1] = yuv_to_pixel(y_bot[len - 1], u, vv, alpha_bot ? alpha_bot[len - 1] : 255);
        }
    }
}

bool fdk__y420_to_argb(const fdk_vp8_frame *f, const uint8_t *alpha, uint32_t *pixels)
{
    int w = f->w, h = f->h;
    for (int y = 0; y < h; y++) {
        const uint8_t *yr = f->y + (size_t)y * f->ystride;
        const uint8_t *a = alpha ? alpha + (size_t)y * w : NULL;
        uint32_t *out = pixels + (size_t)y * w;
        if (y == 0 || (y == h - 1 && !(h & 1))) {
            /* a row of its own: the first, or the last of an even height */
            const uint8_t *cu = f->u + (size_t)(y >> 1) * f->uvstride;
            const uint8_t *cv = f->v + (size_t)(y >> 1) * f->uvstride;
            upsample_pair(yr, NULL, cu, cv, cu, cv, w, a, NULL, out, NULL);
        } else if (y & 1) {
            const uint8_t *au = f->u + (size_t)(y >> 1) * f->uvstride;
            const uint8_t *av = f->v + (size_t)(y >> 1) * f->uvstride;
            const uint8_t *bu = au + f->uvstride;
            const uint8_t *bv = av + f->uvstride;
            upsample_pair(yr, yr + f->ystride, au, av, bu, bv, w, a, a ? a + w : NULL,
                          out, out + w);
            y++;
        }
    }
    return true;
}

void fdk__vp8_frame_free(fdk_vp8_frame *f)
{
    /* the planes were allocated one row and one column before the first
     * sample (the border) */
    free(f->y ? f->y - f->ystride - 1 : NULL);
    free(f->u ? f->u - f->uvstride - 1 : NULL);
    free(f->v ? f->v - f->uvstride - 1 : NULL);
    f->y = f->u = f->v = NULL;
}

/* --------------------------------------------------------------- driver */

static void dec_free(vp8_dec *d)
{
    free(d->mem_y);
    free(d->mem_u);
    free(d->mem_v);
    for (int i = 0; i < 2; i++) {
        free(d->top_y[i]);
        free(d->top_u[i]);
        free(d->top_v[i]);
    }
    free(d->finfo);
    free(d->nz_dc_top);
    free(d->nz_y_top);
    free(d->nz_uv_top);
    free(d->top_modes);
}

static bool dec_init_planes(vp8_dec *d)
{
    size_t ys = (size_t)d->mb_w * 16 + 9, uvs = (size_t)d->mb_w * 8 + 5;
    size_t yrows = (size_t)d->mb_h * 16 + 1, uvrows = (size_t)d->mb_h * 8 + 1;
    d->mem_y = malloc(ys * yrows);
    d->mem_u = malloc(uvs * uvrows);
    d->mem_v = malloc(uvs * uvrows);
    d->y = d->mem_y;
    d->u = d->mem_u;
    d->v = d->mem_v;
    for (int i = 0; i < 2; i++) {
        d->top_y[i] = malloc((size_t)d->mb_w * 16 + 5);
        d->top_u[i] = malloc((size_t)d->mb_w * 8 + 1);
        d->top_v[i] = malloc((size_t)d->mb_w * 8 + 1);
    }
    d->finfo = calloc((size_t)d->mb_w, sizeof *d->finfo);
    d->nz_dc_top = calloc((size_t)d->mb_w, sizeof *d->nz_dc_top);
    d->nz_y_top = calloc((size_t)d->mb_w, sizeof *d->nz_y_top);
    d->nz_uv_top = calloc((size_t)d->mb_w, sizeof *d->nz_uv_top);
    d->top_modes = calloc((size_t)d->mb_w, sizeof *d->top_modes);
    if (!d->y || !d->u || !d->v || !d->finfo || !d->nz_dc_top || !d->nz_y_top ||
        !d->nz_uv_top || !d->top_modes)
        return false;
    for (int i = 0; i < 2; i++)
        if (!d->top_y[i] || !d->top_u[i] || !d->top_v[i])
            return false;
    d->ys = (int)ys;
    d->uvs = (int)uvs;
    /* the borders: 127 above, 129 on the left, 127 in the corner */
    memset(d->y, 127, ys);
    memset(d->u, 127, uvs);
    memset(d->v, 127, uvs);
    for (size_t r = 1; r < yrows; r++)
        d->y[r * ys] = 129;
    for (size_t r = 1; r < uvrows; r++) {
        d->u[r * uvs] = 129;
        d->v[r * uvs] = 129;
    }
    /* shift the plane pointers onto the first macroblock */
    d->y += ys + 1;
    d->u += uvs + 1;
    d->v += uvs + 1;
    return true;
}

bool fdk__vp8_decode(const uint8_t *p, size_t n, fdk_vp8_frame *out)
{
    memset(out, 0, sizeof *out);
    if (n < 10)
        return fail("truncated lossy frame");
    uint32_t tag = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    if (tag & 1)
        return fail("not a key frame");
    if (((tag >> 1) & 7) > 3)
        return fail("unknown VP8 profile");
    if (!((tag >> 4) & 1))
        return fail("invisible frame");
    if (p[3] != 0x9d || p[4] != 0x01 || p[5] != 0x2a)
        return fail("bad frame signature");
    int w = (p[6] | p[7] << 8) & 0x3fff;
    int h = (p[8] | p[9] << 8) & 0x3fff;
    if (w == 0 || h == 0)
        return fail("empty picture");
    if ((uint64_t)w * h > VP8_MAX_PIXELS)
        return fail("picture too large");
    size_t part0 = tag >> 5;
    if (part0 > n - 10)
        return fail("bad first partition length");

    vp8_dec *d = calloc(1, sizeof *d);
    vp8_mb *row = NULL;
    if (!d)
        return fail("out of memory");
    bool ok = false;
    d->w = w;
    d->h = h;
    d->mb_w = (w + 15) >> 4;
    d->mb_h = (h + 15) >> 4;
    d->absolute_delta = true;
    if (!vb_init(&d->mode_br, p + 10, part0)) {
        fail("bad first partition");
        goto done;
    }
    {
        vbool *b = &d->mode_br;
        (void)vb_get(b, 128); /* colour space */
        (void)vb_get(b, 128); /* clamping type */
        if (!parse_segment_header(d)) {
            fail("truncated first partition");
            goto done;
        }
        if (!parse_filter_header(d)) {
            fail("truncated first partition");
            goto done;
        }
        d->parts_minus_one = (1 << (int)vb_bits(b, 2)) - 1;
        /* the token partitions: their sizes lead the area after the first */
        const uint8_t *tp = p + 10 + part0;
        size_t left = n - 10 - part0;
        if (left < (size_t)3 * d->parts_minus_one) {
            fail("truncated token partitions");
            goto done;
        }
        const uint8_t *part = tp + (size_t)3 * d->parts_minus_one;
        left -= (size_t)3 * d->parts_minus_one;
        for (int i = 0; i < d->parts_minus_one; i++) {
            size_t size = (size_t)tp[0] | (size_t)tp[1] << 8 | (size_t)tp[2] << 16;
            if (size > left)
                size = left;
            if (!vb_init(&d->token_br[i], part, size)) {
                fail("bad token partition");
                goto done;
            }
            part += size;
            left -= size;
            tp += 3;
        }
        if (!vb_init(&d->token_br[d->parts_minus_one], part, left)) {
            fail("bad token partition");
            goto done;
        }
        parse_quant(d);
        (void)vb_get(b, 128); /* refresh of the entropy probabilities (key frames: 0) */
        parse_proba(d);
    }
    if (!dec_init_planes(d)) {
        fail("out of memory");
        goto done;
    }
    row = calloc((size_t)d->mb_w, sizeof *row);
    if (!row) {
        fail("out of memory");
        goto done;
    }
    precompute_filter_strengths(d);

    for (int mb_y = 0; mb_y < d->mb_h; mb_y++) {
        vbool *tb = &d->token_br[mb_y & d->parts_minus_one];
        d->nz_dc_left = false;
        memset(d->nz_y_left, 0, sizeof d->nz_y_left);
        memset(d->nz_uv_left, 0, sizeof d->nz_uv_left);
        memset(d->left_modes, B_DC_PRED, sizeof d->left_modes);
        /* the modes of the whole row come from the first partition, then
         * the coefficients of every macroblock from its token partition */
        for (int mb_x = 0; mb_x < d->mb_w; mb_x++)
            parse_modes(d, mb_x, &row[mb_x]);
        if (d->mode_br.eof) {
            fail("truncated first partition");
            goto done;
        }
        for (int mb_x = 0; mb_x < d->mb_w; mb_x++) {
            vp8_mb *mb = &row[mb_x];
            if (!parse_residuals(d, mb_x, mb, tb)) {
                fail("truncated token partition");
                goto done;
            }
            d->finfo[mb_x] = d->fstrength[mb->segment][mb->i4x4];
            d->finfo[mb_x].inner = d->finfo[mb_x].inner || mb->nonzero;
            reconstruct_mb(d, mb_x, mb_y, mb);
        }
        for (int mb_x = 0; mb_x < d->mb_w; mb_x++)
            filter_mb(d, mb_x, mb_y, &d->finfo[mb_x]);
        d->top_cur = !d->top_cur; /* the row just reconstructed is now the one above */
    }
    out->w = w;
    out->h = h;
    out->ystride = d->ys;
    out->uvstride = d->uvs;
    out->y = d->y;
    out->u = d->u;
    out->v = d->v;
    d->y = d->u = d->v = NULL;
    d->mem_y = d->mem_u = d->mem_v = NULL; /* the frame frees them now */
    ok = true;
done:
    free(row);
    dec_free(d);
    free(d);
    return ok;
}
