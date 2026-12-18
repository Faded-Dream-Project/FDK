"""Ask Xvfb itself to reserve a free display and announce readiness."""
import os
import select
import subprocess


def start():
    read, write = os.pipe()
    try:
        proc = subprocess.Popen(
            ["Xvfb", "-displayfd", str(write), "-screen", "0", "1280x1024x24",
             "-nolisten", "tcp", "-noreset"], pass_fds=(write,), stderr=subprocess.DEVNULL)
    except BaseException:
        os.close(read)
        raise
    finally:
        os.close(write)
    try:
        with os.fdopen(read) as ready:
            if not select.select([ready], [], [], 15)[0]:
                raise TimeoutError("Xvfb startup")
            return proc, f":{int(ready.readline())}"
    except BaseException:
        proc.kill()
        proc.wait()
        raise
