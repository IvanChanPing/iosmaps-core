"""Capture real UI gestures and bounded Frida data from the published APK."""
import json
import subprocess
import threading
import re
import xml.etree.ElementTree as ET
from pathlib import Path

import frida

OUT = Path('capture')
OUT.mkdir(exist_ok=True)
PACKAGE = 'com.iosmaps.core'
events = OUT.joinpath('events.jsonl').open('w', buffering=1)
trace = OUT.joinpath('frida.jsonl').open('w', buffering=1)
ready = threading.Event()
failed = threading.Event()
presented = 0
observed_pushes = 0


def adb(*args):
    """Driver-only command boundary; 40s timeout surfaces device failures to CI."""
    return subprocess.check_output(['adb', *args], text=True, timeout=40)


def event(name):
    """Capture calls this before each gesture; preserve the device clock verbatim."""
    # Device wall clock aligns gestures with Frida Date.now and the video phase.
    events.write(json.dumps({'event': name, 'deviceTime': adb('shell', 'date', '+%s%3N').strip()}) + '\n')


def message(value, data):
    """Frida callback: stream original messages; errors invalidate trace acceptance."""
    global presented, observed_pushes
    trace.write(json.dumps(value) + '\n')
    if value['type'] == 'error':
        failed.set()
    if value['type'] == 'send':
        if value['payload'].get('event') == 'ready':
            ready.set()
        if value['payload'].get('event') == 'present':
            presented += 1
            observed_pushes += value['payload'].get('pushes', 0)


def tap_label(label, prefix=False, optional=False):
    """Use actual accessibility bounds for mode controls, never fixed UI positions.

    capture invokes this for real layer switches. Every dump is retained; missing
    required controls fail the scenario rather than fabricating a mode change.
    """
    adb('shell', 'uiautomator', 'dump', '/sdcard/flash-ui.xml')
    xml = adb('shell', 'cat', '/sdcard/flash-ui.xml')
    OUT.joinpath('ui-' + str(len(list(OUT.glob('ui-*.xml')))) + '.xml').write_text(xml)
    for node in ET.fromstring(xml).iter('node'):
        labels = [node.get('text', ''), node.get('content-desc', '')]
        if any(s.startswith(label) if prefix else s == label for s in labels):
            x1, y1, x2, y2 = map(int, re.findall(r'\d+', node.attrib['bounds']))
            adb('shell', 'input', 'tap', str((x1 + x2) // 2), str((y1 + y2) // 2))
            return True
    if not optional:
        raise RuntimeError('Required actual UI control missing: ' + label)
    return False


def capture(name):
    """Run real pans, supported camera links and menu taps; retain original video.

    Driver invokes baseline and observed phases. Recorder gets the entire
    gesture window, then SIGINT closes the MP4 before its bounded 20s join.
    Python/JS/YAML syntax checks cover setup; CI artifacts cover actual Android.
    """
    event(name + '-start')
    remote = '/sdcard/' + name + '.mp4'
    record = subprocess.Popen(['adb', 'shell', 'screenrecord', '--bit-rate', '12000000', '--time-limit', '180', remote])
    try:
        # Public Maps URL opens the same camera view for each phase. Pans enter
        # through Android input; zoom links exercise the app's public camera path.
        adb('shell', 'am', 'start', '-W', '-a', 'android.intent.action.VIEW', '-d',
            "'https://maps.apple.com/frame?center=40.75141843299743,-73.9874267578125&z=14.9&heading=20&pitch=0'",
            '-n', PACKAGE + '/.MainActivity')
        for step in range(2):
            event(name + '-pan-' + str(step))
            adb('shell', 'input', 'swipe', '480', '320', '180', '320', '1800')
            adb('shell', 'input', 'swipe', '180', '320', '480', '320', '1800')
            event(name + '-zoom-' + str(step))
            # Centre of the phone's logged source tile 15/9649/12315; cross
            # adjacent source families in both directions, using the same APK.
            for zoom in ('15.1', '15.9', '16.1', '16.9', '17.1', '16.1', '15.1', '14.9'):
                adb('shell', 'am', 'start', '-W', '-a', 'android.intent.action.VIEW', '-d',
                    "'https://maps.apple.com/frame?center=40.75141843299743,-73.9874267578125&z=" + zoom + "&heading=20&pitch=0'",
                    '-n', PACKAGE + '/.MainActivity')
                # Read the actual screen between requests; retain evidence while
                # Android processes this camera transition instead of sleeping.
                with OUT.joinpath(name + '-zoom-' + str(step) + '-' + zoom + '.png').open('wb') as f:
                    subprocess.run(['adb', 'exec-out', 'screencap', '-p'], stdout=f, check=True, timeout=30)
        # Actual build186 caption, from ui-1.xml and IosChrome.modeLabel().
        for mode in ('Public Transport', 'Explore'):
            event(name + '-layer-' + mode)
            tap_label('Map modes:', prefix=True)
            tap_label(mode)
            tap_label('Close', optional=True)
        with OUT.joinpath(name + '.png').open('wb') as f:
            subprocess.run(['adb', 'exec-out', 'screencap', '-p'], stdout=f, check=True, timeout=30)
    finally:
        # A time-limited recorder may already have finalized successfully.
        # Gate completion on the actual producer status, not pkill's existence
        # result. Always retain its file before propagating any scenario error.
        if record.poll() is None:
            stopped = subprocess.run(['adb', 'shell', 'pkill', '-2', 'screenrecord'], capture_output=True, text=True, timeout=40)
            events.write(json.dumps({'event': name + '-recorder-signal', 'result': stopped.returncode, 'stderr': stopped.stderr}) + '\n')
        try:
            result = record.wait(timeout=20)
        finally:
            adb('pull', remote, str(OUT / (name + '.mp4')))
        if result != 0 or OUT.joinpath(name + '.mp4').stat().st_size == 0:
            raise RuntimeError('Recorder failed; retained output for ' + name + ', status=' + str(result))
        event(name + '-end')


adb('shell', 'am', 'start', '-W', '-n', PACKAGE + '/.MainActivity')
capture('untraced')
device = frida.get_usb_device(timeout=20)
pid = int(adb('shell', 'pidof', PACKAGE).strip())
session = device.attach(pid)
script = session.create_script(Path('.github/scripts/layer_flash.js').read_text())
script.on('message', message)
try:
    script.load()
    if not ready.wait(20):
        raise RuntimeError('Frida observer did not acknowledge readiness')
    capture('traced')
finally:
    session.detach()
    trace.close()
    events.close()
if failed.is_set() or presented == 0 or observed_pushes == 0:
    raise RuntimeError('Missing usable Vulkan presentation trace; inspect retained Frida output')
print('Captured actual app gestures, videos and', presented, 'Vulkan presentations; no visual acceptance assertion.')
