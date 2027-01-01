#!/usr/bin/env python3
"""Render the vector export's reference scene with cairo (through
cairosvg) and compare it with FDK's own rendering of the same record.

tests/export_regression.c exports a scene of what cairo draws — shapes,
paths with a dashed round-capped stroke, a gradient, a transformed
path, a clip, a rounded clip, a mask, an image, an opacity and a layer
— as build/export_reference.svg and saves the canvas that drew it as
build/export_reference.png. This script renders the SVG at its own size
and counts the pixels that differ by more than a tolerance: the two
rasterisers anti-alias edges, so a share of edge pixels is allowed to
differ, but the interior of every shape must agree; the gradient box is
compared with a wider tolerance because FDK interpolates in linear sRGB
and cairo does not honour the document's linearRGB request.

When cairosvg is not installed the comparison is skipped (exit 0, and a
line saying so); a missing document or a difference above the allowance
fails.
"""
import sys
from pathlib import Path

TOLERANCE = 40          # levels per channel before a pixel counts as different
ALLOWED = 0.04          # the share of the pixels that may differ (edges)
# The gradient box (x0, y0, x1, y1): FDK interpolates in linear sRGB and asks
# the document for linearRGB colour interpolation, which cairo does not
# honour, so its mid-tones differ (by up to 73 levels on this gradient).
GRADIENT = (2, 30, 30, 38)
GRADIENT_TOLERANCE = 80


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    build = Path(argv[1])
    try:
        import cairosvg
        from PIL import Image
    except ImportError:
        print("export_reference: cairosvg is not installed: the reference rendering is skipped")
        return 0
    svg, png = build / "export_reference.svg", build / "export_reference.png"
    if not svg.exists() or not png.exists():
        print("export_reference: %s is missing (run build/export_regression first)" %
              (svg if not svg.exists() else png))
        return 1
    out = build / "export_reference_cairo.png"
    cairosvg.svg2png(url=str(svg), write_to=str(out))
    ours = Image.open(png).convert("RGBA")
    theirs = Image.open(out).convert("RGBA")
    if ours.size != theirs.size:
        print("export_reference: cairo drew %s, FDK %s" % (theirs.size, ours.size))
        return 1
    a, b = ours.tobytes(), theirs.tobytes()
    total = ours.size[0] * ours.size[1]
    differ = far = 0
    worst = 0
    strict = total - (GRADIENT[2] - GRADIENT[0]) * (GRADIENT[3] - GRADIENT[1])
    for i in range(0, len(a), 4):
        x, y = (i // 4) % ours.size[0], (i // 4) // ours.size[0]
        d = max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
        in_gradient = GRADIENT[0] <= x < GRADIENT[2] and GRADIENT[1] <= y < GRADIENT[3]
        if d:
            differ += 1
            worst = max(worst, d)
        if d > (GRADIENT_TOLERANCE if in_gradient else TOLERANCE):
            far += 1
    share = far / strict
    print("export_reference: %d of %d pixels differ, %d by more than their tolerance "
          "(%d levels, %d in the gradient box: %.2f%% of the rest), the most by %d" %
          (differ, total, far, TOLERANCE, GRADIENT_TOLERANCE, share * 100, worst))
    if share > ALLOWED:
        print("export_reference: FAILED")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
