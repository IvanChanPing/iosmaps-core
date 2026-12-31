//! zilch: the packed track shapes in Apple's public transport routes (geo.TransitDecoderData.zilchPoints), one piece per stretch between
//! two stops, the even height samples of a walking or cycling route, and the dashes of a walk on the map. Used by apple_planner.cpp, core_jni.cpp.
//!
//! Read from GeoServices, iOS 24B156: zilch::Message::decode 0x190869918 -> decode_v3_v4 0x19086a760, getEliasGamma 0x19086b9cc,
//! getRice 0x19086ba9c. Bits count from the lowest bit of each byte; a number of several bits has its highest bit first. Longitude comes
//! before latitude, both as parts of 2^32 of a turn. Versions 3 and 4 are read (the app asks for 4); 4 adds a height to every point.

const HEADING: u32 = 9;
const WAY: u32 = 5;
const CLASS: u32 = 4;

struct Bits<'a> { data: &'a [u8], at: usize }
impl Bits<'_> {
    fn left(&self) -> usize { self.data.len() * 8 - self.at }
    fn bit(&mut self) -> Option<u32> {
        let b = *self.data.get(self.at / 8)? >> (self.at % 8) & 1;
        self.at += 1;
        Some(b as u32)
    }
    fn get(&mut self, n: u32) -> Option<u32> { (0..n).try_fold(0u32, |v, _| Some(v << 1 | self.bit()?)) }
    fn gamma(&mut self) -> Option<u32> {
        let mut zeros = 0;
        while self.bit()? == 0 { zeros += 1; if zeros > 31 { return None; } }
        Some(1 << zeros | self.get(zeros)?)
    }
    fn rice(&mut self, k: u32) -> Option<u32> {
        let mut q = 0u32;
        while self.bit()? == 1 { q += 1; }
        Some(q.checked_mul(1 << k)?.wrapping_add(self.get(k)?))
    }
    /// Sign first, then the size of the step.
    fn step(&mut self, k: u32) -> Option<u32> {
        let minus = self.bit()? == 1;
        let size = self.rice(k)?;
        Some(if minus { size.wrapping_neg() } else { size })
    }
    fn road(&mut self) -> Option<()> { self.get(HEADING)?; self.get(WAY)?; self.get(CLASS)?; Some(()) }
}

fn degrees(x: u32, y: u32) -> [f64; 2] {
    let turn = 360.0 / 4294967296.0;
    let lng = x as f64 * turn;
    [y as f64 * turn - 90.0, if lng >= 180.0 { lng - 360.0 } else { lng }]
}

/// [latitude, longitude] of every point; None when the data is cut off or of another version.
pub fn points(data: &[u8]) -> Option<Vec<[f64; 2]>> {
    let mut b = Bits { data, at: 0 };
    let version = b.get(8)?;
    if version != 3 && version != 4 { return None; }
    let high = version == 4;
    let n = b.gamma()? as usize;
    let mut k = [0u32; 3];
    for v in k.iter_mut().take(if high { 3 } else { 2 }) { *v = b.gamma()? - 1; if *v > 31 { return None; } }
    let (mut x, mut y) = (b.get(32)?, b.get(32)?);
    if high { b.get(1)?; b.get(32)?; }
    b.road()?;
    if n > b.left() { return None; }   // every further point takes more than one bit
    let mut out = Vec::with_capacity(n);
    out.push(degrees(x, y));
    for _ in 1..n {
        x = x.wrapping_add(b.step(k[0])?);
        y = y.wrapping_add(b.step(k[1])?);
        if high { b.step(k[2])?; }
        if b.get(2)? != 1 { b.road()?; }   // 1 = the same road as before
        out.push(degrees(x, y));
    }
    Some(out)
}

/// `count` heights at even distances, from heights at uneven ones (`at` rises).
pub fn even(at: &[f64], heights: &[f64], count: usize) -> Vec<f64> {
    let n = at.len();
    if n < 2 || heights.len() != n || count < 2 || at[n - 1] <= at[0] { return Vec::new(); }
    let mut i = 1;
    (0..count).map(|s| {
        let d = at[0] + (at[n - 1] - at[0]) * s as f64 / (count - 1) as f64;
        while i < n - 1 && at[i] < d { i += 1; }
        let span = at[i] - at[i - 1];
        let part = if span > 0.0 { ((d - at[i - 1]) / span).clamp(0.0, 1.0) } else { 1.0 };
        heights[i - 1] + (heights[i] - heights[i - 1]) * part
    }).collect()
}

/// The drawn pieces of a dashed line: `on` metres drawn, `off` metres left out, beginning with a drawn piece; a pair of NaN ends each piece.
/// Longer steps when there would be more than `most` pieces.
pub fn dashes(line: &[[f64; 2]], on: f64, off: f64, most: f64) -> Vec<[f64; 2]> {
    let r = 6371000.0f64.to_radians();
    let length = |a: [f64; 2], b: [f64; 2]| ((b[0] - a[0]) * r).hypot((b[1] - a[1]) * r * a[0].to_radians().cos());
    let total: f64 = line.windows(2).map(|w| length(w[0], w[1])).sum();
    if !(on > 0.0 && off > 0.0 && total > 0.0 && total.is_finite()) { return Vec::new(); }
    let longer = (total / (on + off) / most).max(1.0);
    let (on, off) = (on * longer, off * longer);
    let (mut drawn, mut left, mut out) = (true, on, vec![line[0]]);
    for w in line.windows(2) {
        let all = length(w[0], w[1]);
        let mut at = 0.0;
        while all - at > left {
            at += left;
            let part = at / all;
            out.push([w[0][0] + (w[1][0] - w[0][0]) * part, w[0][1] + (w[1][1] - w[0][1]) * part]);
            if drawn { out.push([f64::NAN; 2]); }
            drawn = !drawn;
            left = if drawn { on } else { off };
        }
        left -= all - at;
        if drawn { out.push(w[1]); }
    }
    out
}

