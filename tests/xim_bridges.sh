#!/bin/sh
# Optional real XIM peers. Each gets a disposable display, home and bus.
set -eu
if [ "$#" = 0 ]; then
    for peer in ibus fcitx; do
        dbus-run-session -- sh "$0" "$peer"
    done
    exit 0
fi
work=$(mktemp -d)
export HOME="$work" XDG_RUNTIME_DIR="$work" XDG_CONFIG_HOME="$work/config"
export XDG_DATA_HOME="$work/data" XMODIFIERS="@im=$1" LANG=C.UTF-8
unset WAYLAND_DISPLAY
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$work/number" &
pids=$!
cleanup() {
    kill $pids 2>/dev/null || true
    wait || true
    rm -rf "$work"
}
trap cleanup EXIT
for i in $(seq 1 100); do
    test -s "$work/number" && break
    sleep .05
done
test -s "$work/number"
export DISPLAY=":$(cat "$work/number")"
case "$1" in
    fcitx)
        fcitx5 --disable=all --enable=xcb,xim,keyboard,dbus,unicode -D &
        pids="$! $pids"
        ;;
    ibus)
        ibus-daemon -s -p disable -c disable -E disable &
        pids="$! $pids"
        sleep .5
        "${IBUS_X11:-/usr/libexec/ibus-x11}" --kill-daemon &
        pids="$! $pids"
        ;;
    *) exit 2 ;;
esac
for i in $(seq 1 100); do
    if xprop -root XIM_SERVERS | grep -F "@server=$1"; then
        timeout 15 build/clients/xim_bridge
        exit 0
    fi
    sleep .05
done
echo "No XIM server for $1" >&2
exit 1
