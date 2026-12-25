//! venues: which floor every shape and name of an indoor map belongs to (Apple tiles of style 30, chapter 137). Owner 2026-12-25 "Indoor area too".
//! Read from GeoServices, iOS 24B156: geo::codec::_readVenues 0x1905dccb4; checked on the JFK tile 15/9668/12328 (6 buildings, 21 floors).
//! Used by indoor.cpp on the tile workers. Shapes, names and texts themselves are ordinary vector tile chapters (vmp4.cpp).
//! The outlines at its end: decodeSectionEncoding 0x1905b69d4 / 0x192f9083c. Which place the floor button belongs to: VectorKit venuesInProximityToWorldPoint
//! 0x1b6fd029c, its order 0x1b6fd3840 and VenueLogic::runBeforeLayout 0x1b6518588.
//! Bits run from the highest to the lowest. width = 5 bits + 1; number = a width, then that many bits; signed = number, then a sign bit unless it is 0.

struct Bits<'a> { data: &'a [u8], at: usize }
impl Bits<'_> {
    fn take(&mut self, count: u32) -> Option<u64> {
        if count > 64 || self.at + count as usize > self.data.len() * 8 { return None; }
        let mut v = 0u64;
        for _ in 0..count { v = v << 1 | (self.data[self.at / 8] >> (7 - self.at % 8) & 1) as u64; self.at += 1; }
        Some(v)
    }
    fn width(&mut self) -> Option<u32> { Some(self.take(5)? as u32 + 1) }
    fn number(&mut self) -> Option<u32> { let w = self.width()?; Some(self.take(w)? as u32) }
    fn signed(&mut self) -> Option<i32> { let v = self.number()? as i32; Some(if v != 0 && self.take(1)? == 1 { v.wrapping_neg() } else { v }) }
    /// Pairs of indices with fixed widths.
    fn links(&mut self, a: u32, b: u32) -> Option<Vec<(u32, u32)>> {
        let n = self.number()?;
        let mut out = Vec::new();
        for _ in 0..n { out.push((self.take(a)? as u32, self.take(b)? as u32)); }
        Some(out)
    }
}

pub const NO_TEXT: u32 = u32::MAX;
/// One floor. building 0 = it belongs to the whole place. name, short_name: where the texts start in chapter 10.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Floor { pub venue: u64, pub building: u64, pub ordinal: i32, pub usual: i32, pub name: u32, pub short_name: u32 }

type Ring = Vec<[f64; 2]>;
/// A place (building 0) or one of its buildings with its whole outline in tile units, y up; it reaches past the tile.
#[derive(Debug, Default, Clone)]
pub struct Outline { pub venue: u64, pub building: u64, pub rings: Vec<Ring> }
/// shapes, points: pairs (floor, shape) and (floor, point). Every place comes before its buildings in `outlines`.
#[derive(Debug, Default)]
pub struct Venues { pub floors: Vec<Floor>, pub shapes: Vec<(u32, u32)>, pub points: Vec<(u32, u32)>, pub outlines: Vec<Outline> }

/// The rings of a point section and how fine its grid is. No curves: outlines never have any, so a section with curves is refused.
fn section(b: &mut Bits) -> Option<(Vec<Vec<[i64; 2]>>, f64)> {
    let (rings, _points) = (b.number()?, b.number()?);
    let (grid, run, step, whole) = (b.take(5)? as u32, b.take(5)? as u32, b.take(4)? as u32, b.take(5)? as u32);
    if b.take(1)? == 1 || grid == 0 { return None; }
    fn signed(b: &mut Bits, w: u32) -> Option<i64> { let v = b.take(w)? as i64; Some(if w > 0 && v >> (w - 1) == 1 { v - (1 << w) } else { v }) }
    let mut out = Vec::new();
    for _ in 0..rings {
        let mut at = [signed(b, whole)?, signed(b, whole)?];
        let (more, w) = (b.take(run)?, b.take(step)? as u32);
        if more > 0 && w == 0 { return None; }
        let mut ring = vec![at];
        for _ in 0..more { at = [at[0] + signed(b, w)?, at[1] + signed(b, w)?]; ring.push(at); }
        out.push(ring);
    }
    Some((out, ((1u64 << grid) - 1) as f64))
}

