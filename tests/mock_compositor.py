#!/usr/bin/env python3
"""FDK Wayland conformance harness — a mock compositor, no dependencies.

The FDK Wayland backend speaks the wire protocol with no libwayland, so the
self-test plays a compositor over a UNIX socket and asserts the client is a
well-behaved Wayland citizen end to end:

  * wire format on every request (header, strings, new_ids, fd passing)
  * registry handshake and binds with sane versions
  * xdg-shell sequencing: initial commit, configure, ack_configure, only
    then attach/damage/commit
  * the actual PIXELS the client writes into the shm pool (fd received via
    SCM_RIGHTS, mmap, read at the buffer offset) against the known
    hello_window layout
  * double buffering: buffers are released and reused, frame callbacks
  * ping/pong answered, resize honored (canvas + new pool + new content),
    toplevel close -> clean exit 0

Usage: python3 tests/mock_compositor.py [path-to-example]
       (default: build/examples/hello_window with --backend wayland)
"""
import os
import re
import socket
import resource
import struct
# never leave core dumps behind: children inherit this rlimit, so a
# crashing example under test cannot drop a `core` file into the repo
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
import subprocess
import sys
import tempfile
import time

_scratch = tempfile.TemporaryDirectory(prefix="fdk-mock-")


def scratch(name):
    return os.path.join(_scratch.name, name)

# hello_window layout (keep in sync with examples/hello_window.c)
BG = 0xFF14141E
RED = 0xFFE0533F
BLUE = 0xFF4F9DEA
GREEN = 0xFF3FD068
OUTLINE = 0xFF8A8A9A

# opcodes we receive (requests)
WL_DISPLAY_SYNC = 0
WL_DISPLAY_GET_REGISTRY = 1
WL_REGISTRY_BIND = 0
WL_COMPOSITOR_CREATE_SURFACE = 0
WL_SHM_CREATE_POOL = 0
WL_SHM_POOL_CREATE_BUFFER = 0
WL_SHM_POOL_DESTROY = 1
WL_BUFFER_DESTROY = 0
WL_SURFACE_DESTROY = 0
WL_POINTER_SET_CURSOR = 0
WL_SURFACE_ATTACH = 1
WL_SURFACE_DAMAGE = 2
# the real wl_surface request order (wayland.xml) — the same table the
# client's surface_requests[] now carries, verified against the
# installed libwayland-client's wl_surface_interface
WL_SURFACE_FRAME = 3
WL_SURFACE_COMMIT = 6
WL_SURFACE_SET_BUFFER_SCALE = 8
WL_SURFACE_DAMAGE_BUFFER = 9
WL_SEAT_GET_POINTER = 0
WL_SEAT_GET_KEYBOARD = 1
DDM_CREATE_DATA_SOURCE = 0
DDM_GET_DATA_DEVICE = 1
DATA_SOURCE_OFFER = 0
DATA_SOURCE_DESTROY = 1
DATA_DEVICE_SET_SELECTION = 1
DATA_OFFER_RECEIVE = 1
XDG_WM_BASE_GET_XDG_SURFACE = 2
XDG_WM_BASE_PONG = 3
XDG_SURFACE_DESTROY = 0
XDG_SURFACE_GET_TOPLEVEL = 1
XDG_SURFACE_ACK_CONFIGURE = 4
XDG_TOPLEVEL_DESTROY = 0
XDG_TOPLEVEL_SET_TITLE = 2
XDG_TOPLEVEL_SET_APP_ID = 3
XDG_TOPLEVEL_MOVE = 5
XDG_TOPLEVEL_RESIZE = 6
XDG_TOPLEVEL_SET_MAXIMIZED = 9
XDG_TOPLEVEL_UNSET_MAXIMIZED = 10
XDG_TOPLEVEL_SET_MINIMIZED = 13
ZXDG_TOPLEVEL_DECORATION_SET_MODE = 1
ZXDG_DECORATION_MODE_SERVER = 2
ZXDG_DECORATION_MODE_CLIENT = 1

Iface = str  # role marker

client_out = ""  # the client's stdout, parsed by the scroll check


class ProtocolError(Exception):
    pass


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def i32(data, off):
    return struct.unpack_from("<i", data, off)[0]


