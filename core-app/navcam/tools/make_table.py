#!/usr/bin/env python3
"""make_table.py: Apple's nav camera table -> src/table.rs.  Usage: make_table.py scene-1152.styl <styl-decoder dir> out.rs
SCRIPTLOOKUP_OK: thin exporter on top of the existing stylesheet decoder.
Source: StyleSheet<ScenePropertyID> scene-1152.styl (public resource of the iOS map manifest). Property ids: VKNavCameraController(Style)
__updateSceneStyles 0x1b6a829a8. A style is picked by walking Apple's match graph (highest score wins); here every car style becomes one rule
(allowed values per attribute) and main() proves rules == graph on every attribute combination the app can produce."""
import sys, struct, itertools
sys.path.insert(0, sys.argv[2])
from stylbits import chapters, Bits
import stylfile as F
c = chapters(sys.argv[1]); h = F.decode_header(c[1]); ps = F.decode_property_sets(c[20], h); st = F.decode_styles(c[21], h, ps['psiBits']); S = st['styles']

def graph():   # decodeStyl<ScenePropertyID> 0x1b68abdb4: like stylfile.decode_matching_graph, plus the byte align after the chunk count
    b = Bits(c[30]); W = {k: b.bits_msb(5) + 1 for k in ('ec', 'cl', 'vc', 'nd')}; W['ch'] = b.uint(5) + 1; W['ck'] = b.uint(5) + 1; b.uint(W['ck'])
    def al():
        if b.pos & 7: b.pos = (b.pos | 7) + 1
    def at(): return b.uint(h['featureBits']) if b.bits_msb(1) else b.uint(h['clientBits']) + 0x10000
    al(); chains = []
    for _ in range(b.uint(W['ec'])):
        q = []
        for _ in range(b.uint(W['cl'])):
            a = at(); q.append((a, [b.uint(h['attrs'][a]) for _ in range(b.uint(W['vc']))]))
        chains.append(q)
    al(); n = b.uint(W['nd']); k = b.uint(W['nd']); al(); nodes = []
    for _ in range(k):
        b.uint(W['ck'])
        for _ in range(b.uint(W['nd'])):
            if b.bits_msb(1): nodes.append((b.uint(st['widths']['sc']), b.uint(W['ec'])))
            else:
                a = at(); u = b.uint(W['nd']) if b.bits_msb(1) else None
                nodes.append((a, u, {b.uint(h['attrs'][a]): b.uint(W['nd']) for _ in range(b.uint(W['ch']))}))
        al()
    assert len(nodes) == n and b.pos == len(c[30]) * 8
    return nodes, chains
N, CH = graph()

def match(a, i=0):   # StyleMatchingTreeNode::matchAttributes: child for the value vs the "undefined" child, better score wins
    n = N[i]
    if len(n) == 2: return (S[n[0]]['score'], n[0]) if all(k in a and a[k] in v for k, v in CH[n[1]]) else (-1, None)
    best = match(a, n[1]) if n[1] is not None else (-1, None)
    if a.get(n[0]) in n[2]: best = max(best, match(a, n[2][a[n[0]]]), key=lambda t: t[0])
    return best

FLOAT = {0x16, 0x18, 0x19, 0x26, 0x27, 0x2d, 0x35, 0x36, 0x38}
def raw(k, v):
    b = Bits(c[20]); b.pos = v[0]
    if v[2] == 3: return None
    if v[2] == 2: return b.bits_msb(1)
    d = b.uint(32) if v[1] == 64 else b.uint(v[1])
    if v[1] == 64: return struct.unpack('<2f', struct.pack('<2I', d, b.uint(32)))
    return struct.unpack('<f', struct.pack('<I', d))[0] if k in FLOAT else d
def props(p): return {k: raw(k, v) for k, v in ps['sets'][p].items() if 0x14 <= k <= 0x47}
def base(i):   # inherited styles in order, then own values (zoom ranges are handled by the app: pitch limits only)
    o = {}
    for p in S[i]['inherits']: o.update(base(p))
    o.update(props(S[i]['psi'])); return o
def conds(i):
    inh = [q for p in S[i]['inherits'] for q in conds(p)]; last = {q: n for n, q in enumerate(inh)}
    return [q for n, q in enumerate(inh) if last[q] == n] + [(i, j) for j in range(len(S[i]['conditional']))]
