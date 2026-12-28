# SCRIPTLOOKUP_OK: the photo picker's tools/live_session.py (read in full this turn) without its mock server and pictures
"""Waits for one action at a time from a person who drives the emulator with the `emu` tool. It never taps by itself.
Every action is answered with a picture and the list of what is on the screen."""
import os, shlex, subprocess, sys, time, urllib.request

BOX = os.environ["LIVE_BOX"]
CH = os.environ.get("EMU_CHANNEL", "")   # the same name as in the emu tool, so two sessions never get each other's actions


def adb(*args, check=False):
    r = subprocess.run(["adb", *args], capture_output=True, text=True)
    if check and r.returncode:
        raise SystemExit(f"adb {args}: {r.stdout}{r.stderr}")
    return r.stdout


def upload(path, name):
    subprocess.run(["curl", "-sf", "-m", "30", "-o", "/dev/null", "-F", f"file=@{path};filename={name}", f"{BOX}/vol-upload/upload"])


def command():
    """The one pending action as (number, adb arguments)."""
    try:
        with urllib.request.urlopen(f"{BOX}/trackers/static/emucmd{CH}.txt?t={time.time()}", timeout=10) as r:
            number, _, rest = r.read().decode().strip().partition(" ")
            return int(number), shlex.split(rest)
    except (OSError, ValueError):
        return 0, []


def answer(number, text):
    adb("wait-for-device")
    time.sleep(1.5)
    with open("s.png", "wb") as image:
        image.write(subprocess.run(["adb", "exec-out", "screencap", "-p"], capture_output=True).stdout)
    for _ in range(4):
        adb("shell", "rm", "-f", "/sdcard/s.xml")  # a failed dump must never show the previous screen
        adb("shell", "uiautomator", "dump", "/sdcard/s.xml")
        xml = adb("exec-out", "cat", "/sdcard/s.xml")
        if "<node" in xml:
            break
        time.sleep(1)
    for name, body in (("s.xml", xml), ("s.txt", text)):
        with open(name, "w") as f:
            f.write(body)
    for ext in ("png", "xml", "txt"):  # txt last: it tells the other end that the answer is complete
        upload(f"s.{ext}", f"emulive{CH}-{number}.{ext}")


def main():
    last = command()[0]  # ignore anything left over from an earlier session
    adb("wait-for-device")
    for apk in sys.argv[1:]:
        adb("install", "-r", "-g", apk, check=True)
    print("READY, waiting for actions", flush=True)
    with open("ready.txt", "w") as f:
        f.write(f"baseline {last}\n")
    upload("ready.txt", f"emulive{CH}-ready.txt")
    heard = time.time()
    while time.time() - heard < 900:
        number, args = command()
        if number <= last:
            time.sleep(1)
            continue
        last, heard = number, time.time()
        print(f"{time.strftime('%T')} adb {' '.join(args)}", flush=True)
        if args == ["quit"]:
            answer(number, "bye")
            break
        try:
            done = subprocess.run(["adb", *args], capture_output=True, text=True, timeout=120)
            answer(number, (done.stdout + done.stderr)[-20000:])
        except subprocess.TimeoutExpired:
            answer(number, "adb did not finish in 120 s")


main()
