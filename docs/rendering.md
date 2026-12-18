# Drawing rounded surfaces

The public canvas and decoded images contain straight ARGB8888 pixels.
Legacy source-over drawing uses encoded channels. Image resampling associates
colour with alpha during filtering. Gradient stops and shadow compositing
use premultiplied **linear** sRGB internally. Output is encoded back into
the canvas through a lookup table. This is a mixed pipeline. It does not
convert existing text, image and primitive drawing to linear light.

Coordinates below describe pixel boundaries. For example, the first pixel
centre lies at (0.5, 0.5). The following function draws a raised card.
Pass a canvas at least 320 by 200 pixels.

```c
#include <fdk/fdk.h>

void draw_card(fdk_canvas *cv)
{
    fdk_design d;
    fdk_design_init(&d, FDK_STYLE_LIGHT, 0);
    fdk_round_box card = {24, 24, 272, 152, {16, 16, 10, 10}};
    fdk_canvas_clear(cv, d.theme.window_bg);
    fdk_canvas_shadow(cv, card, 0, 4, 12, false, d.shadow);
    fdk_canvas_paint_box(cv, card, 0, d.card);
    if (fdk_canvas_push_clip(cv, card)) {
        fdk_gradient tint = {24.5, 24.5, 295.5, 24.5,
                             d.theme.accent, d.accent_hover, false};
        fdk_canvas_gradient(cv, (fdk_round_box){24, 24, 272, 48, {0}}, tint);
        fdk_canvas_pop_clip(cv);
    }
    fdk_canvas_paint_box(cv, card, 1, d.theme.border);
}
```

## Coverage and clips

Corner order is top left, top right, bottom right, bottom left. Each radius
is capped at half the smaller dimension. The renderer intersects the pixel
with the box and subtracts the area outside each corner disc. It integrates
the circular segment at the boundary. An inside stroke subtracts the
smaller box's coverage. Hit testing uses the same corner dimensions.

Pair each successful clip push with a pop before reading or presenting.
A rounded clip saves the covered rectangle and applies the mask to the
composed result on pop. This avoids applying edge coverage once per
overlapping child. The stack holds 16 layers. Integer rectangular clips
need no snapshot. A resize discards the stack. Use fill rectangles inside
a clip group. As with the original rectangular clip, canvas clear ignores
clipping.

## Shadows, gradients and images

Outer shadows paint beneath the box. Draw them before the fill. Inner
shadows mask the inverse of the blurred silhouette to the box interior.
Both use three separable sliding box filters with zero padding. Blur
support ranges from 0 to 128 pixels. Each canvas has eight mask slots,
each limited to 4,194,304 samples. The key includes dimensions, radii,
stroke, fractional origin and blur. Changes to paint colour and translation
by whole pixels can reuse the mask. Larger boxes fall back to per-pixel
coverage. Shadow creation returns false if its mask exceeds the limit or
allocation fails.

For a radial gradient, the first point is the centre and the distance
to the second point gives the radius. The two-stop gradient clamps beyond
its endpoints. `fdk_canvas_draw_image_at` accepts fractional placement.
Reduction averages the source footprint independently along each shrinking
axis. Enlargement uses bilinear weights. A transparent texel contributes
no colour.

## Validation

`tests/effects_check.py` compares numerical integration to rendered pixels,
checks gradient stops, transparency, clipped groups and shadow profiles,
and compares canvas RGB with the actual X11 drawable and mock Wayland
buffer. On machines with libGL it also reads back the swapped GLX window.
The Xvfb GLX check used Mesa llvmpipe. No physical GPU or Wayland EGL
readback was tested.
