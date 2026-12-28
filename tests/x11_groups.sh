#!/bin/sh
set -eu
dir=$(mktemp -d)
trap 'if [ -n "${owner:-}" ]; then kill "$owner" 2>/dev/null || true; fi; kill "$server" 2>/dev/null || true; rm -rf "$dir"' EXIT
Xvfb -noreset -displayfd 3 -screen 0 1024x768x24 3>"$dir/display" &
server=$!
wait_for_file() {
    for i in $(seq 1 100); do
        if [ -s "$1" ]; then return; fi
        kill -0 "$2" || return 1
        sleep .05
    done
    return 1
}
wait_for_file "$dir/display" "$server"
export DISPLAY=:$(cat "$dir/display") FDK_BACKEND=x11 FDK_CSD=1 FDK_SCALE=1
setxkbmap -layout us,ru,de,ro -option grp:alt_shift_toggle
build/clients/events_probe --backend x11 --wait-close >"$dir/out" &
owner=$!
sleep .4
id=$(xdotool search --name 'FDK events'|head -1)
xdotool windowfocus "$id"
cc -std=c17 tests/x11_groups.c -lX11 -l:libXtst.so.6 -o "$dir/groups"
"$dir/groups"
sleep .3
grep 'event=KEY' "$dir/out" |grep -v 'codepoint=0'
for cp in 97 1092 64 259; do
    grep -q "codepoint=$cp down=1 mods=0 repeat=0" "$dir/out"
done

# Use real XTEST delivery. XSendEvent bypasses XI2/core event selection
# and can hide a completely unresponsive mouse and title bar.
xdotool mousemove --window "$id" 120 100 click 1
xdotool mousemove --window "$id" 630 17 click 1
for i in $(seq 1 50); do
    kill -0 "$owner" 2>/dev/null || break
    sleep .05
done
if kill -0 "$owner" 2>/dev/null; then
    echo "The FDK title bar did not close the probe" >&2
    exit 1
fi
wait "$owner"
owner=
grep -q 'event=POINTER_MOTION x=120 y=100' "$dir/out"
grep -q 'event=POINTER_BUTTON button=1 down=1 x=120 y=100' "$dir/out"
grep -q 'event=POINTER_BUTTON button=1 down=0 x=120 y=100' "$dir/out"
