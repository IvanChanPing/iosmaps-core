//! drape: puts a route line on the raised map (owner 2026-12-23: "not pinned to map height changes though", "if you go over a bridge or
//! up a hill the line would have to change with it"). Called every frame through app/src/main/cpp/route_drape.cpp.
//!
//! A route only has heights at its own points. add_points() adds points every few metres inside the loaded map; heights() then gives every
//! point its height: straight between the route's own points, as iOS does (RouteElevationSource::shouldDrapeOnTerrain = 0). The ground is
//! only for lines without heights. Until 2026-12-25 route and ground were mixed while less than 6 m apart; the ground raster does not know
//! bridges, so at every overpass the line sank up to 3 m under the road (owner: "at points where it would go over a road that was over
//! another road"). Checked with Apple's data (tools-notes/bridges/routedeck.py): the route's height is within 0.3 m of the drawn street,
//! the raster up to 7.5 m off.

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
    for (o, p) in out.iter_mut().zip(points) {
        let i = (p[2] as usize).min(route.len() - 1);
        let j = (i + 1).min(route.len() - 1);
        *o = (route[i] as f64 + (route[j] as f64 - route[i] as f64) * p[2].fract()) as f32;
    }
}

/// Height at `at` (lat, lon) between two neighbouring route points (lat, lon, metres): the line is cut where the car is, between them.
fn between(a: [f64; 3], b: [f64; 3], at: [f64; 2]) -> f64 {
    let east = a[0].to_radians().cos();
    let (n, e) = (b[0] - a[0], (b[1] - a[1]) * east);
    let long = n * n + e * e;
    let t = if long > 0.0 { (((at[0] - a[0]) * n + (at[1] - a[1]) * east * e) / long).clamp(0.0, 1.0) } else { 0.0 };
    a[2] + (b[2] - a[2]) * t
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

#[no_mangle]
pub extern "C" fn route_height_between(a_lat: f64, a_lon: f64, a_metres: f64, b_lat: f64, b_lon: f64, b_metres: f64, lat: f64, lon: f64) -> f32 {
    between([a_lat, a_lon, a_metres], [b_lat, b_lon, b_metres], [lat, lon]) as f32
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

    #[test] fn stays_on_the_road_over_another_road() {
        // A street at 9 m over a road that lies 5 m lower for 30 m: the raster shows the lower road, the line must not dip.
        let r = run(&[0.0, 25.0, 50.0, 75.0], &[9.0, 9.2, 9.2, 9.0], |m| if (20.0..50.0).contains(&m) { 4.0 } else { 9.0 });
        assert!(r.iter().all(|q| (9.0..=9.21).contains(&q.1)), "{r:?}");
    }
    #[test] fn under_a_bridge_it_stays_on_its_own_road() {
        assert!(run(&[0.0, 25.0, 50.0], &[4.0, 4.0, 4.0], |m| if (10.0..40.0).contains(&m) { 9.0 } else { 4.0 }).iter().all(|q| q.1 == 4.0));
    }
    #[test] fn elevated_road_keeps_its_height_and_tunnel_stays_down() {
        assert!(run(&[0.0, 100.0], &[24.0, 24.0], |_| 15.0).iter().all(|q| q.1 == 24.0));
        assert!(run(&[0.0, 100.0], &[-10.0, -10.0], |_| 15.0).iter().all(|q| q.1 == -10.0));
        for (m, h) in run(&[0.0, 100.0], &[0.0, 10.0], |_| 15.0) { assert!((h as f64 - m / 10.0).abs() < 0.01); }
    }
    #[test] fn the_line_cut_at_the_car_has_the_height_of_the_road_there() {
        let (a, b) = ([40.0, -80.0, 10.0], [40.0 + 20.0 * M, -80.0, 12.0]);
        for (m, h) in [(-5.0, 10.0), (0.0, 10.0), (5.0, 10.5), (20.0, 12.0), (30.0, 12.0)] { assert!((between(a, b, [40.0 + m * M, -80.0]) - h).abs() < 1e-6); }
        assert_eq!(between(a, a, [40.0, -80.0]), 10.0);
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
