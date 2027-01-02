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

## Transforms

The canvas transform (`fdk_canvas_set_matrix`, `fdk_canvas_translate`,
`_scale`, `_rotate`, `_transform`) maps user coordinates to pixels as
`x' = a*x + c*y + e`, `y' = b*x + d*y + f`; the canvas operations
post-multiply, so each applies in the user space that existed before it.
With the identity every primitive keeps the exact paths described above.
Under a transform:

- Path fills transform the stored points (an affine map carries lines,
  quadratics and cubics over exactly) and run the same scanline engine.
- Strokes are built in user space — width, dashes, caps and joins in user
  units — and the finished outline is transformed and filled, as SVG and
  Cairo do; a nonuniform scale deforms the stroke with its shape.
- The shape helpers (`fill_rect`, `draw_rect`, `draw_line`, the circles,
  discs, rings, round rectangles, `paint_box`, `stroke_line`) draw
  through the path engine; their circles become cubic arcs, so the
  coverage of curved edges differs from the analytic circles by a few
  levels. Axis-aligned integer lines and rectangles keep their pixels.
- Gradients evaluate their stops in user space through the inverse
  matrix, so a radial gradient turns into an ellipse under a nonuniform
  scale. The box is filled from a coverage mask of its transformed
  outline.
- Shadows rasterize the transformed silhouette, blur it in device pixels
  with the radius scaled by the square root of the determinant (rounded,
  at most 1024) and offset it by the transformed vector (rounded to whole
  pixels).
- `push_clip` boxes are user geometry: a transformed box becomes a
  coverage mask that `pop_clip` applies to the group, like a rounded
  clip. The device clip rectangle (`set_clip`) is never transformed.
- Images are sampled by inverse mapping with bilinear filtering; the
  coverage of their edges comes from sixteen sub-samples per pixel.
- Text keeps the hinted, cached glyphs for whole-pixel translations.
  Any other transform rasterizes each glyph outline in device space
  (grayscale coverage, no grid fitting, no LCD filtering). Colour emoji
  bitmaps follow the transform as images.
- Damage is the device bounds of the transformed geometry. A singular
  matrix draws nothing; a non-finite one is rejected.

`fdk_canvas_save` and `fdk_canvas_restore` (up to 64 levels) keep the
transform, the clip rectangle and the compositing state; `push_clip`
groups are not part of the saved state. Allocating or resizing a canvas
resets the transform and drops every saved state. See the
[transform regression](../tests/transform_regression.c).

## Compositing

With the default source-over and full opacity every write keeps its fast
paths. Any other blend state routes each written pixel through one
compositor (`fdk__composite`): straight ARGB in encoded sRGB, the
Porter-Duff factors for the non-blending modes, and the W3C Compositing
and Blending formulas for the separable and non-separable blend modes,
computed in double precision and rounded once. Opacity scales the
source alpha first. Gradients and shadows keep their linear-light
interpolation of the stop colours and then composite the resulting pixel
with the blend state; text uses its coverage as the source alpha (the
LCD filter still blends per channel first).

A layer (`fdk_canvas_push_layer`) swaps the canvas pixel buffer for a
transparent one covering the transformed bounds intersected with the
device clip, shifts the transform so user coordinates stay valid, and
resets the clip, the blend state and the damage list. The pop composites
the buffer back over the saved pixels with the blend, opacity and mask
given (or the state current at the pop), restores the saved state and
marks the layer rectangle damaged. Layers and clip groups must nest
properly; a pop that would break the nesting fails with an error.
`fdk_canvas_pixels` returns the layer buffer while a layer is open.

Masks are borrowed `fdk_image` pixels read at the layer's device
position: the alpha channel, or the luminance (0.3 R + 0.59 G + 0.11 B,
weighted by alpha). Mask pixels outside the layer hide it. A path mask
(`fdk_canvas_push_mask`) is a layer whose coverage buffer comes from the
path engine under the canvas transform.

The standalone blur is the shadow kernel (three separable box passes
over premultiplied channels) applied to an image in place or to a canvas
rectangle; a rectangle smaller than the canvas is blurred together with
a border of the pixels around it so its rim neither darkens nor fades.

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

### Image orientation

A stored image carries an EXIF orientation — the tag 0x0112 of the first
IFD of a TIFF structure, in an APP1 segment of a JPEG, the `eXIf` chunk
of a PNG, the `EXIF` chunk of a WebP (after the picture chunk, with or
without an `Exif\0\0` prefix) or the first IFD of a TIFF file — and
`fdk_image_load` turns the pixels as it says, as browsers and image
libraries show them: 1 is as stored, 2 mirrors left to right, 3 turns
180°, 4 mirrors top to bottom, 5 mirrors and turns 270° clockwise (the
transpose), 6 turns 90° clockwise, 7 mirrors and turns 90° clockwise, 8
turns 270° clockwise; the turned image's width and height swap. An
orientation outside 1..8, a structure that is not a TIFF or a chunk cut
short leaves the image as stored. The loaders read no other metadata
for the pixels (the colour profile and the text are read separately,
below); the animated loaders (GIF, WebP) do not turn their frames.

Verification: [exif_regression](../tests/exif_regression.c) loads a
generated set ([generator](../tests/gen_test_images.py), `exif_*`): the
same 7×5 picture with every pixel different, as a PNG with an `eXIf`
chunk, a TIFF with the tag and a two-block JPEG with an APP1 segment, in
all eight orientations, and a lossless WebP with an `EXIF` chunk in
four; the corners and every pixel of the lossless files come from the
corners the EXIF descriptions name. The self test compares the PNG, TIFF
and JPEG files with Pillow when it is installed (its TIFF reader applies
the tag itself; `exif_transpose` does it for the others): 24 of 24 files
identical, the JPEG within four levels.

### Colour profiles and metadata

An image carries an ICC profile — the `iCCP` chunk of a PNG (deflate
compressed), the `ICC_PROFILE\0` APP2 markers of a JPEG (numbered,
joined in order), the `ICCP` chunk of a WebP, the tag 34675 of a TIFF —
and `fdk_image_load` converts the pixels to sRGB. A matrix/TRC profile —
the shape of sRGB, Adobe RGB, Display P3, Rec. 2020 and nearly every
display profile — takes each sample through its tone reproduction curve
to linear light (a gamma `curv`, a sampled `curv` table, or a `para`
function of any of the five types, with their 1, 3, 4, 5 and 7
parameters), the colourant matrix (`rXYZ`, `gXYZ`, `bXYZ`) to XYZ, a
Bradford adaptation of the profile's white point (`wtpt`) to sRGB's, the
inverse sRGB matrix and the sRGB encoding. A grey profile takes the
sample through its `kTRC` curve scaled by the white point (a coloured
sample under a grey profile is reduced to its luma first, as Pillow
does). A lookup-table profile — the `A2B0` tag of the `lut8` (`mft1`),
`lut16` (`mft2`) or `lutAtoB` (`mAB `) kind, the usual shape of camera,
printer and scanner profiles — runs the input tables or A curves, the
optional 3×3 matrix, the colour lookup table, the M curves, the 3×4
matrix and the output tables or B curves, to XYZ or L*a*b* in the
profile connection space; the table is interpolated as littlecms
interpolates it, linearly over the leading inputs and tetrahedrally over
the last three (the format leaves the method open; the choice shows on
a CMYK table whose corners are not a linear map). A CMYK profile applies
to the inks of a CMYK TIFF (photometric 5) and not to RGB pixels. A grey
profile given as a lookup table of one input works too. The alpha is
kept. `fdk_image_load_ex` with `FDK_IMAGE_KEEP_PROFILE` loads the stored
samples instead. A profile of a shape FDK does not read, or one whose
space does not match the picture, is reported but not applied: the
picture loads as stored, as without colour management. The conversion is
8-bit to 8-bit (src/icc.c).

`fdk_image_info_load` reads a file's profile and text without decoding
its pixels: `fdk_image_info_icc` the profile's bytes,
`fdk_image_info_icc_summary` the header (the class, the colour space,
the PCS, the rendering intent, the version, the description as UTF-8
from a `desc` or a `mluc` tag, the primaries and the white point, and
whether loading converts through the profile), and
`fdk_image_info_text_count` with `fdk_image_info_text` the text
entries, each a keyword and a value: the `tEXt`, `zTXt` and `iTXt`
chunks of a PNG (the keyword is the key), the comments of a JPEG
(`Comment`) and the description and artist of its EXIF, the `EXIF`
chunk of a WebP, and the Description, Title, Author, Copyright,
Software, DateTime and DateTimeOriginal tags of a TIFF (src/image_meta.c).
The image viewer example shows them in its status line.

