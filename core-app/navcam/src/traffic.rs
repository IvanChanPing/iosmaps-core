//! traffic: reads Apple's two traffic tiles (owner item 8, "ad traffi lines"). Not drawn yet: this is the reader only.
//!
//! - Live tile (style 12, data at zoom 8 and 12): which stretch of which road id moves how fast. zilch::TrafficDynamicTile 0x19086d19c,
//!   flows part of decode_flows_and_incidents 0x19086fd64; accidents, roadwork and closures after them: decode_incidents 0x1908709b8 and
//!   decode_incident_attributes 0x1908705e0.
//! - Skeleton tile (style 22, same z/x/y as the map tile): which road of the map tile has which road id. zilch::TrafficSkeletonTile
//!   0x190877398, version 1 0x1908788a4, version 2 0x190878d00.
//! - Shared: zilch::ReadBitstream 0x19086b800.. and the road id list TrafficSegmentList 0x190875600. All GeoServices 24B156.
//!
//! A tile that ends early or makes no sense gives None, never a panic (the library is built with panic = abort).
//! Check against Apple's own decoder output on real tiles: examples/traffic_dump.rs (run on the build box, tiles are not in the repo).

/// Bits are taken from little-endian 32-bit words, lowest bit first; numbers have their highest bit first.
struct Bits<'a> { data: &'a [u8], at: usize, end: usize }