/// # Safety
/// `line` has `n` points; `out` has room for `room` points (or is null with room 0). Returns how many points there are.
#[no_mangle]
pub unsafe extern "C" fn route_dashes(line: *const [f64; 2], n: usize, on: f64, off: f64, out: *mut [f64; 2], room: usize) -> usize {
    if line.is_null() || n < 2 { return 0; }
    let all = dashes(std::slice::from_raw_parts(line, n), on, off, 60.0);
    if !out.is_null() { for (i, p) in all.iter().take(room).enumerate() { *out.add(i) = *p; } }
    all.len()
}

/// # Safety
/// `data` has `size` bytes; `out` has room for `room` points (or is null with room 0). Returns how many points there are, 0 = not readable.
#[no_mangle]
pub unsafe extern "C" fn zilch_points(data: *const u8, size: usize, out: *mut [f64; 2], room: usize) -> usize {
    if data.is_null() { return 0; }
    let Some(all) = points(std::slice::from_raw_parts(data, size)) else { return 0 };
    if !out.is_null() { for (i, p) in all.iter().take(room).enumerate() { *out.add(i) = *p; } }
    all.len()
}

/// # Safety
/// `at` and `heights` have `n` numbers, `out` has room for `count`. False = nothing written.
#[no_mangle]
pub unsafe extern "C" fn even_heights(at: *const f64, heights: *const f64, n: usize, out: *mut f64, count: usize) -> bool {
    if at.is_null() || heights.is_null() || out.is_null() { return false; }
    let v = even(std::slice::from_raw_parts(at, n), std::slice::from_raw_parts(heights, n), count);
    for (i, h) in v.iter().enumerate() { *out.add(i) = *h; }
    !v.is_empty()
}

#[cfg(test)]
mod tests {
    use super::*;
    // New York, 28 St to 23 St on the 6 train: Apple says 353 m.
    const PIECE: &str = "c0c2e1a78d3f79743e33350080bce77560980000";
    fn piece() -> Vec<u8> { (0..PIECE.len()).step_by(2).map(|i| u8::from_str_radix(&PIECE[i..i + 2], 16).unwrap()).collect() }
    fn metres(a: [f64; 2], b: [f64; 2]) -> f64 {
        let r = 6371000.0f64.to_radians();
        ((a[0] - b[0]) * r).hypot((a[1] - b[1]) * r * a[0].to_radians().cos())
    }
    #[test] fn a_real_piece_runs_from_station_to_station() {
        let p = points(&piece()).unwrap();
        let length: f64 = p.windows(2).map(|w| metres(w[0], w[1])).sum();
        assert!((length - 353.0).abs() < 2.0, "{length}");
        assert!(metres(p[0], [40.74614547194644, -73.98213213635192]) < 60.0, "{p:?}");
        assert!(metres(p[p.len() - 1], [40.743083078864416, -73.98430204344548]) < 60.0, "{p:?}");
    }
    #[test] fn broken_pieces_are_refused() {
        let good = piece();
        for n in 0..good.len() - 4 { assert!(points(&good[..n]).is_none(), "{n}"); }
        assert!(points(&[0xff; 64]).is_none() && points(&[0; 64]).is_none());
        for i in 0..good.len() * 8 { let mut b = good.clone(); b[i / 8] ^= 1 << (i % 8); points(&b); }   // any wrong bit: no crash
    }
    #[test] fn a_walk_becomes_dashes() {
        let line = [[40.0, -74.0], [40.0003, -74.0], [40.001, -74.0]];   // 111 m to the north, a corner at 33 m
        let d = dashes(&line, 10.0, 20.0, 60.0);
        let pieces: Vec<&[[f64; 2]]> = d.split(|p| p[0].is_nan()).filter(|p| p.len() > 1).collect();
        assert_eq!(pieces.len(), 4);
        for p in &pieces[..3] { assert!((metres(p[0], p[p.len() - 1]) - 10.0).abs() < 0.01, "{p:?}"); }
        assert!((metres(pieces[0][1], pieces[1][0]) - 20.0).abs() < 0.01);
        assert_eq!(pieces[1].len(), 3);   // goes around the corner
        assert!(dashes(&line, 0.01, 0.01, 60.0).iter().filter(|p| p[0].is_nan()).count() <= 60);
        assert!(dashes(&line, 0.0, 1.0, 60.0).is_empty() && dashes(&[line[0]; 2], 1.0, 1.0, 60.0).is_empty() && dashes(&[], 1.0, 1.0, 60.0).is_empty());
    }
    #[test] fn heights_become_even() {
        assert_eq!(even(&[0.0, 10.0, 100.0], &[0.0, 10.0, 100.0], 5), [0.0, 25.0, 50.0, 75.0, 100.0]);
        assert_eq!(even(&[0.0, 50.0, 50.0, 100.0], &[1.0, 1.0, 3.0, 3.0], 3), [1.0, 1.0, 3.0]);
        assert!(even(&[0.0], &[1.0], 5).is_empty() && even(&[5.0, 5.0], &[1.0, 2.0], 5).is_empty());
    }
}
