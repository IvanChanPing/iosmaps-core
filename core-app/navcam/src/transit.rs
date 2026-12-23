//! transit: reads the train and bus lines of Apple's transit tile (style 37, data at zoom 10, 13, 14, 15; owner item 9 "trai lins").
//! Input: the unpacked chapters 128 (systems and their lines) and 129 (track pieces, "links"). Not drawn yet: this is the reader only.
//!
//! Read from GeoServices 24B156: _readTransitSystems, _readTransitNetwork, decodeSectionEncodingWithHeader 0x192f9083c,
//! decodeAttributeSet, _readTransitSystemsChapterIDSet / LabelSet, _convertTransitLineKeys. Left out: line names, shields, stations.
//!
//! A tile that ends early or makes no sense gives None, never a panic (the library is built with panic = abort).
//! Check against Apple's own decoder output on a real tile: examples/transit_dump.rs (run on the build box, tiles are not in the repo).
use crate::traffic_join::Range;

const LIMIT: usize = 1 << 20;   // OURS: as in vertex_pool.cpp, more points or pieces than this is a broken tile

/// Highest bit of each byte first (unlike the traffic tiles).
struct Bits<'a> { data: &'a [u8], at: usize }

impl<'a> Bits<'a> {
    fn get64(&mut self, n: u32) -> Option<u64> {
        if n > 64 || n as usize > self.data.len() * 8 - self.at { return None; }
        let mut v = 0u64;
        for _ in 0..n { v = v << 1 | (self.data[self.at / 8] >> (7 - self.at % 8) & 1) as u64; self.at += 1; }
        Some(v)
    }
    fn get(&mut self, n: u32) -> Option<u32> { if n > 32 { None } else { Some(self.get64(n)? as u32) } }
    fn flag(&mut self) -> Option<bool> { Some(self.get(1)? == 1) }
    /// 5 bits of width - 1.
    fn width(&mut self) -> Option<u32> { Some(self.get(5)? + 1) }
    fn sized(&mut self) -> Option<u32> { let n = self.width()?; self.get(n) }
    fn count(&mut self) -> Option<usize> { let n = self.sized()? as usize; (n <= LIMIT).then_some(n) }
    fn signed(&mut self, n: u32) -> Option<i32> { let v = self.get(n)?; Some(if n == 0 { 0 } else { (v << (32 - n)) as i32 >> (32 - n) }) }
    fn ids(&mut self, n: usize) -> Option<Vec<u64>> {
        if !self.flag()? { return Some(vec![0; n]); }
        let w = self.get(6)? + 1;
        (0..n).map(|_| self.get64(w)).collect()
    }
}

/// A line: `system` counts Apple's systems (subway, a railway, ...), `attrs` are its style attributes, sorted by key.
#[derive(Clone, Debug, PartialEq)]
pub struct Line { pub system: u32, pub rgb: [u8; 3], pub muid: u64, pub attrs: Vec<(u32, u32)> }

/// A piece of track: ranges of points, and the lines on it in Apple's side by side order.
#[derive(Clone, Debug, PartialEq)]
pub struct Link { pub sections: Range, pub lines: Vec<u32> }

/// `xy`: tile units 0..1, y up. `control`: per point, true = a curve's control point; empty = no curves in this tile.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Network { pub systems: Vec<u64>, pub lines: Vec<Line>, pub links: Vec<Link>, pub xy: Vec<f32>, pub control: Vec<bool>, pub sections: Vec<Range> }

/// Style attributes: each line starts from the one before, sets some keys (32 at most) and drops some.
fn attributes(b: &mut Bits, lines: &mut [Line]) -> Option<()> {
    let (key, value, adds, drops) = (b.get(5)?, b.get(5)?, b.get(5)?, b.get(5)?);
    let mut now = vec![(5, 1)];
    for l in lines {
        for _ in 0..b.get(adds)? {
            let (k, v) = (b.get(key)?, b.get(value)?);
            match now.binary_search_by_key(&k, |a: &(u32, u32)| a.0) { Ok(i) => now[i].1 = v, Err(i) => if now.len() < 32 { now.insert(i, (k, v)) } }
        }
        for _ in 0..b.get(drops)? { let k = b.get(key)?; now.retain(|a| a.0 != k); }
        l.attrs = now.clone();
    }
    Some(())
}

