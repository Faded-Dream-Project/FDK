"""Numerical pixel coverage, colour checks and actual presentation readback."""
from concurrent.futures import ThreadPoolExecutor
import math
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from mock_compositor import Server
from xvfb import start


def reference(box, x, y):
    """Integrate vertical cross sections independently of the C circle integral."""
    l, top, w, h, radii = box
    r, bottom = l+w, top+h
    if x+1 <= l or x >= r or y+1 <= top or y >= bottom:
        return 0
    if x >= l and x+1 <= r and y >= top and y+1 <= bottom:
        partial = False
        for radius, corner_x, corner_y, sx, sy in zip(
                radii, (l,r,r,l), (top,top,bottom,bottom), (1,-1,-1,1), (1,1,-1,-1)):
            u = (x+.5-corner_x)*sx
            v = (y+.5-corner_y)*sy
            if u > radius+.5 or v > radius+.5:
                continue
            distance = math.hypot(radius-u, radius-v)
            if distance > radius+1:
                return 0
            partial |= distance >= radius-1
        if not partial:
            return 1

    def inset(left, right, t):
        if t < left:
            return left-math.sqrt(max(0, left**2-(left-t)**2))
        if w-t < right:
            return right-math.sqrt(max(0, right**2-(right-w+t)**2))
        return 0

    lo, hi = max(l,x), min(r,x+1)
    total = 0
    for i in range(1024):
        t = lo-l+(hi-lo)*(i+.5)/1024
        a = top + inset(radii[0], radii[1], t)
        b = bottom - inset(radii[3], radii[2], t)
        total += max(0, min(b,y+1)-max(a,y))
    return total*(hi-lo)/1024


def verify(pixels):
    def px(x, y):
        off = (320*y+x)*3
        return pixels[off:off+3]

    errors = []
    for i, box in enumerate(((7.75,6.25,45,45,(22.5,)*4),
                             (6.25,4.5,52.5,49.75,(4,14,21,0)),
                             (6.25,4.5,52.5,49.75,(4,14,21,0)),
                             (6.25,4.5,52.5,49.75,(4,14,21,0)),
                             (9,7,42,42,(21,)*4))):
        for y in range(64):
            for x in range(64):
                a = reference(box,x,y)
                if i >= 3:
                    s = 2 if i == 4 else 2.25
                    l, t, w, h, rad = box
                    a -= reference((l+s,t+s,w-2*s,h-2*s,tuple(max(0,r-s) for r in rad)),x,y)
                want = int(a*255+.5)
                got = px(i*64+x,y)
                if got != bytes([want]*3):
                    errors.append((i,x,y,want,got.hex()))
    assert not errors, (len(errors), errors[:5])
    for i in range(101):
        t = i/100
        level = round(255*(12.92*t if t <= .0031308 else 1.055*t**(1/2.4)-.055))
        assert max(abs(c-level) for c in px(i,80)) <= 1
        r,g,b = px(i,110)
        assert not r and not g and abs(b-level) <= 1
    assert px(145,99) == b"\xff"*3 and px(175,99) == bytes(3)
    assert px(145,84) == px(160,99) == bytes([188]*3)
    assert px(1,150) == bytes((0,0,128)), px(1,150)
    assert px(0,152) == bytes([170]*3), px(0,152)
    assert px(0,154) == bytes([191]*3) and px(1,154) == bytes([64]*3)
    assert px(240,120) == bytes((44,100,164))
    assert px(240,85)[2] < 164
    assert 0 < px(240,165)[0] < px(240,160)[0]
    print("coverage 20480 pixels exact, gradient endpoints and shadow profiles matched")


class Capture(Server):
    def event_release(self, buffer):
        self.dump_buffer_ppm(self.output)
        super().event_release(buffer)


def capture(listener, output):
    conn, _ = listener.accept()
    with conn:
        server = Capture(lambda msg: None, "effects")
        server.output = output
        server.start(conn)
        server.run()
        assert server.buf_frames == 1, server.buf_frames


def run(exe, mode):
    with tempfile.TemporaryDirectory(prefix="effects-") as tmp:
        folder = Path(tmp)
        source, actual = folder/"source.ppm", folder/"actual.ppm"
        env = dict(os.environ, FDK_CSD="0", FDK_GPU="1" if mode == "glx" else "0")
        cmd = [exe, mode, source, actual]
        if mode == "wayland":
            env.update(XDG_RUNTIME_DIR=tmp, WAYLAND_DISPLAY="effects")
            with socket.socket(socket.AF_UNIX) as wl, ThreadPoolExecutor(1) as pool:
                wl.bind(str(folder/"effects"))
                wl.listen()
                wl.settimeout(8)
                task = pool.submit(capture, wl, actual)
                subprocess.run(cmd, check=True, env=env, timeout=15)
                task.result(timeout=10)
        else:
            xvfb, env["DISPLAY"] = start()
            try:
                subprocess.run(cmd, check=True, env=env, timeout=15)
            finally:
                xvfb.terminate()
                xvfb.wait()
        expected, displayed = [p.read_bytes().split(b"255\n",1)[1] for p in (source,actual)]
        assert len(expected) == len(displayed) == 320*192*3
        different = sum(a != b for a,b in zip(expected,displayed))
        print(f"{mode} displayed channel differences {different}/{len(expected)}")
        assert different == 0
        if mode == "x11":
            verify(expected)


if __name__ == "__main__":
    run(*sys.argv[1:])
