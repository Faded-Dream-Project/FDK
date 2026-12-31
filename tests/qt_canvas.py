#!/usr/bin/env python3
"""Qt's canvas painter (QPainter on a QImage) as the reference of FDK's
canvas — test-only, through PyQt5 when it is installed (an offscreen
QGuiApplication); the toolkit neither links nor loads Qt.

    qt_canvas.py scene OUT.rgb [FONT]
        draws the scene of tests/clients/canvas_scene.c (the same
        numbers, the same order) and writes its pixels as raw RGB;
    qt_canvas.py bench [PASSES]
        the workloads of tests/clients/perf_canvas.c on an 800x600
        image, timed: a warm-up pass and the measured passes on a fresh
        image each, the median and the minimum in milliseconds. Every
        Qt call goes through Python; the per-call overhead (a trivial
        call, measured first) and its share of a workload are printed,
        and are a few milliseconds per workload at most.

FDK_QT_PATH names a directory to import PyQt5 from when it is not on
the interpreter's path.
"""
import math
import os
import statistics
import sys
import time


_app = None


def qt():
    """PyQt5's modules and the one application of the process"""
    global _app
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
    if os.environ.get("FDK_QT_PATH"):
        sys.path.insert(0, os.environ["FDK_QT_PATH"])
    from PyQt5 import QtCore, QtGui
    if _app is None:
        _app = QtGui.QGuiApplication(["qt_canvas"])
    return QtCore, QtGui, _app


W, H = 800, 600


def scene(path, font_path):
    QtCore, QtGui, app = qt()
    img = QtGui.QImage(W, H, QtGui.QImage.Format_ARGB32_Premultiplied)
    img.fill(QtGui.QColor("white"))
    p = QtGui.QPainter(img)
    p.setRenderHint(QtGui.QPainter.Antialiasing, True)
    p.setRenderHint(QtGui.QPainter.TextAntialiasing, True)
    p.setRenderHint(QtGui.QPainter.SmoothPixmapTransform, True)
    pen = QtGui.QPen(QtCore.Qt.NoPen)
    # 1, 2
    p.setPen(pen)
    p.setBrush(QtGui.QColor(255, 0, 0))
    p.drawRect(QtCore.QRectF(20, 20, 100, 50))
    p.setBrush(QtGui.QColor(0, 0, 255, 128))
    p.drawRect(QtCore.QRectF(140, 20, 100, 50))
    # 3: a one-pixel line: a box one pixel high
    p.setBrush(QtGui.QColor(0, 0, 0))
    p.drawRect(QtCore.QRectF(20, 100, 281, 1))
    # 4
    line_pen = QtGui.QPen(QtGui.QColor(0, 0, 0), 1.0)
    line_pen.setCapStyle(QtCore.Qt.RoundCap)
    line_pen.setJoinStyle(QtCore.Qt.RoundJoin)
    p.setPen(line_pen)
    p.setBrush(QtCore.Qt.NoBrush)
    p.drawLine(QtCore.QPointF(20, 120), QtCore.QPointF(300, 200))
    # 5
    star = QtGui.QPolygonF()
    for i in range(2000):
        a = i * 2 * math.pi / 2000.0
        r = 75.0 if i & 1 else 150.0
        star.append(QtCore.QPointF(400 + r * math.cos(a), 300 + r * math.sin(a)))
    p.setPen(pen)
    p.setBrush(QtGui.QColor(0, 192, 0))
    p.drawPolygon(star, QtCore.Qt.WindingFill)
    # 6
    font = QtGui.QFont(font_path)
    font.setPixelSize(32)
    p.setFont(font)
    p.setPen(QtGui.QColor(0, 0, 0))
    p.drawText(QtCore.QPointF(20, 580), "Hello, Canvas!")
    # 7
    grad = QtGui.QLinearGradient(QtCore.QPointF(20, 450), QtCore.QPointF(220, 450))
    grad.setColorAt(0.0, QtGui.QColor(255, 0, 0))
    grad.setColorAt(1.0, QtGui.QColor(0, 0, 255))
    p.setPen(pen)
    p.setBrush(grad)
    p.drawRect(QtCore.QRectF(20, 450, 200, 50))
    # 8
    p.save()
    clip = QtGui.QPainterPath()
    clip.addEllipse(QtCore.QPointF(600, 100), 60, 60)
    p.setClipPath(clip)
    p.setBrush(QtGui.QColor(0, 0, 0))
    p.drawRect(QtCore.QRectF(500, 0, 200, 200))
    p.restore()
    p.end()
    out = img.constBits().asstring(img.byteCount())
    with open(path, "wb") as f:
        for i in range(0, len(out), 4):
            b, g, r, a = out[i], out[i + 1], out[i + 2], out[i + 3]
            f.write(bytes((r, g, b)))


