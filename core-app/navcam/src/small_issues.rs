//! Shared UI policies for the 22-item audit. Android owns views, HTTP and saved-state storage;
//! this module owns value selection, cache admission and geometry. No I/O or dependencies.
//! The numbered C ABI is mirrored by SmallIssues.kt; all inputs/outputs are counted doubles.
use std::sync::atomic::{AtomicU32, Ordering};

static WALK_AVOIDS: AtomicU32 = AtomicU32::new(0);
static CYCLE_AVOIDS: AtomicU32 = AtomicU32::new(0);

/// Purpose/Invocation: validate stored stops and resumed trips at the JNI boundary.
/// Contract: reject absent/non-finite/out-of-range points; verification: destination tests below.
pub fn point(lat: f64, lon: f64) -> bool {
    lat.is_finite()
        && lon.is_finite()
        && (-90.0..=90.0).contains(&lat)
        && (-180.0..=180.0).contains(&lon)
}

/// Explicit stop coordinates win. A user-location stop uses the captured user fix;
/// the original destination is a fallback only for that same place identity.
pub fn destination(v: &[f64]) -> Vec<f64> {
    if v.len() != 8 {
        return Vec::new();
    }
    let pairs = if v[7] != 0.0 {
        vec![(v[5], v[6])]
    } else if v[4] != 0.0 {
        vec![(v[0], v[1]), (v[2], v[3])]
    } else {
        vec![(v[0], v[1])]
    };
    pairs
        .into_iter()
        .find(|&(lat, lon)| point(lat, lon))
        .map_or_else(Vec::new, |(lat, lon)| vec![lat, lon])
}

/// Purpose/Invocation: retain the selected departure in the time picker and route ETA.
/// Contract: zero means now; verification: scheduled-arrival test below.
pub fn departure(selected_ms: i64, now_ms: i64) -> i64 {
    if selected_ms > 0 {
        selected_ms
    } else {
        now_ms
    }
}

/// Purpose/Invocation: route-row arrival time, in epoch milliseconds.
/// Contract: use the planned departure and saturating arithmetic; verification: scheduled-arrival test.
pub fn eta(now_ms: i64, selected_ms: i64, seconds: i64) -> i64 {
    departure(selected_ms, now_ms).saturating_add(seconds.max(0).saturating_mul(1000))
}

/// Each level is 6 dB above the preceding one, within MediaPlayer/TTS's 0..1 range.
pub fn voice_volume(level: u32) -> f64 {
    2.0_f64.powi(level.min(2) as i32 - 2)
}

/// Circular longitude bounds: remove the largest empty arc, retaining all supplied points.
/// Invocation: map bounds builder; contract: RFC 7946 west > east denotes a date-line crossing.
pub fn bounds(v: &[f64]) -> Vec<f64> {
    if v.is_empty() || v.len() % 2 != 0 || v.chunks_exact(2).any(|p| !point(p[0], p[1])) {
        return Vec::new();
    }
    let south = v.chunks_exact(2).map(|p| p[0]).fold(90.0, f64::min);
    let north = v.chunks_exact(2).map(|p| p[0]).fold(-90.0, f64::max);
    let mut lons: Vec<_> = v.chunks_exact(2).map(|p| p[1].rem_euclid(360.0)).collect();
    lons.sort_by(f64::total_cmp);
    let mut gap = -1.0;
    let mut after = 0;
    for i in 0..lons.len() {
        let next = if i + 1 == lons.len() {
            lons[0] + 360.0
        } else {
            lons[i + 1]
        };
        if next - lons[i] > gap {
            gap = next - lons[i];
            after = (i + 1) % lons.len();
        }
    }
    vec![
        south,
        longitude(lons[after]),
        north,
        longitude(lons[(after + lons.len() - 1) % lons.len()]),
    ]
}

fn longitude(value: f64) -> f64 {
    (value + 180.0).rem_euclid(360.0) - 180.0
}

/// Missing link heading/pitch retain the current camera; explicit values are normalized/bounded.
/// Invocation: showLinkArea; verification: direct Rust policy checks, Android camera separately.
pub fn orientation(v: &[f64]) -> Vec<f64> {
    if v.len() != 4 || !v[2].is_finite() || !v[3].is_finite() {
        return Vec::new();
    }
    vec![
        if v[0].is_finite() {
            v[0].rem_euclid(360.0)
        } else {
            v[2]
        },
        if v[1].is_finite() {
            v[1].clamp(0.0, 60.0)
        } else {
            v[3]
        },
    ]
}