pub fn read(data: &[u8]) -> Option<Venues> {
    let mut b = Bits { data, at: 0 };
    let venue_bits = b.width()?;
    let mut venues = Vec::new();
    let mut moved = Vec::new();   // where the outlines of each place start
    for _ in 0..b.take(venue_bits)? { venues.push(b.take(64)?); moved.push([b.signed()? as i64, b.signed()? as i64]); }
    let linked = b.number()?;
    let (point_bits, shape_bits) = (b.width()?, b.width()?);
    for _ in 0..linked { b.take(venue_bits + point_bits)?; }
    let building_bits = b.width()?;
    let mut buildings = Vec::new();
    let mut of_venue = Vec::new();
    for _ in 0..b.take(building_bits)? {
        let venue = b.take(venue_bits)? as usize;
        let id = b.take(64)?;
        b.take(64)?;   // the building as a business
        let usual = b.signed()?;
        b.number()?; b.number()?;   // the middle of the building
        buildings.push((*venues.get(venue)?, id, usual));
        of_venue.push(venue);
    }
    b.links(building_bits, point_bits)?;
    let floor_bits = b.width()?;
    let (of_venues, of_buildings) = (b.take(floor_bits)?, b.take(floor_bits)?);
    let text_bits = b.width()?;
    let mut out = Venues::default();
    for i in 0..of_venues + of_buildings {
        let (venue, building, usual) = if i < of_venues { (*venues.get(b.take(venue_bits)? as usize)?, 0, 0) } else { *buildings.get(b.take(building_bits)? as usize)? };
        b.take(64)?;
        let ordinal = b.signed()?;
        let (name, short_name) = if b.take(1)? == 1 { (b.take(text_bits)? as u32, b.take(text_bits)? as u32) } else { (NO_TEXT, NO_TEXT) };
        out.floors.push(Floor { venue, building, ordinal, usual, name, short_name });
    }
    out.shapes = b.links(floor_bits, shape_bits)?;
    out.points = b.links(floor_bits, point_bits)?;
    b.number()?;   // parts in all
    for kind in 1..=4 {   // rooms, shops, ... : each on one floor, with its shapes and (not the first kind) its names
        let part_bits = b.width()?;
        let mut on = Vec::new();
        for _ in 0..b.take(part_bits)? { on.push(b.take(floor_bits)? as u32); b.take(64)?; }
        if kind > 1 { for (part, point) in b.links(part_bits, point_bits)? { out.points.push((*on.get(part as usize)?, point)); } }
        for (part, shape) in b.links(part_bits, shape_bits)? { out.shapes.push((*on.get(part as usize)?, shape)); }
    }
    let floors = out.floors.len() as u32;
    if out.shapes.iter().chain(&out.points).any(|(floor, _)| *floor >= floors) { return None; }
    let mut counts = Vec::new();
    for _ in 0..venues.len() + buildings.len() { counts.push(b.number()? as usize); }
    if counts.iter().any(|n| *n > 0) {
        let (rings, grid) = section(&mut b)?;
        let mut rings = rings.into_iter();
        for (i, count) in counts.into_iter().enumerate() {
            let (place, building) = if i < venues.len() { (i, 0) } else { (of_venue[i - venues.len()], buildings[i - venues.len()].1) };
            let mut o = Outline { venue: venues[place], building, rings: Vec::new() };
            for _ in 0..count { o.rings.push(rings.next()?.into_iter().map(|p| [(p[0] + moved[place][0]) as f64 / grid, (p[1] + moved[place][1]) as f64 / grid]).collect()); }
            out.outlines.push(o);
        }
    }
    Some(out)
}

