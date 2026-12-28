//! traffic_join: puts Apple's live speeds on the roads of a map tile (owner item 8). Input: the two traffic tiles read by traffic.rs and the
//! road lines of the style-20 map tile with the same z/x/y. Output: coloured strokes in tile units, each with a speed class
//! 0 (slowest) .. 3 (free). Called through app/src/main/cpp/traffic.cpp on a tile worker.
//!
//! Rules from VectorKit 24B156: md::buildTrafficMesh 0x1b6babda4 (which stretches, gaps keep the piece's own class, class 4 = nothing),
//! TrafficUtilities::buildStartOffset 0x1b6bad970 (cutting by length), roadFeatureMapOriginalToEvaluatedIndex 0x1b6bae1e4 (curves:
//! traffic counts the road's original points, the drawn line has more).
//! `shift`: the two directions of a road lie next to each other far out and on the road's middle close up (DaVinciTrafficLayer::layout 0x1b6b9a14c,
//! daVinciTraffic_vertex). Not here: the extra offset per point that only style-66 zoom 14 tiles carry, incidents.
//! `look` is the paint: Apple's "Traffic-Off-Route" styles for the light map (stylesheet 58552, properties 90..93 colour, 94 width).
use crate::traffic::{incidents, Incident, Texts, flows, pieces, Flow, Piece};
use std::collections::HashMap;

/// Points `first..first + count` of a list.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Range { pub first: u32, pub count: u32 }

/// The map tile's roads. `sections` are ranges of points, `roads` ranges of sections. `origin` is empty for tiles without curves; else, per
/// original point (`origin_sections` like `sections`), the number of the drawn point inside its section where it ended up.
/// `z`: one height in metres per point, or empty (flat).
pub struct Roads<'a> { pub xy: &'a [f32], pub z: &'a [f32], pub sections: &'a [Range], pub roads: &'a [Range], pub origin: &'a [u32], pub origin_sections: &'a [Range] }

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Stroke { pub class: u32, pub side: u32, pub road: u32, pub points: Range }

#[derive(Default)]
pub struct Strokes { pub xy: Vec<f32>, pub z: Vec<f32>, pub list: Vec<Stroke> }

type Pt = (f32, f32, f32);   // x, y, height

fn range<T>(list: &[T], r: Range) -> Option<&[T]> { let a = r.first as usize; list.get(a..a.checked_add(r.count as usize)?) }
fn dist(a: Pt, b: Pt) -> f32 { (b.0 - a.0).hypot(b.1 - a.1) }

/// The point at position t (3.25 = a quarter of the way from point 3 to 4).
fn at(line: &[Pt], t: f32) -> Pt {
    let i = (t.max(0.0) as usize).min(line.len() - 1);
    let (a, b) = (line[i], line[(i + 1).min(line.len() - 1)]);
    let f = t - i as f32;
    (a.0 + (b.0 - a.0) * f, a.1 + (b.1 - a.1) * f, a.2 + (b.2 - a.2) * f)
}

/// The line from position a to position b, backwards when b < a.
fn cut(line: &[Pt], a: f32, b: f32) -> Vec<Pt> {
    let (lo, hi) = (a.min(b), a.max(b));
    let mut out = vec![at(line, lo)];
    let mut i = lo.floor() as usize + 1;
    while (i as f32) < hi { out.push(line[i]); i += 1; }
    out.push(at(line, hi));
    if b < a { out.reverse(); }
    out
}

/// Position of an original point index on the drawn line of that section.
fn drawn_position(roads: &Roads, section: usize, line: &[Pt], t: f32) -> Option<f32> {
    if t < 0.0 { return None; }
    if roads.origin.is_empty() { return Some(t); }
    let map = range(roads.origin, *roads.origin_sections.get(section)?)?;
    let i = t as usize;
    let a = *map.get(i)? as usize;
    let b = *map.get(i + 1).unwrap_or(&map[i]) as usize;
    if a >= b { return Some(b as f32); }
    let part = line.get(a..=b)?;
    let want = part.windows(2).map(|w| dist(w[0], w[1])).sum::<f32>() * (t - i as f32);
    let mut done = 0.0;
    for (k, w) in part.windows(2).enumerate() {
        let d = dist(w[0], w[1]);
        if want < done + d { return Some((a + k) as f32 + (want - done) / d); }
        done += d;
    }
    Some(b as f32)
}

