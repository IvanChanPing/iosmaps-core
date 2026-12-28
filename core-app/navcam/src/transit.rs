//! transit: reads the train and bus lines of Apple's transit tile (style 37, data at zoom 10, 13, 14, 15; owner item 9 "trai lins").
//! Input: the unpacked chapters 128 (systems and their lines) and 129 (track pieces, "links"). Not drawn yet: this is the reader only.
//!
//! Read from GeoServices 24B156: _readTransitSystems, _readTransitNetwork, decodeSectionEncodingWithHeader 0x192f9083c,
//! decodeAttributeSet, _readTransitSystemsChapterIDSet / LabelSet, _convertTransitLineKeys. Stations: the same reader plus
//! _decodeTransitLabelsFromStream, decodeZoomRanks, _decodeLabelTextPlacementsFromStream. Left out: names (their bits are skipped).
//!
//! A tile that ends early or makes no sense gives None, never a panic (the library is built with panic = abort).
//! Check against Apple's own decoder output on a real tile: examples/transit_dump.rs (run on the build box, tiles are not in the repo).
use crate::traffic_join::Range;

const MANY: usize = 1 << 16;    // OURS: more stations, entrances or transfers than this are a broken tile (real ones: up to 457)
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
    /// n values of w bits each, not needed.
    fn skip(&mut self, n: usize, w: u32) -> Option<()> { let n = n.checked_mul(w as usize)?; if n > self.data.len() * 8 - self.at { return None; } self.at += n; Some(()) }
    /// 6 bits of width - 1 (64 bit ids).
    fn id_width(&mut self) -> Option<u32> { Some(self.get(6)? + 1) }
    fn ids(&mut self, n: usize) -> Option<Vec<u64>> {
        if !self.flag()? { return Some(vec![0; n]); }
        let w = self.get(6)? + 1;
        (0..n).map(|_| self.get64(w)).collect()
    }
}

/// `badge`: type of the line's badge and where its text starts in the string chapter (10), if it has one.
/// A line: `system` counts Apple's systems (subway, a railway, ...), `attrs` are its style attributes, sorted by key.
#[derive(Clone, Debug, PartialEq)]
pub struct Line { pub system: u32, pub rgb: [u8; 3], pub muid: u64, pub attrs: Vec<(u32, u32)>, pub badge: Option<(u32, Option<u32>)> }

/// A piece of track: ranges of points, and the lines on it in Apple's side by side order.
#[derive(Clone, Debug, PartialEq)]
pub struct Link { pub sections: Range, pub lines: Vec<u32> }

/// A station. `xy` None = not in this tile. `lines`: the lines that stop here. `interchange`: drawn as one white mark instead of a dot per line.
/// `name`: where its name starts in the string chapter (10). `parent`: id of the station it belongs to, 0 = none. `from`..`to`: the zooms it is shown at, `to` 100 = no end (a big station hands over
/// to its parts).
#[derive(Clone, Debug, PartialEq)]
pub struct Station { pub xy: Option<[f32; 2]>, pub muid: u64, pub parent: u64, pub attrs: Vec<(u32, u32)>, pub lines: Vec<u32>, pub interchange: bool, pub from: f32, pub to: f32, pub name: Option<u32>, pub row: Vec<u32>, pub row_art: Option<(u32, u32)> }

/// A walk between two stations of one interchange, drawn as a line of its own. `xy` in tile units, y up; shown from zoom `from` to `to`.
#[derive(Clone, Debug, PartialEq)]
pub struct Transfer { pub xy: Vec<f32>, pub attrs: Vec<(u32, u32)>, pub from: f32, pub to: f32 }

/// `signs`: per system, the number of its station sign (attribute 49), 0 = none; empty = not in this tile.
/// `names` of the lines and `system_names`: where they start in the string chapter (10), all bits set = none; empty = not in this tile.
/// `xy`: tile units 0..1, y up. `control`: per point, true = a curve's control point; empty = no curves in this tile.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Network { pub systems: Vec<u64>, pub signs: Vec<u32>, pub names: Vec<u32>, pub system_names: Vec<u32>, pub lines: Vec<Line>, pub links: Vec<Link>, pub xy: Vec<f32>, pub control: Vec<bool>, pub sections: Vec<Range>, pub stations: Vec<Station>, pub transfers: Vec<Transfer> }

