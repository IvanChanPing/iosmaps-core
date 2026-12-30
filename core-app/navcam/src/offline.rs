//! offline: map areas kept on the phone (Profile > Offline Maps), from Apple's own offline service. No network here: core.cpp sends the request
//! and the downloads, this file builds the request, reads the answer, keeps the pieces and hands out one map tile.
//!
//! Read from GeoServices 24B156 and checked on real pieces 2026-12-25 (projects/iosmaps-core/JOURNAL.md, tools-notes/offline):
//! - POST /api/batchesForRegion, GEOPBOfflineDataBatchesRequest: 1 region {5 south, 6 west, 7 north, 8 east}, 2 language, 3 layers.
//! - Answer: 1 per layer {1 {1 layer, 2 version}, 2 per piece {1 id, 2 path, 3 bytes, 4 bytes to download}}.
//! - A piece = a cpio archive ("070701"); the name of an entry is its key in hex. A value may be packed with LZFSE ("bvx").
//! - Map tile (layer 9), _offlineDataKeyForTileKey: 0x19050b864: 4 bytes style, 8 bytes zoom << 59 | x << 29 | y, then a country version as text;
//!   we use the version without a country. Styles seen: 1, 20, 37, 53, 68, 73, 83, 88, 90 (zoom 1 to 17); not 58 (lanes) nor 7 (satellite).
//!
//! - Search (layer 3): one marisa file, read by offline_search.rs. It is unpacked beside its piece ("<piece>.index"), the piece itself is emptied.
//!
//! On disk (`dir`): "<layer>-<version>-<id>.cpio" per piece, "<number>.area" per area = its name, "@" and its
//! rectangle (OfflineMaps.kt), then one piece per line. Areas share pieces
//! (the world's low zooms are one 45 MB piece), so a piece goes only with the last area that uses it.
use std::collections::{HashMap, HashSet};
use std::fs::{self, File};
use std::io::{self, BufReader, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::RwLock;
use crate::offline_search::{best, Index};

pub const TILES: u32 = 9;
pub const SEARCH: u32 = 3;
const HEAD: usize = 110;   // cpio "newc": the magic and 13 numbers of 8 hex digits
const LARGEST: u32 = 64 << 20;   // of an entry that is read into memory (a map tile); a search entry is larger and goes from file to file

fn varint(out: &mut Vec<u8>, mut v: u64) {
    while v > 127 { out.push(v as u8 & 127 | 128); v >>= 7; }
    out.push(v as u8);
}
fn bytes(out: &mut Vec<u8>, field: u64, b: &[u8]) { varint(out, field << 3 | 2); varint(out, b.len() as u64); out.extend_from_slice(b); }

/// bounds: south, west, north, east in degrees.
pub fn request(bounds: [f64; 4], language: &str, layers: &[u32]) -> Vec<u8> {
    let (mut region, mut out) = (Vec::new(), Vec::new());
    for (field, v) in (5u64..).zip(bounds) { varint(&mut region, field << 3 | 1); region.extend_from_slice(&v.to_le_bytes()); }
    bytes(&mut out, 1, &region);
    bytes(&mut out, 2, language.as_bytes());
    for &l in layers { varint(&mut out, 3 << 3); varint(&mut out, l as u64); }
    out
}

pub(crate) enum Value<'a> { Number(u64), Bytes(&'a [u8]) }
/// The fields of one protobuf message; None = not a whole message.
pub(crate) fn fields(mut b: &[u8]) -> Option<Vec<(u64, Value<'_>)>> {
    fn number(b: &mut &[u8]) -> Option<u64> {
        let mut v = 0u64;
        for shift in (0..64).step_by(7) {
            let (&c, rest) = b.split_first()?;
            *b = rest;
            v |= ((c & 127) as u64) << shift;
            if c < 128 { return Some(v); }
        }
        None
    }
    let mut out = Vec::new();
    while !b.is_empty() {
        let key = number(&mut b)?;
        let take = match key & 7 { 0 => { let v = number(&mut b)?; out.push((key >> 3, Value::Number(v))); continue; } 1 => 8, 5 => 4, 2 => number(&mut b)?, _ => return None };
        let take = usize::try_from(take).ok().filter(|&n| n <= b.len())?;
        let (v, rest) = b.split_at(take);
        b = rest;
        out.push((key >> 3, Value::Bytes(v)));
    }
    Some(out)
}