impl<'a> Bits<'a> {
    fn new(data: &'a [u8]) -> Self { Bits { data, at: 0, end: data.len().div_ceil(4) * 32 } }
    fn bit(&mut self) -> Option<u32> {
        if self.at >= self.end { return None; }
        let byte = self.data.get(self.at / 8).copied().unwrap_or(0);   // the last word may be padded
        let b = byte >> (self.at % 8) & 1;
        self.at += 1;
        Some(b as u32)
    }
    fn get(&mut self, n: u32) -> Option<u32> { let mut v = 0u32; for _ in 0..n { v = v << 1 | self.bit()?; } Some(v) }
    fn get64(&mut self, n: u32) -> Option<u64> { let mut v = 0u64; for _ in 0..n { v = v << 1 | self.bit()? as u64; } Some(v) }
    /// 5 bits of width - 1, then the number.
    fn sized(&mut self) -> Option<u32> { let n = self.get(5)?; self.get(n + 1) }
    /// Elias gamma: k zeros, a one, k more bits. At least 1.
    fn gamma(&mut self) -> Option<u32> {
        let mut k = 0;
        while self.bit()? == 0 { k += 1; if k >= 32 { return None; } }
        Some(1 << k | self.get(k)?)
    }
    /// A gamma number is a Rice width + 1; wider than 32 is an error, as in Apple's reader.
    fn width(&mut self) -> Option<u32> { let w = self.gamma()? - 1; (w <= 32).then_some(w) }
    fn ones(&mut self) -> Option<u32> { let mut q = 0; while self.bit()? == 1 { q += 1; } Some(q) }
    fn rice(&mut self, w: u32) -> Option<u32> { let q = self.ones()?; Some(self.get(w)?.wrapping_add(q.checked_shl(w).unwrap_or(0))) }
    fn rice64(&mut self, w: u32) -> Option<u64> { let q = self.ones()? as u64; Some(self.get64(w)?.wrapping_add(q.checked_shl(w).unwrap_or(0))) }
    /// Every record takes at least one bit, so a larger count can only be a broken tile.
    fn count(&mut self) -> Option<usize> { let n = self.sized()? as usize; (n <= self.end - self.at).then_some(n) }
}

/// Road ids: a short list of (area, block) pairs, each a small step from the one before, then per road: direction bit, pair number, rest.
fn road_ids(b: &mut Bits, count: usize) -> Option<Vec<i64>> {
    if count == 0 { return Some(Vec::new()); }
    let n = b.count()?;
    if n == 0 { return None; }
    let mut pairs: Vec<(u32, u32)> = Vec::with_capacity(n);
    let mut p = (b.get(8)?, b.get(8)?);
    pairs.push(p);
    for _ in 1..n {
        let back = b.bit()?;
        let x = b.gamma()? - 1;
        let down = b.bit()?;
        let y = b.gamma()? - 1;
        p = (if back == 1 { p.0.wrapping_sub(x) } else { p.0.wrapping_add(x) }, if down == 1 { p.1.wrapping_sub(y) } else { p.1.wrapping_add(y) });
        pairs.push(p);
    }
    let index_bits = n.next_power_of_two().ilog2();   // log2 rounded up (the zoom 8 sample tile has a list length that is no power of two)
    let w = b.width()?;
    (0..count).map(|_| {
        let backwards = b.bit()?;
        let p = pairs.get(b.get(index_bits)? as usize)?;
        let id = ((p.1 as u64) << 32 | (p.0 as u64) << 47 | b.rice(w)? as u64) as i64;
        Some(if backwards == 1 { id.wrapping_neg() } else { id })
    }).collect()
}

/// A stretch of a road and its speed class. `id` is negative for the other direction; from..to is a part of the road id's length, 0..1.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Flow { pub id: i64, pub from: f32, pub to: f32, pub class: u32 }

pub fn flows(tile: &[u8]) -> Option<Vec<Flow>> { live(&mut Bits::new(tile)) }

/// The live tile up to the end of the flows.
fn live(b: &mut Bits) -> Option<Vec<Flow>> {
    if b.get(8)? != 1 { return None; }
    b.sized()?;   // feed time
    let n = b.count()?;
    let mut out: Vec<Flow> = road_ids(b, n)?.into_iter().map(|id| Flow { id, from: 0.0, to: 1.0, class: 3 }).collect();
    if b.bit()? == 0 {   // 1 = every flow covers its whole road
        for f in &mut out { if b.bit()? == 0 { let v = b.get(8)?; if v == 255 { return None; } f.from = v as f32 / 255.0; } }
        for f in &mut out { if b.bit()? == 0 { let v = b.get(8)?; if v == 255 { return None; } f.to = v as f32 / 255.0; } }
    }
    let counts = [b.sized()?, b.sized()?, b.sized()?, b.sized()?];   // flows are sorted by class
    let mut at = 0usize;
    for (class, c) in counts.into_iter().enumerate() {
        let end = at.checked_add(c as usize)?;
        for f in out.get_mut(at..end)? { f.class = class as u32; }
        at = end;
    }
    Some(out)
}

/// An accident, roadwork, closure and so on. `kind`: 1 accident, 2 roadwork, 3 road closed, 4 event, 5 hazard, 6 lane closed, 7 ramp closed
/// (VKTrafficIncidentType, one more than in the tile). Shown from map zoom `from` to `to` (255 = no end). WGS84 degrees. `changed`: last
/// change, ms since 1970, 0 = unknown. Its texts: three per incident in `Texts`, street, details, cross street.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Incident { pub lat: f64, pub lon: f64, pub kind: u32, pub from: u32, pub to: u32, pub changed: i64 }

/// Texts of the incidents: lengths of the single texts one after another, and all of them together, still packed (zlib, `raw` bytes unpacked).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Texts { pub lengths: Vec<u32>, pub packed: Vec<u8>, pub raw: u32 }

fn texts(b: &mut Bits, expected: usize) -> Option<Texts> {
    let n = b.count()?;
    if n != expected { return None; }
    let lengths = (0..n).map(|_| b.sized()).collect::<Option<Vec<_>>>()?;
    let (packed, raw) = (b.sized()? as usize, b.sized()?);
    b.at = b.at.next_multiple_of(32);
    if packed.div_ceil(4) * 32 > b.end.checked_sub(b.at)? { return None; }
    let mut out = Vec::with_capacity(packed + 3);
    while out.len() < packed {   // whole words, last byte first
        let w = b.at / 8;
        out.extend((0..4).rev().map(|i| b.data.get(w + i).copied().unwrap_or(0)));
        b.at += 32;
    }
    out.truncate(packed);
    Some(Texts { lengths, packed: out, raw })
}

/// The incidents of a live tile; also some outside of it, as Apple sends them. Its second list (type "traffic") is not read: Apple's stylesheet
/// has no look for it.
pub fn incidents(tile: &[u8]) -> Option<(Vec<Incident>, Texts)> {
    let b = &mut Bits::new(tile);
    live(b)?;
    let n = b.count()?;
    let mut counts = [0usize; 7];   // sorted by type; the last two types are counted at the end
    for c in &mut counts[..5] { *c = b.sized()? as usize; }
    let words = texts(b, 3 * n)?;
    road_ids(b, n)?;
    b.get(2)?;
    let mut changed = vec![0i64; n];
    for block in 0..3 {   // start, end, last change
        if b.bit()? == 0 { continue; }
        let w = b.gamma()? - 1;
        if w > 64 { return None; }
        for c in &mut changed { let v = b.rice64(w)? as i64; if block == 2 { *c = v; } }
    }
    let w = b.get(6)?;
    b.get64(w + 1)?;
    let mut out: Vec<Incident> = changed.into_iter().map(|changed| Incident { to: 255, from: 8, changed, ..Default::default() }).collect();
    if n > 0 {
        let (x, y) = (b.width()?, b.width()?);
        let turn = |v: u32| v as f64 * 360.0 / 4294967296.0;
        for i in &mut out {
            i.lon = turn(b.rice(x)?);
            if i.lon >= 180.0 { i.lon -= 360.0; }
            i.lat = turn(b.rice(y)?) - 90.0;
        }
    }
    if b.bit()? == 1 { for _ in 0..n { if b.bit()? == 1 { b.gamma()?; } } for _ in 0..n { b.get(4)?; } }
    for _ in 0..n { b.bit()?; }
    if b.bit()? == 1 { texts(b, n)?; }   // ids
    for c in &mut counts[5..] { *c = b.sized()? as usize; }
    let mut at = 0usize;
    for (kind, c) in counts.into_iter().enumerate() {
        let end = at.checked_add(c)?;
        for i in out.get_mut(at..end)? { i.kind = kind as u32 + 1; }
        at = end;
    }
    // Older tiles may end after each of these blocks.
    if b.at < b.end && b.bit()? == 1 { for _ in 0..n { let high = b.bit()?; b.bit()?; if high == 1 { b.bit()?; } } }   // significance
    if b.at < b.end && b.bit()? == 1 { for i in &mut out { i.from = b.get(3)? + 8; } }
    if b.at < b.end {
        for _ in 0..b.sized()? { let i = b.sized()? as usize; let z = b.get(3)? + 8; out.get_mut(i)?.to = if z > 14 { 255 } else { z }; }
    }
    Some((out, words))
}

/// A piece of a map tile road that belongs to a road id: road and section number in the map tile, first point (may be between two) and
/// length in points (negative = against the drawn direction), the part of the road id it covers, and the class to use without live data.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Piece { pub road: u32, pub section: u32, pub start: f32, pub length: f32, pub id: i64, pub side: u32, pub from: f32, pub to: f32, pub class: u32 }

pub fn pieces(tile: &[u8]) -> Option<Vec<Piece>> {
    let b = &mut Bits::new(tile);
    let version = b.get(8)?;
    if version != 1 && version != 2 { return None; }
    let n = b.count()?;
    let mut out = vec![Piece::default(); n];
    if n == 0 { return Some(out); }
    let (mut road, mut at) = (0u32, 0usize);
    while at < n {   // runs of pieces on the same road
        road = if at == 0 { b.sized()? } else { road.wrapping_add(b.gamma()?) };
        let end = at.checked_add(b.gamma()? as usize)?;
        for p in out.get_mut(at..end)? { p.road = road; }
        at = end;
    }
    if version == 1 { v1(b, &mut out)?; } else { v2(b, &mut out)?; }
    Some(out)
}

fn v1(b: &mut Bits, out: &mut [Piece]) -> Option<()> {
    for p in out.iter_mut() { p.section = if b.bit()? == 1 { 0 } else { b.gamma()? }; }
    let w = b.gamma()? - 1;
    if w > 64 { return None; }
    for p in out.iter_mut() { p.id = b.rice64(w)? as i64; }
    const PART: f32 = 2.147_483_6e9;
    let (w, f) = (b.width()?, b.width()?);
    for p in out.iter_mut() { let v = b.rice(w)? as f32; p.start = b.rice(f)? as f32 / PART + v; }
    let (w, f) = (b.width()?, b.width()?);
    for p in out.iter_mut() {
        let back = b.bit()?;
        let v = b.rice(w)? as f32;
        let l = b.rice(f)? as f32 / PART + v;
        p.length = if back == 1 { -l } else { l };
    }
    for p in out.iter_mut() { p.to = 1.0; p.class = 4; }   // OURS: Apple leaves these at Record's defaults; no version 1 tile seen yet
    Some(())
}

fn v2(b: &mut Bits, out: &mut [Piece]) -> Option<()> {
    let first_sections = b.bit()? == 1;
    for p in out.iter_mut() { p.section = if first_sections || b.bit()? == 1 { 0 } else { b.gamma()? }; }
    let ids = road_ids(b, out.len())?;
    for (p, id) in out.iter_mut().zip(ids) { p.id = id; }
    let w = b.width()?;
    for p in out.iter_mut() { p.start = b.rice(w)? as f32; }
    for p in out.iter_mut() { p.start += b.get(8)? as f32 / 256.0; }
    let w = b.width()?;
    for p in out.iter_mut() {
        let back = b.bit()?;
        let v = b.rice(w)? as f32;
        let l = b.get(8)? as f32 / 256.0 + v;
        p.length = if back == 1 { -l } else { l };
    }
    if b.bit()? == 1 { let s = b.bit()? ^ 1; for p in out.iter_mut() { p.side = s; } } else { for p in out.iter_mut() { p.side = b.bit()? ^ 1; } }
    for p in out.iter_mut() { p.from = if b.bit()? == 1 { b.get(8)? as f32 / 255.0 } else { 0.0 }; }
    for p in out.iter_mut() { p.to = if b.bit()? == 1 { b.get(8)? as f32 / 255.0 } else { 1.0 }; }
    // Class without live data. Older tiles end here (zero padding): nothing drawn.
    let has = b.end - b.at >= 32 && b.get(32)? != 0;
    if !has || b.bit()? == 1 { for p in out.iter_mut() { p.class = 4; } }
    else if b.bit()? == 1 { for p in out.iter_mut() { p.class = 3; } }
    else if b.bit()? == 1 { for p in out.iter_mut() { p.class = if b.bit()? == 1 { 3 } else { 4 }; } }
    else { for p in out.iter_mut() { p.class = b.get(3)?; } }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;
    /// Writes bits the way Apple packs them (see Bits).
    #[derive(Default)]
    struct Out(Vec<u8>, usize);
    impl Out {
        fn bits(&mut self, v: u64, n: u32) -> &mut Self {
            for i in (0..n).rev() {
                if self.1 % 32 == 0 { self.0.extend([0; 4]); }
                self.0[self.1 / 8] |= ((v >> i & 1) as u8) << (self.1 % 8);
                self.1 += 1;
            }
            self
        }
        fn sized(&mut self, v: u32) -> &mut Self { let n = 32 - v.max(1).leading_zeros(); self.bits(n as u64 - 1, 5).bits(v as u64, n) }
        fn gamma(&mut self, v: u32) -> &mut Self { let k = v.ilog2(); self.bits(0, k).bits(v as u64, k + 1) }
    }
    fn live() -> Vec<u8> {
        let mut o = Out::default();
        o.bits(1, 8).sized(1_700_000_000).sized(2);
        o.sized(1).bits(75, 8).bits(96, 8).gamma(9);                              // one pair, Rice width 8
        o.bits(1, 1).bits(0, 1).bits(7, 8).bits(0, 1).bits(0b10, 2).bits(5, 8);   // -(base + 7), base + 256 + 5
        o.bits(0, 1).bits(0, 1).bits(51, 8).bits(1, 1).bits(1, 1).bits(1, 1);     // only the first starts at 51 / 255
        o.sized(1).sized(0).sized(0).sized(1);
        o.0
    }
    #[test] fn reads_a_hand_made_live_tile() {
        let base = 75i64 << 47 | 96i64 << 32;
        assert_eq!(flows(&live()).unwrap(), [Flow { id: -(base + 7), from: 0.2, to: 1.0, class: 0 }, Flow { id: base + 261, from: 0.0, to: 1.0, class: 3 }]);
    }
    #[test] fn reads_hand_made_incidents() {
        let mut o = Out(live(), 0);
        o.1 = { let t = live(); let b = &mut Bits::new(&t); super::live(b).unwrap(); b.at };   // goes on right after the flows
        o.sized(2).sized(1).sized(0).sized(0).sized(0).sized(0);                  // two incidents, one accident
        o.sized(6); for _ in 0..6 { o.sized(1); } o.sized(5).sized(9);            // six texts, 5 bytes packed
        while o.1 % 32 != 0 { o.bits(0, 1); } o.0.extend([4, 3, 2, 1, 0, 0, 0, 5]); o.1 += 64;
        o.sized(1).bits(75, 8).bits(96, 8).gamma(9).bits(0, 1).bits(0, 1).bits(7, 8).bits(0, 1).bits(0, 1).bits(8, 8);   // road ids
        o.bits(0, 2).bits(0, 2).bits(1, 1).gamma(3).bits(0b010, 3).bits(0b001, 3);   // last change only
        o.bits(3, 6).bits(5, 4).gamma(33).gamma(33);                              // both positions as 32 bit numbers
        for (x, y) in [(3412137829u64, 1560026563u64), (100, 0x8000_0000)] { o.bits(0, 1).bits(x, 32).bits(0, 1).bits(y, 32); }
        o.bits(0, 1).bits(0, 2).bits(0, 1).sized(0).sized(1);                     // no lanes, no ids; the other one is a closed ramp
        o.bits(0, 1).bits(1, 1).bits(4, 3).bits(7, 3).sized(1).sized(1).bits(5, 3);
        let (v, t) = incidents(&o.0).unwrap();
        assert_eq!(t, Texts { lengths: vec![1; 6], packed: vec![1, 2, 3, 4, 5], raw: 9 });
        assert_eq!((v[0].changed, v[1].changed), (2, 1));
        assert_eq!(v.iter().map(|i| (i.kind, i.from, i.to)).collect::<Vec<_>>(), [(1, 12, 255), (7, 15, 13)]);
        assert!((v[0].lon + 73.997912).abs() < 1e-5 && (v[0].lat - 40.759916).abs() < 1e-5 && (v[1].lat - 90.0).abs() < 1e-6, "{v:?}");
    }
    #[test] fn broken_tiles_give_nothing_and_never_panic() {
        let good = live();
        for n in 0..good.len() { let _ = (flows(&good[..n]), incidents(&good[..n]), pieces(&good[..n])); }
        assert!(flows(&good[..8]).is_none() && flows(&[]).is_none() && pieces(&[]).is_none());
        let mut x = 1u64;
        for round in 0..4000 {
            let mut t: Vec<u8> = (0..160).map(|_| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x as u8 }).collect();
            t[0] = if round % 2 == 0 { 0x40 } else { 0x80 };   // versions 2 and 1
            let _ = (flows(&t), incidents(&t), pieces(&t));
        }
    }
}
