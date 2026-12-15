#!/usr/bin/env python3
"""fake_sni_watcher.py — a minimal org.kde.StatusNotifierWatcher for
the tray self-test, rewritten as one simple sequenced loop:

  connect + auth + Hello + RequestName  (own the watcher name)
  wait for the app's RegisterItem        (direct-destination delivery)
  call Activate back on the item           (on the trigger file)

It speaks the wire protocol directly over the session-bus socket the
same way FDK's own client does, and encodes the rules the reference
daemon enforces: header fields are 8-aligned structs, variant
signatures marshal as type 'g', the SASL negotiation reply is
consumed before BEGIN, and Hello precedes any other method call."""
import os
import socket
import struct
import sys
import time

BUS_PATH = os.environ.get("FDK_TRAY_BUS_SOCKET")
TRIGGER = os.environ.get("FDK_TRAY_TRIGGER")


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


class Bus:
    def __init__(self, well_known):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(BUS_PATH)
        self.buf = b""
        self.serial = 0
        uid = os.getuid()
        hexuid = "".join(f"{c:02x}" for c in str(uid).encode())
        self.sock.sendall(b"\0AUTH EXTERNAL " + hexuid.encode() + b"\r\n")
        self.line()  # OK <guid>
        self.sock.sendall(b"NEGOTIATE_UNIX_FD\r\n")
        self.line()  # AGREE_UNIX_FD
        self.sock.sendall(b"BEGIN\r\n")
        # Hello first: any other method call before it is refused with
        # ':not.active.yet'
        self.send(msg=1, member="Hello", path="/org/freedesktop/DBus",
                  iface="org.freedesktop.DBus", dest="org.freedesktop.DBus")
        self.sock.settimeout(0.2)
        self.unique = self.wait_for(lambda m: b":1." in m, 2.0)
        if self.unique is None:
            raise RuntimeError("no unique name after Hello")
        if well_known:
            # pad the string's NUL so the flags u32 lands 4-aligned
            head = wstr(well_known)
            head += b"\0" * ((4 - len(head) % 4) % 4)
            body = head + struct.pack("<I", 4)
            self.send(msg=1, member="RequestName", body=body,
                      path="/org/freedesktop/DBus",
                      iface="org.freedesktop.DBus",
                      dest="org.freedesktop.DBus", sig="su")
            # PRIMARY_OWNER = 1: the method return's u32
            self.wait_for(lambda m: b"\x08\x01g\x00\x01u" in m, 2.0)

    # -- io -----------------------------------------------------------
    def line(self):
        while b"\r\n" not in self.buf:
            self.buf += self.sock.recv(4096)
        line, self.buf = self.buf.split(b"\r\n", 1)
        return line

    def recv_msg(self):
        """One full binary message; b'' never (EOF raises)."""
        while len(self.buf) < 16:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("bus closed")
            self.buf += chunk
        body_len = u32(self.buf, 4)
        fields_len = u32(self.buf, 12)
        head = 16 + fields_len
        total = head + (8 - head % 8) % 8 + body_len
        while len(self.buf) < total:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("bus closed")
            self.buf += chunk
        msg, self.buf = self.buf[:total], self.buf[total:]
        return msg

    def wait_for(self, test, seconds, label=None):
        """Read messages until test(m) is true; return the message."""
        deadline = time.time() + seconds
        while time.time() < deadline:
            try:
                m = self.recv_msg()
            except (socket.timeout, TimeoutError):
                continue
            if test(m):
                return m
        return None

    # -- marshaling ----------------------------------------------------
    def send(self, msg, member, body=b"", path="/", iface="",
             dest="", sig=""):
        self.serial += 1
        f = bytearray()

        def field(code, sigc, value):
            f.extend(b"\0" * ((8 - len(f) % 8) % 8))
            f.append(code)
            f.append(1)
            f.extend(sigc)
            f.append(0)
            f.extend(b"\0" * ((4 - (len(f) + 16) % 4) % 4))
            f.extend(value)

        def field_sig(code, sigstr):
            f.extend(b"\0" * ((8 - len(f) % 8) % 8))
            f.append(code)
            f.append(1)
            f.extend(b"g")
            f.append(0)
            f.append(len(sigstr))
            f.extend(sigstr.encode())
            f.append(0)

        if path:
            field(1, b"o", wstr(path))
        if dest:
            field(6, b"s", wstr(dest))
        if iface:
            field(2, b"s", wstr(iface))
        field(3, b"s", wstr(member))
        if sig:
            field_sig(8, sig)
        hdr = b"l" + bytes([msg, 0, 1]) + struct.pack(
            "<III", len(body), self.serial, len(f))
        m = hdr + bytes(f)
        m += b"\0" * ((8 - len(m) % 8) % 8)
        self.sock.sendall(m + body)


def wstr(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<I", len(b)) + b + b"\0"


def main():
    if not BUS_PATH:
        print("[watcher] FDK_TRAY_BUS_SOCKET not set", flush=True)
        return 1
    for _ in range(100):
        if os.path.exists(BUS_PATH):
            break
        time.sleep(0.05)
    if not os.path.exists(BUS_PATH):
        print("[watcher] no bus socket", flush=True)
        return 1

    bus = Bus("org.kde.StatusNotifierWatcher")
    print("[watcher] owns org.kde.StatusNotifierWatcher", flush=True)

    # wait for the app's RegisterItem (well within the harness window)
    register = bus.wait_for(lambda m: b"RegisterItem" in m, 30.0)
    if register is None:
        print("[watcher] no RegisterItem arrived", flush=True)
        return 1
    i = register.find(b":1.")
    item = register[i:register.find(b"\0", i)].decode()
    print(f"[watcher] RegisterItem from {item}", flush=True)

    # the property service: shells query GetAll right after the
    # registration; the item must answer with its marshalled a{sv} set
    iface = wstr("org.kde.StatusNotifierItem")
    bus.send(msg=1, member="GetAll", body=iface,
             path="/StatusNotifierItem",
             iface="org.freedesktop.DBus.Properties", dest=item, sig="s")
    reply = bus.wait_for(lambda m: b"GetAll" not in m
                          and b"Category" in m, 4.0, "gall")
    if reply is None:
        print("[watcher] GetAll was NOT answered", flush=True)
        return 1
    props_ok = (b"ApplicationStatus" in reply and b"fdk-tray" in reply
                and b"Active" in reply)
    print(f"[watcher] GetAll answered: props_ok={props_ok}", flush=True)
    if not props_ok:
        return 1

    # a single-property Get (Status) must come back as a variant 's'
    s1 = wstr("org.kde.StatusNotifierItem")
    body = s1 + b"\0" * ((4 - len(s1) % 4) % 4) + wstr("Status")
    bus.send(msg=1, member="Get", body=body,
             path="/StatusNotifierItem",
             iface="org.freedesktop.DBus.Properties", dest=item, sig="ss")
    get_reply = bus.wait_for(lambda m: b"Get" not in m[:40]
                             and b"Active" in m, 4.0, "get1")
    if get_reply is None:
        print("[watcher] single Get was NOT answered", flush=True)
        return 1
    print("[watcher] Get(Status) answered", flush=True)

    # the harness's trigger: send Activate to the item
    if TRIGGER:
        for _ in range(100):
            if os.path.exists(TRIGGER):
                break
            time.sleep(0.05)
        body = struct.pack("<ii", 0, 0)
        bus.send(msg=1, member="Activate", body=body,
                 path="/StatusNotifierItem",
                 iface="org.kde.StatusNotifierItem", dest=item, sig="ii")
        print(f"[watcher] Activate sent to {item}", flush=True)
    print("[watcher] done", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