#[derive(Debug, Clone, PartialEq, Default)]
pub struct Piece { pub file: String, pub path: String, pub size: u64, pub download: u64 }

/// Every piece of the answer. A piece whose id or path is not plain text is an error: both end up in a file name and an address.
pub fn pieces(answer: &[u8]) -> Option<Vec<Piece>> {
    let mut out = Vec::new();
    for (f, v) in fields(answer)? {
        let (1, Value::Bytes(layer)) = (f, v) else { continue };
        let (mut which, mut version, mut list) = (0, 0, Vec::new());
        for (f, v) in fields(layer)? {
            match (f, v) {
                (1, Value::Bytes(b)) => for (f, v) in fields(b)? { if let Value::Number(n) = v { if f == 1 { which = n } else if f == 2 { version = n } } },
                (2, Value::Bytes(b)) => list.push(b),
                _ => {}
            }
        }
        for b in list {
            let (mut p, mut id) = (Piece::default(), "");
            for (f, v) in fields(b)? {
                match (f, v) {
                    (1, Value::Bytes(b)) => id = std::str::from_utf8(b).ok()?,
                    (2, Value::Bytes(b)) => p.path = std::str::from_utf8(b).ok()?.to_string(),
                    (3, Value::Number(n)) => p.size = n,
                    (4, Value::Number(n)) => p.download = n,
                    _ => {}
                }
            }
            let plain = |s: &str, more: &str| !s.is_empty() && s.bytes().all(|c| c.is_ascii_alphanumeric() || more.as_bytes().contains(&c));
            if !plain(id, "_-") || !plain(&p.path, "_-/") || !p.path.starts_with("/api/") { return None; }
            p.file = format!("{which}-{version}-{id}.cpio");
            out.push(p);
        }
    }
    Some(out)
}

pub fn tile_key(style: u32, z: u32, x: u32, y: u32) -> [u8; 12] {
    let mut k = [0; 12];
    k[..4].copy_from_slice(&style.to_be_bytes());
    k[4..].copy_from_slice(&((z as u64) << 59 | (x as u64) << 29 | y as u64).to_be_bytes());
    k
}

/// Key, place and length of every entry; an archive without its end mark is an error (a download cut short).
fn entries<R: Read + Seek>(r: R) -> io::Result<Vec<(Vec<u8>, u64, u32)>> {
    let bad = || io::Error::from(io::ErrorKind::InvalidData);
    let (mut r, mut at, mut out) = (BufReader::with_capacity(4096, r), 0u64, Vec::new());
    loop {
        let mut head = [0u8; HEAD];
        r.read_exact(&mut head)?;
        if &head[..6] != b"070701" { return Err(bad()); }
        let number = |i: usize| std::str::from_utf8(&head[6 + 8 * i..14 + 8 * i]).ok().and_then(|s| u32::from_str_radix(s, 16).ok()).ok_or_else(bad);
        let (size, name) = (number(6)?, number(11)?);
        if !(1..=4096).contains(&name) { return Err(bad()); }   // any size: too large a one runs past the end of the file and fails there
        let data = (at + HEAD as u64 + name as u64 + 3) & !3;
        let mut text = vec![0u8; (data - at) as usize - HEAD];
        r.read_exact(&mut text)?;
        text.truncate(name as usize - 1);
        if text == b"TRAILER!!!" { return Ok(out); }
        let key = std::str::from_utf8(&text).ok().filter(|t| t.len() % 2 == 0 && t.is_ascii())
            .and_then(|t| (0..t.len()).step_by(2).map(|i| u8::from_str_radix(&t[i..i + 2], 16).ok()).collect::<Option<Vec<u8>>>()).ok_or_else(bad)?;
        out.push((key, data, size));
        let next = (data + size as u64 + 3) & !3;
        r.seek_relative((next - data) as i64)?;
        at = next;
    }
}

