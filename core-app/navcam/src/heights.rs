//! heights: unpacks the packed numbers of Apple's height tiles (style 92), the mountains of the satellite view (owner 2026-12-25).
//! Used by elevation_raster.cpp (decodeHeightChapter) on the satellite workers; flat areas come as PNG and are read there.
//!
//! Read from GeoServices, iOS 24B156: mgcl::ints::IntDecompressor<unsigned short>::decompress 0x1905ceb78 (planes of bits, each with its own coder),
//! gcl::polyline::DecoderImpl::decodeAttributes 0x192f7bfbc (each number = the one before + a difference), gcl::ArithmeticDecoder 0x1905f20a0 /
//! 0x1905f488c (signed Exp-Golomb). The coder itself is the Schroedinger arithmetic coder of MPEG's point cloud reference (tmc13).
//! Also here: how strongly the ground is raised and which height is drawn at zero (sat_heights.hpp); both are OURS.
//! Only what real height tiles use is read: one plane, coder 1, differences to the number before. Anything else gives None and the ground stays flat.

/// How far a probability moves after each bit (Schroedinger table, 256 steps).
const STEP: [u16; 256] = [
    0, 2, 5, 8, 11, 15, 20, 24, 29, 35, 41, 47, 53, 60, 67, 74, 82, 89, 97, 106, 114, 123, 132, 141, 150, 160, 170, 180, 190, 201, 211, 222,
    233, 244, 256, 267, 279, 291, 303, 315, 327, 340, 353, 366, 379, 392, 405, 419, 433, 447, 461, 475, 489, 504, 518, 533, 548, 563, 578, 593,
    609, 624, 640, 656, 672, 688, 705, 721, 738, 754, 771, 788, 805, 822, 840, 857, 875, 892, 910, 928, 946, 964, 983, 1001, 1020, 1038, 1057,
    1076, 1095, 1114, 1133, 1153, 1172, 1192, 1211, 1231, 1251, 1271, 1291, 1311, 1332, 1352, 1373, 1393, 1414, 1435, 1456, 1477, 1498, 1520,
    1541, 1562, 1584, 1606, 1628, 1649, 1671, 1694, 1716, 1738, 1760, 1783, 1806, 1828, 1851, 1874, 1897, 1920, 1935, 1942, 1949, 1955, 1961,
    1968, 1974, 1980, 1985, 1991, 1996, 2001, 2006, 2011, 2016, 2021, 2025, 2029, 2033, 2037, 2040, 2044, 2047, 2050, 2053, 2056, 2058, 2061,
    2063, 2065, 2066, 2068, 2069, 2070, 2071, 2072, 2072, 2072, 2072, 2072, 2072, 2071, 2070, 2069, 2068, 2066, 2065, 2063, 2060, 2058, 2055,
    2052, 2049, 2045, 2042, 2038, 2033, 2029, 2024, 2019, 2013, 2008, 2002, 1996, 1989, 1982, 1975, 1968, 1960, 1952, 1943, 1934, 1925, 1916,
    1906, 1896, 1885, 1874, 1863, 1851, 1839, 1827, 1814, 1800, 1786, 1772, 1757, 1742, 1727, 1710, 1694, 1676, 1659, 1640, 1622, 1602, 1582,
    1561, 1540, 1518, 1495, 1471, 1447, 1422, 1396, 1369, 1341, 1312, 1282, 1251, 1219, 1186, 1151, 1114, 1077, 1037, 995, 952, 906, 857, 805,
    750, 690, 625, 553, 471, 376, 255,
];
pub(crate) const HALF: u16 = 0x8000;
/// Starting size of the Exp-Golomb numbers (settled on real tiles 2026-12-25: with 6 the lowest number is always 0 and Everest, Manhattan and Yosemite have their real heights).
pub(crate) const START_K: u32 = 6;

pub(crate) struct Coder<'a> { data: &'a [u8], pub(crate) at: usize, range: u32, code: u32, left: u32 }

