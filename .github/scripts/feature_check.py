#!/usr/bin/env python3
"""feature_check.py — runs FeatureCheckTest (real touches: tilt, twist, Satellite switch + Flyover, globe) inside the booted
emulator of emulator.yml and keeps its screenshots and logcat in capture/. Every command is bounded; a failure is recorded
and the remaining collection (pictures, logcat) still runs. Exit status = the instrumentation result.
"""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def run(text, timeout=240):
    r = subprocess.run(["timeout", "--kill-after=10s", f"{timeout}s", "bash", "-euo", "pipefail", "-c", text], capture_output=True)
    return r.returncode, r.stdout + r.stderr


def lag(cap):
    """CHECK=lag: LagTourTest drives the map; when it logs LAG_START, simpleperf (NDK app_profiler.py) records 60 s of
    the app's CPU with call graphs (task-clock: the emulator has no hardware counters). Symbols come from the unstripped
    libraries Gradle left in core-app/app/build/intermediates/cxx (matched by build id). Reports: per thread, the render
    thread's functions (self and inclusive), and the whole app."""
    ndk = Path(os.environ["ANDROID_HOME"]) / "ndk" / "28.2.13676358" / "simpleperf"
    _, libs = run("find core-app/app/build/intermediates -name libiosmapscore.so -exec file {} +")
    (cap / "native-libs.txt").write_bytes(libs)   # which copies exist and which keep their symbols
    run("adb logcat -c")
    with (cap / "logcat-live.txt").open("wb") as stream:
        live = subprocess.Popen(["adb", "logcat", "-v", "threadtime"], stdout=stream, stderr=subprocess.STDOUT)
        out = (cap / "instrument.txt").open("wb")
        inst = subprocess.Popen(["adb", "shell", "am instrument -w -e class com.iosmaps.core.LagTourTest "
                                 "com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner"], stdout=out, stderr=subprocess.STDOUT)
        try:
            code, marker = run("adb logcat -v brief -s coreci:I -e LAG_START -m 1", timeout=300)
            (cap / "lag-start.txt").write_bytes(marker)
            # --disable_adb_root: by default app_profiler restarts adbd as root, which kills the `am instrument` shell that
            # owns UiAutomation (run 50346744928: "adbd restarting as root" 0.56 s after LAG_START, then every touch failed).
            # The debug app is profiled through run-as, so root is not needed.
            code, prof = run(f"python3 {ndk}/app_profiler.py --disable_adb_root -p com.iosmaps.core "
                             f"-r '-e task-clock:u -f 1000 -g --duration 60' "
                             f"-lib core-app/app/build/intermediates/cxx -o {cap}/perf.data", timeout=600)
            (cap / "profiler.txt").write_bytes(prof)
            inst.wait(timeout=900)
        finally:
            if inst.poll() is None:
                inst.kill()
            out.close()
            live.terminate()
            live.wait(timeout=15)
    sp = f"{ndk}/bin/linux/x86_64/simpleperf report -i {cap}/perf.data --symfs binary_cache"
    for name, args in (("threads", "--sort comm -n"),
                       ("render-self", "--comms core-render --sort dso,symbol -n --percent-limit 0.3"),
                       ("render-inclusive", "--comms core-render --children --sort symbol --percent-limit 1"),
                       ("app", "--sort comm,symbol -n --percent-limit 0.5")):
        _, rep = run(f"{sp} {args}", timeout=300)
        (cap / f"report-{name}.txt").write_bytes(rep)
    _, dump = run("adb logcat -d -v threadtime", timeout=60)
    (cap / "logcat.txt").write_bytes(dump)
    text = (cap / "instrument.txt").read_bytes()
    return 1 if (code or b"OK (1 test)" not in text) else 0