fn snap(t: f32) -> f32 { let r = t.round(); if (t - r).abs() < 0.001 { r } else { t } }

/// Stretches of a road id to draw on this piece: the live ones, and the gaps in the piece's own class (4 = leave out).
fn stretches(p: &Piece, live: &[Flow]) -> Vec<(f32, f32, u32)> {
    let mut out = Vec::new();
    let mut end = 0.0;
    for f in live {
        if p.class != 4 && end < f.from { out.push((end, f.from, p.class)); }
        out.push((f.from, f.to, f.class));
        end = f.to;
    }
    if p.class != 4 && end < 1.0 { out.push((end, 1.0, p.class)); }
    out
}

/// One piece of road -> its strokes; None when the traffic tile does not fit this map tile (another version), as in Apple's checks.
fn draw(p: &Piece, live: &[Flow], roads: &Roads, out: &mut Strokes) -> Option<()> {
    if p.length.abs() < 1e-6 { return Some(()); }
    let road = *roads.roads.get(p.road as usize)?;
    if p.section >= road.count { return None; }
    let section = (road.first + p.section) as usize;
    let r = *roads.sections.get(section)?;
    let mut line: Vec<Pt> = range(roads.xy, Range { first: r.first.checked_mul(2)?, count: r.count.checked_mul(2)? })?
        .chunks_exact(2).map(|c| (c[0], c[1], 0.0)).collect();
    if !roads.z.is_empty() { for (p, z) in line.iter_mut().zip(range(roads.z, r)?) { p.2 = *z; } }
    let a = drawn_position(roads, section, &line, p.start)?;
    let b = drawn_position(roads, section, &line, snap(p.start + p.length))?;
    if line.len() < 2 || a.max(b) > (line.len() - 1) as f32 { return None; }
    if a == b { return Some(()); }
    let piece = cut(&line, a, b);
    let mut length = vec![0.0f32];
    for w in piece.windows(2) { length.push(length[length.len() - 1] + dist(w[0], w[1])); }
    let total = length[length.len() - 1];
    if !(total > 0.0) { return Some(()); }
    let span = p.to - p.from;
    if span <= 0.0 { return None; }
    let position = |part: f32| {   // part of the piece's length -> position on `piece`
        let want = part * total;
        let i = length.partition_point(|l| *l <= want).clamp(1, length.len() - 1);
        let d = length[i] - length[i - 1];
        (i - 1) as f32 + if d > 0.0 { ((want - length[i - 1]) / d).clamp(0.0, 1.0) } else { 0.0 }
    };
    for (from, to, class) in stretches(p, live) {
        let (s, e) = if span >= 1.0 || (from == 0.0 && to == 1.0) { (from, to) }
            else { (((from - p.from) / span).clamp(0.0, 1.0), ((to - p.from) / span).clamp(0.0, 1.0)) };
        if e <= s { continue; }
        let first = (out.xy.len() / 2) as u32;
        for q in cut(&piece, position(s), position(e)) {
            if out.xy.len() as u32 / 2 > first && dist((out.xy[out.xy.len() - 2], out.xy[out.xy.len() - 1], 0.0), q) == 0.0 { continue; }
            out.xy.extend([q.0, q.1]);
            if !roads.z.is_empty() { out.z.push(q.2); }
        }
        let count = (out.xy.len() / 2) as u32 - first;
        if count < 2 { out.xy.truncate(2 * first as usize); out.z.truncate(first as usize); continue; }
        out.list.push(Stroke { class, side: p.side, road: p.road, points: Range { first, count } });
    }
    Some(())
}

/// All strokes of a map tile. None = one of the traffic tiles cannot be read. The number is how many pieces did not fit the map tile.
pub fn join(skeleton: &[u8], live: &[u8], roads: &Roads) -> Option<(Strokes, usize)> {
    let mut by_id: HashMap<i64, Vec<Flow>> = HashMap::new();
    for f in flows(live)? { by_id.entry(f.id).or_default().push(f); }
    for l in by_id.values_mut() { l.sort_by(|a, b| a.from.total_cmp(&b.from)); }
    let (mut out, mut misfits) = (Strokes::default(), 0);
    for p in pieces(skeleton)? {
        if draw(&p, by_id.get(&p.id).map_or(&[], |v| v), roads, &mut out).is_none() { misfits += 1; }
    }
    Some((out, misfits))
}

