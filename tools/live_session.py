# SCRIPTLOOKUP_OK: same adb, upload and polling calls as tools/live_session.py of the other live sessions
"""Puts made-up photos on an emulator, installs one app, then waits for one action at a time from a person. It never taps by itself.

Other end: the `emu` tool with EMU_CHANNEL=-pb. Every action is answered with a picture and the list of what is on the screen.
"""
import colorsys, html, os, shlex, subprocess, sys, time, urllib.request

CH = "-pb"
PKG = open("pkg.txt").read().strip()
BOX = os.environ["LIVE_BOX"]


def adb(*args):
    return subprocess.run(["adb", *args], capture_output=True, text=True, errors="replace").stdout


def upload(path, name):
    subprocess.run(["curl", "-sf", "-m", "30", "-F", f"file=@{path};filename={name}", f"{BOX}/vol-upload/upload"], stdout=subprocess.DEVNULL)


def command():
    """The one pending action as (number, adb arguments)."""
    try:
        with urllib.request.urlopen(f"{BOX}/trackers/static/emucmd{CH}.txt?t={time.time()}", timeout=10) as r:
            number, _, rest = r.read().decode().strip().partition(" ")
            return int(number), shlex.split(rest)
    except (OSError, ValueError):
        return 0, []


def photos():
    """60 numbered pictures over 14 months in six albums, portrait, landscape and square, and two short videos."""
    from PIL import Image, ImageDraw
    albums = ["DCIM/Camera", "DCIM/Camera", "Pictures/Trips", "Pictures/Screenshots", "Pictures/Food", "Download", "Pictures/A very long album name for the test"]
    now = time.time()
    for folder in set(albums):
        adb("shell", f"mkdir -p '/sdcard/{folder}'")
    for n in range(60):
        size = [(1200, 1600), (1600, 1200), (1200, 1200)][n % 3]
        color = tuple(int(255 * c) for c in colorsys.hsv_to_rgb(n * 0.37 % 1, 0.55, 0.75))
        image = Image.new("RGB", size, color)
        draw = ImageDraw.Draw(image)
        draw.ellipse((200, 200, 900, 900), fill=tuple(c // 2 for c in color))
        draw.text((300, 350), str(n + 1), fill="white", font_size=400)
        when = time.localtime(now - (n * 3600 if n < 12 else (n - 11) * 9 * 86400))
        exif = Image.Exif()
        exif[306] = time.strftime("%Y:%m:%d %H:%M:%S", when)
        exif.get_ifd(0x8769)[36867] = exif[306]
        name = time.strftime("IMG_%Y%m%d_%H%M%S.jpg", when)
        image.save(name, "JPEG", exif=exif)
        adb("push", name, f"/sdcard/{albums[n % len(albums)]}/{name}")
    for n in (1, 2):
        adb("push", f"tools/VID_{n}.mp4", f"/sdcard/DCIM/Camera/VID_{n}.mp4")
    adb("shell", "content call --uri content://media --method scan_volume --arg external_primary")


def answer(number, text):
    adb("wait-for-device")
    time.sleep(1.5)
    with open("s.png", "wb") as image:
        image.write(subprocess.run(["adb", "exec-out", "screencap", "-p"], capture_output=True).stdout)
    adb("shell", "rm", "-f", "/sdcard/s.xml")  # a failed dump must never show the previous screen
    adb("shell", "uiautomator", "dump", "/sdcard/s.xml")
    xml = adb("exec-out", "cat", "/sdcard/s.xml")
    crash = adb("logcat", "-d", "-b", "crash").strip()
    if crash:
        text += "\nCRASH LOG:\n" + crash[-6000:]
    for name, body in (("s.xml", xml), ("s.txt", text)):
        with open(name, "w") as f:
            f.write(body)
    for ext in ("png", "xml", "txt"):  # txt last: it tells the other end that the answer is complete
        upload(f"s.{ext}", f"emulive{CH}-{number}.{ext}")


def main():
    last = command()[0]  # ignore anything left over from an earlier session
    adb("wait-for-device")
    for _ in range(120):  # shared storage takes files some seconds after "boot completed"
        if "ok" in adb("shell", "mkdir -p /sdcard/Pictures && touch /sdcard/Pictures/r.tmp && rm /sdcard/Pictures/r.tmp && echo ok"):
            break
        time.sleep(1)
    photos()
    for _ in range(60):
        if "Success" in adb("install", "-r", sys.argv[1]):
            break
        time.sleep(2)
    else:
        raise SystemExit("the app could not be installed")
    adb("logcat", "-c")
    print("READY, waiting for actions", flush=True)
    with open("ready.txt", "w") as f:
        f.write(f"baseline {last}\n")
    upload("ready.txt", f"emulive{CH}-ready.txt")
    heard = time.time()
    while time.time() - heard < 3600:  # stays while somebody works; an hour of silence ends it
        number, args = command()
        if number <= last:
            time.sleep(1)
            continue
        last, heard = number, time.time()
        print(f"{time.strftime('%T')} action {number}", flush=True)
        if args == ["quit"]:
            answer(number, "bye")
            break
        if args[:1] == ["app"]:  # `emu adb app NAME`: a new version of the app from the box, without starting the emulator again
            try:
                urllib.request.urlretrieve(f"{BOX}/trackers/static/{args[1]}.apk", "new.apk")
                said = subprocess.run(["adb", "install", "-r", "-d", "new.apk"], capture_output=True, text=True, errors="replace", timeout=120)
                adb("shell", "monkey", "-p", PKG, "-c", "android.intent.category.LAUNCHER", "1")  # only opens the app
                answer(number, "new app: " + (said.stdout + said.stderr).strip()[-600:])
            except Exception as why:
                answer(number, f"new app NOT installed: {why}")
            continue
        done = subprocess.run(["adb", *args], capture_output=True, text=True, errors="replace", timeout=120)
        answer(number, (done.stdout + done.stderr)[-20000:])


main()