/// The displayed bitmap is fitted into the viewport before its zoom transform.
pub fn pan(v: &[f64]) -> Vec<f64> {
    if v.len() != 7 || v.iter().any(|n| !n.is_finite()) || v[..4].iter().any(|&n| n <= 0.0) {
        return vec![0.0, 0.0];
    }
    let fit = (v[2] / v[0]).min(v[3] / v[1]);
    let scale = v[4].clamp(1.0, 5.0);
    let x = ((v[0] * fit * scale - v[2]) / 2.0).max(0.0);
    let y = ((v[1] * fit * scale - v[3]) / 2.0).max(0.0);
    vec![v[5].clamp(-x, x), v[6].clamp(-y, y)]
}

/// Purpose/Invocation: transit-detail and update admission on their existing request owners.
/// Contract: an active request is not duplicated; clock reset expires a cached value.
/// Verification: exact TTL boundary tests below; Android lifecycle is checked separately.
pub fn expired(loaded_ms: f64, now_ms: f64, ttl_ms: f64, loading: bool) -> bool {
    !loading && (loaded_ms <= 0.0 || now_ms < loaded_ms || now_ms - loaded_ms >= ttl_ms.max(0.0))
}

/// Purpose/Invocation: Look Around prefetch/open cache decision.
/// Contract: proximity alone never caches a failed load; verification: retry tests below.
pub fn reusable(near: bool, ready: bool, loading: bool) -> bool {
    near && (ready || loading)
}

/// Bit 0 stairs, bit 1 hills, bit 2 busy roads: actual GeoServices user-preference fields.
pub fn set_avoids(v: &[f64]) -> bool {
    if v.len() != 5 {
        return false;
    }
    let flag = |i: usize, bit: u32| if v[i] != 0.0 { bit } else { 0 };
    WALK_AVOIDS.store(flag(0, 1) | flag(1, 2) | flag(2, 4), Ordering::Release);
    CYCLE_AVOIDS.store(flag(3, 2) | flag(4, 4), Ordering::Release);
    true
}

#[no_mangle]
/// Purpose/Invocation: existing C++ protobuf writer reads per-transport settings.
/// Contract: acquire-load only; car and unknown transports receive no pedestrian flags.
/// Verification: preference transport test below.
pub extern "C" fn ui_route_avoids(transport: u32) -> u32 {
    match transport {
        2 => WALK_AVOIDS.load(Ordering::Acquire),
        3 => CYCLE_AVOIDS.load(Ordering::Acquire),
        _ => 0,
    }
}

/// Metres east and north of `a` to `b`, flat: only used for a few kilometres.
fn metres(a: (f64, f64), b: (f64, f64)) -> (f64, f64) {
    let one = 6_371_000.0_f64.to_radians();
    ((b.1 - a.1) * one * a.0.to_radians().cos(), (b.0 - a.0) * one)
}

/// Purpose/Invocation: where the car is in a tunnel, from the Bluetooth beacons on its walls (TunnelBeacons.kt, once a second).
/// Contract: input = the position before this one {lat, lng, age in s}, how many beacons, per beacon {lat, lng, dBm, age in s}, then this
/// function's own earlier answers {lat, lng, age in s}, oldest first. Output = {lat, lng, speed m/s, course deg}, -1 = not known yet;
/// empty = nothing to go by, so the caller keeps the estimate it has. The nearest beacons weigh most (weighted centroid: signal
/// amplitude). A beacon farther away than a car can have driven is a fake or a mistake in the list and does not count.
pub fn beacon_position(v: &[f64]) -> Vec<f64> {
    if v.len() < 4 || !point(v[0], v[1]) || !(v[2] >= 0.0) {
        return Vec::new();
    }
    let before = (v[0], v[1]);
    let reach = 200.0 + 60.0 * v[2];
    let n = v[3] as usize;
    let Some(earlier) = v.get(4 + 4 * n..) else {
        return Vec::new();
    };
    let (mut east, mut north, mut sum) = (0.0, 0.0, 0.0);
    for b in v[4..4 + 4 * n].chunks_exact(4) {
        if !point(b[0], b[1]) || !(0.0..=2.0).contains(&b[3]) {
            continue;
        }
        let (x, y) = metres(before, (b[0], b[1]));
        if x.hypot(y) > reach {
            continue;
        }
        let weight = 10.0_f64.powf(b[2] / 20.0);
        east += weight * x;
        north += weight * y;
        sum += weight;
    }
    if !(sum > 0.0) {
        return Vec::new();
    }
    let one = 6_371_000.0_f64.to_radians();
    let here = (
        before.0 + north / sum / one,
        before.1 + east / sum / one / before.0.to_radians().cos(),
    );
    let (mut speed, mut course) = (-1.0, -1.0);
    if let Some(from) = earlier.chunks_exact(3).find(|e| (3.0..=8.0).contains(&e[2])) {
        let (x, y) = metres((from[0], from[1]), here);
        let moved = x.hypot(y);
        speed = if moved < 10.0 { 0.0 } else { moved / from[2] };
        if moved >= 15.0 {
            course = x.atan2(y).to_degrees().rem_euclid(360.0);
        }
    }
    vec![here.0, here.1, speed, course]
}

