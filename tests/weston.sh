#!/bin/sh
# Linux integration test with real Weston, XTEST via xdotool and Mesa.
# Invoke from the repository root with a completed build.
set -eu
dir=$(mktemp -d)
cleanup() {
    for pid in ${app:-} ${compositor:-} ${server:-}; do
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    done
    rm -rf "$dir"
}
trap cleanup EXIT
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$dir/display" &
server=$!
for i in $(seq 1 100); do test -s "$dir/display" && break; sleep .05; done
export DISPLAY=:$(cat "$dir/display") XDG_RUNTIME_DIR="$dir"
export WAYLAND_DISPLAY=test FDK_BACKEND=wayland LIBGL_ALWAYS_SOFTWARE=1
weston -B x11 --renderer=pixman --shell=kiosk-shell.so --socket=test --idle-time=0 --width=1024 --height=600 >"$dir/log" 2>&1 &
compositor=$!
for i in $(seq 1 100); do test -S "$dir/test" && break; sleep .05; done
test -S "$dir/test" || { cat "$dir/log"; exit 1; }
timeout 10 build/clients/desktop_probe wayland
timeout 10 build/examples/gl_surface
build/clients/events_probe --backend wayland --wait-close >"$dir/keys" &
app=$!
for i in $(seq 1 100); do grep -q WINDOW_EXPOSE "$dir/keys" && break; sleep .05; done
id=$(xwininfo -root -tree | awk '/1024x600/ && /0x/ {print $1;exit}')
test -n "$id"
xdotool windowfocus "$id" mousemove --window "$id" 440 320 click 1 keydown a
sleep 1
xdotool keyup a key alt+b key super+c
for i in $(seq 1 100); do grep -q 'codepoint=99 down=0' "$dir/keys" && break; sleep .05; done
grep -m1 'codepoint=97 down=1 mods=0 repeat=1' "$dir/keys"
grep 'codepoint=97 down=0 mods=0 repeat=0' "$dir/keys"
grep 'codepoint=98 down=1 mods=4' "$dir/keys"
grep 'codepoint=99 down=1 mods=8' "$dir/keys"
kill -0 "$app"
kill "$app"
wait "$app" || true
build/clients/large_clipboard copy >"$dir/ready" &
app=$!
for i in $(seq 1 100); do grep -q ready "$dir/ready" && break; sleep .05; done
grep -q ready "$dir/ready"
timeout 10 build/clients/large_clipboard paste
