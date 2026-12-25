"""Capture real UI gestures and bounded Frida data from a retained build186 APK."""
import json
import os
import subprocess
import threading
import re
import xml.etree.ElementTree as ET
from pathlib import Path

import frida
import uiautomator2 as u2

OUT = Path('capture')
OUT.mkdir(exist_ok=True)
PACKAGE = 'com.iosmaps.core'
events = OUT.joinpath('events.jsonl').open('w', buffering=1)
trace = OUT.joinpath('frida.jsonl').open('w', buffering=1)
ready = threading.Event()
failed = threading.Event()
presented = 0
observed_pushes = 0
ui = u2.connect()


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


def tap_label(label, prefix=False, optional=False, dismiss=False, dialog_title=None, hold=False):
    """Use actual accessibility bounds for mode controls, never fixed UI positions.

    capture invokes this for real layer switches. Every dump is retained; missing
    required controls fail the scenario rather than fabricating a mode change.
    dismiss uses Android Back only after the actual update title is found;
    UpdateDialog documents Back as dismissing the offer without installing it.
    dialog_title gates the system Close app action on the observed launcher
    title, Android package and aerr_close ID; target-app ANRs remain failures.
    Required selectors use UiAutomator's condition wait, matching GestureTest's
    30s lookup window; retain the resulting XML even when the lookup expires.
    hold uses the existing diagnostic build's real profiling gesture; its log
    acknowledgement is checked by capture, rather than assuming it executed.
    """
    # Keep one UiAutomation connection while the animated map is active. The
    # shell dump command can return without a file after its idle-state wait.
    if not optional:
        value = json.dumps(label)
        predicate = ('starts-with(@text, ' + value + ') or starts-with(@content-desc, ' + value + ')'
                     if prefix else '@text=' + value + ' or @content-desc=' + value)
        ui.xpath('//*[' + predicate + ']').wait(timeout=30)
    xml = ui.dump_hierarchy()
    OUT.joinpath('ui-' + str(len(list(OUT.glob('ui-*.xml')))) + '.xml').write_text(xml)
    tree = ET.fromstring(xml)
    if tree.find('node') is None:
        raise RuntimeError('UI automation returned an empty hierarchy; XML retained')
    if dialog_title and not any(node.get('package') == 'android' and node.get('text') == dialog_title
                                for node in tree.iter('node')):
        return False
    for node in tree.iter('node'):
        if dialog_title and (node.get('package') != 'android' or node.get('resource-id') != 'android:id/aerr_close'):
            continue
        labels = [node.get('text', ''), node.get('content-desc', '')]
        if any(s.startswith(label) if prefix else s == label for s in labels):
            if dismiss:
                adb('shell', 'input', 'keyevent', 'KEYCODE_BACK')
                event('dismiss-update-offer')
                return True
            x1, y1, x2, y2 = map(int, re.findall(r'\d+', node.attrib['bounds']))
            if hold:
                ui.long_click((x1 + x2) // 2, (y1 + y2) // 2, duration=1)
            else:
                ui.click((x1 + x2) // 2, (y1 + y2) // 2)
            if dialog_title:
                event('dismiss-launcher-anr')
            return True
    if not optional:
        raise RuntimeError('Required actual UI control missing: ' + label)
    return False


def capture(name):
    """Run real pans, supported camera links and menu taps; retain original video.

    Driver invokes Frida-attached and detached phases; optional system profiling
    may span both. Recorder gets the entire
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
            "'https://maps.apple.com/frame?center=40.773,-73.970&z=15.1&heading=16&pitch=0'",
            '-n', PACKAGE + '/.MainActivity')
        # Match the four phone recordings: low-zoom polygon fills, high-zoom
        # street detail, and raised buildings. Public URL zoom is native + 1.
        cases = (
            ('park', '40.773,-73.970', '0', ('15.1', '14.9', '14.1', '13.9', '14.9', '15.1')),
            ('roads', '40.75974059207392,-73.9764404296875', '0', ('20.9', '21.5', '20.5', '19.9', '21.1', '20.5')),
            ('buildings', '40.75974059207392,-73.9764404296875', '39', ('17.5', '17.1', '16.5', '16.1', '17.1', '17.5')),
        )
        for step, centre, pitch, zooms in cases:
            tap_label('Close app', optional=True, dialog_title="Pixel Launcher isn't responding")
            tap_label('Build ', prefix=True, optional=True, dismiss=True)
            if step == 'buildings':
                tap_label('3D mode')
                if name == 'traced' and os.environ.get('FLASH_PROFILE') == '1':
                    # The 2D label acknowledges the installed map-ready callback.
                    # Two real holds restore logging on and start AppTrace through
                    # ReaActivity's supported UI action. Profiling can continue
                    # into the later phase after the Frida observer is detached.
                    tap_label('2D mode', hold=True)
                    tap_label('2D mode', hold=True)
                    logs = adb('shell', 'logcat', '-d', '-s', 'DiagLog:I', '*:S')
                    ack = [line for line in logs.splitlines() if 'logging ON (3D hold)' in line]
                    OUT.joinpath('profile-ui.txt').write_text('\n'.join(ack))
                    if not ack:
                        raise RuntimeError('Profiling UI action did not acknowledge logging on')
                    event('profiling-ui-on')
            event(name + '-pan-' + step)
            adb('shell', 'input', 'swipe', '480', '320', '180', '320', '1800')
            adb('shell', 'input', 'swipe', '180', '320', '480', '320', '1800')
            event(name + '-zoom-' + step)
            for zoom in zooms:
                adb('shell', 'am', 'start', '-W', '-a', 'android.intent.action.VIEW', '-d',
                    "'https://maps.apple.com/frame?center=" + centre + '&z=' + zoom + '&heading=16&pitch=' + pitch + "'",
                    '-n', PACKAGE + '/.MainActivity')
                # Read the actual screen between requests; retain evidence while
                # Android processes this camera transition instead of sleeping.
                with OUT.joinpath(name + '-zoom-' + step + '-' + zoom + '.png').open('wb') as f:
                    subprocess.run(['adb', 'exec-out', 'screencap', '-p'], stdout=f, check=True, timeout=30)
        tap_label('2D mode')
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
if os.environ.get('FLASH_GPU') == '1':
    # Use the upstream GPU recorder alone, with the original gestures unchanged.
    # Runtime-trigger disable closes its file at the next presentation boundary;
    # the final pan requests that boundary after the original scenario finishes.
    # This workflow-only branch accepts a completed file only after the upstream
    # close acknowledgement; syntax checks do not establish replay correctness.
    gpu_close_timeout_seconds = 40  # same device-response budget as adb(), allowing a slow final frame
    try:
        try:
            capture('gpu')
        finally:
            try:
                event('gpu-stop-request')
                adb('shell', 'setprop', 'debug.gfxrecon.capture_android_trigger', 'false')
                adb('shell', 'input', 'swipe', '480', '320', '180', '320', '1800')
                # Stream the actual producer acknowledgement instead of assuming
                # the animation/input command means the render thread has ended.
                closed = subprocess.run(
                    ['bash', '-c', 'timeout "$1" adb logcat -s gfxrecon:I "*:S" | '
                     'grep -m1 -F "Finished recording graphics API capture"',
                     'gpu-close', str(gpu_close_timeout_seconds)],
                    capture_output=True, text=True, timeout=gpu_close_timeout_seconds + 5)
                OUT.joinpath('gfxrecon-close.txt').write_text(closed.stdout + closed.stderr)
                closed.check_returncode()
            finally:
                files = adb('shell', 'find', '/data/user/0/' + PACKAGE, '-maxdepth', '1',
                            '-name', 'layer-flash*.gfxr').splitlines()
                for remote in files:
                    adb('pull', remote, str(OUT / Path(remote).name))
                logs = adb('shell', 'logcat', '-d', '-s', 'gfxrecon:I', '*:S')
                OUT.joinpath('gfxrecon.txt').write_text(logs)
                if not files or any(OUT.joinpath(Path(remote).name).stat().st_size == 0 for remote in files):
                    raise RuntimeError('No nonempty GPU capture; retained available diagnostics')
                if 'Finished recording graphics API capture' not in logs:
                    raise RuntimeError('GPU capture close not acknowledged; retained partial output')
    finally:
        trace.close()
        events.close()
    print('Retained upstream GPU capture and original UI gestures; replay validation still required.')
    raise SystemExit(0)
device = frida.get_usb_device(timeout=20)
pid = int(adb('shell', 'pidof', PACKAGE).strip())
session = device.attach(pid)
script = session.create_script(Path('.github/scripts/layer_flash.js').read_text())
script.on('message', message)
try:
    # Trace the original trigger first: a cold-start ANR in the control phase
    # previously stopped execution before attachment. Both phases remain required;
    # their explicit names/timestamps distinguish observed-first from control-last.
    try:
        script.load()
        if not ready.wait(20):
            raise RuntimeError('Frida observer did not acknowledge readiness')
        capture('traced')
    finally:
        session.detach()
        trace.close()
    capture('untraced')
finally:
    events.close()
if failed.is_set() or presented == 0 or observed_pushes == 0:
    raise RuntimeError('Missing usable Vulkan presentation trace; inspect retained Frida output')
print('Captured actual app gestures, videos and', presented, 'Vulkan presentations; no visual acceptance assertion.')
