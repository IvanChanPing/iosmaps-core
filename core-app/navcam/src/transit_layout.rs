//! transit_layout: puts the lines of a transit tile side by side the way iOS does (owner item 9). Input: the tile read by transit.rs and the
//! look of every line at one whole zoom (from the stylesheet). Output: strips of points, each point with a sideways offset in screen points.
//!
//! Rules from VectorKit 24B156: slots and merging md::TransitTileData::updateLineStyles 0x1b6ff56ac; joints createFeatures 0x1b6fea4c4 and
//! TransitJunction::calculateOffsetForLineSegment 0x1b71a22c0; strips TransitLineSegment::addRibbons 0x1b71eeb74, RibbonSection::computeMesh
//! 0x1b6ffe980, writeVertex 0x1b7448528. A positive offset is to the right of the drawing direction (y up).
//!
//! OURS: ends are joined when they are at the same point and share a line (iOS: ids further on in the tile; the same joints on all z13-z15
//! sample tiles, 1833 of 1853 at z10). Tile edges always end along the edge (iOS only when the neighbour's lines differ). Not here: selected
//! lines, merging by line number (unused in every sample tile).
//!
//! Station dots: md::TransitConnectedNode (constructor 0x1b7248418, createDots 0x1b7248a08, updateExternalIcon 0x1b7249f18).
use crate::traffic_join::Range;
use crate::transit::Network;
use std::collections::HashMap;

/// How a line looks at one zoom, in screen points. `width` 0 = hidden. `merge_colour`: lines of one system and colour become one;
/// `merge_over`: more lines of one system than this become one. `selected`: not 0 = this line is the one shown of those it is joined with.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Look { pub width: f32, pub gap: f32, pub outline: f32, pub group: u32, pub merge_colour: u32, pub merge_over: u32, pub selected: u32 }

/// One stretch to draw: line number, its points, and the direction of the cut at both ends (0, 0 = square). `ends` points left, up to 4 long.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Strip { pub line: u32, pub points: Range, pub ends: [f32; 4] }

/// A dot on a line where a train stops, or (`white`) the one mark of an interchange. It stands `offset` screen points along `dir` (y up) from
/// its station; a white mark is stretched by `length` points along `dir`. `line` gives the colour.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Mark { pub station: u32, pub white: u32, pub line: u32, pub dir: [f32; 2], pub offset: f32, pub length: f32 }

/// A line on a track piece and its place beside the track, for the badges: piece by piece, from left to right.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Place { pub piece: u32, pub line: u32, pub offset: f32 }

/// `xy` tile units, `offset` screen points, one per point.
#[derive(Default)]
pub struct Layout { pub xy: Vec<f32>, pub offset: Vec<f32>, pub list: Vec<Strip>, pub marks: Vec<Mark>, pub places: Vec<Place> }

type V = [f32; 2];
fn sub(a: V, b: V) -> V { [a[0] - b[0], a[1] - b[1]] }
fn dot(a: V, b: V) -> f32 { a[0] * b[0] + a[1] * b[1] }
fn neg(a: V) -> V { [-a[0], -a[1]] }
fn unit(a: V) -> Option<V> { let l = a[0].hypot(a[1]); (l > 0.0 && l.is_finite()).then(|| [a[0] / l, a[1] / l]) }
fn mix(a: V, b: V, f: f32) -> V { [a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f] }

const SQUARE: f32 = 0.087155744;   // cos 85 degrees
const APART: f32 = 0.01;           // tile units

/// A place in the bundle: the line that is shown, everything merged into it, its middle in points.
struct Slot { line: u32, offset: f32 }
struct Piece { sections: Vec<Vec<V>>, length: f32, slots: Vec<Slot>, slot_of: HashMap<u32, usize>, dir: [Option<V>; 2], ends: [V; 2] }
#[derive(Clone, Copy, PartialEq)]
struct End { piece: usize, last: bool }

fn sections(net: &Network, r: Range) -> Vec<Vec<V>> {
    let list = net.sections.get(r.first as usize..(r.first as usize).saturating_add(r.count as usize)).unwrap_or(&[]);
    list.iter().filter_map(|s| {
        let xy = net.xy.get(2 * s.first as usize..2 * (s.first as usize).checked_add(s.count as usize)?)?;
        let mut p: Vec<V> = xy.chunks_exact(2).map(|c| [c[0], c[1]]).collect();
        p.dedup();
        (p.len() > 1 && p.iter().flatten().all(|v| v.is_finite())).then_some(p)
    }).collect()
}