/// The outlines of one tile on the map: world 0..1, y down. Kept with the tile (indoor.cpp).
pub struct Places { outlines: Vec<(Outline, Ring)> }   // with the convex outline around the rings
/// Convex outline around all points, counter-clockwise (Andrew's monotone chain).
fn around(rings: &[Ring]) -> Ring {
    let mut p: Ring = rings.iter().flatten().copied().collect();
    p.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    p.dedup();
    if p.len() < 3 { return p; }
    let mut out: Ring = Vec::new();
    for half in 0..2 {
        let start = out.len();
        for i in 0..p.len() {
            let q = if half == 0 { p[i] } else { p[p.len() - 1 - i] };
            while out.len() >= start + 2 {
                let (a, b) = (out[out.len() - 2], out[out.len() - 1]);
                if (b[0] - a[0]) * (q[1] - a[1]) - (b[1] - a[1]) * (q[0] - a[0]) > 0.0 { break; }
                out.pop();
            }
            out.push(q);
        }
        out.pop();
    }
    out
}
/// 0 inside the convex outline, else how far away it is.
fn distance(hull: &Ring, p: [f64; 2]) -> f64 {
    let mut best = f64::INFINITY;
    let mut outside = hull.len() < 3;
    for (i, a) in hull.iter().enumerate() {
        let b = hull[(i + 1) % hull.len()];
        let (d, r) = ([b[0] - a[0], b[1] - a[1]], [p[0] - a[0], p[1] - a[1]]);
        outside |= d[0] * r[1] - d[1] * r[0] < 0.0;
        let long = d[0] * d[0] + d[1] * d[1];
        let t = if long > 0.0 { ((r[0] * d[0] + r[1] * d[1]) / long).clamp(0.0, 1.0) } else { 0.0 };
        best = best.min((r[0] - d[0] * t).hypot(r[1] - d[1] * t));
    }
    if outside { best } else { 0.0 }
}
fn contains(rings: &[Ring], p: [f64; 2]) -> bool {
    let mut inside = false;
    for ring in rings { for (i, a) in ring.iter().enumerate() {
        let b = ring[(i + 1) % ring.len()];
        if (a[1] > p[1]) != (b[1] > p[1]) && p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0] { inside = !inside; }
    } }
    inside
}
/// How near the middle of the screen a place must be, in world widths (about 115 m in New York).
const REACH: f64 = 3.814697265625e-06;
/// The place the floor button belongs to and its building: one that contains the middle of the screen, then the one of before, then the nearest.
pub fn focus(tiles: &[&Places], at: [f64; 2], before: u64) -> Option<(u64, u64)> {
    let all = || tiles.iter().flat_map(|t| &t.outlines);
    let place = all().filter(|(o, _)| o.building == 0)
        .map(|(o, hull)| (contains(&o.rings, at), o.venue == before, distance(hull, at), o.venue)).filter(|p| p.2 < REACH)
        .min_by(|a, b| b.0.cmp(&a.0).then(b.1.cmp(&a.1)).then(a.2.total_cmp(&b.2)))?.3;
    let building = all().filter(|(o, _)| o.venue == place && o.building != 0).map(|(o, hull)| (distance(hull, at), o.building)).min_by(|a, b| a.0.total_cmp(&b.0));
    Some((place, building.map_or(0, |b| b.1)))
}
/// # Safety
/// `data` holds `size` bytes of chapter 137 of the tile z/x/y. Null = no places. Freed with venue_places_free.
#[no_mangle]
pub unsafe extern "C" fn venue_places(data: *const u8, size: usize, z: u32, x: u32, y: u32) -> *mut Places {
    if data.is_null() || z > 30 { return std::ptr::null_mut(); }
    let Some(v) = read(std::slice::from_raw_parts(data, size)) else { return std::ptr::null_mut() };
    let n = (1u64 << z) as f64;
    let outlines = v.outlines.into_iter().map(|mut o| {
        for p in o.rings.iter_mut().flatten() { *p = [(x as f64 + p[0]) / n, (y as f64 + 1.0 - p[1]) / n]; }
        let hull = around(&o.rings);
        (o, hull)
    }).collect();
    Box::into_raw(Box::new(Places { outlines }))
}
/// # Safety
/// `places` comes from venue_places and is not used again; null is fine.
#[no_mangle]
pub unsafe extern "C" fn venue_places_free(places: *mut Places) { if !places.is_null() { drop(Box::from_raw(places)); } }
/// # Safety
/// `tiles` holds `count` pointers from venue_places. False = no place near the middle (x, y in world 0..1).
#[no_mangle]
pub unsafe extern "C" fn venue_focus(tiles: *const *const Places, count: usize, x: f64, y: f64, before: u64, venue: *mut u64, building: *mut u64) -> bool {
    if tiles.is_null() || count == 0 { return false; }
    let list: Vec<&Places> = std::slice::from_raw_parts(tiles, count).iter().filter_map(|t| t.as_ref()).collect();
    let Some(found) = focus(&list, [x, y], before) else { return false };
    *venue = found.0;
    *building = found.1;
    true
}

