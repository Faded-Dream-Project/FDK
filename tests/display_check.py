#!/usr/bin/env python3
"""Run the display widgets test (tests/clients/display_widgets_test.c) on
Xvfb with a font directory that holds a Regular, a Bold and an Italic
face of one family, so the rich text label's <b> and <i> find them. The
test runs twice: as is, and with FDK_REDUCE_MOTION=1 (the spinner must
then rest).

usage: display_check.py TEST_BINARY [TEST_BINARY ...]
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gen_test_font import build  # noqa: E402
from xvfb import start  # noqa: E402


def main():
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="fdk-display-") as fonts:
        for style in ("Regular", "Bold", "Italic"):
            with open(os.path.join(fonts, f"fdk-{style}.ttf"), "wb") as face:
                face.write(build("FDK Sans", style, ui=True))
        env = dict(os.environ, FDK_FONT_PATH=fonts, FDK_NO_SYSTEM_FONTS="1",
                   TMPDIR=fonts, XDG_RUNTIME_DIR=fonts)
        for key in ("FDK_TEXT_RGBA", "FDK_DEBUG_METRICS", "FDK_WIDGET_DEBUG", "FDK_SCALE",
                    "FDK_THEME", "FDK_ACCENT", "FDK_REDUCE_MOTION", "DBUS_SESSION_BUS_ADDRESS"):
            env.pop(key, None)
        try:
            xvfb, display = start()
        except (OSError, TimeoutError) as exc:
            print(f"[unavailable] Xvfb: {exc}")
            return 0
        env["DISPLAY"] = display
        rc = 0
        try:
            for exe in sys.argv[1:]:
                for reduced in ((False, True) if exe == sys.argv[1] else (False,)):
                    run_env = dict(env, FDK_REDUCE_MOTION="1") if reduced else env
                    extra = ["--reduced"] if reduced else []
                    try:
                        result = subprocess.run([exe, *extra], env=run_env,
                                                capture_output=True, text=True, timeout=90)
                    except subprocess.TimeoutExpired:
                        print(f"{os.path.basename(exe)}: timed out")
                        return 1
                    sys.stdout.write(result.stdout)
                    sys.stderr.write(result.stderr)
                    rc = rc or result.returncode
        finally:
            xvfb.kill()
            xvfb.wait()
        return rc


if __name__ == "__main__":
    sys.exit(main())
