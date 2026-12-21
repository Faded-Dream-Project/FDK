#!/bin/sh
set -eu
dir=$(mktemp -d)
export XDG_RUNTIME_DIR="$dir" WAYLAND_DISPLAY=scale FDK_BACKEND=wayland
unset FDK_SCALE
weston -B headless --renderer=pixman --shell=kiosk-shell.so --socket=scale --scale=2 --width=800 --height=500 --idle-time=0 >"$dir/log" 2>&1 &
compositor=$!
trap 'kill "$compositor" 2>/dev/null || true; wait "$compositor" || true; rm -rf "$dir"' EXIT
for i in $(seq 1 100); do test -S "$dir/scale" && break; sleep .05; done
test -S "$dir/scale" || { cat "$dir/log"; exit 1; }
WAYLAND_DEBUG=client timeout 8 build/examples/events_probe --backend wayland --frames 2 >"$dir/out" 2>"$dir/debug"
grep -F 'event=WINDOW_RESIZE width=1600 height=1000' "$dir/out"
grep -F 'set_buffer_scale(2)' "$dir/debug"
grep -E 'create_buffer\(.*1600, 1000, 6400,' "$dir/debug"
