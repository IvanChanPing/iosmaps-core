//! Outlines of the white shapes painted on roads (arrows, STOP, ONLY, bikes), traced from the see-through part of Apple's own picture, so the map
//! can draw them as plain triangles at any zoom (road_decal.cpp). Marching squares at half cover, neighbouring crossings joined, then every
//! point that moves the outline by less than TOLERANCE pixels is dropped. Outer edges and holes run in opposite directions.
use std::collections::BTreeMap;

const HALF: f32 = 127.5;
const TOLERANCE: f32 = 0.35;   // pixels; pictures are up to 256 pixels for about 2.5 m of road

/// Closed outlines in picture coordinates 0..1, y down.
pub fn outline(alpha: &[u8], w: usize, h: usize) -> Vec<Vec<[f32; 2]>> {
    if w == 0 || h == 0 || alpha.len() < w * h { return Vec::new(); }
    let (wi, hi) = (w as i64, h as i64);
    let at = |x: i64, y: i64| if x < 0 || y < 0 || x >= wi || y >= hi { 0.0 } else { alpha[(y * wi + x) as usize] as f32 };
    // An edge between two pixel centres: right of (x, y) = across, below it = down.
    let key = |x: i64, y: i64, down: bool| ((y + 1) * (wi + 2) + x + 1) * 2 + i64::from(down);
    let mut next: BTreeMap<i64, i64> = BTreeMap::new();
    let mut place: BTreeMap<i64, [f32; 2]> = BTreeMap::new();
    for y in -1..hi {
        for x in -1..wi {
            let corner = [at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)];   // clockwise
            let inside = corner.map(|v| v > HALF);
            if inside.iter().all(|&i| i == inside[0]) { continue; }
            let edge = [key(x, y, false), key(x + 1, y, true), key(x, y + 1, false), key(x, y, true)];
            let spot = [[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0f32]];
            let cross: Vec<usize> = (0..4).filter(|&k| inside[k] != inside[(k + 1) % 4]).collect();
            for &k in &cross {
                let n = (k + 1) % 4;
                let t = (HALF - corner[k]) / (corner[n] - corner[k]);
                let p = |a: usize| spot[k][a] + (spot[n][a] - spot[k][a]) * t;
                place.insert(edge[k], [(x as f32 + 0.5 + p(0)) / w as f32, (y as f32 + 0.5 + p(1)) / h as f32]);
            }
            // Around the cell each line comes in where the walk enters the shape and goes out where it leaves it. With four crossings the
            // middle decides whether the two painted corners touch.
            let joined = cross.len() == 4 && corner.iter().sum::<f32>() / 4.0 > HALF;
            for (i, &k) in cross.iter().enumerate() {
                if inside[k] { continue; }
                let other = if joined { (i + cross.len() - 1) % cross.len() } else { (i + 1) % cross.len() };
                next.insert(edge[k], edge[cross[other]]);
            }
        }
    }
    let mut out = Vec::new();
    while let Some((&start, _)) = next.iter().next() {
        let (mut ring, mut k) = (Vec::new(), start);
        while let Some(n) = next.remove(&k) { ring.push(place[&k]); k = n; }
        let ring = simplify(&ring, w as f32, h as f32);
        if ring.len() >= 3 { out.push(ring); }
    }
    out
}

fn simplify(ring: &[[f32; 2]], w: f32, h: f32) -> Vec<[f32; 2]> {
    if ring.len() < 4 { return ring.to_vec(); }
    let far = |a: [f32; 2], b: [f32; 2]| ((a[0] - b[0]) * w).hypot((a[1] - b[1]) * h);
    let split = (0..ring.len()).max_by(|&a, &b| far(ring[0], ring[a]).total_cmp(&far(ring[0], ring[b]))).unwrap_or(0);
    let mut keep = vec![false; ring.len() + 1];
    keep[0] = true; keep[split] = true;
    let point = |i: usize| ring[i % ring.len()];
    let mut todo = vec![(0, split), (split, ring.len())];
    while let Some((a, b)) = todo.pop() {
        let (p, q) = (point(a), point(b));
        let (dx, dy) = ((q[0] - p[0]) * w, (q[1] - p[1]) * h);
        let len = dx.hypot(dy);
        let off = |i: usize| {
            let r = point(i);
            if len > 0.0 { (((r[0] - p[0]) * w * dy - (r[1] - p[1]) * h * dx) / len).abs() } else { far(p, r) }
        };
        if let Some(m) = (a + 1..b).max_by(|&i, &j| off(i).total_cmp(&off(j))) {
            if off(m) > TOLERANCE { keep[m] = true; todo.push((a, m)); todo.push((m, b)); }
        }
    }
    (0..ring.len()).filter(|&i| keep[i]).map(point).collect()
}

/// Points (x, y pairs) and points per outline into the caller's room; returns the number of outlines, 0 = nothing painted or no room.
/// # Safety
/// alpha holds w * h bytes, points 2 * point_room floats, lengths ring_room numbers.
#[no_mangle]
pub unsafe extern "C" fn decal_outline(alpha: *const u8, w: usize, h: usize, points: *mut f32, point_room: usize, lengths: *mut u32, ring_room: usize) -> usize {
    let rings = outline(std::slice::from_raw_parts(alpha, w * h), w, h);
    if rings.len() > ring_room || rings.iter().map(Vec::len).sum::<usize>() > point_room { return 0; }
    let mut n = 0;
    for (i, r) in rings.iter().enumerate() {
        *lengths.add(i) = r.len() as u32;
        for p in r { *points.add(2 * n) = p[0]; *points.add(2 * n + 1) = p[1]; n += 1; }
    }
    rings.len()
}