/// Style attributes: key 5 starts as `kind` (1 = line, 3 = point), each item starts from the one before, sets some keys (32 at most) and drops some.
fn attributes(b: &mut Bits, n: usize, kind: u32) -> Option<Vec<Vec<(u32, u32)>>> {
    let (key, value, adds, drops) = (b.get(5)?, b.get(5)?, b.get(5)?, b.get(5)?);
    let (mut now, mut out) = (vec![(5, kind)], Vec::new());
    for _ in 0..n {
        for _ in 0..b.get(adds)? {
            let (k, v) = (b.get(key)?, b.get(value)?);
            match now.binary_search_by_key(&k, |a: &(u32, u32)| a.0) { Ok(i) => now[i].1 = v, Err(i) => if now.len() < 32 { now.insert(i, (k, v)) } }
        }
        for _ in 0..b.get(drops)? { let k = b.get(key)?; now.retain(|a| a.0 != k); }
        out.push(now.clone());
    }
    Some(out)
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
        out.lines.extend((0..lines).map(|_| Line { system, rgb: [0; 3], muid: 0, attrs: Vec::new(), badge: None }));
    }
    for l in &mut out.lines { l.rgb = [b.get(8)? as u8, b.get(8)? as u8, b.get(8)? as u8]; }
    let attrs = attributes(b, out.lines.len(), 1)?;
    for (l, a) in out.lines.iter_mut().zip(attrs) { l.attrs = a; }
    out.names = names(b, out.lines.len())?;
    let muids = b.ids(out.lines.len())?;
    for (l, id) in out.lines.iter_mut().zip(muids) { l.muid = id; }
    if badges(b, &mut out.lines).is_some() {
        if let Some(s) = signs(b, &first, out.lines.len()) { out.signs = s; out.system_names = names(b, n).unwrap_or_default(); }
    }

    let b = &mut Bits { data: network, at: 0 };
    let links = b.count()?;
    let stations = b.count()?;
    points(b, &mut out)?;
    let (count, system, line) = (b.width()?, b.width()?, b.width()?);
    let (mut at, mut entries) = (0u32, Vec::with_capacity(links));
    if links > 0 {
    let (w, total) = (b.width()?, b.width()?);
    for _ in 0..links {
        let count = b.get(w)?;
        out.links.push(Link { sections: Range { first: at, count }, lines: Vec::new() });
        at = at.checked_add(count)?;
        if at as usize > out.sections.len() { return None; }
    }
    b.get(total)?;   // number of line entries of all links together
    for l in &mut out.links {
        entries.push(b.get(count)? as usize);
        for _ in 0..entries[entries.len() - 1] {
            let (s, i) = (b.get(system)? as usize, b.get(line)? as usize);
            let end = first.get(s + 1).copied().unwrap_or(out.lines.len());
            if let Some(i) = first.get(s).map(|f| f + i).filter(|i| *i < end) { l.lines.push(i as u32); }   // Apple keeps a dead entry instead
        }
    }
    }
    // OURS: a tile whose stations cannot be read still shows its lines.
    (out.stations, out.transfers) = stations_of(b, stations, &out, at as usize, &first, [count, system, line], &entries).unwrap_or_default();
    Some(out)
}

/// Names of lines or systems (iOS _readTransitSystemsChapterLabelSet 0x192fb18e4).
fn names(b: &mut Bits, n: usize) -> Option<Vec<u32>> {
    if !b.flag()? { return Some(Vec::new()); }
    let w = b.width()?;
    (0..n).map(|_| Some(if b.flag()? { b.get(w)? } else { u32::MAX })).collect()
}

/// Badge types, then their texts. OURS: a block that ends early leaves the rest of the lines without a badge.
fn badges(b: &mut Bits, lines: &mut [Line]) -> Option<()> {
    if !b.flag()? { return Some(()); }
    let w = b.width()?;
    b.sized()?;
    for l in lines.iter_mut() { if b.flag()? { l.badge = Some((b.get(w)?, None)); } }
    let w = b.width()?;
    for l in lines.iter_mut() { if b.flag()? { let at = b.get(w)?; if let Some(x) = &mut l.badge { x.1 = Some(at); } } }
    Some(())
}

