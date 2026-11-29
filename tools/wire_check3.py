#!/usr/bin/env python3
"""FDK wire-format check 3 — development utility, NOT part of the toolkit.

Drives tools/wire_probe3 (reference libwayland client) as a fake
compositor and sends a wl_keyboard.keymap event (signature "uh") with
distinctive argument values, followed by enter/modifiers/key events.
The probe's prints show exactly how libwayland demarshals the fd arg:
if 'h' shifted the byte pointer, the following values would be wrong.

Usage: python3 tools/wire_check3.py [path-to-probe]
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

SOCKET_NAME = "fdk-probe3"

conn = None


def send(obj, opcode, payload=b"", fd=None):
    msg = struct.pack("<II", obj, (8 + len(payload)) << 16 | opcode) + payload
    if fd is None:
        conn.sendall(msg)
    else:
        conn.sendmsg(
            [msg],
            [(socket.SOL_SOCKET, socket.SCM_RIGHTS,
              struct.pack("i", fd))])


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def sstr(s):
    raw = s.encode() + b"\0"
    pad = (-len(raw)) % 4
    return struct.pack("<I", len(raw)) + raw + b"\0" * pad


def main():
    probe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "wire_probe3")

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
    proc = subprocess.Popen([probe], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)

    srv.settimeout(15.0)
    global conn
    conn, _ = srv.accept()
    conn.settimeout(3.0)

    buf = b""
    registry = None
    keyboard = None
    deadline = time.time() + 12.0
    try:
        while time.time() < deadline:
            try:
                chunk = conn.recv(8192)
            except socket.timeout:
                break
            if not chunk:
                break
            print(f"[server] recv {chunk.hex()}")
            buf += chunk
            while len(buf) >= 8:
                obj = u32(buf, 0)
                w2 = u32(buf, 4)
                size = w2 >> 16
                opcode = w2 & 0xFFFF
                if size < 8 or len(buf) < size:
                    break
                payload = buf[8:size]
                buf = buf[size:]

                if obj == 1 and opcode == 1:  # get_registry
                    registry = u32(payload, 0)
                    send(registry, 0, struct.pack("<I", 1) +
                         sstr("wl_seat") + struct.pack("<I", 1))
                elif obj == 1 and opcode == 0:  # sync
                    send(u32(payload, 0), 0, struct.pack("<I", 0))
                elif obj == registry and opcode == 0:  # bind
                    slen = u32(payload, 4)
                    iface = payload[8:8 + slen - 1].decode()
                    rest = 8 + ((slen + 3) & ~3)
                    new_id = u32(payload, rest + 4)
                    print(f"[server] bind {iface} -> id {new_id}")
                    if iface == "wl_seat":
                        # capabilities event: pointer + keyboard
                        send(new_id, 1, struct.pack("<I", 3))
                elif opcode == 1 and payload and keyboard is None:
                    # wl_seat.get_keyboard -> the keyboard proxy id
                    keyboard = u32(payload, 0)
                    print(f"[server] get_keyboard -> id {keyboard}")
                    # ---- the 'h' event test: keymap(format, fd, size) ----
                    f = tempfile.TemporaryFile()
                    f.write(b"keymap-bytes-here")
                    f.flush()
                    f.seek(0)
                    send(keyboard, 0, struct.pack("<II", 0xAAAABBBB,
                                                  0xCCCCCCCC),
                         fd=f.fileno())
                    # follow-up events with distinctive values
                    send(keyboard, 4,
                         struct.pack("<IIIII", 0x02020202, 0x03030303,
                                     0x04040404, 0x05050505, 0x06060606))
                    send(keyboard, 3,
                         struct.pack("<IIII", 0x07070707, 0x08080808,
                                     0x09090909, 0x0A0A0A0A))
                    f.close()
                    time.sleep(1.0)
                    conn.shutdown(socket.SHUT_WR)
                    break
    finally:
        try:
            conn.close()
        except OSError:
            pass
        srv.close()
        if os.path.exists(sock_path):
            os.unlink(sock_path)

    try:
        out, _ = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        print("[probe output on timeout]")
        out, _ = proc.communicate()
        return 1
    print("[probe] " + out.replace("\n", "\n[probe] "))
    return 0


if __name__ == "__main__":
    sys.exit(main())