impl<'a> Coder<'a> {
    pub(crate) fn new(data: &'a [u8]) -> Self {
        let byte = |i: usize| data.get(i).copied().unwrap_or(0xff) as u32;
        Coder { data, at: 3, range: 0xffff_0000, code: byte(0) << 24 | byte(1) << 16 | byte(2) << 8 | byte(3), left: 16 }
    }
    fn fill(&mut self) {
        while self.range <= 0x4000_0000 {
            self.code <<= 1;
            self.left -= 1;
            if self.left == 0 {
                let byte = |i: usize| self.data.get(i).copied().unwrap_or(0xff) as u32;
                self.code |= byte(self.at + 1) << 8 | byte(self.at + 2);
                self.at += 2;
                self.left = 16;
            }
            self.range <<= 1;
        }
    }
    fn split(&mut self, low: u32) -> bool {
        let one = self.code >= low;
        if one { self.code -= low; self.range -= low; } else { self.range = low; }
        one
    }
    pub(crate) fn bit(&mut self, p: &mut u16) -> bool {
        self.fill();
        let one = self.split((self.range >> 16) * *p as u32 & 0xffff_0000);
        let i = (*p >> 8) as usize;
        *p = if one { *p - STEP[i] } else { *p + STEP[255 - i] };
        one
    }
    pub(crate) fn even_bit(&mut self) -> bool { self.fill(); self.split(self.range >> 1 & 0x7fff_0000) }
    pub(crate) fn exp_golomb(&mut self, mut k: u32, p: &mut u16) -> u32 {
        let mut high = 0u32;
        while self.bit(p) && k < 31 { high |= 1 << k; k += 1; }
        let mut low = 0u32;
        while k > 0 { k -= 1; low |= (self.even_bit() as u32) << k; }
        high.wrapping_add(low)
    }
}

struct Reader<'a> { data: &'a [u8], at: usize }
impl<'a> Reader<'a> {
    fn byte(&mut self) -> Option<u8> { let b = *self.data.get(self.at)?; self.at += 1; Some(b) }
    fn number(&mut self) -> Option<u64> {
        let mut v = 0u64;
        for i in 0..10 { let b = self.byte()?; v |= ((b & 127) as u64).checked_shl(7 * i).unwrap_or(0); if b < 128 { return Some(v); } }
        None
    }
}

/// The numbers of one height tile, row by row. `count` = width * height.
pub fn numbers(data: &[u8], count: usize) -> Option<Vec<u16>> { with_start(data, count, START_K) }

fn with_start(data: &[u8], count: usize, start: u32) -> Option<Vec<u16>> {
    let mut r = Reader { data, at: 0 };
    let (planes, bits, coder) = (r.byte()?, r.byte()? as u32, r.byte()?);
    if planes != 1 || !(2..=16).contains(&bits) || coder != 1 { return None; }
    let offset = r.number()?;
    let length = usize::try_from(r.number()?).ok()?;
    let body = data.get(r.at..r.at.checked_add(length)?)?;
    // How numbers are written (2 = signed Exp-Golomb), what they are a difference to (1 = the number before), smallest number, its bits.
    if body.len() < 7 || body[0] != 2 || body[1] != 1 { return None; }
    let least = i32::from_le_bytes(body[2..6].try_into().ok()?);
    let mut c = Coder::new(&body[7..]);
    let (mut size, mut sign, mut k, mut last) = (HALF, HALF, start, 0i32);
    let mask = (1u32 << bits) - 1;
    let mut out = Vec::with_capacity(count);
    for _ in 0..count {
        let v = c.exp_golomb(k, &mut size);
        let v = if v != 0 && !c.bit(&mut sign) { (v as i32).wrapping_neg() } else { v as i32 };
        let above = v.unsigned_abs() >> k;
        if k > 0 && above == 0 { k -= 1; } else if above > 1 { k = (k + 1).min(31); }
        last = last.wrapping_add(v);
        out.push(((last.wrapping_add(least) as u32).wrapping_add(offset as u32) & mask) as u16);
    }
    // A broken stream runs far past its end; a good one stops within the two bytes read ahead.
    if c.at > body.len() - 7 + 4 { return None; }
    Some(out)
}

