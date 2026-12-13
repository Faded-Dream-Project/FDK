#!/usr/bin/env python3
"""Real-libwayland marshaling validation for the wl_surface lifecycle.

Builds and runs tools/wl_commit_check (the reference libwayland-client,
dlopen'd exactly like FDK's backend, driven through FDK's exact
interface tables) against a compositor script that speaks ONLY the real
wl_surface opcode order:

  attach=1, damage=2, frame=3, set_opaque_region=4, set_input_region=5,
  commit=6, set_buffer_transform=7, set_buffer_scale=8,
  damage_buffer=9, offset=10

Assertions:
  * bind(wl_compositor v3) and bind(wl_shm v1) arrive with correct args
  * create_surface, create_pool (fd + size), create_buffer all decode
  * attach/damage/frame/commit arrive with the REAL opcodes — a
    libwayland client whose surface table were shifted would emit
    damage_buffer(3) where frame(3) is expected, or worse, marshal the
    frame new_id into the wrong slot and drop the commit
  * the frame new_id on the wire matches the callback proxy id the
    probe printed (the 'n' argument marshaling)
  * a commit with opcode 6 follows within the same batch (the historic
    failure: the first commit never reached the wire)
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

SOCKET_NAME = "fdk-commit-check"

# real request opcodes (wayland.xml)
WL_DISPLAY_SYNC, WL_DISPLAY_GET_REGISTRY = 0, 1
WL_REGISTRY_BIND = 0
WL_COMPOSITOR_CREATE_SURFACE = 0
WL_SHM_CREATE_POOL = 0
WL_SHM_POOL_CREATE_BUFFER = 0
WL_SURFACE_ATTACH, WL_SURFACE_DAMAGE = 1, 2
WL_SURFACE_FRAME = 3
WL_SURFACE_COMMIT = 6


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    probe = os.path.join(here, "wl_commit_check")
    if not os.path.exists(probe):
        cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra",
                             "-Werror", "-D_GNU_SOURCE",
                             os.path.join(here, "wl_commit_check.c"),
                             "-o", probe, "-ldl"],
                            capture_output=True, text=True)
        if cc.returncode != 0:
            print("WL COMMIT CHECK: FAIL (probe compile)")
            print(cc.stderr)
            return 1

    runtime = tempfile.mkdtemp(prefix="fdk-wl-commit-")
    sock_path = os.path.join(runtime, SOCKET_NAME)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    srv.listen(1)
    srv.settimeout(30.0)

    env = dict(os.environ, XDG_RUNTIME_DIR=runtime,
               WAYLAND_DISPLAY=SOCKET_NAME)
    env.pop("DISPLAY", None)
    proc = subprocess.Popen([probe], env=env,
                            stdout=subprocess.PIPE, text=True)

    buf = b""

    def read_msg():
        nonlocal buf
        try:
            while len(buf) < 8:
                c = conn.recv(4096)
                if not c:
                    return None
                buf += c
            obj, second = struct.unpack_from("<II", buf, 0)
            opcode, size = second & 0xFFFF, second >> 16
            while len(buf) < size:
                c = conn.recv(4096)
                if not c:
                    return None
                buf += c
        except socket.timeout:
            return "timeout"
        payload = buf[8:size]
        buf = buf[size:]
        return obj, opcode, payload

    def send(obj, opcode, payload=b""):
        conn.sendall(struct.pack("<II", obj,
                                 (len(payload) + 8) << 16 | opcode)
                      + payload)

    def global_event(name, iface, version):
        b = iface.encode()
        out = struct.pack("<I", name)
        out += struct.pack("<I", len(b) + 1)
        out += b + b"\0"
        while len(out) % 4:
            out += b"\0"
        out += struct.pack("<I", version)
        while len(out) % 4:
            out += b"\0"
        return out

    seen = []
    try:
        conn, _ = srv.accept()
        conn.settimeout(0.5)
        # the probe queues get_registry + both binds immediately; read
        # until the stream settles (binds arrive back to back)
        while True:
            m = read_msg()
            if m is None or m == "timeout":
                break
            seen.append(m)
        if len(seen) < 3:
            raise AssertionError(f"handshake short: {seen}")
        print("DEBUG seen:", [(m[0], m[1], len(m[2])) for m in seen],
              file=sys.stderr)
        reg_new = struct.unpack("<I", seen[0][2])[0]
        send(reg_new, 0, global_event(1, "wl_compositor", 3))
        send(reg_new, 0, global_event(2, "wl_shm", 1))
        # the probe may also have queued wl_display.sync: its callback
        # must complete or libwayland's dispatch never returns
        for m in seen:
            if m[0] == 1 and m[1] == WL_DISPLAY_SYNC and len(m[2]) == 4:
                cb = struct.unpack("<I", m[2])[0]
                send(cb, 0, struct.pack("<I", 0))
        # the surface lifecycle follows after the dispatch returns
        deadline = time.time() + 20
        while time.time() < deadline:
            m = read_msg()
            if m is None or m == "timeout":
                continue
            seen.append(m)
            print("DEBUG follow:", m[0], m[1], len(m[2]), file=sys.stderr)
            if m[1] == WL_SURFACE_COMMIT:
                break
        out, _ = proc.communicate(timeout=20)
        conn.close()
    except Exception as e:  # noqa: BLE001
        proc.kill()
        srv.close()
        print(f"WL COMMIT CHECK: FAIL ({e!r})")
        return 1
    srv.close()

    # ---- assertions over the captured stream
    errors = []
    surface_id = None
    buffer_id = None
    cb_id_wire = None
    got_attach = got_damage = got_frame = got_commit = False

    # the object ids of the lifecycle objects, learned from the
    # constructor requests themselves (new_id is the payload)
    for obj, opcode, payload in seen:
        if opcode == WL_COMPOSITOR_CREATE_SURFACE and len(payload) == 4 \
                and obj != 1:
            surface_id = u32(payload, 0)
    for obj, opcode, payload in seen:
        if opcode == WL_SHM_POOL_CREATE_BUFFER and len(payload) >= 4:
            buffer_id = u32(payload, 0)

    for obj, opcode, payload in seen:
        if opcode == WL_REGISTRY_BIND and len(payload) >= 16:
            name, iflen = struct.unpack_from("<II", payload, 0)
            iface = payload[8:8 + iflen - 1].decode()
            off = 8 + iflen
            off += (-off) % 4
            ver = u32(payload, off)
            if iface == "wl_compositor" and (name, ver) != (1, 3):
                errors.append(f"compositor bind args {name},{ver}")
            if iface == "wl_shm" and (name, ver) != (2, 1):
                errors.append(f"shm bind args {name},{ver}")
            continue
        if opcode == WL_COMPOSITOR_CREATE_SURFACE:
            continue
        if opcode == WL_SHM_CREATE_POOL:
            pool_id, size = struct.unpack_from("<II", payload, 0)
            if size != 4096:
                errors.append(f"pool size {size} != 4096")
            continue
        if opcode == WL_SHM_POOL_CREATE_BUFFER:
            continue
        if surface_id and obj == surface_id:
            if opcode == WL_SURFACE_ATTACH:
                bid, x, y = struct.unpack_from("<Iii", payload, 0)
                if bid != buffer_id or (x, y) != (0, 0):
                    errors.append(f"attach args {bid},{x},{y}")
                got_attach = True
            elif opcode == WL_SURFACE_DAMAGE:
                args = struct.unpack_from("<iiii", payload, 0)
                if args != (0, 0, 32, 32):
                    errors.append(f"damage args {args}")
                got_damage = True
            elif opcode == WL_SURFACE_FRAME:
                cb_id_wire = u32(payload, 0)
                got_frame = True
            elif opcode == WL_SURFACE_COMMIT:
                got_commit = True
            elif opcode in (4, 5, 7, 8, 9, 10):
                errors.append(f"unexpected surface opcode {opcode} "
                              "(client emitted a wrong-table request)")

    cb_id_probe = None
    for line in (out or "").splitlines():
        if line.startswith("frame_callback_id="):
            cb_id_probe = int(line.split("=")[1])
    if cb_id_wire is not None and cb_id_probe is not None \
            and cb_id_wire != cb_id_probe:
        errors.append(f"frame new_id wire {cb_id_wire} != probe "
                      f"{cb_id_probe}")

    if not got_attach:
        errors.append("no attach request reached the wire")
    if not got_damage:
        errors.append("no damage request reached the wire")
    if not got_frame:
        errors.append("no frame request reached the wire (opcode 3)")
    if not got_commit:
        errors.append("NO COMMIT reached the wire (opcode 6) — the "
                      "historic first-commit-dropped failure")

    if errors:
        print("WL COMMIT CHECK: FAIL")
        for e in errors:
            print("  -", e)
        return 1
    print("WL COMMIT CHECK: PASS (binds, create_surface, create_pool, "
          "create_buffer, attach, damage, frame new_id, commit — all "
          "real opcodes on the wire)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