/// Purpose/Invocation: does a route pass beacons from the list? Only then the app asks for the Bluetooth permission.
/// Contract: input = how many beacons, per beacon {lat, lng}, then the route's {lat, lng}; within 60 m of the line counts.
pub fn passes_beacons(v: &[f64]) -> bool {
    let Some(n) = v.first().map(|n| *n as usize) else {
        return false;
    };
    let Some(line) = v.get(1 + 2 * n..) else {
        return false;
    };
    let line: Vec<(f64, f64)> = line.chunks_exact(2).map(|p| (p[0], p[1])).collect();
    v[1..1 + 2 * n].chunks_exact(2).any(|b| {
        let b = (b[0], b[1]);
        line.windows(2).any(|s| {
            if b.0 < s[0].0.min(s[1].0) - 0.001 || b.0 > s[0].0.max(s[1].0) + 0.001 {
                return false;
            }
            let (from, to) = (metres(b, s[0]), metres(b, s[1]));
            let (dx, dy) = (to.0 - from.0, to.1 - from.1);
            let long = dx * dx + dy * dy;
            let t = if long > 0.0 { (-(from.0 * dx + from.1 * dy) / long).clamp(0.0, 1.0) } else { 0.0 };
            (from.0 + t * dx).hypot(from.1 + t * dy) <= 60.0
        })
    })
}

/// Purpose/Invocation: did the beacons work on a drive through a tunnel? Asked when good GPS is back (TunnelBeacons.kt, the background test).
/// Contract: input = {lat, lng} of the last good GPS before and the first one after, seconds between them, how many different known beacons
/// were heard, our first answer {lat, lng, seconds after GPS was lost}, our last one {lat, lng, seconds before it was back}, metres between
/// all our answers, then the list {lat, lng}. Output: empty = not a tunnel with listed beacons; 1 = worked: enough beacons, and they fit GPS at
/// both ends and lead from one to the other; 0 = did not.
pub fn tunnel_test(v: &[f64]) -> Vec<f64> {
    if v.len() < 13 {
        return Vec::new();
    }
    let (from, to) = ((v[0], v[1]), (v[2], v[3]));
    let apart = |a: (f64, f64), b: (f64, f64)| {
        let (x, y) = metres(a, b);
        x.hypot(y)
    };
    let listed = |p: (f64, f64)| v[13..].chunks_exact(2).any(|b| apart(p, (b[0], b[1])) <= 500.0);
    let through = apart(from, to);
    if !(v[4] >= 15.0 && through >= 500.0 && listed(from) && listed(to)) {
        return Vec::new();
    }
    let fits = |gps, ours, seconds: f64| apart(gps, ours) <= 200.0 + 40.0 * seconds;
    let worked = v[5] >= 5.0
        && fits(from, (v[6], v[7]), v[8])
        && fits(to, (v[9], v[10]), v[11])
        && v[12] >= 0.5 * through
        && v[12] <= 2.5 * through + 500.0;
    vec![worked as u8 as f64]
}

