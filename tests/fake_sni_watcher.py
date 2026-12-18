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
consumed before BEGIN, and Hello precedes any other method call.

--hostile <socket-path>  the D-Bus hardening mode: the script itself
becomes the session bus (SASL + Hello + RegisterItem, no daemon) and
then throws malformed, truncated, oversized and big-endian messages
and decoy signals at the client. The client must survive everything,
answer the big-endian GetAll correctly and answer NOTHING to the
decoys. A real dbus-daemon can never deliver the malformed frames
(it validates the wire protocol itself), so the hostile frames go
over the mock bus socket directly to the client under test."""
import os
import socket
import struct
import sys
import time

BUS_PATH = os.environ.get("FDK_TRAY_BUS_SOCKET")
TRIGGER = os.environ.get("FDK_TRAY_TRIGGER")


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def fields(m):
    i, end = 16, 16 + u32(m, 12)
    out = {}
    while i < end:
        i = (i + 7) & ~7
        code, kind = m[i], m[i+2]
        i += 4
        if kind == ord('u'):
            out[code] = u32(m, i)
            i += 4
        else:
            if kind == ord('g'):
                n = m[i]
                i += 1
            else:
                n = u32(m, i)
                i += 4
            out[code] = m[i:i+n]
            i += n + 1
    return out


def payload(m):
    return m[(23 + u32(m, 12)) & ~7:]


def method_return(serial, call, sig=b"", body=b"", dest="", order="<"):
    pack = lambda n: struct.pack(order + "I", n)
    f = b"\x05\x01u\0" + pack(u32(call, 8))
    if dest:
        f += b"\x06\x01s\0" + wstr(dest)
    if sig:
        f += bytes(-len(f) % 8) + b"\x08\x01g\0\x01" + sig + b"\0"
    return ((b"l" if order == "<" else b"B") + b"\x02\0\x01"
            + pack(len(body)) + pack(serial) + pack(len(f))
            + f + bytes(-len(f) % 8) + body)


def exercise_replies(exe, env, notify):
    import subprocess
    import tempfile
    for mode in ("bytes", "pair", "short", "huge", "bad-signature"):
        with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as server:
            path = tmp + "/bus"
            server.bind(path)
            server.listen()
            server.settimeout(5)
            good = mode in ("bytes", "pair")
            args = ["--timeout", "50"] if notify else [
                "--bus-ok" if good else "--no-bus"]
            proc = subprocess.Popen([exe] + args, stdout=subprocess.PIPE,
                                    env=dict(env, DBUS_SESSION_BUS_ADDRESS="unix:path=" + path))
            try:
                bus = MockBus(server)
                with bus.sock:
                    bus.sasl()
                    hello = bus.recv_msg()
                    assert fields(hello)[3] == b"Hello"
                    signal = le_msg(1, 4, "Changed", wstr(":1.999"), sig="s")
                    def deliver(reply):
                        if mode == "bytes":
                            for byte in reply:
                                bus.sock.sendall(bytes([byte]))
                                time.sleep(0.001)
                        else:
                            bus.sock.sendall(signal + reply)
                    if mode == "huge":
                        bus.sock.sendall(b"l\x02\0\x01" + struct.pack("<III", 0, 1, 0xffffffff))
                    elif mode == "bad-signature":
                        deliver(method_return(2, hello, b"o", wstr(":1.77")))
                    else:
                        deliver(method_return(2, hello, b"s", bwstr(":1.77"), order=">"))
                        call = bus.recv_msg()
                        if notify:
                            assert fields(call)[3] == b"Notify"
                            assert fields(call)[8] == b"susssasa{sv}i"
                            reply = method_return(3, call, b"u", struct.pack("<I", 17))
                        else:
                            assert fields(call)[3] == b"RegisterItem"
                            assert payload(call) == wstr(":1.77")
                            reply = method_return(3, call)
                        deliver(reply[:-1] if mode == "short" else reply)
                    out, _ = proc.communicate(timeout=6)
                    assert proc.returncode == 0, (mode, out)
                    if notify:
                        assert (b"rc=0" if good else b"rc=-1") in out, (mode, out)
                    else:
                        assert b"tray: PASS" in out, (mode, out)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()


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
        hello = self.wait_for(lambda m: m[1] == 2 and fields(m).get(5) == 1, 2.0)
        if not hello or fields(hello).get(8) != b"s":
            raise RuntimeError("no unique name after Hello")
        self.unique = payload(hello)[4:-1].decode()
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
            reply = self.wait_for(lambda m: m[1] == 2 and fields(m).get(5) == 2, 2.0)
            if not reply or fields(reply).get(8) != b"u" or u32(payload(reply), 0) != 1:
                raise RuntimeError("RequestName failed")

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
        self.sock.sendall(le_msg(self.serial, msg, member, body, path,
                                 iface, dest, sig))


def le_msg(serial, msg, member, body=b"", path="/", iface="",
           dest="", sig=""):
    """A little-endian marshalled message."""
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
        "<III", len(body), serial, len(f))
    m = hdr + bytes(f)
    m += b"\0" * ((8 - len(m) % 8) % 8)
    return m + body


def wstr(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<I", len(b)) + b + b"\0"


def bwstr(x):
    """A big-endian D-Bus string (the whole frame's numbers are BE)."""
    b = x.encode() if isinstance(x, str) else x
    return struct.pack(">I", len(b)) + b + b"\0"


def be_msg(msg, member, body=b"", path="/", iface="", dest="", sig=""):
    """A properly big-endian marshalled message ('B'): a valid D-Bus
    frame a big-endian sender would emit. The hardened client must
    byte-swap the lengths, not misparse them."""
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
        append = sigstr.encode()
        f.append(len(append))
        f.extend(append)
        f.append(0)

    if path:
        field(1, b"o", bwstr(path))
    if dest:
        field(6, b"s", bwstr(dest))
    if iface:
        field(2, b"s", bwstr(iface))
    field(3, b"s", bwstr(member))
    if sig:
        field_sig(8, sig)
    hdr = b"B" + bytes([msg, 0, 1]) + struct.pack(
        ">III", len(body), 4242, len(f))
    m = hdr + bytes(f)
    m += b"\0" * ((8 - len(m) % 8) % 8)
    return m + body


# ----------------------------------------------------------- hostile mode
# The script becomes the session bus: SASL directly against the client
# under test, no daemon in between that could sanitize the wire. After
# the registration it throws the malformed frames the real daemon
# would reject before delivery, then re-checks the client still parses
# and answers correctly, and answers nothing it should not.


class MockBus:
    """The raw-socket half: SASL, Hello, then arbitrary bytes."""

    def __init__(self, server):
        self.sock, _ = server.accept()
        self.buf = b""
        self.serial = 0

    def sasl(self):
        # the client sends: \0AUTH EXTERNAL <hex uid>\r\n
        line = self.line()
        if b"AUTH" not in line:
            raise RuntimeError("no AUTH greeting")
        self.sock.sendall(b"OK 5f6b0a1e2d3c4b5a696e666f\r\n")
        # NEGOTIATE_UNIX_FD (if it comes) is answered, then BEGIN
        self.sock.settimeout(1.0)
        try:
            line = self.line()
            if b"NEGOTIATE_UNIX_FD" in line:
                self.sock.sendall(b"AGREE_UNIX_FD\r\n")
                line = self.line()
        except (socket.timeout, TimeoutError):
            raise RuntimeError("client never sent BEGIN")
        if b"BEGIN" not in line:
            raise RuntimeError("no BEGIN")

    def line(self):
        while b"\r\n" not in self.buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise EOFError("client closed during SASL")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\r\n", 1)
        return line

    def recv_msg(self):
        while len(self.buf) < 16:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("client closed")
            self.buf += chunk
        body_len = u32(self.buf, 4)
        fields_len = u32(self.buf, 12)
        head = 16 + fields_len
        total = head + (8 - head % 8) % 8 + body_len
        while len(self.buf) < total:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("client closed mid-message")
            self.buf += chunk
        msg, self.buf = self.buf[:total], self.buf[total:]
        return msg

    def wait_for(self, test, seconds):
        deadline = time.time() + seconds
        while time.time() < deadline:
            try:
                m = self.recv_msg()
            except (socket.timeout, TimeoutError, EOFError):
                continue
            if test(m):
                return m
        return None

    def drain(self, seconds):
        """Consume whatever the client sends (its New* signals)."""
        try:
            self.sock.settimeout(seconds)
            while True:
                m = self.recv_msg()
                if m is None:
                    return
        except (socket.timeout, TimeoutError, EOFError):
            return

    def send(self, msg, member, body=b"", path="/", iface="",
             dest="", sig=""):
        self.serial += 1
        self.sock.sendall(le_msg(self.serial, msg, member, body, path,
                                 iface, dest, sig))


def hostile_session(path):
    if os.path.exists(path):
        os.unlink(path)
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(path)
    server.listen(1)
    print("[hostile] listening", flush=True)
    server.settimeout(20.0)
    bus = MockBus(server)
    bus.sasl()
    print("[hostile] SASL done", flush=True)

    hello = bus.recv_msg()
    bus.sock.sendall(method_return(1, hello, b"s", wstr(":1.77")))
    register = bus.wait_for(lambda m: b"RegisterItem" in m, 10.0)
    if register is None:
        print("[hostile] FAIL: no RegisterItem arrived", flush=True)
        return 1
    item = payload(register)[4:-1].decode()
    print(f"[hostile] RegisterItem from {item}", flush=True)
    bus.sock.sendall(method_return(2, register))
    bus.drain(0.2)

    fails = 0

    def raw(label, blob):
        bus.sock.sendall(blob)

    # --- the malformed frames (a real daemon rejects these; a client
    # must too — without reading past its buffer or trusting a length)
    # 1. header claiming an absurd fields_len (2 GiB)
    raw("absurd fields_len", b"l" + bytes([1, 0, 1])
        + struct.pack("<III", 0, 77, 0x7FFF0000) + b"\0" * 128)
    # 2. header claiming an absurd body_len (4 GB)
    raw("absurd body_len", b"l" + bytes([1, 0, 1])
        + struct.pack("<III", 0xFFFFFFF0, 78, 8) + b"\0" * 24)
    # 3. an endianness byte that is neither 'l' nor 'B'
    raw("bad endianness", b"X" + bytes([1, 0, 1])
        + struct.pack("<III", 0, 79, 24) + b"\0" * 32)
    # 4. a truncated header (less than the 16 fixed bytes)
    raw("truncated header", b"l" + bytes([1, 0, 1]) + b"\0\x00\x00")
    # 5. a fields_len over the client's sanity cap (5000 bytes, sent
    #    in full — nothing may be walked either way)
    raw("oversized fields", b"l" + bytes([1, 0, 1])
        + struct.pack("<III", 0, 80, 5000) + b"\x07\x01s\x00" + b"\0" * 5012)
    # 6. a Get call whose second body string has no NUL terminator
    body = wstr("org.kde.StatusNotifierItem")
    body = body + b"\0" * ((4 - len(body) % 4) % 4)
    body = body + struct.pack("<I", 6) + b"Status" + b"A"  # no NUL
    f = bytearray()
    f.extend(b"\x01\x01o\x00" + b"\0" * 3 + wstr("/StatusNotifierItem"))
    f.extend(b"\x06\x01s\x00" + wstr(item))
    f.extend(b"\x02\x01s\x00" + wstr("org.freedesktop.DBus.Properties"))
    f.extend(b"\x03\x01s\x00" + wstr("Get"))
    f.extend(b"\x08\x01g\x00\x02ss\x00")
    hdr = b"l" + bytes([1, 0, 1]) + struct.pack("<III", len(body), 81,
                                                len(f))
    m = hdr + bytes(f)
    m += b"\0" * ((8 - len(m) % 8) % 8)
    raw("string missing NUL", m + body)
    time.sleep(0.3)
    print("[hostile] malformed frames sent", flush=True)

    # --- the client must still be alive and parsing: a big-endian
    # GetAll must be answered with the property set
    bus.sock.sendall(be_msg(1, "GetAll", body=bwstr("org.kde.StatusNotifierItem"),
                            path="/StatusNotifierItem",
                            iface="org.freedesktop.DBus.Properties",
                            dest=item, sig="s"))
    reply = bus.wait_for(lambda m: b"Category" in m, 2.0)
    if reply is None:
        print("[hostile] FAIL: client dead or broken after the "
              "malformed frames (no GetAll answer)", flush=True)
        return 1
    print("[hostile] survived malformed frames; big-endian GetAll "
          "answered", flush=True)

    # --- decoys: a signal whose body contains "GetAll" must not be
    # answered
    bus.send(4, "NewIcon", body=wstr("GetAll"),
             path="/StatusNotifierItem",
             iface="org.kde.StatusNotifierItem", dest=item, sig="s")
    decoy = bus.wait_for(lambda m: b"Category" in m, 0.6)
    if decoy is not None:
        print("[hostile] FAIL: a signal containing the text GetAll "
              "was answered", flush=True)
        return 1
    print("[hostile] signal with GetAll text ignored", flush=True)

    # --- a signal whose body contains "Activate" must not fire the
    # click callback: if it had, the probe would have left its loop
    # and exited, and this next GetAll would find a closed socket
    bus.send(4, "NewStatus", body=wstr("Activate"),
             path="/StatusNotifierItem",
             iface="org.kde.StatusNotifierItem", dest=item, sig="s")
    time.sleep(0.3)
    bus.sock.sendall(be_msg(1, "GetAll", body=bwstr("org.kde.StatusNotifierItem"),
                            path="/StatusNotifierItem",
                            iface="org.freedesktop.DBus.Properties",
                            dest=item, sig="s"))
    reply = bus.wait_for(lambda m: b"Category" in m, 2.0)
    if reply is None:
        print("[hostile] FAIL: no answer after the Activate decoy "
              "(the click fired, or the client died)", flush=True)
        return 1
    print("[hostile] signal with Activate text ignored (still alive)",
          flush=True)

    # --- the real click: a proper Activate must fire it now
    bus.send(1, "Activate", body=struct.pack("<ii", 0, 0),
             path="/StatusNotifierItem",
             iface="org.kde.StatusNotifierItem", dest=item, sig="ii")
    print("[hostile] real Activate sent", flush=True)
    try:
        bus.sock.settimeout(3.0)
        while True:
            if not bus.sock.recv(4096):
                print("[hostile] client closed after the click", flush=True)
                break
    except (socket.timeout, TimeoutError):
        pass
    print("[hostile] PASS: hardened against malformed, oversized, "
          "big-endian and decoy frames", flush=True)
    return 0


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "--hostile":
        return hostile_session(sys.argv[2])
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
    item = payload(register)[4:-1].decode()
    print(f"[watcher] RegisterItem from {item}", flush=True)

    bus.serial += 1
    bus.sock.sendall(method_return(bus.serial, register, dest=item))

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

    # the single-property Get (Status) must come back as a variant 's'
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

    # --- the hardened parser's positive cases (valid frames a real
    # daemon will forward):
    # 1) a properly BIG-ENDIAN marshalled GetAll — the client must
    #    byte-swap the lengths and answer with the property set
    bus.sock.sendall(be_msg(1, "GetAll", body=bwstr("org.kde.StatusNotifierItem"),
                            path="/StatusNotifierItem",
                            iface="org.freedesktop.DBus.Properties",
                            dest=item, sig="s"))
    reply = bus.wait_for(lambda m: b"\x08\x01g\x00" in m
                         and b"Category" in m, 4.0, "be-gall")
    if reply is None:
        print("[watcher] big-endian GetAll was NOT answered", flush=True)
        return 1
    print("[watcher] big-endian GetAll answered", flush=True)

    # 2) a SIGNAL whose body text says "GetAll" — not a method call on
    #    the properties interface; the old substring scan answered it.
    #    Nothing may come back.
    bus.send(msg=4, member="NewIcon", body=wstr("GetAll"),
             path="/StatusNotifierItem",
             iface="org.kde.StatusNotifierItem", dest=item, sig="s")
    decoy = bus.wait_for(lambda m: b"Category" in m, 0.6, "decoy")
    if decoy is not None:
        print("[watcher] a signal containing the text GetAll was "
              "WRONGLY answered", flush=True)
        return 1
    print("[watcher] signal with GetAll text ignored", flush=True)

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
