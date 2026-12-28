//! house_numbers: the numbers on the buildings (owner 2026-12-25 "house numbers"). Apple's map tiles have none outside Japan, so Apple's own
//! address lookup is asked for the middle of every building of a tile: one request for up to ASK buildings (live 2026-12-25: 400 addresses =
//! 12.6 kB, 0.24 s; New York, London, Paris and Tokyo answer). Called through app/src/main/cpp/house_numbers.cpp on its own thread.
//!
//! Request and answer are those of AppleSearch.kt (dispatcher.arpc, PDPlaceRequest) with requestType 4 REVERSE_GEOCODING and
//! reverseGeocodingParameters 4 { locations 1 { lat 1, lng 2 } }. An answer is legacyPlaceResults 4 { components 4 { values 8 { placeInfo 2 {
//! center 1 { lat 1, lng 2 } } | address 5 { localizedAddress 1 { address 3 { structuredAddress 15 { thoroughfare 10, subThoroughfare 11 } } } } } } },
//! one per place asked, in that order.
//!
//! OURS: Apple answers a building without an address with the nearest one. An address belongs to the building whose middle is closest to
//! Apple's own point for it, and to none that is more than REACH metres away, so no number stands twice.
use std::collections::HashMap;

const REACH: f64 = 45.0;       // metres
const LONGEST: usize = 10;     // letters: "120-14A"; longer ones are names, not numbers

struct Out(Vec<u8>);
impl Out {
    fn raw(&mut self, mut v: u64) { while v > 127 { self.0.push(v as u8 & 127 | 128); v >>= 7; } self.0.push(v as u8); }
    fn varint(&mut self, n: u64, v: u64) { self.raw(n << 3); self.raw(v); }
    fn double(&mut self, n: u64, v: f64) { self.raw(n << 3 | 1); self.0.extend(v.to_le_bytes()); }
    fn bytes(&mut self, n: u64, b: &[u8]) { self.raw(n << 3 | 2); self.raw(b.len() as u64); self.0.extend(b); }
}

/// One message: its fields in order. None = not readable.
enum Value<'a> { Double(f64), Bytes(&'a [u8]), Other }
fn fields(mut d: &[u8]) -> Option<Vec<(u64, Value<'_>)>> {
    fn varint(d: &mut &[u8]) -> Option<u64> {
        let mut v = 0u64;
        for shift in (0..64).step_by(7) { let (b, rest) = d.split_first()?; *d = rest; v |= ((b & 127) as u64) << shift; if *b < 128 { return Some(v); } }
        None
    }
    let mut out = Vec::new();
    while !d.is_empty() {
        let tag = varint(&mut d)?;
        let value = match tag & 7 {
            0 => { varint(&mut d)?; Value::Other }
            1 => { let v = f64::from_le_bytes(d.get(..8)?.try_into().ok()?); d = &d[8..]; Value::Double(v) }
            2 => { let n = usize::try_from(varint(&mut d)?).ok()?; let v = d.get(..n)?; d = &d[n..]; Value::Bytes(v) }
            5 => { d = d.get(4..)?; Value::Other }
            _ => return None,
        };
        out.push((tag >> 3, value));
    }
    Some(out)
}
/// The messages (or texts) in field n.
fn all(d: &[u8], n: u64) -> Option<Vec<&[u8]>> { Some(fields(d)?.into_iter().filter_map(|(k, v)| match v { Value::Bytes(b) if k == n => Some(b), _ => None }).collect()) }
/// The first message at the end of a path of field numbers.
fn dig<'a>(d: &'a [u8], path: &[u64]) -> Option<&'a [u8]> { path.iter().try_fold(d, |d, n| all(d, *n)?.into_iter().next()) }

fn metres(a: [f64; 2], b: [f64; 2]) -> f64 {
    let north = (a[0] - b[0]) * 111_195.0;
    let east = ((a[1] - b[1] + 540.0).rem_euclid(360.0) - 180.0) * 111_195.0 * a[0].to_radians().cos();
    north.hypot(east)
}

#[derive(Default)]
pub struct Numbers {
    places: Vec<[f64; 2]>,                              // latitude, longitude
    body: Vec<u8>,
    best: HashMap<(String, String), (f64, u32)>,        // number, street -> how far, which building
    list: Vec<u32>, lengths: Vec<u32>, text: Vec<u8>,
}

