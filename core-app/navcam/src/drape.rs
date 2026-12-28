//! drape: puts a route line on the raised map (owner 2026-12-23: "not pinned to map height changes though", "if you go over a bridge or
//! up a hill the line would have to change with it"). Called every frame through app/src/main/cpp/route_drape.cpp.
//!
//! A route only has heights at its own points. add_points() adds points every few metres inside the loaded map; heights() then gives
//! every point its height from two sources in the same datum (metres above sea level): the map's ground there, and the route's own height
//! (straight between its points):
//!  - within NEAR of each other: the ground, so the line follows every rise the map draws;
//!  - route well above the ground: the route's height (bridge, flyover);
//!  - route well below: the route's height only if one of its own points says so too (tunnel); otherwise it is a hill between two points
//!    and the line goes over it;
//!  - in between the two blend, so the line never jumps. Ground not loaded (NaN): the route's height.

const NEAR: f64 = 3.0;

/// 0 while route and ground agree (within NEAR), 1 from twice that on.
fn apart(metres: f64) -> f64 { ((metres - NEAR) / NEAR).clamp(0.0, 1.0) }

/// Points of `line` (lat, lon pairs) with extra ones about every `spacing` metres where a segment touches `area` (south, west, north,
/// east). Each result is (lat, lon, position): position 3.25 = a quarter of the way from route point 3 to 4.
fn add_points(line: &[f64], area: [f64; 4], spacing: f64, max_extra: usize, out: &mut Vec<[f64; 3]>) {
    let n = line.len() / 2;
    let mut left = max_extra;
    for i in 0..n {
        let (a, o) = (line[2 * i], line[2 * i + 1]);
        out.push([a, o, i as f64]);
        if i + 1 == n { break; }
        let (b, p) = (line[2 * i + 2], line[2 * i + 3]);
        // Part of the segment inside the area (Liang-Barsky): a long motorway segment spends its points only where the map is.
        let (mut from, mut to) = (0.0f64, 1.0f64);
        for (d, low, high) in [(b - a, area[0] - a, area[2] - a), (p - o, area[1] - o, area[3] - o)] {
            if d == 0.0 { if low > 0.0 || high < 0.0 { to = -1.0; } continue; }
            let (u, v) = (low / d, high / d);
            from = from.max(u.min(v));
            to = to.min(u.max(v));
        }
        let metres = ((b - a) * 111_195.0).hypot((p - o) * 111_195.0 * a.to_radians().cos()) * (to - from);
        if !(to > from && metres > spacing) { continue; }
        let parts = ((metres / spacing).ceil() as usize).min(left + 1);
        left -= parts - 1;
        for k in 0..=parts {
            let t = from + (to - from) * k as f64 / parts as f64;
            if t > 0.0 && t < 1.0 { out.push([a + (b - a) * t, o + (p - o) * t, i as f64 + t]); }
        }
    }
}

/// Height of each point. `ground`: map metres per point (NaN = not loaded). `route`: metres per original route point, or empty for lines
/// without heights, which lie on the ground (unknown ground takes the last known height).
fn heights(points: &[[f64; 3]], route: &[f32], ground: &[f32], out: &mut [f32]) {
    if route.is_empty() {
        let mut last = ground.iter().copied().find(|g| g.is_finite()).unwrap_or(0.0);
        for (o, g) in out.iter_mut().zip(ground) { if g.is_finite() { last = *g; } *o = last; }
        return;
    }
    // How far each route point is below the ground there (tunnel); unknown ground counts as "could be".
    let mut below = vec![1.0f64; route.len()];
    for (p, g) in points.iter().zip(ground) {
        let i = p[2] as usize;
        if p[2].fract() == 0.0 && i < route.len() && g.is_finite() { below[i] = apart((*g - route[i]) as f64); }
    }
    for ((o, p), g) in out.iter_mut().zip(points).zip(ground) {
        let i = (p[2] as usize).min(route.len() - 1);
        let j = (i + 1).min(route.len() - 1);
        let own = route[i] as f64 + (route[j] as f64 - route[i] as f64) * p[2].fract();
        if !g.is_finite() { *o = own as f32; continue; }
        let gap = own - *g as f64;
        let end = if p[2].fract() == 0.0 { below[i] } else { below[i].max(below[j]) };
        let keep = if gap >= 0.0 { apart(gap) } else { apart(-gap).min(end) };
        *o = (*g as f64 + gap * keep) as f32;
    }
}

unsafe fn list<'a, T>(p: *const T, n: usize) -> &'a [T] { if p.is_null() || n == 0 { &[] } else { std::slice::from_raw_parts(p, n) } }