/// Which lines of a track piece are shown, and where they sit side by side.
fn slots(net: &Network, lines: &[u32], looks: &[Look]) -> (Vec<Slot>, HashMap<u32, usize>) {
    let shown: Vec<u32> = lines.iter().copied().filter(|l| looks.get(*l as usize).is_some_and(|k| k.width > 0.0)).collect();
    let look = |l: u32| looks[l as usize];
    let key = |l: u32| { let n = &net.lines[l as usize]; (n.system, n.rgb) };
    // The line each one is merged into: first by colour, then the ones left by system when there are many.
    let mut into: HashMap<u32, u32> = shown.iter().map(|l| (*l, *l)).collect();
    let mut first = HashMap::new();
    let pick = |f: &mut u32, l: u32| if look(l).selected != 0 && look(*f).selected == 0 { *f = l };   // a selected line is the one shown (iOS: line +0x58)
    let same: Vec<u32> = shown.iter().copied().filter(|l| look(*l).merge_colour != 0).collect();
    for l in &same { pick(first.entry(key(*l)).or_insert(*l), *l); }
    for l in &same { into.insert(*l, first[&key(*l)]); }
    let mut systems: HashMap<u32, Vec<u32>> = HashMap::new();
    for l in shown.iter().filter(|l| into[l] == **l) { systems.entry(key(*l).0).or_default().push(*l); }
    for v in systems.values() {
        if v.len() > look(v[0]).merge_over as usize { let mut f = v[0]; for l in v { pick(&mut f, *l); } for l in v { into.insert(*l, f); } }
    }
    let root = |l: u32| into[&into[&l]];

    let mut out: Vec<Slot> = Vec::new();
    let mut slot_of = HashMap::new();
    let (mut end, mut spare, mut before) = (0.0f32, 0.0f32, Look::default());   // spare: room the line before wants on its right
    for l in &shown {
        let r = root(*l);
        let i = out.iter().position(|s| s.line == r).unwrap_or_else(|| {
            let k = look(r);
            if !out.is_empty() {
                let mut gap = k.gap;
                if k.group != before.group { spare = spare.max(before.outline); gap = gap.max(k.outline); }
                end += gap.max(spare);
            }
            out.push(Slot { line: r, offset: end + k.width / 2.0 });
            end += k.width;
            (spare, before) = (k.gap, k);
            out.len() - 1
        });
        slot_of.insert(*l, i);
    }
    for s in &mut out { s.offset -= end / 2.0; }
    (out, slot_of)
}

/// Ends that belong together. Pieces with both ends in one place are left out, as in iOS.
fn joints(net: &Network, pieces: &[Piece]) -> Vec<Vec<End>> {
    let mut at: HashMap<[u32; 2], Vec<End>> = HashMap::new();
    let mut order = Vec::new();
    for (i, p) in pieces.iter().enumerate() {
        if p.sections.is_empty() { continue; }
        for last in [false, true] {
            let k = p.ends[last as usize].map(|v| (v + 0.0).to_bits());
            at.entry(k).or_insert_with(|| { order.push(k); Vec::new() }).push(End { piece: i, last });
        }
    }
    let shares = |a: End, b: End| net.links[a.piece].lines.iter().any(|l| net.links[b.piece].lines.contains(l));
    let mut out = Vec::new();
    for k in order {
        let mut left = at.remove(&k).unwrap_or_default();
        while let Some(e) = left.first().copied() {
            left.remove(0);
            let mut group = vec![e];
            let mut i = 0;
            while i < group.len() { let e = group[i]; let (yes, no) = left.iter().partition(|o| shares(e, **o)); left = no; group.extend::<Vec<End>>(yes); i += 1; }
            let loops: Vec<usize> = group.iter().filter(|e| !e.last && group.contains(&End { piece: e.piece, last: true })).map(|e| e.piece).collect();
            group.retain(|e| !loops.contains(&e.piece));
            group.sort_by_key(|e| (!e.last, e.piece));   // iOS looks at arriving pieces first
            if !group.is_empty() { out.push(group); }
        }
    }
    out
}

/// Direction through a joint from piece a to piece b: (into the joint, out of it), and whether b's own drawing direction is the opposite.
fn through(pieces: &[Piece], a: End, b: End) -> Option<(V, V, bool)> {
    let (da, db) = (pieces[a.piece].dir[a.last as usize]?, pieces[b.piece].dir[b.last as usize]?);
    let same = a.last == b.last;
    Some(if a.last { (da, if same { neg(db) } else { db }, same) } else { (if same { neg(db) } else { db }, da, same) })
}

/// The piece that sets the order at a joint: one that carries all lines of the others, else the one with most; among those the straightest.
fn base(pieces: &[Piece], joint: &[End]) -> End {
    let shows = |a: &Piece, line: u32| a.slot_of.get(&line).is_some_and(|s| a.slots[*s].line == line);
    let covers = |a: End| joint.iter().all(|b| b.piece == a.piece || { let (p, q) = (&pieces[a.piece], &pieces[b.piece]);
        q.slots.len() <= p.slots.len() && q.slots.iter().all(|s| shows(p, s.line)) });
    let all: Vec<End> = joint.iter().copied().filter(|e| covers(*e)).collect();
    let mut best = joint[0];
    if let Some(e) = all.last() { best = *e; } else { for e in joint { if pieces[e.piece].slots.len() > pieces[best.piece].slots.len() { best = *e; } } }
    let out = |e: &End| pieces[e.piece].dir[e.last as usize].map(|d| if e.last { neg(d) } else { d });
    let Some(mean) = unit(joint.iter().filter_map(out).fold([0.0; 2], |a, d| [a[0] + d[0], a[1] + d[1]])) else { return best };
    let most = pieces[best.piece].slots.len();
    let mut least = 1.0;
    let mut pick = best;
    for e in joint {
        let fits = if all.is_empty() { pieces[e.piece].slots.len() >= most } else { all.contains(e) };
        if let (true, Some(d)) = (fits, out(e)) { let c = dot(d, mean); if c < least { least = c; pick = *e; } }
    }
    pick
}