# ------------------------------------------------------------- the bench ---

def fresh():
    QtGui = qt()[1]
    img = QtGui.QImage(W, H, QtGui.QImage.Format_ARGB32_Premultiplied)
    img.fill(QtGui.QColor("white"))
    p = QtGui.QPainter(img)
    p.setRenderHint(QtGui.QPainter.Antialiasing, True)
    p.setRenderHint(QtGui.QPainter.TextAntialiasing, True)
    p.setRenderHint(QtGui.QPainter.SmoothPixmapTransform, True)
    return img, p


def seeded(seed):
    """FDK's perf_canvas draws from a fixed seed; the rectangles here use
    a simple deterministic sequence of their own"""
    state = seed
    while True:
        state = (state * 1103515245 + 12345) & 0x7FFFFFFF
        yield state


def rects(kind):
    def draw(img, p):
        rnd = seeded(kind == "opaque" and 1 or 7)
        next(rnd)
        for i in range(20000):
            x = next(rnd) % (W - 8)
            y = next(rnd) % (H - 8)
            if kind == "opaque":
                p.fillRect(x, y, 8, 8, QtGui.QColor((i * 7) & 255, (i * 13) & 255, (i * 3) & 255))
            elif kind == "alpha":
                p.fillRect(x, y, 8, 8, QtGui.QColor((i * 7) & 255, (i * 13) & 255, (i * 3) & 255, 128))
            elif kind == "half":
                p.setOpacity(0.5)
                p.fillRect(x, y, 8, 8, QtGui.QColor((i * 7) & 255, (i * 13) & 255, (i * 3) & 255))
            else:  # multiply
                p.setCompositionMode(QtGui.QPainter.CompositionMode_Multiply)
                p.fillRect(x, y, 8, 8, QtGui.QColor((i * 7) & 255, (i * 13) & 255, (i * 3) & 255))
    return draw


def rects_clipped(img, p):
    rnd = seeded(11)
    clip = QtGui.QPainterPath()
    clip.addRect(QtCore.QRectF(100, 100, 600, 400))
    p.setClipPath(clip)
    for i in range(20000):
        p.fillRect(next(rnd) % W, next(rnd) % H, 8, 8, QtGui.QColor(40, 192, 96))


def big_rects(img, p):
    for i in range(200):
        p.fillRect(0, 0, W, H, QtGui.QColor((i * 5) & 255, (i * 3) & 255, (i * 7) & 255, 128))


def path_fill(img, p):
    star = QtGui.QPolygonF()
    for i in range(2000):
        a = i * 2 * math.pi / 2000.0
        r = 75.0 if i & 1 else 280.0
        star.append(QtCore.QPointF(400 + r * math.cos(a), 300 + r * math.sin(a)))
    p.setPen(QtCore.Qt.NoPen)
    p.setBrush(QtGui.QColor(40, 192, 96))
    path = QtGui.QPainterPath()
    path.addPolygon(star)
    path.closeSubpath()
    p.drawPath(path)


def stroke(img, p):
    pen = QtGui.QPen(QtGui.QColor(64, 192, 96), 3.0)
    pen.setJoinStyle(QtCore.Qt.RoundJoin)
    pen.setCapStyle(QtCore.Qt.RoundCap)
    p.setPen(pen)
    points = [QtCore.QPointF(i * (W - 1) / 500.0, 300 + 120 * math.sin(i * 0.21)) for i in range(501)]
    p.drawPolyline(QtGui.QPolygonF(points))


def repeated(img, p):
    p.setPen(QtCore.Qt.NoPen)
    p.setBrush(QtGui.QColor(40, 192, 96, 160))
    for i in range(2000):
        p.drawRoundedRect(QtCore.QRectF((i * 7) % (W - 40), (i * 11) % (H - 24), 40, 24), 6, 6)


def text(img, p):
    font = QtGui.QFont("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")
    font.setPixelSize(16)
    p.setFont(font)
    p.setPen(QtGui.QColor(0, 0, 0))
    words = "the quick brown fox jumps over lazy dogs while FDK draws text " * 5
    s = words[:200]
    for i in range(100):
        p.drawText(QtCore.QPointF((i * 3) % 100, 20 + (i * 7) % 500), s)


