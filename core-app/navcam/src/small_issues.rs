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
}