/// Purpose/Invocation: counted numeric JNI dispatch; Android owns object/reference lifetimes.
/// Contract: each operation validates its arity; invalid operations return an empty result.
/// Verification: direct policy/FFI tests below; no Android runtime claim.
pub fn policy(kind: u32, v: &[f64]) -> Vec<f64> {
    match kind {
        0 => destination(v),
        1 if v.len() == 3 && v.iter().all(|n| n.is_finite()) => {
            vec![eta(v[0] as i64, v[1] as i64, v[2] as i64) as f64]
        }
        2 if v.len() == 1 => vec![voice_volume(v[0].clamp(0.0, 2.0) as u32)],
        3 => orientation(v),
        4 => bounds(v),
        5 if v.len() == 4 => vec![
            (v[0] + v[2]) / 2.0,
            longitude(
                v[1] + if v[1] <= v[3] {
                    v[3] - v[1]
                } else {
                    v[3] + 360.0 - v[1]
                } / 2.0,
            ),
        ],
        6 => pan(v),
        7 if v.len() == 4 => vec![expired(v[0], v[1], v[2], v[3] != 0.0) as u8 as f64],
        8 if v.len() == 3 => vec![reusable(v[0] != 0.0, v[1] != 0.0, v[2] != 0.0) as u8 as f64],
        9 if v.len() == 2 => vec![(v[0].is_finite() && v[0] == v[1]) as u8 as f64],
        10 => vec![set_avoids(v) as u8 as f64],
        11 if v.len() == 2 => vec![departure(v[0] as i64, v[1] as i64) as f64],
        12 if v.len() == 6 => vec![
            (point(v[4], v[5])
                && v[4] >= v[0]
                && v[4] <= v[2]
                && if v[1] <= v[3] {
                    v[5] >= v[1] && v[5] <= v[3]
                } else {
                    v[5] >= v[1] || v[5] <= v[3]
                }) as u8 as f64,
        ],
        // Installer/download ownership fences cleanup; only installed or superseded builds are eligible.
        13 if v.len() == 4 => {
            vec![(v[3] == 0.0 && (v[0] <= v[1] || v[2] > 0.0 && v[0] < v[2])) as u8 as f64]
        }
        // GitHub: Retry-After wins; primary exhaustion uses reset; other rate limits wait one minute.
        14 if v.len() == 5 => {
            let wait = if v[2].is_finite() && v[2] >= 0.0 {
                v[2] * 1000.0
            } else if v[4] == 0.0 && v[3].is_finite() {
                (v[3] * 1000.0 - v[1]).max(0.0)
            } else {
                60_000.0
            };
            vec![(v[0] as i64).saturating_add(wait as i64) as f64]
        }
        15 => beacon_position(v),
        16 => vec![passes_beacons(v) as u8 as f64],
        17 => tunnel_test(v),
        _ => Vec::new(),
    }
}

