//! touch_path: where the fingers are at the moment a picture is drawn. Fed by core.cpp touch(), asked by the render loop.
//!
//! Why (owner 2026-12-25 "Ca we make the touch responsivens bettr"): Android hands over the moves in bundles, one per screen refresh. The app now asks
//! for every move at once (requestUnbufferedDispatch), and the evening out that Android does for bundles is done here, for the moment of the picture.
//! Rules and numbers are Android's (libs/input/InputConsumer.cpp, resampleTouchState): the place 5 ms ago, between the two moves around that moment;
//! without a newer move on in the same direction, for half the time between the last two moves and 8 ms at most.
//! OURS: a finger without a new move for 20 ms rests, and the picture goes to where it really is.
use std::collections::VecDeque;

const BACK: i64 = 5_000_000;
const MIN_STEP: i64 = 2_000_000;
const MAX_STEP: i64 = 20_000_000;
const AHEAD: i64 = 8_000_000;
const FINGERS: usize = 10;

#[derive(Clone, Copy, Debug, PartialEq)]
struct Place { at: i64, x: [f32; FINGERS], y: [f32; FINGERS] }

impl Place {
    /// The place `part` of the way from here to `to` (more than 1 = beyond it).
    fn towards(&self, to: &Place, part: f32, at: i64) -> Place {
        let mut p = Place { at, ..*self };
        for i in 0..FINGERS {
            p.x[i] += (to.x[i] - self.x[i]) * part;
            p.y[i] += (to.y[i] - self.y[i]) * part;
        }
        p
    }
}

#[derive(Default)]
pub struct TouchPath { ids: Vec<i32>, places: VecDeque<Place>, done: bool }

impl TouchPath {
    fn add(&mut self, at: i64, ids: &[i32], xs: &[f32], ys: &[f32]) {
        let n = ids.len().min(FINGERS);
        if self.ids[..] != ids[..n] { self.places.clear(); self.ids = ids[..n].to_vec(); }
        let mut p = Place { at, x: [0.0; FINGERS], y: [0.0; FINGERS] };
        p.x[..n].copy_from_slice(&xs[..n]);
        p.y[..n].copy_from_slice(&ys[..n]);
        if let Some(last) = self.places.back_mut().filter(|l| at <= l.at) { *last = Place { at: last.at, ..p }; } else { self.places.push_back(p); }
        if self.places.len() > 32 { self.places.pop_front(); }
        self.done = false;
    }

    /// The fingers for a picture drawn `now`; None = the same as last time.
    fn at(&mut self, now: i64) -> Option<Place> {
        if self.done { return None; }
        let target = now - BACK;
        while self.places.len() > 2 && self.places[1].at <= target { self.places.pop_front(); }
        let a = *self.places.front()?;
        let Some(&b) = self.places.get(1) else { self.done = true; return Some(a); };
        if target <= a.at { return Some(a); }
        let step = b.at - a.at;
        if target < b.at { return Some(a.towards(&b, (target - a.at) as f32 / step as f32, target)); }
        if now - b.at >= MAX_STEP || !(MIN_STEP..=MAX_STEP).contains(&step) { self.done = true; return Some(b); }
        let ahead = (target - b.at).min(step / 2).min(AHEAD);
        Some(a.towards(&b, 1.0 + ahead as f32 / step as f32, b.at + ahead))
    }

    /// A finger comes or goes: the last real place if no picture had it yet. Starts anew.
    fn end(&mut self) -> Option<Place> {
        let last = self.places.back().copied().filter(|_| !self.done);
        self.places.clear();
        self.done = true;
        last
    }
}

unsafe fn give(path: &TouchPath, p: Option<Place>, ids: *mut i32, xs: *mut f32, ys: *mut f32, at: *mut i64) -> i32 {
    let Some(p) = p else { return 0 };
    let n = path.ids.len();
    std::ptr::copy_nonoverlapping(path.ids.as_ptr(), ids, n);
    std::ptr::copy_nonoverlapping(p.x.as_ptr(), xs, n);
    std::ptr::copy_nonoverlapping(p.y.as_ptr(), ys, n);
    *at = p.at;
    n as i32
}