/// # Safety
/// `data` holds `size` bytes, `out` has room for `count` numbers. False = not readable, `out` untouched.
#[no_mangle]
pub unsafe extern "C" fn height_numbers(data: *const u8, size: usize, out: *mut u16, count: usize) -> bool {
    if data.is_null() || out.is_null() || count == 0 || count > 1 << 24 { return false; }
    let Some(v) = numbers(std::slice::from_raw_parts(data, size), count) else { return false };
    std::slice::from_raw_parts_mut(out, count).copy_from_slice(&v);
    true
}

fn smooth(t: f64) -> f64 { let t = t.clamp(0.0, 1.0); t * t * (3.0 - 2.0 * t) }

/// 0 = flat ground, 1 = full height. It rises while the map is tilted from 0 to 10 degrees and is gone from 400 to 800 km up (nobody sees it there).
pub fn relief_strength(pitch: f64, altitude: f64) -> f64 { smooth(pitch.to_degrees() / 10.0) * (1.0 - smooth((altitude - 400_000.0) / 400_000.0)) }

/// The height drawn at zero. target / below_eye: ground metres under the middle of the screen / under the camera, eye: metres of the camera above zero.
/// Normally the target; more when a mountain would reach closer to the camera than 0.3 of its height, so the camera never looks out of a mountain.
pub fn relief_zero(target: f64, below_eye: f64, eye: f64, strength: f64) -> f64 {
    if strength > 0.0 { target.max(below_eye - 0.7 * eye.max(0.0) / strength) } else { target }
}
#[no_mangle]
pub extern "C" fn satellite_relief_strength(pitch: f64, altitude: f64) -> f64 { relief_strength(pitch, altitude) }
#[no_mangle]
pub extern "C" fn satellite_relief_zero(target: f64, below_eye: f64, eye: f64, strength: f64) -> f64 { relief_zero(target, below_eye, eye, strength) }

/// Tries every starting size on a real tile (examples/height_probe.rs); the right one gives smooth ground.
#[doc(hidden)]
pub fn probe(data: &[u8], count: usize, start: u32) -> Option<Vec<u16>> { with_start(data, count, start) }

#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn broken_data_is_refused() {
        assert!(numbers(&[], 4).is_none());
        assert!(numbers(&[1, 10, 1, 0, 200, 1, 2, 1], 4).is_none());                         // says it is longer than it is
        assert!(numbers(&[2, 10, 1, 0, 9, 2, 1, 0, 0, 0, 0, 8, 1, 2], 4).is_none());         // two planes
        assert!(numbers(&[1, 10, 1, 0, 9, 2, 1, 0, 0, 0, 0, 8, 1, 2], 65536).is_none());     // far too short for that many numbers
    }
    #[test] fn ground_is_flat_from_above_and_from_space() {
        assert_eq!(relief_strength(0.0, 2_000.0), 0.0);
        assert_eq!(relief_strength(0.6, 900_000.0), 0.0);
        assert_eq!(relief_strength(0.6, 20_000.0), 1.0);
        let half = relief_strength(5f64.to_radians(), 20_000.0);
        assert!((half - 0.5).abs() < 1e-9, "{half}");
    }
    #[test] fn the_camera_stays_out_of_the_mountain() {
        assert_eq!(relief_zero(1600.0, 1700.0, 1000.0, 1.0), 1600.0);
        let zero = relief_zero(1600.0, 4400.0, 1000.0, 1.0);
        assert!(4400.0 - zero <= 700.0 + 1e-9 && zero > 1600.0, "{zero}");
    }
    #[test] fn the_steps_never_leave_the_range() {
        for start in [1u16, 0x100, HALF, 0xff00, 0xffff] {
            for one in [false, true] {
                let mut p = start;
                for _ in 0..5000 { let i = (p >> 8) as usize; p = if one { p.checked_sub(STEP[i]).unwrap() } else { p.checked_add(STEP[255 - i]).unwrap() }; }
            }
        }
    }
}
