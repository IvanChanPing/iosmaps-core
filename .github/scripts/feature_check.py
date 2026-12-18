#!/usr/bin/env python3
"""feature_check.py — runs FeatureCheckTest (real touches: tilt, twist, Satellite switch + Flyover, globe) inside the booted
emulator of emulator.yml and keeps its screenshots and logcat in capture/. Every command is bounded; a failure is recorded
and the remaining collection (pictures, logcat) still runs. Exit status = the instrumentation result.
"""
import subprocess
from pathlib import Path


def run(text, timeout=240):
    r = subprocess.run(["timeout", "--kill-after=10s", f"{timeout}s", "bash", "-euo", "pipefail", "-c", text], capture_output=True)
    return r.returncode, r.stdout + r.stderr


def main():
    cap = Path("capture")
    cap.mkdir(exist_ok=True)
    for apk in ("iosmaps-core-debug.apk", "iosmaps-core-test.apk"):
        code, out = run(f"adb install -r {apk}")
        (cap / f"install-{apk}.txt").write_bytes(out)
        if code:
            return code
    run("adb logcat -G 32M")
    failed = True
    with (cap / "logcat-live.txt").open("wb") as stream:
        live = subprocess.Popen(["adb", "logcat", "-v", "threadtime"], stdout=stream, stderr=subprocess.STDOUT)
        try:
            code, out = run("adb shell am instrument -w -e class com.iosmaps.core.FeatureCheckTest "
                            "com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner", timeout=1500)
            (cap / "instrument.txt").write_bytes(out)
            failed = code != 0 or b"FAILURES!!!" in out or b"OK (1 test)" not in out
            for step in ("START", "TILT", "TWIST", "SATELLITE_FLYOVER", "SATELLITE_FLYOVER_LATER", "GLOBE", "GLOBE_LATER", "FAIL"):
                run(f"adb pull /sdcard/Download/f-{step}.png capture/f-{step}.png")
        finally:
            live.terminate()
            live.wait(timeout=15)
    _, dump = run("adb logcat -d -v threadtime", timeout=60)
    (cap / "logcat.txt").write_bytes(dump)
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
