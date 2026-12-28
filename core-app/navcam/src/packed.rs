//! packed: the packed number lists and the packed lines of Apple's hiking tiles (styles 88 and 90). Used by contours.rs and regions.rs.
//!
//! Read from GeoServices, iOS 24B156: mgcl::ints::IntDecompressor 0x1905eccd4, geo::ReadBitstream::unpackRice2 0x192f8487c,
//! mgcl::polyline::Decoder::decompressPositions 0x19078cea0 -> gcl::polyline::DecoderImpl 0x192f7b140 + decodeResidual 0x19078d268
//! (the same decoder as renderer-core/tmesh.cpp decode_polyline, which was checked against Apple's own code).
//! Only the packings that real tiles use are read; anything else gives None.
use crate::heights::{Coder, HALF, START_K};

pub(crate) struct Bytes<'a> { pub data: &'a [u8], pub at: usize }
impl<'a> Bytes<'a> {
    pub fn new(data: &'a [u8]) -> Self { Bytes { data, at: 0 } }
    pub fn byte(&mut self) -> Option<u8> { let b = *self.data.get(self.at)?; self.at += 1; Some(b) }
    pub fn long(&mut self) -> Option<u64> {
        let mut v = 0u64;
        for i in 0..10 { let b = self.byte()?; v |= ((b & 127) as u64) << (7 * i); if b < 128 { return Some(v); } }
        None
    }
    pub fn number(&mut self) -> Option<usize> { usize::try_from(self.long()?).ok() }
    pub fn take(&mut self, n: usize) -> Option<&'a [u8]> { let s = self.data.get(self.at..self.at.checked_add(n)?)?; self.at += n; Some(s) }
}

/// Bits, highest first.
struct Bits<'a> { data: &'a [u8], at: usize }
impl Bits<'_> {
    fn bit(&mut self) -> Option<u64> { let b = self.data.get(self.at >> 3)? >> (7 - (self.at & 7)) & 1; self.at += 1; Some(b as u64) }
    fn take(&mut self, n: u32) -> Option<u64> { let mut v = 0; for _ in 0..n { v = v << 1 | self.bit()?; } Some(v) }
    /// Rice number: ones up to the first zero, then `size` bits.
    fn rice(&mut self, size: u32) -> Option<u64> { let mut high = 0u64; while self.bit()? == 1 { high += 1; } Some(high.checked_shl(size)? | self.take(size)?) }
}

/// 3 bits which kind: 0 = fixed width (5 bits: width - 1), 1 = Rice (5 bits: size), 2 = two Rice numbers, the first one moved up
/// (5 bits each: how far, its size, size of the second).
fn plain(data: &[u8], count: usize) -> Option<Vec<u64>> {
    let mut b = Bits { data, at: 0 };
    let (kind, size) = (b.take(3)?, b.take(5)? as u32);
    let two = if kind == 2 { (b.take(5)? as u32, b.take(5)? as u32) } else { (0, 0) };
    (0..count).map(|_| match kind {
        0 => b.take(size + 1),
        1 => b.rice(size),
        2 => Some((b.rice(two.0)? << size).wrapping_add(b.rice(two.1)?)),
        _ => None,
    }).collect()
}

/// The size of the next Exp-Golomb number follows the last one.
fn grow(k: u32, v: u32) -> u32 { match v >> k { 0 if k > 0 => k - 1, 0 | 1 => k, _ => (k + 1).min(31) } }

