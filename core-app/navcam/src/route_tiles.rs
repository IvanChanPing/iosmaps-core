//! route_tiles: which map squares a trip needs, so that they can be fetched at its start and the map stays whole where the phone has no
//! signal (owner 2026-12-25 "nav shoul pre downloa entir rout at star"). Called by app/src/main/cpp/core.cpp (setRouteTiles), once per route and level.
//!
//! cover() walks the route and gives every square within `side` squares of it, nearest part of the route first, each once.

use std::collections::HashSet;

/// Web Mercator place of a point, 0..1, y down.
fn world(lat: f64, lon: f64) -> (f64, f64) {
    let s = lat.clamp(-85.05, 85.05).to_radians().sin();
    ((lon + 180.0) / 360.0, 0.5 - ((1.0 + s) / (1.0 - s)).ln() / (4.0 * std::f64::consts::PI))
}

/// Squares of level `z` within `side` squares of `line` (lat, lon pairs), at most `most`.
pub fn cover(line: &[f64], z: u32, side: f64, most: usize) -> Vec<(u32, u32)> {
    let n = (1u64 << z) as f64;
    let mut seen = HashSet::new();
    let mut out = Vec::new();
    let mut add = |x: f64, y: f64| {
        for ty in ((y - side).floor().max(0.0) as i64)..=((y + side).floor().min(n - 1.0) as i64) {
            for tx in ((x - side).floor() as i64)..=((x + side).floor() as i64) {
                let key = (tx.rem_euclid(n as i64) as u32, ty as u32);
                if out.len() < most && seen.insert(key) { out.push(key); }
            }
        }
    };
    let mut last: Option<(f64, f64)> = None;
    for p in line.chunks_exact(2).filter(|p| p[0].is_finite() && p[1].is_finite()) {
        let (x, y) = world(p[0], p[1]);
        let (x, y) = (x * n, y * n);
        if let Some((a, b)) = last {
            // Steps of a quarter of a square: no square on the way is stepped over. The short way across the date line.
            let dx = { let d = x - a; if d.abs() > n / 2.0 { d - n * d.signum() } else { d } };
            let steps = (dx.hypot(y - b) * 4.0).ceil().max(1.0) as usize;
            for k in 1..=steps { let t = k as f64 / steps as f64; add(a + dx * t, b + (y - b) * t); }
        } else { add(x, y); }
        last = Some((x, y));
    }
    out
}

/// `line`: `points` lat, lon pairs. Writes x, y pairs to `out` (room for `most` pairs) and returns how many.
/// # Safety
/// `line` holds 2 * points numbers, `out` has room for 2 * most.
#[no_mangle]
pub unsafe extern "C" fn route_tiles_cover(line: *const f64, points: usize, z: u32, side: f64, most: usize, out: *mut u32) -> usize {
    if line.is_null() || out.is_null() || points == 0 || z > 22 || !(side >= 0.0) { return 0; }
    let found = cover(std::slice::from_raw_parts(line, 2 * points), z, side, most);
    for (i, (x, y)) in found.iter().enumerate() { *out.add(2 * i) = *x; *out.add(2 * i + 1) = *y; }
    found.len()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_square_on_the_way_once_and_in_order() {
        let line = [41.48, -81.70, 41.50, -81.68, 41.61, -81.667];
        let tiles = cover(&line, 15, 0.75, 10_000);
        assert_eq!(tiles.len(), tiles.iter().collect::<HashSet<_>>().len());
        for k in 0..=1000 {
            let t = k as f64 / 1000.0;
            let (a, b) = if t < 0.3 { (0, t / 0.3) } else { (2, (t - 0.3) / 0.7) };
            let (x0, y0) = world(line[a], line[a + 1]);
            let (x1, y1) = world(line[a + 2], line[a + 3]);
            let (x, y) = ((x0 + (x1 - x0) * b) * 32768.0, (y0 + (y1 - y0) * b) * 32768.0);
            for (dx, dy) in [(0.0, 0.0), (0.7, 0.0), (-0.7, 0.0), (0.0, 0.7), (0.0, -0.7)] {
                assert!(tiles.contains(&((x + dx).floor() as u32, (y + dy).floor() as u32)));
            }
        }
        let start = world(line[0], line[1]);
        assert!((tiles[0].0 as f64 - start.0 * 32768.0).abs() < 2.0 && (tiles[0].1 as f64 - start.1 * 32768.0).abs() < 2.0);
    }

    #[test]
    fn short_way_across_the_date_line() {
        let tiles = cover(&[0.0, 179.9, 0.0, -179.9], 10, 0.0, 1000);
        assert!(tiles.len() <= 3 && tiles.iter().any(|t| t.0 == 1023) && tiles.iter().any(|t| t.0 == 0));
    }

    #[test]
    fn stops_at_the_limit() { assert_eq!(cover(&[40.0, -74.0, 41.0, -73.0], 17, 1.0, 50).len(), 50); }
}
