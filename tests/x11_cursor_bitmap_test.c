/*
 * FDK test — verifies the X11 cursor bitmap packing on the live
 * server (test-only tool). The themed-cursor path packs 1-bit source
 * and mask planes into scanline-padded XYBitmaps; a stride mistake
 * once smeared every row over the next, the mask came out nearly
 * all-ones and real cursors rendered as a black box with the cursor
 * shape faintly inside. This drives the production packing through
 * the same XCreateImage the backend uses, puts it to a 1-bit pixmap
 * and reads it back per pixel.
 *
 * Usage: x11_cursor_bitmap_test   (needs a running X display)
 *
 * Exit 0 = every pixel round-tripped exactly.
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h> /* XDestroyImage */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

/* the production packing (src/platform_x11.c) */
void fdk__x11_pack_bitmap(uint8_t *dst, int dst_stride, int order,
                          const uint8_t *bits, int w, int h);

static int bit_at(XImage *img, int x, int y)
{
    char *row = img->data + (size_t)y * img->bytes_per_line;
    char byte = row[x / 8];
    return img->bitmap_bit_order == LSBFirst
               ? (byte >> (x % 8)) & 1
               : (byte >> (7 - (x % 8))) & 1;
}

int main(void)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "cannot open display\n");
        return 1;
    }
    int order = BitmapBitOrder(dpy);
    /* a deterministic mixed pattern (never uniform: an all-ones bug
     * must be caught) over the awkward 24px width — 3 data bytes in a
     * 4-byte scanline unit, the stride case that once broke */
    enum { W = 24, H = 24 };
    uint8_t bits[W * H];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            bits[y * W + x] = (uint8_t)((x * 7 + y * 5 + x * y) % 3 == 0);

    /* the same construction the backend uses: XCreateImage computes
     * the padded stride, the production packer fills the rows */
    XImage *img = XCreateImage(dpy, DefaultVisual(dpy, DefaultScreen(dpy)),
                               1, XYBitmap, 0, NULL, W, H, 8, 0);
    if (!img) {
        fprintf(stderr, "XCreateImage failed\n");
        XCloseDisplay(dpy);
        return 1;
    }
    img->data = calloc((size_t)img->bytes_per_line * H, 1);
    if (!img->data) {
        XDestroyImage(img);
        XCloseDisplay(dpy);
        return 1;
    }
    fdk__x11_pack_bitmap((uint8_t *)img->data, img->bytes_per_line, order,
                         bits, W, H);
    img->bitmap_bit_order = order;

    Pixmap pm = XCreatePixmap(dpy, DefaultRootWindow(dpy), W, H, 1);
    /* the stencil semantics the production code relies on */
    XGCValues gcv = { .foreground = 1, .background = 0 };
    GC gc = XCreateGC(dpy, pm, GCForeground | GCBackground, &gcv);
    XPutImage(dpy, pm, gc, img, 0, 0, 0, 0, W, H);
    XFreeGC(dpy, gc);
    XSync(dpy, False);

    XImage *back = XGetImage(dpy, pm, 0, 0, W, H, 1, XYPixmap);
    if (!back) {
        fprintf(stderr, "XGetImage failed\n");
        XFreePixmap(dpy, pm);
        XDestroyImage(img);
        XCloseDisplay(dpy);
        return 1;
    }
    int bad = 0;
    for (int y = 0; y < H && bad < 8; y++) {
        for (int x = 0; x < W; x++) {
            if (bit_at(back, x, y) != bits[y * W + x]) {
                fprintf(stderr, "pixel %d,%d: got %d want %d\n", x, y,
                        bit_at(back, x, y), bits[y * W + x]);
                bad++;
                break; /* one report per row is enough */
            }
        }
    }
    XDestroyImage(back);
    XFreePixmap(dpy, pm);
    XDestroyImage(img);
    XCloseDisplay(dpy);
    if (bad) {
        fprintf(stderr, "cursor bitmap packing MISMATCH\n");
        return 1;
    }
    printf("cursor bitmap: %dx%d round-trip exact\n", W, H);
    return 0;
}