/// An archive with nothing in it: what stays of a search piece once its file is unpacked.
fn empty_archive() -> Vec<u8> {
    let mut out = b"070701".to_vec();
    for i in 0..13 { out.extend(format!("{:08x}", if i == 11 { 11 } else { 0 }).bytes()); }
    out.extend(b"TRAILER!!!\0\0\0\0");
    out
}
fn layer(piece: &str) -> Option<u32> { piece.split('-').next()?.parse().ok() }
fn unpack(raw: Vec<u8>) -> io::Result<Vec<u8>> {
    if !raw.starts_with(b"bvx") { return Ok(raw); }
    let mut out = Vec::new();
    lzfse_rust::decode_bytes(&raw, &mut out).map_err(|_| io::ErrorKind::InvalidData)?;
    Ok(out)
}
fn read_at(path: &Path, at: u64, size: u32) -> io::Result<Vec<u8>> {
    if size > LARGEST { return Err(io::ErrorKind::InvalidData.into()); }
    let mut f = File::open(path)?;
    f.seek(SeekFrom::Start(at))?;
    let mut raw = vec![0; size as usize];
    f.read_exact(&mut raw)?;
    unpack(raw)
}

/// Writes an entry to a file of its own, unpacked, without holding it in memory. The search entry of Kings County has 87 MB: over LARGEST, so until
/// 2026-12-25 the piece was thrown away after every download and the area never became whole (owner "It won finis").
fn unpack_to(from: &Path, at: u64, size: u32, to: &Path) -> io::Result<()> {
    let mut f = File::open(from)?;
    f.seek(SeekFrom::Start(at))?;
    let mut start = Vec::new();
    Read::by_ref(&mut f).take(size.min(3) as u64).read_to_end(&mut start)?;
    f.seek(SeekFrom::Start(at))?;
    let (mut entry, mut out) = (f.take(size as u64), File::create(to)?);
    if start == b"bvx" { lzfse_rust::LzfseRingDecoder::default().decode(&mut entry, &mut out).map_err(|_| io::ErrorKind::InvalidData)?; }
    else if io::copy(&mut entry, &mut out)? != size as u64 { return Err(io::ErrorKind::UnexpectedEof.into()); }
    Ok(())
}