// Line width in points per whole zoom 0..23: {flat map, raised streets} x {local, arterial, highway}.
const WIDTHS: [[[f32; 24]; 3]; 2] = [
    [[2., 2., 2., 2., 2., 2., 2., 2., 2., 2., 0., 0., 2., 3., 3., 3., 4., 6., 10., 15., 20., 25., 33., 33.],
     [1., 1., 1., 1., 1., 1., 1., 1., 1., 1., 1., 1., 2., 3., 3., 4., 7., 10., 13., 18., 23., 28., 33., 33.],
     [2., 2., 2., 2., 2., 2., 2., 2.5, 2.5, 2.8, 2.8, 2.8, 2.8, 2.8, 3., 4., 6.5, 12., 25., 35., 60., 80., 100., 100.]],
    [[2., 2., 2., 2., 2., 2., 2., 2., 2., 2., 0., 0., 2., 3., 3., 3., 4., 6., 10., 20., 30., 40., 50., 50.],
     [1., 1., 1., 1., 1., 1., 1., 1., 1., 1., 1., 1., 2., 3., 3., 4., 7., 10., 13., 25., 35., 45., 60., 60.],
     [2., 2., 2., 2., 2., 2., 2., 2.5, 2.5, 2.8, 2.8, 2.8, 2.8, 2.8, 3., 4., 10., 15., 30., 60., 80., 100., 100., 100.]]];

/// Colour (ARGB) and width in points of a speed class on a road type (Apple road attribute 1); None = Apple draws no traffic there.
pub fn look(class: u32, road_type: u32, zoom: u32, raised: bool) -> Option<(u32, f32)> {
    let group = match road_type { 3 | 4 => 0, 5 | 6 => 1, 7..=10 => 2, _ => return None };
    let argb = *[0xff72_0a23, 0xffe0_0e27, 0xfff7_be14, 0xff31_c456].get(class as usize)?;
    let width = WIDTHS[raised as usize][group][zoom.min(23) as usize];
    (width > 0.0).then_some((argb, width))
}
// Room between the two directions in points per whole zoom (property 442, 1 where it is not set): {local and arterial, highway}.
const GAPS: [[f32; 24]; 2] = [
    [1., 1., 1., 1., 1., 1., 1., 1., 0., 1., 1., 1., 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5],
    [0., 0., 0., 0., 0., 0., 0., 0., 0.5, 1.5, 1., 1., 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5]];

/// How far a line of that width lies beside the middle of its road, in points, on the side people drive on: half of width and gap up to zoom 12,
/// then less and less, nothing from zoom 19.
pub fn shift(road_type: u32, zoom: u32, width: f32) -> f32 {
    let gap = GAPS[(road_type >= 7) as usize][zoom.min(23) as usize];
    (gap + width) / 2.0 * (1.0 - ((zoom as f32 - 12.0) / 7.0).clamp(0.0, 1.0))
}
/// Colour of a traffic line, 0 = draw nothing; `width` and `side` (see `shift`) in points.
/// # Safety
/// `width` and `side` point to one float each.
#[no_mangle]
pub unsafe extern "C" fn traffic_look(class: u32, road_type: u32, zoom: u32, raised: bool, width: *mut f32, side: *mut f32) -> u32 {
    let (argb, w) = look(class, road_type, zoom, raised).unwrap_or((0, 0.0));
    *width = w;
    *side = shift(road_type, zoom, w);
    argb
}

/// Map tile roads as C++ hands them over (ShapeLayer: xy, shapes, features). z = null for a flat tile, else one height per point.
#[repr(C)]
pub struct RoadsIn { xy: *const f32, points: usize, sections: *const Range, section_count: usize, roads: *const Range, road_count: usize,
                     origin: *const u32, origins: usize, origin_sections: *const Range, z: *const f32 }

unsafe fn list<'a, T>(p: *const T, n: usize) -> &'a [T] { if p.is_null() || n == 0 { &[] } else { std::slice::from_raw_parts(p, n) } }