def values(i, a):
    o = base(i)
    for si, j in conds(i):
        q = S[si]['conditional'][j]
        if all(k in a and a[k] in v for k, v in q['conditions']): o.update(props(q['psi']))
    return o

# What the app can produce (lib.rs attributes()). Fixed ones first; everything else is the grid.
# 0x1003d (incident on screen) and 0x10089 stay UNSET like in plain guidance: any value of 0x1003d selects the incident camera.
FIX = {0x10010: 0, 0x10018: 1, 0x10028: 0, 0x10031: 0, 0x10034: 0, 0x10039: 0, 0x10040: 0, 0x10074: 1, 0x10038: 0, 0x10064: 0}
CLASSES = sorted(set([1,1,0,5,0,6,6,0,0,0,7,8,0,0,0,13,10,12,0,4,4,14,0,15,11,5,1,1,7,7,12,2,3,9]))
GRID = [(0x10051, (0, 1)), (0x1001d, (1, 2, 6)), (0x1001e, range(1, 9)), (0x10027, range(1, 9)), (0x10026, CLASSES), (1, (3, 6)), (0x15, (0, 1)), (0x1003b, (0, 1)), (0x10063, range(5)), (0x1002a, (0, 1)), (0x1006c, (0, 1))]
seen = {}; order = []; rows = []; memo = {}
for combo in itertools.product(*[v for _, v in GRID]):
    a = dict(FIX); a.update(zip([k for k, _ in GRID], combo))
    s = match(a)[1]; assert s is not None, a
    rows.append((combo, s))
styles = sorted({s for _, s in rows}); idx = {s: i for i, s in enumerate(styles)}
rules = []
for s in styles:
    ok = [q for q, t in rows if t == s]; rules.append([sum(1 << v for v in {q[i] for q in ok}) for i in range(len(GRID))])
prio = sorted(range(len(styles)), key=lambda i: -S[styles[i]]['score'])
bad = 0
for combo, s in rows:
    got = next(i for i in prio if all(rules[i][k] >> combo[k] & 1 for k in range(len(GRID)))); bad += styles[got] != s
# Conditions with a handful of cameras each stay out of the grid; the graph confirms them here. Lane change (0x10064 with the lane count
# 0x1006b): one camera per count whenever 3D and under way, whatever else holds. On foot / by bike: by nav state only. 2..5 grouped = 1.
LANES = [next(i for i, s in enumerate(S) if s['name'] == 'PINE-Camera-Bifurcation.Windshield-' + n) for n in ('High', 'VeryNear', 'Near', 'Medium')]
FOOT = [[match({**FIX, 0x10010: t, 0x1001d: q, 0x10051: 1})[1] for q in (1, 2, 6)] for t in (2, 3)]
INCIDENT = next(i for i, s in enumerate(S) if s['name'] == 'PINE-Camera-Incident.Default')
import random; random.seed(1)
for combo, s in random.sample(rows, 60000):
    a = {**FIX, **dict(zip([k for k, _ in GRID], combo))}; n = random.randint(1, 4)
    lane = match({**a, 0x10064: 1, 0x1006b: n})[1]
    assert (lane == LANES[n - 1]) if a[0x10051] and a[0x1001d] == 2 else lane not in LANES, a
    # A traffic alert on screen: 0x1003d set, 0x10089 = what Apple's cameraInput says (1..3 seen), whatever else holds.
    assert match({**a, 0x1003d: random.randint(0, 1), 0x10089: random.randint(0, 7)})[1] == INCIDENT, a
    t = random.randint(0, 1); assert match({**a, 0x10010: 2 + t})[1] == FOOT[t][(1, 2, 6).index(a[0x1001d])], a
    if a[0x1002a]: assert match({**a, 0x1002a: random.randint(2, 5)})[1] == s, a
print('combinations', len(rows), 'styles', len(styles), 'rule mismatches', bad)
if bad: sys.exit('rules do not reproduce the match graph')
def pitch(i, z):   # tilt at a zoom, before the conditions
    v = None
    for p in S[i]['inherits']: v = next((x for x in (pitch(p, z), v) if x is not None), None)
    for q in [S[i]['psi']] + [q for lo, hi, q in S[i]['zooms'] if lo / 8 <= z < hi / 8]: v = props(q).get(0x14, v)
    return v