/// For every slot of the other pieces at a joint: the slot of the base piece it runs into.
fn joint_slots(net: &Network, pieces: &[Piece], joint: &[End], base: End) -> HashMap<(usize, usize), usize> {
    let main = &pieces[base.piece];
    let n = main.slots.len();
    let mut others: Vec<End> = joint.iter().copied().filter(|e| *e != base).collect();
    others.sort_by_key(|e| std::cmp::Reverse(pieces[e.piece].slots.len()));
    let mut list: Vec<(End, usize, Vec<u32>, Option<usize>)> = Vec::new();   // piece, its slot, lines in it, base slot
    for e in &others {
        for s in 0..pieces[e.piece].slots.len() {
            let mut lines: Vec<u32> = net.links[e.piece].lines.iter().copied().filter(|l| pieces[e.piece].slot_of.get(l) == Some(&s)).collect();
            lines.dedup();
            let hit = lines.iter().find_map(|l| main.slot_of.get(l).copied());
            list.push((*e, s, lines, hit));
        }
    }
    let mut by_line = HashMap::new();
    for (_, _, lines, hit) in &list { if let Some(h) = hit { for l in lines { by_line.entry(*l).or_insert(*h); } } }
    for (_, _, lines, hit) in &mut list { if hit.is_none() { *hit = lines.iter().find_map(|l| by_line.get(l).copied()); } }
    let key = |l: u32| { let x = &net.lines[l as usize]; (x.system, x.rgb) };
    let mut by_colour = HashMap::new();
    for (i, s) in main.slots.iter().enumerate() { by_colour.entry(key(s.line)).or_insert(i); }
    for i in 0..list.len() { if let (Some(h), Some(l)) = (list[i].3, list[i].2.first()) { by_colour.entry(key(*l)).or_insert(h); } }
    for (_, _, lines, hit) in &mut list { if hit.is_none() { *hit = lines.first().and_then(|l| by_colour.get(&key(*l)).copied()); } }
    for e in &others {   // nothing in common: centred on the base bundle, in the order that keeps lines from crossing
        let mine: Vec<usize> = (0..list.len()).filter(|i| list[*i].0 == *e).collect();
        if mine.len() > n { continue; }
        let mut taken: Vec<Option<usize>> = vec![None; n];
        for (k, i) in mine.iter().enumerate() { if let Some(h) = list[*i].3 { taken[h] = Some(k); } }
        let start = (n - mine.len()) / 2;
        for (k, i) in mine.iter().enumerate().filter(|(_, i)| list[**i].3.is_none()).map(|(k, i)| (k, *i)).collect::<Vec<_>>() {
            let mut at = k;
            for _ in 0..mine.len() {
                let spot = if e.last == base.last { start + mine.len() - 1 - at } else { start + at };
                match taken[spot] { Some(other) => at = other, None => { taken[spot] = Some(k); list[i].3 = Some(spot); break; } }
            }
        }
    }
    list.into_iter().map(|(e, s, _, hit)| ((e.piece, s), hit.unwrap_or(n / 2))).collect()
}

/// How far two pieces that leave a joint in nearly the same direction run before they are apart, along each of them. iOS looks at 5 points.
fn overlap(a: &[V], b: &[V]) -> (f32, f32) {
    if dist(a[0], b[0]) >= APART { return (0.0, 0.0); }
    // Position on a line at distance r from its start, and the length walked to there.
    let at = |l: &[V], r: f32| -> (V, f32) {
        let mut walked = 0.0;
        for w in l.windows(2) {
            let (d0, d1, len) = (dist(l[0], w[0]), dist(l[0], w[1]), dist(w[0], w[1]));
            if d1 >= r && d1 > d0 {
                let d = [(w[1][0] - w[0][0]) / len, (w[1][1] - w[0][1]) / len];
                let along = dot(sub(l[0], w[0]), d);
                let t = (along + (r * r - (d0 * d0 - along * along)).max(0.0).sqrt()).clamp(0.0, len);
                return (mix(w[0], w[1], t / len), walked + t);
            }
            walked += len;
        }
        (l[l.len() - 1], walked)
    };
    let reach = |l: &[V]| l.iter().map(|p| dist(l[0], *p)).fold(0.0, f32::max);
    let far = reach(a).min(reach(b));
    let gap = |r: f32| dist(at(a, r).0, at(b, r).0);
    let steps = 32;
    let Some(i) = (1..=steps).find(|i| gap(far * *i as f32 / steps as f32) >= APART) else { return (at(a, far).1, at(b, far).1) };
    let (mut lo, mut hi) = (far * (i - 1) as f32 / steps as f32, far * i as f32 / steps as f32);
    for _ in 0..12 { let m = (lo + hi) / 2.0; if gap(m) >= APART { hi = m; } else { lo = m; } }
    (at(a, hi).1, at(b, hi).1)
}
fn dist(a: V, b: V) -> f32 { (b[0] - a[0]).hypot(b[1] - a[1]) }

/// The first five points of a piece as seen from one of its ends.
fn leaving(p: &Piece, last: bool) -> Vec<V> {
    if last { p.sections[p.sections.len() - 1].iter().rev().take(5).copied().collect() } else { p.sections[0].iter().take(5).copied().collect() }
}