/// The accidents, roadwork and closures of a live tile; null = not readable. Free with traffic_incidents_free.
/// `lengths`: three per incident, in bytes of the unpacked text (street, details, cross street); `packed` / `packed_bytes`: that text packed with
/// zlib, `raw` bytes unpacked. The lists live as long as the result.
pub struct Incidents { list: Vec<Incident>, texts: Texts }
/// # Safety
/// `live` covers `bytes`; the other pointers point to one value each.
#[no_mangle]
pub unsafe extern "C" fn traffic_incidents(live: *const u8, bytes: usize, out: *mut *const Incident, count: *mut usize, lengths: *mut *const u32, packed: *mut *const u8, packed_bytes: *mut usize, raw: *mut usize) -> *mut Incidents {
    let Some((l, t)) = incidents(list(live, bytes)) else { return std::ptr::null_mut() };
    let all = Box::new(Incidents { list: l, texts: t });
    *out = all.list.as_ptr(); *count = all.list.len(); *lengths = all.texts.lengths.as_ptr();
    *packed = all.texts.packed.as_ptr(); *packed_bytes = all.texts.packed.len(); *raw = all.texts.raw as usize;
    Box::into_raw(all)
}
/// # Safety
/// `i` comes from traffic_incidents and is not used again.
#[no_mangle]
pub unsafe extern "C" fn traffic_incidents_free(i: *mut Incidents) { if !i.is_null() { drop(Box::from_raw(i)); } }
/// Joins one tile; null when a traffic tile cannot be read. Free the result with traffic_free.
/// # Safety
/// Every pointer covers the count given with it; origin_sections has section_count entries when origins > 0.
#[no_mangle]
pub unsafe extern "C" fn traffic_join(skeleton: *const u8, skeleton_bytes: usize, live: *const u8, live_bytes: usize, roads: *const RoadsIn, misfits: *mut usize) -> *mut Strokes {
    let Some(r) = roads.as_ref() else { return std::ptr::null_mut() };
    let roads = Roads { xy: list(r.xy, 2 * r.points), z: list(r.z, r.points), sections: list(r.sections, r.section_count), roads: list(r.roads, r.road_count),
                        origin: list(r.origin, r.origins), origin_sections: if r.origins > 0 { list(r.origin_sections, r.section_count) } else { &[] } };
    match join(list(skeleton, skeleton_bytes), list(live, live_bytes), &roads) {
        Some((s, m)) => { if !misfits.is_null() { *misfits = m; } Box::into_raw(Box::new(s)) }
        None => std::ptr::null_mut(),
    }
}
/// # Safety
/// `s` comes from traffic_join; the lists live until traffic_free.
#[no_mangle]
pub unsafe extern "C" fn traffic_strokes(s: *const Strokes, xy: *mut *const f32, z: *mut *const f32, points: *mut usize, count: *mut usize) -> *const Stroke {
    *xy = (*s).xy.as_ptr(); *z = if (*s).z.is_empty() { std::ptr::null() } else { (*s).z.as_ptr() }; *points = (*s).xy.len() / 2; *count = (*s).list.len();
    (*s).list.as_ptr()
}
/// # Safety
/// `s` comes from traffic_join and is not used again.
#[no_mangle]
pub unsafe extern "C" fn traffic_free(s: *mut Strokes) { if !s.is_null() { drop(Box::from_raw(s)); } }