Verification: [icc_regression](../tests/icc_regression.c) loads the
fixtures of [gen_icc_images.py](../tests/gen_icc_images.py), which
needs no library beyond Python's own: thirteen hand-written profiles —
Adobe RGB's primaries with a gamma 2.2 curve, Display P3's with the
sRGB parametric curve and a version 4 multi-language description, the
other four parametric function types (each with a breakpoint among the
samples), a 256-entry table curve, the sRGB profile itself (which must
convert to itself), a grey profile, lookup-table profiles of the
`lut8`, `lut16` and `lutAtoB` kinds (a two-point grid holding the XYZ
of sRGB's linear conversion, gamma 2.2 input tables), a CMYK `lut8`
profile and a grey `lut16` one — each in a PNG, a TIFF, a JPEG (its
profile split over two markers) and a WebP around the same eight
colours (the grey profiles around eight greys, without a WebP; the
parametric types only a PNG; the CMYK profile in a TIFF of eight inks).
Every loaded pixel is compared with an independent Python evaluation of
the conversion (240 pixels: 234 identical, the rest one level apart)
and, when Pillow with its littlecms binding is installed, with littlecms
(280 pixels: 248 identical, the rest at most two levels apart; the
`lutAtoB` profile is compared with the evaluation alone, as littlecms
does not accept the hand-written tag; the reference file is written into
the build directory and is not committed). The stored samples come back
with `FDK_IMAGE_KEEP_PROFILE`; the sRGB-like profiles leave the picture
as stored and the others change it. The eleven text entries of the four
containers are compared with the generator's list, and a missing file,
a file without a profile and a profile cut short fail cleanly. The
regression runs clean under the sanitizers.

### 16-bit pictures

`fdk_image16` is a picture with 16 bits per channel (R, G, B, A,
straight alpha, 0..65535). A PNG with 16-bit samples decodes at its
full depth — every colour type, a colour key or a grey level in
`tRNS`, interlaced or not — through the same decoder as the 8-bit
picture (src/image.c: the samples of a pixel are computed once at 16
bits and the 8-bit pixels are their high bytes, so the two loads of one
file agree). A picture with fewer bits — a PNG of another depth or any
other format — loads at 8 bits scaled to 16 (each sample v becomes
v·257), because the other decoders keep 8-bit samples. The EXIF
orientation turns a 16-bit picture as it turns an 8-bit one; a colour
profile is not applied to it (the conversion is 8-bit). The picture
converts to 8 bits by rounding each sample to v/257
(`fdk_image16_to_image`) and saves as a PNG with 16-bit samples
(`fdk_image16_save_png`, FDK's encoder).

The canvas draws a 16-bit picture with the resampling of the 8-bit
path — bilinear for enlargements, the average of the texels under a
destination pixel for reductions — but the samples are averaged at 16
bits (premultiplied by their alpha) and the blend over the canvas pixel
is computed in 16-bit arithmetic under the canvas's opacity; the one
quantization to the canvas's 8 bits comes last (`fdk_canvas_draw_image16`).
Under a transform other than a whole-pixel translation, or with a blend
mode other than source-over, the picture goes through the 8-bit path,
rounded; a record attached to the canvas receives the rounded 8-bit
picture.

Verification: [depth_regression](../tests/depth_regression.c) loads the
fixtures of [gen_depth_images.py](../tests/gen_depth_images.py) — PNGs
with 16-bit samples of every colour type and an interlaced one, with
neighbouring samples that differ in their low bytes only and values
next to 0 and 65535 — and compares every sample with the generator's
own evaluation of the format (96 pixels of six PNG files, a PPM and
nine TIFFs written by hand: RGBA, big-endian RGB in two strips, a
deflate-compressed grey picture with the differencing predictor, grey
with an associated alpha, an 8-bit grey, a palette with 16-bit
colours, CMYK, deflate-compressed RGBA and an oriented one), the
8-bit load's bytes and the 16-bit grey samples with Pillow's decode
when it is installed (108 colour pixels, 24 grey samples), the saved
PNG with the loaded picture, the rounding to 8 bits, and the canvas's
1:1, reduced, enlarged and translated draws with a reference of the
resampling and the blend written in the test. Two faults found on the
way are fixed: the footprint of the last pixel of an enlargement read
one texel past the row (in the 8-bit path too), and the quantization of
16 bits to 8 is v/257 rounded (a shift by 8 overflowed to 256 for the
brightest values). The regression runs clean under the sanitizers; the
`depth16` example writes a ramp of one 16-bit step per pixel and draws
it reduced.

### 16-bit canvases

`fdk_canvas_create16` makes a canvas that stores 16 bits per channel —
R, G, B and A samples of 16 bits, straight alpha — and composites at
that depth. Every drawing operation acts on the samples with the
canvas's blend mode and opacity, layers have samples of their own and
composite at pop with the mask and opacity of the pop, the blur runs
over the samples, and a picture with 16-bit samples
(`fdk_canvas_draw_image16`) is composited onto them unquantized. The
sources keep their own depth: an 8-bit fill, stroke, gradient or text
is an 8-bit source (a gradient's stops are 8-bit colours and its
interpolation is encoded at 8 bits before it is composited); what the
depth keeps is the *backdrop* — every intermediate result that an
8-bit canvas rounds to 8 bits.

How it works: the rasterizers work in 8 bits, so on a 16-bit canvas they
draw each primitive into a transparent 8-bit scratch buffer with the
canvas's operator withheld from them; what a primitive leaves there is
its source alone. The damage mark that ends every primitive composites
the scratch into the samples — the formulas of
[Compositing](#compositing) in double precision, stored at 16 bits —
and clears it. A pixel of the scratch a primitive did not write keeps
its backdrop under every operator; a transparent source a rasterizer
writes under an operator that does not keep the backdrop (clear,
source, source-in, ...) clears it, as on an 8-bit canvas. The edges of
gradients and the pixels of shadows blend in linear light, as they do
on an 8-bit canvas, evaluated on the samples; subpixel text has a
coverage per channel and blends onto the samples directly.

`fdk_canvas_pixels` returns an 8-bit view of the samples (each rounded
to v / 257; a pixel whose alpha rounds to 0 reads as 0), refreshed for
the rectangles changed since it was last read. It is a copy: writes to
it do not reach the canvas. `fdk_canvas_pixels16` returns the samples
themselves (4 per pixel, the canvas's or the current layer's;
`fdk_canvas_width` and `fdk_canvas_height` say which);
`fdk_canvas_to_image16` copies them into a picture and
`fdk_canvas_save_png16` writes a PNG with 16-bit samples;
`fdk_canvas_write_ppm` writes the view and `fdk_canvas_get_depth` says
which kind a canvas is. A 16-bit canvas is for offscreen rendering: a
window's canvas is 8-bit, so an application shows a 16-bit composition
through the view, or through `fdk_canvas_draw_image16` of a picture
copied from the canvas (one quantization, at the end). Inside a
recorded canvas a 16-bit picture is recorded as an 8-bit one.

The difference shows where an 8-bit canvas rounds too often. Grey 128
at alpha 2 over black, filled 400 times, converges to grey 128 (the
fixed point of the fills); the 8-bit canvas stalls near 65, where each
fill adds less than half a level and is rounded away, while the
16-bit canvas follows the approach (31485 of 32896 after 400 fills).
The `canvas16` example draws this next to a composition of translucent
layers, a blur and a 16-bit picture, and writes the 16-bit canvas, its
8-bit view and the 8-bit canvas as PNGs.

Verification: [canvas16_regression](../tests/canvas16_regression.c)
checks the samples of every kind of operation against expectations
evaluated independently in double precision (opaque, translucent and
opacity-scaled fills, blend modes, the operators that clear, a layer
with an operator of its own at half opacity, nested layers, path
masks, translucent, scaled and operated 16-bit pictures, the blur of
the whole buffer, a region and a layer, translucent clears, grey and
subpixel text, gradients and shadows), the precision case above, the
16-bit PNG round trip, a record replayed onto a second 16-bit canvas,
and the agreement of the 8-bit view with an 8-bit canvas given the
same 600-step random sequence of primitives (within 3 levels; the
8-bit canvas's own rounding is the difference). A fault found on the
way is fixed in the 8-bit path too: a 16-bit picture drawn over a
translucent 8-bit pixel kept its colour premultiplied (the division by
the result alpha was missing).

### JPEG decoding

`fdk_image_load` decodes JPEG in-tree (ISO/IEC 10918-1): baseline and
extended sequential (SOF0/SOF1) and progressive (SOF2) Huffman coding,
8-bit samples, one to four components, any sampling factors, restart
markers, and the YCbCr, RGB (component ids R, G, B), CMYK and YCCK colour
spaces with the Adobe transform marker. Lossless and arithmetic-coded
processes and 12-bit samples are refused with an error.

The decoder follows the structure of the reference decoder. Huffman
decoding uses an eight-bit lookup table for short codes and a code-length
walk for longer ones. Coefficients are kept per component at the
component's real block count (the blocks an interleaved MCU adds past the
picture edge are decoded but never stored). Progressive scans support DC
and AC first scans, EOB runs and successive-approximation refinement.
The inverse DCT is a separable float transform scaled by a quarter; chroma
subsampled by two is upsampled with the triangle filter libjpeg applies
(three quarters of the nearer sample, one quarter of the further one in
each subsampled dimension, edge rows and columns repeated), so decoded
pixels agree with libjpeg within IDCT rounding. A picture needs at most
256 MiB of coefficient storage; larger ones are refused.

A file cut inside its coded data still loads: the decoder stops at the
damage, the blocks decoded before it are kept and the rest of the picture
is grey (the level shift of zero coefficients). Structural damage — a
missing frame, an undefined table, a marker length past the end of the
file, an unsupported process — is an error.

`tests/jpeg_regression.c` writes flat-block files (an all-ones
quantization table, one DC difference per block) for sequential,
progressive, 4:2:0 and restart-marker streams and asserts every pixel;
it embeds two libjpeg-encoded files (progressive 4:2:0 with restart
markers, baseline 4:2:2) and compares sampled pixels within six levels
and channel sums within one percent against libjpeg's output, then checks
every rejection path. `tests/gen_test_images.py` writes the same
flat-block fixtures for the self-test hashes and the fuzzer seeds.

### GIF decoding and animated pictures

`fdk_image_load` shows the first frame of a GIF; `fdk_anim_image_load`
decodes the whole animation into an `fdk_anim_image`. The decoder
(src/gif.c) reads GIF87a and GIF89a: the global and local colour tables,
interlaced images, the graphic control extension (delay, transparent
index, disposal method), the Netscape loop count, and the LZW data with
its variable code sizes, clear and end codes. Pixels with the transparent
index — and indices outside the colour table — carry no alpha. A frame's
rectangle may hang over the logical screen; only the on-screen part is
drawn.

Frames composite onto a canvas the size of the logical screen
(src/anim_image.c). Drawing a frame paints its opaque pixels. When the
frame's time is over its disposal method applies to its rectangle:
"none" and "do not dispose" leave it, "restore to background" clears it
to transparent (the GIF background colour is informational), and
"restore to previous" puts back what the rectangle held before the frame
was drawn. Rendering frames in order costs one frame; any other frame is
reached by replaying from the first. Delays of a hundredth of a second or
less play as 100 ms, as browsers do. The logical screen and each frame are
limited to 64 MiB pixels and a picture to 4096 frames.

The image widget plays an animated picture with a timer, each frame for
its duration, until the loop count is used up (then it rests on the last
frame); reduced motion shows the first frame only. `fdk_widget_set_image`
or a NULL picture stops the playback.

`tests/gif_regression.c` writes its own GIFs (a clear code before every
literal keeps the LZW stream trivial) and asserts the composited pixels
of every disposal method, interlacing, a frame over the screen edge,
transparency, loop counts, the delay rule, random access, the rejections
and a truncated file, then drives the widget's playback on real timers.
The composited frames were compared pixel by pixel against Pillow's
decoding for every disposal method, interlacing, local colour tables and
short delays while the decoder was written; `tests/gen_test_images.py`
writes small GIFs (still, two frames with transparency, two broken ones)
for the self-test hashes and the fuzzer seeds.

### WebP decoding

`fdk_image_load` reads the RIFF container (src/webp.c): a simple file's
`VP8L` (lossless) or `VP8 ` (lossy) chunk, or a `VP8X` extended header
followed by the image chunk, whose size must match the canvas. An
`ALPH` chunk before a lossy picture supplies its alpha channel, and an
animation (`ANIM`/`ANMF`) loads through `fdk_anim_image_load` as frames
composited onto the canvas; `fdk_image_load` shows its first frame.
ICC profile, EXIF and XMP chunks are skipped.

#### Lossless (VP8L)

VP8L packs bits least significant first. After the signature, the
dimensions and the version, the stream is a level-0 image: an optional
list of transforms, each with its own recursively coded sub-image
(predictor modes per block, cross-colour multipliers per block, the
subtract-green flag, or a colour-indexing palette that packs indices into
the red byte), an optional colour cache, the Huffman code groups (an
optional entropy image maps each block of pixels to a group; the stream
carries codes for every group index up to the largest one named, and
indices the image never references are read and dropped), and the pixels
as literals, LZ77 references (plane-coded distances) and colour-cache
lookups. Huffman codes are read either in the simple one-or-two-symbol
form or as Huffman-coded code lengths; a code may leave prefixes unused.
The decoder keeps an eight-bit lookup table per code and walks longer
codes bit by bit. The inverse transforms run last first: the colour
indexing unpacks the picture, then the predictor (14 modes plus the
fixed black/left/top edges), the cross-colour decorrelator and the
subtract-green step. Decoded pixels are bit-identical to libwebp's for
every file tried (random RGBA, palettes, gradients, photos with several
code groups, alpha).

#### Lossy (VP8)

A `VP8 ` chunk (src/vp8.c, RFC 6386) is a ten-byte frame header (key
frame, profile, dimensions) followed by a first partition holding the
segmentation, loop-filter and quantiser headers, the token probabilities
and every macroblock's prediction modes, and up to eight token
partitions with the DCT coefficients. Both are boolean-arithmetic coded:
every bit compares the top of a 16-bit value window with a split point
of the current range; the range narrows to one side of the split and is
renormalised to at least 128. A decision whose eight comparison bits are
not all inside its partition reads zero padding and marks the partition
as ended, which fails the file ("truncated first partition", "truncated
token partition").

Key frames are intra coded: each macroblock predicts its 16x16 luma block
(or sixteen 4x4 blocks, ten modes each) and its two 8x8 chroma blocks
from the reconstructed pixels above and to the left (127 and 129 stand
in for the missing borders of the first row and column), then adds the
dequantised inverse transform of its coefficients (a Walsh-Hadamard
transform of the DC block for 16x16 prediction). The in-loop deblocking
filter (simple or normal, per-segment strengths, sharpness and frame
deltas) runs over a macroblock row once the row is reconstructed; its
inner edges are only filtered for macroblocks with a nonzero
coefficient. Predictions only ever use unfiltered samples, so the last
row of every macroblock row is kept aside in two alternating buffers for
the row below. Finally the 4:2:0 planes are upsampled (libwebp's
two-diagonal chroma filter) and converted to RGB with libwebp's BT.601
constants, so the decoded pixels are bit-identical to libwebp's. That
was verified on more than 800 files: Pillow- and libwebp-encoded
pictures of sizes from 1×1 to 1024×768 (odd sizes, single rows and
columns), every token-partition count (1–8), one to four segments, the
simple and the normal filter, sharpness 0–7, noise, gradients, edges,
photos and random data. A 1024×768 picture decodes in about 65 ms.
Scaling and clamping hints are ignored (they describe the display, not
the samples); inter frames are refused.

#### Alpha (ALPH)

A lossy picture may carry an `ALPH` chunk before its `VP8 ` chunk: one
header byte (the compression: raw bytes, or a VP8L image stream without
its five-byte header whose green channel is the alpha; a horizontal,
vertical or gradient filter applied row by row; a pre-processing flag)
and the plane. The pre-processing flag's level reduction is not undone:
the levels are kept as decoded, as libwebp does without dithering. The
plane replaces the opaque alpha of the upsampled picture; transparent
pixels keep their decoded colour. A lossless picture is transparent when
its stream's alpha hint says so; an `ALPH` chunk before a `VP8L` chunk
is refused.

#### Animation (ANIM/ANMF)

An extended file with the animation flag holds an `ANIM` chunk (a
background colour, which is ignored — the canvas starts transparent, as
in libwebp's decoder — and a 16-bit loop count: the number of plays, 0
for ever) and then `ANMF` frames: a 16-byte header (the position in
half-pixel units and the size, 24-bit little-endian; a duration in
milliseconds, kept as the file states it; two flags: dispose to
background and do not blend) followed by the frame's chunks (an optional
`ALPH`, then `VP8 ` or `VP8L`). Every frame must fit the canvas and
match the size in its header; a still picture given to the animated
loader is an animation of one frame.

The frames composite the way libwebp's `WebPAnimDecoder` does, pixel for
pixel. A frame that does not blend replaces its rectangle. In a blending
frame, opaque pixels replace the canvas and the others are alpha-blended
over it with libwebp's integer arithmetic. A *key frame* — the first
frame; an opaque or non-blending frame covering the canvas; or any frame
after a frame that restored its rectangle to background, when that frame
covered the canvas or was itself a key frame — is copied without
blending, which keeps its colours exact. After a frame restored its
rectangle to background, the next blending frame's pixels inside that
rectangle are copied as well (the canvas there is transparent, and
blending would round their colours down); only the rest of the frame is
blended. Disposal to background clears the frame's rectangle; WebP has
no "restore to previous". Rendering a frame after the next one replays
from the first frame, and the key frame status of the frame on the
canvas survives between renders.

`tests/webp_regression.c` embeds four lossless, seven lossy, one alpha
and one animated libwebp file with a hash of the decoded pixels of each
frame, writes its own one-symbol VP8L streams for exact pixels, and
checks the rejections (garbage, a non-WebP RIFF file, a cut chunk, a
bad version, a canvas mismatch, cuts at eight points of a lossy frame,
an inter frame, an unknown profile, an invisible frame, a wrong
signature, a zero size, partitions reaching past the chunk, a partition
starting with 255, an animation header without `VP8X`, a frame without
`ANIM`, a cut frame header, a frame outside the canvas, a frame whose
size differs from its header, a picture chunk inside an animation, a cut
frame, an alpha chunk before a lossless picture, a reserved alpha header
bit, an unknown alpha pre-processing, a cut alpha chunk), the animation
in order and out of order, and the two loaders. `tests/gen_test_images.py`
writes 1×1 and 2×1 lossless, three small lossy, one alpha and one
animated WebP (plus broken ones) for the self-test hashes and the fuzzer
seeds.

### TIFF decoding

`fdk_image_load` reads TIFF 6.0 files (src/tiff.c) in either byte order:
the header, the first image directory and its strips or tiles. Every
strip (or tile) is uncompressed, PackBits, LZW or deflate; strips and
tiles compressed as JPEG streams (with the tables of the `JPEGTables`
tag shared between them) go through the JPEG decoder, which rounds
within IDCT tolerance of libjpeg.

The samples are unpacked into a buffer (one byte per sample up to 8 bits,
two for 16; the samples of a pixel side by side, or every sample in its
own plane for the planar configuration), the horizontal differencing
predictor is undone strip by strip (it belongs to LZW and deflate: an
uncompressed or PackBits strip that names it stores plain samples, as
libtiff reads it), and a final pass turns them into ARGB by the
photometric interpretation: grey with black or white zero (1, 2, 4, 8 or
16 bits), a palette, RGB, CMYK (ink times the black plate) and YCbCr
(the JFIF matrix, as the JPEG decoder). At 8 bits (`fdk_image_load`)
16-bit samples keep their high byte; `fdk_image_load16` keeps them at
full depth, for every layout the decoder reads (strips, tiles, the
deflate and LZW compressions with their differencing predictor, grey,
grey with alpha, a palette whose colours are 16-bit in the file, RGB,
CMYK and YCbCr), and the smaller depths scale as every picture does
(v * 257 at 8 bits). One extra sample is the alpha channel: an
unassociated alpha is kept as it is, an associated (premultiplied) one
scales the colour back up.

Not read: BigTIFF, fax and the other legacy compressions, floating point
and signed samples, YCbCr subsampling outside JPEG, packed samples with
several samples per pixel (a 1-bit grey with a 1-bit alpha), ICC
profiles and metadata other than the orientation. A strip cut short keeps
the samples present and leaves the rest of the strip zero; a damaged
deflate or LZW strip decodes up to the damage.

`tests/tiff_regression.c` embeds libtiff-encoded files (RGB with LZW and
PackBits, bilevel, RGBA, a palette, CMYK, JPEG with shared tables) and
three written for the test (RGB with the predictor, big-endian 16-bit
RGBA in planar tiles with deflate and the predictor, a big-endian 4-bit
palette) with a hash of their decoded pixels, writes an uncompressed RGB
file itself for exact pixels and a cut strip, and checks the rejections
(the header, the directory, values outside the file, missing tags, bad
values, strips outside the file). `tests/gen_test_images.py` writes an
LZW file and a copy with a strip offset outside the file for the
self-test hashes and the fuzzer seeds. Against libtiff (through Pillow):
125 files it wrote (modes 1, L, P, RGB, RGBA, CMYK and 16-bit grey, every
compression, sizes from 1×1 to 300×200) and the JPEG-compressed files
decode to the same pixels; against an independent model of the format:
400 generated files (both byte orders, strips and tiles, chunky and
planar, 1 to 16 bits, palettes, grey with alpha, associated and
unassociated alpha, CMYK, YCbCr, the predictor, cut strips).

### ICO decoding

`fdk_image_load` reads icon (.ico) and cursor (.cur) files (src/image.c,
`ico_decode`): a directory of images, of which the largest is loaded
(PNG and 32-bit entries win ties; a broken entry gives way to the next
one). A PNG entry goes through the PNG decoder. A BMP entry is a DIB
whose height counts the colour rows and the AND mask rows: it is put
behind a BMP file header without the mask rows and decoded by the BMP
decoder (1, 4, 8, 16, 24 or 32 bits; `BI_BITFIELDS` masks, including an
alpha mask, are honoured, in icon entries and in BMP files alike). The
AND mask (1 bit per pixel, 1 = transparent) supplies the alpha channel
of entries below 32 bits and of 32-bit entries whose alpha channel is
entirely zero; otherwise the alpha channel is kept. The colour under a
transparent pixel stays. Not read: OS/2 core-header entries.

`tests/ico_regression.c` embeds a Pillow-written icon and crafted
entries (4 and 24 bits with a mask, a zero alpha channel, bitfield
masks, a cursor) with a hash of their decoded pixels, builds
multi-entry files to check the choice of the entry and the fallback,
and checks the rejections. `tests/gen_test_images.py` writes a BMP and
a PNG icon (and a copy whose entry points outside the file) for the
self-test hashes and the fuzzer seeds. Pillow-written icons (several
sizes, BMP and PNG entries) and the crafted ones agree with Pillow
where Pillow reads them (Pillow does not apply four bitfield masks and
treats a zero alpha channel as transparent).

## SVG icons

`fdk_canvas_draw_svg` (src/svg.c) draws a small, self-contained SVG:
a `viewBox` and `rect`, `circle`, `line` and filled `path` elements
with `#RRGGBB` and `currentColor`. Path data takes every SVG 1.1
command — M, L, H, V, C, S, Q, T, A and Z, uppercase or relative — with
implicit repetitions of the last command; S and T reflect the previous
curve's control point, and an arc follows the endpoint conversion of
the specification (radii that grow to fit, the large-arc and sweep
flags, the x-axis rotation), flattened like the curves. A `transform`
attribute on any shape applies `matrix`, `translate`, `scale`, `rotate`
(with or without a centre) and `skewX`/`skewY`: paths are mapped in user
units before the fill; the shape helpers draw under the equivalent
device matrix through the canvas transform stack. The fill is a
scanline fill with four samples per pixel and the nonzero or even-odd
rule; strokes other than `line` and groups are refused. `tests/art_regression.c`
checks the arcs against the areas of the figures they bound, the smooth
curves against the curves written out, and the transforms against the
equivalent untransformed shapes.

## Asynchronous loading

`fdk_image_load_async` (src/image_async.c) decodes a file on a thread of
its own and reports on the main thread through the event loop
(`fdk_wait_event` and `fdk_next_event` poll the queue; `fdk_async_poll`
runs it by hand): the progress of the decode as the decoders report it
(PNG by the deflate input consumed, JPEG by MCU rows, TIFF by strips or
tiles, TGA and PPM by rows; the other formats report nothing until the
final 1) and then the decoded image, which the callback may keep by
moving it. A cancelled request never reports; a decode already running
ends on its own and its result is dropped. A request belongs to the FDK
session that started it: fdk_shutdown invalidates every outstanding
request immediately, so neither progress nor completion runs after
shutdown — even if the queue is polled before the next fdk_init — and a
result that arrives after shutdown is released without a callback.
Shutdown never waits for a decode blocked in file I/O. The decoders' lazily built
tables (deflate's fixed Huffman trees, PNG's CRC table, JPEG's IDCT
basis) are built once per process under a once guard, so any number of
threads may decode at the same time; the last error is per thread
already. `tests/image_async_regression.c` checks the decoded pixels
against the synchronous decode, the progress fractions, a missing file,
a cancelled request (leak-checked by the sanitizer) and concurrent loads
of PNGs that use the fixed trees from four threads; it is meant for the
thread sanitizer as well (which this sandbox cannot run).
`examples/async_image.c` loads files into image widgets that way.

### Incremental decoding

`fdk_image_stream` decodes an image whose bytes arrive in pieces — a
download, a pipe — as they come (`fdk_image_stream_push`; src/image.c's
streams section). A PNG that is not interlaced shows its rows as they
decode: the IDAT bytes are inflated again from the start whenever a
quarter again or 16 KiB have arrived since the previous attempt (the
inflate reads a whole buffer; a partial inflate keeps what it decoded,
including the bytes of a stored block that is still arriving), and every
complete row is defiltered and converted; the rows are a preview in the
stored orientation and colours. The complete picture of every format
comes from the regular decoder, which applies the orientation and the
colour profile: a PNG at its IEND chunk, a JPEG at its EOI marker, a
GIF at its trailer, a WebP when its RIFF length is reached, and a BMP,
a TIFF, an ICO, a TGA or a PPM when `fdk_image_stream_finish` says that
no more bytes are coming. A stream finished without a complete picture
decodes what it has: a JPEG cut inside its coded data still loads, a
PNG cut short keeps the rows it decoded and reports an error. The
status is one of needing data, having rows, done or failed
(`fdk_image_stream_status`); the picture so far is borrowed until the
next push.

Verification: [stream_regression](../tests/stream_regression.c) encodes
a 200×150 picture with every pixel different as a PNG (FDK's encoder
writes stored blocks, a 300 KB file) and pushes it in pieces of a
thousand bytes: the status passes through rows, the rows never shrink,
every decoded row equals the source row and the complete picture equals
the source; the same PNG cut in half keeps its decoded rows and fails
at the finish. The generated files of `gen_test_images.py` go through
byte by byte — an oriented PNG (complete picture turned), an interlaced
one (no rows before the end), a JPEG, a GIF, a WebP, a BMP and a TIFF —
and each ends in the picture `fdk_image_load_mem` gives; a file that
ends inside its image data chunk waits and fails at the finish; an
empty stream and a push after completion fail. The regression runs
clean under the sanitizers. `examples/stream_image.c` feeds a file in
six-kilobyte pieces and shows the rows as they arrive.

## Embedded resources

`tools/fdkres` (built as `build/fdkres`) turns files into a C table:
`fdkres out.c out.h logo.png=logo.png font.ttf=font.ttf` writes a source
file with one byte array per file, the array `fdk_resources` of
`fdk_resource` (name, data, size) and its length `fdk_resource_count`,
and a header declaring them; link the source into the program. A name
is everything before the first `=` of its argument: any bytes are
allowed (a quote, a backslash, question marks and bytes outside
printable ASCII are escaped in the C string — '?' always, so a name
cannot form a C17 trigraph — so the name is found again exactly), but
every name must be different. The files are read before anything is
written, and the output is written to temporary files beside the targets
that replace them only once both are complete; the old pair is moved
aside and restored if the second rename fails, so a failed run (a full
disk, an output that cannot be opened) leaves no mismatch and keeps what
was there. An output that exists must be a regular file (a device or a
symlink is refused), and equivalent source and header paths (the same
spelling, inode or canonical target) are refused. Temporary and backup
files are removed on every exit path. `fdk_resource_find` looks a name up,
and the memory loaders decode an entry exactly as they decode a file: `fdk_image_load_mem`,
`fdk_anim_image_load_mem` and `fdk_font_load_mem` copy the bytes and run
the same decoders (the same pixels, the same errors). The data is copied
because the decoders work on buffers they own. `tests/resource_regression.c`
compares every generated image through both paths and a font's metrics
and glyph raster from memory with those from its file;
`examples/embedded.c` embeds `examples/data/logo.png` and a generated
font at build time.

## Icon themes

`fdk_icon_theme_lookup` and `fdk_icon_theme_load` (src/icon_theme.c)
follow the freedesktop.org icon theme specification. A theme is a
directory named after it under an icon root — `~/.icons`,
`$XDG_DATA_HOME/icons` (by default `~/.local/share/icons`) and every
`$XDG_DATA_DIRS` entry's `icons` directory — described by an
`index.theme` file: the `[Icon Theme]` section lists the directories and
the inherited themes, and every directory section gives its size and
type. For a requested size the directories are searched by their
distance from it: a Fixed directory is `|size − Size|` away, a Scalable
one is 0 away inside `MinSize`..`MaxSize` and the distance to the
nearest bound outside, and a Threshold one is 0 away inside
`Size ± Threshold` and `|size − Size| − Threshold` outside; equal
distances keep the order of the `Directories` line. The defaults are
`Size` 48, `MinSize`/`MaxSize` = `Size`, `Threshold` 2 and the type
Threshold. Each directory is tried in every root for `name.png`, then
`name.svg`, then `name.xpm`. Then come the inherited themes (a chain
that loops or exceeds 32 themes ends), then `hicolor` — also for a theme
that is not installed — and last the unthemed icons: `~/.icons/name.*`,
the `pixmaps` directory next to every system `icons` directory and
`/usr/share/pixmaps`. The `Scale` key is ignored (a lookup is for scale
1) and theme, icon and directory names are restricted to letters, digits
and `-_.+@` (with `/` between directory parts), so nothing can leave the
icon roots.

A theme of the size of the installed ones lists hundreds of
directories, and every icon of a list is looked up at its size, so the
lookup remembers what the filesystem said: the parsed `index.theme` of
a theme under each root and the icon names of each directory. On the
way it checks a directory's modification time with one `stat` before
trusting its listing (a root without the theme costs one `stat` for all
its directories), so an icon installed or removed, a directory that
appears or a theme that changes is found by the next lookup, and a
lookup opens no icon file beyond the one it returns. A directory's
modification time has the resolution of the kernel's clock tick (a few
milliseconds), so a listing made within a tick of the directory's last
change is read again by the next lookup whatever its time says. The
cache keeps at most 4096 directories and 131072 names (a directory
beyond those is probed file by file, as every directory once was), is
guarded by a mutex when the build has threads and is released by
`fdk_shutdown`. Before this, a lookup opened up to three files per
directory and root and parsed `index.theme` again each time: the icon
browser's 90 lookups took 3.7 s against the host's themes, now 0.3 s.

`fdk_icon_theme_load` decodes what it finds: a `.svg` is rendered at
the requested size (up to 2048 pixels) with `current_color` for
`currentColor` and its own colours kept, anything else goes through
`fdk_image_load` and keeps its size (the nearest directory was chosen).
A file FDK cannot decode — an `.xpm` file, a broken file, an SVG with
unsupported elements — is skipped for the next candidate, so a theme
whose scalable icons use gradients still yields its bitmaps. Lookups
read the theme files every time; cache results that are needed often.

Animation is a subset of SMIL: `animate`, `animateTransform` and `set`
elements inside a shape (`<rect ...><animate .../></rect>`). Timing is
`begin` (seconds, default 0), `dur` (seconds, required; not
"indefinite"), `repeatCount` (a number, or "indefinite") and
`fill="freeze"` (the last value stays) or `"remove"` (the shape's own
value returns, the default). Values come from `from`/`to`, or a `values`
list whose entries are evenly spaced over the duration, interpolated
linearly (`calcMode="linear"`, the default) or stepped
(`calcMode="discrete"`: `from` for the first half and `to` for the
second, each list entry for its share). Animatable attributes are the
numbers of the shape (`x y width height rx`, `cx cy r`, `x1 y1 x2 y2
stroke-width`), `fill` and `stroke` (`#RRGGBB` or `currentColor`,
interpolated per channel), `opacity` (also a static attribute, scaling
the shape's alpha) and `transform` through `animateTransform`
(`translate`, `scale`, `rotate` with an optional centre, `skewX`,
`skewY`; `additive="sum"` multiplies the shape's own transform, the
default replaces it). Of several animations of one attribute the last
acting one wins. Key times, splines, paced motion, paths and motion
along a path are refused with the whole document, as the static grammar
refuses unsupported elements.

`fdk_svg_animation_load` validates a document once; the draw functions
render it at a time in seconds (the static drawing functions render at
time 0). The duration is the end of the last finite animation; a
document with an indefinite repeat loops. `fdk_svg_animation_frames`
renders the frames for the image widget (`fdk_widget_set_anim_image`,
which plays them on its timer and honours reduced motion): a finite
document ends on its frozen state and plays once, a looping one covers
its period (the longest repeat, or the end of the finite animations
when that is later — those then restart with every loop), up to 3600
frames and 128 MiB of pixels.

Click targets: `fdk_svg_hit_test` gives the index of the topmost shape
containing a canvas pixel of the icon as drawn at a position and size
(its filled area by the fill rule, a line's stroke; rounded corners
count as square), in the state at a time, so animated and transformed
shapes are hit where they are; `fdk_svg_shape_count` and
`fdk_svg_shape_id` map indices to the shapes' `id` attributes. An
application reacts to clicks on named parts of an icon that way
(`examples/svg_click.c`).

Symbolic icons are recoloured: `fdk_canvas_draw_svg_symbolic` fills
every shape (strokes included) with the foreground colour whatever its
own `fill` or `currentColor`, and a shape whose `class` lists `error`,
`warning` or `success` takes that colour instead (in that order when
several are listed; a colour of 0 keeps the shape's own fill, so a
theme without a colour leaves the file's). `fdk_icon_theme_load_symbolic`
loads an icon that way with the name and then `name-symbolic`, as the
symbolic icons of the themes are installed; a bitmap carries no symbolic
information and is returned as it is.

`tests/icon_theme_regression.c` builds a theme tree with Fixed,
Scalable and Threshold directories in two roots, an inheritance chain,
a hicolor fallback, unthemed icons, loops in the inheritance chain and
names that try to escape, and checks every rule above plus the loads and
the symbolic loads; a theme of 200 directories checks that a repeated
lookup opens no icon file and costs one `stat` per directory at the
most, and that an icon installed (within the same clock tick or later),
a new directory, a theme moved away and back, and a released cache are
all seen by the next lookup; `tests/art_regression.c` checks the symbolic
recolouring against the plain drawing of the same document;
`tests/svg_anim_regression.c` checks the value of every animatable
attribute at times, the timing rules, the refused documents and the
frames, and `examples/svg_animation.c` plays a spinner, a progress bar
and a clock-driven pulse; the hit test is checked there too (filled
areas, strokes, the fill rule's holes, transforms, a drawn position,
an animated state, overlapping shapes, the ids) and
`examples/svg_click.c` selects a shape by a click;
`examples/icon_browser.c` shows a theme's icons at several sizes and
lists them with `--list`. The mutation fuzzer runs an `index.theme`
seed through the parser in a private tree.

## Retained scenes

A retained scene graph sits next to the immediate-mode canvas:
`fdk_scene_create` makes a scene, `fdk_node_create` and
`fdk_node_create_child` add nodes (groups, rectangles with a corner
radius, circles, filled and stroked paths, images), and
`fdk_window_set_scene` attaches the scene to a window, which then redraws
it on every `fdk_window_present`. The scene's pixels are the window's
content area (under the title bar when the window draws its own
decorations). The canvas API is unchanged: a window without a scene
draws exactly as before, and a window with one can go back to the canvas
by detaching the scene.

Every node has a transform in its parent's coordinates, an opacity
multiplied down the tree, a blend mode (source-over by default), an
optional clip rectangle and a visibility flag; a layer flag makes the
subtree compose as a unit. A node with a blend mode of its own composites
the same way: its subtree is composed first and the result is blended
over what is under it (as a layer or a CSS `mix-blend-mode` does), by the
canvas's own compositing formulas on both paths. Scenes own their nodes
and copy paths and images; a tree may be nested at most 256 levels and
layers at most 16 (the canvas's buffer limit). Changing a node marks
where it was and where it is: the next frame redraws those places only
(`fdk_scene_damage` lists them; a partial frame skips every node outside
the place being redrawn). An unchanged scene presented again sends
nothing.

**Drawing by the canvas.** Without a GL context the window draws the
scene through the canvas, node for node: transforms through the canvas
transform, a clip through a path mask group, a layer or a blended node
through `fdk_canvas_push_layer` with the node's blend and opacity at the
pop. `fdk_scene_draw` draws a scene into any canvas the same way.

**Drawing by GL.** With a context (`FDK_RENDER=gpu` or the automatic
choice on a direct-rendering X server) the scene is drawn into a frame
buffer that persists between frames, so a partial frame redraws only the
changed places; the frame is copied to the window at every present.
Rectangles and circles are batches of quads whose fragment shader
evaluates the signed distance of the shape in its own units and covers
exactly the part of each pixel the shape covers (through the inverse
transpose of the transform, so rotated and scaled edges are exact).
Images are textured quads filtered premultiplied, as the canvas filters
them. Paths are rasterised with the canvas in device pixels, in
window-aligned axes (never resampled), and kept as textures per content,
transform and place. A layer or a blended node is drawn into an offscreen
buffer sized to its box and composited by a shader that applies the W3C
compositing and blending formulas to the buffer and the frame's own
texture, so every blend mode of `fdk_blend_mode` gives the canvas's
result. The window's own chrome (its title bar and edges, which the
canvas holds) is drawn over the frame from the canvas's pixels.

**What the CPU does instead.** A clip under a rotated or skewed
transform sends the frame to the canvas (a GL scissor is a rectangle in
window pixels); so does a buffer or texture that could not be made, and
a window whose context cannot be made current. After a frame drawn by
the canvas the next GL frame is whole again, and after GL frames the
canvas draws everything again, so the two paths alternate without a
gap. `fdk_scene_capabilities` reports what a window's GL does for a
scene and `fdk_scene_last_path` which way the last frame went;
`fdk_scene_readback` gives a window's picture after either kind of frame.

**Statistics.** `fdk_scene_get_stats` reports what a window's GL did
for its scene since the context was made or the last read (reading starts
the counters again): the frames drawn by GL and by the canvas, the shape
batches flushed and the quads in them (rectangles and circles of a frame
are a few batches whatever their number), the textures made and the
image uploads, the bytes the textures hold (images, rasterised paths and
the layer buffers), and the passes into a layer's or a blended node's
offscreen buffer, and the atlas below: its sub-image uploads and the
draws that carried its quads. A partial frame with nothing changed in a
picture makes and uploads no texture: the probe checks it, and the
`scene_gallery` example prints the line at the end of a run (its turning
star is a path re-rasterised on every frame, which the atlas upload count
shows).

**The atlas.** A path node is rasterised with the canvas at device
pixels and shown as a textured quad (a rotated texture would be
resampled and blurred). Rasters up to 254 × 254 live in pages of one
1024 × 1024 texture — four bands of 32-, 64-, 128- and 256-pixel square
slots, each with a transparent ring of one texel — and the quads that
show them are collected per page and drawn in one call, in the scene's
order (primitive order is kept within a draw, so overlapping paths
composite as they did). A raster that changes (the gallery's turning
star) is drawn into its slot again with one sub-image upload — no
texture is reallocated — while it fits the slot, and takes another slot
when it does not; a raster larger than a slot, or one that finds no page
with room (four pages at most), keeps a texture of its own, as images
and layer buffers always do. The pages are made on first use and counted
in the texture bytes (4 MiB a page). `FDK_SCENE_ATLAS=0` turns the atlas
off. The probe (`scene_gpu_probe`) runs with and without it and checks
that the frames are identical byte for byte; under llvmpipe the gain is
not in time (the software renderer's draw calls are cheap) but in the
uploads a real driver no longer sees.

**The fence.** `fdk_window_gl_sync` (and `fdk_gl_area_sync` on an area's
context) waits for the GPU to finish everything drawn before the call:
a fence after the last command and a wait of at most the given time
(−1: as long as it takes; 0: a poll), true when the commands are done.
A driver without sync objects — Mesa's llvmpipe refuses `glFenceSync` —
finishes the commands instead (`glFinish`), whatever the timeout.

**A lost context.** When the context cannot be made current any more
(the GPU reset, the driver reloaded, the display reconnected), the
window drops its contexts and everything made on them — the scene's
textures and programs, its GL areas' framebuffers — reports
`FDK_EVENT_GL_CONTEXT_LOST` (`as.gl.areas` says whether the window has
GL areas), and draws through the canvas. Before its next frame it makes
the context again, and when one is current it reports
`FDK_EVENT_GL_CONTEXT_REGAINED`: the scene's next frame is whole, with
its textures made anew, a GL area renders again on a new framebuffer,
and an application recreates its own GL objects then (before drawing on
them). A window that presents on the CPU and has GL areas makes the area
context again when an area next draws. `fdk_gpu_active` and
`fdk_gl_area_available` are false between the two events. The
environment variable `FDK_GL_SIMULATE_LOSS=n` (for tests) makes the n-th
attempt to make a context current fail as a lost one would; the probes
use it to check the fallback, the two events and the frame after the
recovery.

**Tolerances between the two paths.** Interior pixels agree exactly up to
rounding (one level, from premultiplication in 8 bits). Along
anti-aliased edges the canvas quantises coverage to 16 levels while GL
computes the exact area, so rim pixels differ by a few levels; at
corners and along arcs the difference can reach a third of the range
on isolated pixels. The comparison in `tests/clients/scene_gpu_probe.c`
allows at most 0.5% of a window's pixels to differ by more than 8 levels
and none by more than 48, and checks interior points of every node kind,
a layer, a clip, a non-uniform scale and a blend mode exactly (up to
three levels). It also verifies through the X server that the window
shows the frame pixel for pixel, partial frames, the fallback and the
return to GL, a second window sharing the scene, a decorated window, and
the lifecycles (a scene destroyed while shown, a window destroyed while
showing one, detaching, idle frames); the statistics (a partial frame
uploads nothing), the fence, and a simulated loss with its two events
and the frame after the recovery against the canvas (0 of 48,000 pixels
differ under llvmpipe). `gl_area_probe` checks the area's fence, the
loss of an area's context (the area is unavailable until the context is
back) and the same picture on the recovered one.

`tests/scene_regression.c` covers the tree (ownership, removal, cycles,
the depth and layer limits, refused arguments), bounds, change tracking
and damage, and the canvas drawing against layer compositing done by
hand. `examples/scene_gallery.c` animates a scene on either path and
`tests/clients/perf_scene.c` measures both (400 nodes: whole frames with
every node moving, partial frames with 20). The window's frame clock
drives it: the nodes move in the frame callback and the loop presents
on the tick, so on Wayland a frame runs right after the compositor
answered the one before (`pacing=frame-callback`: the rate is the one
the compositor shows frames at) and on X11 the clock paces at the
estimated refresh (`pacing=timer`). The perf line reports that paced
rate (`fps`), the output's refresh as the clock estimated it
(`refresh_hz`), and the drawing apart from the pacing (`draw_ms` per
frame and `draw_fps`, the rate the drawing alone would reach). (An
earlier version waited after each present with a 16 ms event timeout,
which no frame callback ends, and so reported at most about 60 fps
whatever the output's refresh.) The GL path was verified
under Xvfb with Mesa llvmpipe (software rendering). On 2027-01-01 a
native Wayland session (labwc 0.8.3 on wlroots 0.18.2, NVIDIA GeForce
GTX 1050 Ti, driver 550.163.01) passed the CPU canvas path
(`scene_gallery` at `--frames 30` with a dump), but `scene_gpu_probe`
failed because its first present ran before the Wayland surface was
configured (the first present was dropped), and repeated GPU presents
stalled after a few frames; the mock compositor has no EGL. Both causes
are fixed: a present made before the first configure is kept and
committed on the configure (nothing may be committed before it), GL
presents are paced by FDK's own frame callback with swap interval 0, and
`scene_gpu_probe` waits after each present until nothing is pending
before it reads a frame back. On 2027-01-02 at commit `7bec899`, the
native labwc session (one 1920x1080 output at 143.996 Hz, scale 1)
verified them: `scene_gpu_probe --backend wayland` reported 0 failures
and one expected SKIPPED (the window's own pixels cannot be read on this
backend); the GPU frame against the canvas differed by 54 of 48,000
pixels over 8 levels, none over 48, worst 32; five 300-frame GPU
`scene_gallery` runs exited 0; and `first_frame_probe --backend wayland`
reported 3 PASS, 0 failures. X11 equivalents passed
(`first_frame_probe`: 3 PASS plus one expected Wayland-only skip;
`scene_gpu_probe`: all checks). `perf_scene` in that session reported
`path=gpu`, `pacing=frame-callback`, `renderer=NVIDIA GeForce GTX 1050
Ti/PCIe/SSE2`, 51.7 fps with 400 moving nodes and 49.6 fps with 20
moving (earlier runs 40.9 and 39.7), below the 144 Hz output's refresh:
the benchmark then waited after each present with a 16 ms event timeout,
which no frame callback ends, so its rate was bounded before any drawing
time. It is driven by the frame clock since (the rate and the drawing
time are reported apart); that run is still to be made.

## GL areas

A GL area puts OpenGL drawing inside a widget window: `fdk_gl_area_create`
adds it to a widget tree like any widget, `fdk_gl_area_set_render` installs
the drawing callback, and `fdk_widget_frame` renders it into the canvas at
the widget's rectangle, under the canvas clip, next to the other widgets
([gl area example](../examples/gl_area.c)).

Each render makes the window's *area context* current, binds an offscreen
framebuffer of the widget rectangle's size (an RGBA8 colour texture and a
24-bit depth / 8-bit stencil renderbuffer), clears it to transparent and
calls the callback with the width and height in pixels. The pixels are read
back (`glReadPixels`, RGBA, unsigned bytes), flipped to the canvas's top-down
order, un-premultiplied and drawn as an image. The canvas then reaches the
screen through the window's normal present path, CPU or GL: the same area
code on X11 and Wayland, and the window's `fdk_gpu_active` state does not
change.

The area context is one context per window, created on first use
(`fdk_gl_area_create`): a pbuffer context on the platform's EGL display,
sharing GL objects with the window's presentation context when it has one.
Its state is separate from FDK's own GL drawing, so a callback that changes
blending, depth testing, shaders or vertex arrays cannot affect the present
path or a scene. FDK sets only the framebuffer binding and the viewport for
the callback; everything else (blending, the depth test, the projection) is
the callback's to set on every render. The context is released after the
readback; `fdk_gl_area_make_current` makes it current outside a render (to
create textures or shaders once) and `fdk_gl_area_release` releases it.

**Texture import and export.** `fdk_gl_area_texture_from_image` makes a
picture into a texture on the area's context — premultiplied RGBA8,
linear filtering, clamped to its edges — that the application owns
(deleted with `glDeleteTextures` through `fdk_gl_area_proc`, made again
after `FDK_EVENT_GL_CONTEXT_REGAINED`); `fdk_gl_area_image_from_texture`
reads a texture of a given size back into a picture, un-premultiplied as
the area's own pixels are. Opaque and transparent pixels survive the
trip exactly; a translucent one comes back within the premultiplied
quantization (a transparent pixel loses its colour, as every
premultiplied storage does). `gl_area_probe` checks the round trip of a
picture with all three kinds of pixels.

* Rendering happens when the widget is dirty: after `fdk_gl_area_render`
  (or `fdk_widget_invalidate`), on the next `fdk_widget_frame`, and whenever
  the tree relayouts or the window resizes. An idle frame does not render.
* GL errors: the first error raised during a render is cleared and reported
  by `fdk_gl_area_last_error`; the window's own present path does not see it.
* `fdk_gl_area_create` returns NULL when no context can be made (no EGL on
  the display, a backend without GL) and `fdk_last_error` says why;
  `fdk_gl_area_available` turns false when the context is lost later. The
  application then draws a fallback with a custom widget.
* Cost: one framebuffer readback of the area's size per render and a context
  switch — the price of compositing with the widgets around the area. The
  [scene graph](#retained-scenes) or a dedicated GL window
  (`fdk_window_gl_make_current`) suit a whole window drawn at a high rate.

Verification: `tests/clients/gl_area_probe.c` runs a CPU-presented and a
GL-presented window under Xvfb with Mesa llvmpipe and checks the canvas
pixels (both halves, the top and bottom rows, the rectangle's bounds, a
half-transparent clear composited un-premultiplied within ±2), the X
server's own pixels on the GL window, animation, idle frames, a size change,
error reporting, two areas, the input hook and the release in either order;
it is part of the self-test with ASan+UBSan+LSan. Hardware GPU output was
verified on X11 with an NVIDIA GeForce GTX 1050 Ti (driver 550.163.01,
OpenGL 4.6.0): the example rendered a GL-presented window through OpenGL
with `FDK_GPU=1`, and the probe passed once its window was raised (the
probe's `XGetImage` check reads what is on screen, and the probe does not
raise its window on a live desktop). Performance on hardware is unverified.
On 2027-01-01 a native Wayland session (labwc 0.8.3 on wlroots 0.18.2,
NVIDIA GeForce GTX 1050 Ti, driver 550.163.01, OpenGL 4.6.0, one
1920x1080 output at scale 1) passed the CPU-presented path
(`gl_area_probe`: 37 PASS, 0 FAIL, reporting that the GL window presents
on the CPU; `gl_area` ran to 100 frames and `grim` captured the window
and its OpenGL-drawn area). With `FDK_RENDER=gpu`, surfaces initialized
on the NVIDIA renderer, the example rendered short GL-presented runs and
`grim` captured the rotating triangle and angle label, and
`gl_area_probe` passed 36 checks and failed only its X11 `XGetImage`
capture (`the GL window could be captured`; with `DISPLAY=:0` it failed
in Xlib `BadDrawable` from `XGetImage` on resource `0x0` — the probe
asked X for a Wayland window; it now captures X11 windows only and
reports on Wayland that the compositor's copy of the window cannot be
read). Repeated GPU frames (five or more in `gl_area` and `hello_window`)
intermittently timed out; a debug trace of a hung `hello_window` run
showed five EGL swaps followed by an unanswered Wayland frame callback
for the next swap. The cause was in FDK: the GL present path left the
pacing to the driver (swap interval 1 throttles inside `eglSwapBuffers`
by waiting for a callback of the driver's own, and a compositor
withholding it blocked the event loop in the swap) where the CPU path
paces itself with FDK's own frame callback. The Wayland EGL context now
uses swap interval 0 and the GL path asks for the frame callback before
every swap and queues the damage while one is owed
(src/platform_wayland.c); the mock compositor asserts that pacing on the
wire. On 2027-01-02 at commit `7bec899`, in the same native labwc
session, `FDK_RENDER=gpu gl_area_probe --backend wayland` reported 0
failures and one expected SKIPPED (the compositor's copy cannot be read
on Wayland); `gl_area` ran 300 GPU frames five times, exiting 0 in all
five runs (6.89–6.99 s); and the user confirmed the pause/resume button
stops and resumes the triangle on screen while stdout printed
`gl area: paused` / `gl area: resumed`.
The Wayland mock compositor offers no EGL, so the probe reports a skip
there. The example's pause/resume button originally did not fire because
its event loop never called `fdk_widget_dispatch`; it does now, and the
mock's `glarea` scenario clicks the button twice (the example prints
`gl area: paused` and `gl area: resumed`; the scenario fails on the old
loop). The area's input hook itself passes in the probe.

## Colour spaces

The canvas works in sRGB: every `fdk_color` is an sRGB value (8 bits per
channel, straight alpha) and that is what every present path shows.
`fdk_color_in` brings a colour described in another space into it and
`fdk_image_convert` rewrites an image's pixels into it
([colour spaces example](../examples/color_spaces.c)).

| Space | Primaries | Transfer function |
|---|---|---|
| `FDK_COLOR_SRGB` | BT.709 | sRGB curve (the canvas's own) |
| `FDK_COLOR_LINEAR_SRGB` | BT.709 | none (linear light) |
| `FDK_COLOR_DISPLAY_P3` | DCI-P3 D65 | sRGB curve |
| `FDK_COLOR_ADOBE_RGB` | Adobe RGB (1998) | pure gamma 2.19921875 |
| `FDK_COLOR_REC2020` | BT.2020 | pure gamma 2.4 (BT.1886) |
| `FDK_COLOR_REC2100_PQ` | BT.2020 | SMPTE ST 2084 (PQ), 0..1 = 0..10,000 cd/m² |

Conversion runs in double precision: the transfer function decodes to
linear light, a matrix derived from the two spaces' primaries and white
points (all D65) maps the chromaticity, the result is clipped to the sRGB
gamut channel by channel and encoded with the sRGB curve. Display P3
shares sRGB's curve and white point, so greys are identical in both and
only saturated colours differ; Adobe RGB and Rec. 2020 use other curves,
so their encoded mid-grey is not sRGB mid-grey.

* **Gamut:** a colour outside the sRGB gamut becomes the nearest sRGB
  colour channel by channel. That can shift its hue (a half-strength
  Rec. 2020 green, linear (−0.111, 0.215, −0.019), becomes (0, 128, 0)).
  There is no perceptual gamut mapping.
* **HDR:** `FDK_COLOR_REC2100_PQ` is tone mapped for an SDR output. Linear
  light is scaled so that the diffuse white of ITU-R BT.2408 (203 cd/m²)
  is sRGB white; anything brighter clips to white and its detail is
  lost — an 8-bit SDR canvas has no headroom. 100 cd/m² becomes sRGB 186.
  The map is not reversible: `fdk_color_out` refuses the PQ space.
* **Output:** on Wayland a compositor with the colour management
  protocol is told the colour space of every window (the next section);
  X11 and Windows show the canvas as sRGB, and Windows' advanced colour
  is not implemented.

Verification: `tests/color_regression.c` checks the sRGB identity, the
sRGB curve's linear toe, the primaries of Display P3, Adobe RGB and
Rec. 2020 (each clips to the sRGB primary of its hue), in-gamut colours
against values computed independently from the published primaries and
curves (for example Display P3 (0.9, 0.5, 0.2) is sRGB (245, 121, 13)),
the grey of each space, white and black in every space, the PQ code of
diffuse white (0.5806) and of 100 cd/m² (sRGB 186), round trips within a
quantisation step, image conversion with alpha preserved, the refused
arguments, and the canvases in a space below.

### Canvases in a colour space

A canvas can store its samples in a colour space other than sRGB:
`fdk_canvas_create16_space` makes one, and a window made with
`fdk_window_desc.color_space` has one for its canvas when the compositor
shows that space (`fdk_window_color_space` says which it got). The
samples are 16 bits per channel in that space, and every sRGB source
drawn into the canvas is converted into the space as it is drawn, through
linear light and the primaries' matrices: an `fdk_color` fill, stroke or
gradient stop, text (the LCD blend per channel on the converted colour),
an 8-bit picture, the samples of a 16-bit picture, a shadow's edge (its
linear-light blend runs in the space). The same drawing therefore has
the same colours on a display of that space, and the canvas holds what
sRGB cannot:

* `fdk_canvas_fill16` takes a colour as components (0..1) of a space and
  converts it into the canvas's; on a canvas in Display P3 the P3 red
  (1, 0, 0) is stored as such, where `fdk_color_in` would clip it to the
  sRGB red.
* `fdk_canvas_draw_image16_as` draws a 16-bit picture whose samples are
  read as components of a space and converted into the canvas's; a
  Rec. 2020 picture on a Display P3 canvas keeps what the two spaces
  share and clips the rest to P3's gamut, channel by channel.

Blends, layers, opacity and the blur act on the samples in the space
(blending is in the encoded values, as on the sRGB canvas). The
non-separable blend modes keep their sRGB luminance coefficients, and a
blur on a PQ canvas runs on the encoded samples, which is not a blur in
light. Two limits, documented rather than hidden.

`fdk_canvas_pixels` of such a canvas returns the samples converted to
sRGB (clipped channel by channel; PQ tone mapped as `fdk_color_in`
does), and `fdk_canvas_write_ppm`, `fdk_canvas_save_png` and the other
file writers write that view. The samples themselves are
`fdk_canvas_pixels16`, `fdk_canvas_to_image16` and
`fdk_canvas_save_png16`, in the canvas's space. Converting a source
costs per pixel (a decode table, a 3×3 matrix and a curve per channel),
so text and pictures draw several times slower than on an sRGB canvas;
fills, strokes and gradients convert their colours once per draw.

Verification: `tests/color_regression.c` (`test_wide`) checks the P3
red as samples (65535, 0, 0) and its sRGB view (the sRGB red), the sRGB
red drawn on a Display P3 canvas (0.9175, 0.2003, 0.1386 by the
primaries' matrices: samples 60128, 13126, 9081, the same as
`fdk_color_out`), six sRGB colours through each of four spaces and back
within a level, an 8-bit picture's red converted, a Display P3 and a
Rec. 2020 picture on an sRGB canvas (both clip to red) and on a P3 one
(the P3 red stays), `fdk_canvas_fill16` on an 8-bit canvas equalling
`fdk_color_in`, sRGB white on a PQ canvas as the code of 203 cd/m²
(38055), a PQ fill above diffuse white shown as white by the view, and
the refused arguments.

### Colour management on Wayland

On a compositor that offers `wp_color_manager_v1` FDK binds it and
tells it the colour space of every window's surface: an image
description per space (parametric: the named transfer function and
primaries), shared by the surfaces that show it, with the perceptual
intent. An ordinary window is described as sRGB; a window created in a
wider space (above) is described in that space and its samples are
shown as they are, 8 bits per channel of the space, so the compositor
maps and tone maps them for each output. The compositor must advertise
the parametric creators and the space's names for the window to get the
space; otherwise the window is the sRGB one and `fdk_window_color_space`
says so — the application draws the same either way, and a colour
outside sRGB clips. Such a window draws through the canvas, never
through GL. The first frame of a window waits for the compositor's
answer to its description (one round trip at creation).

`fdk_window_output_color` reports an output's colour space as the
compositor describes it: the FDK space when the description is one FDK
knows (sRGB, linear sRGB, Display P3, Adobe RGB with a 2.2 gamma,
Rec. 2020 with BT.1886, Rec. 2100 with PQ), the compositor's own names
(the protocol's enums) and the luminance range it reports, and whether
the transfer function is HDR (PQ or HLG). A description FDK does not
know is reported with its names and `FDK_COLOR_COUNT`. Without the
protocol the call fails, naming the reason. The description is read
when the output is bound and again whenever the compositor says it
changed.

Verification: the mock compositor's `color` scenario
(`tests/clients/color_probe.c`) offers the protocol with two outputs
(Display P3, 0.5..600 cd/m²; BT. 2020 with PQ, 0.005..1,000 cd/m²) and
checks the wire: the manager bound and its supported sets read, one
description per space (Display P3 and sRGB, no others), the P3 window's
surface described with primaries 9 and transfer 9 at intent 0, an sRGB
window's with 1 and 9, the two outputs' descriptions read through
`get_information`, and the committed buffer's bytes — the P3 red as
(255, 0, 0), the sRGB red converted as (234, 51, 35), a grey unchanged —
which an sRGB buffer could not hold. A window asked for Rec. 2020 on a
compositor that does not advertise BT.1886 stays sRGB. **What this does
not verify:** that a real compositor accepts the descriptions, and what
a wide-gamut or HDR display shows — those need the hardware (see
docs/STATUS.md). [wide_canvas.c](../examples/wide_canvas.c) shows a
Display P3 window with the fallback drawn honestly on other systems.

## Canvas performance

`tests/clients/perf_canvas.c` measures the immediate-mode canvas under
fourteen workloads: 20,000 small opaque, translucent and half-opacity
rectangles, 20,000 rectangles under a multiply blend, 20,000 rectangles
behind a clip, 200 full-canvas rectangles, a 2,000-point star polygon
fill, a 500-segment stroke of width 3, 2,000 rounded boxes, a 200-character
text run drawn 100 times (glyph cache warm), a 256×256 image scaled to
400×400 twenty times, a full-canvas gradient in a rounded box twenty
times, five blurred shadows, twenty layers of fifty rectangles popped at
half opacity, and the damage bookkeeping that all of them feed. Every
workload draws on a fresh 800×600 canvas from a fixed seed, with one
warm-up pass and five measured passes; the self-test runs it and logs the
medians.

Measured in the sandbox (GCC 14.2, `-O2`, the AVX2 fill kernels selected
by `fdk_init`, Xvfb; the canvas is drawn by the CPU, so the display's
software rendering does not enter). "Before" is the library at
`8e47957` built from a clean export; "after" the tree of this change; each
value is the best median of three runs.

| Workload | Before (ms) | After (ms) | Speed-up |
|---|---|---|---|
| `rects_opaque` | 0.90 | 0.91 | 0.98x |
| `rects_alpha` | 5.95 | 7.06 | 0.84x |
| `rects_blend_multiply` | 24.88 | 11.92 | 2.09x |
| `rects_clipped` | 0.26 | 0.28 | 0.91x |
| `big_rects` | 11.60 | 11.94 | 0.97x |
| `path_fill_2000pts` | 24.62 | 24.55 | 1.00x |
| `stroke_500segs` | 16.84 | 16.87 | 1.00x |
| `repeated_round_boxes` | 4.45 | 4.63 | 0.96x |
| `text_100runs` | 1.90 | 1.97 | 0.97x |
| `image_scaled` | 151.09 | 75.47 | 2.00x |
| `gradient_round_box` | 141.19 | 135.78 | 1.04x |
| `shadow_blur16` | 23.38 | 22.57 | 1.04x |
| `layer_opacity` | 246.97 | 19.88 | 12.43x |
| `rects_opacity_half` | 20.32 | 19.38 | 1.05x |

What changed, with the pixels unchanged (the compositing, transform, art,
scene, path, desktop and animation regressions pass):

* **Drawing inside a layer.** A layer installs an integer translation as
  the canvas transform, so every primitive drawn into a layer went through
  the general transformed path, which samples coverage at sixteen points
  per pixel. Under an integer translation (a layer, or a translate by whole
  pixels) the axis-aligned primitives — rectangles, lines, pixel lines,
  boxes, circles, gradients, shadows and images — now shift their
  coordinates and take their direct path, as text already did. This is the
  twelve-fold gain of the layer workload.
* **Blend modes over an opaque backdrop.** An opaque source at full
  opacity over an opaque backdrop is the blend function alone (the
  Porter-Duff factors and the result alpha are exactly 0 or 1), so the
  general formula's three divisions per pixel are skipped; the value is
  the same.
* **Scaled images.** The horizontal sampling footprint of each column and
  the row weights of each row are computed once per draw instead of once
  per pixel.
* **A layer popped at a constant opacity.** For opaque layer pixels over
  an opaque backdrop the source and backdrop factors are the same for
  every pixel of the pop; their products with every channel value are
  computed once per pop and looked up.

* **The gradient with opaque stops.** The colour at a point of such a
  gradient does not depend on the pixel's coverage (the two stops
  interpolated in linear light), so it is evaluated per pixel without
  the general blend, and a fully covered pixel takes it directly; only
  the edge pixels blend it with their coverage (141 → 67.5 ms for
  `gradient_round_box`, the pixels unchanged). Translucent stops keep
  the general path.

Not changed then: the path fill and stroke, the translucent rectangle
blend (integer, per pixel) and the text run (glyph cache).

Measured again on 2027-01-02 against Qt's painter (below), with "before"
the library at `139f043` and "after" the tree of the four changes that
follow; each value is the best median of three runs under Xvfb with the
AVX2 kernels selected:

| Workload | Before (ms) | After (ms) | Speed-up |
|---|---|---|---|
| `path_fill_2000pts` | 24.60 | 8.87 | 2.77x |
| `stroke_500segs` | 16.84 | 2.97 | 5.67x |
| `image_scaled` | 77.14 | 47.47 | 1.62x |
| `gradient_round_box` | 70.93 | 25.89 | 2.74x |
| `layer_opacity` | 19.81 | 19.62 | 1.01x |
| `shadow_blur16` | 24.55 | 24.52 | 1.00x |
| `rects_opacity_half` | 20.92 | 20.77 | 1.01x |

The other seven workloads are within a tenth of a millisecond of their
values above. What changed, with the pixels unchanged (a gallery of
random fills and strokes with curves, every join and cap, a
3,000-segment star and a 4,000-segment spiral; one of gradients; one of
scaled draws — each byte-identical to the library before the change —
and the path, pathops, transform, art, scene, composite, canvas16 and
image_async regressions, under the sanitizers too):

* **The gradient's span kernel** (src/simd.c). A gradient with opaque
  stops over fully covered pixels takes its colour from a kernel
  selected like the fill kernels: the scalar operations (multiply, add,
  divide, clamp, lerp, scale, truncate, the table read) four lanes at a
  time under AVX2, so the result is identical; a radial gradient squares,
  adds and takes the vector square root. The rim of the box, translucent
  stops, a compositing layer and the 16-bit canvas's edge keep their
  paths. The kernel went from 6.7 to 2.6 ns a pixel; what remains is the
  exact double division and the three table reads per pixel.
* **The path fill's active edge table** (src/path.c). The scanline fill
  examined every edge on each of the four sample lines of every scanline
  and sorted each line's crossings with `qsort`. The edges are now
  bucketed by the sample line that first reaches them, join an active
  list as the lines advance and leave it once a line has passed their
  lower end; the list stays sorted by the crossing of the line before,
  so an insertion sort with a few moves orders each line. A span's wholly
  covered pixels take their quarter directly. A stroke's cost was its
  outline's fill (16.5 of 16.9 ms; the outline itself takes 0.4 ms).
* **Scaled images** (src/image.c): the horizontal weight of each tap is
  computed once per column (as the vertical ones were per row), the
  compositing state is read once per draw, and an opaque pixel with no
  compositing state is stored as it is.
* **Layer pops** (src/composite.c): under the operators that keep the
  backdrop where the layer is transparent, a pop walks the bounding box
  of the layer's damaged pixels instead of the whole layer, and keeps
  the layer's buffer for the next layer (zeroed when it is taken). An
  empty 700×500 layer pushed and popped went from 0.23 to 0.03 ms; the
  `layer_opacity` workload damages most of its layers, and its cost is
  the pop's exact double blend at half opacity (about 3 ns a pixel).

### Against Qt's painter

Qt's painter on a `QImage` is the reference (PyQt5 5.15, test-only:
[tests/qt_canvas.py](../tests/qt_canvas.py); the toolkit neither links
nor loads Qt). A fixed scene ([canvas_scene](../tests/clients/canvas_scene.c))
comes out the same from both: the flat colours of an opaque box, of a
half-transparent box over white (127, 127, 255) and of a filled star,
the extents of a one-pixel line, of an anti-aliased diagonal stroke, of
a 2,000-point star, of a text run (within a pixel) and of a box seen
through a circular clip. The gradient differs by design: FDK interpolates
the stops in linear light (the midpoint of red and blue is 187, 0, 188),
Qt in sRGB (127, 0, 128). The self test compares the scene whenever
PyQt5 is installed.

The workloads above, timed the same way on both (this sandbox, the
AVX2 kernels; Qt's calls go through Python, under 10 ms of a workload):

| Workload | FDK (ms) | Qt (ms) | FDK / Qt |
|---|---|---|---|
| `rects_opaque` | 0.9 | 41.8 | 46x faster |
| `rects_alpha` | 7.1 | 44.9 | 6.3x faster |
| `rects_blend_multiply` | 11.6 | 51.5 | 4.4x faster |
| `rects_clipped` | 0.3 | 37.1 | 135x faster |
| `big_rects` | 8.9 | 23.2 | 2.6x faster |
| `path_fill_2000pts` | 8.9 | 726.8 | 82x faster |
| `stroke_500segs` | 3.0 | 6.7 | 2.3x faster |
| `repeated_round_boxes` | 4.6 | 7.4 | 1.6x faster |
| `text_100runs` | 2.1 | 4.2 | 2.0x faster |
| `image_scaled` | 47.5 | 88.4 | 1.9x faster |
| `gradient_round_box` | 25.9 | 5.0 | 5.1x slower |
| `layer_opacity` | 19.6 | 7.6 | 2.6x slower |
| `rects_opacity_half` | 20.8 | 49.0 | 2.4x faster |

(Qt has no shadow primitive; both sides measured on 2027-01-02, Qt
through Python with under 10 ms of a workload in calls.) Two workloads
stay behind Qt. The gradient: Qt interpolates 8-bit sRGB from a
1,024-entry colour table, one index and one load a pixel, where FDK
interpolates the stops in linear light and evaluates every pixel in
double precision exactly (the vector kernel above is what keeps it at
five times rather than fourteen). The layer pop: Qt blends 8-bit
integers, FDK its exact double formula, which a pop with a mask or
another operator uses too (KNOWN.md gap 9).

(Qt has no shadow primitive.) The gradient gap led to the fast path
above; what remains is the per-pixel colour in scalar code where Qt
fills vectorized spans — the gradient's vector kernel is open.

## Text shaping and OpenType features

Text is drawn through one shaper, the built-in engine in
`src/otlayout.c`: the characters through the cmap, then the font's own
`GSUB` substitutions and `GPOS` adjustments, then the legacy `kern`
table when GPOS positions nothing. `fdk_set_shaper` and its values stay
in the API and every value selects this engine; the HarfBuzz bridge
(libharfbuzz loaded at run time) was retired once the comparisons with
libharfbuzz passed — libharfbuzz is outside the dependency rule, and
it is now the reference of the test suite only (`tests/hbref.h` loads
it there, never the library). The Arabic and Indic pre-shaping and the
bidi reordering of the text pipeline run before the shaper.

The built-in engine applies the font's default features — `ccmp`,
`locl`, `rlig`, `liga`, `clig`, `calt`, and `isol`, `fina`, `medi`,
`init` (with `stch`, `fin2`, `fin3`, `med2`, `mset`) for the Arabic
and Syriac shaper, each feature in a stage of its own; `mark`, `mkmk`,
`curs`, `kern` and `dist` in GPOS — and the features set with
`fdk_font_set_feature`: a value of 0 switches a default off, 1
switches a feature on (`salt`, `ss01`…), a value above 1 picks that
alternate of an alternate substitution. `fdk_font_features` lists what
the font defines for a script. Features resolve through the script of
the run (from its letters: `latn`, `arab`, `deva`, `cyrl`, `grek`, `hebr`,
the Indic scripts, `thai`, `lao`, `kana`, `hang`, `hani`), the font's
default language system, and the feature's lookups in order.

Implemented: GSUB types 1 (single), 2 (multiple), 3 (alternate), 4
(ligature), 5 (context) and 6 (chaining context) in formats 1, 2 and 3,
7 (extension) and 8 (reverse chaining single); GPOS types 1 (single
adjustment), 2 (pair adjustment, both formats), 3 (cursive), 4 (mark to
base), 5 (mark to ligature), 6 (mark to mark), 7 (context), 8 (chaining
context) and 9 (extension). Every offset is checked against its table;
a substituted glyph id must exist in the font; a malformed table shapes
as if absent.

`GDEF` is read: the glyph classes (base, ligature, mark, component),
the mark attachment classes and, from version 1.2 on, the mark
filtering sets. They drive the lookup flags as in HarfBuzz: a lookup
with IgnoreBaseGlyphs, IgnoreLigatures or IgnoreMarks passes over that
class in every input, backtrack and lookahead sequence and among the
components of a ligature (so `f` + mark + `i` still ligates when the
lookup ignores marks); a lookup with a mark attachment type sees only
the marks of that GDEF class; a lookup with a mark filtering set only
the marks of that set. Without GDEF classes a glyph is a mark when its
character is a combining mark or it has no advance.

The shapers follow HarfBuzz 10.2 script by script. The script of a run
comes from its letters (`src/script_ranges.inc`, generated from
Unicode's `Scripts.txt`), and the OpenType script tags the font's GSUB
and GPOS are asked for follow HarfBuzz's rule (the Indic scripts'
`dev2`-style tags before the old ones, `mymr` only as `mym2`, `lao `,
`yi  `, `nko `, `vai ` and `kana`; then `DFLT`, `dflt`, `latn`).

The cursive scripts (Arabic, Syriac and the others with Unicode joining
types, `src/arabic_joining.inc`) take their contextual forms the way
HarfBuzz's Arabic shaper gives them: the joining types of the
characters decide whether a letter is isolated, final, initial or
medial (a dual-joining letter joins the nearest non-transparent
character on either side when that character has a joining edge
there; a right-joining one joins only towards the preceding character,
a left-joining one only towards the following), the Syriac alaph and
the letters after a dalath rish take the second and third final or the
second medial form (`fin2`, `fin3`, `med2`), and the font's `isol`,
`fina`, `init` and `medi` lookups then apply only to the glyphs with
that form. The forms come before the ligatures defined on them, so the
lam-alef ligatures (`rlig`) form: DejaVu Sans shapes سلام عليكم into
the same glyphs and advances as HarfBuzz. A font whose GSUB has none
of the joining features shapes through the presentation forms its cmap
has (`src/arabic_fallback.inc`, generated from the Unicode character
names): a letter takes the glyph of its form's presentation-form
character, lam with alef and shadda with a vowel mark ligate — Unifont
shapes لا into one glyph as HarfBuzz does. The Syriac stretch (`stch`)
spreads the tiles a multiple substitution makes of the abbreviation
mark over the word after it (the fixed tiles at its ends, the repeating
ones copied to fill the width), as HarfBuzz's Arabic shaper positions
them (FreeSans). The Mongolian variation selectors take the form of
the letter before them.

The Indic shaper (`src/shaper_indic.c`) forms the syllables of the
Devanagari, Bengali, Gurmukhi, Gujarati, Odia, Tamil, Telugu, Kannada,
Malayalam and Sinhala scripts as the specification says: the dotted
circle before a broken cluster, the dead consonants restructured
(`rphf`, `pref`, `half`, `post`, `blws` forms in their stages), the
pre-base matras reordered to the start of their cluster with the
reph, the vowel constraints with their dotted circle, the marks
zeroed by GDEF early and placed by the fallback positioner when the
font has no mark positioning. The Universal Shaping Engine
(`src/shaper_use.c`) covers the 84 other scripts of its
table (from Tibetan, Mongolian and Sinhala through the Philippine,
Torres Strait and Tai scripts to Ahom, Toto and Kirat Rai), with the
Arabic joining of the scripts that have it (Adlam, Hanifi Rohingya,
Mandaic, Mongolian, NKo, Old Uyghur, Phags-pa, Sogdian and the others)
in place of the syllable positions; Khmer and Myanmar
have their own syllable machines. Thai and Lao decompose the sara am
and shape a font without GSUB for the script through its PUA glyphs;
Hangul composes the jamo to the syllables the font has (the jamo left
apart take `ljmo`, `vjmo`, `tjmo`) and keeps the tone marks with
their syllable; Hebrew swaps a patach or qamats before a sheva or
hiriq with the meteg that follows (the sheva reads first), composes
the presentation forms with dagesh when the font has no mark
positioning under `hebr`, and takes GPOS from a script system of its
own only.

Marks: a combining mark composes with the glyph before it into one
glyph when the composed character exists and the font has it (`á`,
as HarfBuzz composes); a character the font lacks is drawn through its
canonical decomposition when it has one (DejaVu Sans Mono has no ế and
draws e, circumflex and acute). Otherwise a mark stays a glyph of its
own and the font's mark positioning moves it so that its anchor meets
the anchor of the glyph it attaches to: the nearest glyph before it
that is not a mark (mark to base, and mark to ligature, where a mark
that followed one component of a ligature the shaper formed attaches
to that component and any other mark to the last), or for a mark the
nearest mark before it that belongs to the same base or ligature
component (mark to mark). The forms and the ligature components are
tracked through the substitutions. Every mark's advance is zeroed
after positioning (fonts nearly always set one; a spacing mark or a
glyph the font lacks has another); a font without mark positioning
keeps the marks where their advances put them. An attached mark joins
its base's cluster (the grapheme's first character), whether or not
it attached. A cursive attachment (`curs`) joins the exit anchor of a
letter to the entry anchor of the next one over the glyphs the lookup
ignores: the advance arithmetic follows the text direction, the
attached glyph is the one the sub-table's RightToLeft flag names, and
a glyph that hung from another one hands its old chain over, so the
chain stays a tree (Noto Nastaliq Urdu's cascading line comes out as
HarfBuzz places it). A font without mark positioning places its marks
by their ink over their base (`src/mark_fallback.c`): centred, left or
right, under or over as the mark's combining class says (the classes
as HarfBuzz modifies them: the Hebrew points below, the Arabic vowels
above and below, the Thai and Lao signs by their character), stacked
by class a sixteenth of the em apart; a right-to-left run measures
from the base's origin rightwards. Device tables are read for their
size only.

Language systems: `fdk_font_set_language` takes a BCP 47 tag ("mk",
"tr", "zh-Hant"), maps it to the OpenType language system tags of the
registered list (the common languages; a tag the list lacks selects the
default system) and resolves the font's `locl` feature through it: DejaVu
Sans draws the Cyrillic б the Macedonian way under "mk" and the Serbian
way under "sr". The language is also given to libharfbuzz.

Verification: `tests/otlayout_regression.c` compares the built-in
engine with libharfbuzz (shaped through `tests/hbref.h` from the same
font file, at the same pixel size and language) on DejaVu Sans, DejaVu
Serif, Liberation Sans and Liberation Serif: ligatures (`fi`, `fl`,
`ffi`), kerning pairs, a
sentence, and a corpus of stacked marks, marks between ligature
components, Greek and Cyrillic marks, Vietnamese and Arabic — the glyph
ids and clusters are identical and the advances and offsets agree
within 1/64 px (the built-in engine rounds the advance and the
adjustment separately). It also checks `liga` and `kern` switched off
and on again, the feature list, `salt` changing glyphs, the shaper
switch, the composition of a base and a mark (`á`, `Å`), the glyphs
under a language (`mk`, `sr`), and that a `GSUB` or `GPOS` table
overwritten with four patterns of garbage (all ones, zeros,
pseudo-random, a counter) still shapes glyphs inside the font. The
probe `tests/clients/otl_compare.c` runs the corpus of 86 script
groups (several strings each: letters with every vowel sign and
consonant sign, words, the marks stacked) over every installed font
and prints the fonts that differ. The 2027-01-01 run over this machine's
2,466 TTF and OTF files found 2,427 agreeing with libharfbuzz on every
string of every script they cover — glyph ids, clusters, advances and
offsets — including the unifont samples (the presentation forms), Noto
Nastaliq Urdu Regular (cursive attachment with vertical offsets) and
FreeSans (the Syriac stretch). The 39 that differed were 36 Noto Looped
Thai UI faces (one Thai string, a glyph id: 0 against HarfBuzz's 69),
the two DejaVu Sans Bold Oblique faces (two Hebrew strings each, mark
positions two units apart), and Noto Nastaliq Urdu Bold, whose four
positions differed on one of the twelve strings of the first group
(KNOWN.md). Both causes were fixed — the legacy-Thai fallback's PUA
look-up took glyph 0 for a glyph of the font, and an anchor of format 2
was read through its contour point. The 2027-01-02 rerun over all 2,466
fonts found every script in agreement with every covering font: 0 glyph,
cluster or position differences. A variable font is also shaped at its
instances (every axis alone at its ends and in the middle, all the axes
at their ends, each pair of axes at its ends): no variable font is
installed on this machine, so the rerun reported 0 variable fonts,
0 instances and 0 agree (an earlier run's two installed variable fonts
agreed on all 15 instances). The probe shapes at the
pixel size set in libharfbuzz too (`hb_font_set_ppem`), as the toolkits
set it from FreeType's size, so the hinting device tables are compared.
The shapers without a reference font on the machine are checked
against generated fonts: [indic_regression](tests/indic_regression.c)
on `tests/gen_indic_font.py`'s (the reordering and ligatures of the
Devanagari syllables, the vowel constraints), and
[use_regression](tests/use_regression.c) on `tests/gen_use_font.py`'s
and `tests/gen_arabic_fallback_font.py`'s (the Hangul syllables and
tone marks, the Sogdian joining, the Mongolian selectors, the
Khudawadi constraint, the Sundanese spacing mark, the Hebrew mark
order, presentation forms and fallback placement, the Arabic mark
propagation, the Syriac forms and stretch, the Arabic fallback).
[fallback_regression](tests/fallback_regression.c) covers the mark
placement of fonts without mark positioning.
[vargpos_regression](tests/vargpos_regression.c) covers the device
tables of GPOS on [a generated variable font](tests/gen_vargpos_font.py)
with two axes: the VariationIndex tables (the deltas of the item
variation store of GDEF 1.3 at the font's coordinates) in a pair
adjustment, a single adjustment and the anchors of mark attachment,
and the hinting tables (deltas keyed by the pixel size, formats 1 to
3); the hand-computed values are checked and every glyph's placement
and advance is compared with libharfbuzz's on six strings (kerning,
placements, single adjustments, marks on a base with anchors of
format 3 and of format 2) at three pixel sizes and six coordinates of
the two axes, all agreeing. (An anchor of format 2 names a contour
point of the glyph, where the hinted glyph would carry the anchor;
HarfBuzz's own font functions give no contour points and FDK draws
unhinted, so both take the anchor's coordinates.) The fixture once carried an
`fvar` header whose instance size broke the specification's
`axisCount * 4 + 4`: libharfbuzz rejected the axes and compared the
default instance only, which hid a fault in the region evaluation of
item variation stores — an axis without a peak (`start = peak = end =
0`) had made a region drop out whenever that axis's coordinate was
not the default, losing the deltas of single-axis regions in
multi-axis fonts (on the two-axis Inconsolata, four of ten instances
disagreed with libharfbuzz, every advance at the axes' maxima 640
against 1280). Now such an axis leaves the region alone whatever the
coordinate, as in libharfbuzz and FreeType, and
[vvar_regression](tests/vvar_regression.c) compares the vertical
metrics with libharfbuzz at six coordinates of two axes for real.
[win1256_regression](tests/win1256_regression.c) covers the Arabic
fonts Windows shipped before Unicode cmaps (Traditional Arabic,
Simplified Arabic and their kin): glyphs numbered after the code page
and no GSUB, which HarfBuzz shapes on Windows through a hand-coded
table of substitutions. A font is one of them when alef, lam, alef
maksura, yeh and sukun map to the glyphs 199, 225, 236, 237 and 250;
then the positional forms, the lam-alef ligatures and the ligatures
of shadda with a vowel mark come from [a table of the same glyph
numbers](src/arabic_win1256.inc) (generated by
[gen_arabic_win1256.py](tests/gen_arabic_win1256.py)), applied in
HarfBuzz's order. A generated font of that layout
([generator](tests/gen_arabic_win1256_font.py)) is checked by hand on
24 strings and against a build of libharfbuzz with the fallback
switched on (it is compiled for Windows only; the test compares when
the installed library has it and says so otherwise): all agree. A copy
of the font that misses one detection glyph stays unjoined.
Two faults of the shaper were found on the way, on installed fonts: a
`ccmp` that takes a letter apart and puts it together again lost the
letter's joining form (Noto Naskh Arabic's alef with hamza above or
below never took its final form, and its lam-alef ligature never
formed; the form now travels with the glyph's parts, as HarfBuzz
carries it), and the advance of a mark over a glyph without extents
was shifted back in right-to-left runs, where HarfBuzz adjusts no
offset. The corpus of the sweep has a string of the hamza alefs after
joining letters now.

## Font fallback

A font maps the characters it was made for; the others come from fallback
fonts, tried in this order: the explicit list of `fdk_font_set_fallbacks`,
then the system's fonts (`fdk_font_set_system_fallback`, on for every
font). A character nothing covers stays with the font itself and draws
its `.notdef`. Combining marks, variation selectors and the joiners stay
with the font of the character before them; a default-ignorable
character (a variation selector, ZWJ, ZWNJ, the byte-order mark) that
this font does not map is dropped rather than drawn from another font.
All text drawing and measuring goes through the fallbacks —
`fdk_canvas_draw_text`, `fdk_text_width`, `fdk_canvas_draw_spans` and the
widgets — so a label shows a CJK ideograph or an emoji inside Latin text
at the right width. The text is cut where the font changes; each stretch
is shaped with its own font (ligatures and kerning never reach across
fonts), and every font sits on the same baseline.

