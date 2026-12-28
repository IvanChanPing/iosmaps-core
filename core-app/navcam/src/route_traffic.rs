//! route_traffic: slow parts of the blue route line in the traffic colours, as iOS Maps draws them (owner 2026-12-25: "see if iOS makes
//! part of blue line red for traffic": it does). Called every picture through app/src/main/cpp/route_drape.cpp.
//!
//! Read from VectorKit 24B156: -[VKPolylineOverlay updateTraffic:] 0x1b6b8ec88 pairs Apple's trafficColors with trafficColorOffsets (metres
//! from the start of the route, where that colour begins); 0x1b6faeca4 lets one colour run into the next over 20 m (VKDebugSettings
//! routeTrafficTransitionDistance), half on each side of the change and never past the middle of a part. Colours: route style 5430
//! 0 #681725, 1 #EF3839, 2 #FFC917; 3 is the blue of the route itself, and so is 4, "nothing known". Two colours mix evenly as the screen shows them.

const TRANSITION: f64 = 20.0;

fn paint(class: i32, own: u32) -> u32 {
    let rgb = match class { 0 => 0x681725, 1 => 0xEF3839, 2 => 0xFFC917, _ => return own };
    (own & 0xFF00_0000) | rgb
}

fn mix(a: u32, b: u32, t: f64) -> u32 {
    [0, 8, 16, 24].iter().fold(0, |c, s| {
        let (x, y) = (((a >> s) & 255) as f64, ((b >> s) & 255) as f64);
        c | (((x + (y - x) * t).round() as u32) << s)
    })
}

/// Colour changes along the route: (from metre, to metre, colour before, colour after). `parts` = class, offset, class, offset ...
fn changes(parts: &[i32], own: u32) -> Vec<(f64, f64, u32, u32)> {
    let p: Vec<(f64, u32)> = parts.chunks_exact(2).map(|c| (c[1] as f64, paint(c[0], own))).collect();
    let mut out = Vec::new();
    for i in 1..p.len() {
        let (at, before, after) = (p[i].0, p[i - 1], p.get(i + 1));
        if !(at > before.0) || before.1 == p[i].1 { continue; }
        let room = after.map_or(f64::INFINITY, |a| (a.0 - at).max(0.0) / 2.0);
        out.push(((at - TRANSITION / 2.0).max((at + before.0) / 2.0), at + (TRANSITION / 2.0).min(room), before.1, p[i].1));
    }
    out
}

fn colour(changes: &[(f64, f64, u32, u32)], first: u32, metres: f64) -> u32 {
    let i = changes.partition_point(|c| c.0 <= metres);
    if i == 0 { return first; }
    let c = changes[i - 1];
    if metres >= c.1 { c.3 } else { mix(c.2, c.3, (metres - c.0) / (c.1 - c.0)) }
}

/// Metres between two places (WGS84, short distances): Apple's offsets are metres on that ellipsoid.
fn metres(a: &[f64], b: &[f64]) -> f64 {
    let (s, c) = ((a[0] + b[0]) / 2.0).to_radians().sin_cos();
    let k = 1.0 - 0.006_694_379_990_14 * s * s;
    let east = 6_378_137.0 / k.sqrt();
    let north = east * (1.0 - 0.006_694_379_990_14) / k;
    let turn = (b[1] - a[1] + 540.0).rem_euclid(360.0) - 180.0;
    ((b[0] - a[0]).to_radians() * north).hypot(turn.to_radians() * c * east)
}

/// `line` (lat, lon, height) with a point added where a change of colour starts and ends. Result: lat, lon, height, metres from the route's start.
fn add_points(line: &[[f64; 3]], start: f64, changes: &[(f64, f64, u32, u32)], out: &mut Vec<[f64; 4]>) {
    let stops: Vec<f64> = changes.iter().flat_map(|c| [c.0, c.1]).collect();
    let mut at = start;
    let mut next = stops.partition_point(|s| *s <= at);
    for (i, p) in line.iter().enumerate() {
        if i > 0 {
            let q = line[i - 1];
            let to = at + metres(&q[..2], &p[..2]);
            while next < stops.len() && stops[next] < to {
                let t = (stops[next] - at) / (to - at);
                out.push([q[0] + (p[0] - q[0]) * t, q[1] + (p[1] - q[1]) * t, q[2] + (p[2] - q[2]) * t, stops[next]]);
                next += 1;
            }
            at = to;
        }
        out.push([p[0], p[1], p[2], at]);
    }
}