#[cfg(test)]
mod tests {
    use super::*;
    const LINE: [f32; 8] = [0.0, 0.0, 0.1, 0.0, 0.2, 0.0, 0.4, 0.0];
    fn one(p: Piece, live: &[Flow], origin: &[u32]) -> Option<Strokes> {
        let all = [Range { first: 0, count: 4 }];
        let o = [Range { first: 0, count: origin.len() as u32 }];
        let roads = Roads { xy: &LINE, z: &[], sections: &all, roads: &[Range { first: 0, count: 1 }], origin, origin_sections: &o };
        let mut out = Strokes::default();
        draw(&p, live, &roads, &mut out).map(|_| out)
    }
    fn piece(start: f32, length: f32, from: f32, to: f32, class: u32) -> Piece { Piece { road: 0, section: 0, start, length, id: 5, side: 0, from, to, class } }
    fn flow(from: f32, to: f32, class: u32) -> Flow { Flow { id: 5, from, to, class } }
    fn xs(s: &Strokes) -> Vec<(u32, Vec<i32>)> {
        s.list.iter().map(|t| (t.class, (t.points.first..t.points.first + t.points.count).map(|i| (s.xy[2 * i as usize] * 1000.0).round() as i32).collect())).collect()
    }
    #[test] fn cuts_by_length_and_follows_the_direction() {
        assert_eq!(xs(&one(piece(0.0, 3.0, 0.0, 1.0, 4), &[flow(0.0, 0.5, 1)], &[]).unwrap()), [(1, vec![0, 100, 200])]);
        assert_eq!(xs(&one(piece(3.0, -3.0, 0.0, 1.0, 4), &[flow(0.0, 0.5, 1)], &[]).unwrap()), [(1, vec![400, 200])]);
        assert_eq!(xs(&one(piece(0.5, 1.5, 0.0, 1.0, 4), &[flow(0.0, 1.0, 0)], &[]).unwrap()), [(0, vec![50, 100, 200])]);
    }
    #[test] fn only_the_part_of_the_road_id_on_this_piece_counts() {
        // The piece is the second half of the road id; the flow covers 25 % .. 75 % of the id = the first half of the piece.
        assert_eq!(xs(&one(piece(0.0, 3.0, 0.5, 1.0, 4), &[flow(0.25, 0.75, 2)], &[]).unwrap()), [(2, vec![0, 100, 200])]);
        assert!(one(piece(0.0, 3.0, 0.5, 1.0, 4), &[flow(0.0, 0.4, 2)], &[]).unwrap().list.is_empty());
    }
    #[test] fn gaps_take_the_pieces_own_class_unless_it_is_four() {
        let live = [flow(0.25, 0.5, 0)];
        assert_eq!(xs(&one(piece(0.0, 3.0, 0.0, 1.0, 3), &live, &[]).unwrap()), [(3, vec![0, 100]), (0, vec![100, 200]), (3, vec![200, 400])]);
        assert_eq!(xs(&one(piece(0.0, 3.0, 0.0, 1.0, 4), &live, &[]).unwrap()), [(0, vec![100, 200])]);
        assert_eq!(xs(&one(piece(0.0, 3.0, 0.0, 1.0, 3), &[], &[]).unwrap()), [(3, vec![0, 100, 200, 400])]);
    }
    #[test] fn curves_count_original_points() {
        // Three original points; the middle one's curve starts at drawn point 1. Half way 1 -> 2 is half the drawn length from 100 to 400.
        assert_eq!(xs(&one(piece(0.0, 1.5, 0.0, 1.0, 4), &[flow(0.0, 1.0, 1)], &[0, 1, 3]).unwrap()), [(1, vec![0, 100, 200, 250])]);
    }
    #[test] fn heights_are_cut_like_the_line() {
        let all = [Range { first: 0, count: 4 }];
        let roads = Roads { xy: &LINE, z: &[10.0, 20.0, 30.0, 50.0], sections: &all, roads: &[Range { first: 0, count: 1 }], origin: &[], origin_sections: &[] };
        let mut out = Strokes::default();
        draw(&piece(3.0, -3.0, 0.0, 1.0, 4), &[flow(0.25, 0.625, 1)], &roads, &mut out).unwrap();
        assert_eq!(out.z.iter().map(|z| z.round() as i32).collect::<Vec<_>>(), [40, 30, 25]);
        assert_eq!(out.xy.len(), 2 * out.z.len());
    }
    #[test] fn paint_follows_apples_table() {
        // a street far out: half of 2 points and the room of 0.5 between the directions; close up on the middle of the road
        assert_eq!((shift(3, 12, 2.0), shift(9, 9, 2.8), shift(6, 19, 18.0)), (1.25, 2.15, 0.0));
        assert!((shift(9, 15, 4.0) - 2.25 * 4.0 / 7.0).abs() < 1e-6);
        assert_eq!(look(0, 3, 16, false), Some((0xff720a23, 4.0)));
        assert_eq!(look(3, 9, 18, false), Some((0xff31c456, 25.0)));
        assert_eq!(look(2, 6, 19, true), Some((0xfff7be14, 25.0)));
        assert_eq!(look(1, 4, 10, false), None);   // local streets have no width at zoom 10-11
        assert_eq!(look(1, 12, 16, false), None);  // other road types carry no traffic
        assert_eq!(look(4, 9, 16, false), None);
    }
    #[test] fn a_piece_that_does_not_fit_is_left_out() {
        assert!(one(piece(0.0, 4.0, 0.0, 1.0, 3), &[], &[]).is_none());
        assert!(one(Piece { road: 7, ..piece(0.0, 1.0, 0.0, 1.0, 3) }, &[], &[]).is_none());
        assert!(one(Piece { section: 1, ..piece(0.0, 1.0, 0.0, 1.0, 3) }, &[], &[]).is_none());
        assert!(one(piece(0.0, 2.0, 0.0, 1.0, 4), &[flow(0.0, 1.0, 1)], &[0, 3]).is_none());
    }
}
