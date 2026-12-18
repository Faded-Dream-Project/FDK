#!/bin/sh
# check_win32.sh — build the whole library AND every example with
# mingw-w64 and link them for real.
#
# The Windows backend cannot RUN here (no Windows), but it must BUILD
# and LINK: this script is the gate that keeps platform_win32.c and
# every core source honest for _WIN32 (-Wall -Wextra -Werror, the same
# strictness as the Linux build) and that the example link step finds
# every symbol the Windows backend needs (the -fsyntax-only pass this
# script once ran compiled each file alone, which is exactly why a
# missing -lole32/-luuid and an undefined fdk__tray_pump passed
# unnoticed: syntax checking cannot see the linker).
#
# Usage: tests/check_win32.sh [--require] [path-to-mingw-gcc]
#   --require  fail (instead of [skip]) when no mingw-w64 toolchain is
#              found — CI passes this: there a silent skip would be a
#              false "Windows builds" claim.
# With no compiler argument the script looks for x86_64-w64-mingw32-gcc
# in PATH, then in the common distro locations (Debian/Ubuntu install
# it as x86_64-w64-mingw32-gcc-posix under that name only).

set -e
cd "$(dirname "$0")/.."

REQUIRE=0
if [ "${1:-}" = "--require" ]; then
    REQUIRE=1
    shift
fi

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
    if [ "$REQUIRE" = 1 ]; then
        echo "win32 cross-build: no mingw-w64 toolchain found (install" >&2
        echo "gcc-mingw-w64-x86-64-posix)" >&2
        exit 1
    fi
    echo "[skip] win32 cross-build: no mingw-w64 toolchain found"
    exit 0
fi

echo "win32 cross-build with: $CC"
"$CC" --version
"$CC" -v 2>&1 | grep 'Thread model:'
# Exercise the same stdio mode as the standalone Makefile, including
# size_t on toolchains that otherwise check MSVCRT format strings.
stdio=-D__USE_MINGW_ANSI_STDIO=1
"$CC" -std=c17 -Wall -Wextra -Werror "$stdio" -x c -c -o /dev/null - <<'EOF'
#include <stdio.h>
int probe(size_t n) { return printf("%zu", n); }
EOF
# the real gate: compile AND link the library and every example —
# any undefined reference or warning-as-error fails here
make -f Makefile.mingw clean
make -f Makefile.mingw -j"$(nproc 2>/dev/null || echo 1)" CC="$CC" MINGW_STDIO="$stdio" >/dev/null

# belt and braces: every example really produced an .exe (the four
# Xlib/POSIX-driven probes have no Windows build — same list as
# Makefile.mingw)
want=$(ls examples/*.c | grep -vE '/(dialog_probe|dnd_probe|dnd_widgets_probe|stdlib_dialog_probe)\.c$' | wc -l)
have=$(ls build/windows/examples/*.exe 2>/dev/null | wc -l)
if [ "$have" -ne "$want" ]; then
    echo "win32 cross-build: linked $have of $want examples" >&2
    exit 1
fi
echo "win32 cross-build: library + all $want examples linked (-Werror)"
