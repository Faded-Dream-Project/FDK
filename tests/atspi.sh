#!/bin/sh
# Run with dbus-run-session -- sh tests/atspi.sh on Xvfb.
set -eu
dir=$(mktemp -d)
export XDG_RUNTIME_DIR="$dir"
address=$(gdbus call --session --dest org.a11y.Bus --object-path /org/a11y/bus --method org.a11y.Bus.GetAddress | cut -d"'" -f2)
DBUS_SESSION_BUS_ADDRESS= AT_SPI_BUS_ADDRESS="$address" build/examples/a11y_outline >"$dir/out" &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; rm -rf "$dir"' EXIT
for i in $(seq 1 100); do
    grep -q '^AT-SPI ' "$dir/out" && break
    sleep .05
done
bus=$(awk '/^AT-SPI /{print $2}' "$dir/out")
test -n "$bus"
query() {
    gdbus call --address "$address" --dest "$1" --object-path "/org/a11y/atspi/accessible/$2" --method "org.a11y.atspi.Accessible.$3"
}
query org.a11y.atspi.Registry root GetChildren | grep -F "$bus"
query "$bus" root GetRole | grep '75'
query "$bus" root GetChildren | grep 'accessible/1'
query "$bus" 1 GetChildren | grep 'accessible/5'
query "$bus" 5 GetRole | grep '43'
gdbus call --address "$address" --dest "$bus" --object-path /org/a11y/atspi/accessible/5 --method org.freedesktop.DBus.Properties.Get org.a11y.atspi.Accessible Name | grep "'OK'"
call_node() {
    id=$1
    method=$2
    shift 2
    gdbus call --address "$address" --dest "$bus" --object-path "/org/a11y/atspi/accessible/$id" --method "org.a11y.atspi.$method" -- "$@"
}
call_node 5 Accessible.GetInterfaces | grep -F 'org.a11y.atspi.Action'
call_node 5 Action.GetName 0 | grep "'click'"
call_node 5 Action.DoAction 1 | grep 'false'
call_node 5 Action.DoAction 0 | grep 'true'
call_node 7 Action.DoAction 0 | grep 'true'
call_node 11 Text.GetText 2 11 | grep 'read-only'
call_node 11 Text.GetText 33 -1 | grep 'Lines wrap'
grep -F "click: 'OK'" "$dir/out"
grep -F "check: 'Remember me' 1" "$dir/out"