struct Place { file: u32, at: u64, size: u32 }
pub struct Store { dir: PathBuf, files: Vec<String>, tiles: HashMap<Vec<u8>, Place>, search: Vec<PathBuf> }
impl Store {
    /// Reads what is in the folder. A piece that cannot be read is removed: its area shows as not complete and can be downloaded again.
    pub fn open(dir: &Path) -> io::Result<Store> {
        fs::create_dir_all(dir)?;
        let mut s = Store { dir: dir.to_path_buf(), files: Vec::new(), tiles: HashMap::new(), search: Vec::new() };
        for e in fs::read_dir(dir)?.flatten() {
            let Ok(name) = e.file_name().into_string() else { continue };
            let alone = name.strip_suffix(".index").is_some_and(|piece| !s.has(piece));   // the app stopped between the two files
            if alone || name.ends_with(".part") || name.ends_with(".cpio") && s.add(&name).is_err() { let _ = fs::remove_file(e.path()); }
        }
        Ok(s)
    }
    fn add(&mut self, name: &str) -> io::Result<()> {
        let list = entries(File::open(self.dir.join(name))?)?;
        let index = self.dir.join(format!("{name}.index"));
        if layer(name) == Some(SEARCH) && index.is_file() && !self.search.contains(&index) { self.search.push(index); }
        if layer(name) != Some(TILES) || self.files.iter().any(|f| f == name) { return Ok(()); }
        let file = self.files.len() as u32;
        self.files.push(name.to_string());
        for (key, at, size) in list { self.tiles.insert(key, Place { file, at, size }); }
        Ok(())
    }
    pub fn has(&self, piece: &str) -> bool { self.dir.join(piece).is_file() }
    /// Takes in a piece the download wrote as "<piece>.part". It gets its name only when it is whole, so a stop halfway never leaves a broken one.
    pub fn adopt(&mut self, piece: &str) -> io::Result<()> {
        if piece.contains(['/', '\\']) || !piece.ends_with(".cpio") { return Err(io::ErrorKind::InvalidInput.into()); }
        let part = self.dir.join(format!("{piece}.part"));
        let list = match File::open(&part).and_then(entries) { Ok(l) => l, Err(e) => { let _ = fs::remove_file(part); return Err(e); } };
        if layer(piece) == Some(SEARCH) {
            if let Some((_, at, size)) = list.iter().find(|(key, ..)| key.starts_with(b"index_")) {
                let file = self.dir.join(format!("{piece}.index"));
                let half = self.dir.join(format!("{piece}.index.part"));
                if let Err(e) = unpack_to(&part, *at, *size, &half) { let _ = fs::remove_file(half); let _ = fs::remove_file(part); return Err(e); }
                fs::rename(half, file)?;
                fs::write(&part, empty_archive())?;
            }
        }
        fs::rename(part, self.dir.join(piece))?;
        self.add(piece)
    }
    pub fn tile(&self, style: u32, z: u32, x: u32, y: u32) -> Option<Vec<u8>> {
        let p = self.tiles.get(&tile_key(style, z, x, y)[..])?;
        read_at(&self.dir.join(&self.files[p.file as usize]), p.at, p.size).ok()
    }
    /// Places of all areas that fit, best first, each as its protobuf record. None = no area with search on the phone.
    pub fn find(&self, words: &str, typing: bool, near: [f64; 2], most: usize) -> Option<Vec<Vec<u8>>> {
        if self.search.is_empty() { return None; }
        let words: Vec<&str> = words.split_whitespace().collect();
        let all = self.search.iter().filter_map(|f| Index::open(f).ok()).flat_map(|i| i.search(&words, typing, near)).collect();
        Some(best(all, most).into_iter().map(|f| f.record).collect())
    }
    pub fn place(&self, id: u64) -> Option<Vec<u8>> { self.search.iter().find_map(|f| Index::open(f).ok()?.place(id)) }
    pub fn save_area(&self, number: u64, name: &str, pieces: &[&str]) -> io::Result<()> {
        let part = self.dir.join(format!("{number}.area.part"));
        fs::write(&part, format!("{}\n{}\n", name.replace(['\n', '\r'], " "), pieces.join("\n")))?;
        fs::rename(part, self.dir.join(format!("{number}.area")))
    }
    /// Number, name, bytes on the phone, complete; oldest first.
    pub fn areas(&self) -> Vec<(u64, String, u64, bool)> {
        let mut out: Vec<_> = self.lists().into_iter().map(|(n, text)| {
            let mut l = text.lines();
            let name = l.next().unwrap_or_default().to_string();
            let (mut size, mut whole) = (0, true);
            for p in l.filter(|p| p.ends_with(".cpio")) { match fs::metadata(self.dir.join(p)) { Ok(m) => size += m.len() + fs::metadata(self.dir.join(format!("{p}.index"))).map_or(0, |i| i.len()), Err(_) => whole = false } }
            (n, name, size, whole)
        }).collect();
        out.sort();
        out
    }
    fn lists(&self) -> Vec<(u64, String)> {
        fs::read_dir(&self.dir).into_iter().flatten().flatten().filter_map(|e| {
            let n = e.file_name().to_str()?.strip_suffix(".area")?.parse().ok()?;
            Some((n, fs::read_to_string(e.path()).ok()?))
        }).collect()
    }
    /// Removes the area and every piece no other area uses, then reads the folder again.
    pub fn remove_area(&mut self, number: u64) -> io::Result<()> {
        fs::remove_file(self.dir.join(format!("{number}.area")))?;
        let used: HashSet<String> = self.lists().iter().flat_map(|(_, t)| t.lines().skip(1).map(str::to_string).collect::<Vec<_>>()).collect();
        for e in fs::read_dir(&self.dir)?.flatten() {
            if e.file_name().to_str().map(|n| n.strip_suffix(".index").unwrap_or(n)).is_some_and(|n| n.ends_with(".cpio") && !used.contains(n)) { fs::remove_file(e.path())?; }
        }
        *self = Store::open(&self.dir)?;
        Ok(())
    }
}

