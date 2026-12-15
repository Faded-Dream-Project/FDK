#!/bin/sh
# check_win32.sh — cross-compile the whole library with mingw-w64.
#
# The Windows backend cannot RUN here (no Windows), but it must
# COMPILE: this script is the gate that keeps platform_win32.c and
# every core source honest for _WIN32 (-Wall -Wextra -Werror, the
# same strictness as the Linux build). The whole backend surface —
# including the D2 window_ext dispatch (fullscreen, min/max size,
# transient, opacity, outputs, set_icon) — is syntax-verified; the
# behavioural tests run on Windows itself.
#
# Usage: tests/check_win32.sh [path-to-mingw-gcc]
# With no argument the script looks for x86_64-w64-mingw32-gcc in
# PATH, then in the common distro locations.

set -e
cd "$(dirname "$0")/.."

CC="${1:-}"
if [ -z "$CC" ]; then
    for c in x86_64-w64-mingw32-gcc x86_64-w64-mingw32-gcc-posix \
             x86_64-w64-mingw32-gcc-win32; do
        if command -v "$c" >/dev/null 2>&1; then
            CC="$c"
            break
        fi
    done
fi
if [ -z "$CC" ]; then
    echo "[skip] win32 cross-check: no mingw-w64 toolchain found"
    exit 0
fi

echo "win32 cross-check with: $CC"
fails=0
for f in src/*.c; do
    if ! "$CC" -fsyntax-only -std=c17 -Wall -Wextra -Werror -O2 \
         -Iinclude -Ivendor -D_GNU_SOURCE -D_WIN32 "$f" 2>/tmp/w32.log; then
        echo "FAIL: $f"
        head -10 /tmp/w32.log
        fails=$((fails + 1))
    fi
done
if [ "$fails" -ne 0 ]; then
    echo "win32 cross-check: $fails file(s) failed"
    exit 1
fi
echo "win32 cross-check: all sources compile clean (-Werror)"
