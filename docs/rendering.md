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

## General paths

`fdk_path` holds move/line/quadratic/cubic/close commands in canvas pixel
coordinates (y down). Fills flatten curves adaptively (the SVG rasterizer's
step bound, capped at 128 segments per curve) and sweep the scanline engine:
four vertical samples per pixel row, crossings sorted per sample, exact
horizontal coverage integrated per span. Nonzero keeps spans with a nonzero
winding sum, even-odd keeps odd-winding spans. Integer-aligned geometry is
therefore pixel-exact. The fill clips to the current clip rectangle, blends
with source-over alpha and damages the covered band once.

Strokes decompose into positively wound closed contours: one quad per
flattened segment, an inner wedge per vertex (closing the gap a turn
leaves on the inside), an outer join wedge per corner (miter within the
limit — the ratio of the join tip distance to half the stroke width,
default 4 — else bevel, or a sampled quarter-turn disc for round), a cap
shape per open end (butt is the segment quad's flat end; square extends
half the width; round is a sampled half-disc) and a dot for zero-length
subpaths under a round cap. The nonzero union of those contours is the
stroke's coverage, so self-intersecting and reversing paths stay correct.
Exact folds (180°) draw a dot only with round joins. Dashes cut the
flattened polylines into open runs first; zero-length dash entries are
dots under a round cap (a dash offset that has already passed such an
entry at the start point skips it); the phase wraps like a modulus and
odd dash counts repeat, as in SVG. A closed subpath has no caps of its
own: a loop the dash never leaves strokes exactly like the solid ring,
and ink that crosses the start vertex is joined there instead of
butting two caps together, so only real gaps end in caps. Limits: 2^20
commands per path, 2^22 flattened
edges per fill, 1024 dash entries, stroke widths up to 4096, coordinates
within ±65536 (stroke output may extend past that by construction; the
engine accepts it). All failures are reported through `fdk_last_error()`
and draw nothing.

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
