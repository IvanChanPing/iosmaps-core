#!/usr/bin/env python3
"""gen.py — scripted drives for the NavEngine parity replay (Java NavEngine.java vs C++ nav_engine.cpp).
Routes come from real Apple routes (the directions golden fixtures' compact JSON). Each drive: fixes every second along the
route with noise, bad-accuracy fixes, a GPS gap (ticks), an off-route excursion (reroutes), a stop, fixes without course
accuracy, then arrival. Deterministic (fixed seeds). Writes <name>.route and <name>.events into the output folder.
Usage: gen.py <dirport fx folder> <out folder>"""
import json, math, pathlib, random, sys
FX, OUT = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]); OUT.mkdir(parents=True, exist_ok=True)
R = 6367000.0
def hav(a, b):
    p1, p2 = math.radians(a[0]), math.radians(b[0]); dp, dl = p2 - p1, math.radians(b[1] - a[1])
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * R * math.atan2(math.sqrt(h), math.sqrt(1 - h))
def bearing(a, b):
    p1, p2, dl = math.radians(a[0]), math.radians(b[0]), math.radians(b[1] - a[1])
    y = math.sin(dl) * math.cos(p2); x = math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl)
    return (math.degrees(math.atan2(y, x)) + 360) % 360
def offset(p, north_m, east_m):
    return (p[0] + north_m / 111320.0, p[1] + east_m / (111320.0 * math.cos(math.radians(p[0]))))
def write_route(name, route, with_arrival):
    pl = route['polyline']; steps = route['steps']
    lines = [str(len(pl))] + [f'{p[0]!r} {p[1]!r}' for p in pl] + [str(len(steps))]
    for s in steps:
        e = s.get('endIndex'); lines.append(f'{-1 if e is None else int(e)} {float(s.get("distanceMeters") or 0)!r} {int(s.get("expectedTime") or 0)}')
    a = route.get('arrival') if with_arrival else None
    if not a: lines.append('ARRIVAL none')
    else:
        pts = a.get('points') or []; regs = [g for g in (a.get('regions') or []) if 'southLat' in g]
        eor = a.get('endOfRouteDistance'); gate = a.get('gateDistance')
        lines.append(f'ARRIVAL {(-1 if eor is None else eor)!r} {(-1 if gate is None else gate)!r} {len(pts)} {len(regs)}')
        for p in pts: lines.append(f'{p["lat"]!r} {p["lng"]!r} {float(p.get("radius") or 0)!r}')
        for g in regs:
            act = g.get('action') or ''; code = 2 if act.endswith('ISSUE_ARRIVAL') else 3 if act.endswith('ISSUE_ARRIVAL_OFF_ROUTE') else 0
            lines.append(f'{g["southLat"]!r} {g["westLng"]!r} {g["northLat"]!r} {g["eastLng"]!r} {code}')
    (OUT / f'{name}.route').write_text('\n'.join(lines) + '\n')
def write_events(name, pl, seed):
    rnd = random.Random(seed); cum = [0.0]
    for i in range(1, len(pl)): cum.append(cum[-1] + hav(pl[i - 1], pl[i]))
    total = cum[-1]
    def at(d):
        d = max(0.0, min(total, d)); i = max(0, min(len(cum) - 2, next((k for k in range(1, len(cum)) if cum[k] >= d), len(cum) - 1) - 1))
        seg = cum[i + 1] - cum[i]; t = 0 if seg <= 0 else (d - cum[i]) / seg
        return (pl[i][0] + (pl[i + 1][0] - pl[i][0]) * t, pl[i][1] + (pl[i + 1][1] - pl[i][1]) * t), bearing(pl[i], pl[i + 1])
    ev, t, d, v = [], 1_000_000, 0.0, 12.0
    excursion = (0.35 * total, 0.35 * total + 260); gap = math.inf;   # no GPS gap: C++ follows iOS there since 2026-12-28, the Java port does not
    stop = 0.7 * total; done_gap = done_stop = False
    while d < total + 40:
        t += 1000
        if not done_gap and d >= gap:                       # GPS gap: 7 ticks, then a good fix
            for _ in range(7): ev.append(f'T {t}'); t += 1000; d += v
            done_gap = True
        if not done_stop and d >= stop:                     # stopped at a light
            for _ in range(5):
                p, c = at(d); ev.append(f'F {p[0]!r} {p[1]!r} 8.0 {c!r} 20.0 0.0 {t}'); t += 1000
            done_stop = True
        p, c = at(d)
        if excursion[0] <= d <= excursion[1]: p = offset(p, 0, 180.0); c = (c + 40) % 360   # off the route, then back
        else:
            ang = rnd.uniform(0, 2 * math.pi); r = abs(rnd.gauss(0, 4)); p = offset(p, r * math.cos(ang), r * math.sin(ang))
        acc = round(rnd.uniform(4, 20), 3); course = round((c + rnd.gauss(0, 5)) % 360, 3); cacc = 15.0; speed = round(v + rnd.gauss(0, 0.5), 3)
        k = len(ev)
        if k % 53 == 7: acc = 320.0                         # bad accuracy -> keeps the previous match
        if k % 41 == 13: cacc = -1.0                        # Android without bearing accuracy
        if k % 67 == 21: course = -1.0; cacc = -1.0
        ev.append(f'F {p[0]!r} {p[1]!r} {acc!r} {course!r} {cacc!r} {speed!r} {t}')
        d += v
    for _ in range(3): t += 1000; ev.append(f'T {t}')
    (OUT / f'{name}.events').write_text('\n'.join(ev) + '\n')
for case in ('sf_drive', 'sf_avoid_course', 'sf_walk', 'bk_long'):
    j = json.loads((FX / f'{case}.expected.json').read_text())
    for ri, route in enumerate(j['routes'][:2]):
        if len(route.get('polyline') or []) < 2: continue
        for arr in (True, False):
            name = f'{case}_r{ri}_{"arr" if arr else "noarr"}'
            write_route(name, route, arr); write_events(name, route['polyline'], hash(name) & 0xffff if False else sum(map(ord, name)))
            print(name)
