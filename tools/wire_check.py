#!/usr/bin/env python3
"""FDK wire-format check — development utility, NOT part of the toolkit.

Listens on a UNIX socket as a fake compositor, runs tools/wire_probe
(reference libwayland-client via dlopen), and prints every message the
*reference implementation* puts on the wire. Used to pin down the exact
byte layout FDK's raw Wayland encoder must produce:

    object-id (u32), then (opcode:u16 | size:u16)  (or the other way around
    — this check is what tells us), then the arguments in order:
    u32 / i32 / fixed(24.8) / counted strings / arrays / fds (SCM_RIGHTS).

Usage: python3 tools/wire_check.py [path-to-probe-binary]
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

SOCKET_NAME = "fdk-probe"


def parse_messages(data: bytes):
    """Parse a Wayland byte stream into (object-id, opcode, size, payload)."""
    out = []
    off = 0
    while off + 8 <= len(data):
        obj, second = struct.unpack_from("<II", data, off)
        opcode = second & 0xFFFF
        size = second >> 16
        if size < 8:
            raise ValueError(f"bad size {size} at offset {off} (hdr={data[off:off+8].hex()})")
        out.append((obj, opcode, size, data[off + 8:off + size]))
        off += size
    if off != len(data):
        raise ValueError(f"trailing bytes: {len(data) - off}")
    return out


def main():
    probe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "wire_probe")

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

    proc = subprocess.Popen([probe, SOCKET_NAME], env=env)
    srv.settimeout(5.0)
    conn, _ = srv.accept()
    conn.settimeout(2.0)

    data = b""
    deadline = time.time() + 3.0
    while time.time() < deadline:
        try:
            chunk = conn.recv(4096)
        except socket.timeout:
            break
        if not chunk:
            break
        data += chunk

    conn.close()
    rc = proc.wait(timeout=5)
    srv.close()
    os.unlink(sock_path)

    print(f"probe exit code: {rc}")
    print(f"captured {len(data)} bytes: {data.hex()}")
    print("second word of first message: 0x%08x" % struct.unpack_from('<I', data, 4)[0])
    for obj, opcode, size, payload in parse_messages(data):
        print(f"  obj={obj} opcode={opcode} size={size} payload={payload.hex()}")
    return 0 if rc == 0 and data else 1


if __name__ == "__main__":
    sys.exit(main())