/// Writes up to `capacity` points (3 doubles each) and returns how many; `capacity` must be at least points + max_extra + 2 * points.
/// # Safety
/// `line` holds 2 * points doubles, `area` 4, `out` 3 * capacity.
#[no_mangle]
pub unsafe extern "C" fn drape_points(line: *const f64, points: usize, area: *const f64, spacing: f64, max_extra: usize, out: *mut f64, capacity: usize) -> usize {
    let a = list(area, 4);
    if a.len() < 4 || out.is_null() || spacing <= 0.0 { return 0; }
    let mut found = Vec::with_capacity(points + 64);
    add_points(list(line, 2 * points), [a[0], a[1], a[2], a[3]], spacing, max_extra, &mut found);
    if found.len() > capacity { return 0; }
    std::ptr::copy_nonoverlapping(found.as_ptr() as *const f64, out, 3 * found.len());
    found.len()
}

/// # Safety
/// `points` holds 3 * count doubles from drape_points, `ground` and `out` count floats, `route` route_count floats (0 = none).
#[no_mangle]
pub unsafe extern "C" fn drape_heights(points: *const f64, count: usize, route: *const f32, route_count: usize, ground: *const f32, out: *mut f32) {
    if count == 0 || out.is_null() { return; }
    heights(list(points as *const [f64; 3], count), list(route, route_count), list(ground, count), std::slice::from_raw_parts_mut(out, count));
}

#[cfg(test)]
mod tests {
    use super::*;
    const M: f64 = 1.0 / 111_195.0;   // one metre of latitude in degrees
    const WORLD: [f64; 4] = [-90.0, -180.0, 90.0, 180.0];

    /// Route points at the given metres north with the given heights over `ground`; returns (metres north, drawn height).
    fn run(at: &[f64], route: &[f32], ground: impl Fn(f64) -> f32) -> Vec<(f64, f32)> {
        let line: Vec<f64> = at.iter().flat_map(|m| [m * M, 10.0]).collect();
        let mut p = Vec::new();
        add_points(&line, WORLD, 10.0, 4000, &mut p);
        let g: Vec<f32> = p.iter().map(|q| ground(q[0] / M)).collect();
        let mut h = vec![0.0; p.len()];
        heights(&p, route, &g, &mut h);
        for w in p.windows(2) { assert!(w[1][2] > w[0][2] && (w[1][0] - w[0][0]) / M < 10.01); }
        p.iter().zip(h).map(|(q, h)| (q[0] / M, h)).collect()
    }

    #[test] fn follows_a_hill_between_two_route_points() {
        let hill = |m: f64| (15.0 + 20.0 * (m / 400.0 * std::f64::consts::PI).sin()) as f32;
        for (m, h) in run(&[0.0, 400.0], &[15.0, 15.0], hill) { assert!((h - hill(m)).abs() < 0.01, "{m} {h}"); }
    }
    #[test] fn stays_up_on_a_bridge_over_a_valley_and_does_not_jump() {
        let valley = |m: f64| if (200.0..400.0).contains(&m) { (20.0 - 18.0 * ((m - 200.0) / 200.0 * std::f64::consts::PI).sin()) as f32 } else { 20.0 };
        let r = run(&[0.0, 200.0, 400.0, 600.0], &[20.0, 21.0, 21.0, 20.0], valley);
        assert!(r.iter().filter(|q| (250.0..350.0).contains(&q.0)).all(|q| (q.1 - 21.0).abs() < 0.01));
        assert!(r.windows(2).all(|w| (w[1].1 - w[0].1).abs() < 3.0));
    }
    #[test] fn elevated_road_keeps_its_height_and_tunnel_stays_down() {
        assert!(run(&[0.0, 100.0], &[24.0, 24.0], |_| 15.0).iter().all(|q| q.1 == 24.0));
        assert!(run(&[0.0, 100.0], &[-10.0, -10.0], |_| 15.0).iter().all(|q| q.1 == -10.0));
    }
    #[test] fn unknown_ground_uses_the_route_and_plain_lines_use_the_ground() {
        assert!(run(&[0.0, 100.0], &[7.0, 7.0], |_| f32::NAN).iter().all(|q| q.1 == 7.0));
        assert!(run(&[0.0, 100.0], &[], |m| if m < 50.0 { f32::NAN } else { 9.0 }).iter().all(|q| q.1 == 9.0));
        assert!(run(&[0.0, 100.0], &[], |_| f32::NAN).iter().all(|q| q.1 == 0.0));
    }
    #[test] fn points_are_added_only_where_the_map_is_and_are_capped() {
        let line = [0.0, 0.0, 1.0, 0.0];   // 111 km
        let mut p = Vec::new();
        add_points(&line, [0.5, -1.0, 0.501, 1.0], 10.0, 4000, &mut p);
        assert!(p.len() < 20 && p[1][0] >= 0.5 - 1e-12 && p[p.len() - 2][0] <= 0.501 + 1e-12);
        p.clear();
        add_points(&line, WORLD, 10.0, 100, &mut p);
        assert_eq!(p.len(), 102);
        p.clear();
        add_points(&line, [2.0, 2.0, 3.0, 3.0], 10.0, 100, &mut p);
        assert_eq!(p.len(), 2);
    }
}
