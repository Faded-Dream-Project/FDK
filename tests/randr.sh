#!/bin/sh
set -eu
work=$(mktemp -d)
Xvfb -displayfd 3 -screen 0 1024x768x24 -noreset 3>"$work/number" &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; rm -rf "$work"' EXIT
for i in $(seq 1 100); do
    test -s "$work/number" && break
    sleep .05
done
test -s "$work/number"
export DISPLAY=":$(cat "$work/number")"
unset FDK_SCALE WAYLAND_DISPLAY
xrandr --setmonitor left 512/135x768/203+0+0 none
xrandr --setmonitor right 512/68x768/102+512+0 screen
FDK_TEST_PRIVATE_RANDR=1 build/clients/randr_probe