impl Numbers {
    fn ask(&mut self, first: usize, count: usize) {
        let mut at = Out(Vec::new());
        for p in self.places.iter().skip(first).take(count) {
            let mut place = Out(Vec::new());
            place.double(1, p[0]); place.double(2, p[1]);
            at.bytes(1, &place.0);
        }
        let mut parameters = Out(Vec::new());
        parameters.bytes(4, &at.0);
        let mut q = Out(Vec::new());
        q.bytes(3, b"en-US");
        for component in [2, 5] { let mut c = Out(Vec::new()); c.varint(1, component); c.varint(3, 1); q.bytes(5, &c.0); }   // PLACE_INFO, ADDRESS
        q.varint(7, 4); q.bytes(8, &parameters.0); q.bytes(9, b"US");
        self.body = vec![0, 1];
        for s in ["en-US_US", "com.apple.Maps", "26.1.23B85"] { self.body.extend((s.len() as u16).to_be_bytes()); self.body.extend(s.as_bytes()); }
        self.body.extend(60u32.to_be_bytes()); self.body.extend((q.0.len() as u32).to_be_bytes()); self.body.extend(q.0);
    }

    /// The answer to ask(first, count). None = not readable, or not one answer per place.
    fn answer(&mut self, first: usize, count: usize, reply: &[u8]) -> Option<usize> {
        let size = u32::from_be_bytes(reply.get(6..10)?.try_into().ok()?) as usize;
        let answers = all(reply.get(10..10usize.checked_add(size)?)?, 4)?;
        if answers.len() != count { return None; }
        let mut found = 0;
        for (i, a) in answers.iter().enumerate() {
            let (mut own, mut number, mut street) = (None, String::new(), String::new());
            for part in all(a, 4)? { for value in all(part, 8)? {
                if let Some(c) = dig(value, &[2, 1]) {
                    let mut p = [f64::NAN; 2];
                    for (n, v) in fields(c)? { if let (1 | 2, Value::Double(v)) = (n, v) { p[n as usize - 1] = v; } }
                    if p[0].is_finite() && p[1].is_finite() { own = Some(p); }
                }
                if let Some(s) = dig(value, &[5, 1, 3, 15]) {
                    let text = |n| dig(s, &[n]).and_then(|b| std::str::from_utf8(b).ok()).unwrap_or("").trim().to_string();
                    (street, number) = (text(10), text(11));
                }
            } }
            let Some(own) = own else { continue };
            if number.is_empty() || number.chars().count() > LONGEST || !number.chars().any(|c| c.is_ascii_digit()) { continue; }
            let index = first + i;
            let far = metres(*self.places.get(index)?, own);
            if far > REACH { continue; }
            found += 1;
            let best = self.best.entry((number, street)).or_insert((far, index as u32));
            if far < best.0 { *best = (far, index as u32); }
        }
        Some(found)
    }

    fn finish(&mut self) {
        let mut list: Vec<(u32, f64, &str)> = self.best.iter().map(|((n, _), (far, i))| (*i, *far, n.as_str())).collect();
        list.sort_by(|a, b| a.0.cmp(&b.0).then(a.1.total_cmp(&b.1)).then(a.2.cmp(b.2)));
        list.dedup_by_key(|x| x.0);   // two addresses in one building: the closer one
        self.list.clear(); self.lengths.clear(); self.text.clear();
        for (i, _, n) in list { self.list.push(i); self.lengths.push(n.len() as u32); self.text.extend(n.as_bytes()); }
    }
}

