#!/bin/sh
set -eu
dir=$(mktemp -d)
trap 'if [ -n "${owner:-}" ]; then kill "$owner" 2>/dev/null || true; fi; kill "$server" 2>/dev/null || true; rm -rf "$dir"' EXIT
Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$dir/display" &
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
export DISPLAY=:$(cat "$dir/display") FDK_BACKEND=x11
build/examples/large_clipboard copy >"$dir/ready" &
owner=$!
wait_for_file "$dir/ready" "$owner"
build/examples/large_clipboard paste
build/examples/custom_meter --test
dbus-run-session -- sh tests/atspi.sh
export XDG_CONFIG_HOME="$dir/config"
mkdir "$dir/config" "$dir/files"
touch "$dir/files/item"
build/editor_regression
timeout 10 build/menu_regression
build/examples/file_manager "$dir/files" --test
test -d "$dir/files/New folder"
build/examples/settings --test
grep -Fx 'hidden = 1' "$dir/config/fdk-files/settings.conf"
grep -Fx 'wrap = 0' "$dir/config/fdk-editor/settings.conf"
make install PREFIX="$dir/prefix"
cp -R templates/desktop "$dir/project"
app_flags=${CFLAGS:-}
if nm build/libfdk.a | grep -q __asan_; then
    app_flags="$app_flags -fsanitize=address,undefined"
fi
PKG_CONFIG_PATH="$dir/prefix/lib/pkgconfig" make -C "$dir/project" CFLAGS="$app_flags"
LD_LIBRARY_PATH="$dir/prefix/lib:${LD_LIBRARY_PATH:-}" "$dir/project/app" --test
# Leave only the archive visible in this private installation.
mv "$dir/prefix/lib/libfdk.so" "$dir/prefix/lib/shared-link"
export PKG_CONFIG_PATH="$dir/prefix/lib/pkgconfig"
make -B -C "$dir/project" PKG_CONFIG="pkg-config --static" CFLAGS="$app_flags"
if readelf -d "$dir/project/app" | grep -q libfdk; then exit 1; fi
"$dir/project/app" --test
LIBGL_ALWAYS_SOFTWARE=1 build/examples/gl_surface