def pitch_at(i, a, z):
    v = pitch(i, z)
    for si, j in conds(i):
        q = S[si]['conditional'][j]
        if all(k in a and a[k] in w for k, w in q['conditions']): v = props(q['psi']).get(0x14, v)
    return (v or 0) / 8
recs = []; out = []
def rec(s, a):
    o = values(s, a)
    g = lambda k, d=0: o.get(k, d); n1 = lambda k: g(k, 128) / 127.5 - 1; f = lambda x: repr(float(x)); puck = lambda k, d: '[%s, %s]' % tuple(f(round(x, 6)) for x in g(k, d))
    return ('Style { pitch: %s, pitch_far: %s, max_pitch: %s, tracking: %s, min_pitch: %s, heading: %d, heading_delta: %s, heading_min: %s, max_height: %s, min_height: %s, maneuvers: %d, max_maneuvers: %d, all_grouped: %s, max_distance: %s, after: %s, ignore_behind: %s, '
            'puck: %s, puck_min: %s, puck_max: %s, inset: [%s], inset_prop: [%s], dead_h: [%s, %s], dead_v: [%s, %s] }') % (
        f(pitch_at(s, a, 17)), f(pitch_at(s, a, 14)), f(g(0x28, 672) / 8), f(0 if g(0x17, 1) else g(0x16)), f(g(0x29) / 8), g(0x15), f(g(0x1b) / 8), f(g(0x37) / 8), f(g(0x18)), f(g(0x19)), min(g(0x1a, 1), g(0x2c, 1)), g(0x2c, 1), str(bool(g(0x2b))).lower(), f(g(0x2d)), f(g(0x38)), str(bool(g(0x34))).lower(),
        puck(0x20, (.5, 0)), puck(0x21, (0, 0)), puck(0x3f, (0, 0)), ', '.join(f(g(k)) for k in (0x24, 0x22, 0x25, 0x23)), ', '.join(f(round(n1(k), 6)) for k in (0x46, 0x44, 0x47, 0x45)),
        f(g(0x26)), f(g(0x27)), f(g(0x35)), f(g(0x36)))
def add(s, allow, extra):
    var = []
    for sin in range(5):
        for flat in (0, 1):
            r = rec(s, {**FIX, 0x10063: sin, 0x10067: flat, **extra})
            if r not in recs: recs.append(r)
            var.append(recs.index(r))
    out.append('    Rule { name: "%s", allow: [%s], style: %s },' % (S[s]['name'].replace('PINE-Camera-', ''), ', '.join(map(hex, allow)), var))
for i in prio: add(styles[i], rules[i], {0x10051: rules[i][0] >> 1 & 1})
first_lane = len(out)
for n, s in enumerate(LANES): add(s, [0] * len(GRID), {0x10051: 1, 0x10064: 1, 0x1006b: n + 1})
for t, l in enumerate(FOOT):
    for s in l: add(s, [0] * len(GRID), {0x10051: 1, 0x10010: 2 + t})
add(INCIDENT, [0] * len(GRID), {0x1003d: 1, 0x10089: 2})
open(sys.argv[3], 'w').write('// GENERATED by tools/make_table.py from Apple scene-1152.styl (sha1 12852d14...). Do not edit.\nuse crate::{Rule, Style};\n'
    '/// First of the 4 lane-change cameras (1..4 valid lanes); after them walking, then cycling: setting off, under way, arrived.\npub const FIRST_LANE: usize = %d;\n'
    '/// While a traffic alert shows.\npub const INCIDENT: usize = %d;\n'
    '/// Best score first. allow = bit mask of accepted values per attribute (order: lib.rs ATTR). style[sinuosity * 2 + flat stretch] -> STYLES.\n'
    'pub static RULES: [Rule; %d] = [\n%s\n];\npub static STYLES: [Style; %d] = [\n%s\n];\n' % (first_lane, len(out) - 1, len(out), '\n'.join(out), len(recs), '\n'.join('    ' + r + ',' for r in recs)))
print('rules', len(out), 'records', len(recs))