/// The marks of all stations. `joints`: ends that belong together and the base piece's end; `to`: per joint, the base slot of the others' slots.
fn marks(net: &Network, pieces: &[Piece], joints: &[(Vec<End>, End, HashMap<(usize, usize), usize>)], end_offset: &[[Vec<f32>; 2]], cut: &[[Vec<Option<V>>; 2]]) -> Vec<Mark> {
    let mut at: HashMap<[u32; 2], Vec<usize>> = HashMap::new();
    for (i, (joint, _, _)) in joints.iter().enumerate() { at.entry(pieces[joint[0].piece].ends[joint[0].last as usize].map(|v| (v + 0.0).to_bits())).or_default().push(i); }
    let square = |e: End| pieces[e.piece].dir[e.last as usize].map(|d| [d[1], -d[0]]);   // to the right of the drawing direction
    let mut out = Vec::new();
    for (n, s) in net.stations.iter().enumerate() {
        let (Some(xy), Some(any)) = (s.xy, s.lines.first()) else { continue };
        let here: Vec<&(Vec<End>, End, HashMap<(usize, usize), usize>)> = at.get(&xy.map(|v| (v + 0.0).to_bits())).into_iter().flatten().map(|i| &joints[*i])
            .filter(|j| j.0.iter().any(|e| net.links[e.piece].lines.iter().any(|l| s.lines.contains(l)))).collect();
        let mark = |white: bool, line: u32, dir: V, offset: f32, length: f32| Mark { station: n as u32, white: white as u32, line, dir, offset, length };
        if s.interchange {
            // Across the two pieces that carry most lines and run on into each other, else across the piece with most lines.
            let ends: Vec<End> = here.iter().flat_map(|j| j.0.iter().copied()).collect();
            let count = |e: &End| net.links[e.piece].lines.len();
            let (mut most, mut dir) = (0, None);
            for (i, a) in ends.iter().enumerate() {
                for b in &ends[i + 1..] {
                    let Some((into, from, _)) = through(pieces, *a, *b) else { continue };
                    let sum = count(a) + count(b);
                    if dot(into, from) >= 0.0 && sum > most { if let Some(d) = unit([into[0] + from[0], into[1] + from[1]]) { most = sum; dir = Some([d[1], -d[0]]); } }
                }
            }
            if dir.is_none() { for e in &ends { if count(e) > most { most = count(e); dir = square(*e); } } }
            let wide = ends.iter().filter_map(|e| { let k = &pieces[e.piece].slots; Some(k.last()?.offset - k.first()?.offset) }).fold(0.0, f32::max);
            out.push(mark(true, *any, dir.unwrap_or([1.0, 0.0]), 0.0, if dir.is_some() { wide } else { 0.0 }));
            continue;
        }
        let before = out.len();
        for (joint, base, to) in here {
            let mut taken = Vec::new();   // one dot for each place at the joint
            for e in joint {
                for l in net.links[e.piece].lines.iter().filter(|l| s.lines.contains(l)) {
                    let Some(i) = pieces[e.piece].slot_of.get(l).copied() else { continue };
                    let place = if e == base { i } else { to.get(&(e.piece, i)).copied().unwrap_or(i) };
                    if taken.contains(&place) { continue; }
                    taken.push(place);
                    let Some(dir) = cut[e.piece][e.last as usize][i].and_then(unit).map(neg).or_else(|| square(*e)) else { continue };
                    out.push(mark(false, pieces[e.piece].slots[i].line, dir, end_offset[e.piece][e.last as usize][i], 0.0));
                }
            }
        }
        if out.len() == before { out.push(mark(false, *any, [1.0, 0.0], 0.0, 0.0)); }
    }
    out
}

/// Cut along the tile edge, so that the strips of two tiles meet without a gap.
fn edge_cut(at: V, dir: V) -> Option<V> {
    let left = [-dir[1], dir[0]];
    let along = if at[0] <= 0.0 || at[0] >= 1.0 { [0.0, 1.0] } else if at[1] <= 0.0 || at[1] >= 1.0 { [1.0, 0.0] } else { return None };
    let c = dot(left, along);
    (c.abs() > 0.25).then(|| [along[0] / c, along[1] / c])
}