/// Adaptive state of one number of the arithmetic coder.
struct Residual { any: u16, sign: u16, size: u16, tree: [u16; 63], k: u32 }
impl Residual {
    fn new() -> Self { Residual { any: HALF, sign: HALF, size: HALF, tree: [HALF; 63], k: START_K } }
    /// how: 1 = tree of 6 bits, 2 = Exp-Golomb.
    fn read(&mut self, c: &mut Coder, how: u8) -> i32 {
        if how == 2 {
            let v = c.exp_golomb(self.k, &mut self.size);
            let minus = v != 0 && !c.bit(&mut self.sign);
            self.k = grow(self.k, v);
            return if minus { (v as i32).wrapping_neg() } else { v as i32 };
        }
        if !c.bit(&mut self.any) { return 0; }
        let plus = c.bit(&mut self.sign);
        let (mut v, mut node) = (0u32, 0usize);
        for level in 0..6 { v = v << 1 | c.bit(&mut self.tree[node]) as u32; node = (2 << level) - 1 + v as usize; }
        if v == 63 { v = c.exp_golomb(self.k, &mut self.size).wrapping_add(63); self.k = grow(self.k, v); }
        if plus { v.wrapping_add(1) as i32 } else { !v as i32 }
    }
}

/// Arithmetic coder numbers: how each is written, 0 = as they are / 1 = difference to the one before, smallest, bits.
fn coded(data: &[u8], count: usize) -> Option<Vec<u64>> {
    if data.len() < 7 || !matches!(data[0], 1 | 2) || data[1] > 1 { return None; }
    let least = i32::from_le_bytes(data[2..6].try_into().ok()?);
    let mut c = Coder::new(&data[7..]);
    let (mut r, mut last) = (Residual::new(), 0i32);
    let mut out = Vec::with_capacity(count);
    for _ in 0..count {
        let v = r.read(&mut c, data[0]);
        last = if data[1] == 1 { last.wrapping_add(v) } else { v };
        out.push(last.wrapping_add(least) as i64 as u64);
    }
    if c.at > data.len() - 7 + 4 { return None; }   // ran past the end: broken
    Some(out)
}

/// Yes/no list (iarray 0x1905a732c -> decodeAttributes 0x192f7cbd8): how, 0, bits. how: 1 = one learning bit each, 3 = lengths of runs, yes and no in turn.
fn flags(data: &[u8], count: usize) -> Option<Vec<u64>> {
    if data.len() < 2 || !matches!(data[0], 1 | 3) || data[1] != 0 { return None; }
    let mut c = Coder::new(&data[2..]);
    let mut out = Vec::with_capacity(count);
    if data[0] == 1 {
        let mut p = HALF;
        for _ in 0..count { out.push(c.bit(&mut p) as u64); }
    } else {
        let (mut size, mut k) = ([HALF; 2], [0u32; 2]);
        let mut yes = c.even_bit();
        while out.len() < count {
            let i = yes as usize;
            let more = c.exp_golomb(k[i], &mut size[i]);
            k[i] = grow(k[i], more);
            out.resize(count.min(out.len() + more as usize + 1), i as u64);
            yes = !yes;
        }
    }
    if c.at > data.len() - 2 + 4 { return None; }
    Some(out)
}

/// Numbers in order of size, each with the place it goes to (muid::decompress 0x1905c471c, decEgk 0x1905efeb0): 1 byte (1 = the lowest 20 bits start
/// again whenever a higher one changes), then for each number: how far its place is from the last one, and what is added to the last number.
fn sorted(data: &[u8], count: usize) -> Option<Vec<u64>> {
    let restart = data.first()? & 1 == 1;
    let mut c = Coder::new(&data[1..]);
    // Exp-Golomb from size 0; the first four steps have their own probability, the rest share one.
    let golomb = |c: &mut Coder, p: &mut [u16; 5]| {
        let (mut k, mut v) = (0u32, 0u32);
        while c.bit(&mut p[4usize.saturating_sub(k as usize)]) && k < 31 { v = v.wrapping_add(1 << k); k += 1; }
        while k > 0 { k -= 1; v = v.wrapping_add((c.even_bit() as u32) << k); }
        v
    };
    let (mut far, mut back, mut size) = ([HALF; 5], HALF, [HALF; 5]);
    let (mut more, mut tree) = (0x10u16, [HALF; 64]);
    let (mut place, mut value) = (-1i32, 0u64);
    let mut out = vec![0u64; count];
    for _ in 0..count {
        let v = golomb(&mut c, &mut far);
        place = place.wrapping_add(if c.bit(&mut back) { !v } else { v.wrapping_add(1) } as i32);
        let slot = out.get_mut(usize::try_from(place).ok()?)?;
        let mut add = 0u64;
        if c.bit(&mut more) {
            add = 1;
            for i in (0..(golomb(&mut c, &mut size) & 63) as usize).rev() { add = add << 1 | c.bit(&mut tree[i]) as u64; }
        }
        if restart && add >> 20 != 0 { value = value >> 20 << 20; }
        value = value.wrapping_add(add);
        *slot = value;
    }
    if c.at > data.len() - 1 + 4 { return None; }
    Some(out)
}