An emoji is drawn in colour when a font has it so: for the emoji blocks
by default, for any character followed by the emoji selector U+FE0F, and
in the font's own monochrome glyph when the text selector U+FE0E follows.
A colour font's own glyphs are always used (no search for another font);
its bitmaps stay decoded — the last 64 per font — so a run that repeats
an emoji decodes it once.

The system search reads each font file of the system font directories
(`FDK_FONT_PATH`, `~/.fonts`, `/usr/share/fonts`, `C:\Windows\Fonts`)
once per process, the first time a character needs a script no loaded
font covers. Only the tables the probe needs are read (the header
tables, `cmap`, `name`, `OS/2`, `CBLC`/`CBDT`); the file is remembered
by the scripts it covers (probed with one character per script), whether
it is a text face and whether it has colour emoji. A file is loaded and
kept only when it is chosen: text comes from text faces that cover the
script, the closest family first (sans, serif or mono like the asking
font, the same family brand, an upright regular weight), with a colour
glyph preferred for emoji. At most four files are loaded per question
(sixteen for a script nobody probed for), at most 32 stay loaded, and a
character no system font covers is remembered so it is not searched for
again. On this sandbox's 312 files the first question costs about
40 ms; later questions are answered from the probe results and the
loaded fonts (`tests/clients/fallback_timing`).