/// `point`: one screen point in tile units. `slide`: 25 metres in tile units, the length over which a line moves to another place.
pub fn layout(net: &Network, looks: &[Look], point: f32, slide: f32) -> Layout {
    let mut out = Layout::default();
    if looks.len() != net.lines.len() || !(point > 0.0 && slide >= 0.0 && point.is_finite() && slide.is_finite()) { return out; }
    let pieces: Vec<Piece> = net.links.iter().map(|k| {
        let s = sections(net, k.sections);
        let (slots, slot_of) = slots(net, &k.lines, looks);
        let length = s.iter().flat_map(|p| p.windows(2)).map(|w| dist(w[0], w[1])).sum();
        let (dir, ends) = match (s.first(), s.last()) {
            (Some(a), Some(b)) => ([unit(sub(a[1], a[0])), unit(sub(b[b.len() - 1], b[b.len() - 2]))], [a[0], b[b.len() - 1]]),
            _ => ([None; 2], [[0.0; 2]; 2]),
        };
        Piece { sections: s, length, slots, slot_of, dir, ends }
    }).collect();

    // Per piece end: the offset of each slot at the joint, the direction of the cut, the extra room before sliding.
    let mut end_offset: Vec<[Vec<f32>; 2]> = pieces.iter().map(|p| { let o: Vec<f32> = p.slots.iter().map(|s| s.offset).collect(); [o.clone(), o] }).collect();
    let mut cut: Vec<[Vec<Option<V>>; 2]> = pieces.iter().map(|p| [vec![None; p.slots.len()], vec![None; p.slots.len()]]).collect();
    let mut room = vec![[0.0f32; 2]; pieces.len()];
    let mut joined = Vec::new();
    for joint in joints(net, &pieces) {
        let base = base(&pieces, &joint);
        let mut places = HashMap::new();
        if !pieces[base.piece].slots.is_empty() {
            places = joint_slots(net, &pieces, &joint, base);
            for (&(piece, slot), &to) in &places {
                let e = *joint.iter().find(|e| e.piece == piece).unwrap();
                let mut flip = e.last == base.last;
                if let Some((into, from, _)) = through(&pieces, e, base) {
                    let c = dot(into, from);
                    if c.abs() < SQUARE { continue; }
                    if c < 0.0 { flip = !flip; }
                }
                let o = pieces[base.piece].slots[to.min(pieces[base.piece].slots.len() - 1)].offset;
                end_offset[piece][e.last as usize][slot] = if flip { -o } else { o };
            }
        }
        for e in &joint {
            let mut paths: Vec<(End, V, f32)> = joint.iter().filter(|o| *o != e).filter_map(|o| {
                let (into, from, _) = through(&pieces, *e, *o)?;
                let c = dot(into, from);
                if c < 0.0 { return None; }
                let s = unit([into[0] + from[0], into[1] + from[1]])?;
                let left = [-s[1], s[0]];
                let k = (1.0 / dot(left, [-from[1], from[0]])).min(4.0);
                Some((*o, [left[0] * k, left[1] * k], c))
            }).collect();
            paths.sort_by(|a, b| (b.0 == base).cmp(&(a.0 == base)).then(b.2.total_cmp(&a.2)));
            for (i, s) in pieces[e.piece].slots.iter().enumerate() {
                cut[e.piece][e.last as usize][i] = paths.iter().find(|p| net.links[p.0.piece].lines.contains(&s.line)).map(|p| p.1);
            }
        }
        if joint.len() > 2 {
            for (i, a) in joint.iter().enumerate() {
                for b in &joint[i + 1..] {
                    if through(&pieces, *a, *b).is_some_and(|(into, from, _)| dot(into, from) > -0.707106) { continue; }
                    let (ra, rb) = overlap(&leaving(&pieces[a.piece], a.last), &leaving(&pieces[b.piece], b.last));
                    for (e, r) in [(a, ra), (b, rb)] { let x = &mut room[e.piece][e.last as usize]; *x = x.max(r); }
                }
            }
        }
        joined.push((joint, base, places));
    }
    out.marks = marks(net, &pieces, &joined, &end_offset, &cut);
    for (n, p) in pieces.iter().enumerate().filter(|(_, p)| !p.sections.is_empty()) {
        let mut here: Vec<Place> = p.slot_of.iter().map(|(l, s)| Place { piece: n as u32, line: *l, offset: p.slots[*s].offset }).collect();
        here.sort_by(|a, b| a.offset.total_cmp(&b.offset).then(a.line.cmp(&b.line)));
        out.places.extend(here);
    }

    for (n, p) in pieces.iter().enumerate() {
        if p.sections.is_empty() { continue; }
        let len = p.length;
        let (a, b) = (room[n][0] + slide, room[n][1] + slide);
        let walk = |s: &Vec<V>| s.windows(2).map(|w| dist(w[0], w[1])).sum::<f32>();
        // r: where the slide from the start begins and ends, where the slide to the end begins and ends.
        let r = if p.sections.len() > 1 {
            [0.0, a.min(walk(&p.sections[0])), (len - b).max(len - walk(&p.sections[p.sections.len() - 1])), len]
        } else if len - a - b <= 0.0 { let d = (len - a.max(b)) * 0.5; [d, len - d, d, len - d] } else { [0.0, a, len - b, len] };
        let single = r[0] == r[2] && r[1] == r[3];
        for (i, slot) in p.slots.iter().enumerate() {
            let own = slot.offset;
            let (mut s, mut e) = (end_offset[n][0][i], end_offset[n][1][i]);
            if len <= (s - e).abs() * point { let v = if s.abs() <= e.abs() { s } else { e }; (s, e) = (v, v); }
            let part = |t: f32, a: f32, b: f32| if a == b { 0.0 } else { (t.clamp(a.min(b), a.max(b)) - a) / (b - a) };
            let at = |t: f32| if single { s + (e - s) * part(t, r[0], r[1]) } else if t < r[1] { s + (own - s) * part(t, r[0], r[1]) } else if t < r[2] || r[2] == r[3] { own } else { own + (e - own) * part(t, r[2], r[3]) };
            let mut stops = Vec::new();   // points to add so that the slide starts and ends where it should
            if !single { if (s - own).abs() > 0.2 { stops.extend([r[0], r[1]]); } if (e - own).abs() > 0.2 { stops.extend([r[2], r[3]]); } }
            let mut before = 0.0;
            for (k, sec) in p.sections.iter().enumerate() {
                let first = out.offset.len();
                let whole = walk(sec);
                let mut here: Vec<f32> = stops.iter().map(|t| t - before).filter(|t| *t > 0.001 && *t < whole - 0.001).collect();
                here.sort_by(f32::total_cmp);
                let mut t = 0.0;
                let mut add = |q: V, t: f32| { out.xy.extend(q); out.offset.push(at(before + t)); };
                add(sec[0], 0.0);
                for w in sec.windows(2) {
                    let d = dist(w[0], w[1]);
                    for h in here.iter().filter(|h| **h > t && **h < t + d) { add(mix(w[0], w[1], (h - t) / d), *h); }
                    t += d;
                    add(w[1], t);
                }
                let end = |last: bool| -> V {
                    let outer = if last { k + 1 == p.sections.len() } else { k == 0 };
                    let (q, d) = if last { (sec[sec.len() - 1], sub(sec[sec.len() - 1], sec[sec.len() - 2])) } else { (sec[0], sub(sec[1], sec[0])) };
                    outer.then(|| cut[n][last as usize][i]).flatten().or_else(|| edge_cut(q, unit(d)?)).unwrap_or([0.0; 2])
                };
                let (x, y) = (end(false), end(true));
                out.list.push(Strip { line: slot.line, points: Range { first: first as u32, count: (out.offset.len() - first) as u32 }, ends: [x[0], x[1], y[0], y[1]] });
                before += whole;
            }
        }
    }
    out
}