/// One packed list: its length in bytes, then the numbers cut into planes of bits, highest first; every plane has its own packing.
pub(crate) fn list(r: &mut Bytes, count: usize) -> Option<Vec<u64>> {
    if count > 1 << 20 { return None; }
    let length = r.number()?;
    let mut r = Bytes::new(r.take(length)?);
    let planes = r.byte()? as usize;
    let mut out = vec![0u64; count];
    for bits in r.take(planes)? {
        let (coder, offset, length) = (r.byte()?, r.long()?, r.number()?);
        let data = r.take(length)?;
        let v = match coder {
            1 if *bits == 1 => flags(data, count)?,
            1 => coded(data, count)?,
            2 => sorted(data, count)?,
            3 => { let mut d = Bytes::new(data); (0..count).map(|_| d.long()).collect::<Option<_>>()? }
            4 => plain(data, count)?,
            _ => return None,
        };
        let bits = *bits as u32;
        if bits == 0 || bits > 64 { return None; }
        for (o, v) in out.iter_mut().zip(v) { let v = v.wrapping_add(offset); *o = if bits == 64 { v } else { *o << bits | v & ((1 << bits) - 1) }; }
    }
    Some(out)
}

/// A packed block of lines: strips of points (x, y, height), and how many strips each line has. Numbers of the tile's own grid.
#[derive(Debug, Default, PartialEq)]
pub struct Lines { pub strips: Vec<Vec<[i32; 3]>>, pub strips_per_line: Vec<usize> }

/// How far the next point is guessed ahead, in eighths of the last step (0x1932b7ec8).
const AHEAD: [i32; 32] = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 19, 23, 27, 31, 35, 39, 43, 47, 51, 55, 59, 63, 67, 71, 75, 79];