/// Lives as long as the app.
#[no_mangle]
pub extern "C" fn touch_path_new() -> *mut TouchPath { Box::into_raw(Box::new(TouchPath { done: true, ..Default::default() })) }
/// # Safety
/// `path` from touch_path_new, one caller at a time; `ids`, `xs`, `ys` = `n` numbers each. `at`: nanoseconds of the monotonic clock.
#[no_mangle]
pub unsafe extern "C" fn touch_path_add(path: *mut TouchPath, at: i64, n: i32, ids: *const i32, xs: *const f32, ys: *const f32) {
    if n <= 0 { return; }
    let n = n as usize;
    (*path).add(at, std::slice::from_raw_parts(ids, n), std::slice::from_raw_parts(xs, n), std::slice::from_raw_parts(ys, n));
}
/// How many fingers were written, 0 = nothing new.
/// # Safety
/// As touch_path_add; `ids`, `xs`, `ys` have room for 10 each.
#[no_mangle]
pub unsafe extern "C" fn touch_path_at(path: *mut TouchPath, now: i64, ids: *mut i32, xs: *mut f32, ys: *mut f32, at: *mut i64) -> i32 {
    let p = (*path).at(now);
    give(&*path, p, ids, xs, ys, at)
}
/// # Safety
/// As touch_path_at.
#[no_mangle]
pub unsafe extern "C" fn touch_path_end(path: *mut TouchPath, ids: *mut i32, xs: *mut f32, ys: *mut f32, at: *mut i64) -> i32 {
    let p = (*path).end();
    give(&*path, p, ids, xs, ys, at)
}
/// True = the next picture needs the fingers again, also without a new move.
/// # Safety
/// `path` from touch_path_new.
#[no_mangle]
pub unsafe extern "C" fn touch_path_moving(path: *const TouchPath) -> bool { !(*path).done }

#[cfg(test)]
mod tests {
    use super::*;
    const MS: i64 = 1_000_000;
    fn path(places: &[(i64, f32)]) -> TouchPath {
        let mut p = TouchPath::default();
        for &(ms, x) in places { p.add(ms * MS, &[7], &[x], &[2.0 * x]); }
        p
    }
    fn x(p: &mut TouchPath, ms: i64) -> Option<f32> { p.at(ms * MS).map(|p| { assert_eq!(p.y[0], 2.0 * p.x[0]); p.x[0] }) }

    #[test] fn between_two_moves_it_is_the_place_5_ms_ago() {
        let mut p = path(&[(100, 0.0), (108, 80.0), (116, 160.0)]);
        assert_eq!([x(&mut p, 109), x(&mut p, 113), x(&mut p, 117)], [Some(40.0), Some(80.0), Some(120.0)]);
    }
    #[test] fn an_even_finger_moves_evenly_whatever_the_rhythm_of_touches_and_pictures() {
        let mut p = TouchPath::default();
        let (mut next, mut last) = (0.0f64, None::<f32>);
        for picture in 1..60 {
            let now = picture as f64 * 11.111;
            while next <= now { p.add((next * 1e6) as i64, &[1], &[next as f32], &[0.0]); next += 4.1667; }   // 240 touches a second, 1 px a ms
            let here = p.at((now * 1e6) as i64).unwrap().x[0];
            if let Some(last) = last { if picture > 3 { assert!((here - last - 11.111).abs() < 0.02, "{picture}: {last} {here}"); } }
            last = Some(here);
        }
    }
    #[test] fn without_a_newer_move_it_goes_on_a_little_then_rests_where_the_finger_is() {
        let mut p = path(&[(100, 0.0), (110, 100.0)]);
        assert_eq!(x(&mut p, 118), Some(130.0));   // 3 ms beyond the last move
        assert_eq!(x(&mut p, 125), Some(150.0));   // half of the last 10 ms at most
        assert!(!p.done);
        assert_eq!(x(&mut p, 130), Some(100.0));
        assert_eq!(x(&mut p, 141), None);
        p.add(150 * MS, &[7], &[100.0], &[200.0]);
        assert_eq!(x(&mut p, 152), Some(100.0));
    }
    #[test] fn never_more_than_8_ms_ahead() {
        let mut p = path(&[(100, 0.0), (118, 180.0)]);
        assert_eq!(x(&mut p, 137), Some(260.0));
    }
    #[test] fn a_finger_that_comes_or_goes_starts_anew_and_loses_nothing() {
        let mut p = path(&[(100, 0.0), (110, 100.0)]);
        assert_eq!(p.end().map(|p| (p.at, p.x[0])), Some((110 * MS, 100.0)));
        assert_eq!((p.end(), p.at(200 * MS)), (None, None));
        p.add(210 * MS, &[7, 9], &[1.0, 2.0], &[2.0, 4.0]);
        p.add(218 * MS, &[7], &[5.0], &[10.0]);
        assert_eq!(p.places.len(), 1);
    }
    #[test] fn through_c() {
        unsafe {
            let p = touch_path_new();
            let (mut ids, mut xs, mut ys, mut at) = ([0; 10], [0f32; 10], [0f32; 10], 0);
            assert_eq!((touch_path_at(p, 0, ids.as_mut_ptr(), xs.as_mut_ptr(), ys.as_mut_ptr(), &mut at), touch_path_moving(p)), (0, false));
            touch_path_add(p, 5, 2, [3, 4].as_ptr(), [1.0, 2.0].as_ptr(), [3.0, 4.0].as_ptr());
            assert!(touch_path_moving(p));
            assert_eq!(touch_path_end(p, ids.as_mut_ptr(), xs.as_mut_ptr(), ys.as_mut_ptr(), &mut at), 2);
            assert_eq!((ids[..2].to_vec(), xs[1], ys[0], at), (vec![3, 4], 2.0, 3.0, 5));
            drop(Box::from_raw(p));
        }
    }
}