`fdk_font_covers` tells whether a glyph other than `.notdef` exists for
a code point; `fdk_font_for` names the font that draws it.

Colour bitmap glyphs come from the font's `CBLC` (the index) and `CBDT`
(the PNG data): the strike whose pixel size is nearest the font's (the
larger one on a tie) is chosen, the index subtable covering the glyph
is read in its format — 1 (32-bit offsets), 2 (one size and one set of
big metrics for every glyph), 3 (16-bit offsets), 4 (sparse glyphs:
glyph id and 16-bit offset pairs, one more pair for the last glyph's
end) or 5 (one size, big metrics and sparse glyph ids) — and the image
in its format: 17 (small metrics then a length-prefixed PNG), 18 (the
PNG alone, the metrics from the index subtable) or 19 (big metrics then
the PNG). The metrics place the bitmap relative to the pen and the
baseline and the PNG is decoded once per glyph and strike and kept (64
images). A glyph the font has no bitmap for draws its outline.
`emoji_layouts_regression` checks every format combination pixel by
pixel on a generated fixture in `make check`; `tests/emoji_test.c`
(with Noto Color Emoji installed) checks a real one.

Embedded bitmaps — grey ones, the `EBLC` index and `EBDT` data — are
read as FreeType reads them, since every desktop rasterizer draws them
through FreeType (`src/sbit.c`). Which strike draws follows FreeType's
size request: a font with outlines takes a strike only when the font's
pixel size (rounded) is the strike's; a bitmap-only font (no `glyf`,
`loca` or `CFF `) takes the strike nearest its size (the larger one on a
tie) and scales its bitmaps between strikes; a variable font away from
its default coordinates always draws its outlines. A glyph of the
selected strike draws its bitmap in the text colour at whole pixels
(its values are coverage: 1 bit, a set bit is ink; 2, 4 and 8 bits, the
value over the range), placed by its bearing from the pen position and
the baseline, and takes the bitmap's advance in place of the outline's.
The index subtables 1 to 5 (as above) and the image formats are read:
1 (small metrics, byte-aligned rows), 2 (small metrics, bit-aligned),
5 (bit-aligned, the metrics in the index subtable), 6 and 7 (big
metrics, byte- and bit-aligned; format 7 data with the size of
byte-aligned data is read byte-aligned, as some fonts are written), 8
(small metrics, components) and 9 (big metrics, components) — a
component's top left sits at its offset from the composite's top left
and its pixels are OR-ed in; a composite of composites works to 32
levels; a component outside the composite's box, a record cut short or
a glyph made of itself makes the outline draw (with the outline's
advance), as it does when FreeType fails. An empty bitmap (no rows)
draws nothing and keeps its advance. `EBSC` (version 2) adds strikes
scaled from others (a strike's bitmaps drawn at `ppem/substitutePpem`
per axis). `fdk_font_set_embedded_bitmaps` turns the strikes off: the
outlines draw at every size (a bitmap-only font then draws nothing).
Under a canvas transform that is not a translation a font with outlines
draws its outline; a bitmap-only font's bitmap scales as an image.