/// After the badges: a zoom per line, a byte per line, then the attributes of the systems (iOS _readTransitSystems 0x1905b4460).
fn signs(b: &mut Bits, first: &[usize], lines: usize) -> Option<Vec<u32>> {
    if b.flag()? { let w = b.width()?; for _ in 0..lines { if b.flag()? { b.get(w)?; } } }
    for (i, f) in first.iter().enumerate() {
        if b.flag()? { for _ in *f..first.get(i + 1).copied().unwrap_or(lines) { if b.flag()? { b.get(8)?; } } }
    }
    if !b.flag()? { return Some(Vec::new()); }
    Some(attributes(b, first.len(), 0)?.iter().map(|a| a.iter().find(|x| x.0 == 49).map_or(0, |x| x.1)).collect())
}

/// Offsets of names in the string chapter: skipped.
fn labels(b: &mut Bits, n: usize) -> Option<Vec<Option<u32>>> {
    if !b.flag()? { return Some(vec![None; n]); }
    let w = b.width()?;
    b.sized()?;
    (0..n).map(|_| Some(if b.flag()? { Some(b.get(w)?) } else { None })).collect()
}

fn zoom_ranks(b: &mut Bits, n: usize) -> Option<Vec<f32>> {
    if !b.flag()? { return Some(vec![100.0; n]); }
    let (scale, base, w) = (b.sized()? as f32, b.sized()? as f32, b.width()?);
    (0..n).map(|_| Some(if b.flag()? { (b.get(w)? as f32 + base) / scale } else { 100.0 })).collect()
}

/// Where the names may stand: skipped.
fn placements(b: &mut Bits, n: usize, points: bool) -> Option<()> {
    if n == 0 || !b.flag()? { return Some(()); }
    b.sized()?;
    let (count, a, c, d, xy) = (b.get(3)? + 1, b.get(3)? + 1, b.get(3)? + 1, b.get(3)? + 1, b.width()?);
    for _ in 0..n {
        if !b.flag()? { continue; }
        b.get(1)?;
        for _ in 0..b.get(count)? {
            b.get(a + c)?;
            if b.flag()? { b.get(d)?; }
            b.get(1)?;
            if b.flag()? && points { b.skip(2, xy)?; }
        }
    }
    Some(())
}