fn points(b: &mut Bits, out: &mut Network) -> Option<()> {
    let (sections, total) = (b.count()?, b.count()?);
    let (scale, run, step, first) = (b.get(5)?, b.get(5)?, b.get(4)?, b.get(5)?);
    let curves = b.flag()?;
    if sections == 0 || total == 0 { return Some(()); }
    if scale == 0 { return None; }
    let scale = ((1u32 << scale) - 1) as f32;
    let mut add = |x: i32, y: i32, control: bool| {
        out.xy.extend([x as f32 / scale, y as f32 / scale]);
        if curves { out.control.push(control); }
    };
    let mut at = 0usize;
    for _ in 0..sections {
        let (mut x, mut y) = (b.signed(first)?, b.signed(first)?);
        let more = b.get(run)? as usize;
        let w = b.get(step)?;
        if at + more >= total { return None; }
        add(x, y, false);
        for _ in 0..more {
            x = x.wrapping_add(b.signed(w)?);
            y = y.wrapping_add(b.signed(w)?);
            add(x, y, curves && b.flag()?);
        }
        out.sections.push(Range { first: at as u32, count: more as u32 + 1 });
        at += more + 1;
    }
    Some(())
}

pub fn read(systems: &[u8], network: &[u8]) -> Option<Network> {
    let mut out = Network::default();
    let b = &mut Bits { data: systems, at: 0 };
    let n = b.count()?;
    out.systems = b.ids(n)?;
    let mut first = Vec::with_capacity(n);   // first line of each system
    for system in 0..n as u32 {
        first.push(out.lines.len());
        let lines = b.count()?;
        if out.lines.len() + lines > LIMIT { return None; }
        out.lines.extend((0..lines).map(|_| Line { system, rgb: [0; 3], muid: 0, attrs: Vec::new() }));
    }
    for l in &mut out.lines { l.rgb = [b.get(8)? as u8, b.get(8)? as u8, b.get(8)? as u8]; }
    attributes(b, &mut out.lines)?;
    if b.flag()? { let w = b.width()?; for _ in 0..out.lines.len() { if b.flag()? { b.get(w)?; } } }   // names
    let muids = b.ids(out.lines.len())?;
    for (l, id) in out.lines.iter_mut().zip(muids) { l.muid = id; }

    let b = &mut Bits { data: network, at: 0 };
    let links = b.count()?;
    b.count()?;   // stations
    points(b, &mut out)?;
    let (count, system, line) = (b.width()?, b.width()?, b.width()?);
    if links == 0 { return Some(out); }
    let (w, total) = (b.width()?, b.width()?);
    let mut at = 0u32;
    for _ in 0..links {
        let count = b.get(w)?;
        out.links.push(Link { sections: Range { first: at, count }, lines: Vec::new() });
        at = at.checked_add(count)?;
        if at as usize > out.sections.len() { return None; }
    }
    b.get(total)?;   // number of line entries of all links together
    for l in &mut out.links {
        for _ in 0..b.get(count)? {
            let (s, i) = (b.get(system)? as usize, b.get(line)? as usize);
            let end = first.get(s + 1).copied().unwrap_or(out.lines.len());
            if let Some(i) = first.get(s).map(|f| f + i).filter(|i| *i < end) { l.lines.push(i as u32); }   // Apple keeps a dead entry instead
        }
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[derive(Default)]
    struct Out(Vec<u8>, usize);
    impl Out {
        fn bits(&mut self, v: u64, n: u32) -> &mut Self {
            for i in (0..n).rev() {
                if self.1 % 8 == 0 { self.0.push(0); }
                self.0[self.1 / 8] |= ((v >> i & 1) as u8) << (7 - self.1 % 8);
                self.1 += 1;
            }
            self
        }
        fn sized(&mut self, v: u32) -> &mut Self { let n = 32 - v.max(1).leading_zeros(); self.bits(n as u64 - 1, 5).bits(v as u64, n) }
    }
    fn hand_made() -> (Vec<u8>, Vec<u8>) {
        let mut s = Out::default();
        s.sized(2).bits(1, 1).bits(3, 6).bits(9, 4).bits(10, 4).sized(1).sized(2);       // two systems, ids 9 and 10, with 1 and 2 lines
        s.bits(0xff3c3c, 24).bits(0x2e9bf8, 24).bits(0x010203, 24);
        s.bits(4, 5).bits(4, 5).bits(2, 5).bits(1, 5);                                   // attributes: 4 bit keys and values, 2 bit adds, 1 bit drops
        s.bits(1, 2).bits(7, 4).bits(3, 4).bits(0, 1).bits(0, 2).bits(0, 1).bits(1, 2).bits(2, 4).bits(8, 4).bits(1, 1).bits(7, 4);
        s.bits(1, 1).bits(2, 5).bits(1, 1).bits(5, 3).bits(0, 1).bits(0, 1);             // one name
        s.bits(1, 1).bits(6, 6).bits(100, 7).bits(101, 7).bits(102, 7);
        let mut n = Out::default();
        n.sized(2).sized(0).sized(2).sized(5).bits(4, 5).bits(2, 5).bits(3, 4).bits(5, 5).bits(1, 1);   // points in 15ths, runs 2 bits, 5 bit signed starts
        n.bits(0, 5).bits(0b11111, 5).bits(2, 2).bits(5, 3);                                            // starts at 0, -1
        n.bits(15, 5).bits(1, 5).bits(1, 1).bits(0b11111, 5).bits(8, 5).bits(0, 1);                      // +15 +1 (control point), -1 +8
        n.bits(3, 5).bits(3, 5).bits(1, 2).bits(4, 3).bits(1, 4).bits(0, 4).bits(0, 1);
        n.bits(1, 5).bits(0, 5).bits(1, 5).bits(0, 5).bits(2, 5).bits(1, 1).bits(1, 1).bits(3, 3);       // widths 2, 1, 2; one section each; 3 entries
        n.bits(2, 2).bits(1, 1).bits(1, 2).bits(0, 1).bits(0, 2).bits(1, 2).bits(0, 1).bits(1, 2);       // lines 2 and 0; an entry past its system
        (s.0, n.0)
    }
    #[test] fn reads_a_hand_made_tile() {
        let (s, n) = hand_made();
        let t = read(&s, &n).unwrap();
        assert_eq!(t.systems, [9, 10]);
        assert_eq!(t.lines, [
            Line { system: 0, rgb: [255, 60, 60], muid: 100, attrs: vec![(5, 1), (7, 3)] },
            Line { system: 1, rgb: [46, 155, 248], muid: 101, attrs: vec![(5, 1), (7, 3)] },
            Line { system: 1, rgb: [1, 2, 3], muid: 102, attrs: vec![(2, 8), (5, 1)] }]);
        assert_eq!(t.links, [Link { sections: Range { first: 0, count: 1 }, lines: vec![2, 0] }, Link { sections: Range { first: 1, count: 1 }, lines: vec![] }]);
        assert_eq!(t.sections, [Range { first: 0, count: 3 }, Range { first: 3, count: 2 }]);
        assert_eq!(t.control, [false, true, false, false, false]);
        for (got, want) in t.xy.iter().zip([0.0, -1.0, 15.0, 0.0, 14.0, 8.0, 3.0, 3.0, 4.0, 3.0]) { assert!((got * 15.0 - want).abs() < 1e-5); }
    }
    #[test] fn broken_tiles_never_panic() {
        let (s, n) = hand_made();
        for k in 0..s.len() { let _ = read(&s[..k], &n); }
        for k in 0..n.len() { let _ = read(&s, &n[..k]); }
        assert!(read(&[], &[]).is_none() && read(&s, &n[..4]).is_none());
        let mut x = 1u64;
        for _ in 0..4000 {
            let mut noise = |v: &[u8]| -> Vec<u8> { v.iter().map(|b| { x = x.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407); if x >> 61 == 0 { (x >> 40) as u8 } else { *b } }).collect() };
            let (a, c) = (noise(&s), noise(&n));
            let _ = read(&a, &c);
        }
    }
}
