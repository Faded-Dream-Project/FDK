#!/usr/bin/env python3
"""Compare two built benchmark directories under one Xvfb server."""
import argparse
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from gen_test_font import build
from xvfb import start


def trial(directory, env):
    def run(name, frames):
        return subprocess.check_output(
            [directory / name, "--backend", "x11", "--frames", str(frames)],
            env=env, text=True, timeout=60)

    animation = run("perf_anim", 4000)
    flood = run("perf_flood", 1)
    fps = float(re.search(r"([\d.]+) fps", animation)[1])
    rates = [float(re.search(name + r"=([\d.]+)", flood)[1])
             for name in ("fill", "text", "line")]
    # Invert rates before taking medians. A positive delta means slower.
    return [1e6 / fps] + [1e3 / rate for rate in rates]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--pairs", type=int, default=24)
    args = parser.parse_args()
    if args.pairs < 2:
        parser.error("at least two pairs required")
    xvfb, display = start()
    samples = [[], []]
    try:
        # Keep the benchmarks on the same core while leaving Xvfb free.
        if hasattr(os, "sched_getaffinity"):
            os.sched_setaffinity(0, {max(os.sched_getaffinity(0))})
        with tempfile.TemporaryDirectory() as fonts:
            (Path(fonts) / "ui.ttf").write_bytes(build("FDK Sans", ui=True))
            env = dict(os.environ, DISPLAY=display, FDK_NO_SYSTEM_FONTS="1",
                       FDK_FONT_PATH=fonts, FDK_CSD="0", FDK_GPU="0")
            for key in ("FDK_THEME", "FDK_ACCENT", "FDK_PLATFORM", "WAYLAND_DISPLAY",
                        "FDK_SCALE", "FDK_TEXT_RGBA", "DBUS_SESSION_BUS_ADDRESS"):
                env.pop(key, None)
            for pair in range(args.pairs + 2):
                for i in ((0, 1) if pair % 2 else (1, 0)):
                    costs = trial((args.baseline, args.candidate)[i], env)
                    if pair >= 2:
                        samples[i].append(costs)
    finally:
        xvfb.terminate()
        xvfb.wait()
    failed = False
    print(f"CPU medians over {args.pairs} alternating pairs after two warmup pairs")
    for i, unit in enumerate(("anim us/frame", "fill ms/Mpix", "text ms/kstrings",
                              "line ms/Mpix")):
        old, new = [median(row[i] for row in group) for group in samples]
        delta = 100 * (new / old - 1)
        print(f"{unit} {old:.4f} -> {new:.4f} ({delta:+.2f}%)")
        failed |= delta > 5
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