Verification: `ebdt_regression` checks the selection (exact size,
nearest, the switch, the variable font), the bitmap advance, the
composites' pixels, the empty bitmap and a cut record on a generated
fixture (`tests/gen_bitmap_font.py`: every index subtable and image
format, a strike of each depth, EBSC, a bitmap-only font), and the
self test compares every bitmap of the fixture with FreeType's
(`tests/ebdt_reference.py`, the system's libfreetype through ctypes:
36 bitmaps, pixel by pixel with their places and advances, skipped
when the library is not installed). FreeType's conversion of its 2-
and 4-bit bitmaps to 8-bit leaves the values unscaled; FDK scales them
to full coverage, as the 8-bit format's values are.
[bitmap_font.c](../examples/bitmap_font.c) shows the fixture at the
strike's size, at a size without a strike, through EBSC and with the
bitmaps off.

Verification: `tests/fallback_regression.c` finds a CJK font and a
colour emoji font through the system enumeration (skipping what is not
installed) and checks, with DejaVu Sans as the font: the font chosen for
each character, the width of `A中B` as the sum of its parts, ink where
the ideograph stands and a difference from the `.notdef` box, a colour
emoji (and the monochrome glyph after U+FE0E), a combining mark adding
no advance, measuring the same as drawing, the same through the system
search, and that a noncharacter and the controls stay with the font.
The label ellipsis probe (`tests/clients/ellipsis_probe.c`, run by the
self-test) draws 700 CJK characters and 700 emoji through the fallbacks
at every width around the clipping point.
The example `examples/font_fallback.c` draws one font's text in Latin,
Chinese, Japanese, Korean, Greek, Cyrillic, Arabic, Devanagari and emoji
rows, naming the font behind each.