static STORE: RwLock<Option<Store>> = RwLock::new(None);

/// Bytes handed to C++, given back with offline_free. data = null: nothing.
#[repr(C)]
pub struct Bytes { data: *mut u8, size: usize }
fn give(v: Option<Vec<u8>>) -> Bytes {
    match v {
        Some(v) if !v.is_empty() => { let size = v.len(); Bytes { data: Box::into_raw(v.into_boxed_slice()) as *mut u8, size } }
        _ => Bytes { data: std::ptr::null_mut(), size: 0 },
    }
}
/// # Safety
/// `data` points to `size` readable bytes, or size is 0.
unsafe fn view<'a>(data: *const u8, size: usize) -> &'a [u8] { if size == 0 || data.is_null() { &[] } else { std::slice::from_raw_parts(data, size) } }

/// # Safety
/// `b` came from this file and is given back once.
#[no_mangle]
pub unsafe extern "C" fn offline_free(b: Bytes) { if !b.data.is_null() { drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(b.data, b.size))); } }
/// Once at the start, before any tile is asked for. Returns how many map tiles are on the phone.
/// # Safety
/// `dir` = `size` bytes of text.
#[no_mangle]
pub unsafe extern "C" fn offline_open(dir: *const u8, size: usize) -> usize {
    let s = std::str::from_utf8(view(dir, size)).ok().and_then(|d| Store::open(Path::new(d)).ok());
    let n = s.as_ref().map_or(0, |s| s.tiles.len());
    if let Ok(mut store) = STORE.write() { *store = s; }
    n
}
/// Map tiles on the phone.
#[no_mangle]
pub extern "C" fn offline_count() -> usize { STORE.read().ok().and_then(|s| Some(s.as_ref()?.tiles.len())).unwrap_or(0) }
#[no_mangle]
pub extern "C" fn offline_tile(style: u32, z: u32, x: u32, y: u32) -> Bytes {
    give(STORE.read().ok().and_then(|s| s.as_ref()?.tile(style, z, x, y)))
}
/// # Safety
/// `language` = `size` bytes of text, `layers` = `count` numbers.
#[no_mangle]
pub unsafe extern "C" fn offline_request(south: f64, west: f64, north: f64, east: f64, language: *const u8, size: usize, layers: *const u32, count: usize) -> Bytes {
    let layers = if count == 0 { &[][..] } else { std::slice::from_raw_parts(layers, count) };
    give(std::str::from_utf8(view(language, size)).ok().map(|l| request([south, west, north, east], l, layers)))
}
/// The answer as text, one piece per line: file, path, bytes to download, 1 when it is on the phone already (tabs between). Nothing = not readable.
/// # Safety
/// `answer` = `size` bytes.
#[no_mangle]
pub unsafe extern "C" fn offline_plan(answer: *const u8, size: usize) -> Bytes {
    let Ok(store) = STORE.read() else { return give(None) };
    give(pieces(view(answer, size)).map(|l| l.iter().map(|p| {
        format!("{}\t{}\t{}\t{}\n", p.file, p.path, p.download, store.as_ref().is_some_and(|s| s.has(&p.file)) as u8)
    }).collect::<String>().into_bytes()))
}
/// # Safety
/// `piece` = `size` bytes of text.
#[no_mangle]
pub unsafe extern "C" fn offline_adopt(piece: *const u8, size: usize) -> bool {
    let (Ok(piece), Ok(mut store)) = (std::str::from_utf8(view(piece, size)), STORE.write()) else { return false };
    store.as_mut().is_some_and(|s| s.adopt(piece).is_ok())
}
/// `text`: the area's name, then one piece per line.
/// # Safety
/// `text` = `size` bytes.
#[no_mangle]
pub unsafe extern "C" fn offline_area_save(number: u64, text: *const u8, size: usize) -> bool {
    let (Ok(text), Ok(store)) = (std::str::from_utf8(view(text, size)), STORE.read()) else { return false };
    let mut lines = text.lines();
    let name = lines.next().unwrap_or_default();
    store.as_ref().is_some_and(|s| s.save_area(number, name, &lines.collect::<Vec<_>>()).is_ok())
}
/// One area per line: number, bytes, 1 = complete, name (tabs between).
#[no_mangle]
pub extern "C" fn offline_areas() -> Bytes {
    give(STORE.read().ok().and_then(|s| Some(s.as_ref()?.areas().iter().map(|(n, name, size, whole)| format!("{n}\t{size}\t{}\t{name}\n", *whole as u8)).collect::<String>().into_bytes())))
}
#[no_mangle]
pub extern "C" fn offline_area_remove(number: u64) -> bool {
    STORE.write().ok().is_some_and(|mut s| s.as_mut().is_some_and(|s| s.remove_area(number).is_ok()))
}