unsafe fn list<'a, T>(p: *const T, n: usize) -> &'a [T] { if p.is_null() || n == 0 { &[] } else { std::slice::from_raw_parts(p, n) } }

/// Writes the line with its extra points (4 doubles each) and returns how many; 0 = no traffic colour on it. `capacity`: points + parts.
/// # Safety
/// `line` holds 3 * points doubles, `parts` 2 * count numbers, `out` 4 * capacity doubles.
#[no_mangle]
pub unsafe extern "C" fn route_traffic_points(line: *const f64, points: usize, start: f64, parts: *const i32, count: usize, out: *mut f64, capacity: usize) -> usize {
    let c = changes(list(parts, 2 * count), 0xFF00_0000);
    if out.is_null() { return 0; }
    let mut found = Vec::with_capacity(points + 2 * c.len());
    add_points(list(line as *const [f64; 3], points), start, &c, &mut found);
    if found.len() > capacity { return 0; }
    std::ptr::copy_nonoverlapping(found.as_ptr() as *const f64, out, 4 * found.len());
    found.len()
}

/// The colour at each of `along` (metres from the route's start). own = the route's colour, ARGB.
/// # Safety
/// `parts` holds 2 * count numbers, `along` and `out` n.
#[no_mangle]
pub unsafe extern "C" fn route_traffic_colours(parts: *const i32, count: usize, own: u32, along: *const f32, n: usize, out: *mut u32) {
    if n == 0 || out.is_null() { return; }
    let parts = list(parts, 2 * count);
    let c = changes(parts, own);
    let first = parts.first().map_or(own, |k| paint(*k, own));
    for (o, m) in std::slice::from_raw_parts_mut(out, n).iter_mut().zip(list(along, n)) { *o = if m.is_nan() { own } else { colour(&c, first, *m as f64) }; }
}

#[cfg(test)]
mod tests {
    use super::*;
    const BLUE: u32 = 0xFF1197FF;
    // Apple's answer for a drive through London, 2026-12-24
    const LONDON: [i32; 10] = [4, 0, 2, 4689, 4, 4882, 1, 22298, 4, 22628];
    fn at(parts: &[i32], m: f64) -> u32 { colour(&changes(parts, BLUE), paint(parts[0], BLUE), m) }

    #[test] fn slow_parts_are_yellow_and_red_the_rest_stays_blue() {
        for (m, c) in [(0.0, BLUE), (4678.0, BLUE), (4700.0, 0xFFFFC917), (4871.0, 0xFFFFC917), (4893.0, BLUE), (22400.0, 0xFFEF3839), (30000.0, BLUE)] {
            assert_eq!(at(&LONDON, m), c, "{m}");
        }
        assert_eq!(at(&LONDON, 4689.0), mix(BLUE, 0xFFFFC917, 0.5));   // the change itself lies in the middle of the 20 m
    }
    #[test] fn a_short_part_blends_only_to_its_middle_and_keeps_its_colour_there() {
        let p = [4, 0, 1, 100, 4, 108];
        assert_eq!(at(&p, 104.0), 0xFFEF3839);
        assert_eq!((at(&p, 90.0), at(&p, 118.0)), (BLUE, BLUE));
    }
    #[test] fn odd_answers_change_nothing() {
        assert!(changes(&[], BLUE).is_empty() && changes(&[4, 0], BLUE).is_empty() && changes(&[4, 0, 3, 50, 4, 80], BLUE).is_empty());
        assert!(changes(&[1, 50, 2, 50, 4, 20], BLUE).is_empty());   // offsets that do not grow
    }
    #[test] fn points_are_added_where_a_colour_changes_also_when_the_car_is_under_way() {
        let north = |m: f64| [51.5 + m / 111_257.5, 0.0, m / 10.0];   // one degree of latitude there is 111.2575 km
        for start in [0.0, 4685.0] {
            let line = [north(0.0), north(6000.0 - start)];
            let c = changes(&LONDON, BLUE);
            let mut out = Vec::new();
            add_points(&line, start, &c, &mut out);
            let along: Vec<f64> = out.iter().map(|p| p[3]).collect();
            let want: Vec<f64> = [start].into_iter().chain([4679.0, 4699.0, 4872.0, 4892.0].into_iter().filter(|m| *m > start)).collect();
            assert!(along.len() == want.len() + 1 && along.iter().zip(&want).all(|(a, b)| (a - b).abs() < 1e-6), "{along:?}");
            assert!((along[along.len() - 1] - 6000.0).abs() < 1.0);
            for p in &out { assert!((p[2] * 10.0 + start - p[3]).abs() < 1.0); }   // heights go with their place
        }
    }
}
