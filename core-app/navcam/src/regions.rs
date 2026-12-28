//! regions: Apple's hiking areas (style 88: chapter 168 = what each area is, chapter 169 = its outline). The iPhone shows the hiking map for a pin or a
//! place card inside one (HikingLogic::_doesLocationIntersectWithParkRegion 0x1b6fb3e9c). Used by hiking.cpp.
//!
//! Read from GeoServices, iOS 24B156: geo::codec::_readRegionMetadata 0x192fab5c4 and _readCompressedPolygons 0x1905d5904.
//! An area has polygons, a polygon has rings (the outside, then its holes), a ring is put together from strips of points that neighbours share.
use crate::packed::{lines, list, Bytes};

/// what: 1 = hiking region, 2 = the iPhone's tip, 4 = pins and place cards. kind: 1 = the region itself, 2 = the ground around it. Both are bits.
#[derive(Debug, Default, Clone)]
pub struct Region { pub what: u64, pub kind: u64, pub id: u64, pub polygons: Vec<Vec<Vec<[f32; 2]>>> }
pub const PLACES: u64 = 4;
pub const ITSELF: u64 = 1;

/// Chapter 168. Property 0 = kind, 1 = what: Yosemite's values only fit what the iPhone asks for (kind 1 or 2, what 1, 2 or 4) in this order.
fn about_areas(about: &[u8]) -> Option<Vec<Region>> {
    let mut r = Bytes::new(about);
    r.number()?; r.number()?;   // which packing was used: each list says it again
    let (count, properties) = (r.number()?, r.number()?);
    if count > 1 << 16 || properties > 16 { return None; }
    let mut values = Vec::new();
    for _ in 0..properties { let n = r.number()?; values.push(list(&mut r, n)?.into_iter()); }
    let has = list(&mut r, count)?;   // bit n = this area has property n
    let mut out = vec![Region::default(); count];
    for (region, has) in out.iter_mut().zip(has) {
        for (n, values) in values.iter_mut().enumerate() {
            if has >> n & 1 == 0 { continue; }
            let v = values.next()?;
            match n { 0 => region.kind = v, 1 => region.what = v, 2 => region.id = v, _ => {} }
        }
    }
    Some(out)
}
pub fn read(about: &[u8], shapes: &[u8]) -> Option<Vec<Region>> {
    let mut out = about_areas(about)?;
    let count = out.len();
    let mut r = Bytes::new(shapes);
    r.number()?; r.number()?;
    let grid = r.number()?;
    r.take(8)?;   // step of the heights, all 0 here
    if grid == 0 || r.number()? != count { return None; }
    let polygons = list(&mut r, count)?;
    let n = r.number()?; let mut rings = list(&mut r, n)?.into_iter();
    let n = r.number()?; let mut strips = list(&mut r, n)?.into_iter();
    let n = r.number()?; let mut strip = list(&mut r, n)?.into_iter().zip(list(&mut r, n)?);
    let n = r.number()?;
    let shape = lines(r.take(n)?)?;
    for (region, polygons) in out.iter_mut().zip(polygons) {
        for _ in 0..polygons {
            let mut polygon = Vec::new();
            for _ in 0..rings.next()? {
                let mut ring: Vec<[f32; 2]> = Vec::new();
                for _ in 0..strips.next()? {
                    let (at, turned) = strip.next()?;
                    let points = shape.strips.get(at as usize)?.iter().map(|p| [p[0] as f32 / grid as f32, p[1] as f32 / grid as f32]);
                    let mut add = |p: [f32; 2]| if ring.last() != Some(&p) { ring.push(p) };
                    if turned != 0 { points.rev().for_each(&mut add) } else { points.for_each(&mut add) }
                }
                if ring.len() > 1 && ring.first() == ring.last() { ring.pop(); }
                polygon.push(ring);
            }
            region.polygons.push(polygon);
        }
    }
    Some(out)
}

/// Is the point (tile units, y up) in an area with these bits?
pub fn inside(regions: &[Region], p: [f32; 2], what: u64, kind: u64) -> bool {
    let in_ring = |ring: &Vec<[f32; 2]>| {
        let mut inside = false;
        for (i, a) in ring.iter().enumerate() {
            let b = ring[(i + 1) % ring.len()];
            if (a[1] > p[1]) != (b[1] > p[1]) && p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0] { inside = !inside; }
        }
        inside
    };
    regions.iter().filter(|r| r.what & what != 0 && r.kind & kind != 0)
        .any(|r| r.polygons.iter().any(|rings| rings.split_first().is_some_and(|(outside, holes)| in_ring(outside) && !holes.iter().any(in_ring))))
}
/// # Safety
/// `about` and `shapes` hold chapters 168 and 169 of a tile of style 88. x, y: tile units, y up. False also when they are not readable.
#[no_mangle]
pub unsafe extern "C" fn hiking_region_at(about: *const u8, about_size: usize, shapes: *const u8, shapes_size: usize, x: f32, y: f32) -> bool {
    if about.is_null() || shapes.is_null() { return false; }
    read(std::slice::from_raw_parts(about, about_size), std::slice::from_raw_parts(shapes, shapes_size)).is_some_and(|r| inside(&r, [x, y], PLACES, ITSELF))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn yosemite_is_an_area_for_pins() {   // chapter 168 of 88/12/687/1583
        let bytes = [0, 2, 10, 3, 10, 8, 1, 2, 4, 1, 3, 0, 0, 0x40, 10, 10, 1, 3, 4, 1, 5, 2, 0x15, 0xb6, 0xdb, 0x60, 1, 15, 1, 0x40, 3, 0x84, 0xd5, 0xdd, 0xca, 0xde, 0xd1, 0x98, 0x92,
                     0x8a, 1, 1, 0, 8, 1, 3, 4, 3, 3, 0x20, 0x78, 0];
        let areas = about_areas(&bytes).unwrap();
        assert_eq!(areas.iter().map(|a| (a.kind, a.what)).collect::<Vec<_>>(), [(1, 1), (1, 6), (1, 4), (1, 4), (1, 4), (1, 4), (1, 4), (1, 4), (1, 4), (2, 1)]);
        assert!(areas[1].id == 0x8a24628de9576a84 && areas.iter().filter(|a| a.id != 0).count() == 1);   // the park itself, for the tip
        assert!(about_areas(&bytes[..40]).is_none());
    }
    #[test] fn a_hole_is_outside() {
        let square = |a: f32, b: f32| vec![[a, a], [b, a], [b, b], [a, b]];
        let area = Region { what: PLACES, kind: ITSELF, id: 0, polygons: vec![vec![square(0.1, 0.9), square(0.4, 0.6)]] };
        let at = |x, y, what| inside(std::slice::from_ref(&area), [x, y], what, ITSELF);
        assert!(at(0.2, 0.3, PLACES) && !at(0.5, 0.5, PLACES) && !at(0.95, 0.5, PLACES) && !at(0.2, 0.3, 1));
    }
}