pub fn lines(data: &[u8]) -> Option<Lines> {
    let word = |at: usize| Some(u32::from_le_bytes(data.get(at..at + 4)?.try_into().ok()?));
    if word(0)? != 0xEE79_C389 || data.len() < 0x2f || data[8] != 0 || !matches!(data[9], 1 | 2) || data[0x1d] != 3 || !matches!(data[0x1c], 1 | 2) { return None; }
    let total = word(0xc)? as usize;
    let size = |at: usize| Some((word(at)? & 0x7fff_ffff) as usize);
    let (points, strips, count) = (size(0x10)?, size(0x14)?, size(0x18)?);
    if points > 1 << 20 || strips > points || count > strips { return None; }
    let start = [word(0x20)? as i32, word(0x24)? as i32, word(0x28)? as i32];
    let mut stream = data.get(0x2f..total)?;
    if data[9] == 1 { let n = u32::from_le_bytes(stream.get(..4)?.try_into().ok()?) as usize; stream = stream.get(4..4usize.checked_add(n)?)?; }
    let mut c = Coder::new(stream);
    let mut counts = |n: usize, mut k: u32| {
        let mut p = HALF;
        (0..n).map(|_| { let v = c.exp_golomb(k, &mut p); k = grow(k, v); v as usize + 1 }).collect::<Vec<_>>()
    };
    let strips_per_line = counts(count, 0);
    let lengths = counts(strips, 6);
    if lengths.iter().sum::<usize>() != points || strips_per_line.iter().sum::<usize>() != strips { return None; }
    let mut inside: [Residual; 3] = std::array::from_fn(|_| Residual::new());   // a point after another one of its strip
    let mut first: [Residual; 3] = std::array::from_fn(|_| Residual::new());    // the first point of a strip
    let mut ahead = [HALF; 31];
    let mut out = Lines { strips: Vec::with_capacity(strips), strips_per_line };
    let (mut last, mut before) = ([0i32; 3], None::<[i32; 3]>);   // across strips too, as Apple does
    let mut read = 0;
    for length in lengths {
        let mut strip = Vec::with_capacity(length);
        for i in 0..length {
            let mut p = last;
            match before {
                Some(b) if i > 0 && read > 1 && b != last => {
                    let (mut v, mut node) = (0usize, 0usize);
                    for level in 0..5 { v = v << 1 | c.bit(&mut ahead[node]) as usize; node = (2 << level) - 1 + v; }
                    for a in 0..3 {
                        let d = last[a].wrapping_sub(b[a]).wrapping_mul(AHEAD[v]);
                        let guess = if d >= 0 { d.wrapping_add(4) >> 3 } else { -(4i32.wrapping_sub(d) >> 3) };
                        p[a] = last[a].wrapping_add(guess).wrapping_add(inside[a].read(&mut c, data[0x1c]));
                    }
                }
                _ => { let r = if i == 0 { &mut first } else { &mut inside }; for a in 0..3 { p[a] = last[a].wrapping_add(r[a].read(&mut c, data[0x1c])); } }
            }
            strip.push(std::array::from_fn(|a| p[a].wrapping_add(start[a])));
            before = Some(last); last = p; read += 1;
        }
        out.strips.push(strip);
    }
    if c.at > stream.len() + 4 { return None; }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn real_lists_add_up() {   // Yosemite: 15 looks with 82 attributes, 17 looks with 98
        let sum = |bytes: &[u8], n| list(&mut Bytes::new(bytes), n).unwrap().iter().sum::<u64>();
        assert_eq!(sum(&[10, 1, 3, 4, 4, 5, 1, 0x59, 0x6a, 0xaa, 0x14], 15), 82);
        assert_eq!(sum(&[9, 1, 3, 4, 5, 4, 0, 0xff, 0x27, 0x80], 17), 98);
    }
    #[test] fn a_single_place_id_is_read() {   // the only id of the Yosemite hiking areas
        assert_eq!(list(&mut Bytes::new(&[15, 1, 0x40, 3, 0x84, 0xd5, 0xdd, 0xca, 0xde, 0xd1, 0x98, 0x92, 0x8a, 1, 1, 0]), 1).unwrap(), [0x8a_24_62_8d_e9_57_6a_84]);
    }
    #[test] fn the_strips_of_the_yosemite_areas_are_read() {   // chapter 169 of 88/12/687/1583: 24 rings share 39 strips, each used once
        let strips = list(&mut Bytes::new(&[16, 1, 6, 2, 0, 11, 1, 0, 0, 1, 0x39, 0x78, 0xb4, 0x7d, 0x5e, 0x7b, 0x3f]), 39).unwrap();
        let mut order = strips.clone(); order.sort();
        assert_eq!(order, (0..39).collect::<Vec<u64>>(), "{strips:?}");
        assert_eq!(list(&mut Bytes::new(&[9, 1, 1, 1, 1, 4, 1, 0, 0, 0]), 39).unwrap(), [1; 39]);   // yes/no list, all the same
    }
    #[test] fn broken_data_is_refused() {
        assert!(flags(&[1], 3).is_none() && flags(&[2, 0, 0], 3).is_none() && sorted(&[], 1).is_none());
        assert!(list(&mut Bytes::new(&[9, 1, 3, 4, 5, 4, 0, 0xff]), 17).is_none());   // cut off
        assert!(list(&mut Bytes::new(&[5, 1, 3, 9, 0, 0]), 1).is_none());             // unknown packing
        assert!(plain(&[0xe0, 0, 0], 1).is_none());                                   // unknown kind
        assert!(lines(&[]).is_none() && lines(&[0x89, 0xc3, 0x79, 0xee]).is_none() && lines(&[0; 64]).is_none());
    }
}