class Server:
    """One connection, one client, the subset of a compositor we need."""

    def __init__(self, log, scenario="hello"):
        self.ti_manager = None
        self.text_input = None
        self.ime_enabled = False
        self.ime_fired = False
        self.dnd_phase = 0
        self.dnd_next_at = 0
        self.dnd_cancel_at = 0
        self.ime_password_seen = False
        self.ime_closed = False
        self.ime_surrounding = None
        self.log = log
        self.scenario = scenario
        # the colour management protocol's objects (the color scenario)
        self.color_manager = None
        self.color_outputs = {}          # wl_output id -> global name
        self.color_output_objects = {}   # wp_color_management_output id -> wl_output id
        self.color_surface_objects = {}  # wp_color_management_surface id -> wl_surface id
        self.color_surface_desc = {}     # wl_surface id -> its description
        self.color_creators = {}
        self.color_descs = {}
        self.color_identity = 0
        self.color_pixels_ok = None
        self.roles = {1: "display"}  # object id -> interface role
        self.pools = {}             # pool id -> (mmap, fd, size)
        self.buffers = {}           # buffer id -> (pool_id, offset, w, h, stride)
        self.current_buffer = None
        self.attaches = []          # (buffer_id, x, y)
        self.commits = 0
        self.acks = []
        self.pongs = []
        self.frame_cbs = []
        self.title = None
        self.app_id = None
        self.buf_frames = 0        # commits with a buffer attached
        self.pending_fds = []
        self.keyboard = None
        self.pointer = None
        self.pointer_serial = 0
        self.surface = None       # the window surface (first created)
        self.region_rects = {}      # wl_region id -> [(±, (x,y,w,h))]
        self.surfaces = {}          # id -> role name ("wl_surface")
        self.surface_buffers = {}   # surface id -> attached buffer id
        self.cursor_requests = []  # (serial, surface id, hx, hy)
        self.cursor_images = []     # snapshot per set_cursor: (w, h, bytes)
        self.next_serial = 100
        # server-allocated object ids, sequential from 0xff000000:
        # libwayland's client map reserves server ids strictly in
        # order (wl_map_reserve_new requires count == i or a free
        # slot) — a skipped id is rejected, a past-cap id is ENOSPC
        self.server_next = 0xff000000
        self.keymap_fd = None
        self.ddm = None
        self.data_device = None
        self.clip_source = None
        self.clip_offered = False
        # client-side decorations (xdg-decoration + toplevel actions)
        self.deco_mgr = None
        self.icon_mgr = None
        self.icon_obj = None
        self.icon_attach = None
        self.icon_buffer = None
        self.decoration = None
        self.deco_mode = None       # the client's set_mode request
        self.deco_confirmed = None  # the mode the mock answered with
        self.tl_moves = []          # (seat, serial) of xdg_toplevel.move
        self.tl_resizes = []        # (seat, serial, edges) of resize
        self.tl_maximized = []      # set_maximized / unset_maximized log
        self.tl_minimized = False
        self.tl_fullscreen = False
        self.tl_close_sent = False  # the mock never closes in the csd run
        # quiescence: damage-driven presentation means a scripted input
        # step can change no pixels (the list is at the bottom, the
        # pointer crossed no widget), so commit-count-based scripts end
        # on a settle timeout instead (armed per step, 0.8 s of silence)
        self.settle_armed = False
        self.settle_scenario = None

    # ---- wire helpers --------------------------------------------------

    def send(self, obj, opcode, payload=b"", fd=None):
        msg = struct.pack("<II", obj, (8 + len(payload)) << 16 | opcode) + payload
        if fd is None:
            self.conn.sendall(msg)
        else:
            # the fd rides as SCM_RIGHTS ancillary data with these bytes
            self.conn.sendmsg(
                [msg],
                [(socket.SOL_SOCKET, socket.SCM_RIGHTS,
                  struct.pack("i", fd))])

    def send_string_arg(self, s):
        raw = s.encode() + b"\0"
        pad = (-len(raw)) % 4
        return struct.pack("<I", len(raw)) + raw + b"\0" * pad

    def event_global(self, registry, name, interface, version):
        self.send(registry, 0,
                  struct.pack("<I", name) + self.send_string_arg(interface) +
                  struct.pack("<I", version))

    def event_done(self, callback, data=0):
        self.send(callback, 0, struct.pack("<I", data))

    def event_ping(self, wm_base, serial):
        self.send(wm_base, 0, struct.pack("<I", serial))

    def event_toplevel_configure(self, toplevel, w, h):
        self.send(toplevel, 0, struct.pack("<iiI", w, h, 0))  # empty states array

    def event_xdg_configure(self, xdg_surface, serial):
        self.send(xdg_surface, 0, struct.pack("<I", serial))

    def event_release(self, buffer):
        self.send(buffer, 0)

    def event_toplevel_close(self, toplevel):
        self.tl_close_sent = True
        self.send(toplevel, 1)

    def event_seat_caps(self, seat, caps):
        self.send(seat, 0, struct.pack("<I", caps))

    def event_pointer_enter(self, sx, sy):
        serial = self.next_serial
        self.next_serial += 1
        self.pointer_serial = serial
        self.send(self.pointer, 0,
                  struct.pack("<IIii", serial, self.surface, sx << 8, sy << 8))
        return serial

    def event_pointer_motion(self, sx, sy):
        # wl_pointer events: enter 0, leave 1, motion 2, button 3
        self.send(self.pointer, 2,
                  struct.pack("<Iii", 1000, sx << 8, sy << 8))

    def event_pointer_button(self, down):
        # button 272 (BTN_LEFT), state 1 pressed / 0 released
        serial = self.next_serial
        self.next_serial += 1
        self.send(self.pointer, 3,
                  struct.pack("<IIII", serial, 1000, 272, 1 if down else 0))

    def event_pointer_enter_s(self, serial, sx, sy):
        self.pointer_serial = serial
        self.send(self.pointer, 0,
                  struct.pack("<IIii", serial, self.surface, sx << 8, sy << 8))

    def event_pointer_motion_t(self, time, sx, sy):
        self.send(self.pointer, 2, struct.pack("<Iii", time, sx << 8, sy << 8))

    def event_pointer_button_ts(self, serial, time, down):
        self.send(self.pointer, 3,
                  struct.pack("<IIII", serial, time, 272, 1 if down else 0))

    def event_touch(self, opcode, args):
        # wl_touch: down(0) up(1) motion(2) frame(3) cancel(4)
        self.send(self.touch, opcode, args)

    def event_axis_source(self, source):
        # wl_pointer axis_source (opcode 6)
        self.send(self.pointer, 6, struct.pack("<I", source))

    def event_axis(self, axis, value, time=1000):
        # wl_pointer axis (opcode 4)
        self.send(self.pointer, 4, struct.pack("<IIi", time, axis, value))

    def event_axis_stop(self, axis, time=1000):
        # wl_pointer axis_stop (opcode 7)
        self.send(self.pointer, 7, struct.pack("<II", time, axis))

    def event_pointer_axis(self, dy):
        # wl_pointer.axis (opcode 4), vertical axis 0; 10 units = 1
        # wheel notch (the client is bound at seat v1: no frame event,
        # each axis event is one gesture)
        self.send(self.pointer, 4,
                  struct.pack("<IIi", 1000, 0, dy * 10 << 8))

    # ---- request decoding ----------------------------------------------

    def decode(self, obj, opcode, payload):
        if os.environ.get("FDK_MOCK_TRACE"):
            self.log(f"TRACE obj={obj} role={self.roles.get(obj)!r} "
                     f"op={opcode} len={len(payload)}")
        if os.environ.get("FDK_MOCK_RAW"):
            print(f"[raw] obj={obj} role={self.roles.get(obj)} "
                  f"opcode={opcode} len={len(payload)}")
        role = self.roles.get(obj)
        if role == "display":
            if opcode == WL_DISPLAY_GET_REGISTRY:
                self.registry = u32(payload, 0)
                self.buffer_scales = []
                self.roles[self.registry] = "registry"
                self.log(f"get_registry -> id {self.registry}")
                # advertise exactly what a minimal compositor needs
                self.event_global(self.registry, 1, "wl_compositor", 4)
                self.event_global(self.registry, 2, "wl_shm", 1)
                self.event_global(self.registry, 3, "xdg_wm_base", 2 if self.scenario=="fractional" else 1)
                self.event_global(self.registry, 4, "wl_seat", 1)
                self.event_global(self.registry, 5,
                                  "wl_data_device_manager", 1)
                self.event_global(self.registry, 7,
                                  "zwp_text_input_manager_v3", 1)
                self.event_global(self.registry, 8,
                                  "zxdg_decoration_manager_v1", 1)
                self.event_global(self.registry, 10, "xdg_activation_v1",
                                  1)
                if self.scenario == "relative":
                    # B11: the relative-pointer protocol
                    self.event_global(self.registry, 14,
                                      "zwp_relative_pointer_manager_v1",
                                      1)
                if self.scenario == "constraint":
                    # B11: the pointer-constraints protocol
                    self.event_global(self.registry, 13,
                                      "zwp_pointer_constraints_v1", 1)
                if self.scenario == "fractional":
                    self.event_global(self.registry, 63, "ext_background_effect_manager_v1", 1)
                    self.event_global(self.registry, 61, "wl_output", 2)
                    self.event_global(self.registry, 62, "wl_output", 2)
                    self.outputs = {}
                    # B12: the fractional-scale path: the client must
                    # build the viewport + fractional objects and
                    # follow the preferred scale
                    self.event_global(self.registry, 15,
                                      "wp_fractional_scale_manager_v1",
                                      1)
                    self.event_global(self.registry, 16,
                                      "wp_viewporter", 1)
                if self.scenario == "color":
                    # the colour management protocol: a Display P3 SDR
                    # output (61) and a Rec. 2100 PQ HDR one (62)
                    self.event_global(self.registry, 61, "wl_output", 2)
                    self.event_global(self.registry, 62, "wl_output", 2)
                    self.event_global(self.registry, 17,
                                      "wp_color_manager_v1", 1)
                if self.scenario == "seats":
                    # B11: a second seat exists; the client must bind
                    # it too and tag its events
                    self.event_global(self.registry, 12, "wl_seat", 1)
                if self.scenario == "primary":
                    # B9: the primary-selection protocol, advertised only
                    # when the scenario exercises it
                    self.event_global(self.registry, 11,
                                      "zwp_primary_selection_device_manager_v1",
                                      1)
                if self.scenario == "icon":
                    # the toplevel-icon protocol: the manager must be
                    # bound and used to attach an icon to the toplevel
                    self.event_global(self.registry, 9,
                                      "xdg_toplevel_icon_manager_v1", 1)
                if self.scenario in ("scale", "text_lcd", "wm"):
                    # per-monitor scale: the client must bind v2 and
                    # grow its buffers before the first configure; the
                    # LCD scenario announces the panel's subpixel order
                    self.event_global(self.registry, 6, "wl_output", 2)
            elif opcode == WL_DISPLAY_SYNC:
                cb = u32(payload, 0)
                self.roles[cb] = "callback"
                self.log(f"sync -> callback {cb}")
                self.event_done(cb)
            else:
                raise ProtocolError(f"display opcode {opcode}")
        elif role == "registry":
            if opcode != WL_REGISTRY_BIND:
                raise ProtocolError(f"registry opcode {opcode}")
            name = u32(payload, 0)
            slen = u32(payload, 4)
            iface = payload[8:8 + slen - 1].decode()
            version = u32(payload, 8 + ((slen + 3) & ~3))
            new_id = u32(payload, 12 + ((slen + 3) & ~3))
            self.roles[new_id] = iface
            self.log(f"bind {iface} v{version} name={name} -> id {new_id}")
            if iface == "xdg_wm_base":
                self.wm_base = new_id
            elif iface == "wp_color_manager_v1":
                # what a compositor supports: perceptual, the parametric
                # creators and set_luminances, the gamma 2.2 / sRGB / PQ
                # curves and the sRGB / BT.2020 / Display P3 / Adobe RGB
                # primaries, then done (no BT.1886: Rec. 2020 cannot be
                # described here)
                self.color_manager = new_id
                self.send(new_id, 0, struct.pack("<I", 0))
                for feature in (1, 4):
                    self.send(new_id, 1, struct.pack("<I", feature))
                for tf in (2, 9, 11):
                    self.send(new_id, 2, struct.pack("<I", tf))
                for primaries in (1, 6, 9, 10):
                    self.send(new_id, 3, struct.pack("<I", primaries))
                self.send(new_id, 4, b"")
                self.log(f"color manager {new_id}: perceptual, parametric, "
                         "tf 2 9 11, primaries 1 6 9 10")
            elif iface == "wl_output":
                self.output = new_id
                if self.scenario == "color":
                    # the first output bound is the Display P3 one
                    self.color_outputs.setdefault(new_id, name)
                if self.scenario == "fractional":
                    self.outputs[name] = new_id
                    self.send(new_id, 3, struct.pack("<i", name - 60))
                    self.send(new_id, 2, b"")
                if self.scenario == "scale":
                    # wl_output.scale is opcode 3, done is opcode 2
                    self.send(new_id, 3, struct.pack("<i", 2))
                    self.send(new_id, 2)
                    self.log("-> output scale 2")
                elif self.scenario == "text_lcd":
                    # wl_output.geometry (opcode 0): x, y, physical size in
                    # mm, subpixel layout (2 = rgb: red leftmost), make,
                    # model, transform; then done (opcode 2)
                    self.send(new_id, 0,
                              struct.pack("<iiiii", 0, 0, 530, 300, 2)
                              + self.send_string_arg("mock")
                              + self.send_string_arg("panel")
                              + struct.pack("<i", 0))
                    self.send(new_id, 2)
                    self.log("-> output geometry: rgb subpixels")
            elif iface == "ext_background_effect_manager_v1":
                self.send(new_id,0,struct.pack("<I",1))
            elif iface == "zwp_text_input_manager_v3":
                self.ti_manager = new_id
            elif iface == "zxdg_decoration_manager_v1":
                self.deco_mgr = new_id
            elif iface == "xdg_toplevel_icon_manager_v1":
                self.icon_mgr = new_id
                # the preferred sizes handshake, then done: the client
                # may set its icon any size; the events are advisory
                self.send(new_id, 0, struct.pack("<i", 32))
                self.send(new_id, 1)
                self.log("-> icon_size 32, done")
            elif iface == "wl_seat":
                if not getattr(self, "seat", 0):
                    self.seat = new_id
                else:
                    self.seat2 = new_id
                # pointer + keyboard; the inputrate scenario's touch
                # flow needs the touch cap too
                self.event_seat_caps(new_id, 7 if self.scenario
                                     == "inputrate" else 3)
            elif iface == "xdg_activation_v1":
                self.activation = new_id
        elif role == "xdg_toplevel_icon_manager_v1":
            # create_icon(1) -> new xdg_toplevel_icon_v1;
            # set_icon(2, toplevel, icon?) attaches it
            if opcode == 1:
                iid = u32(payload, 0)
                self.icon_obj = iid
                self.roles[iid] = "xdg_toplevel_icon_v1"
                self.log(f"create_icon -> id {iid}")
            elif opcode == 2:
                tl, ic = struct.unpack_from("<II", payload, 0)
                self.icon_attach = (tl, ic)
                self.log(f"set_icon toplevel {tl} icon {ic}")
        elif role == "xdg_toplevel_icon_v1":
            # destroy(0), set_name(1, s), add_buffer(2, buffer, scale)
            if opcode == 0:
                self.log("toplevel icon destroy")
            elif opcode == 1:
                self.log("toplevel icon set_name (unused here)")
            elif opcode == 2:
                bid, scale = struct.unpack_from("<II", payload, 0)
                buf = self.buffers.get(bid)
                if buf is None:
                    raise ProtocolError("add_buffer with unknown buffer")
                pool, off, w, h, stride = buf
                import mmap as _mmap
                mem = self.pools[pool][0]
                # ARGB8888 in the pool at offset; verify the pixels
                npx = w * h
                pixels = struct.unpack_from(f"<{npx}I", mem, off)
                self.icon_buffer = (bid, w, h, scale, pixels)
                self.log(f"toplevel icon add_buffer {w}x{h} "
                         f"scale {scale} first px {pixels[0]:#010x}")
        elif role == "zwp_text_input_manager_v3":
            # get_text_input (1): new_id, seat
            if opcode != 1:
                raise ProtocolError("ti_manager opcode")
            tid = u32(payload, 0)
            seat = u32(payload, 4)
            self.text_input = tid
            self.roles[tid] = "zwp_text_input_v3"
            self.log(f"get_text_input seat {seat} -> id {tid}")
        elif role == "zxdg_decoration_manager_v1":
            # get_toplevel_decoration (1): new_id, toplevel
            if opcode != 1:
                raise ProtocolError("deco manager opcode")
            did, tl = struct.unpack_from("<II", payload, 0)
            if tl != self.toplevel:
                raise ProtocolError("decoration for unknown toplevel")
            self.decoration = did
            self.roles[did] = "zxdg_toplevel_decoration_v1"
            self.log(f"get_toplevel_decoration toplevel {tl} -> id {did}")
        elif role == "zxdg_toplevel_decoration_v1":
            if opcode == ZXDG_TOPLEVEL_DECORATION_SET_MODE:
                self.deco_mode = u32(payload, 0)
                self.log(f"decoration set_mode {self.deco_mode} "
                         f"({'client' if self.deco_mode == ZXDG_DECORATION_MODE_CLIENT else 'server'})")
                # the compositor confirms the mode back (configure, op 0)
                self.deco_confirmed = ZXDG_DECORATION_MODE_CLIENT
                self.send(self.decoration, 0,
                          struct.pack("<I", ZXDG_DECORATION_MODE_CLIENT))
            elif opcode == 0:  # destroy
                self.log("decoration destroy")
            else:
                raise ProtocolError("decoration opcode")
        elif role == "zwp_text_input_v3":
            if opcode == 1:  # enable
                self.ime_enabled = True
                self.ime_fired = False
                self.log("text_input enable")
            elif opcode == 2:  # disable
                self.ime_enabled = False
                self.log("text_input disable")
            elif opcode == 3:  # set_surrounding_text: string, int, int
                slen = u32(payload, 0)
                stext = payload[4:4 + max(0, slen - 1)].decode(
                    errors="replace")
                cursor, anchor = struct.unpack_from("<ii",payload,4+((slen+3)&~3))
                if self.ime_password_seen and (stext or cursor or anchor):
                    raise ProtocolError("private surrounding state leaked")
                if not (0 <= cursor < slen and 0 <= anchor < slen):
                    raise ProtocolError("invalid IME offsets")
                if self.scenario == "fractional" and stext == "aéz":
                    self.log(f"selection {cursor} {anchor}")
                self.ime_surrounding = stext
                self.log(f"text_input set_surrounding_text "
                         f"'{stext}'")
            elif opcode == 7:  # commit: the state batch takes effect
                self.log("text_input commit")
                if (self.scenario == "ime2" and self.ime_enabled
                        and not self.ime_fired):
                    # seed the entry with text first: the deletion must
                    # have something to delete, and the surrounding
                    # update that follows proves text flows when the
                    # field is NOT a password
                    self.ime_fired = True
                    self.send(self.text_input, 0,
                              struct.pack("<I", self.surface or 0))
                    self.send(self.text_input, 3,
                              self.send_string_arg("Hello world"))
                    self.send(self.text_input, 5, struct.pack("<I", 2))
                    self.log("-> enter, commit_string 'Hello world', "
                             "done 2")
                elif (self.ime_enabled and self.scenario == "ime"
                        and not self.ime_fired):
                    self.ime_fired = True
                    # the scripted input method: enter + a preedit batch
                    ti = self.text_input
                    self.send(ti, 0, struct.pack("<I", self.surface or 0))
                    self.send(ti, 2,
                              self.send_string_arg("H\u00e9llo")
                              + struct.pack("<ii", 0, 5))
                    self.send(ti, 5, struct.pack("<I", 1))
                    self.log("-> enter, preedit_string H\u00e9llo, done")
            elif opcode == 5:  # set_content_type: purpose, hints
                purpose = u32(payload, 4)
                if self.scenario == "ime2" and purpose == 8:
                    # the password hint: from here no surrounding text
                    # may reach the wire
                    self.ime_password_seen = True
                self.log("text_input set_content_type "
                         f"{purpose}")
            elif opcode == 6:
                self.log(f"ime rect {struct.unpack('<iiii',payload)}")
            elif opcode in (0, 4):
                pass  # destroy, change cause, cursor rect
            else:
                raise ProtocolError(f"text_input opcode {opcode}")
        elif role == "xdg_activation_v1":
            # get_activation_token(0) -> token; activate(1, token, surface)
            if opcode == 0:
                tid = u32(payload, 0)
                self.roles[tid] = "xdg_activation_token_v1"
                self.log(f"activation get_activation_token -> {tid}")
            elif opcode == 1:
                slen = u32(payload, 0)
                token = payload[4:4 + slen - 1].decode()
                surface = u32(payload, 4 + ((slen + 3) & ~3))
                self.log(f"activation activate token={token!r} "
                         f"surface={surface}")
        elif role == "xdg_activation_token_v1":
            # set_title(0) / set_app_id(1) / commit(2) / destroy(3)
            if opcode in (0, 1):
                slen = u32(payload, 0)
                value = payload[4:4 + slen - 1].decode()
                self.log(f"activation token "
                         f"{'set_title' if opcode == 0 else 'set_app_id'} "
                         f"{value!r}")
            elif opcode == 2:
                # done(serial, token-string): opcode 0
                self.send(obj, 0, struct.pack("<I", 1)
                          + self.send_string_arg("mock-activation-token"))
                self.log("activation token done -> "
                         "'mock-activation-token'")
            # destroy(3): the object goes away; the log already named it
        elif role == "wl_compositor":
            if opcode == 1:  # create_region -> wl_region
                rid = u32(payload, 0)
                self.roles[rid] = "wl_region"
                self.region_rects[rid] = []
                self.log(f"region create {rid}")
            elif opcode != WL_COMPOSITOR_CREATE_SURFACE:
                raise ProtocolError("compositor opcode")
            else:
                sid = u32(payload, 0)
                if self.surface is None:
                    self.surface = sid  # the window; later ones cursors
                self.surfaces[sid] = True
                self.roles[sid] = "wl_surface"
        elif role == "wl_shm":
            if opcode != WL_SHM_CREATE_POOL:
                raise ProtocolError("shm opcode")
            pid = u32(payload, 0)
            size = i32(payload, 4)
            fd = self.take_fd()
            if fd is None:
                raise ProtocolError("create_pool without an fd")
            import mmap as _mmap
            mem = _mmap.mmap(fd, size)
            self.pools[pid] = (mem, fd, size)
            self.roles[pid] = "wl_shm_pool"
            self.log(f"create_pool id {pid}: size {size}, fd {fd}")
        elif role == "wl_shm_pool":
            if opcode == WL_SHM_POOL_CREATE_BUFFER:
                bid = u32(payload, 0)
                offset, w, h, stride, fmt = struct.unpack_from("<iiiii", payload, 4)
                pool = self.pools.get(obj)
                if pool is None:
                    raise ProtocolError("buffer from unknown pool")
                if fmt != 0:
                    raise ProtocolError(f"format {fmt} != ARGB8888")
                if stride != w * 4:
                    raise ProtocolError(f"stride {stride} != w*4 {w*4}")
                self.buffers[bid] = (obj, offset, w, h, stride)
                self.roles[bid] = "wl_buffer"
                self.log(f"create_buffer id {bid}: {w}x{h} offset {offset}")
            elif opcode == WL_SHM_POOL_DESTROY:
                self.log("pool destroy")
        elif role == "wl_buffer":
            if opcode == WL_BUFFER_DESTROY:
                self.log(f"buffer {obj} destroy")
            else:
                raise ProtocolError("buffer opcode")
        elif role == "ext_background_effect_manager_v1":
            if opcode == 1:
                self.roles[u32(payload,0)] = "ext_background_effect_surface_v1"
        elif role == "ext_background_effect_surface_v1":
            if opcode == 1:
                region = u32(payload,0)
                self.log(f"blur {self.region_rects[region] if region else None}")
        elif role == "wl_region":
            # add(1) / subtract(2): the rects that become the input
            # region when the surface adopts them
            if opcode in (1, 2):
                x, y, w, h = struct.unpack_from("<iiii", payload, 0)
                self.region_rects[obj].append(
                    ("+" if opcode == 1 else "-", (x, y, w, h)))
                self.log(f"region {'add' if opcode == 1 else 'subtract'}"
                         f" {(x, y, w, h)}")
            # destroy(0): the object goes away; adopted regions keep
            # their effect
        elif role == "wp_color_manager_v1":
            # get_output(1): new object + wl_output; get_surface(2):
            # new object + wl_surface; create_parametric_creator(5)
            if opcode == 1:
                nid, oid = u32(payload, 0), u32(payload, 4)
                self.roles[nid] = "wp_color_management_output_v1"
                self.color_output_objects[nid] = oid
                self.log(f"output object {nid} for output {oid}")
            elif opcode == 2:
                nid, sid = u32(payload, 0), u32(payload, 4)
                self.roles[nid] = "wp_color_management_surface_v1"
                self.color_surface_objects[nid] = sid
                self.log(f"surface object {nid} for surface {sid}")
            elif opcode == 5:
                nid = u32(payload, 0)
                self.roles[nid] = "wp_image_description_creator_params_v1"
                self.color_creators[nid] = {"tf": 0, "primaries": 0, "luminances": None}
            elif opcode == 0:
                pass  # destroy
            else:
                raise ProtocolError(f"color manager opcode {opcode}")
        elif role == "wp_image_description_creator_params_v1":
            # set_tf_named(1), set_primaries_named(3), set_luminances(5),
            # create(0): the new description is ready at once
            creator = self.color_creators.get(obj)
            if creator is None:
                raise ProtocolError("creator request on an unknown object")
            if opcode == 1:
                creator["tf"] = u32(payload, 0)
            elif opcode == 3:
                creator["primaries"] = u32(payload, 0)
            elif opcode == 5:
                creator["luminances"] = struct.unpack_from("<III", payload, 0)
            elif opcode == 0:
                nid = u32(payload, 0)
                self.roles[nid] = "wp_image_description_v1"
                self.color_descs[nid] = dict(creator)
                del self.color_creators[obj]
                self.color_identity += 1
                self.send(nid, 1, struct.pack("<I", self.color_identity))
                self.log(f"description {nid}: tf {creator['tf']} primaries "
                         f"{creator['primaries']} luminances {creator['luminances']} -> ready")
            else:
                raise ProtocolError(f"creator opcode {opcode}")
        elif role == "wp_color_management_output_v1":
            # get_image_description(1): ready, and its information tells
            # the output's space when asked
            if opcode == 1:
                nid = u32(payload, 0)
                self.roles[nid] = "wp_image_description_v1"
                name = self.color_outputs.get(self.color_output_objects.get(obj))
                self.color_descs[nid] = {"output": name}
                self.color_identity += 1
                self.send(nid, 1, struct.pack("<I", self.color_identity))
                self.log(f"description {nid} of output {name} -> ready")
            elif opcode != 0:
                raise ProtocolError(f"color output opcode {opcode}")
        elif role == "wp_image_description_v1":
            # get_information(1): the information events, then done
            if opcode == 1:
                nid = u32(payload, 0)
                self.roles[nid] = "wp_image_description_info_v1"
                desc = self.color_descs.get(obj, {})
                if "output" in desc:
                    # 61: Display P3, sRGB curve, 0.5..600 cd/m², 203 white;
                    # 62: BT.2020 with PQ, 0.005..1,000 cd/m², 203 white
                    if desc["output"] == 61:
                        tf, primaries, luminances = 9, 9, (5000, 600, 2030000)
                    else:
                        tf, primaries, luminances = 11, 6, (50, 1000, 2030000)
                    self.send(nid, 5, struct.pack("<I", tf))
                    self.send(nid, 3, struct.pack("<I", primaries))
                    self.send(nid, 6, struct.pack("<III", *luminances))
                    self.send(nid, 0, b"")
                    self.log(f"output {desc['output']}: tf {tf} primaries "
                             f"{primaries} luminances {luminances}")
            elif opcode != 0:
                raise ProtocolError(f"image description opcode {opcode}")
        elif role == "wp_color_management_surface_v1":
            # set_image_description(1): the description and the intent
            if opcode == 1:
                did, intent = u32(payload, 0), u32(payload, 4)
                desc = self.color_descs.get(did)
                if desc is None or "output" in desc:
                    raise ProtocolError("set_image_description of an unknown description")
                sid = self.color_surface_objects.get(obj)
                self.color_surface_desc[sid] = desc
                self.log(f"surface {sid}: description tf={desc['tf']} "
                         f"primaries={desc['primaries']} intent={intent}")
            elif opcode not in (0, 2):
                raise ProtocolError(f"color surface opcode {opcode}")
        elif role == "wl_surface":
            if opcode == WL_SURFACE_ATTACH:
                bid, x, y = struct.unpack_from("<Iii", payload, 0)
                if bid not in self.buffers:
                    raise ProtocolError(f"attach of unknown buffer {bid}")
                if obj == self.surface:
                    self.current_buffer = bid
                    self.attaches.append((bid, x, y))
                    self.log(f"attach buffer {bid} at {x},{y}")
                else:
                    # cursor surface: snapshot the pixels now — the
                    # client writes them before set_cursor/attach, so
                    # the snapshot belongs to the current shape
                    pool_id, off, w, h, stride = self.buffers[bid]
                    mem = self.pools[pool_id][0]
                    snap = bytes(mem[off:off + w * h * 4])
                    self.cursor_images.append((w, h, snap))
                    if not hasattr(self, "cursor_bufs"):
                        self.cursor_bufs = []
                    self.cursor_bufs.append(bid)
                    self.log(f"cursor surface {obj} attach {bid} {w}x{h}")
            elif opcode == WL_SURFACE_DAMAGE:
                self.log(f"damage {struct.unpack_from('<iiii', payload, 0)}")
            elif opcode == WL_SURFACE_SET_BUFFER_SCALE:
                f = struct.unpack_from("<i", payload, 0)[0]
                self.buffer_scales.append(f)
                self.log(f"set_buffer_scale {f}")
            elif opcode == WL_SURFACE_DAMAGE_BUFFER:
                self.log(
                    f"damage_buffer "
                    f"{struct.unpack_from('<iiii', payload, 0)}")
            elif opcode == WL_SURFACE_FRAME:
                # frame pacing on the wire: one callback is owed at a
                # time — a client that asks for another while the
                # compositor still owes a frame presents ahead of it
                # (and, on a GPU-presented window, left the pacing to the
                # driver, whose own wait inside the swap blocked the
                # event loop whenever the compositor withheld the frame)
                if self.frame_cbs:
                    raise ProtocolError(
                        "frame callback requested while one is still owed")
                cb = u32(payload, 0)
                self.roles[cb] = "callback"
                self.frame_cbs.append(cb)
            elif opcode == 5:  # set_input_region(region or none)
                rid = u32(payload, 0)
                if rid == 0:
                    self.log("surface set_input_region none (full)")
                else:
                    rects = self.region_rects.get(rid, [])
                    self.log(f"surface set_input_region {rects}")
            elif opcode == WL_SURFACE_COMMIT:
                self.commits += 1
                self.on_commit(obj)
            elif opcode == WL_SURFACE_DESTROY:
                self.log("surface destroy")
        elif role == "xdg_wm_base":
            if opcode == XDG_WM_BASE_GET_XDG_SURFACE:
                # wire order follows the XML: the new_id comes first
                # (signature "no": id: new_id, surface: object)
                xid, sid = u32(payload, 0), u32(payload, 4)
                if sid != self.surface and sid not in self.roles:
                    raise ProtocolError("xdg_surface for unknown surface")
                if sid == self.surface:
                    self.xdg_surface = xid
                self.roles[xid] = "xdg_surface"
            elif opcode == XDG_WM_BASE_PONG:
                self.pongs.append(u32(payload, 0))
                self.log(f"pong {self.pongs[-1]}")
            else:
                raise ProtocolError("wm_base opcode")
        elif role == "xdg_surface":
            if opcode == XDG_SURFACE_GET_TOPLEVEL:
                tid = u32(payload, 0)
                self.toplevel = tid
                self.roles[tid] = "xdg_toplevel"
            elif opcode == XDG_SURFACE_ACK_CONFIGURE:
                self.acks.append(u32(payload, 0))
                self.log(f"ack_configure {self.acks[-1]}")
                if (self.scenario == "inputrate" and self.acks
                        and not getattr(self, "rate_sent", False)):
                    self.rate_sent = True
                    self.event_pointer_enter_s(1000, 60, 40)
                    # the burst: 100 motions in one batch, distinct
                    # times — none may be dropped or coalesced
                    for i in range(100):
                        self.event_pointer_motion_t(2000 + i, 60 + i,
                                                    40)
                    self.log("-> 100 motions burst")
                    # the pinch: two contacts, one move apart, cancel
                    self.event_touch(0, struct.pack(
                        "<IIIiii", 1001, 2100, self.surface, 10,
                        40 << 8, 30 << 8))
                    self.event_touch(0, struct.pack(
                        "<IIIiii", 1002, 2101, self.surface, 11,
                        80 << 8, 30 << 8))
                    self.event_touch(3, b"")  # frame
                    self.event_touch(2, struct.pack(
                        "<Iiii", 2102, 10, 30 << 8, 30 << 8))
                    self.event_touch(2, struct.pack(
                        "<Iiii", 2103, 11, 90 << 8, 30 << 8))
                    self.event_touch(3, b"")  # frame
                    self.event_touch(4, b"")  # cancel
                    self.log("-> two touches apart, then cancel")
                if (self.scenario == "axes" and self.acks
                        and not getattr(self, "axes_sent", False)):
                    self.axes_sent = True
                    self.event_pointer_enter_s(900, 70, 40)
                    # a finger drag, then a fling, then the stop
                    self.event_axis_source(1)
                    self.event_axis(0, 512, 1300)
                    self.event_axis_source(2)
                    self.event_axis(0, 1280, 1301)
                    self.event_axis_stop(0, 1302)
                    self.log("-> finger + fling axes with a stop")
                if (self.scenario == "seats"
                        and getattr(self, "pointer2", 0)
                        and not getattr(self, "seats_sent", False)
                        and self.acks):
                    self.seats_sent = True
                    # first the primary seat's pointer...
                    self.event_pointer_enter_s(800, 30, 40)
                    self.event_pointer_motion_t(1200, 30, 40)
                    # ...then the second seat's own pointer
                    ser = 810
                    self.send(self.pointer2, 0, struct.pack(
                        "<IIii", ser, self.surface, 90 << 8, 40 << 8))
                    self.send(self.pointer2, 2, struct.pack(
                        "<Iii", 1201, 90 << 8, 40 << 8))
                    self.send(self.pointer2, 3, struct.pack(
                        "<IIII", 811, 1202, 272, 1))
                    self.log("-> both seats' pointers moved")
                if (self.scenario == "inputts"
                        and not getattr(self, "inputts_sent", False)):
                    self.inputts_sent = True
                    # deterministic times and serials for the demo to
                    # report back exactly
                    self.event_pointer_enter_s(777, 60, 40)
                    self.event_pointer_motion_t(1111, 60, 40)
                    self.event_pointer_button_ts(778, 1112, True)
                    self.event_pointer_button_ts(779, 1113, False)
                    self.log("-> pointer events with known time/serial")
                    if self.keyboard and not getattr(self,
                                                     "inputts_key_sent",
                                                     False):
                        self.inputts_key_sent = True
                        kb = self.keyboard
                        import tempfile
                        f = tempfile.TemporaryFile()
                        data = self.KEYMAP.encode()
                        f.write(data)
                        f.flush()
                        self.send(kb, 0, struct.pack("<II", 1, len(data)),
                                  fd=f.fileno())
                        f.close()
                        self.send(kb, 1, struct.pack("<III", 780,
                                                     self.surface, 0))
                        self.send(kb, 3, struct.pack("<IIII", 781, 1114,
                                                     30, 1))
                        self.log("-> key with known time/serial")
                if getattr(self, "dnd_armed", False):
                    # the surface exists and is configured: run the
                    # drag gesture now (the demo commits nothing further
                    # until the drop arrives)
                    self.dnd_armed = False
                    self.event_pointer_enter(150, 15)
                    self.drag_takeover()
                    self.event_pointer_motion(150, 15)
                    self.event_pointer_button(False)
                    self.log("-> drag offered + released over the entry")
            elif opcode == XDG_SURFACE_DESTROY:
                self.log("xdg_surface destroy")
        elif role == "xdg_toplevel":
            if opcode == XDG_TOPLEVEL_SET_TITLE:
                slen = u32(payload, 0)
                self.title = payload[4:4 + slen - 1].decode()
                self.log(f"set_title {self.title!r}")
            elif opcode == XDG_TOPLEVEL_SET_APP_ID:
                slen = u32(payload, 0)
                self.app_id = payload[4:4 + slen - 1].decode()
                self.log(f"set_app_id {self.app_id!r}")
            elif opcode == XDG_TOPLEVEL_MOVE:
                seat, serial = struct.unpack_from("<II", payload, 0)
                self.tl_moves.append((seat, serial))
                self.log(f"toplevel move (seat {seat}, serial {serial})")
            elif opcode == XDG_TOPLEVEL_RESIZE:
                seat, serial, edges = struct.unpack_from("<III", payload, 0)
                self.tl_resizes.append((seat, serial, edges))
                self.log(f"toplevel resize (seat {seat}, serial {serial}, "
                         f"edges {edges:#x})")
            elif opcode == XDG_TOPLEVEL_SET_MAXIMIZED:
                self.tl_maximized.append(True)
                self.log("toplevel set_maximized")
            elif opcode == XDG_TOPLEVEL_UNSET_MAXIMIZED:
                self.tl_maximized.append(False)
                self.log("toplevel unset_maximized")
            elif opcode == XDG_TOPLEVEL_SET_MINIMIZED:
                self.tl_minimized = True
                self.log("toplevel set_minimized")
            elif opcode == 11:  # D2: set_fullscreen(output?)
                self.tl_fullscreen = True
                self.log("toplevel set_fullscreen")
            elif opcode == 12:  # D2: unset_fullscreen
                self.tl_fullscreen = False
                self.log("toplevel unset_fullscreen")
            elif opcode == 7:  # D2: set_max_size(w, h)
                w, h = struct.unpack_from("<ii", payload, 0)
                self.log(f"toplevel set_max_size {w}x{h}")
            elif opcode == 8:  # D2: set_min_size(w, h)
                w, h = struct.unpack_from("<ii", payload, 0)
                self.tl_min_sizes = getattr(self, "tl_min_sizes", [])
                self.tl_min_sizes.append((w, h))
                self.log(f"toplevel set_min_size {w}x{h}")
            elif opcode == 1:  # D2: set_parent(toplevel?)
                parent = u32(payload, 0)
                self.tl_parent = parent
                self.log(f"toplevel set_parent {parent}")
            elif opcode == XDG_TOPLEVEL_DESTROY:
                self.log("toplevel destroy")
        elif role == "wl_seat":
            if opcode == 2:  # WL_SEAT_GET_TOUCH
                self.touch = u32(payload, 0)
                self.roles[self.touch] = "wl_touch"
            if opcode == WL_SEAT_GET_POINTER:
                pid = u32(payload, 0)
                self.roles[pid] = "wl_pointer"
                if getattr(self, "seat2", 0) and obj == self.seat2:
                    self.pointer2 = pid
                    self.log("second seat pointer")
                else:
                    self.pointer = pid
            elif opcode == WL_SEAT_GET_KEYBOARD:
                self.keyboard = u32(payload, 0)
                self.roles[self.keyboard] = "wl_keyboard"
        elif role == "wl_pointer":
            if opcode != WL_POINTER_SET_CURSOR:
                raise ProtocolError("pointer opcode")
            serial, sid, hx, hy = struct.unpack_from("<IIii", payload, 0)
            self.cursor_requests.append((serial, sid, hx, hy))
            self.log(f"set_cursor serial {serial} surface {sid} "
                     f"hotspot {hx},{hy}")
        elif role == "wp_fractional_scale_manager_v1":
            # get_fractional_scale(1): new fractional object + surface
            if opcode == 1:
                fid = u32(payload, 0)
                self.roles[fid] = "wp_fractional_scale_v1"
                self.fractional = fid
                self.send(u32(payload, 4), 0, struct.pack("<I", self.outputs[61]))
                self.expect_frac = 180  # prefer 1.5 to start
                self.send(fid, 0, struct.pack("<I", 180))
                self.log("-> preferred scale 180 (1.5)")
        elif role == "wp_viewporter":
            # get_viewport(1): new viewport object + surface
            if opcode == 1:
                vid = u32(payload, 0)
                self.roles[vid] = "wp_viewport"
                self.viewport = vid
        elif role == "wp_viewport":
            # set(2): width, height — the logical mapping
            if opcode == 2:
                vw, vh = struct.unpack_from("<ii", payload, 0)
                self.log(f"viewport set {vw}x{vh}")
        elif role == "zwp_relative_pointer_manager_v1":
            # requests: destroy(0), get_relative_pointer(1)
            if opcode == 1:
                rid = u32(payload, 0)
                self.roles[rid] = "zwp_relative_pointer"
                self.log("relative pointer created")
                # a deterministic delta: dx=5.0, dy=7.0 in 120.8
                # fixed (each axis = hi<<32|lo, value/256)
                self.send(rid, 0, struct.pack("<IIIII",
                                              1400, 0, 5 * 256,
                                              0, 7 * 256))
                self.log("-> relative motion 5,7")
        elif role == "zwp_pointer_constraints_v1":
            # requests: destroy(0), lock(1), confine(2)
            if opcode in (1, 2):
                cid, sid, pid = struct.unpack_from("<III", payload, 0)
                self.roles[cid] = ("zwp_locked_pointer"
                                   if opcode == 1
                                   else "zwp_confined_pointer")
                kind = "locked" if opcode == 1 else "confined"
                self.send(cid, 0, b"")  # the activation event
                self.log(f"-> {kind}: the compositor activated it")
        elif role in ("zwp_locked_pointer", "zwp_confined_pointer"):
            if opcode == 0:
                self.log("constraint released (destroy)")
        elif role == "zwp_primary_selection_device_manager_v1":
            # requests: destroy(0), create_source(1), get_device(2)
            if opcode == 1:
                self.primary_source = u32(payload, 0)
                self.roles[self.primary_source] = "zwp_primary_source"
                self.log("primary create_source")
            elif opcode == 2:
                self.primary_device = u32(payload, 0)
                self.roles[self.primary_device] = "zwp_primary_device"
                self.log("primary get_device")
        elif role == "zwp_primary_source":
            # requests: offer(0), destroy(1); events: cancelled(0)
            if opcode == 0:
                slen = u32(payload, 0)
                mime = payload[4:4 + slen - 1].decode()
                self.log(f"primary source offers {mime!r}")
            elif opcode == 1:
                self.log("primary source destroy")
        elif role == "zwp_primary_device":
            # requests: set_selection(0), destroy(1)
            if opcode == 0:
                sid = u32(payload, 0)
                if sid != getattr(self, "primary_source", 0):
                    raise ProtocolError("primary set_selection: "
                                        "unknown source")
                self.log("primary set_selection -> mock takes over")
                # the client lost the primary: tell it, then announce
                # our own offer so its reads go through the real path
                self.send(sid, 1, b"")  # source cancelled (opcode 1)
                offer_id = self.server_next
                self.server_next += 1
                self.roles[offer_id] = "zwp_primary_offer"
                # device events: data_offer(0), selection(1)
                self.send(self.primary_device, 0,
                          struct.pack("<I", offer_id))
                self.send(offer_id, 0,
                          self.send_string_arg("text/plain;charset=utf-8"))
                self.send(self.primary_device, 1,
                          struct.pack("<I", offer_id))
                self.log("-> mock primary offer announced")
        elif role == "zwp_primary_offer":
            # requests: receive(0), destroy(1); events: offer(0)
            if opcode == 0:
                slen = u32(payload, 0)
                payload[4:4 + slen - 1].decode()
                fd = self.take_fd()
                if fd is None:
                    raise ProtocolError("primary receive without an fd")
                os.write(fd, b"mock primary text")
                os.close(fd)
                self.log("primary receive -> mock wrote its text")
        elif role == "wl_data_device_manager":
            if opcode == DDM_CREATE_DATA_SOURCE:
                self.clip_source = u32(payload, 0)
                self.roles[self.clip_source] = "wl_data_source"
                self.log("create_data_source")
            elif opcode == DDM_GET_DATA_DEVICE:
                self.data_device = u32(payload, 0)
                self.roles[self.data_device] = "wl_data_device"
                self.log("get_data_device")
                if self.scenario == "dnd":
                    # the surface may not exist yet; the script runs at
                    # the first commit (see on_commit's dnd arm)
                    self.dnd_armed = True
        elif role == "wl_data_source":
            if opcode == DATA_SOURCE_OFFER:
                slen = u32(payload, 0)
                mime = payload[4:4 + slen - 1].decode()
                if not mime:
                    raise ProtocolError("empty clipboard mime")
                self.log(f"source offers {mime!r}")
                if not hasattr(self, "source_mimes"):
                    self.source_mimes = []
                self.source_mimes.append(mime)
            elif opcode == DATA_SOURCE_DESTROY:
                self.log("source destroy")
        elif role == "wl_data_device":
            if opcode == 0:  # start_drag(source, origin?, icon?, serial)
                if len(payload) < 16:
                    raise ProtocolError("short start_drag")
                source, origin, icon, serial = struct.unpack_from(
                    "<IIII", payload, 0)
                self.log(f"start_drag source={source} origin={origin} "
                         f"icon={icon} serial={serial}")
                # the drag-out phase: the icon must travel with the
                # drag (a surface that had its buffer attached), then
                # the compositor cancels the drag
                if icon:
                    self.drag_icon_surface = icon
                    self.log("-> drag icon surface verified, cancelling")
                    self.send(source, 2, b"")  # wl_data_source.cancelled
                else:
                    self.log("-> start_drag had NO icon")
            elif opcode == DATA_DEVICE_SET_SELECTION:
                sid = u32(payload, 0)
                if sid != self.clip_source:
                    raise ProtocolError("set_selection: unknown source")
                self.log("set_selection -> mock takes over the selection")
                self.send(sid, 2, b"")  # wl_data_source.cancelled
                self.clipboard_takeover()
        elif role == "wl_data_offer":
            if opcode == 0:  # accept(serial, mime?): the target's answer
                mime = None
                if len(payload) >= 8:
                    slen = u32(payload, 4)
                    if slen:
                        mime = payload[8:8 + slen - 1].decode(
                            errors="replace")
                self.log(f"offer accept: {mime!r}")
            elif opcode == 4:  # set_actions(actions, preferred)
                acts, pref = struct.unpack_from("<II", payload, 0)
                self.log(f"offer set_actions {acts} preferred {pref}")
                if (self.scenario == "dnd"
                        and getattr(self, "dnd_phase", 0) == 1):
                    # the negotiation landed: choose MOVE and drop
                    self.dnd_phase = 1.5
                    self.send(self.dnd_offer, 1, struct.pack("<I", 2))
                    self.log("-> offer action MOVE (2)")
                    self.send(self.data_device, 4, b"")
                    self.log("-> drop (negotiated)")
                    self.dnd_next_at = __import__("time").monotonic() + 0.35
                    self.conn.settimeout(0.25)
            elif opcode == DATA_OFFER_RECEIVE:
                slen = u32(payload, 0)
                mime = payload[4:4 + slen - 1].decode()
                fd = self.take_fd()
                if fd is None:
                    raise ProtocolError("receive without an fd")
                # the bytes the client asked for: the scenario's payload
                payload_map = {
                    "text/plain;charset=utf-8": b"from the mock compositor",
                    "image/png": bytes(range(256)) * 3,  # 768 fake bytes
                    "text/uri-list": b"file:///mock/a.txt\r\n",
                    "application/x-fdk-probe": b"probe-bytes",
                }
                os.write(fd, payload_map.get(mime, b""))
                os.close(fd)
                self.log("receive -> mock wrote its text")
        else:
            self.log(f"(ignore obj {obj} opcode {opcode} role {role})")

    # ---- compositor behavior --------------------------------------------

    def start(self, conn):
        self.conn = conn

    def on_commit(self, sid=None):
        if sid is not None and sid != self.surface:
            # a real compositor releases a cursor buffer after latching
            # it (weston does); the client double-buffers cursors and
            # waits for this release before reusing a slot
            self.log(f"cursor surface {sid} commit")
            for bid, (pool, off, w, h, stride) in self.buffers.items():
                if bid in getattr(self, "cursor_bufs", ()):
                    self.event_release(bid)
            return  # only window frames drive the scenarios
        if not getattr(self, "configured", False):
            # first commit: reply with configure, expect an ack
            self.configured = True
            # 0x0: use your own size — the app knows what it asked for
            if self.scenario == "fractional":
                self.send(self.toplevel,0,struct.pack("<iiII",0,0,4,5))
            else:
                self.event_toplevel_configure(self.toplevel, 0, 0)
            self.event_xdg_configure(self.xdg_surface, 1)
            self.log("-> configure (own size), serial 1")
            if self.scenario in ("calc", "theme", "widgets", "csd"):
                self.tstep = 1
                self.conn.settimeout(0.12)  # the first gesture in 120 ms
            return
        if not self.acks:
            raise ProtocolError("commit before ack_configure")
        if self.current_buffer is None:
            raise ProtocolError("commit without attach")
        # every frame is paced: its commit carries the frame callback
        # request that precedes it, and no frame is committed while the
        # compositor still owes the previous one (the damage waits for
        # the answer; an unanswered callback never blocks the client)
        if not self.frame_cbs:
            raise ProtocolError(
                "commit without a frame callback request: the next frame "
                "cannot be paced")
        if self.scenario == "firstframe" and self.buf_frames == 0:
            # the frame the client presented before the configure (its
            # first present came before it processed one event): the
            # client kept it and committed it right after the ack,
            # without presenting again
            pool_id, off, w, h, stride = self.buffers[self.current_buffer]
            mem, fd, _ = self.pools[pool_id]

            def fpx(x, y):
                o = off + y * stride + x * 4
                return u32(mem[o:o + 4], 0)

            self.firstframe_ok = ((w, h) == (120, 80) and fpx(5, 5) == 0xFFDC1E1E
                                  and fpx(15, 15) == 0xFF2020FF
                                  and fpx(60, 60) == 0xFFDC1E1E
                                  and fpx(119, 79) == 0xFFDC1E1E)
            self.log(f"first frame kept: buffer {w}x{h}, (5,5) {fpx(5, 5):#x}, "
                     f"(15,15) {fpx(15, 15):#x}")
        if self.scenario == "glarea":
            # the gl_area example's button (pinned font: rect (8, 380)
            # 150x32) pauses, then resumes the animation: two clicks,
            # each a press and a release on its own frame
            if self.buf_frames == 1:
                self.event_pointer_enter(83, 396)
            elif self.buf_frames == 2:
                self.event_pointer_button(True)
            elif self.buf_frames == 3:
                self.event_pointer_button(False)
                self.log("-> click 1 on the button")
            elif self.buf_frames == 5:
                self.event_pointer_button(True)
            elif self.buf_frames == 6:
                self.event_pointer_button(False)
                self.log("-> click 2 on the button")
            elif self.buf_frames == 8:
                self.event_toplevel_close(self.toplevel)
                self.log("-> close")
        if self.scenario == "color":
            # the window is described as Display P3: its buffer holds the
            # P3 red (255, 0, 0) sRGB cannot show, the sRGB red converted
            # (234, 51, 35) and a grey unchanged
            pool_id, off, w, h, stride = self.buffers[self.current_buffer]
            mem, f, _ = self.pools[pool_id]

            def cpx(x, y):
                o = off + y * stride + x * 4
                return u32(mem[o:o + 4], 0)

            desc = self.color_surface_desc.get(sid)
            got = (cpx(5, 5), cpx(35, 5), cpx(65, 5))
            want = (0xFFFF0000, 0xFFEA3323, 0xFF808080)
            self.log(f"color frame: {got[0]:#010x} {got[1]:#010x} {got[2]:#010x} "
                     f"(want {want[0]:#010x} {want[1]:#010x} {want[2]:#010x})")
            if self.color_pixels_ok is None:
                self.color_pixels_ok = (got == want and desc is not None
                                        and desc["tf"] == 9 and desc["primaries"] == 9)
            self.buf_frames += 1
            if self.buf_frames == 1:
                self.send(self.frame_cbs.pop(0), 0, struct.pack("<I", 0))
                self.event_toplevel_close(self.toplevel)
                self.log("-> close")
            return
        if self.scenario in ("hello", "scale"):
            self.verify_frame(self.current_buffer)
        if self.scenario == "fractional":
            # the buffer must be exactly logical x scale120/120, and
            # the red pattern must sit where the scale puts it
            pool_id, off, w, h, stride = self.buffers[
                self.current_buffer]
            mem, f, _ = self.pools[pool_id]
            sc = self.expect_frac / 120.0
            want_w, want_h = int(100 * sc), int(80 * sc)
            self.log(f"fractional frame: buffer {w}x{h} "
                     f"(want {want_w}x{want_h})")
            self.frac_ok = getattr(self, "frac_ok", True) and (w == want_w and h == want_h)

            def fpx(x, y):
                o = off + y * stride + x * 4
                return u32(mem[o:o + 4], 0)

            # Red interior at (15sc,15sc). Sample grey exactly one
            # buffer pixel outside the rectangle.
            bx, by = int(15 * sc), int(15 * sc)
            gx, gy = int(10 * sc) - 1, by
            red = fpx(bx, by)
            grey = fpx(gx, gy)
            self.frac_ok &= (red & 0xFFFFFF) == 0xdc1e1e
            self.frac_ok &= (grey & 0xFFFFFF) == 0xf0f0f0
            self.log(f"red at {bx},{by}: {red:#x} grey at {gx},{gy}: "
                     f"{grey:#x}")
            self.buf_frames += 1
            if self.buf_frames == 1:
                self.send(self.surface, 0, struct.pack("<I", self.outputs[62]))
                self.send(self.outputs[62],2)
                self.event_toplevel_configure(self.toplevel,0,0)
                self.event_xdg_configure(self.xdg_surface,2)
            elif self.buf_frames == 2:
                self.send(self.surface, 1, struct.pack("<I", self.outputs[61]))
                # The live change follows a separate enter at the old scale. An
                # already-open window must re-buffer to 2.0
                self.expect_frac = 240
                self.send(self.fractional, 0, struct.pack("<I", 240))
                self.log("-> preferred scale 240 (2.0), live")
            elif self.buf_frames == 3:
                # A has left the surface. Removing it must move B to index 0.
                self.send(self.registry, 1, struct.pack("<I", 61))
                self.event_toplevel_close(self.toplevel)
                self.log("-> close (both scales verified)")
            self.event_release(self.current_buffer)
            # the frame callback too, or the client waits forever
            while self.frame_cbs:
                self.event_done(self.frame_cbs.pop(0))
            return
        if self.scenario == "scale" and self.buf_frames == 1:
            # one scaled frame is enough: close
            self.event_toplevel_close(self.toplevel)
            self.log("-> close (scaled frame verified)")
        self.buf_frames += 1
        # release the buffer and satisfy the frame callback
        self.event_release(self.current_buffer)
        if (self.scenario == "occlusion" and self.buf_frames == 1):
            # the compositor stopped presenting this surface: the
            # frame callback is held (never answered) — the client
            # must infer occlusion. A real compositor releases it on
            # its own when the window shows again; so does the mock,
            # 1.5 s later
            import time as _time
            self.occluded_since = _time.monotonic()
            self.conn.settimeout(0.25)
            self.log("occlusion: holding the frame callback")
        elif self.frame_cbs:
            drained = len(self.frame_cbs) > 1
            while self.frame_cbs:
                cb = self.frame_cbs.pop(0)
                self.event_done(cb)
            if drained and self.scenario == "occlusion":
                self.log("occlusion over: frame callbacks answered")
        if self.scenario == "hello":
            if self.buf_frames == 1:
                # resize the window and ping on the way — in two separate
                # writes with a pause: a real compositor's events reach
                # the client in more than one read, and the client may
                # well present again between them (a frame at the old
                # size, committed before it has read the configure), and
                # the close request may share a read with the configure
                self.event_ping(self.wm_base, 999)
                self.log("-> ping 999")
                import time as _t
                _t.sleep(0.05)
                self.event_toplevel_configure(self.toplevel, 800, 600)
                self.event_xdg_configure(self.xdg_surface, 2)
                self.log("-> configure 800x600 serial 2 (in a second read)")
            elif self.buf_frames >= 2 and self.acks[-1] == 2:
                # a frame committed after the resize was acked: the last
                # one is at the new size
                self.hello_closed = True
                self.event_toplevel_close(self.toplevel)
                self.log("-> close")
        elif self.scenario == "keys" and self.buf_frames == 1:
            self.run_keyboard_script()
        elif self.scenario in ("clipboard", "icon-none") \
                and self.buf_frames == 1:
            self.event_toplevel_close(self.toplevel)
            self.log("-> close")
        elif self.scenario == "ime" and self.buf_frames == 1:
            # the input method commits what it preedited
            self.send(self.text_input, 3,
                      self.send_string_arg("H\u00e9llo"))
            self.send(self.text_input, 5, struct.pack("<I", 2))
            self.log("-> commit_string H\u00e9llo, done")
        elif self.scenario == "csd":
            pass  # the gestures are time-driven (see _run_loop's settle)
        elif self.scenario == "ime" and self.buf_frames == 2:
            self.dump_buffer_ppm(scratch("fdk-mock-ime.ppm"))
            self.log("-> ime window dumped")
            self.event_toplevel_close(self.toplevel)
        elif self.scenario == "ime2" and self.buf_frames == 1:
            # the commit landed and was redrawn: delete the 11
            # characters after the caret ("Hello world" -> ""). Frame 1
            # is the right moment: the callback it answers carries no
            # FDK event, so nothing else would drive the client on
            # the caret sits at the END after the commit: the 11
            # characters to delete are BEFORE it
            self.send(self.text_input, 4, struct.pack("<ii", 11, 0))
            self.send(self.text_input, 5, struct.pack("<I", 3))
            self.log("-> delete_surrounding 11,0, done 3")
        elif self.scenario == "ime2" and self.buf_frames in (2, 3, 4):
            # preedits with content drive the client's loop towards
            # its password switch (six presented frames are needed; an
            # empty preedit redraws nothing)
            n = self.buf_frames - 1
            self.send(self.text_input, 2,
                      self.send_string_arg("x" * n)
                      + struct.pack("<ii", n, n))
            self.send(self.text_input, 5, struct.pack("<I", 3 + n))
            self.log(f"-> preedit {'x' * n}, done")
        elif (self.scenario == "ime2" and self.ime_password_seen
              and not self.ime_closed):
            # the password batch arrived: its surrounding text was
            # gated on the wire, this is the last frame
            self.ime_closed = True
            self.dump_buffer_ppm(scratch("fdk-mock-ime2.ppm"))
            self.log("-> ime2 window dumped (password gated)")
            self.event_toplevel_close(self.toplevel)
        elif self.scenario == "async" and self.buf_frames == 10:
            # ten frames reached the compositor with no input sent at
            # all: the timer's ticks drew them. Snapshot, then close.
            self.dump_buffer_ppm(scratch("fdk-mock-async.ppm"))
            self.event_toplevel_close(self.toplevel)
            self.log("-> async buffer dumped at frame 10, close")
        elif self.scenario in ("text", "text_lcd") and self.buf_frames == 1:
            # dump what the compositor actually sees: the attached buffer
            self.dump_buffer_ppm(scratch("fdk-mock-text.ppm")
                                 if self.scenario == "text"
                                 else scratch("fdk-mock-text-lcd.ppm"))
            self.event_toplevel_close(self.toplevel)
            self.log("-> text buffer dumped, close")
        elif self.scenario == "scroll" and self.buf_frames == 1:
            self.run_scroll_script()
        elif self.scenario in ("calc", "theme"):
            pass  # the gestures are time-driven (see _run_loop's settle)
        elif self.scenario == "cursor" and self.buf_frames == 1:
            # zones: 3 columns x 4 rows in a 640x480 window
            self.event_pointer_enter(106, 60)  # zone 0: default
        elif (self.scenario == "cursor" and 2 <= self.buf_frames <= 12):
            z = self.buf_frames - 1
            cx, cy = ((z % 3) * 213 + 106, (z // 3) * 120 + 60)
            self.event_pointer_motion(cx, cy)
        elif self.scenario == "cursor" and self.buf_frames >= 2:
            self.settle_armed = True
            self.settle_scenario = "cursor"
            self.conn.settimeout(0.8)
        elif self.scenario == "scroll" and self.buf_frames >= 2:
            # the keys went out at frame 1; every pixel change lands a
            # commit until the list stops moving — then the run settles
            self.settle_armed = True
            self.settle_scenario = "scroll"
            self.conn.settimeout(0.8)

    def drag_takeover(self, phase=1, x=150, y=15):
        """Deliver a v1 data_offer + enter + motion. Phase 1 waits
        for the client's action negotiation before dropping (the
        drop leaves from the set_actions handler); phases 2 and 3
        drop (or leave) right here — the B9 action scenario."""
        import time as _time
        if not self.data_device:
            raise ProtocolError("no data device")
        self.dnd_phase = phase
        self.dnd_offer = self.server_next
        offer_id = self.server_next
        self.server_next += 1
        self.send(self.data_device, 0, struct.pack("<I", offer_id))
        self.roles[offer_id] = "wl_data_offer"
        self.send(offer_id, 0, self.send_string_arg("text/plain;charset=utf-8"))
        self.send(self.data_device, 1, struct.pack("<IIiiI", 42, self.surface, x<<8, y<<8, offer_id))
        self.send(self.data_device, 3, struct.pack("<Iii", 100, x<<8, y<<8))
        if phase == 1:
            # the drop follows the client's set_actions negotiation
            self.log("drag offer announced (negotiated phase)")
        elif phase == 2:
            # over empty space: the target must refuse (accept NULL)
            self.send(self.data_device, 4, b"")
            self.log("-> drop over empty space (must be rejected)")
            self.dnd_next_at = _time.monotonic() + 0.35
            self.conn.settimeout(0.12)
        elif phase == 3:
            # over the entry, then cancelled before the drop
            self.dnd_cancel_at = _time.monotonic() + 0.3
            self.conn.settimeout(0.25)
            self.log("drag offer announced (to be cancelled)")

    def clipboard_takeover(self):
        """The client set a selection; the mock announces its own so the
        client's paste goes through the full receive() path."""
        import tempfile
        if not self.data_device:
            raise ProtocolError("no data device")
        offer_id = self.server_next
        self.server_next += 1
        self.send(self.data_device, 0, struct.pack("<I", offer_id))
        self.roles[offer_id] = "wl_data_offer"
        for mime in ("text/plain;charset=utf-8","image/png","text/uri-list","application/x-fdk-probe"):
            self.send(offer_id, 0, self.send_string_arg(mime))
        self.send(self.data_device, 5, struct.pack("<I", offer_id))
        self.log("mock selection announced")

    # ---- keyboard scenario -----------------------------------------------

    KEYMAP = """
xkb_keymap {
    xkb_keycodes {
        minimum = 8;
        maximum = 255;
        <ESC> = 9;
        <AE01> = 10;
        <AE02> = 11;
        <AE03> = 12;
        <AE11> = 20;
        <AE12> = 21;
        <RTRN> = 36;
        <AD01> = 24;
        <AD02> = 25;
        <LFSH> = 50;
        <RTSH> = 62;
        <SPCE> = 65;
        <CAPS> = 66;
        <HOME> = 118;   /* XKB codes are linux input codes + 8 */
        <UP> = 119;
        <PGUP> = 120;
        <END> = 123;
        <DOWN> = 124;
        <PGDN> = 125;
        <BKSP> = 22;
    };
    xkb_types {
        virtual_modifiers NumLock,AltGr;
        type "TWO_LEVEL" { modifiers = Shift; map[Shift] = 2; };
    };
    xkb_compat { };
    xkb_symbols {
        name[Group1]= "US/ASCII";
        key <ESC> { [ Escape ] };
        key <AE01> { [ 1, exclam ] };
        key <AE02> { [ 2, at ] };
        key <AE03> { [ 3, numbersign ] };
        key <AE11> { [ minus, underscore ] };
        key <AE12> { [ equal, plus ] };
        key <AD01> { [ q, Q ] };
        key <AD02> { [ w, W, U00E9, U00C9 ] };
        key <SPCE> { [ space ] };
        key <RTRN> { [ Return ] };
        key <LFSH> { [ Shift_L ] };
        key <RTSH> { [ Shift_R ] };
        key <HOME> { [ Home ] };
        key <UP> { [ Up ] };
        key <PGUP> { [ Prior ] };
        key <END> { [ End ] };
        key <DOWN> { [ Down ] };
        key <PGDN> { [ Next ] };
        key <BKSP> { [ BackSpace ] };
        modifier_map Shift { Shift_L, Shift_R };
        modifier_map Lock { Caps_Lock };
        modifier_map Mod5 { ISO_Level3_Shift };
    };
};
"""

    def run_scroll_script(self):
        """Font-browser scrolling: page 0 dump, 15 x Down + PageDown
        dumps later, Escape closes. Buffers compared in main()."""
        if not self.keyboard:
            raise ProtocolError("scroll scenario: client created no keyboard")
        kb = self.keyboard
        ser = 100
        import tempfile
        f = tempfile.TemporaryFile()
        data = self.KEYMAP.encode()
        f.write(data)
        f.flush()
        self.send(kb, 0, struct.pack("<II", 1, len(data)), fd=f.fileno())
        f.close()
        self.send(kb, 1, struct.pack("<III", ser, self.surface, 0))
        self.dump_buffer_ppm(scratch("fdk-mock-scroll0.ppm"))
        self.log("-> scroll page 0 dumped")

        def key(code):
            self.send(kb, 3, struct.pack("<IIII", ser, 1000, code, 1))
            self.send(kb, 3, struct.pack("<IIII", ser, 1000, code, 0))

        for _ in range(15):
            key(116)  # Down arrow
        key(117)     # PageDown
        # Escape is sent later, after the scrolled page was dumped

    def run_tstep(self, f):
        """One time-driven gesture per 120 ms tick: the damage-driven
        client only commits when pixels changed, so the old
        per-commit stepping would starve."""
        if self.scenario == "csd":
            self.run_csd_step(f)
            if f > 16:
                self.settle_armed = True
                self.settle_scenario = "csd"
        elif self.scenario == "calc":
            if f == 1:
                self.event_pointer_enter(122, 30)  # the display
            elif f <= 15:
                self.run_calc_step(f)
            else:
                self.dump_buffer_ppm(scratch("fdk-mock-calc.ppm"))
                self.log("-> calc window dumped")
                self.event_toplevel_close(self.toplevel)
        elif self.scenario == "theme":
            if f == 1:
                self.event_pointer_enter(142, 29)  # the Choose button
            elif f <= 19:
                self.run_theme_step(f)
            else:
                self.dump_buffer_ppm(scratch("fdk-mock-theme.ppm"))
                self.log("-> theme window dumped")
                self.event_toplevel_close(self.toplevel)
        elif self.scenario == "widgets":
            if f == 1:
                self.run_widgets_script_start()
            elif f <= 18:
                self.run_widgets_step(f)
            elif f <= 21:
                pass  # let the last edit's frames land before the dump
            else:
                self.dump_buffer_ppm(scratch("fdk-mock-widgets.ppm"))
                self.log("-> widgets window dumped")
                self.event_toplevel_close(self.toplevel)

    def run_csd_step(self, f):
        """Drives the client-side decorations of the 650x519 csd_demo
        window (scale 1: logical == device). One scripted gesture per
        120 ms tick (time-driven, not per commit: with damage tracking
        an idle app sends nothing). Drag the title bar (move), drag the
        right edge (resize), click min / max / max / close."""
        # chrome geometry: title bar 34 px, edges 5 px, buttons 42 px
        B_MIN, B_MAX, B_CLOSE = (650 - 126 + 21), (650 - 84 + 21), (650 - 21)
        if f == 1:
            self.event_pointer_enter(320, 17)  # the title bar
            self.event_pointer_button(True)
        elif f == 2:
            self.event_pointer_motion(420, 37)  # past the threshold: move
        elif f == 3:
            self.event_pointer_button(False)
        elif f == 4:
            self.event_pointer_motion(648, 300)  # the right resize edge
            self.event_pointer_button(True)
        elif f == 5:
            self.event_pointer_motion(700, 300)  # pull: resize
        elif f == 6:
            self.event_pointer_button(False)
        elif f == 7:
            self.event_pointer_motion(B_MIN, 17)  # the minimize button
            self.event_pointer_button(True)
        elif f == 8:
            self.event_pointer_button(False)  # -> set_minimized
        elif f == 9:
            self.event_pointer_motion(B_MAX, 17)  # the maximize button
            self.event_pointer_button(True)
        elif f == 10:
            self.event_pointer_button(False)  # -> set_maximized
        elif f == 11:
            self.event_pointer_button(True)  # again
        elif f == 12:
            self.event_pointer_button(False)  # -> unset_maximized
        elif f == 13:
            self.dump_buffer_ppm(scratch("fdk-mock-csd.ppm"))
            self.log("-> csd buffer dumped (chrome + content)")
        elif f == 14:
            self.event_pointer_motion(B_CLOSE, 17)  # the close button
            self.event_pointer_button(True)
        elif f == 15:
            self.event_pointer_button(False)  # the app closes itself
            self.log("-> close button clicked: the app decides")

    def run_calc_step(self, frame):
        """Clicks for 1 and 2, then the real keyboard for 3 - 1 = (the
        calculator must work from the keyboard too): the display shows
        12, keys append 3 ('3'), '-' starts the pending operation, '1'
        the operand, '=' computes -> "= 122". Keypad rects from
        FDK_WIDGET_DEBUG with the test font; wl_pointer.button carries
        no coordinates, so the motion before each press aims it. The
        keymap and keyboard focus ride with the first key press — they
        alone produce no app event, and without an event the client
        never commits (the choreography would deadlock)."""
        clicks = {
            2: (48, 182),  # 1
            5: (116, 182), # 2
        }
        keys = {
            8: 4,   # '3'  (wire  4 = xkb <AE03> 12)
            10: 12, # '-'  (wire 12 = xkb <AE11> 20)
            12: 2,  # '1'  (wire  2 = xkb <AE01> 10)
            14: 13, # '='  (wire 13 = xkb <AE12> 21)
        }
        if frame in clicks:
            self.event_pointer_motion(*clicks[frame])
        elif frame in (3, 6):
            self.event_pointer_button(True)
        elif frame in (4, 7):
            self.event_pointer_button(False)
        elif frame in keys:
            if frame == 8:
                # first key: keyboard setup rides along
                import tempfile
                kb = self.keyboard
                data = self.KEYMAP.encode()
                f = tempfile.TemporaryFile()
                f.write(data)
                f.flush()
                self.send(kb, 0, struct.pack("<II", 1, len(data)),
                          fd=f.fileno())
                f.close()
                self.send(kb, 1, struct.pack("<III", 100, self.surface, 0))
            self.send(self.keyboard, 3,
                      struct.pack("<IIII", 100, 1000, keys[frame], 1))
        elif frame in (9, 11, 13, 15):
            self.send(self.keyboard, 3,
                      struct.pack("<IIII", 100, 1000,
                                  keys[frame - 1], 0))

    def run_theme_step(self, frame):
        """One event per commit: open the menu, pick a theme, verify the
        list under the pointer, wheel-scroll two rows and click the same
        point (it must select a different row — that proves the wheel
        scrolled and never clicked), drag the scrollbar, toggle the
        metric scale last (it reflows the whole window)."""
        if frame == 4:
            # the popup just opened: snapshot it — its padding and
            # item gaps must be a solid panel (the content behind the
            # menu once showed through: 'something behind the box')
            self.dump_buffer_ppm(scratch("fdk-mock-popup-open.ppm"))
        if frame == 10:
            self.event_pointer_axis(2)  # Wayland positive vertical axis is down
            return
        if frame == 7:
            # snapshot right after the popup closed: its pixels must
            # already be gone (they once stayed on screen until an
            # unrelated repaint); taken at the 1.0x layout, before the
            # scale toggle reflows everything
            self.dump_buffer_ppm(scratch("fdk-mock-theme-popup.ppm"))
        motions = {
            2: None,          # press "Choose..." (at the enter point)
            4: (185, 107),    # popup item "Ink (dark accent)"
            7: (97, 155),     # list row 1 "widget_bg" (scroll = 0)
            11: (97, 155),    # same point, two rows scrolled
            14: (197, 166),   # scrollbar at value 0.5
            17: (27, 375),    # checkbox box
        }
        if frame in motions:
            if motions[frame]:
                self.event_pointer_motion(*motions[frame])
            else:
                self.event_pointer_button(True)
        elif frame in (3, 6, 9, 13, 16, 19):
            self.event_pointer_button(False)
        elif frame in (5, 8, 12, 15, 18):
            self.event_pointer_button(True)

    def run_widgets_script_start(self):
        """Commit 1: keyboard setup (keymap + focus) and pointer enter
        over the Hello button — deterministic, the widget font is the
        generated test font via FDK_FONT_PATH (rects measured with
        FDK_WIDGET_DEBUG). One interaction per following commit."""
        if not self.keyboard:
            raise ProtocolError("widgets scenario: client created no keyboard")
        kb = self.keyboard
        ser = 100
        import tempfile
        f = tempfile.TemporaryFile()
        data = self.KEYMAP.encode()
        f.write(data)
        f.flush()
        self.send(kb, 0, struct.pack("<II", 1, len(data)), fd=f.fileno())
        f.close()
        self.send(kb, 1, struct.pack("<III", ser, self.surface, 0))
        self.event_pointer_enter(45, 70)  # Hello button center

    def run_widgets_step(self, frame):
        """One event per commit:
        2-3   click the Hello button        -> "click: Hello"
        4-6   move to the entry and click    -> entry focused, caret
        7-12  type 'q', 'w', BackSpace      -> three "edit:" lines
        13-15 tick the bold checkbox        -> "toggle: bold = 1"
        16-18 choose the medium radio       -> "toggle: medium = 1"
        """
        def key(code, down):
            self.send(self.keyboard, 3,
                      struct.pack("<IIII", 100, 1000, code, 1 if down else 0))

        if frame == 2:
            self.event_pointer_button(True)
        elif frame == 3:
            self.event_pointer_button(False)
        elif frame == 4:
            self.event_pointer_motion(66, 113)  # entry center
        elif frame == 5:
            self.event_pointer_button(True)
        elif frame == 6:
            self.event_pointer_button(False)
        elif frame == 7:
            key(16, True)    # q
        elif frame == 8:
            key(16, False)
        elif frame == 9:
            key(17, True)    # w
        elif frame == 10:
            key(17, False)
        elif frame == 11:
            key(14, True)    # BackSpace
        elif frame == 12:
            key(14, False)
        elif frame == 13:
            self.event_pointer_motion(27, 156)  # checkbox box
        elif frame == 14:
            self.event_pointer_button(True)
        elif frame == 15:
            self.event_pointer_button(False)
        elif frame == 16:
            self.event_pointer_motion(62, 214)  # medium radio
        elif frame == 17:
            self.event_pointer_button(True)
        elif frame == 18:
            self.event_pointer_button(False)

    def run_keyboard_script(self):
        """Deliver a keymap, then a scripted key sequence. The expected
        codepoints are asserted in main() from the client's stdout."""
        if not self.keyboard:
            raise ProtocolError("keys scenario: client created no keyboard")
        kb = self.keyboard
        ser = 100
        data = self.KEYMAP.encode()

        # wl_keyboard.keymap(format=1, fd, size) — the fd rides with the msg
        import tempfile
        f = tempfile.TemporaryFile()
        f.write(data)
        f.flush()
        self.send(kb, 0, struct.pack("<II", 1, len(data)), fd=f.fileno())
        f.close()

        # keyboard focus, then modifiers + keys
        self.send(kb, 1, struct.pack("<III", ser, self.surface, 0))

        def mods(dep=0, lock=0):
            self.send(kb, 4,
                      struct.pack("<IIIII", ser, dep, 0, lock, 0))

        def key(code, down):
            self.send(kb, 3, struct.pack("<IIII", ser, 1000, code, down))

        mods(dep=0x01)   # Shift
        key(16, 1)      # q -> Q (81)
        key(16, 0)
        mods()
        key(16, 1)      # q -> q (113)
        key(16, 0)
        mods(lock=0x02)  # Caps Lock
        key(16, 1)      # q -> Q (81)
        key(16, 0)
        mods()
        key(2, 1)       # 1 -> '1' (49)
        key(2, 0)
        mods(dep=0x01)
        key(2, 1)       # 1+Shift -> '!' (33)
        key(2, 0)
        mods()
        mods(dep=0x80)  # Mod5 / level3
        key(17, 1)      # w -> é (233) via U00E9
        key(17, 0)
        mods()
        key(1, 1)       # Escape
        key(1, 0)
        self.event_toplevel_close(self.toplevel)
        self.log("-> keys scripted, close")

    def dump_buffer_ppm(self, path):
        bid = self.current_buffer
        pool_id, offset, w, h, stride = self.buffers[bid]
        mem, fd, _ = self.pools[pool_id]
        with open(path, "wb") as f:
            f.write(f"P6\n{w} {h}\n255\n".encode())
            for y in range(h):
                row = bytearray()
                for x in range(w):
                    o = offset + y * stride + x * 4
                    argb = mem[o:o + 4]
                    row += bytes((argb[2], argb[1], argb[0]))
                f.write(row)
        self.log(f"buffer dumped to {path} ({w}x{h})")

    def verify_frame(self, bid):
        pool_id, offset, w, h, stride = self.buffers[bid]
        mem, fd, _ = self.pools[pool_id]

        def px(x, y):
            o = offset + y * stride + x * 4
            return u32(mem[o:o + 4], 0)

        checks = [
            ("bg", 5, 5, BG),
            ("bg", w - 6, h - 6, BG),
            ("red", 100, 100, RED),
            ("red", 45, 100, RED),
            ("bg-left-of-red", 39, 100, BG),
            ("blue", 260, 100, BLUE),
            ("green-center", w // 2, h // 2 + 60, GREEN),
            ("green-outside", w // 2 + 90, h // 2 + 60, BG),
            ("outline-top", w // 2, 12, OUTLINE),
            ("outline-left", 12, h // 2, OUTLINE),
        ]
        for name, x, y, want in checks:
            got = px(x, y)
            if got != want:
                raise ProtocolError(
                    f"pixel {name} at ({x},{y}) in {w}x{h} frame: "
                    f"got 0x{got:08X}, want 0x{want:08X}")
        bars = 16
        bar_w = (w - 80) // bars
        for i in (0, 8, 15):
            x = 40 + i * bar_w + bar_w // 2
            y = h - 60 + 10
            a = min(16 * (i + 1), 255)
            want = blend(BG, 0x7A5AE0, a)
            got = px(x, y)
            if got != want:
                raise ProtocolError(
                    f"gradient bar {i}: got 0x{got:08X}, want 0x{want:08X}")
        self.log(f"frame {self.buf_frames + 1} pixels OK ({w}x{h})")

    # ---- message reading -------------------------------------------------
    # Ancillary data is positional on stream sockets, so we never read past
    # a message boundary. Received fds go into an ordered queue and are
    # consumed by the decode of messages that carry an 'h' (fd) argument —
    # the same semantics libwayland uses, which matters because libwayland
    # batches requests: an fd's ancillary bytes can arrive while an earlier
    # message of the same flush is still being read.

    def read_exactly(self, n):
        parts = []
        while n > 0:
            data, ancdata, _, _ = self.conn.recvmsg(
                min(n, 8192), socket.CMSG_SPACE(16))
            if not data:
                raise EOFError("client closed connection")
            for lvl, typ, cdata in ancdata:
                if lvl == socket.SOL_SOCKET and typ == socket.SCM_RIGHTS:
                    fds = struct.unpack(f"{len(cdata) // 4}i", cdata)
                    self.pending_fds.extend(fds)
            parts.append(data)
            n -= len(data)
        return b"".join(parts)

    def read_message(self):
        hdr = self.read_exactly(8)
        obj = u32(hdr, 0)
        w2 = u32(hdr, 4)
        size = w2 >> 16
        opcode = w2 & 0xFFFF
        if size < 8:
            raise ProtocolError(f"bad size {size}")
        payload = self.read_exactly(size - 8) if size > 8 else b""
        return obj, opcode, payload

    def take_fd(self):
        return self.pending_fds.pop(0) if self.pending_fds else None

    def settle_end(self):
        """0.8 s with no commit: the client changed nothing more (the
        scrolled list sits at its end, the pointer stopped over dead
        space) — dump what landed and close."""
        self.log("-> settled: no commits for 0.8 s")
        if self.settle_scenario == "scroll":
            self.dump_buffer_ppm(scratch("fdk-mock-scroll1.ppm"))
            self.log("-> scrolled buffer dumped")
        elif self.settle_scenario == "cursor":
            self.dump_buffer_ppm(scratch("fdk-mock-cursor.ppm"))
            self.log("-> cursor window dumped")
        elif self.settle_scenario == "csd":
            self.dump_buffer_ppm(scratch("fdk-mock-csd.ppm"))
            self.log("-> csd buffer dumped (settle)")
        try:
            self.event_toplevel_close(self.toplevel)
            self.log("-> close")
            # the client still has to process the close: drain briefly
            self.conn.settimeout(2.0)
            deadline = time.time() + 3.0
            while time.time() < deadline:
                try:
                    if not self.conn.recv(8192):
                        break
                except socket.timeout:
                    continue
                except (ConnectionResetError, BrokenPipeError):
                    break
        except BrokenPipeError:
            self.log("-> close failed: client already gone")

    def run(self):
        try:
            self._run_loop()
        except EOFError:
            pass  # the client closed the connection: normal exit
        except (BrokenPipeError, ConnectionResetError):
            # a client that exits on a key can leave undrained events;
            # that is normal for the examples, not a protocol violation
            self.log("client connection lost")

    def _run_loop(self):
        while True:
            try:
                obj, opcode, payload = self.read_message()
            except socket.timeout:
                import time as _time
                if (self.scenario == "dnd" and self.dnd_phase == 3
                        and getattr(self, "dnd_cancel_at", 0)
                        and _time.monotonic() >= self.dnd_cancel_at):
                    # cancel mid-drag: leave without a drop
                    self.dnd_cancel_at = 0
                    self.send(self.data_device, 2, b"")
                    self.log("-> drag cancelled (leave)")
                    self.dnd_next_at = _time.monotonic() + 0.35
                if (self.scenario == "dnd"
                        and getattr(self, "dnd_next_at", 0)
                        and _time.monotonic() >= self.dnd_next_at):
                    self.dnd_next_at = 0
                    nxt = {1.5: 2, 2: 3, 3: 4}.get(self.dnd_phase)
                    if nxt == 2:
                        self.drag_takeover(2, 150, 80)
                    elif nxt == 3:
                        self.drag_takeover(3, 150, 15)
                    elif nxt == 4:
                        self.dnd_phase = 4
                        # the drag-out: press on the entry + a motion
                        # past the 8 px threshold starts the client's
                        # drag (with its preview icon); the cancel and
                        # the close follow from the start_drag handler
                        self.event_pointer_enter(150, 15)
                        self.event_pointer_button(True)
                        self.event_pointer_motion(150, 28)
                        self.log("-> press + motion past the threshold")
                        self.dnd_next_at = _time.monotonic() + 0.6
                if (self.scenario == "dnd" and self.dnd_phase == 4
                        and getattr(self, "drag_icon_surface", 0)
                        and getattr(self, "dnd_next_at", 0)
                        and _time.monotonic() >= self.dnd_next_at):
                    # the cancelled drag ended; close
                    self.dnd_next_at = 0
                    self.conn.settimeout(30.0)
                    self.dnd_phase = 5
                    self.event_toplevel_close(self.toplevel)
                    self.log("-> close (dnd phases complete)")
                    continue
                if self.scenario == "dnd" and self.dnd_phase:
                    # the phase timers consumed this timeout: the drive
                    # is time-based between the client's answers
                    continue
                if (self.scenario == "occlusion"
                        and getattr(self, "occluded_since", 0)):
                    import time as _time
                    if _time.monotonic() - self.occluded_since >= 1.5:
                        self.occluded_since = 0
                        self.conn.settimeout(30.0)
                        while self.frame_cbs:
                            cb = self.frame_cbs.pop(0)
                            self.event_done(cb)
                        self.log("occlusion over: frame callbacks answered")
                    continue
                if self.settle_armed:
                    self.settle_end()
                    return
                if self.scenario in ("calc", "theme", "widgets", "csd") \
                        and getattr(self, "tstep", 0):
                    self.run_tstep(self.tstep)
                    self.tstep += 1
                    self.conn.settimeout(0.12)
                    continue
                raise
            self.decode(obj, opcode, payload)
            if self.scenario in ("calc", "theme", "widgets", "csd") \
                    and getattr(self, "tstep", 0):
                # a commit arrived mid-cadence: keep the 120 ms stepping
                self.conn.settimeout(0.12)
            if self.scenario == "hello" and getattr(self, "hello_closed", False):
                # the close was sent: drain until the client goes (its
                # last requests were decoded up to here)
                self.conn.settimeout(0.5)
                deadline = time.time() + 10
                while time.time() < deadline:
                    try:
                        if not self.conn.recv(8192):
                            break
                    except (socket.timeout, ConnectionResetError):
                        break
                return


def blend(dst, src_rgb, a):
    ia = 255 - a
    r = (src_rgb >> 16 & 0xFF) * a
    g = (src_rgb >> 8 & 0xFF) * a
    b = (src_rgb & 0xFF) * a
    r = (r + (dst >> 16 & 0xFF) * ia + 127) // 255
    g = (g + (dst >> 8 & 0xFF) * ia + 127) // 255
    b = (b + (dst & 0xFF) * ia + 127) // 255
    return 0xFF000000 | r << 16 | g << 8 | b


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    args = sys.argv[1:]
    scenario = "hello"
    example = os.path.join(root, "build", "examples", "hello_window")
    i = 0
    while i < len(args):
        if args[i] == "--scenario" and i + 1 < len(args):
            scenario = args[i + 1]
            i += 2
            continue
        example = args[i]
        i += 1
    if scenario == "keys":
        example = os.environ.get("FDK_MOCK_EXAMPLE") or os.path.join(
            root, "build", "clients", "keymap_probe")
    elif scenario == "clipboard":
        example = os.path.join(root, "build", "clients", "clipboard_demo")
    elif scenario == "capwl":
        # B10: the capability audit probe on the wayland backend
        example = os.path.join(root, "build", "clients", "cap_probe")
    elif scenario == "fractional":
        # B12: fractional sharpness and a live scale change
        example = os.path.join(root, "build", "clients",
                               "fractional_demo")
    elif scenario == "color":
        # the colour management protocol: a window in Display P3 and
        # the outputs' colour spaces
        example = os.path.join(root, "build", "clients", "color_probe")
    elif scenario == "inputrate":
        # B11: high-rate input and gesture cancellation
        example = os.path.join(root, "build", "clients",
                               "input_rate_demo")
    elif scenario == "relative":
        # B11: relative pointer deltas
        example = os.path.join(root, "build", "clients",
                               "relative_demo")
    elif scenario == "constraint":
        # B11: lock and confine, activated by the compositor
        example = os.path.join(root, "build", "clients",
                               "constraint_demo")
    elif scenario == "axes":
        # B11: the scroll source and the momentum stop
        example = os.path.join(root, "build", "clients", "axes_demo")
    elif scenario == "seats":
        # B11: two seats, events tagged with the seat they came from
        example = os.path.join(root, "build", "clients", "seat_demo")
    elif scenario == "inputts":
        # B11: input timestamps and serials survive to the events
        example = os.path.join(root, "build", "clients", "input_ts_demo")
    elif scenario == "primary":
        # B9: the primary selection against the regular clipboard, both
        # through the mock's takeover offers
        example = os.path.join(root, "build", "clients",
                               "wl_primary_demo")
    elif scenario == "clipfmt":
        example = os.path.join(root, "build", "clients",
                               "wl_clipfmt_demo")
    elif scenario == "dnd":
        example = os.path.join(root, "build", "clients",
                               "wl_dnd_demo")
    elif scenario in ("text", "text_lcd"):
        example = os.path.join(root, "build", "examples", "text_hello")
    elif scenario == "scroll":
        example = os.path.join(root, "build", "examples", "font_browser")
    elif scenario == "cursor":
        example = os.path.join(root, "build", "clients", "cursor_demo")
    elif scenario == "scale":
        example = os.path.join(root, "build", "examples", "hello_window")
    elif scenario == "ime":
        example = os.path.join(root, "build", "clients", "ime_test")
    elif scenario == "ime2":
        # the delete/privacy flow: a deletion request reaches the
        # entry, and a PASSWORD field never sends surrounding text
        example = os.path.join(root, "build", "clients", "ime_test")
    elif scenario == "widgets":
        example = os.path.join(root, "build", "examples", "widget_gallery")
    elif scenario == "calc":
        example = os.path.join(root, "build", "examples", "calculator")
    elif scenario == "theme":
        example = os.path.join(root, "build", "examples", "theme_preview")
    elif scenario == "async":
        example = os.path.join(root, "build", "examples", "async_demo")
    elif scenario == "csd":
        example = os.path.join(root, "build", "examples", "csd_demo")
    elif scenario == "icon":
        example = os.path.join(root, "build", "clients", "wl_icon_demo")
    elif scenario == "icon-none":
        # same demo, but the mock never advertises the icon manager:
        # the honest failure must come back through fdk_last_error()
        example = os.path.join(root, "build", "clients", "wl_icon_demo")
    elif scenario == "wm":
        example = os.path.join(root, "build", "clients", "wm_probe")
    elif scenario == "occlusion":
        # frame callbacks held then answered: the client must report
        # both occlusion transitions and exit cleanly
        example = os.path.join(root, "build", "clients", "occlusion_probe")
    elif scenario == "scene":
        # the retained scene graph through the Wayland backend: the
        # mock offers no EGL, so the window draws the scene by the CPU
        # and the probe says so
        example = os.path.join(root, "build", "clients", "scene_gpu_probe")
    elif scenario == "gl_area":
        # a GL area through the Wayland backend: with no EGL on the
        # mock the probe says it skipped, honestly
        example = os.path.join(root, "build", "clients", "gl_area_probe")
    elif scenario == "firstframe":
        # a frame presented before the first configure is kept and
        # committed on the configure
        example = os.path.join(root, "build", "clients", "first_frame_probe")
    elif scenario == "glarea":
        # the gl_area example: its button pauses and resumes the
        # animation, which takes fdk_widget_dispatch in its loop
        example = os.path.join(root, "build", "examples", "gl_area")
    elif scenario == "perf":
        # the scene benchmark through the backend: every frame must be
        # drawn and committed (the client settles each present), so the
        # rate it reports is the rate frames reach the compositor at
        example = os.path.join(root, "build", "clients", "perf_scene")

    log_lines = []

    def log(msg):
        log_lines.append(msg)
        print(f"  [mock] {msg}", flush=True)

    runtime = _scratch.name
    sock_path = scratch("fdk-mock")

    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    srv.listen(1)

    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = runtime
    env["WAYLAND_DISPLAY"] = "fdk-mock"
    env.pop("DISPLAY", None)
    # the pixel scenarios assert example layouts in content coordinates:
    # chrome off everywhere except the CSD scenario, which is about the
    # chrome
    env["FDK_CSD"] = "1" if scenario == "csd" else "0"
    dump = os.path.join(runtime, "fdk-mock-dump.ppm")
    out = subprocess.PIPE if scenario in ("keys", "clipboard", "widgets",
                                          "calc", "theme", "ime", "async",
                                          "text_lcd", "csd", "wm",
                                          "clipfmt", "primary", "dnd", "occlusion", "ime2", "capwl",
                                          "inputts", "seats", "axes",
                                          "constraint", "relative",
                                          "inputrate", "fractional",
                                          "icon", "icon-none", "scene", "gl_area",
                                          "firstframe", "glarea", "perf", "color") else None
    extra = []
    if scenario in ("text", "text_lcd"):
        import tempfile as _tf
        fdir = _tf.mkdtemp(prefix="fdk-mock-fonts-")
        gen = os.path.join(root, "tests", "gen_test_font.py")
        ttf = os.path.join(fdir, "fdktest.ttf")
        subprocess.run([sys.executable, gen, ttf], check=True,
                       capture_output=True)
        extra = ["--font", ttf]
    elif scenario in ("widgets", "calc", "theme", "glarea"):
        # widgets draw with the picker's default font: pin it to the
        # generated test font so the layout (and the click targets
        # below) are identical on every machine
        import tempfile as _tf
        fdir = _tf.mkdtemp(prefix="fdk-mock-wfonts-")
        gen = os.path.join(root, "tests", "gen_test_font.py")
        subprocess.run([sys.executable, gen,
                        os.path.join(fdir, "z-good.ttf"),
                        "DejaVu Sans", "Regular"], check=True,
                       capture_output=True)
        env = dict(env, FDK_FONT_PATH=fdir)
        if scenario in ("calc", "theme"):
            env = dict(env, FDK_WIDGET_DEBUG="1")  # rect traces in stdout
    elif scenario == "cursor":
        import tempfile as _tf
        icons = _tf.mkdtemp(prefix="fdk-mock-cursors-")
        gen_cur = os.path.join(root, "tests", "gen_cursor_theme.py")
        subprocess.run([sys.executable, gen_cur, icons], check=True,
                       capture_output=True)
        env = dict(env, XCURSOR_PATH=icons, XCURSOR_THEME="FDKCursor",
                   XCURSOR_SIZE="24")
    elif scenario == "scroll":
        import tempfile as _tf
        fdir = _tf.mkdtemp(prefix="fdk-mock-scrollfonts-")
        gen = os.path.join(root, "tests", "gen_test_font.py")
        # enough faces that the list is longer than one page
        from gen_test_font import build
        for i in range(24):
            for j, sty in enumerate(("Regular", "Bold", "Bold Italic" * (1 + i % 4))):
                with open(os.path.join(fdir, f"f{i}-{j}.ttf"), "wb") as file:
                    file.write(build(f"Family {i:02d}" + " Wide" * (i % 5), sty))
        ttf = os.path.join(fdir, "f0-0.ttf")
        extra = ["--font", ttf]
        env = dict(env, FDK_FONT_PATH=fdir)
    dump_arg = (dump if scenario not in ("text", "text_lcd")
                else scratch("fdk-mock-text-client.ppm"))
    errf = open(os.environ.get("FDK_MOCK_CLIENT_ERR", "/dev/null"), "wb")
    if os.environ.get("FDK_MOCK_PRELOAD"):
        env["LD_PRELOAD"] = os.environ["FDK_MOCK_PRELOAD"]
    # the scale scenario needs the client to keep presenting: a real
    # compositor paces frames, the mock only answers callbacks — so
    # run frame-limited instead of blocking for input forever
    scale_args = (["--frames", "4"] if scenario == "scale" else
                  ["--frames", "30"] if scenario == "perf" else
                  ["--wait-close"])
    proc = subprocess.Popen(
        [example, "--backend", "wayland"] + scale_args
        + ["--dump", dump_arg] + extra,
        env=env, cwd=root, stdout=out, stderr=errf, text=out is not None)

    srv.settimeout(30.0)
    conn, _ = srv.accept()
    server = Server(log, scenario)
    server.start(conn)

    global client_out
    client_out = ""
    try:
        server.run()
    finally:
        try:
            conn.close()
        except OSError:
            pass
        srv.close()
        os.unlink(sock_path)

    rc = proc.wait(timeout=10)
    print(f'[mock] client exit rc={rc}')
    if rc != 0:
        log(f"client exit code: {rc} ({'SIGSEGV' if rc == -11 else 'signal' if rc < 0 else 'error'})")
    if out is not None:
        client_out = proc.stdout.read()
        print("[client] " + client_out.replace("\n", "\n[client] "))

    # ---- assertions ------------------------------------------------------
    def check(name, cond):
        log(f"assert {name}: {'OK' if cond else 'FAIL'}")
        if not cond:
            raise ProtocolError(f"assertion failed: {name}")

    def load_ppm(path):
        data = open(path, "rb").read()
        idx = data.index(b"255\n") + 4
        w, h = map(int, data[3:idx].split(b"\n")[0].split())
        return w, h, data[idx:]

    if scenario == "icon-none":
        check("no icon manager advertised", server.icon_mgr is None)
        check("honest failure reported",
              "the compositor has no xdg_toplevel_icon_manager_v1"
              in client_out)
        check("demo still passes", "PASS (honest failure" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "icon":
        check("icon manager bound", server.icon_mgr is not None)
        check("icon object created", server.icon_obj is not None)
        check("set_icon attached the icon to the toplevel",
              getattr(server, "icon_attach", None) is not None
              and server.icon_attach[0] == server.toplevel
              and server.icon_attach[1] == server.icon_obj)
        ib = getattr(server, "icon_buffer", None)
        check("icon buffer 4x4 scale 1", ib is not None
              and ib[1] == 4 and ib[2] == 4 and ib[3] == 1)
        check("icon pixels: red quadrant", ib is not None
              and (ib[4][0] & 0xFFFFFF) == 0xFF0000)
        check("icon pixels: green quadrant", ib is not None
              and (ib[4][8] & 0xFFFFFF) == 0xFF00)
        check("icon pixels: blue quadrant", ib is not None
              and (ib[4][2] & 0xFFFFFF) == 0xFF)
        check("icon pixels: white quadrant", ib is not None
              and (ib[4][10] & 0xFFFFFF) == 0xFFFFFF)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "csd":
        check("decoration manager bound", server.deco_mgr is not None)
        check("toplevel decoration created", server.decoration is not None)
        check("client requested CLIENT decorations",
              server.deco_mode == ZXDG_DECORATION_MODE_CLIENT)
        check("compositor confirmed CLIENT mode",
              server.deco_confirmed == ZXDG_DECORATION_MODE_CLIENT)
        check("buffers include the chrome (650x519)",
              server.buffers[server.attaches[-1][0]][2:4] == (650, 519))
        check("title bar drag -> one xdg_toplevel.move",
              len(server.tl_moves) == 1
              and server.tl_moves[0][0] == server.seat)
        check("edge drag -> xdg_toplevel.resize with the right edge",
              len(server.tl_resizes) == 1
              and server.tl_resizes[0] == (server.seat,
                                           server.tl_resizes[0][1], 8))
        check("minimize button -> set_minimized", server.tl_minimized)
        check("maximize button -> set_maximized then unset",
              server.tl_maximized == [True, False])
        check("no compositor close: the app closed itself on the button",
              not server.tl_close_sent)
        check("client exited cleanly", rc == 0)
        w, h, px = load_ppm(scratch("fdk-mock-csd.ppm"))
        def gp(x, y):
            o = (y * w + x) * 3
            return (px[o], px[o + 1], px[o + 2])
        TITLE_BG = (36, 38, 46)
        EDGE_BG = (44, 47, 55)
        FG = (214, 217, 223)
        check("csd pixels: title bar bg", gp(10, 10) == TITLE_BG)
        check("csd pixels: bar right of the buttons", gp(560, 4) == TITLE_BG)
        check("csd pixels: separator under the bar",
              gp(320, 33) == (21, 22, 27))
        check("csd pixels: left edge strip", gp(2, 300) == EDGE_BG)
        check("csd pixels: right edge strip", gp(647, 300) == EDGE_BG)
        check("csd pixels: bottom edge strip", gp(300, 516) == EDGE_BG)
        check("csd pixels: minimize glyph", gp(545, 21) == FG)
        check("csd pixels: the app's content below the chrome",
              gp(100, 200) == gp(150, 250))
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "clipboard":
        check("backend: wayland", "backend: wayland" in client_out)
        check("set acknowledged", "set: FDK clipboard! (ok)" in client_out)
        check("paste through the mock selection",
              "got: from the mock compositor" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "dnd":
        wire = "\n".join(log_lines)
        check("wl dnd: the entry received the drop",
              "RESULT: PASS" in client_out)
        check("wl dnd: the receive request reached the compositor",
              "receive -> mock wrote its text" in wire)
        check("wl dnd: the target declared its actions "
              "(copy|move|link, prefers copy)",
              "offer set_actions 7 preferred 1" in wire)
        check("wl dnd: the negotiated action reached the drop",
              "action: move" in client_out)
        check("wl dnd: the drop over empty space was refused",
              "offer accept: None" in wire
              and "reject: no drop" in client_out)
        check("wl dnd: the cancelled drag delivered nothing",
              "drag cancelled (leave)" in wire
              and "cancel: no drop" in client_out)
        check("wl dnd: the drag-out carried the preview icon surface",
              "drag icon surface verified, cancelling" in wire
              and "drag-out: ended" in client_out)
        check("wl dnd: the client did not die on the connection",
              "connection error" not in client_out
              and "connection error" not in wire)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "gl_area":
        # the mock offers no EGL: the probe must say so. Should a GL
        # context come up after all, every check must pass instead.
        skipped = "RESULT: SKIPPED: no GL context for an area here" in client_out
        check("gl_area: without a GL context the skip is said honestly",
              skipped or client_out.count("RESULT: PASS") >= 38)
        check("gl_area: no check failed", "RESULT: FAIL" not in client_out)
        check("gl_area: the client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "perf":
        import re as _re
        lines = [l for l in client_out.splitlines() if l.startswith("perf: scene")]
        check("perf: two measurements (every node moving, twenty)", len(lines) == 2)
        fps = [_re.search(r"fps=([0-9.]+)", l) for l in lines]
        check("perf: each measurement has a rate above zero",
              all(f and float(f.group(1)) > 0.0 for f in fps)
              and "fps=0.0" not in client_out)
        # 60 moving frames and the first whole frame of each pass, one of
        # which has nothing to show (nothing changed since the frame before)
        check("perf: the frames were committed to the compositor (60 presents)",
              server.buf_frames >= 61)
        check("perf: the rate is the compositor's (paced by the frame callback)",
              all("pacing=frame-callback" in l for l in lines))
        check("perf: no GL context against the mock, said as the CPU path",
              all("path=cpu" in l for l in lines))
        check("perf: the client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "glarea":
        paused = client_out.find("gl area: paused")
        resumed = client_out.find("gl area: resumed")
        check("glarea: the button's first click pauses the animation", paused >= 0)
        check("glarea: its second click resumes it", resumed > paused >= 0)
        check("glarea: the clicks were delivered", "click 2 on the button" in client_out
              or "click 2 on the button" in "".join(log_lines))
        check("glarea: no GL error in the render", "GL error" not in client_out)
        check("glarea: the client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "firstframe":
        check("firstframe: the frame presented before the configure "
              "reached the compositor", getattr(server, "firstframe_ok", False))
        check("firstframe: one frame with a buffer", server.buf_frames == 1)
        check("firstframe: the client saw the frame pending, then shown",
              "RESULT: PASS: the frame presented before the configure is pending" in client_out
              and "RESULT: PASS: the kept frame was shown without another present" in client_out)
        check("firstframe: no check failed", "RESULT: FAIL" not in client_out)
        check("firstframe: the client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "scene":
        check("scene: no GL context against the mock, said honestly",
              "RESULT: SKIPPED: no GL context here" in client_out)
        check("scene: every CPU-path check passed",
              "RESULT: FAIL" not in client_out and client_out.count("RESULT: PASS") >= 10)
        check("scene: the client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "capwl":
        check("capwl: the audited matrix reports PASS",
              "audit: wayland PASS" in client_out)
        check("capwl: the pointer grab fails honestly on wayland",
              "grab: -1 honest" in client_out)
        check("capwl: no button map is claimed on wayland",
              "buttonmap: get 0 set -1" in client_out)
        check("capwl: no XDS file promises on wayland (honest refusal)",
              "xds: filename -1 save-dir -1 honest" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "fractional":
        wire = "\n".join(log_lines)
        check("fractional: the buffer is exactly logical x 1.5 "
              "(150x120) and re-buffers to 2.0 (200x160)",
              "buffer 150x120 (want 150x120)" in wire
              and "buffer 200x160 (want 200x160)" in wire)
        check("fractional: the rendered detail sits at the scaled "
              "position at both scales",
              getattr(server, "frac_ok", False) if server else False)
        check("fractional: the viewport maps back to the logical "
              "size", "viewport set 100x80" in wire)
        check("fractional: the client saw both scales",
              "scale: 1.500 canvas: 150x120" in client_out
              and "scale: 2.000 canvas: 200x160" in client_out)
        check("fractional: blur region and removal",
              "blur [('+', (1, 2, 30, 20))]" in wire and "blur None" in wire)
        check("fractional: UTF-8 selection and scale-adjusted IME anchor",
              "selection 3 1" in wire and "ime rect (40, 20, 2, 12)" in wire
              and "ime rect (30, 15, 2, 9)" in wire)
        check("fractional: A, A+B at 1.5, then B at 2", "membership: 1 3 2" in client_out)
        check("fractional: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "color":
        wire = "\n".join(log_lines)
        check("color: the manager was bound and its sets arrived",
              "bind wp_color_manager_v1 v1 name=17" in wire
              and "color manager" in wire)
        space_descs = [l for l in log_lines
                       if l.startswith("description ") and " of output " not in l]
        check("color: one parametric description per space (Display P3, sRGB)",
              len(space_descs) == 2
              and any("tf 9 primaries 9 luminances None -> ready" in l for l in space_descs)
              and any("tf 9 primaries 1 luminances None -> ready" in l for l in space_descs))
        check("color: the window's surface is Display P3, perceptual",
              "surface object" in wire and "primaries=9 intent=0" in wire)
        check("color: an sRGB window's surface is sRGB",
              "primaries=1 intent=0" in wire)
        check("color: the outputs' colour spaces were read",
              "output 61: tf 9 primaries 9" in wire
              and "output 62: tf 11 primaries 6" in wire)
        check("color: the buffer holds the P3 samples (the P3 red, the "
              "sRGB red converted, a grey)",
              getattr(server, "color_pixels_ok", False) if server else False)
        check("color: the probe's own checks passed", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "inputrate":
        check("inputrate: every motion of the burst arrived",
              "motions: 101" in client_out)
        check("inputrate: both touches began and moved apart",
              "touches: 2 begin, 2 update" in client_out)
        check("inputrate: the cancel ended the pinch gesture",
              "gesture moved cancelled" in client_out
              and "cancels: 2" in client_out)
        check("inputrate: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "relative":
        check("relative: the client opted in and got the delta",
              "rel 5 7" in client_out)
        check("relative: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "constraint":
        wire = "\n".join(log_lines)
        check("constraint: the lock was requested and activated",
              "-> locked: the compositor activated it" in wire
              and "state: 1 (locked)" in client_out)
        check("constraint: the confine was requested and activated",
              "-> confined: the compositor activated it" in wire
              and "state: 2 (confined)" in client_out)
        check("constraint: the release landed on both sides",
              "constraint released (destroy)" in wire
              and "state: 0" in client_out)
        check("constraint: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "axes":
        check("axes: the finger drag is sourced finger",
              "dy=-0.20 src=1" in client_out)
        check("axes: the fling is sourced continuous",
              "dy=-0.50 src=2" in client_out)
        check("axes: the stop surfaces", "stopped" in client_out)
        check("axes: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "seats":
        check("seats: the client saw two seats",
              "seats: 2" in client_out)
        check("seats: the first seat's motion is tagged 0",
              "motion 0 seat 0" in client_out
              and "motion 1200 seat 0" in client_out)
        check("seats: the second seat's events are tagged 1",
              "motion 1201 seat 1" in client_out
              and "button 1202 seat 1" in client_out)
        check("seats: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "inputts":
        # the enter's synthetic motion carries the enter's serial;
        # the real motion its time; buttons and keys both
        for line in ("motion 0 777", "motion 1111 0",
                     "button 1112 778", "button 1113 779",
                     "key 1114 781"):
            check(f"inputts: {line}", line in client_out)
        check("inputts: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "primary":
        # the client's own primary answers through the shortcut; after
        # the mock's takeovers each selection reads the mock's OWN
        # payload for THAT selection and nothing else
        check("primary: own text through the shortcut",
              "own: client primary text" in client_out)
        check("primary: the clipboard takeover is reported",
              "clipboard-lost 1" in client_out)
        check("primary: the clipboard reads the mock's text",
              "clip: from the mock compositor" in client_out)
        check("primary: the primary reads the mock's primary text",
              "primary: mock primary text" in client_out)
        check("primary: RESULT PASS", "RESULT: PASS" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "clipfmt":
        check("wl formats: the four mimes offered",
              "\n".join(log_lines).count("source offers") >= 4)
        check("async MIME pipe completed","async bytes: 1" in client_out)
        check("wl formats: custom mime bytes exact",
              "custom 11 bytes exact" in client_out)
        check("wl formats: png bytes through the pipe",
              "png 768 bytes exact" in client_out)
        check("wl formats: uri-list parsed",
              "uri-list 1 paths exact" in client_out)
        # B9: enumeration, ownership loss, and the cross-thread cancel
        check("wl formats: a cancelled formats wait aborts",
              "cancel ok" in client_out)
        check("wl formats: the takeover is reported as lost",
              "clipboard-lost 1" in client_out)
        check("wl formats: the takeover offer is enumerated",
              "formats list (4): text/plain;charset=utf-8 image/png "
              "text/uri-list application/x-fdk-probe" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0


    if scenario == "ime":
        # the scripted input method: preedit renders at the caret (a
        # frame lands), then the commit inserts its text and the
        # entry reports the edit
        expected = ["preedit: H\u00e9llo", "commit: H\u00e9llo",
                    "edit: H\u00e9llo"]
        missing = [l for l in expected if l not in client_out]
        ok = not missing and rc == 0
        with open(scratch("fdk-mock-ime.ppm"), "rb") as f:
            assert f.readline().strip() == b"P6"
            line = f.readline()
            while line.startswith(b"#"):
                line = f.readline()
            ww, hh = map(int, line.split())
            assert f.readline().strip() == b"255"
            data = f.read(ww * hh * 3)
        ink = sum(1 for o in range(0, len(data), 3)
                  if (data[o], data[o + 1], data[o + 2]) != (0, 0, 0))
        ok = ok and ink > 30  # the committed text rendered
        for m in missing:
            print("ime missing output:", m)
        print(f"ime: {ink} ink pixels, rc={rc}")
        check("ime: text-input preedit + commit + rendered entry", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "ime2":
        # the deletion reached the entry as an FDK_IME_DELETE, the
        # password field never leaked its surrounding text, and the
        # client exited cleanly after the close
        wire = "".join(log_lines)
        ok = ("delete: 11,0" in client_out and rc == 0
              and "commit: Hello world" in client_out
              and "ime rect " in wire and "secret" not in wire)
        if "delete: 11,0" not in client_out:
            print(f"ime2 missing client line: delete: 11,0 (rc={rc})")
        if "commit: Hello world" not in client_out:
            print("ime2 missing client line: commit: Hello world")
        if "secret" in wire:
            print("ime2: the PASSWORD field leaked its surrounding text")
        if rc != 0:
            print(f"ime2: client exit code {rc}")
        check("ime2: delete_surrounding applied and PASSWORD "
              "surrounding gated (clean exit)", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "async":
        # The compositor sent nothing but the handshake and a close: the
        # ten frames came from the client's own 16 ms timer, each tick an
        # FDK_EVENT_TICK that returned its wait; the worker's job turned
        # the status dot green meanwhile.
        m_ticks = re.search(r"async: ticks (\d+)", client_out)
        ticks = int(m_ticks.group(1)) if m_ticks else -1
        job_done = "148933 primes below 2000000" in client_out
        with open(scratch("fdk-mock-async.ppm"), "rb") as f:
            assert f.readline().strip() == b"P6"
            line = f.readline()
            while line.startswith(b"#"):
                line = f.readline()
            ww, hh = map(int, line.split())
            assert f.readline().strip() == b"255"
            data = f.read(ww * hh * 3)

        def px(x, y):
            o = (y * ww + x) * 3
            return (data[o], data[o + 1], data[o + 2])

        accent = (0x53, 0xE0, 0xD3)
        # the knob is the only accent in the track's band (rows 114..134;
        # the "tick N" line above ends at row 110); it starts at x = 32
        xs = [x for y in range(114, 135) for x in range(ww)
              if px(x, y) == accent]
        knob_x = sum(xs) / len(xs) if xs else 0
        dot = px(32, 200)
        ok = (rc == 0 and "backend: wayland" in client_out and ticks >= 7
              and job_done and dot == (0x3F, 0xD0, 0x68) and len(xs) >= 150
              and knob_x > 45)
        print(f"async: ticks {ticks}, knob at x={knob_x:.0f} ({len(xs)} px), "
              f"dot {dot}, rc={rc}")
        check("async_demo: timer ticks deliver frames without input; "
              "a worker's job reports back", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "calc":
        # clicks build "12", the keyboard appends 3, -, 1, = -> 123-1
        expected = ["= 122"]
        missing = [l for l in expected if l not in client_out]
        with open(scratch("fdk-mock-calc.ppm"), "rb") as f:
            assert f.readline().strip() == b"P6"
            line = f.readline()
            while line.startswith(b"#"):
                line = f.readline()
            ww, hh = map(int, line.split())
            assert f.readline().strip() == b"255"
            data = f.read(ww * hh * 3)
        # the display shows the result: ink (text) pixels in the
        # display row band
        band = sum(1 for o in range(0, len(data), 3)
                   if (data[o], data[o + 1], data[o + 2]) != (0x12, 0x12, 0x1A)
                   and o // 3 // ww < 52)
        ok = (not missing and rc == 0 and band > 20)
        for m in missing:
            print("calc missing output:", m)
        print(f"calc: {band} display-band ink pixels, rc={rc}")
        check("calculator: keypad clicks + keyboard input compute 123-1", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "theme":
        expected = [
            "theme: Ink (dark accent)",
            "select: widget_bg",
            "scroll: 0.50",
            "scale: 1.5",
            # the wheel scrolled the list two rows: the same click point
            # then selected a different row — wheel-as-clicks or a
            # non-scrolling wheel both break this line
            "select: widget_bg_active",
        ]
        missing = [l for l in expected if l not in client_out]

        def read_ppm(path):
            with open(path, "rb") as f:
                assert f.readline().strip() == b"P6"
                line = f.readline()
                while line.startswith(b"#"):
                    line = f.readline()
                ww, hh = map(int, line.split())
                assert f.readline().strip() == b"255"
                return ww, hh, f.read(ww * hh * 3)

        # final frame (scale 1.5 reflowed everything: sample a point
        # that is window background at both scales)
        ww, hh, data = read_ppm(scratch("fdk-mock-theme.ppm"))

        def px(x, y):
            o = (y * ww + x) * 3
            return (data[o], data[o + 1], data[o + 2])

        # the Ink theme switched the window background to #0d0d14
        bg = px(475, 555)
        # the mid-run snapshot (1.0x layout, right after the popup
        # closed): its old rectangle must already be repainted — a
        # point over the list where the popup's item fill was, and one
        # over the bare window where its first item row was (the popup
        # once stayed on screen until an unrelated repaint)
        pw, ph, pdata = read_ppm(scratch("fdk-mock-theme-popup.ppm"))

        def ppx(x, y):
            o = (y * pw + x) * 3
            return (pdata[o], pdata[o + 1], pdata[o + 2])

        # 200,60: inside the popup's old area but clear of the title's
        # glyphs (they reach x~191)
        popup_gone_list = ppx(150, 107) == (0x24, 0x24, 0x30)
        popup_gone_bg = ppx(200, 60) == (0x0D, 0x0D, 0x14)
        # the popup-open snapshot: the menu is a solid panel — the left
        # padding at the title's text rows must be panel fill, and the
        # panel has a border
        ow, oh, odata = read_ppm(scratch("fdk-mock-popup-open.ppm"))

        def opx(x, y):
            o = (y * ow + x) * 3
            return (odata[o], odata[o + 1], odata[o + 2])

        # the popup sits at the open button's x (the example anchors it
        # there), 2 px below it: a 1 px border, then the panel fill.
        # Taken from the client's own rect report: text now measures
        # its exact 26.6 width, so the button's x moves with the font
        # (the per-glyph rounding of the old engine measured
        # "Choose..." 2 px wider) — the pixel to sample must not be
        # hard-coded.
        m_open = re.search(r"rect open (\d+),(\d+) (\d+)x(\d+)", client_out)
        open_x, open_y = (int(m_open.group(1)), int(m_open.group(2))) \
            if m_open else (96, 12)
        open_h = int(m_open.group(4)) if m_open else 32
        popup_x, popup_y = open_x, open_y + open_h + 2
        row_y = popup_y + 24  # inside the first item's text rows
        panel_fill = opx(popup_x + 3, row_y) == (0x1C, 0x1C, 0x28)
        panel_border = opx(popup_x, row_y) == (0x50, 0x50, 0x64)
        panel = panel_fill and panel_border
        if not panel:
            print(f"theme popup panel: fill {opx(popup_x + 3, row_y)}, "
                  f"border {opx(popup_x, row_y)} at popup "
                  f"({popup_x},{popup_y})")
        ok = (not missing and rc == 0 and bg == (0x0D, 0x0D, 0x14)
              and popup_gone_list and popup_gone_bg and panel)
        for m in missing:
            print("theme missing output:", m)
        if not popup_gone_list or not popup_gone_bg:
            print(f"theme popup not erased: list point {ppx(150, 107)}, "
                  f"bg point {ppx(200, 60)}")
        print(f"theme: {len(expected) - len(missing)}/{len(expected)} "
              f"interactions, bg #{bg[0]:02x}{bg[1]:02x}{bg[2]:02x}, rc={rc}")
        check("theme_preview: menu, list, scrollbar, wheel scroll, scale, "
              "theme switch, popup erase", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "occlusion":
        ok = ("occlusion=1" in client_out and "occlusion=0" in client_out
              and "RESULT: PASS" in client_out)
        for want in ("occlusion=1", "occlusion=0", "RESULT: PASS"):
            if want not in client_out:
                print(f"occlusion missing client line: {want}")
        for wire in ("holding the frame callback",
                     "occlusion over: frame callbacks answered"):
            if wire not in "".join(log_lines):
                print(f"occlusion missing wire log: {wire}")
                ok = False
        check("occlusion: frame-callback silence is reported as "
              "occlusion and its end as recovery", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "wm":
        # D2: the client issues fullscreen/min/max/parent at startup;
        # assert the wire requests and the honest-failure prints
        expected = [
            "toplevel set_fullscreen",
            "toplevel set_min_size",
            "toplevel set_max_size",
            "toplevel set_parent",
            "region create",
            "region add (0, 0, 60, 40)",
            "surface set_input_region [('+', (0, 0, 60, 40))]",
            "surface set_input_region []",
            "surface set_input_region none (full)",
            "toplevel move (seat",
            "toplevel resize (seat",
            "activation get_activation_token",
            "activation token set_title 'fdk window activation'",
            "activation token done",
            "activation activate token='mock-activation-token'",
        ]
        wire = "".join(log_lines)
        missing = [s for s in expected if s not in wire]
        client_ok = "RESULT: PASS" in client_out
        ok = not missing and client_ok
        for m in missing:
            print(f"wm missing request: {m}")
        for honest in ("lower rc=-1", "restack rc=-1", "set_group rc=-1",
                       "system_move rc=0", "system_resize rc=0",
                       "fullscreen_on rc=0", "reset_input_region rc=0",
                       "activate rc=0"):
            if honest not in client_out:
                print(f"wm missing client line: {honest}")
                ok = False
        if "set_position rc=-1" not in client_out:
            print("wm: set_position should fail honestly on Wayland")
            ok = False
        if "always_on_top rc=-1" not in client_out:
            print("wm: always_on_top should fail honestly on Wayland")
            ok = False
        check("wm: D2 window management on Wayland (fullscreen/min/max/"
              "parent + honest position/stacking failures)", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "widgets":
        # every interaction prints; the final frame must show the
        # focused entry caret and the checked box + radio in accent
        # B1 made clicks place the entry caret at the click position:
        # the mock's click (66,113) lands inside "type here", so the
        # typed letters insert there ("type qhere" then "type where",
        # then BackSpace removes the e -> "type whre"). The intent —
        # clicking focuses the entry and keys edit it — is unchanged.
        expected = [
            "click: Hello",
            "edit: 'type qhere'",
            "edit: 'type where'",
            "edit: 'type here'",
            "toggle: bold = 1",
            "toggle: medium = 1",
        ]
        missing = [l for l in expected if l not in client_out]
        with open(scratch("fdk-mock-widgets.ppm"), "rb") as f:
            assert f.readline().strip() == b"P6"
            line = f.readline()
            while line.startswith(b"#"):
                line = f.readline()
            ww, hh = map(int, line.split())
            assert f.readline().strip() == b"255"
            data = f.read(ww * hh * 3)
        accent = (0x53, 0xE0, 0xD3)
        n_accent = sum(
            1 for o in range(0, len(data), 3)
            if (data[o], data[o + 1], data[o + 2]) == accent)
        # caret (1x25) + checkbox fill (11x11) + radio dot (r=4) > 100

        def px(x, y):
            o = (y * ww + x) * 3
            return (data[o], data[o + 1], data[o + 2])

        # the BackSpace deleted the char left of the caret ("type
        # where" -> "type here"):
        # the pixels of its old, wider rect must be gone — shrinking
        # text once left the erased tail as ghost pixels on screen
        ghost = px(131, 110) == (0x12, 0x12, 0x1A)  # window bg
        ok = (not missing and rc == 0 and n_accent > 100 and ghost)
        for m in missing:
            print("widgets missing output:", m)
        if not ghost:
            print(f"widgets: entry ghost pixels at (131,110): "
                  f"{px(131, 110)}")
        print(f"widgets: {len(expected) - len(missing)}/{len(expected)} "
              f"interactions, {n_accent} accent pixels, rc={rc}")
        check("widget_gallery: layout, callbacks, editing, check state, "
              "no entry ghost pixels", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "cursor":
        # one request per zone: surface 0 hides, otherwise the shape's
        # image (24x24, known solid color, known hotspot) and the
        # enter serial must match what the demo received
        shapes = [  # (file name, argb color, hotspot) per zone order
            ("left_ptr", 0xFFE03030, (3, 2)),
            None,  # FDK_CURSOR_NONE: hidden, surface id 0
            ("text", 0xFF30E030, (11, 11)),
            ("pointer", 0xFF3030E0, (7, 3)),
            ("crosshair", 0xFFE0E030, (11, 11)),
            ("wait", 0xFFE030E0, (11, 12)),
            ("move", 0xFF30E0E0, (11, 11)),
            ("sb_v_double_arrow", 0xFFE08030, (11, 11)),
            ("sb_h_double_arrow", 0xFF80E030, (11, 11)),
            ("nwse-resize", 0xFF6060E0, (9, 9)),
            ("nesw-resize", 0xFFE06060, (9, 9)),
            ("not-allowed", 0xFF909090, (11, 11)),
        ]
        reqs = server.cursor_requests
        imgs = server.cursor_images
        problems = []
        if len(reqs) != 12:
            problems.append(f"{len(reqs)} set_cursor requests, want 12")
        if len(imgs) != 11:
            problems.append(f"{len(imgs)} cursor images, want 11")
        for i, shape in enumerate(shapes):
            if i >= len(reqs):
                break
            serial, sid, hx, hy = reqs[i]
            if serial != server.pointer_serial:
                problems.append(f"zone {i}: serial {serial} != "
                                f"enter {server.pointer_serial}")
            if shape is None:  # FDK_CURSOR_NONE: hidden, no surface
                if sid != 0:
                    problems.append(f"zone {i}: surface {sid}, want 0 (hide)")
                continue
            name, color, hot = shape
            if sid == 0:
                problems.append(f"zone {i} ({name}): hidden, want a surface")
                continue
            if (hx, hy) != hot:
                problems.append(f"zone {i} ({name}): hotspot {hx},{hy}, "
                                f"want {hot[0]},{hot[1]}")
        for k, (name, color, hot) in enumerate(s for s in shapes if s):
            if k >= len(imgs):
                break
            w, h, snap = imgs[k]
            if (w, h) != (24, 24):
                problems.append(f"{name}: image {w}x{h}, want 24x24")
                continue
            got = struct.unpack_from("<I", snap, (20 * 24 + 2) * 4)[0]
            if got != color:
                problems.append(f"{name}: pixel(2,20) {got:#010x}, "
                                f"want {color:#010x}")
            a = struct.unpack_from("<I", snap, (0 * 24 + 23) * 4)[0] >> 24
            if a != 0:
                problems.append(f"{name}: corner alpha {a}, want 0")
        ok = not problems and rc == 0
        for p_ in problems[:6]:
            print("cursor problem:", p_)
        print(f"cursor: {len(reqs)} requests, {len(imgs)} images, rc={rc}")
        check("cursor_demo set_cursor: theme image, hotspot, serial, hide",
              ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "scroll":
        def read_ppm_rgb(path):
            with open(path, "rb") as f:
                assert f.readline().strip() == b"P6"
                line = f.readline()
                while line.startswith(b"#"):
                    line = f.readline()
                w, h = map(int, line.split())
                assert f.readline().strip() == b"255"
                data = f.read(w * h * 3)
            return w, h, data

        w, h, d0 = read_ppm_rgb(scratch("fdk-mock-scroll0.ppm"))
        _, _, d1 = read_ppm_rgb(scratch("fdk-mock-scroll1.ppm"))
        bbg = (0x12, 0x12, 0x1A)
        diff = sum(
            1 for o in range(0, len(d0), 3)
            if d0[o:o + 3] != d1[o:o + 3])
        # columns must still be clean after scrolling
        def px(d, x, y):
            o = (y * w + x) * 3
            return (d[o], d[o + 1], d[o + 2])
        gxs = (272, 450, 452)
        gutters = all(
            all(px(d1, gx, y) == bbg for y in range(80, h - 60))
            for gx in gxs)
        check("all gutters clear across both full pages",
              all(px(page, gx, y) == bbg for page in (d0, d1)
                  for gx in gxs for y in range(h)))
        # diagnostic: which columns the page-0 render shows as clean
        # band gaps, for anyone debugging a gutter failure
        dbg = [x for x in range(20, w - 12)
               if all(px(d0, x, y) == bbg for y in (120, 180, 240))]
        print(f"scroll: page-0 background columns: {len(dbg)} "
              f"(first {dbg[:6]}, last {dbg[-6:]})")
        margin = all(px(d1, gx, y) == bbg
                    for gx in (w - 10, w - 5) for y in range(20, h - 20))
        ok = diff > 5000 and gutters and margin and rc == 0
        print(f"scroll: {diff} pixels changed, gutters "
              f"{'clean' if gutters else 'DIRTY'}, "
              f"margin {'clean' if margin else 'DIRTY'}, rc={rc}")
        check("font_browser scrolls, columns stay clean", ok)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0 if ok else 1

    if scenario in ("text", "text_lcd"):
        text_ppm = (scratch("fdk-mock-text.ppm") if scenario == "text"
                    else scratch("fdk-mock-text-lcd.ppm"))

        def read_ppm_rgb(path):
            with open(path, "rb") as f:
                assert f.readline().strip() == b"P6"
                line = f.readline()
                while line.startswith(b"#"):
                    line = f.readline()
                w, h = map(int, line.split())
                assert f.readline().strip() == b"255"
                data = f.read(w * h * 3)
            return w, h, data

        w, h, data = read_ppm_rgb(text_ppm)

        def px(x, y):
            o = (y * w + x) * 3
            return (data[o], data[o + 1], data[o + 2])

        BG = (0x14, 0x14, 0x20)
        ACCENT = (0x53, 0xE0, 0xD3)
        FG = (0xE8, 0xE8, 0xF0)
        # in LCD the filter reaches two thirds of a pixel past the ink
        # (A starts at x=26: a blue fringe at 25), so the empty pixel
        # there is taken two further left
        checks = [
            ("Wayland A ink", 46, 270, ACCENT),
            ("Wayland left of A", 25 if scenario == "text" else 20, 270, BG),
            ("Wayland B triangle", 116, 285, ACCENT),
            ("Wayland C hole", 186, 280, BG),
            ("Wayland kerned C ring", 86, 390, FG),
            ("Wayland kerned C hole", 106, 390, BG),
        ]
        ok = True
        for name, x, y, want in checks:
            got = px(x, y)
            if got != want:
                log(f"pixel check FAIL {name}: want {want} got {got}")
                ok = False
        check("wayland text pixels (glyphs, kerning, hole)", ok)
        check("client exited cleanly", rc == 0)
        if scenario == "text_lcd":
            # the geometry's subpixel order switched the text to LCD
            # without any flag: edges carry colour fringes — pixels no
            # single blend of the background with one text colour makes —
            # and the demo reports the mode it took from the platform
            fringes = 0
            for o in range(0, len(data), 3):
                p = (data[o], data[o + 1], data[o + 2])
                plain = False
                for c in (ACCENT, FG):
                    alphas = [(pc - bc) / (cc - bc)
                              for pc, bc, cc in zip(p, BG, c)
                              if abs(cc - bc) > 24]
                    if alphas and all(abs(a - alphas[0]) <= 0.05
                                      for a in alphas):
                        plain = True
                fringes += not plain
            log(f"LCD fringe pixels: {fringes}")
            check(f"LCD render from the output geometry ({fringes} > 10)",
                  fringes > 10)
            check("client reports the mode it took from the platform",
                  "text: subpixel rgb" in client_out)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    if scenario == "scale":
        # the wl_output scale 2 must grow every buffer: hello_window's
        # 640x480 logical surface commits 1280x960 device buffers with
        # set_buffer_scale(2), and the scale-proof pixel checks ran on
        # every committed frame (fixed-coordinate boxes, relative rest)
        buffers_ok = all(
            server.buffers[b][2:4] == (1280, 960)
            for b, _, _ in server.attaches if b in server.buffers)
        ok = (rc == 0 and server.buffer_scales == [2] and buffers_ok)
        check("scale: set_buffer_scale(2) received",
              server.buffer_scales == [2])
        check("scale: buffers are 1280x960 (logical 640x480 x 2)",
              buffers_ok)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED" if ok
              else "WAYLAND MOCK COMPOSITOR: FAILED")
        return 0 if ok else 1

    if scenario == "keys":
        got = []
        for line in client_out.splitlines():
            if not line.startswith("key "):
                continue
            parts = {}
            for tok in line.split()[1:]:
                k, _, v = tok.partition("=")
                parts[k] = v
            got.append((int(parts["sym"], 16), int(parts["codepoint"]),
                        int(parts["down"])))
        want = [
            (0, 81, 1), (0, 81, 0),    # q + Shift -> 'Q'
            (0, 113, 1), (0, 113, 0),  # q -> 'q'
            (0, 81, 1), (0, 81, 0),    # q + Caps Lock -> 'Q'
            (0, 49, 1), (0, 49, 0),    # 1 -> '1'
            (0, 33, 1), (0, 33, 0),    # 1 + Shift -> '!'
            (0, 233, 1), (0, 233, 0),  # w + level3 -> é (U00E9)
            (1, 0, 1), (1, 0, 0),      # Escape -> FDK_KEY_ESCAPE
        ]
        check("keymap delivered and parsed", len(got) == len(want))
        check("key event sequence (shift/caps/level3)", got == want)
        check("backend: wayland", "backend: wayland" in client_out)
        check("client exited cleanly", rc == 0)
        print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
        return 0

    check("title received", server.title == "Hello, FDK")
    check("app_id received", server.app_id == "org.fadeddream.fdk.hello")
    check("at least two frames with buffers", server.buf_frames >= 2)
    check("pong answered ping 999", 999 in server.pongs)
    check("resize acked (serials 1,2)", server.acks[:2] == [1, 2])
    check("the last frame is 800x600",
          server.buffers[server.attaches[-1][0]][2:4] == (800, 600))
    check("every frame carried a whole buffer of its size",
          all(server.buffers[a[0]][2:4] in ((640, 480), (800, 600)) for a in server.attaches))
    check("two pools (resize reallocated shm)",
          len(server.pools) == 2)
    check("client exited cleanly", rc == 0)
    print("WAYLAND MOCK COMPOSITOR: ALL CHECKS PASSED")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ProtocolError as e:
        print(f"WAYLAND MOCK COMPOSITOR: FAILED — {e}", file=sys.stderr)
        sys.exit(1)