/// The rest of chapter 129, in Apple's order. `used`: point ranges taken by the links; `widths`: of the line lists (count, system, line);
/// `entries`: line entries of each link. The lines that stop at a station come second to last, so everything before has to be walked.
/// Blocks Apple reads only above a tile version (8..64) are always present in the tiles served today.
fn stations_of(b: &mut Bits, n: usize, net: &Network, used: usize, first: &[usize], widths: [u32; 3], entries: &[usize]) -> Option<(Vec<Station>, Vec<Transfer>)> {
    let [count, system, line] = widths;
    if n > MANY { return None; }
    let mut out = Vec::with_capacity(n);
    let mut section = used;
    for _ in 0..n {
        let xy = if b.flag()? {
            let r = net.sections.get(section)?;
            if r.count != 1 { return None; }
            section += 1;
            Some([net.xy[2 * r.first as usize], net.xy[2 * r.first as usize + 1]])
        } else { None };
        out.push(Station { xy, muid: 0, parent: 0, attrs: Vec::new(), lines: Vec::new(), interchange: false, from: 0.0, to: 100.0, name: None, row: Vec::new(), row_art: None });
    }
    if n > 0 { for (s, a) in out.iter_mut().zip(attributes(b, n, 3)?) { s.attrs = a; } }
    for (s, name) in out.iter_mut().zip(labels(b, n)?) { s.name = name; }
    for (s, id) in out.iter_mut().zip(b.ids(n)?) { s.muid = id; }
    // A station by its number, or an id.
    let either = |b: &mut Bits, station: u32, id: u32| if b.flag()? { b.get(station).map(|_| ()) } else { b.get64(id).map(|_| ()) };
    if b.flag()? {   // stations at the ends of the links
        let (id, index) = (b.id_width()?, b.width()?);
        b.sized()?;
        for k in entries {
            either(b, index, id)?;
            either(b, index, id)?;
            for _ in 0..*k { b.get(2)?; for _ in 0..2 { if b.flag()? { either(b, index, id)?; } } }
        }
    }
    if b.flag()? {
        let (a, c) = (b.width()?, b.width()?);
        b.sized()?;
        for _ in 0..n { let k = b.get(a)? as usize; b.skip(k, c)?; }
    }
    if b.flag()? { let w = b.width()?; b.skip(entries.iter().sum(), w)?; }
    if !net.links.is_empty() && b.flag()? { return None; }
    let (mut access, mut access_points) = (0, false);
    if b.flag()? {   // entrances
        access = b.count()?;
        if access > MANY { return None; }
        let (id, index, id2, w) = (b.id_width()?, b.width()?, b.id_width()?, b.width()?);
        let mut own = Network::default();
        points(b, &mut own)?;
        access_points = !own.xy.is_empty();
        attributes(b, access, 3)?;
        for _ in 0..access {
            b.get64(id)?;
            either(b, index, id2)?;
            b.get(2)?;
            b.get(w)?;
            if b.flag()? { let w = b.get(4)? + 1; b.get(w)?; }
        }
    }
    if b.flag()? {   // the station a station belongs to
        let (id, index) = (b.id_width()?, b.width()?);
        let ids = (0..b.count()?).map(|_| b.get64(id)).collect::<Option<Vec<_>>>()?;
        for i in 0..n {
            if !b.flag()? { continue; }
            let (station, k) = (b.flag()?, b.get(index)? as usize);
            out[i].parent = if station { out.get(k)?.muid } else { *ids.get(k)? };
            if b.flag()? { b.get(1 + index)?; }
        }
    }
    if b.flag()? && n > 0 { for (s, r) in out.iter_mut().zip(zoom_ranks(b, n)?) { s.from = if r < 100.0 { r } else { 0.0 }; } }
    let (mut transfers, mut walks, mut owner) = (0, Vec::new(), Vec::new());   // owner: which transfer a piece belongs to
    if b.flag()? {
        let (c, sections, id, index) = (b.width()?, b.width()?, b.id_width()?, b.width()?);
        transfers = b.count()?;
        if transfers > MANY { return None; }
        for i in 0..transfers {
            let (k, pieces) = (b.get(c)?, b.get(sections)? as usize);
            if owner.len() + pieces > MANY { return None; }
            owner.extend(std::iter::repeat(i).take(pieces));
            for _ in 0..k { either(b, index, id)?; }
        }
        let mut own = Network::default();
        points(b, &mut own)?;
        let attrs = if b.flag()? { attributes(b, transfers, 1)? } else { vec![vec![(5, 1)]; transfers] };
        for (r, i) in own.sections.iter().zip(&owner) {
            let xy = own.xy.get(2 * r.first as usize..2 * (r.first as usize + r.count as usize))?.to_vec();
            walks.push(Transfer { xy, attrs: attrs[*i].clone(), from: 0.0, to: 100.0 });
        }
    }
    if b.flag()? {
        let (name, c, w) = (b.width()?, b.width()?, b.width()?);
        b.sized()?;
        b.sized()?;
        for s in &mut out {   // the badges under the name (iOS TransitNodeLabelFeature::newGraphicAnnotationPart 0x1b73c6c10)
            b.get(2)?;
            if b.flag()? { b.skip(3, name)?; }
            for _ in 0..b.get(c)? {
                let (k, i) = (b.get(system)? as usize, b.get(line)? as usize);
                let end = first.get(k + 1).copied().unwrap_or(net.lines.len());
                if let Some(i) = first.get(k).map(|f| f + i).filter(|i| *i < end) { s.row.push(i as u32); }
            }
            if b.flag()? { s.row_art = Some((b.get(w)?, b.get(c)?)); }
        }
    }
    if b.flag()? { b.sized()?; for _ in 0..net.links.len() { if b.flag()? { let k = b.get(count)? as usize; b.skip(k, count)?; } } }
    for (s, r) in out.iter_mut().zip(zoom_ranks(b, n)?) { s.to = r; }
    if b.flag()? { for k in entries { if b.flag()? { b.skip(*k, 2)?; } } }   // directions
    if b.flag()? {   // the part of a link a section covers
        let w = b.width()?;
        for l in &net.links { if b.flag()? { for _ in 0..2 * l.sections.count { if b.flag()? { b.get(w)?; } } } }
    }
    labels(b, access)?;
    placements(b, n, !net.xy.is_empty())?;
    placements(b, access, access_points)?;
    let (from, to) = (zoom_ranks(b, transfers)?, zoom_ranks(b, transfers)?);
    for (t, i) in walks.iter_mut().zip(&owner) { t.from = if from[*i] < 100.0 { from[*i] } else { 0.0 }; t.to = to[*i]; }
    for _ in 0..2 { zoom_ranks(b, access)?; }
    if b.flag()? { for s in &mut out { s.interchange = b.flag()?; } }
    if b.flag()? {
        let (c, d) = (b.width()?, b.width()?);
        b.sized()?;
        for _ in 0..access { if b.flag()? { b.get(c)?; if b.flag()? { b.get(d)?; } } }
    }
    if b.flag()? {
        let (id, index, c) = (b.id_width()?, b.width()?, b.id_width()?);
        let k = b.count()?;
        b.sized()?;
        for _ in 0..k { b.get(index)?; for _ in 0..b.get64(c)? { either(b, index, id)?; } }
    }
    if b.flag()? {
        let w = b.width()?;
        b.sized()?;
        for s in &mut out {
            if !b.flag()? { continue; }
            for _ in 0..b.get(w)? {
                let (k, i) = (b.get(system)? as usize, b.get(line)? as usize);
                let end = first.get(k + 1).copied().unwrap_or(net.lines.len());
                if let Some(i) = first.get(k).map(|f| f + i).filter(|i| *i < end) { s.lines.push(i as u32); }
            }
        }
    }
    Some((out, walks))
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
        s.bits(1, 1).bits(3, 5).sized(2).bits(1, 1).bits(9, 4).bits(0, 1).bits(1, 1).bits(8, 4).bits(2, 5).bits(1, 1).bits(5, 3).bits(0, 2);   // badges 9 (text at 5) and 8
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
        assert_eq!(t.names, [5, u32::MAX, u32::MAX]);
        assert_eq!(t.lines, [
            Line { system: 0, rgb: [255, 60, 60], muid: 100, attrs: vec![(5, 1), (7, 3)], badge: Some((9, Some(5))) },
            Line { system: 1, rgb: [46, 155, 248], muid: 101, attrs: vec![(5, 1), (7, 3)], badge: None },
            Line { system: 1, rgb: [1, 2, 3], muid: 102, attrs: vec![(2, 8), (5, 1)], badge: Some((8, None)) }]);
        assert_eq!(t.links, [Link { sections: Range { first: 0, count: 1 }, lines: vec![2, 0] }, Link { sections: Range { first: 1, count: 1 }, lines: vec![] }]);
        assert_eq!(t.sections, [Range { first: 0, count: 3 }, Range { first: 3, count: 2 }]);
        assert_eq!(t.control, [false, true, false, false, false]);
        for (got, want) in t.xy.iter().zip([0.0, -1.0, 15.0, 0.0, 14.0, 8.0, 3.0, 3.0, 4.0, 3.0]) { assert!((got * 15.0 - want).abs() < 1e-5); }
    }
    #[test] fn reads_the_signs_of_the_systems() {
        let mut o = Out(Vec::new(), 0);
        o.bits(1, 1).bits(3, 5).bits(1, 1).bits(9, 4).bits(0, 2);                          // zooms of three lines, 4 bits
        o.bits(0, 1).bits(1, 1).bits(0, 1).bits(1, 1).bits(77, 8);                         // bytes: none for system 0; one for the last line
        o.bits(1, 1).bits(6, 5).bits(4, 5).bits(2, 5).bits(1, 5);                          // attributes: 6 bit keys, 4 bit values
        o.bits(1, 2).bits(49, 6).bits(11, 4).bits(0, 1).bits(1, 2).bits(37, 6).bits(4, 4).bits(1, 1).bits(49, 6);
        o.bits(1, 1).bits(3, 5).bits(0, 1).bits(1, 1).bits(9, 4);                          // names of the systems
        let mut b = Bits { data: &o.0, at: 0 };
        assert_eq!(signs(&mut b, &[0, 1], 3), Some(vec![11, 0]));
        assert_eq!(names(&mut b, 2), Some(vec![u32::MAX, 9]));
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
