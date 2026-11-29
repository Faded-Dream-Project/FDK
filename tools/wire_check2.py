#!/usr/bin/env python3
"""FDK wire-format check 2 — development utility, NOT part of the toolkit.

Listens as a fake compositor, runs tools/wire_probe2 (which calls the
reference libwayland two different ways for xdg_wm_base.get_xdg_surface,
signature "no"), and prints the wire bytes of both variants so the correct
varargs call shape for new_id-before-object signatures can be determined.

Usage: python3 tools/wire_check2.py [path-to-probe-binary]
"""
import os
import socket
import struct
import subprocess
import sys
import time

SOCKET_NAME = "fdk-probe2"


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def s32(data, off):
    return struct.unpack_from("<i", data, off)[0]


def main():
    probe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "wire_probe2")

    runtime = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
    sock_path = os.path.join(runtime, SOCKET_NAME)
    if os.path.exists(sock_path):
        os.unlink(sock_path)

    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    srv.listen(1)

    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = runtime
    env["WAYLAND_DISPLAY"] = SOCKET_NAME
    proc = subprocess.Popen([probe], env=env)

    srv.settimeout(15.0)
    conn, _ = srv.accept()
    conn.settimeout(2.0)

    def send(obj, opcode, payload=b""):
        conn.sendall(
            struct.pack("<II", obj, (8 + len(payload)) << 16 | opcode) +
            payload)

    def send_string(s):
        raw = s.encode() + b"\0"
        pad = (-len(raw)) % 4
        return struct.pack("<I", len(raw)) + raw + b"\0" * pad

    buf = b""
    registry = None
    surface_id = None
    compositor = None
    wm_base = None
    deadline = time.time() + 12.0
    try:
        while time.time() < deadline:
            try:
                chunk = conn.recv(8192)
            except socket.timeout:
                print(f"[server] recv timeout after {len(buf)} buffered bytes")
                break
            if not chunk:
                print("[server] client closed connection")
                break
            print(f"[server] chunk {chunk.hex()}", flush=True)
            buf += chunk
            while len(buf) >= 8:
                obj = u32(buf, 0)
                w2 = u32(buf, 4)
                size = w2 >> 16
                opcode = w2 & 0xFFFF
                if size < 8 or len(buf) < size:
                    if size < 8:
                        raise ValueError(f"bad size {size}")
                    break
                payload = buf[8:size]
                buf = buf[size:]
                if obj == 1 and opcode == 1:  # get_registry
                    registry = u32(payload, 0)
                    print(f"get_registry -> registry id {registry}")
                    send(registry, 0,
                         struct.pack("<I", 1) + send_string("wl_compositor") +
                         struct.pack("<I", 4))
                    send(registry, 0,
                         struct.pack("<I", 2) + send_string("xdg_wm_base") +
                         struct.pack("<I", 1))
                elif obj == 1 and opcode == 0:  # sync
                    send(u32(payload, 0), 0, struct.pack("<I", 0))
                elif obj == registry and opcode == 0:  # bind
                    slen = u32(payload, 4)
                    iface = payload[8:8 + slen - 1].decode()
                    rest = 8 + ((slen + 3) & ~3)
                    version = u32(payload, rest)
                    new_id = u32(payload, rest + 4)
                    print(f"bind {iface} v{version} -> id {new_id}")
                    if iface == "wl_compositor":
                        compositor = new_id
                    elif iface == "xdg_wm_base":
                        wm_base = new_id
                elif obj == compositor and opcode == 0:  # create_surface
                    surface_id = u32(payload, 0)
                    print(f"create_surface -> surface id {surface_id}")
                elif obj == wm_base and opcode == 2:  # get_xdg_surface "on"
                    surf = u32(payload, 0)
                    new_id = u32(payload, 4)
                    mark = "MATCHES SURFACE" if surf == surface_id else \
                           "DOES NOT MATCH SURFACE?!"
                    print(f"get_xdg_surface: surface={surf} new_id={new_id} "
                          f"[{mark}]")
                else:
                    print(f"obj={obj} opcode={opcode} "
                          f"payload={payload.hex()}")
    finally:
        try:
            conn.close()
        except OSError:
            pass
        srv.close()
        os.unlink(sock_path)

    rc = proc.wait(timeout=10)
    print(f"probe exit code: {rc}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