def nav(cap):
    """CHECK=nav: NavCheckTest (live trip through the nav screen). Grants location + notifications, and a thread keeps the
    emulator GPS on the test app's demo origin (Mission St at 5th St, SF) with `adb emu geo fix` every second (fixes older
    than 10 s are dropped by the app). Screenshots f-NAV_<step>.png."""
    import threading
    for perm in ("ACCESS_FINE_LOCATION", "ACCESS_COARSE_LOCATION", "POST_NOTIFICATIONS"):
        run(f"adb shell pm grant com.iosmaps.core android.permission.{perm}")
    stop = threading.Event()
    def feed():
        while not stop.is_set():
            run("adb emu geo fix -122.4070 37.7826", timeout=10)
            stop.wait(1.0)
    feeder = threading.Thread(target=feed, daemon=True)
    feeder.start()
    run("adb logcat -G 32M")
    failed = True
    with (cap / "logcat-live.txt").open("wb") as stream:
        live = subprocess.Popen(["adb", "logcat", "-v", "threadtime"], stdout=stream, stderr=subprocess.STDOUT)
        try:
            code, out = run("adb shell am instrument -w -e class com.iosmaps.core.NavCheckTest "
                            "com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner", timeout=900)
            (cap / "instrument.txt").write_bytes(out)
            failed = code != 0 or b"FAILURES!!!" in out or b"OK (1 test)" not in out
            for step in ("MAP", "GUIDING", "FOLLOW", "OVERVIEW", "BACK_TO_FOLLOW", "STEP_LIST", "STEP_LIST_CLOSED", "TRAY_OPEN",
                         "VOICE_CONTROLS", "ENDED", "FAIL"):
                run(f"adb pull /sdcard/Download/f-NAV_{step}.png capture/f-NAV_{step}.png")
            code_xml, xml = run("adb exec-out run-as com.iosmaps.core cat files/f-FAIL.xml")
            if code_xml == 0 and xml.startswith(b"<?xml"):
                (cap / "f-FAIL.xml").write_bytes(xml)
        finally:
            stop.set()
            live.terminate()
            live.wait(timeout=15)
    _, dump = run("adb logcat -d -v threadtime", timeout=60)
    (cap / "logcat.txt").write_bytes(dump)
    return 1 if failed else 0


def bridge(cap):
    """CHECK=bridge: BridgeCheckTest (owner 2026-12-21): Queensboro Bridge at the owner's camera, real tap on the round 3D
    button, screenshots f-BRIDGE_<step>.png."""
    run("adb logcat -G 32M")
    failed = True
    with (cap / "logcat-live.txt").open("wb") as stream:
        live = subprocess.Popen(["adb", "logcat", "-v", "threadtime"], stdout=stream, stderr=subprocess.STDOUT)
        try:
            code, out = run("adb shell am instrument -w -e class com.iosmaps.core.BridgeCheckTest "
                            "com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner", timeout=900)
            (cap / "instrument.txt").write_bytes(out)
            failed = code != 0 or b"FAILURES!!!" in out or b"OK (1 test)" not in out
            for step in ("START", "FLAT", "SHIELDS_Z10", "SHIELDS_Z11", "SHIELDS_NYC_CITY", "POI_Z18", "FLAT2", "3D", "3D_TURNED", "3D_Z17", "TIMESSQ_3D", "VONDEL_3D", "REHOBOTH_3D", "RIVER", "TREES", "VILLAGE_TREES", "QB_3DBUTTON", "FAIL"):
                run(f"adb pull /sdcard/Download/f-BRIDGE_{step}.png capture/f-BRIDGE_{step}.png")
            code_xml, xml = run("adb exec-out run-as com.iosmaps.core cat files/f-FAIL.xml")
            if code_xml == 0 and xml.startswith(b"<?xml"):
                (cap / "f-FAIL.xml").write_bytes(xml)
        finally:
            live.terminate()
            live.wait(timeout=15)
    _, dump = run("adb logcat -d -v threadtime", timeout=60)
    (cap / "logcat.txt").write_bytes(dump)
    return 1 if failed else 0


