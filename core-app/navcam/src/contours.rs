//! contours: reads the height lines of Apple's hiking map (style 90, chapter 164 metres / 161 feet). Used by hiking.cpp.
//!
//! Read from GeoServices, iOS 24B156: geo::codec::_readContourLines 0x1905d6c40 and mgcl::ints::IntDecompressor<unsigned int>::decompress 0x1905eccd4.
//! x and y of the lines / `scale` = tile units, y up. The packings are in packed.rs; a tile that is not readable gives None and shows no height lines.
use crate::packed::{lines, list, Bytes, Lines};

/// One height per line of `shape`, in feet or metres; `look` = which list of attributes of `looks` a line has.
#[derive(Debug, Default)]
pub struct Contours { pub feet: bool, pub scale: u32, pub shape: Lines, pub heights: Vec<u32>, pub bold_every: u32, pub looks: Vec<Vec<(u16, u32)>>, pub look: Vec<u32> }

pub fn read(data: &[u8]) -> Option<Contours> {
    let mut r = Bytes::new(data);
    let mut out = Contours::default();
    r.number()?; r.number()?;   // which packing was used: each list says it again
    out.feet = r.number()? == 0;
    out.scale = u32::try_from(r.number()?).ok().filter(|s| *s > 0)?;
    r.take(8)?;   // step of the heights along the line, not needed: a height line is level
    out.bold_every = r.number()? as u32;
    let length = r.number()?;
    out.shape = lines(r.take(length)?)?;
    let count = out.shape.strips_per_line.len();
    let numbers = |v: Vec<u64>| v.into_iter().map(|v| v as u32).collect::<Vec<_>>();
    out.heights = numbers(list(&mut r, count)?);
    let (looks, total) = (r.number()?, r.number()?);
    if looks > 1 << 16 || total > 1 << 20 { return None; }
    let counts = list(&mut r, looks)?;
    let keys = list(&mut r, total)?;
    let values = numbers(list(&mut r, total)?);
    out.look = numbers(list(&mut r, count)?);
    let mut pairs = keys.into_iter().map(|k| k as u16).zip(values);
    for n in counts { let one: Vec<_> = pairs.by_ref().take(n as usize).collect(); if one.len() != n as usize { return None; } out.looks.push(one); }
    if out.look.iter().any(|l| *l as usize >= out.looks.len()) { return None; }
    Some(out)
}

/// What hiking.cpp needs to know before it makes room for the lists; same field order there.
#[repr(C)]
pub struct ContourHead { pub feet: u32, pub bold_every: u32, pub lines: u32, pub looks: u32, pub attributes: u32, pub strips: u32, pub points: u32 }
/// # Safety
/// `data` holds `size` bytes of chapter 161 or 164. Null = not readable, `head` untouched. Freed with contours_free.
#[no_mangle]
pub unsafe extern "C" fn contours_read(data: *const u8, size: usize, head: *mut ContourHead) -> *mut Contours {
    if data.is_null() || head.is_null() || size == 0 { return std::ptr::null_mut(); }
    let Some(c) = read(std::slice::from_raw_parts(data, size)) else { return std::ptr::null_mut() };
    *head = ContourHead { feet: c.feet as u32, bold_every: c.bold_every, lines: c.heights.len() as u32, looks: c.looks.len() as u32,
        attributes: c.looks.iter().map(|l| l.len() as u32).sum(),
        strips: c.shape.strips.len() as u32, points: c.shape.strips.iter().map(|s| s.len() as u32).sum() };
    Box::into_raw(Box::new(c))
}
/// # Safety
/// From contours_read. `heights` and `look` have room for head.lines, `counts` for head.looks, `keys` and `values` for head.attributes numbers,
/// `strips` (pieces per line) for head.lines, `lengths` (points per piece) for head.strips, `xy` for twice head.points (tile units, y up).
#[no_mangle]
pub unsafe extern "C" fn contours_lists(c: *const Contours, heights: *mut u32, look: *mut u32, counts: *mut u32, keys: *mut u32, values: *mut u32,
                                        strips: *mut u32, lengths: *mut u32, xy: *mut f32) {
    let c = &*c;
    for (i, n) in c.shape.strips_per_line.iter().enumerate() { *strips.add(i) = *n as u32; }
    for (i, s) in c.shape.strips.iter().enumerate() { *lengths.add(i) = s.len() as u32; }
    for (i, v) in c.shape.strips.iter().flatten().flat_map(|p| [p[0], p[1]]).enumerate() { *xy.add(i) = v as f32 / c.scale as f32; }
    for (i, (h, l)) in c.heights.iter().zip(&c.look).enumerate() { *heights.add(i) = *h; *look.add(i) = *l; }
    let mut n = 0;
    for (i, l) in c.looks.iter().enumerate() { *counts.add(i) = l.len() as u32; for (k, v) in l { *keys.add(n) = *k as u32; *values.add(n) = *v; n += 1; } }
}
/// # Safety
/// From contours_read, once.
#[no_mangle]
pub unsafe extern "C" fn contours_free(c: *mut Contours) { if !c.is_null() { drop(Box::from_raw(c)); } }