/// # Safety
/// `places` = count pairs of latitude and longitude in degrees.
#[no_mangle]
pub unsafe extern "C" fn numbers_new(places: *const [f64; 2], count: usize) -> *mut Numbers {
    Box::into_raw(Box::new(Numbers { places: if count == 0 { Vec::new() } else { std::slice::from_raw_parts(places, count).to_vec() }, ..Default::default() }))
}
/// The request body for the buildings first .. first + count - 1; valid until the next call.
/// # Safety
/// `n` from numbers_new.
#[no_mangle]
pub unsafe extern "C" fn numbers_ask(n: *mut Numbers, first: usize, count: usize, bytes: *mut usize) -> *const u8 { let n = &mut *n; n.ask(first, count); *bytes = n.body.len(); n.body.as_ptr() }
/// How many addresses the answer had, -1 = not readable.
/// # Safety
/// `n` from numbers_new, `reply` = bytes readable bytes.
#[no_mangle]
pub unsafe extern "C" fn numbers_answer(n: *mut Numbers, first: usize, count: usize, reply: *const u8, bytes: usize) -> i64 {
    if bytes == 0 { return -1; }
    (*n).answer(first, count, std::slice::from_raw_parts(reply, bytes)).map_or(-1, |c| c as i64)
}
/// The numbers found: building, length of its text; the texts one after another. Valid until the next call.
/// # Safety
/// `n` from numbers_new.
#[no_mangle]
pub unsafe extern "C" fn numbers_list(n: *mut Numbers, buildings: *mut *const u32, lengths: *mut *const u32, text: *mut *const u8) -> usize {
    let n = &mut *n;
    n.finish();
    *buildings = n.list.as_ptr(); *lengths = n.lengths.as_ptr(); *text = n.text.as_ptr();
    n.list.len()
}
/// # Safety
/// `n` from numbers_new, not used afterwards.
#[no_mangle]
pub unsafe extern "C" fn numbers_free(n: *mut Numbers) { if !n.is_null() { drop(Box::from_raw(n)); } }

#[cfg(test)]
mod tests {
    use super::*;
    fn message(parts: &[(u64, &[u8])]) -> Vec<u8> { let mut o = Out(Vec::new()); for (n, b) in parts { o.bytes(*n, b); } o.0 }
    fn reply(answers: &[(&str, &str, f64, f64)]) -> Vec<u8> {
        let mut all = Vec::new();
        for (number, street, lat, lon) in answers {
            let mut p = Out(Vec::new()); p.double(1, *lat); p.double(2, *lon);
            let info = message(&[(8, &message(&[(2, &message(&[(1, &p.0)]))]))]);
            let s = message(&[(10, street.as_bytes()), (11, number.as_bytes())]);
            let address = message(&[(8, &message(&[(5, &message(&[(1, &message(&[(3, &message(&[(15, &s)]))]))]))]))]);
            all.extend(message(&[(4, &message(&[(4, &info), (4, &address)]))]));
        }
        let mut r = vec![0, 1, 0, 0, 0, 60];
        r.extend((all.len() as u32).to_be_bytes()); r.extend(all); r
    }
    fn list(n: &mut Numbers) -> Vec<(u32, String)> {
        n.finish();
        let mut at = 0;
        n.list.iter().zip(&n.lengths).map(|(i, l)| { let t = String::from_utf8(n.text[at..at + *l as usize].to_vec()).unwrap(); at += *l as usize; (*i, t) }).collect()
    }

    #[test]
    fn a_number_stands_once_on_the_closest_building() {
        let mut n = Numbers { places: vec![[40.75, -73.98], [40.7501, -73.98], [40.7502, -73.98], [40.76, -73.98]], ..Default::default() };
        n.ask(0, 4);
        assert_eq!(&n.body[..12], b"\0\x01\0\x08en-US_US");
        let r = reply(&[("20", "W 36th St", 40.75009, -73.98), ("20", "W 36th St", 40.75009, -73.98), ("Suite", "W 36th St", 40.7502, -73.98), ("9", "Far Rd", 40.75, -73.98)]);
        assert_eq!(n.answer(0, 4, &r), Some(2));   // no digits in one, more than a kilometre away in the other
        assert_eq!(list(&mut n), [(1, "20".to_string())]);
    }

    #[test]
    fn the_same_number_in_two_streets_stays_twice() {
        let mut n = Numbers { places: vec![[40.75, -73.98], [40.7501, -73.98]], ..Default::default() };
        assert_eq!(n.answer(0, 1, &reply(&[("20", "W 36th St", 40.75, -73.98)])), Some(1));
        assert_eq!(n.answer(1, 1, &reply(&[("20", "W 37th St", 40.7501, -73.98)])), Some(1));
        assert_eq!(list(&mut n), [(0, "20".to_string()), (1, "20".to_string())]);
    }

    #[test]
    fn a_broken_answer_is_refused() {
        let mut n = Numbers { places: vec![[40.75, -73.98]], ..Default::default() };
        let whole = reply(&[("20", "W 36th St", 40.75, -73.98)]);
        for cut in 0..whole.len() { assert_eq!(n.answer(0, 1, &whole[..cut]), None); }
        for i in 10..whole.len() { let mut bad = whole.clone(); bad[i] ^= 0x55; let _ = n.answer(0, 1, &bad); }   // no panic
        assert_eq!(n.answer(0, 2, &whole), None);
    }
}
