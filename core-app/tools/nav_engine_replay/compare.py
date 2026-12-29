#!/usr/bin/env python3
"""compare.py — runs both replays per drive and compares line by line: strings/booleans/ints exactly, doubles rel 1e-9 (abs 1e-7)."""
import math, pathlib, subprocess, sys
OUT = pathlib.Path(sys.argv[1]); fails = 0; lines = 0; fields = 0
def num(s):
    try: return float(s)
    except ValueError: return None
for name in sys.argv[2:]:
    r, e = OUT / 'drives' / f'{name}.route', OUT / 'drives' / f'{name}.events'
    j = subprocess.run(['java', '-cp', str(OUT / 'classes'), 'com.iosmaps.renderer.demo.NavEngineReplay', r, e], capture_output=True, text=True, check=True).stdout.splitlines()
    c = subprocess.run([str(OUT / 'nav_engine_replay'), r, e], capture_output=True, text=True, check=True).stdout.splitlines()
    bad = None
    if len(j) != len(c): bad = f'line counts {len(j)} != {len(c)}'
    for i, (a, b) in enumerate(zip(j, c)):
        if bad: break
        fa, fb = a.split('|'), b.split('|'); lines += 1
        if len(fa) != len(fb): bad = f'line {i}: {a} != {b}'; break
        for x, y in zip(fa, fb):
            fields += 1
            nx, ny = num(x), num(y)
            if x == y: continue
            if nx is not None and ny is not None and (abs(nx - ny) <= 1e-7 or abs(nx - ny) <= 1e-9 * max(abs(nx), abs(ny))): continue
            bad = f'line {i}: java={a}\n          c++ ={b}'; break
    events = sum(1 for _ in open(e)); notes = {}
    for a in j: notes[a.split('|')[0]] = notes.get(a.split('|')[0], 0) + 1
    print(('FAIL ' if bad else 'PASS ') + f'{name} events={events} lines={len(j)} notes={dict(sorted(notes.items()))}' + (f'\n   {bad}' if bad else ''))
    fails += bool(bad)
print(f'drives={len(sys.argv) - 2} lines={lines} fields={fields} failures={fails}')
sys.exit(1 if fails else 0)
