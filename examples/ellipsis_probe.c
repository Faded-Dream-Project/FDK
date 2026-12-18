/*
 * ellipsis_probe — the label-ellipsis regression driver.
 *
 * The old FDK_W_LABEL paint clipped text with a byte-counted loop and
 * a strcat: a window wide enough to fit 509..511 bytes of text wrote
 * 1-3 bytes past ebuf[512] (ASan: stack-buffer-overflow), and the byte
 * cut could split a multi-byte UTF-8 character in half.
 *
 * The probe renders labels whose fitted prefix passes right through
 * that zone — for an ASCII text, a 3-byte CJK text and a 4-byte emoji
 * text. The saturation width (where the painted text reaches its
 * maximum) is BINARY-SEARCHED against the real painted result (via
 * the fdk__last_ellipsis test hook in src/widget.c), so the test
 * never depends on the font or theme padding; the ~30 px below it,
 * swept at 2 px steps, walk the fit point through every byte value
 * 509..511. At every one of those widths the painted text must be a
 * whole-character byte prefix of the label followed by "...".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

/* test-only hidden symbol (src/widget.c): the last ellipsized text */
extern char fdk__last_ellipsis[520];

static int fails;

static void check(const char *name, bool ok)
{
    printf("%s: %s\n", name, ok ? "ok" : "FAIL");
    if (!ok)
        fails++;
}

/* paint one ellipsized `text` in a `width` px window and return the
 * clipped string the widget actually drew ("" when nothing was
 * clipped) */
static const char *paint_at(const char *text, int width)
{
    fdk__last_ellipsis[0] = '\0';
    fdk_window_desc d = { .width = width, .height = 64,
                          .title = "ellipsis", .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *lab = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(lab, text);
    fdk_widget_set_label_ellipsize(lab, true);
    fdk_widget_frame(win); /* one frame lays out and paints the tree */
    fdk_widget_frame(win);
    fdk_window_destroy(win);
    return fdk__last_ellipsis;
}

/* smallest window width where the whole text fits (no ellipsis at
 * all; monotone: below it the label always clips something) */
static int width_text_fits(const char *text)
{
    int lo = 64, hi = 16384;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (strlen(paint_at(text, mid)) == 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo;
}

/* smallest window width (at or below `hi`) whose painted text reaches
 * `bytes` — the painted length grows with the width and saturates */
static int width_for_painted(const char *text, int bytes, int hi)
{
    int lo = 64;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((int)strlen(paint_at(text, mid)) >= bytes)
            hi = mid;
        else
            lo = mid + 1;
    }
    return lo;
}

/* the painted text must be: a byte prefix of the label cut on whole
 * UTF-8 characters (the prefix is an exact number of complete code
 * points — no lead byte left dangling), the "..." itself, and never
 * longer than ebuf can hold (the overflow wrote past ebuf's 512
 * bytes) */
static bool clipped_ok(const char *text, const char *p)
{
    size_t plen = strlen(p);
    if (plen < 3 || strcmp(p + plen - 3, "...") != 0)
        return false;
    if (plen > 511)
        return false;
    if (strncmp(p, text, plen - 3) != 0)
        return false;
    /* every character of the prefix must be fully inside it: a cut
     * that dropped a continuation byte leaves a lead byte whose
     * sequence runs into the "..." */
    size_t pre = plen - 3, i = 0;
    while (i < pre) {
        unsigned char b = (unsigned char)p[i];
        size_t len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (i + len > pre)
            return false; /* the last code point is cut in half */
        i += len;
    }
    return i == pre;
}

static void run_case(const char *name, const char *text)
{
    /* the saturation width: the painted text approaches its maximum
     * (505 covers every case: ASCII caps at 508+3, CJK at 507+3,
     * emoji at 508+3 bytes). The old 509..511 overflow zone lies in
     * the ~30 px below it; the 2 px sweep passes the fit point
     * through every byte value in it */
    int wfit = width_text_fits(text);
    int wc = width_for_painted(text, 505, wfit - 1);
    bool ok = true;
    int checked = 0;
    for (int w = wc - 70; w <= wc + 8; w += 2) {
        if (w < 64)
            continue;
        ok = ok && clipped_ok(text, paint_at(text, w));
        checked++;
    }
    /* the everyday path: a narrow window still clips normally */
    ok = ok && clipped_ok(text, paint_at(text, 300));
    printf("  (%s: saturates at %d px, %d widths swept)\n",
           name, wc, checked);
    check(name, ok);
}

int main(void)
{
    fdk_init(FDK_PLATFORM_X11);

    /* 700 ASCII chars: the byte count == the char count; the zone is
     * crossed at ~510 single-byte characters */
    char ascii[701];
    for (int i = 0; i < 700; i++)
        ascii[i] = (char)('a' + i % 26);
    ascii[700] = 0;
    run_case("ascii 700 chars through the 509..511 byte zone", ascii);

    /* 700 CJK chars (3 bytes each): a byte cut inside the zone
     * splits a character in half */
    char *cjk = malloc(700 * 3 + 1);
    for (int i = 0; i < 700; i++)
        memcpy(cjk + (size_t)i * 3, "\xe6\xbc\xa2", 3); /* 漢 */
    cjk[2100] = 0;
    run_case("CJK 700 chars (3-byte code points)", cjk);
    free(cjk);

    /* 700 emoji (4 bytes each): same, for the longest sequences */
    char *emoji = malloc(700 * 4 + 1);
    for (int i = 0; i < 700; i++)
        memcpy(emoji + (size_t)i * 4, "\xf0\x9f\x98\x80", 4); /* 😀 */
    emoji[2800] = 0;
    run_case("emoji 700 chars (4-byte code points)", emoji);
    free(emoji);

    printf("RESULT: %s\n", fails ? "FAIL" : "PASS");
    fdk_shutdown();
    return fails != 0;
}