## Variable fonts

A font with an `fvar` table carries axes (`fdk_font_variation_axes`: the
tag, the range and the default in design units, and the coordinate in
effect) and named instances (`fdk_font_named_instances`: a name and one
coordinate per axis). `fdk_font_set_variation` sets a coordinate, clamped
to the axis; `fdk_font_set_named_instance` sets a whole instance; the
outlines and advances follow at once. A static font has no axes and
refuses every coordinate.

The outlines come from the `gvar` table: each glyph's tuples carry
deltas for the points they name, scaled by the tuple's scalar at the
normalized coordinates, and are applied to a simple glyph's points or a
composite's component offsets before anything is transformed. A point
a tuple leaves unnamed takes the delta the `gvar` chapter infers from
the nearest named points before and after it in its contour (equal
coordinates give their shared delta, or zero when the deltas differ;
otherwise the delta of the nearer neighbour, interpolated when the
point lies between the two); the phantom points stay at zero when they
are unnamed. The advances come from `HVAR` (its index map, regions and
delta sets); a delta set index map is read as the specification and
libharfbuzz read it: a format byte, an entry format byte, then the
count — 16-bit in format 0, 32-bit in format 1, which the large fonts
use — and the entries of one to four bytes. A varied outline is rendered
without hinting (the hinting zones are the default instance's). The
coordinates are also handed to libharfbuzz.

The vertical metrics come from `vmtx` (through `vhea`'s count of long
metrics: a glyph's own, the last one for the glyphs past them, half the
em without any), `VORG` and `VVAR`, as libharfbuzz reports them
(`fdk__font_v_advance_266`, `fdk__font_v_origin_266` in the font
engine, for the vertical writing of paragraphs): the advance down the
column is the negative of the advance height with its `VVAR` delta (the
delta rounded to font units, as `HVAR`'s), or without a `vmtx` the
height of the horizontal extents; the origin's x is half the horizontal
advance and its y is `VORG`'s value with its `VVAR` delta (a float
rounding once), or without a `VORG` the glyph's top (its extent) and
its top side bearing with its `VVAR` delta, or else the ascender.
`vvar_regression` checks every glyph's advance and origin against
libharfbuzz's at six coordinates of two axes and at two sizes, with
hand-computed values, and on copies of its fixture without `VORG`,
without long metrics and without `vmtx`.

The font-wide metrics follow `MVAR`: a record maps a tag to a delta set
of an item variation store, whose regions scale the delta at the
normalized coordinates. The ascent, descent and line gap (`hasc`, `hdsc`
and `hlgp`) apply to the hhea values in the line metrics; the x and cap
heights (`xhgt`, `cpht`), the underline (`undo`, `unds`) and the
strikeout line (`strs`, `stro`) apply in `fdk_font_get_metrics`, as
libharfbuzz and FreeType apply them. A corrupt table leaves the static
values.

OpenType fonts with CFF2 outlines (the `CFF2` table) vary the same way.
A charstring's `blend` operator carries each operand's default followed
by its delta per region of the variation store's data subtable; the
deltas are scaled by the region scalars and summed onto the defaults.
The data subtable is the one the font DICT's private DICT names with
`vsindex` (0 by default), or the one the charstring's own `vsindex`
names before its first blend. The table is read like CFF — a top DICT
of a known length, no names and no charset, INDEX counts in 32 bits,
the private DICT of a font DICT at an offset from the table's start,
charstrings without a width and without `endchar`, a stack of 513
operands. A blend whose count does not match its operands, or a
`vsindex` naming no data subtable, leaves the glyph empty and the font
usable.

A version 2 `avar` table adds a delta per axis after the version 1
maps: an index map names the delta set of each axis in a variation
store (the axis's own index without a map), the store's delta is
evaluated at the mapped coordinates (in 2.14) and added to the
coordinate, which stays within −1..1 — the rule HarfBuzz applies and
fontTools' `renormalizeLocation` computes. A damaged store, index map
or axis count leaves the version 1 maps alone.

A TrueType glyph is placed by its left side bearing: when the `hmtx`
bearing differs from the x of the glyph header's box, the glyph's
points move by the difference (in a variable font together with the
delta of the first phantom point), as FreeType and HarfBuzz place it.
CFF outlines are not shifted.

Not implemented: `VVAR` (vertical metrics are not read at all). A point
list with more entries than the glyph has points repeats a point and
skips its tuple (a zero count means every point).

Verification: `tests/avar2_regression.c` draws the sparse-gvar fixture
with an `avar` version 2 table ([generator](tests/gen_varfont_fixture.py),
`--avar2`) whose store pulls the coordinate a quarter of the way back
to the default: the ink at four weights matches the plain fixture at
the equivalent weight and hand-computed edges, and libharfbuzz's
extents at the same coordinates; the named instance and four damaged
copies of the table (no store, a zero delta, a missing delta set, a
wrong axis count) complete it. The left side bearing is checked by
`varfix_regression` with a copy whose bearing differs from its box,
against libharfbuzz's placement of the same glyph.

Verification: `tests/cff2_regression.c` draws a generated CFF2 font
([generator](tests/gen_cff2_fixture.py)) whose store has two regions on
one axis in two data subtables — a rectangle with a moving edge, a
triangle whose apex moves in both directions, and the same triangle on
the region the charstring's `vsindex` names, rising no more — at the
default, half way, at four fifths and at the peak, pixel by pixel
against the design's values (fontTools' instancer gives the same
outlines) and against libharfbuzz's glyph extents at the same
coordinates; the named instance, a static copy (the blends collapse to
their operands) and a blend with a wrong count (the glyph is not drawn,
the next one is) complete it.

`tests/cff_regression.c` reads the Type 2 charstrings of a generated
OpenType/CFF font point by point ([generator](tests/gen_cff_fixture.py)),
through libharfbuzz's extents too when it loads, and then its CID-keyed
form (`gen_cff_fixture.py --cid`): two font DICTs chosen per glyph by an
FDSelect of format 3, a FontMatrix, CIDs in the charset and nested local
subrs. The second font DICT's Subrs INDEX lies 200 bytes past the end of
its private DICT — the offset is relative to the DICT's start and is not
bounded by the DICT's size, which is how Noto Sans CJK's font DICTs keep
theirs; a binder that bounds the offset by the DICT's size rejects every
font DICT with subrs and such a font draws nothing. On 2027-01-02 the
reporting machine confirmed the CJK fix in the native Wayland session:
`paragraph_regression` with
`FDK_TEST_CJK_FONT=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc`
reported 0 failures and 0 skips, `cff_regression` reported OK, and the
user saw the vertical Japanese/Chinese column including 中文 in
`examples/paragraph`.

Verification: `tests/varfont_regression.c` sets Noto Serif SC Variable
(`wght` 200–900, eight named instances) to its extreme weight and
compares the ink of `A`, `o`, `5` and `中` with the family's static
Black face (extents within a pixel, ink within 3 %; here they are
identical), compares advances with libharfbuzz at four coordinates
(it reads `HVAR` itself), checks that the ink grows and the advance
never shrinks along the axis, clamping, the named instances, and that
the default instance draws the same after a round trip.

## Text segmentation

Grapheme clusters, word boundaries, line breaks and scripts come from
the Unicode 16.0 data (`tools/gen_textseg.py` builds the tables in
`src/textseg_tables.inc` from the character database). A predicate
answers for one byte position of a UTF-8 string:
`fdk_utf8_grapheme_boundary` (a base and its marks, a Hangul syllable
of jamo, an emoji ZWJ sequence or a flag pair are one cluster),
`fdk_utf8_word_boundary` (letters across a dot, comma or apostrophe,
digits with their separators, Katakana, flags), and
`fdk_utf8_line_break_boundary` (UAX #14: after spaces, after a hyphen,
between ideographs, never inside a word, a number, a quotation or an
emoji sequence; `FDK_LINE_BREAK_CHINESE` lets a line start before the
small kana as well). `fdk_utf8_next_*` and `fdk_utf8_prev_*` step from
a byte position to the next or previous boundary (the ends count), or
return -1 for a position inside a character or a bad argument.
`fdk_utf8_script` is the ISO 15924 code of the character at a position
(`FDK_SCRIPT('L', 'a', 't', 'n')`), spaces, digits and marks taking the
script of the text around them; `fdk_utf8_next_script_run` ends the run
of one script.

The three conformance files of the character database
(`GraphemeBreakTest.txt`, `WordBreakTest.txt`, `LineBreakTest.txt`)
pass with every boundary as expected
(`tests/clients/textseg_conformance.c`; 1,093, 1,826 and 16,666
strings); `tests/textseg_regression.c` keeps a selection of them and
the API contract in `make regressions`.

## Rich paragraphs

`fdk_paragraph` lays UTF-8 text out at a wrap width: lines broken by
the Unicode rules, ordered by the bidi algorithm, aligned or justified,
with tab stops, elision and vertical writing, and a style over every
run. Fonts are borrowed and the text is copied; the layout is made the
first time it is asked for and again after any setting changes. All
positions and sizes are 26.6 pixels. See
[paragraph.c](../examples/paragraph.c).

**Model.** The text is analyzed once (grapheme clusters, scripts, line
break classes) and its embedding levels resolved for the whole
paragraph (the base direction comes from the first strong character, or
from `fdk_paragraph_set_direction`). It is then itemized into runs of
one font, one style, one script and one level, and every item is shaped
with its font's fallbacks. The lines are broken greedily at the UAX #14
opportunities (`fdk_paragraph_set_line_break_flags` passes the flags
on): each line takes the last opportunity whose content fits the wrap
width (the trimmed spaces at its end do not count); a stretch with no
opportunity that fits — a word wider than the line — is cut at the
character where it stops fitting. A newline, a carriage return and line
feed pair, U+2028 or U+2029 ends a line (the break characters belong to
no line) and a text ending in a break has an empty last line. The
spaces before a break belong to no line's content (`fdk_line_info.end`
is after the last other character) and are not drawn.