/// The floors, at most `room` of them; returns how many there are, 0 = none or not readable.
/// # Safety
/// `data` holds `size` bytes, `out` has room for `room` floors (may be null when room is 0).
#[no_mangle]
pub unsafe extern "C" fn venue_floors(data: *const u8, size: usize, out: *mut Floor, room: usize) -> usize {
    if data.is_null() { return 0; }
    let Some(v) = read(std::slice::from_raw_parts(data, size)) else { return 0 };
    for (i, floor) in v.floors.iter().take(room).enumerate() { *out.add(i) = *floor; }
    v.floors.len()
}

/// The floor of every shape and of every point as its place in venue_floors + 1; what belongs to none stays as it is.
/// # Safety
/// `data` holds `size` bytes, `shape_floor` / `point_floor` have room for `shapes` / `points` numbers.
#[no_mangle]
pub unsafe extern "C" fn venue_links(data: *const u8, size: usize, shape_floor: *mut u32, shapes: usize, point_floor: *mut u32, points: usize) -> bool {
    if data.is_null() { return false; }
    let Some(v) = read(std::slice::from_raw_parts(data, size)) else { return false };
    for (list, out, room) in [(&v.shapes, shape_floor, shapes), (&v.points, point_floor, points)] {
        for (floor, at) in list { if (*at as usize) < room { *out.add(*at as usize) = floor + 1; } }
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    #[derive(Default)]
    struct Out { bits: Vec<bool> }
    impl Out {
        fn put(&mut self, v: u64, n: u32) -> &mut Self { for i in (0..n).rev() { self.bits.push(v >> i & 1 == 1); } self }
        fn width(&mut self, w: u32) -> &mut Self { self.put(w as u64 - 1, 5) }
        fn number(&mut self, v: u32) -> &mut Self { let w = (32 - v.leading_zeros()).max(1); self.width(w).put(v as u64, w) }
        fn signed(&mut self, v: i32) -> &mut Self { self.number(v.unsigned_abs()); if v != 0 { self.put((v < 0) as u64, 1); } self }
        fn bytes(&self) -> Vec<u8> { self.bits.chunks(8).map(|c| c.iter().enumerate().fold(0, |b, (i, on)| b | (*on as u8) << (7 - i))).collect() }
    }
    /// One place, one building with a floor below ground and one above, a floor outline, a room and a name.
    fn sample() -> Vec<u8> {
        let mut o = Out::default();
        o.width(2).put(1, 2).put(77, 64).signed(0).signed(-3);
        o.number(1).width(4).width(5).put(0, 2).put(3, 4);
        o.width(2).put(1, 2).put(0, 2).put(88, 64).put(99, 64).signed(-1).number(0).number(5);
        o.number(0);
        o.width(3).put(0, 3).put(2, 3).width(6);
        o.put(0, 2).put(11, 64).signed(-1).put(1, 1).put(20, 6).put(30, 6);
        o.put(0, 2).put(12, 64).signed(2).put(0, 1);
        o.number(1).put(1, 3).put(9, 5);
        o.number(0);
        o.number(1);
        o.width(1).put(0, 1).number(0);
        o.width(1).put(1, 1).put(0, 3).put(500, 64).number(1).put(0, 1).put(6, 4).number(1).put(0, 1).put(17, 5);
        for _ in 0..2 { o.width(1).put(0, 1).number(0).number(0); }
        o.number(1).number(1);   // outlines: one of the place, one of the building
        o.number(2).number(8).put(4, 5).put(3, 5).put(3, 4).put(6, 5).put(0, 1);
        for (x, y, w) in [(1, 4, 8i64), (2, 5, 2)] {   // squares; deltas of 5 bits
            o.put(x, 6).put(y, 6).put(3, 3).put(5, 3);
            for (dx, dy) in [(w, 0), (0, w), (-w, 0)] { o.put(dx as u64 & 31, 5).put(dy as u64 & 31, 5); }
        }
        o.bytes()
    }
    #[test] fn floors_shapes_and_names() {
        let v = read(&sample()).unwrap();
        assert_eq!(v.floors, [Floor { venue: 77, building: 88, ordinal: -1, usual: -1, name: 20, short_name: 30 },
                              Floor { venue: 77, building: 88, ordinal: 2, usual: -1, name: NO_TEXT, short_name: NO_TEXT }]);
        assert_eq!((v.shapes, v.points), (vec![(1, 9), (0, 17)], vec![(0, 6)]));
        let part = |v: f64| v / 15.0;   // the place is moved by 0, -3
        assert_eq!(v.outlines[0].rings, [[[1.0, 1.0], [9.0, 1.0], [9.0, 9.0], [1.0, 9.0]].map(|p| p.map(part)).to_vec()]);
        assert_eq!((v.outlines[1].venue, v.outlines[1].building, v.outlines[1].rings[0][2]), (77, 88, [4.0, 4.0].map(part)));
    }
    #[test] fn for_the_map() {
        let d = sample();
        let (mut shapes, mut points) = ([0u32; 12], [0u32; 7]);
        assert_eq!(unsafe { venue_floors(d.as_ptr(), d.len(), std::ptr::null_mut(), 0) }, 2);
        assert!(unsafe { venue_links(d.as_ptr(), d.len(), shapes.as_mut_ptr(), 12, points.as_mut_ptr(), 7) });
        assert_eq!((shapes[9], points[6], shapes.iter().sum::<u32>()), (2, 1, 2));   // shape 17 is outside the room given
    }
    fn square(venue: u64, building: u64, x: f64, y: f64, w: f64) -> (Outline, Ring) {
        let rings = vec![vec![[x, y], [x + w, y], [x + w, y + w], [x, y + w]]];
        (Outline { venue, building, rings: rings.clone() }, around(&rings))
    }
    #[test] fn the_button_belongs_to_the_right_place() {
        let m = REACH / 10.0;
        let t = Places { outlines: vec![square(1, 0, 0.5, 0.5, m), square(2, 0, 0.5 + 3.0 * m, 0.5, m), square(1, 11, 0.5, 0.5, m / 4.0), square(1, 12, 0.5 + m / 2.0, 0.5, m / 4.0)] };
        let at = |x: f64, before| focus(&[&t], [0.5 + x * m, 0.5 + 0.1 * m], before);
        assert_eq!(at(0.1, 2), Some((1, 11)));    // inside the first, whatever was before
        assert_eq!(at(0.9, 0), Some((1, 12)));    // its nearest building
        assert_eq!(at(2.5, 0), Some((2, 0)));     // between both: the nearest
        assert_eq!(at(2.5, 1), Some((1, 12)));    // between both: the one of before stays
        assert_eq!(at(30.0, 1), None);            // too far away
    }
    #[test] fn broken_data_is_refused() {
        let d = sample();
        for n in 0..d.len() { assert!(read(&d[..n]).is_none(), "{n}"); }
        assert!(read(&[0xff; 40]).is_none());
    }
}