def image_scaled(img, p):
    src = QtGui.QImage(256, 256, QtGui.QImage.Format_ARGB32_Premultiplied)
    for y in range(256):
        for x in range(256):
            src.setPixel(x, y, QtGui.QColor((x * 7) & 255, (y * 5) & 255, ((x + y) * 3) & 255).rgb())
    for i in range(20):
        p.drawImage(QtCore.QRectF((i * 17) % 400, (i * 13) % 200, 400, 400), src)


def gradient(img, p):
    grad = QtGui.QLinearGradient(QtCore.QPointF(20, 20), QtCore.QPointF(780, 580))
    grad.setColorAt(0.0, QtGui.QColor(48, 80, 160))
    grad.setColorAt(1.0, QtGui.QColor(240, 208, 96))
    p.setPen(QtCore.Qt.NoPen)
    p.setBrush(grad)
    for i in range(20):
        p.drawRoundedRect(QtCore.QRectF(20, 20, 760, 560), 20, 20)


def layer(img, p):
    p.setPen(QtCore.Qt.NoPen)
    for i in range(20):
        layer_img = QtGui.QImage(W, H, QtGui.QImage.Format_ARGB32_Premultiplied)
        layer_img.fill(QtCore.Qt.transparent)
        lp = QtGui.QPainter(layer_img)
        lp.setRenderHint(QtGui.QPainter.Antialiasing, True)
        for j in range(50):
            lp.fillRect((j * 13 + i * 7) % (W - 20), (j * 29 + i * 3) % (H - 20), 20, 20,
                        QtGui.QColor(40, 192, 96, 200))
        lp.end()
        p.setOpacity(0.5)
        p.drawImage(0, 0, layer_img)
    p.setOpacity(1.0)


WORKLOADS = [
    ("rects_opaque", rects("opaque")),
    ("rects_alpha", rects("alpha")),
    ("rects_blend_multiply", rects("multiply")),
    ("rects_clipped", rects_clipped),
    ("big_rects", big_rects),
    ("path_fill_2000pts", path_fill),
    ("stroke_500segs", stroke),
    ("repeated_round_boxes", repeated),
    ("text_100runs", text),
    ("image_scaled", image_scaled),
    ("gradient_round_box", gradient),
    ("layer_opacity", layer),
    ("rects_opacity_half", rects("half")),
]
# the calls a workload makes: to measure the Python-to-Qt overhead with
CALLS = {"rects_opaque": 20000, "rects_alpha": 20000, "rects_blend_multiply": 20000,
         "rects_clipped": 20000, "big_rects": 200, "path_fill_2000pts": 1, "stroke_500segs": 1,
         "repeated_round_boxes": 2000, "text_100runs": 100, "image_scaled": 20,
         "gradient_round_box": 20, "layer_opacity": 1020, "rects_opacity_half": 40000}


def bench(passes):
    QtCore, QtGui, app = qt()
    def overhead(n):
        img, p = fresh()
        t0 = time.perf_counter()
        black = QtGui.QColor(0, 0, 0)
        for i in range(n):
            p.setPen(black)  # a call that draws nothing
        elapsed = (time.perf_counter() - t0) * 1000
        p.end()
        return elapsed
    per_call = overhead(20000) / 20000  # milliseconds
    print(f"python-to-qt call overhead: {per_call * 1000:.2f} us a call")
    for name, draw in WORKLOADS:
        img, p = fresh()
        draw(img, p)
        p.end()
        times = []
        for _ in range(passes):
            img, p = fresh()
            t0 = time.perf_counter()
            draw(img, p)
            p.end()
            times.append((time.perf_counter() - t0) * 1000)
        print(f"perf: qt canvas {name} passes={passes} median={statistics.median(times):.2f} ms "
              f"min={min(times):.2f} ms calls~{CALLS[name] * per_call:.1f} ms")


def main():
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    if sys.argv[1] == "scene":
        scene(sys.argv[2], sys.argv[3] if len(sys.argv) > 3
              else "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")
        return 0
    if sys.argv[1] == "bench":
        bench(int(sys.argv[2]) if len(sys.argv) > 2 else 5)
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    globals()["QtCore"], globals()["QtGui"], _ = qt()
    rc = main()
    # PyQt's application may crash at the interpreter's exit; the work is done
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(rc)
