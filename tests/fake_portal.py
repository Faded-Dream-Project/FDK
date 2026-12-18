"""Feed the same portal transcript to Xvfb and the Wayland compositor."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import select
import fake_sni_watcher
import socket
import struct
import subprocess
import sys
import tempfile

from fake_sni_watcher import MockBus, fields, le_msg, method_return, payload, wstr
from mock_compositor import Server
from xvfb import start

NAMESPACE = "org.freedesktop.appearance"
INTERFACE = "org.freedesktop.portal.Settings"
PATH = "/org/freedesktop/portal/desktop"


def pad(data, alignment=4):
    return data + bytes(-len(data) % alignment)


def settings(order):
    def number(n):
        return struct.pack(order + "I", n)

    def record(kind, key, value):
        name = key.encode()
        return (bytes([kind, 0]) + struct.pack(order + "H", len(name)) +
                pad(name) + number(1) + value)

    return (bytes([order == ">"]) + bytes(3) + number(1) + number(5)
            + record(1, "Net/ThemeName", number(10) + pad(b"Cloud-Dark"))
            + record(0, "Xft/DPI", number(144 * 1024))
            + record(0, "Gdk/WindowScalingFactor", number(2))
            + record(0, "Gtk/EnableAnimations", number(0))
            + record(2, "Gtk/AccentColor", struct.pack(order + "4H", 0x3333, 0x6666, 0x9999, 65535)))


def compositor(listener):
    conn, _ = listener.accept()
    with conn:
        server = Server(lambda msg: None, "design")
        server.start(conn)
        server.run()
        assert server.buf_frames >= 3, server.buf_frames


def serve(bus, child):
    bus.sasl()
    call = bus.recv_msg()
    assert fields(call)[3] == b"Hello"
    bus.sock.sendall(method_return(1, call, b"s", wstr(":1.23")))
    match = bus.recv_msg()
    assert fields(match)[3] == b"AddMatch" and b"SettingChanged" in payload(match)
    data = method_return(2, match)
    for i, key in enumerate(("color-scheme", "accent-color", "reduced-motion")):
        req = bus.recv_msg()
        f = fields(req)
        assert f[1] == PATH.encode() and f[2] == INTERFACE.encode()
        assert f[3] == b"ReadOne" and f[8] == b"ss"
        assert payload(req) == pad(wstr(NAMESPACE)) + wstr(key)
        if i == 1:
            body = pad(b"\005(ddd)\0", 8) + struct.pack(">ddd", .25, .5, .75)
        else:
            body = pad(b"\001u\0") + struct.pack(">I", 2 if i == 0 else 1)
        data += method_return(i + 3, req, b"v", body, order=">")
    for b in data:
        bus.sock.sendall(bytes([b]))
    switch(bus, child)


def switch(bus, child):
    assert select.select([child.stdout], [], [], 7)[0], "no light frame"
    assert child.stdout.readline() == b"frame 0\n"
    body = pad(pad(wstr(NAMESPACE)) + wstr("color-scheme") + b"\001u\0") + struct.pack("<I", 1)
    bus.sock.sendall(le_msg(6, 4, "SettingChanged", body, PATH, INTERFACE, sig="ssv"))
    rest = child.communicate(timeout=10)[0]
    assert child.returncode == 0 and rest == b"frame 1\nframe 2\n", rest


def real_bus(exe, folder, env):
    address = str(folder / "real-bus")
    env = dict(env, DBUS_SESSION_BUS_ADDRESS="unix:path=" + address)
    daemon = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1",
                               "--address=unix:path=" + address], stdout=subprocess.PIPE)
    try:
        assert select.select([daemon.stdout], [], [], 5)[0]
        assert daemon.stdout.readline().startswith(b"unix:path=")
        fake_sni_watcher.BUS_PATH = address
        bus = fake_sni_watcher.Bus("org.freedesktop.portal.Desktop")
        with bus.sock, subprocess.Popen([exe, "x11", folder], env=env,
                                        stdout=subprocess.PIPE) as child:
            try:
                for i in range(3):
                    req = bus.wait_for(lambda m: fields(m).get(3) == b"ReadOne", 5)
                    assert req, "daemon did not deliver ReadOne"
                    if i == 1:
                        body = pad(b"\005(ddd)\0", 8) + struct.pack("<ddd", .25, .5, .75)
                    else:
                        body = pad(b"\001u\0") + struct.pack("<I", 2 if not i else 1)
                    bus.sock.sendall(method_return(i + 3, req, b"v", body, fields(req)[7]))
                switch(bus, child)
            finally:
                if child.poll() is None:
                    child.kill()
        print("real dbus-daemon delivered ReadOne and SettingChanged")
    finally:
        daemon.terminate()
        daemon.wait(timeout=5)
        daemon.stdout.close()


def live(exe, backend, folder, env):
    with socket.socket(socket.AF_UNIX) as listener, socket.socket(socket.AF_UNIX) as wl, \
            ThreadPoolExecutor(max_workers=1) as pool:
        address = str(folder / "bus")
        listener.bind(address)
        listener.listen()
        listener.settimeout(8)
        env = dict(env, DBUS_SESSION_BUS_ADDRESS="unix:path=" + address)
        if backend == "wayland":
            env.update(XDG_RUNTIME_DIR=str(folder), WAYLAND_DISPLAY="wayland")
            wl.bind(str(folder / "wayland"))
            wl.listen()
            wl.settimeout(8)
            future = pool.submit(compositor, wl)
        with subprocess.Popen([exe, backend, folder], stdout=subprocess.PIPE, env=env) as child:
            try:
                bus = MockBus(listener)
                with bus.sock:
                    serve(bus, child)
            finally:
                if child.poll() is None:
                    child.kill()
        if backend == "wayland":
            future.result(timeout=10)
        for i, color in enumerate(("f6f6f8", "202126", "000000")):
            pixels = (folder / f"{i}.ppm").read_bytes().split(b"255\n", 1)[1]
            assert pixels and len(pixels) % 3 == 0
            assert pixels == bytes.fromhex(color) * (len(pixels) // 3), (backend, i)
        print(backend, "light -> dark -> high contrast, all pixels match")


def main(exe, mode):
    with tempfile.TemporaryDirectory(prefix="pref-") as tmp:
        folder = Path(tmp)
        env = dict(os.environ, FDK_CSD="0")
        for key in ("FDK_THEME", "FDK_ACCENT", "FDK_REDUCE_MOTION", "DBUS_SESSION_BUS_ADDRESS"):
            env.pop(key, None)
        if mode == "palette":
            path = folder / "test.fdktheme"
            path.write_text("pad=12\ncard=#c0ffee\naccent=#112233\nfont_size=999999999999999\n")
            subprocess.run([exe, mode, path], env=env, check=True)
            return
        if mode == "wayland":
            live(exe, mode, folder, env)
            return
        xvfb, env["DISPLAY"] = start()
        try:
            if mode == "dbus":
                real_bus(exe, folder, env)
            elif mode == "xsettings":
                for order in ("<", ">"):
                    path = folder / "blob"
                    path.write_bytes(settings(order))
                    subprocess.run([exe, mode, path], env=env, check=True)
                print("XSETTINGS both byte orders, truncations and owner property changes passed")
            else:
                live(exe, mode, folder, env)
        finally:
            xvfb.terminate()
            xvfb.wait()


if __name__ == "__main__":
    main(*sys.argv[1:])