// ---- C side: app/src/main/cpp/transit.cpp, called on the transit worker thread.
/// `badge` type and `text`, `name`, `system_name` (offsets in chapter 10): all bits set = none.
/// A line for the stylesheet: `attrs` numbers (key, value pairs) start at `first` in the list `transit_lines` hands out.
#[repr(C)]
pub struct LineInfo { pub system: u32, pub rgb: u32, pub first: u32, pub count: u32, pub badge: u32, pub text: u32, pub muid: u64, pub name: u32, pub system_name: u32 }
/// A station; its attributes as in LineInfo, `name` as `text` there. x, y in tile units, y up. In the same list of numbers: `rows` line numbers from
/// `row` (the badges under its name) and `signs` sign numbers from `sign` (one per system that has lines there).
#[repr(C)]
pub struct StationInfo { pub muid: u64, pub x: f32, pub y: f32, pub from: f32, pub to: f32, pub first: u32, pub count: u32, pub name: u32, pub parent: u64, pub row: u32, pub rows: u32, pub sign: u32, pub signs: u32 }
/// A walk between stations: `points` in the list `transit_transfers` hands out (x, y in tile units, y up); its attributes as in LineInfo.
#[repr(C)]
pub struct TransferInfo { pub points: Range, pub from: f32, pub to: f32, pub first: u32, pub count: u32 }
pub struct Tile { net: Network, lines: Vec<LineInfo>, stations: Vec<StationInfo>, transfers: Vec<TransferInfo>, walks: Vec<f32>, attrs: Vec<u32> }

unsafe fn bytes<'a, T>(p: *const T, n: usize) -> &'a [T] { if p.is_null() || n == 0 { &[] } else { std::slice::from_raw_parts(p, n) } }

/// Null when the tile makes no sense. `curves`: 1 when it holds curves, which are then drawn as straight pieces through all their points
/// (never seen in a real tile).
#[no_mangle]
pub unsafe extern "C" fn transit_read(systems: *const u8, systems_bytes: usize, network: *const u8, network_bytes: usize, curves: *mut u32) -> *mut Tile {
    let Some(net) = crate::transit::read(bytes(systems, systems_bytes), bytes(network, network_bytes)) else { return std::ptr::null_mut() };
    if !curves.is_null() { *curves = u32::from(net.control.contains(&true)); }
    let mut attrs = Vec::new();
    let lines = net.lines.iter().enumerate().map(|(i, l)| {
        let first = attrs.len() as u32;
        for (k, v) in &l.attrs { attrs.extend([*k, *v]); }
        LineInfo { system: l.system, rgb: u32::from_be_bytes([0, l.rgb[0], l.rgb[1], l.rgb[2]]), first, count: l.attrs.len() as u32, badge: l.badge.map_or(u32::MAX, |x| x.0), text: l.badge.and_then(|x| x.1).unwrap_or(u32::MAX), muid: l.muid,
            name: net.names.get(i).copied().unwrap_or(u32::MAX), system_name: net.system_names.get(l.system as usize).copied().unwrap_or(u32::MAX) }
    }).collect();
    let stations = net.stations.iter().map(|s| {
        let first = attrs.len() as u32;
        for (k, v) in &s.attrs { attrs.extend([*k, *v]); }
        let row = attrs.len() as u32;
        attrs.extend(&s.row);
        let sign = attrs.len() as u32;
        for l in &s.row {
            let n = net.signs.get(net.lines[*l as usize].system as usize).copied().unwrap_or(0);
            if n != 0 && !attrs[sign as usize..].contains(&n) { attrs.push(n); }
        }
        let [x, y] = s.xy.unwrap_or([0.0; 2]);
        StationInfo { muid: s.muid, x, y, from: s.from, to: s.to, first, count: s.attrs.len() as u32, name: s.name.filter(|_| s.xy.is_some()).unwrap_or(u32::MAX), parent: s.parent, row, rows: sign - row, sign, signs: attrs.len() as u32 - sign }
    }).collect();
    let mut walks = Vec::new();
    let transfers = net.transfers.iter().map(|t| {
        let first = attrs.len() as u32;
        for (k, v) in &t.attrs { attrs.extend([*k, *v]); }
        let points = Range { first: walks.len() as u32 / 2, count: t.xy.len() as u32 / 2 };
        walks.extend(&t.xy);
        TransferInfo { points, from: t.from, to: t.to, first, count: t.attrs.len() as u32 }
    }).collect();
    Box::into_raw(Box::new(Tile { net, lines, stations, transfers, walks, attrs }))
}
#[no_mangle]
pub unsafe extern "C" fn transit_places(l: *const Layout, count: *mut usize) -> *const Place { *count = (*l).places.len(); (*l).places.as_ptr() }
#[no_mangle]
pub unsafe extern "C" fn transit_pieces(tile: *const Tile) -> usize { (*tile).net.links.len() }
/// The track of a piece, x and y in tile units, y up: writes up to `room` numbers and returns how many there are.
#[no_mangle]
pub unsafe extern "C" fn transit_track(tile: *const Tile, piece: usize, out: *mut f32, room: usize) -> usize {
    let net = &(*tile).net;
    let Some(k) = net.links.get(piece) else { return 0 };
    let mut n = 0;
    for v in sections(net, k.sections).iter().flatten().flatten() { if n < room && !out.is_null() { *out.add(n) = *v; } n += 1; }
    n
}
#[no_mangle]
pub unsafe extern "C" fn transit_transfers(tile: *const Tile, xy: *mut *const f32, count: *mut usize) -> *const TransferInfo {
    let t = &*tile;
    *xy = t.walks.as_ptr();
    *count = t.transfers.len();
    t.transfers.as_ptr()
}
/// The lines that stop at a station.
#[no_mangle]
pub unsafe extern "C" fn transit_stops(tile: *const Tile, station: usize, count: *mut usize) -> *const u32 {
    let net = &(*tile).net;
    let l = net.stations.get(station).map_or(&[][..], |s| &s.lines);
    *count = l.len();
    l.as_ptr()
}
/// The numbers are in the same list as those of the lines.
#[no_mangle]
pub unsafe extern "C" fn transit_stations(tile: *const Tile, count: *mut usize) -> *const StationInfo { *count = (*tile).stations.len(); (*tile).stations.as_ptr() }
#[no_mangle]
pub unsafe extern "C" fn transit_marks(l: *const Layout, count: *mut usize) -> *const Mark { *count = (*l).marks.len(); (*l).marks.as_ptr() }
#[no_mangle]
pub unsafe extern "C" fn transit_lines(tile: *const Tile, attrs: *mut *const u32, count: *mut usize) -> *const LineInfo {
    *attrs = (*tile).attrs.as_ptr();
    *count = (*tile).lines.len();
    (*tile).lines.as_ptr()
}
/// `looks`: one per line. Free the result with transit_layout_free.
#[no_mangle]
pub unsafe extern "C" fn transit_layout(tile: *const Tile, looks: *const Look, count: usize, point: f32, slide: f32) -> *mut Layout {
    Box::into_raw(Box::new(layout(&(*tile).net, bytes(looks, count), point, slide)))
}
#[no_mangle]
pub unsafe extern "C" fn transit_strips(l: *const Layout, xy: *mut *const f32, offset: *mut *const f32, count: *mut usize) -> *const Strip {
    *xy = (*l).xy.as_ptr();
    *offset = (*l).offset.as_ptr();
    *count = (*l).list.len();
    (*l).list.as_ptr()
}
#[no_mangle]
pub unsafe extern "C" fn transit_layout_free(l: *mut Layout) { if !l.is_null() { drop(Box::from_raw(l)); } }
#[no_mangle]
pub unsafe extern "C" fn transit_free(tile: *mut Tile) { if !tile.is_null() { drop(Box::from_raw(tile)); } }

