//! sun: where the sun stands now and how strongly the satellite globe shows night (owner 2026-12-25: night view like the iPhone).
//! Used by vk_renderer.cpp (night.hpp) for every satellite picture. Pure maths, the caller passes the time.
//!
//! Read from Apple's code (VectorKit, iOS 24B156): in satellite the light is the real sun (LightingLogic::primaryLightAngles 0x1b6fd7650); night
//! comes in between 7,000 and 8,500 km above the ground (LightingLogic::writeLogicContext 0x1b6fd8658). The regular map has no night side.
//! OURS: the sun's place is the US Naval Observatory's low precision formula, not Apple's own function (not read).

/// Direction from the Earth's centre to the sun, unit length: x through 0 N 0 E, y through 0 N 90 E, z through the North Pole.
pub fn direction(unix_seconds: f64) -> [f64; 3] {
    let days = unix_seconds / 86400.0 - 10957.5;   // since 2000-01-01 12:00
    let anomaly = (357.529 + 0.98560028 * days).to_radians();
    let longitude = (280.459 + 0.98564736 * days + 1.915 * anomaly.sin() + 0.020 * (2.0 * anomaly).sin()).to_radians();
    let tilt = (23.439 - 0.000_000_36 * days).to_radians();
    let (x, y, z) = (longitude.cos(), tilt.cos() * longitude.sin(), tilt.sin() * longitude.sin());
    let turned = (280.460_618_37 + 360.985_647_366_29 * days).rem_euclid(360.0).to_radians();
    [x * turned.cos() + y * turned.sin(), y * turned.cos() - x * turned.sin(), z]
}

/// 0 = no night to be seen, 1 = the full night side. altitude: metres of the camera above the ground.
pub fn night_strength(altitude: f64) -> f64 { ((altitude - 7_000_000.0) / 1_500_000.0).clamp(0.0, 1.0) }

/// # Safety
/// `out` points to three doubles.
#[no_mangle]
pub unsafe extern "C" fn satellite_sun_direction(unix_seconds: f64, out: *mut f64) {
    if !out.is_null() { std::slice::from_raw_parts_mut(out, 3).copy_from_slice(&direction(unix_seconds)); }
}
#[no_mangle]
pub extern "C" fn satellite_night_strength(altitude: f64) -> f64 { night_strength(altitude) }

#[cfg(test)]
mod tests {
    use super::*;
    /// The place on Earth with the sun straight above, degrees north and east.
    fn below(unix_seconds: f64) -> (f64, f64) { let s = direction(unix_seconds); (s[2].asin().to_degrees(), s[1].atan2(s[0]).to_degrees()) }
    // The moments of the seasons and how late or early the sun is come from the almanac, not from the formula above.
    #[test] fn equinox_is_above_the_equator() {
        let (north, east) = below(1_742_461_260.0);   // 2025-03-20 09:01 UTC, the sun is 7.4 minutes late
        assert!(north.abs() < 0.05, "{north}"); assert!((east - 46.6).abs() < 0.2, "{east}");
    }
    #[test] fn december_solstice_is_furthest_south() {
        let (north, east) = below(1_766_329_380.0);   // 2025-12-21 15:03 UTC, the sun is 1.8 minutes early
        assert!((north + 23.44).abs() < 0.02, "{north}"); assert!((east + 46.2).abs() < 0.3, "{east}");
    }
    #[test] fn it_goes_west_fifteen_degrees_an_hour() {
        let (a, b) = (below(1_798_206_000.0).1, below(1_798_209_600.0).1);
        assert!((a - b - 15.0).abs() < 0.05, "{a} {b}");
    }
    #[test] fn night_fades_in_like_on_the_iphone() {
        for (km, strength) in [(400.0, 0.0), (7000.0, 0.0), (7750.0, 0.5), (8500.0, 1.0), (30000.0, 1.0)] {
            assert!((night_strength(km * 1000.0) - strength).abs() < 1e-9, "{km}");
        }
    }
}