**Line boxes.** A line is as tall as the tallest font on it — the
font's own line height, ascent and descent with the hhea line gap
(`fdk_font_line_height_266`; WenQuanYi Zen Hei and Sarasa Mono SC are
installed fonts with a gap), never shorter than the tallest ascent over
the deepest descent — and the gap is leading, half above and half below
the ink (`fdk_paragraph_set_line_height` fixes the height instead and
splits its leading the same way), with an optional indent on the first
line. An empty paragraph is one line box of its font. The generated test
font (a gap of a fifth of its em) checks this on every machine. `fdk_paragraph_line` gives a line's bytes, where its content
starts (the alignment's shift and the indent), its extent along the
line, its height and its baseline. `fdk_paragraph_width_266` and
`fdk_paragraph_height_266` give the whole layout's extent.

**Alignment.** Start, center and end place a line in the wrap width;
start is the left edge in a left-to-right paragraph and the right edge
in a right-to-left one. `FDK_TEXT_ALIGN_JUSTIFY` gives the slack of
every line but the last to its untrimmed spaces, so that they fill the
width exactly; the last line (and every line of a paragraph without a
width) keeps its natural spaces.

**Tab stops.** A tab advances the pen to the next stop
(`fdk_paragraph_add_tab_stop`: left, right or center stops from the
line's start edge; a grid of 8 spaces when there are none). With a
right stop the text after the tab ends on the stop, with a center stop
it is centered on it; a stop whose text would start before the pen is
passed over for the next one, and the last stop is then taken as a left
stop so nothing overlaps.

**Elision.** `fdk_paragraph_set_max_lines` keeps that many lines and
ends the last of them in an ellipsis (`fdk_paragraph_set_ellipsis`,
U+2026 by default) at the last break opportunity that fits with it;
`fdk_paragraph_ellipsized` tells whether that happened.

**Attributes.** `fdk_paragraph_add_style` adds a style over a byte
range (a negative end means the text's end): a font (NULL keeps the
paragraph's), a foreground and a background colour (no alpha draws
none), an underline, a strikeout and a baseline rise. The latest style
covering a byte wins for that byte. The decorations are placed by the
font's metrics (`fdk_font_get_metrics`: the underline from the `post`
table, the strikeout from `OS/2`, both as offsets from the baseline,
positive down). A rise shifts the glyphs up without changing the line
box, so a raised run may reach into the leading above its line.

**Vertical writing.** `fdk_paragraph_set_vertical` turns every line
into a column, the first line rightmost. The column width is the line
height; ideographs, kana and the CJK punctuation stand upright in the
column (in their vertical forms where the font has `vert` or `vrt2`
substitutions), and everything else turns 90 degrees clockwise (the
glyphs' tops to the right) with its line box centered in the column.
An upright glyph takes its place down the column by its vertical
advance and its vertical origin sits on the column's center line at
that place — the metrics `vmtx`, `VORG` and `VVAR` give, as libharfbuzz
reports them (without `vmtx` the font's line height is the advance and
the ascender the origin's height). Line boxes, carets, hit tests and
selection boxes follow the columns.
[paragraph_regression](tests/paragraph_regression.c) shapes the
generated vertical-metrics font ([generator](tests/gen_vvar_font.py),
ideographs on its glyphs) as a column: the carets fall at the vertical
advances and libharfbuzz, shaped top to bottom, gives the same
advances.

**Carets and selections.** Every glyph has two caret positions, at its
leading and trailing edge, and an offset between two glyphs of opposite
directions has one caret place with two possible sides — the
affinity says which character the caret sticks to (`FDK_AFFINITY_AFTER`
the character before the offset, `FDK_AFFINITY_BEFORE` the one after).
`fdk_paragraph_caret_rect` gives the caret's line (one pixel thick, as
tall as its line, or as wide as its column), `fdk_paragraph_caret_line`
the line an offset is on (the offset after a line break is the next
line's) and `fdk_paragraph_selection_rects` the boxes covering a byte
range: one per visual run piece on each line the range touches, at most
`cap` of them written and the count returned.

`fdk_paragraph_hit_test` gives the offset whose caret is nearest to a
point and the side it sticks to; where two offsets share a place, the
line's own offsets come first, then the base direction's side (a
character typed there lands where the caret is drawn), then the
point's side. A point above every line (or right of every column) is
the start and one past them the end.

**Movement.** `fdk_paragraph_move_caret` moves an offset and reports
the new affinity. Left and right go to the next caret place visually:
moving right completes the glyph on the left (its trailing edge),
moving left enters the glyph on the right (its leading edge), so a
right-to-left word is walked backwards going right and forwards going
left, and the two directions pick different offsets where runs meet.
A trimmed space has no extent and is stepped over; moving off a line
goes to the neighbouring line's near end. Up and down hit-test the
caret's position on the neighbouring line; line start and end, start
and end, graphemes (`FDK_MOVE_CHAR_FORWARD` and `_BACKWARD`) and words
(`FDK_MOVE_WORD_RIGHT` and `_LEFT` stop at the start of a word or of a
punctuation segment, skipping spaces) move logically.

`tests/paragraph_regression.c` checks the model: lines and widths
against `fdk_text_width_266`, alignment and justification, the bidi
caret order and affinities, hit tests, selection boxes, movement, tab
stops, elision, line breaks, attributes and decorations as ink on a
canvas, the font metrics and vertical writing (with a CJK font when one
is installed — every system font is looked through; `FDK_TEST_CJK_FONT`
names one instead, `PATH` or `PATH,face` for a collection, and the run
fails rather than skips when it does not load) and
[hyphen_regression](../tests/hyphen_regression.c)
checks hyphenation on generated pattern sets.

The lines are also compared with the references when they are installed
([reference_layout.py](../tests/reference_layout.py), test-only):
Pango through `ctypes` and Qt's `QTextLayout` through PyQt5 lay the same
paragraphs out at 16 px DejaVu Sans — Latin, Arabic, Chinese, mixed
scripts, numbers and punctuation at several widths — and
[layout_dump](../tests/clients/layout_dump.c) prints FDK's. Pango gives
the same 42 lines of 10 paragraphs (its defaults wrap at word
boundaries, as FDK does where words fit); Qt gives the same 86 lines of
17, words longer than the line included (`WrapAtWordBoundaryOrAnywhere`,
which cuts a word to fill its line as FDK does; Pango's word-char mode
cuts such words at other places). Chinese is laid out with Noto Serif SC
as the font on every side (15 lines of three paragraphs, both
references): a fallback font for a script the font lacks is chosen by
each side its own way. Every line starts and ends at the same byte and
its width is within a pixel. The comparison found a ligature's
glyph counted twice when a long word was cut, which cut the word short
of the line's width.

### Hyphenation

Hyphenation reads Liang's patterns and cuts a word that does not fit
its line. `fdk_hyphenator_load` takes a pattern file and
`fdk_hyphenator_load_mem` its bytes; two formats are read, both as
UTF-8: TeX's (`\patterns{...}`, the `\hyphenation{...}` exceptions,
`\lefthyphenmin` and `\righthyphenmin`; the minima default to TeX's 2
and 3) and the dictionary format of hunspell and libhyphen (an encoding
name on the first line, `LEFTHYPHENMIN` and `RIGHTHYPHENMIN` lines,
one pattern per line; the minima default to 2 and 2). No patterns ship
with the toolkit: an application loads those of its language (the
`hyph-utf8` files of TeX Live, the `hyph_*.dic` of hunspell, pyphen or
LibreOffice) and the dictionary's encoding must be UTF-8.

`fdk_hyphenator_points` gives the byte offsets a hyphen may go before:
a word is a run of letters of any script, lowercased for the lookup,
with its combining marks kept on their letter; the word is wrapped in
dots and every pattern that matches a part of it whole raises the
values of the gaps between its letters (the largest value wins, so a
pattern's even digit can hold back another's odd one); a gap whose
value is odd takes a hyphen when at least the left minimum of letters
precede it and the right minimum follow it (the defaults 2 and 3 give
`hy-phen-ation`). A `\hyphenation` exception gives its points as
written, without the minima. Words with a digit are left alone, and a
word that runs on past an apostrophe (`don't`) keeps the gap at the
apostrophe closed.

A paragraph with a hyphenator (`fdk_paragraph_set_hyphenator`; the
hyphenator is borrowed) hyphenates a word only when the word does not
fit the line: the line ends at the last of the word's points whose
letters and hyphen fit, a break opportunity that fits further wins,
and the hyphen (U+2010 when the font has it, else the hyphen-minus,
shaped with the font of the letter before it) is drawn after the line
and counted in its width for alignment and justification. The line's
bytes end where the next line starts; a caret at that byte sits after
the hyphen. Hyphenation is for horizontal text; a vertical paragraph
ignores the hyphenator. [hyphen.c](../examples/hyphen.c) shows a narrow
column with and without (give it a pattern file; without one it uses a
small built-in set).

## Path operations, regions and patterns

The path operations work on the path's flattened geometry — the same
flattening the fill uses — so their answers agree with what the canvas
draws ([pathops_regression](../tests/pathops_regression.c),
[path_ops.c](../examples/path_ops.c)).

**Measurement and hit tests.** `fdk_path_length` is the length of the
flattened subpaths (a closed one includes its closing edge) and
`fdk_path_point_at` gives the point at a distance and the direction
there; `fdk_path_bounds_exact` is the true extent of the ink (the
curve control points left out, unlike `fdk_path_bounds`).
`fdk_path_hit_test` applies a fill rule to a point (a point on the
outline counts as inside) and `fdk_path_stroke_hit_test` does the same
for a stroke (its width, joins, caps and dashes). `fdk_path_intersect`
returns the crossings of two paths, each once (the ends of a collinear
overlap).

**Boolean operations.** `fdk_path_boolean` combines two filled paths
(union, intersection, difference, xor) under a fill rule and appends
the result to a path as closed polygons: the curves are flattened, every
segment is cut at its crossings with the other path (a crossing is one
pair of coordinates for both, and a vertex of one path inside a segment
of the other cuts that segment), and each piece is kept when the result
differs across it — sampled a little off either side, so a piece lying
on the other path's edge is still decided — and directed with the
inside on its winding side, so the output fills with the nonzero rule
whatever the inputs' orientations. The areas of the results match the
closed forms (two squares, the lens and crescent of two discs, a square
without a disc). Degenerate inputs (pieces that do not close) fail
with an error and leave the output unchanged.

**Regions** (`fdk_region`) are unions of rectangles held as horizontal
bands; the algebra with rectangles and other regions (union,
intersection, difference, xor) sweeps the y breakpoints of both operands
and combines their spans per stretch of rows.

**Cosmetic strokes** (`fdk_canvas_stroke_path_cosmetic`) map the path to
device space and stroke it there with width 1, so a line stays one
device pixel under any transform.

**Raster operations** (`fdk_canvas_blit`) copy a rectangle of one canvas
onto another with a bitwise combination of the 32-bit pixels (Win32's
raster operations); the destination's clip applies, the blend state
does not.

**Patterns** (`fdk_pattern`) are fill sources — a colour, a linear or
radial gradient of any number of stops, or an image — painted through
the path engine's coverage: `fdk_canvas_fill_path_pattern` and
`fdk_canvas_fill_rect_pattern`. The pattern's matrix maps pattern space
to user space; beyond 0..1 or the image the extend mode decides
(nothing, repeat, reflect, pad). Stops interpolate in premultiplied
linear light like the two-colour gradients; images are sampled nearest.

**Outlines.** `fdk_font_glyph_path` appends a glyph's outline as path
commands (un-hinted, the baseline at y = 0, y down) and
`fdk_canvas_text_path` places a text's glyphs at their advances — no
shaping: shape first and place the glyphs for complex scripts.

**Projective maps** (`fdk_matrix3`) are 3x3 matrices applied with the
homogeneous division; `fdk_matrix3_from_quad` solves the map of the unit
square to any quadrilateral, `fdk_canvas_draw_image_projective` draws
an image through one (bilinear sampling, the edges not anti-aliased)
and `fdk_path_transform_projective` maps a path by flattening its
curves. The canvas transform itself stays affine.

**Recording** (`fdk_canvas_attach_record`) copies the drawing commands a
canvas receives — shapes, paths with stroke styles, images, text, the
transform, the clip and the compositing state — and
`fdk_canvas_replay` draws them again on any canvas through the public
primitives (a replay under another transform draws the same picture
transformed). A shape helper that draws through the path engine records
itself once, not its parts.

**Vector export** (`fdk_record_export_svg`, `fdk_record_to_svg`) writes a
record as an SVG 1.1 document that other programs draw as FDK drew the
record (src/svg_export.c). The commands become elements in their order:
rectangles, the one-pixel outlines as paths through the pixel centres,
circles, lines, paths with their fill rule and stroke style (width,
caps, joins, miter limit, dashes), gradients as `linearGradient` and
`radialGradient` definitions in the user space of the group that uses
them, images as PNG data URLs, text as `<text>` with the font's family,
weight and style, its pixel height and FDK's baseline, and a shadow as
a Gaussian filter (the standard deviation √(r² + r) of FDK's three box
passes of radius r). Every change of the transform, the clip, a mask or
a layer opens a group carrying it, nested as the canvas's state was, so
a restore, a clip's or a mask's pop and a layer's pop close the groups
opened since; a layer composites with its opacity, its blend mode and
its mask image; the canvas's opacity and blend mode are per paint
(`fill-opacity`, `stroke-opacity`, `mix-blend-mode`). The document asks
for `color-interpolation="linearRGB"`, the space FDK interpolates and
composites in. What SVG cannot say is kept honest: FDK interpolates
stops in premultiplied linear sRGB, so stops that differ in colour and
alpha still interpolate differently; a Porter-Duff blend mode has no
SVG equivalent and is named in a `data-fdk-blend` attribute while the
element blends normally; a clear, which ignores the clip and the
transform, ends every open group and opens them again after it.

Verification: [export_regression](../tests/export_regression.c) exports
a scene with every recorded command and checks the document — balanced
tags, the viewBox, every element and attribute the scene needs, the
image's data URL decoding to the image's PNG, the text's escaping, the
layer's compositing attributes, a clear inside groups — and that a
missing record, a size of zero and an unwritable path fail. A second
scene of what cairo draws (shapes, a dashed stroke, a gradient, a
transformed path, a clip, a rounded clip, a mask, an image, an opacity
and a layer) is rendered by cairosvg in
[export_reference.py](../tests/export_reference.py), when cairosvg is
installed, and compared with FDK's own pixels: 121 of the 3 872 pixels
outside the gradient box differ by more than 40 levels (3.1%, all on
anti-aliased edges of circles, lines and the one-pixel outlines, where
FDK's aliased lines and its coverage differ from cairo's), and the
gradient's mid-tones by up to 73 levels because cairo does not honour
linearRGB interpolation. The regression runs clean under the
sanitizers; the `vector_export` example writes the document of a
picture with a title.

## Animation

The animation API has three layers: the frame clock that paces a window's
frames, the springs and tracks that compute values, and the players that
run a track on a clock. The timer-driven `fdk_animation` of the first
release stays as it was (a callback every 16 ms from the core timers, the
end value at once with reduced motion). [examples/animation.c](../examples/animation.c)
shows the three layers on one window.

The busy indicators of the widget set run on the frame clock by
themselves: a spinner (FDK_W_SPINNER, a ring whose bright head turns
once a second with a fading tail) and an indeterminate progress bar
(whose block slides through the trough in 1.2 s) register a frame
callback while they are on screen and give it up when they stop being
indeterminate or are destroyed; the callback sets the phase from the
clock and marks the widget dirty, so the event loop presents their
frames while it waits. Reduced motion rests the spinner; the progress
bar keeps its block moving, as GTK does. The
[display widgets test](../tests/clients/display_widgets_test.c) pumps
half a second of events under Xvfb and checks that the spinner's and
the bar's pixels change, and that the spinner's do not under
FDK_REDUCE_MOTION=1.

**The frame clock** (`fdk_window_add_frame_callback`) runs a callback once
per frame of a window, before the frame is drawn. Under Wayland the clock
waits for the compositor's frame callback of the frame before: the next
frame runs right after the previous one reached the screen, so an
animation draws exactly one frame per refresh and never queues a second
one; a compositor that does not answer within a quarter of a second
(occluded, or very slow) gets frames at the refresh rate again, and a
window the compositor reports as occluded runs no frames until it is
shown again. Under X11 and Windows nothing reports the presentation, and
the frames follow the refresh interval from the last frame's start; a
slow frame delays the next one instead of producing a burst. The interval
is estimated from the timestamps of the presentations (`time` of
Wayland's frame callback, on the monotonic clock): the shortest interval
seen is the refresh, since a slow frame spans two of them. Without
timestamps 60 Hz is assumed. The `fdk_frame_times` a callback receives
hold the frame counter, the frame's start time, when the frame before
reached the screen (0 when the platform cannot tell) and the estimated
interval (0 when unknown); `fdk_window_frame_times` returns the last
frame's times to code without a callback. The callback returns false to
remove itself; with no callback left the clock stops, so an idle window
costs nothing. After a frame ran the event loop receives a
`FDK_EVENT_TICK`, which wakes a loop blocked in `fdk_wait_event` to draw
and present the frame.

**Springs** (`fdk_spring`) are a mass on a damped spring, solved in
closed form: a step of any length is as exact as many small ones, so a
late frame changes neither the shape nor the stability, and the state is
the value and the velocity alone — a new target (`fdk_spring_target`)
keeps both and the motion continues from where it is, which is the
interruptible retargeting of a direct-manipulation interface. The
parameters are physical (`fdk_spring_set_physical`: mass, stiffness,
damping) or perceptual (`fdk_spring_set_response`: the period of the
undamped spring and a damping fraction, 0 oscillating, 1 critically
damped). The spring does not look at the reduced-motion setting: a
program that honours it sets the value to the target instead of stepping
(`fdk_spring_settled` tells when a spring has come to rest).

**Tracks and players.** A track maps a time to *n* values: a timeline of
keyframes (`fdk_track_timeline`; each key holds the values at its time and
the curve into the next key, two keys at one time make a step, outside
the keys the first and last values hold) or the two-key tween between
two value vectors (`fdk_track_tween`). *n* = 1 is a scalar animation; a
vector track animates several values on one clock — the points of a
path, the channels of a colour. A player (`fdk_player_new`, `fdk_player_play`)
runs a track on a clock — the frame clock of its window when it has one,
the core timers otherwise — and hands every step's values to its
callback, with `finished` set once at the end (at once with reduced
motion). `fdk_player_pause` and `fdk_player_play` stop and restart a
player; `fdk_player_reverse` plays the track backwards from the position
in flight (reversing again plays forward), which is how a timeline is
scrubbed back; `fdk_player_retarget` replaces the track by a tween from
the values in flight to new ones, which is the interruption that keeps a
motion continuous when its goal changes. A group (`fdk_group_new`) runs
players together or one after the other on one clock.

**Property tweens** (`fdk_tween`) animate the numeric properties of
objects through a player: a tween holds destinations for INT, DOUBLE and
BOOL properties (`fdk_tween_to`), and `fdk_tween_run` samples a tween
track from the values the properties hold now to their destinations on
the window's frame clock (or the core timers) and writes every step with
`fdk_object_set_property`, so validators, "notify" handlers and bindings
take part as in any write; an INT property receives the nearest integer,
a BOOL one turns true from half the way. Running again starts from the
values now, so a retargeted tween continues from where it is; reduced
motion writes the destinations at once. [tween.c](../examples/tween.c)
moves a ball and its opacity that way.

**Animated state machines** give a state's properties their values when
the state is entered (`fdk_state_machine_assign`) and animate the numeric
values that change on a transition (`fdk_state_machine_set_animation`
for every transition, `fdk_state_machine_animate` for the transitions of
one event or one state): the numbers tween, every other assigned value
is written at once, and so is everything under reduced motion. The
animation of the transition before is replaced; a value the next state
does not assign keeps what it reached.

**Coordinated layout changes** (`fdk_window_set_layout_animation`) make
a relayout that moves or resizes widgets draw every changed widget
between its old rectangle and the new one, all on the window's frame
clock, so a panel narrowing and the content beside it widening move
together; the widgets take input at their final rectangles from the
start, a relayout meanwhile continues from the rectangles drawn now, and
a live resize of the window is not animated. Reduced motion lays out at
once. [layout_anim_probe](../tests/clients/layout_anim_probe.c) checks
the pixels at the start, half the way and the end.

## Validation

`tests/effects_check.py` compares numerical integration to rendered pixels,
checks gradient stops, transparency, clipped groups and shadow profiles,
and compares canvas RGB with the actual X11 drawable and mock Wayland
buffer. On machines with libGL it also reads back the swapped GLX window.
The Xvfb GLX check used Mesa llvmpipe. No physical GPU was used for that
effects check and no Wayland EGL readback was tested; the GL area was
separately run on X11 with an NVIDIA GeForce GTX 1050 Ti (see
[GL areas](#gl-areas)).