#[cfg(test)]
mod tests {
    use super::*;
    use crate::transit::{Line, Link};
    fn line(system: u32, c: u8) -> Line { Line { system, rgb: [c, 0, 0], muid: 0, attrs: vec![], badge: None } }
    fn net(lines: Vec<Line>, links: &[(&[V], &[u32])]) -> Network {
        let mut n = Network { lines, ..Default::default() };
        for (p, l) in links {
            n.sections.push(Range { first: (n.xy.len() / 2) as u32, count: p.len() as u32 });
            n.links.push(Link { sections: Range { first: n.sections.len() as u32 - 1, count: 1 }, lines: l.to_vec() });
            n.xy.extend(p.iter().flatten());
        }
        n
    }
    const L: Look = Look { width: 2.0, gap: 1.0, outline: 0.0, group: 1, merge_colour: 1, merge_over: 10, selected: 0 };
    fn offsets(o: &Layout, i: usize) -> (u32, Vec<f32>) { let s = &o.list[i]; (s.line, o.offset[s.points.first as usize..][..s.points.count as usize].iter().map(|v| (v * 1000.0).round() / 1000.0).collect()) }
    const EAST: &[V] = &[[0.1, 0.5], [0.5, 0.5]];

    #[test] fn lines_sit_side_by_side_around_the_track() {
        let n = net(vec![line(0, 1), line(0, 2), line(0, 1), line(0, 3)], &[(EAST, &[0, 1, 2, 3])]);   // 0 and 2 have the same colour
        let o = layout(&n, &[L; 4], 0.001, 0.01);
        assert_eq!((0..o.list.len()).map(|i| offsets(&o, i)).collect::<Vec<_>>(), [(0, vec![-3.0, -3.0]), (1, vec![0.0, 0.0]), (3, vec![3.0, 3.0])]);
        assert_eq!(o.places.iter().map(|p| (p.line, p.offset)).collect::<Vec<_>>(), [(0, -3.0), (2, -3.0), (1, 0.0), (3, 3.0)]);
        let one = layout(&n, &[Look { merge_over: 2, ..L }; 4], 0.001, 0.01);   // three left of one system is more than two
        assert_eq!((one.list.len(), offsets(&one, 0)), (1, (0, vec![0.0, 0.0])));
        let on = Look { selected: 1, width: 3.0, ..L };
        let picked = layout(&n, &[L, L, on, L], 0.001, 0.01);   // the selected line stands for the two of its colour, in the place of the first
        assert_eq!((0..3).map(|i| picked.list[i].line).collect::<Vec<_>>(), [2, 1, 3]);
        assert_eq!(layout(&n, &[L, L, L, Look { merge_over: 2, ..on }].map(|k| Look { merge_over: 2, ..k }), 0.001, 0.01).list[0].line, 3);
        let hidden = layout(&n, &[Look::default(), L, Look::default(), L], 0.001, 0.01);
        assert_eq!((offsets(&hidden, 0).1[0], offsets(&hidden, 1).1[0], hidden.list.len()), (-1.5, 1.5, 2));
    }
    #[test] fn outlines_only_count_between_groups() {
        let n = net(vec![line(0, 1), line(1, 2)], &[(EAST, &[0, 1])]);
        let fat = Look { outline: 3.0, ..L };
        assert_eq!(offsets(&layout(&n, &[fat, fat], 0.001, 0.01), 1).1[0], 1.5);
        assert_eq!(offsets(&layout(&n, &[fat, Look { group: 2, ..fat }], 0.001, 0.01), 1).1[0], 2.5);
    }
    /// Two lines come from the left; one goes straight on, one turns away. The straight one starts where it was and slides to the middle.
    #[test] fn a_line_keeps_its_place_at_a_fork_and_then_slides() {
        for turn in [false, true] {
            let mut on = vec![[0.5, 0.5], [0.9, 0.5]];
            if turn { on.reverse(); }   // drawn the other way round: the same picture, so the opposite sign
            let n = net(vec![line(0, 1), line(0, 2)], &[(EAST, &[0, 1]), (&on, &[0]), (&[[0.5, 0.5], [0.6, 0.3]], &[1])]);
            let o = layout(&n, &[L; 2], 0.001, 0.05);
            let (l, v) = offsets(&o, 2);
            assert_eq!((l, v), (0, if turn { vec![0.0, 0.0, 1.5] } else { vec![-1.5, 0.0, 0.0] }));
            assert_eq!(offsets(&o, 3).1, [1.5, 0.0, 0.0]);
            let s = o.list[2].points.first as usize + 1;
            assert!((o.xy[2 * s] - 0.55).abs() < 1e-5);   // 25 m after the fork
            assert_eq!(o.list[0].ends[2..], [0.0, 1.0]);
        }
    }
    #[test] fn lines_meet_in_a_mitre_and_crossing_tracks_stay_apart() {
        let (c, d) = (0.5f32, 0.75f32.sqrt());   // the track turns left by 60 degrees; another line crosses there
        let n = net(vec![line(0, 1), line(0, 2)], &[(EAST, &[0]), (&[[0.5, 0.5], [0.5 + 0.4 * c, 0.5 + 0.4 * d]], &[0]), (&[[0.5, 0.1], [0.5, 0.5]], &[1])]);
        let o = layout(&n, &[L; 2], 0.001, 0.01);
        let (a, b) = (&o.list[0].ends[2..], &o.list[1].ends[..2]);
        assert!((a[0] + 0.57735).abs() < 1e-4 && (a[1] - 1.0).abs() < 1e-4 && (a[0] - b[0]).abs() < 1e-5 && (a[1] - b[1]).abs() < 1e-5, "{a:?} {b:?}");
        assert_eq!(o.list[2].ends[2..], [0.0, 0.0]);
    }
    #[test] fn tile_edges_are_cut_along_the_edge() {
        let n = net(vec![line(0, 1)], &[(&[[0.5, 0.5], [1.0, 1.0 - 0.25]], &[0])]);
        let o = layout(&n, &[L], 0.001, 0.01);
        let e = &o.list[0].ends[2..];
        assert!(e[0] == 0.0 && (e[1] - 1.118).abs() < 1e-3, "{e:?}");
    }
    fn station(xy: V, lines: &[u32], interchange: bool) -> crate::transit::Station { crate::transit::Station { xy: Some(xy), muid: 1, parent: 0, attrs: vec![], lines: lines.to_vec(), interchange, from: 0.0, to: 100.0, name: None, row: vec![], row_art: None } }
    #[test] fn a_station_has_a_dot_on_every_line_that_stops() {
        let mut n = net(vec![line(0, 1), line(0, 2), line(0, 3)], &[(EAST, &[0, 1, 2]), (&[[0.5, 0.5], [0.9, 0.5]], &[0, 1, 2])]);
        n.stations = vec![station([0.5, 0.5], &[0, 2], false), station([0.5, 0.5], &[0, 1, 2], true), station([0.3, 0.3], &[1], false)];
        let m = layout(&n, &[L; 3], 0.001, 0.01).marks;
        assert_eq!(m.iter().map(|m| (m.station, m.white, m.line, m.offset, m.length)).collect::<Vec<_>>(), [(0, 0, 0, -3.0, 0.0), (0, 0, 2, 3.0, 0.0), (1, 1, 0, 0.0, 6.0), (2, 0, 1, 0.0, 0.0)]);
        assert!(m[..3].iter().all(|m| m.dir == [0.0, -1.0]));   // a train going east has its right side south
    }
    /// Drawn the other way round, the second piece gives the same places: still one dot for each line.
    #[test] fn dots_of_two_pieces_fall_together() {
        let mut n = net(vec![line(0, 1), line(0, 2)], &[(EAST, &[0, 1]), (&[[0.9, 0.5], [0.5, 0.5]], &[1, 0])]);
        n.stations = vec![station([0.5, 0.5], &[0, 1], false)];
        assert_eq!(layout(&n, &[L; 2], 0.001, 0.01).marks.len(), 2);
    }
    #[test] fn odd_tiles_never_panic() {
        let mut x = 7u64;
        let mut next = |n: u64| { x = x.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407); (x >> 33) % n };
        for _ in 0..3000 {
            let lines: Vec<Line> = (0..next(6) + 1).map(|_| line(next(2) as u32, next(3) as u8)).collect();
            let count = lines.len() as u64;
            let links: Vec<(Vec<V>, Vec<u32>)> = (0..next(7)).map(|_| ((0..next(4)).map(|_| [next(4) as f32 / 3.0, next(4) as f32 / 3.0]).collect(), (0..next(5)).map(|_| next(count) as u32).collect())).collect();
            let refs: Vec<(&[V], &[u32])> = links.iter().map(|(a, b)| (a.as_slice(), b.as_slice())).collect();
            let looks: Vec<Look> = (0..count).map(|_| Look { width: next(3) as f32, merge_colour: next(2) as u32, merge_over: next(4) as u32, group: next(2) as u32, ..L }).collect();
            let mut n = net(lines, &refs);
            n.stations = (0..next(4)).map(|_| station([next(4) as f32 / 3.0, next(4) as f32 / 3.0], &[next(count) as u32, next(count) as u32], next(2) == 0)).collect();
            let o = layout(&n, &looks, 0.01, next(3) as f32 * 0.2);
            assert!(o.offset.iter().chain(&o.xy).all(|v| v.is_finite()) && o.xy.len() == 2 * o.offset.len());
            assert!(o.marks.iter().all(|m| m.offset.is_finite() && m.length >= 0.0 && m.dir[0].is_finite() && m.dir[1].is_finite()));
            assert!(o.list.iter().all(|s| s.points.count > 1 && s.ends.iter().all(|v| v.abs() <= 4.001)));
        }
    }
}