def search(cap):
    """CHECK=search: SearchCheckTest (item 11, Apple search behind the search box): typed suggestions, results + pins,
    result tap -> place card, business suggestion -> lookup -> card. Screenshots f-SEARCH_<step>.png."""
    run("adb logcat -G 32M")
    failed = True
    with (cap / "logcat-live.txt").open("wb") as stream:
        live = subprocess.Popen(["adb", "logcat", "-v", "threadtime"], stdout=stream, stderr=subprocess.STDOUT)
        try:
            code, out = run("adb shell am instrument -w -e class com.iosmaps.core.SearchCheckTest "
                            "com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner", timeout=600)
            (cap / "instrument.txt").write_bytes(out)
            failed = code != 0 or b"FAILURES!!!" in out or b"OK (1 test)" not in out
            for step in ("SUGGEST", "RESULTS", "CARD", "LOOKUP", "FAIL"):
                run(f"adb pull /sdcard/Download/f-SEARCH_{step}.png capture/f-SEARCH_{step}.png")
            code_xml, xml = run("adb exec-out run-as com.iosmaps.core cat files/f-FAIL.xml")
            if code_xml == 0 and xml.startswith(b"<?xml"):
                (cap / "f-FAIL.xml").write_bytes(xml)
        finally:
            live.terminate()
            live.wait(timeout=15)
    _, dump = run("adb logcat -d -v threadtime", timeout=60)
    (cap / "logcat.txt").write_bytes(dump)
    return 1 if failed else 0


def record_zoom(cap):
    """Keep the live transition between the last satellite shot and the globe for road flash review."""
    code, marker = run("adb logcat -v brief -s coreci:I -e FEATURE_SATELLITE_FLYOVER_LATER -m 1", timeout=900)
    (cap / "zoom-start.txt").write_bytes(marker)
    if code:
        return False
    # Bound capture to the eight pinch gestures and settling frames, even if the tour fails.
    code, out = run("adb shell screenrecord --size 720x1560 --time-limit 90 /sdcard/Download/zoom.mp4", timeout=120)
    (cap / "zoom-record.txt").write_bytes(out)
    if code:
        return False
    code, out = run("adb pull /sdcard/Download/zoom.mp4 capture/zoom.mp4")
    (cap / "zoom-pull.txt").write_bytes(out)
    return code == 0 and (cap / "zoom.mp4").stat().st_size > 0


def main():
    cap = Path("capture")
    cap.mkdir(exist_ok=True)
    for apk in ("iosmaps-core-debug.apk", "iosmaps-core-test.apk"):
        code, out = run(f"adb install -r {apk}")
        (cap / f"install-{apk}.txt").write_bytes(out)
        if code:
            return code
    if os.environ.get("CHECK", "feature") == "lag":
        return lag(cap)
    if os.environ.get("CHECK", "feature") == "nav":
        return nav(cap)
    if os.environ.get("CHECK", "feature") == "bridge":
        return bridge(cap)
    if os.environ.get("CHECK", "feature") == "search":
        return search(cap)
    run("adb logcat -G 32M")
    failed = True
    with (cap / "logcat-live.txt").open("wb") as stream:
        live = subprocess.Popen(["adb", "logcat", "-v", "threadtime"], stdout=stream, stderr=subprocess.STDOUT)
        try:
            with ThreadPoolExecutor(max_workers=1) as recorder:
                video = recorder.submit(record_zoom, cap)
                code, out = run("adb shell am instrument -w -e class com.iosmaps.core.FeatureCheckTest "
                                "com.iosmaps.core.test/androidx.test.runner.AndroidJUnitRunner", timeout=1500)
                recorded = video.result()
            (cap / "instrument.txt").write_bytes(out)
            failed = not recorded or code != 0 or b"FAILURES!!!" in out or b"OK (1 test)" not in out
            for step in ("START", "TILT", "TWIST", "SATELLITE_FLYOVER", "SATELLITE_FLYOVER_LATER", "GLOBE", "GLOBE_LATER", "FAIL"):
                run(f"adb pull /sdcard/Download/f-{step}.png capture/f-{step}.png")
            code_xml, xml = run("adb exec-out run-as com.iosmaps.core cat files/f-FAIL.xml")   # window tree when the test failed
            if code_xml == 0 and xml.startswith(b"<?xml"):
                (cap / "f-FAIL.xml").write_bytes(xml)
        finally:
            live.terminate()
            live.wait(timeout=15)
    _, dump = run("adb logcat -d -v threadtime", timeout=60)
    (cap / "logcat.txt").write_bytes(dump)
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