/// Returns the output length; writes only when capacity is sufficient.
/// # Safety
/// `input` holds `length` doubles (or is null when length is zero). If non-null,
/// `output` holds `capacity` writable doubles, disjoint from the input.
#[no_mangle]
pub unsafe extern "C" fn ui_policy(
    kind: u32,
    input: *const f64,
    length: usize,
    output: *mut f64,
    capacity: usize,
) -> usize {
    if input.is_null() && length != 0 {
        return 0;
    }
    let values = if length == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(input, length)
    };
    let result = policy(kind, values);
    if !output.is_null() && capacity >= result.len() {
        std::ptr::copy_nonoverlapping(result.as_ptr(), output, result.len());
    }
    result.len()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rfc7946_fiji_box_uses_the_five_degree_arc() {
        // Authoritative published example, RFC 7946 section 5.2 (lon/lat order converted at the ABI).
        assert_eq!(
            bounds(&[-20.0, 177.0, -16.0, -178.0]),
            vec![-20.0, 177.0, -16.0, -178.0]
        );
        assert_eq!(
            policy(5, &[-20.0, 177.0, -16.0, -178.0]),
            vec![-18.0, 179.5]
        );
        assert_eq!(
            policy(12, &[-20.0, 177.0, -16.0, -178.0, -20.0, 177.0]),
            vec![1.0]
        );
    }

    #[test]
    fn edited_destination_uses_its_own_point() {
        assert_eq!(
            destination(&[40.7813, -73.9735, 40.7587, -73.9787, 0.0, 40.0, -74.0, 0.0]),
            vec![40.7813, -73.9735]
        );
        assert!(destination(&[f64::NAN, 0.0, 40.0, -74.0, 0.0, 40.0, -74.0, 0.0]).is_empty());
        assert_eq!(
            destination(&[0.0, 0.0, 0.0, 0.0, 0.0, 40.0, -74.0, 1.0]),
            vec![40.0, -74.0]
        );
    }

    #[test]
    fn scheduled_arrival_and_picker_retain_departure() {
        assert_eq!(
            eta(1_700_000_000_000, 1_700_000_060_000, 120),
            1_700_000_180_000
        );
        assert_eq!(eta(1_700_000_000_000, 0, 120), 1_700_000_120_000);
        assert_eq!(
            departure(1_700_000_060_000, 1_700_000_000_000),
            1_700_000_060_000
        );
    }

    #[test]
    fn all_three_voice_levels_are_distinct_and_bounded() {
        assert_eq!(
            [voice_volume(0), voice_volume(1), voice_volume(2)],
            [0.25, 0.5, 1.0]
        );
    }

    #[test]
    fn image_cannot_be_panned_out_of_view() {
        assert_eq!(
            pan(&[400.0, 200.0, 400.0, 800.0, 2.0, 1000.0, -1000.0]),
            vec![200.0, -0.0]
        );
        assert_eq!(
            pan(&[400.0, 200.0, 400.0, 800.0, 1.0, 20.0, 20.0]),
            vec![0.0, 0.0]
        );
    }

    #[test]
    fn failures_are_retryable_and_only_fresh_ready_data_is_cached() {
        assert!(!reusable(true, false, false));
        assert!(reusable(true, false, true));
        assert!(reusable(true, true, false));
        assert!(expired(1000.0, 31_000.0, 30_000.0, false));
        assert!(!expired(1000.0, 30_999.0, 30_000.0, false));
        assert!(!expired(0.0, 31_000.0, 30_000.0, true));
        assert_eq!(policy(9, &[1.0, 2.0]), vec![0.0]);
    }

    #[test]
    fn preferences_preserve_each_transport_and_ffi_capacity() {
        assert!(set_avoids(&[1.0, 0.0, 1.0, 1.0, 0.0]));
        assert_eq!(ui_route_avoids(2), 5);
        assert_eq!(ui_route_avoids(3), 2);
        assert_eq!(ui_route_avoids(0), 0);
        let input = [400.0, 200.0, 400.0, 800.0, 2.0, 1000.0, -1000.0];
        let mut output = [77.0];
        assert_eq!(
            unsafe { ui_policy(6, input.as_ptr(), input.len(), output.as_mut_ptr(), 1) },
            2
        );
        assert_eq!(output, [77.0]);
    }

    // Queens-Midtown Tunnel, numbers 66-70 of the MTA list: about 30 m apart, going west.
    const TUBE: [(f64, f64); 5] = [
        (40.741433, -73.954112),
        (40.741433, -73.9544745),
        (40.7414214, -73.9548306),
        (40.7414906, -73.9555471),
        (40.7415531, -73.9558988),
    ];

    #[test]
    fn beacons_place_the_car_nearest_the_strongest() {
        // One beacon: exactly there. The position before is 30 m back, one second old.
        let one = beacon_position(&[TUBE[0].0, TUBE[0].1, 1.0, 1.0, TUBE[1].0, TUBE[1].1, -60.0, 0.1]);
        assert!((one[0] - TUBE[1].0).abs() < 1e-7 && (one[1] - TUBE[1].1).abs() < 1e-7);
        assert_eq!(&one[2..], &[-1.0, -1.0]);
        // Two beacons, 20 dB apart = ten to one: a tenth of the way, 1/11, from the strong one to the weak one.
        let two = beacon_position(&[
            TUBE[0].0, TUBE[0].1, 1.0, 2.0, TUBE[0].0, TUBE[0].1, -60.0, 0.1, TUBE[1].0, TUBE[1].1, -80.0, 0.1,
        ]);
        assert!((two[1] - (TUBE[0].1 + (TUBE[1].1 - TUBE[0].1) / 11.0)).abs() < 1e-7);
    }

    #[test]
    fn beacons_give_speed_and_course_after_some_seconds() {
        // From beacon 66 to 69 in 6 s: 121 m, about 20 m/s, due west.
        let p = beacon_position(&[
            TUBE[2].0, TUBE[2].1, 1.0, 1.0, TUBE[3].0, TUBE[3].1, -60.0, 0.1, TUBE[0].0, TUBE[0].1, 6.0,
        ]);
        assert!((p[2] - 20.1).abs() < 0.3, "{}", p[2]);
        assert!((p[3] - 273.0).abs() < 2.0, "{}", p[3]);
        // Standing in a jam: no speed, and no direction made up from noise.
        let jam = beacon_position(&[
            TUBE[3].0, TUBE[3].1, 1.0, 1.0, TUBE[3].0, TUBE[3].1, -60.0, 0.1, TUBE[3].0, TUBE[3].1, 6.0,
        ]);
        assert_eq!(&jam[2..], &[0.0, -1.0]);
    }

    #[test]
    fn unbelievable_or_old_beacons_leave_the_estimate_alone() {
        // Someone at home in Boston pretending to be a New York beacon, and the other way round.
        assert!(beacon_position(&[42.36, -71.06, 1.0, 1.0, TUBE[0].0, TUBE[0].1, -40.0, 0.1]).is_empty());
        // Heard 3 s ago; none at all; no position before; a list that is cut short.
        assert!(beacon_position(&[TUBE[0].0, TUBE[0].1, 1.0, 1.0, TUBE[1].0, TUBE[1].1, -60.0, 3.0]).is_empty());
        assert!(beacon_position(&[TUBE[0].0, TUBE[0].1, 1.0, 0.0]).is_empty());
        assert!(beacon_position(&[f64::NAN, f64::NAN, -1.0, 1.0, TUBE[1].0, TUBE[1].1, -60.0, 0.1]).is_empty());
        assert!(beacon_position(&[TUBE[0].0, TUBE[0].1, 1.0, 2.0, TUBE[1].0, TUBE[1].1, -60.0, 0.1]).is_empty());
        // A fake one next to a real one: only the real one counts.
        let p = beacon_position(&[
            TUBE[0].0, TUBE[0].1, 1.0, 2.0, 40.9, -73.9, -30.0, 0.1, TUBE[1].0, TUBE[1].1, -80.0, 0.1,
        ]);
        assert!((p[1] - TUBE[1].1).abs() < 1e-7);
    }

    #[test]
    fn only_a_route_through_the_tunnel_passes_beacons() {
        let ask = |line: &[f64]| {
            let mut v = vec![2.0, TUBE[1].0, TUBE[1].1, TUBE[3].0, TUBE[3].1];
            v.extend_from_slice(line);
            policy(16, &v)
        };
        // Two far points: the line between them runs through the tube.
        assert_eq!(ask(&[40.7414, -73.9500, 40.7416, -73.9580]), vec![1.0]);
        // 200 m north of it, and no line at all.
        assert_eq!(ask(&[40.7433, -73.9500, 40.7433, -73.9580]), vec![0.0]);
        assert_eq!(ask(&[]), vec![0.0]);
        assert_eq!(policy(16, &[]), vec![0.0]);
    }

    #[test]
    fn a_tunnel_drive_says_yes_only_when_beacons_and_gps_agree() {
        // Queens-Midtown Tunnel: in at beacon 66, out about 1.9 km farther in Manhattan; the list here is its two ends.
        let (west, east) = ((40.7468, -73.9755), TUBE[0]);
        let ask = |heard: f64, first: (f64, f64), last: (f64, f64), path: f64, from: (f64, f64)| {
            tunnel_test(&[
                from.0, from.1, west.0, west.1, 100.0, heard, first.0, first.1, 2.0, last.0, last.1, 2.0, path, east.0, east.1, west.0, west.1,
            ])
        };
        assert_eq!(ask(60.0, TUBE[1], west, 1950.0, east), vec![1.0]);
        // Nothing heard; numbers that lead somewhere else at the far end; numbers that jump to and fro.
        assert_eq!(ask(0.0, (0.0, 0.0), (0.0, 0.0), 0.0, east), vec![0.0]);
        assert_eq!(ask(60.0, TUBE[1], TUBE[3], 1950.0, east), vec![0.0]);
        assert_eq!(ask(60.0, TUBE[1], west, 9000.0, east), vec![0.0]);
        // GPS lost somewhere without beacons at both ends: no answer at all. The same for input that is cut short.
        assert!(ask(0.0, (0.0, 0.0), (0.0, 0.0), 0.0, (40.70, -73.90)).is_empty());
        assert!(tunnel_test(&[0.0; 12]).is_empty());
    }
}