/// Records as one message, field 1 repeated. data = null: no area with search on the phone; an empty message cannot be told from that, so "nothing
/// found" is one empty record.
fn records(list: Option<Vec<Vec<u8>>>) -> Bytes {
    give(list.map(|l| {
        let mut out = Vec::new();
        for r in &l { bytes(&mut out, 1, r); }
        if l.is_empty() { bytes(&mut out, 1, &[]); }
        out
    }))
}
/// `words`: lower case, no accents or apostrophes, spaces between.
/// # Safety
/// `words` = `size` bytes of text.
#[no_mangle]
pub unsafe extern "C" fn offline_search(words: *const u8, size: usize, typing: bool, lat: f64, lon: f64, most: usize) -> Bytes {
    let (Ok(words), Ok(store)) = (std::str::from_utf8(view(words, size)), STORE.read()) else { return give(None) };
    records(store.as_ref().and_then(|s| s.find(words, typing, [lat, lon], most)))
}
#[no_mangle]
pub extern "C" fn offline_place(id: u64) -> Bytes { records(STORE.read().ok().and_then(|s| Some(vec![s.as_ref()?.place(id)?]))) }

#[cfg(test)]
mod tests {
    use super::*;

    fn cpio(list: &[(&str, &[u8])]) -> Vec<u8> {
        let mut out = Vec::new();
        for (name, data) in list.iter().chain(&[("TRAILER!!!", &b""[..])]) {
            out.extend(b"070701");
            for i in 0..13 { out.extend(format!("{:08x}", match i { 6 => data.len(), 11 => name.len() + 1, _ => 0 }).bytes()); }
            out.extend(name.bytes().chain([0]));
            while out.len() % 4 != 0 { out.push(0); }
            out.extend_from_slice(data);
            while out.len() % 4 != 0 { out.push(0); }
        }
        out
    }
    fn folder(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("offline-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        d
    }
    fn save(s: &mut Store, piece: &str, data: &[u8]) -> io::Result<()> {
        fs::write(s.dir.join(format!("{piece}.part")), data)?;
        s.adopt(piece)
    }
    // Real keys of Apple's Denver pieces: roads at zoom 10 (212, 389) and 12 (853, 1553).
    const Z10: &str = "000000145000001A80000185";
    const Z12: &str = "000000146000006AA0000611";

    #[test] fn the_request_is_the_one_apple_answered() {
        let hex: String = request([39.735, -104.995, 39.745, -104.985], "en", &[9, 11]).iter().map(|b| format!("{b:02x}")).collect();
        assert_eq!(hex, "0a2429ae47e17a14de43403148e17a14ae3f5ac0398fc2f5285cdf434041d7a3703d0a3f5ac01202656e1809180b");
    }
    #[test] fn a_tile_has_apples_key() {
        let hex = |k: [u8; 12]| k.iter().map(|b| format!("{b:02X}")).collect::<String>();
        assert_eq!(hex(tile_key(20, 10, 212, 389)), Z10);
        assert_eq!(hex(tile_key(20, 12, 853, 1553)), Z12);
    }
    #[test] fn the_answer_lists_the_pieces_and_refuses_odd_names() {
        let answer = |id: &[u8], path: &[u8]| {
            let (mut version, mut piece, mut layer, mut all) = (vec![8, 9, 16, 77], Vec::new(), Vec::new(), Vec::new());
            bytes(&mut piece, 1, id);
            bytes(&mut piece, 2, path);
            piece.extend([24, 5, 32, 4]);
            bytes(&mut layer, 1, &std::mem::take(&mut version));
            bytes(&mut layer, 2, &piece);
            bytes(&mut all, 1, &layer);
            all
        };
        let good = answer(b"6619", b"/api/b/9/77/6619");
        assert_eq!(pieces(&good), Some(vec![Piece { file: "9-77-6619.cpio".into(), path: "/api/b/9/77/6619".into(), size: 5, download: 4 }]));
        assert_eq!(pieces(&good[..good.len() - 1]), None);
        assert_eq!(pieces(&answer(b"../x", b"/api/b/9/77/1")), None);
        assert_eq!(pieces(&answer(b"1", b"@elsewhere/api/")), None);
    }
    #[test] fn tiles_come_back_plain_and_unpacked_also_after_a_restart() {
        let d = folder("tiles");
        let mut s = Store::open(&d).unwrap();
        let packed = [0x62, 0x76, 0x78, 0x2d, 4, 0, 0, 0, 0x74, 0x65, 0x73, 0x74, 0x62, 0x76, 0x78, 0x24];   // "test", the sample of lzfse_rust
        let country = format!("{Z10}5A5A5F404D58");   // the same tile as Mexico sees it
        save(&mut s, "9-1-a.cpio", &cpio(&[(Z10, b"VMP4 one"), (Z12, &packed), (&country, b"other"), ("FFFFFFFF", b"list")])).unwrap();
        for s in [&s, &Store::open(&d).unwrap()] {
            assert_eq!(s.tile(20, 10, 212, 389).as_deref(), Some(&b"VMP4 one"[..]));
            assert_eq!(s.tile(20, 12, 853, 1553).as_deref(), Some(&b"test"[..]));
            assert_eq!(s.tile(20, 10, 212, 390), None);
        }
        fs::remove_dir_all(d).unwrap();
    }
    #[test] fn a_download_cut_short_is_not_kept() {
        let d = folder("cut");
        let mut s = Store::open(&d).unwrap();
        let whole = cpio(&[(Z10, b"VMP4 one")]);
        assert!(save(&mut s, "9-1-a.cpio", &whole[..whole.len() - 8]).is_err() && !s.has("9-1-a.cpio"));
        assert!(s.adopt("../9-1-a.cpio").is_err() && !d.join("9-1-a.cpio.part").exists());
        fs::write(d.join("9-1-b.cpio"), &whole[..60]).unwrap();
        assert!(Store::open(&d).unwrap().tiles.is_empty() && !d.join("9-1-b.cpio").exists());
        fs::remove_dir_all(d).unwrap();
    }
    #[test] fn a_search_piece_is_unpacked_found_and_removed_with_its_area() {
        let d = folder("search");
        let mut s = Store::open(&d).unwrap();
        assert!(s.find("harbor", false, [41.5, -81.69], 5).is_none());
        let key: String = b"index_1_2_3".iter().map(|b| format!("{b:02X}")).collect();
        save(&mut s, "3-1-a.cpio", &cpio(&[(&key, include_bytes!("../testdata/places.marisa"))])).unwrap();
        s.save_area(7, "One", &["3-1-a.cpio"]).unwrap();
        assert!(fs::metadata(d.join("3-1-a.cpio")).unwrap().len() < 200 && s.areas()[0].2 > 4000);
        for s in [&s, &Store::open(&d).unwrap()] {
            assert_eq!(s.find("harbor coffee", false, [41.5, -81.69], 5).unwrap().len(), 1);
            assert_eq!(s.find("zebra", true, [41.5, -81.69], 5).unwrap().len(), 0);
            assert!(s.place(9002).is_some() && s.tiles.is_empty());
        }
        s.remove_area(7).unwrap();
        assert!(s.find("harbor", false, [41.5, -81.69], 5).is_none() && fs::read_dir(&d).unwrap().next().is_none());
        fs::remove_dir_all(d).unwrap();
    }
    #[test] fn a_search_piece_larger_than_64_mb_and_a_packed_one_are_kept() {
        let d = folder("large");
        let mut s = Store::open(&d).unwrap();
        let key: String = b"index_1_2_3".iter().map(|b| format!("{b:02X}")).collect();
        let large: Vec<u8> = (0..LARGEST + 5).map(|i| (i % 251) as u8).collect();
        save(&mut s, "3-1-large.cpio", &cpio(&[(&key, &large)])).unwrap();
        assert!(fs::read(d.join("3-1-large.cpio.index")).unwrap() == large);
        let packed = [0x62, 0x76, 0x78, 0x2d, 4, 0, 0, 0, 0x74, 0x65, 0x73, 0x74, 0x62, 0x76, 0x78, 0x24];
        save(&mut s, "3-1-packed.cpio", &cpio(&[(&key, &packed)])).unwrap();
        assert_eq!(fs::read(d.join("3-1-packed.cpio.index")).unwrap(), b"test");
        s.save_area(1, "One", &["3-1-large.cpio", "3-1-packed.cpio"]).unwrap();
        assert!(s.areas()[0].3);
        assert!(save(&mut s, "3-1-broken.cpio", &cpio(&[(&key, &packed[..9])])).is_err());   // the packed part is cut short, nothing of it stays
        assert!(fs::read_dir(&d).unwrap().flatten().all(|e| !e.file_name().to_string_lossy().contains("broken")));
        fs::remove_dir_all(d).unwrap();
    }
    #[test] fn removing_an_area_keeps_what_another_one_uses() {
        let d = folder("areas");
        let mut s = Store::open(&d).unwrap();
        save(&mut s, "9-1-world.cpio", &cpio(&[(Z10, b"VMP4 world")])).unwrap();
        save(&mut s, "9-1-city.cpio", &cpio(&[(Z12, b"VMP4 city")])).unwrap();
        s.save_area(1, "One\nline", &["9-1-world.cpio", "9-1-city.cpio"]).unwrap();
        s.save_area(2, "Two", &["9-1-world.cpio", "9-1-missing.cpio"]).unwrap();
        let a = s.areas();
        assert_eq!((a[0].0, a[0].1.as_str(), a[0].3), (1, "One line", true));
        assert_eq!((a[1].0, a[1].1.as_str(), a[1].3), (2, "Two", false));
        s.remove_area(1).unwrap();
        assert!(s.tile(20, 10, 212, 389).is_some() && s.tile(20, 12, 853, 1553).is_none() && s.areas().len() == 1);
        s.remove_area(2).unwrap();
        assert!(s.tiles.is_empty() && fs::read_dir(&d).unwrap().next().is_none());
        fs::remove_dir_all(d).unwrap();
    }
}
