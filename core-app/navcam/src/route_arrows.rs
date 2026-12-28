//! route_arrows: the arrows iOS Maps draws on the blue line at every turn of a trip. Called every picture through
//! app/src/main/cpp/route_drape.cpp with the route line as it lies on the screen; answers with ready triangles.
//!
//! Read from VectorKit 24B156. Which arrows and how long: -[VKRouteLine generateArrowsForManeuverDisplayMode:...] 0x1b723c238: from 10 points
//! before the turn starts to 10 points after it ends, then the head; the first and the last step have none; where two overlap the one of the
//! step being driven wins, else the earlier one; a head that would lie on a bend of more than 30 degrees moves past it. When: 0x1b6b8fb7c with
//! route style settings 262 and 263 (13 and 6): all from zoom 13, only the next ones from zoom 6. Shape: 0x1b6ea4958 with the picture
//! routeLineArrow.png (rows 0..49 head, 49 stem, 49..64 round end). Size: RouteLineArrowLayer::layout 0x1b6ea83dc.
//! OURS: measured on the screen, as our route line is, not on the ground; between zoom 6 and 13 the arrow after the next one always shows
//! (Apple: only when both are in one section of its line).

const HEAD: f64 = 1.1875;         // length of the head past the turn's end, in half widths
const TAIL: f64 = 0.125;          // how far the round end counts when arrows are checked against each other
const STEM: f32 = 49.0 / 64.0;    // the row of the picture the stem repeats
const BEND: f64 = -0.866_025_404;

type P = [f64; 2];
fn sub(a: P, b: P) -> P { [a[0] - b[0], a[1] - b[1]] }
fn len(a: P) -> f64 { a[0].hypot(a[1]) }
fn dot(a: P, b: P) -> f64 { a[0] * b[0] + a[1] * b[1] }
fn unit(a: P) -> P { let l = len(a); if l > 0.0 { [a[0] / l, a[1] / l] } else { [1.0, 0.0] } }
fn turned(a: P, by: f64) -> P { let (s, c) = by.sin_cos(); [a[0] * c - a[1] * s, a[0] * s + a[1] * c] }

/// A corner: x, y in pixels; u, v in the picture; 1 for the arrow of the step being driven.
pub type Corner = [f32; 5];

/// A piece of the route on the screen without gaps: points, pixels from its start, metres from the route's start.
struct Piece { at: Vec<P>, run: Vec<f64>, metres: Vec<f64> }

fn pieces(xy: &[f32], along: &[f32]) -> Vec<Piece> {
    let mut out = Vec::new();
    let mut p = Piece { at: vec![], run: vec![], metres: vec![] };
    for (q, m) in xy.chunks_exact(2).zip(along) {
        if !(q[0].is_finite() && q[1].is_finite() && m.is_finite()) {
            if p.at.len() > 1 { out.push(p); }
            p = Piece { at: vec![], run: vec![], metres: vec![] };
            continue;
        }
        let at = [q[0] as f64, q[1] as f64];
        let step = p.at.last().map_or(0.0, |l| len(sub(at, *l)));
        if step < 1e-3 && !p.at.is_empty() { continue; }
        p.run.push(p.run.last().map_or(0.0, |r| r + step)); p.at.push(at); p.metres.push(*m as f64);
    }
    if p.at.len() > 1 { out.push(p); }
    out
}

impl Piece {
    /// Pixels from the start of the piece at that metre of the route; None outside of it.
    fn at_metre(&self, m: f64) -> Option<f64> {
        let n = self.metres.len();
        if m < self.metres[0] || m > self.metres[n - 1] { return None; }
        let i = self.metres.partition_point(|x| *x <= m).clamp(1, n - 1);
        let d = self.metres[i] - self.metres[i - 1];
        Some(self.run[i - 1] + (self.run[i] - self.run[i - 1]) * if d > 0.0 { (m - self.metres[i - 1]) / d } else { 0.0 })
    }
    fn total(&self) -> f64 { self.run[self.run.len() - 1] }
    /// Number of the point before that place.
    fn before(&self, r: f64) -> usize { self.run.partition_point(|x| *x <= r).clamp(1, self.run.len() - 1) - 1 }
    fn point(&self, r: f64) -> P {
        let i = self.before(r);
        let t = (r - self.run[i]) / (self.run[i + 1] - self.run[i]);
        [self.at[i][0] + (self.at[i + 1][0] - self.at[i][0]) * t, self.at[i][1] + (self.at[i + 1][1] - self.at[i][1]) * t]
    }
    fn cut(&self, a: f64, b: f64) -> Vec<P> {
        let mut out = vec![self.point(a)];
        for (p, r) in self.at.iter().zip(&self.run) { if *r > a + 0.01 && *r < b - 0.01 { out.push(*p); } }
        out.push(self.point(b));
        out
    }
}

/// The band of one arrow: pairs of corners across the line, h = half its width.
fn band(line: &[P], h: f64, mark: f32) -> Vec<Corner> {
    let mut pairs: Vec<[Corner; 2]> = Vec::new();
    let mut put = |at: P, right: P, left: P, v: f32| pairs.push([
        [(at[0] + right[0] * h) as f32, (at[1] + right[1] * h) as f32, 1.0, v, mark], [(at[0] + left[0] * h) as f32, (at[1] + left[1] * h) as f32, 0.0, v, mark]]);
    let across = |t: P| ([-t[1], t[0]], [t[1], -t[0]]);
    let n = line.len();
    let mut t = unit(sub(line[1], line[0]));
    let (r, l) = across(t);
    let back = [line[0][0] - t[0] * 0.9375 * h, line[0][1] - t[1] * 0.9375 * h];
    put(back, r, l, 1.0);
    put(line[0], r, l, STEM);
    for i in 1..n - 1 {
        let next = unit(sub(line[i + 1], line[i]));
        let by = (t[0] * next[1] - t[1] * next[0]).atan2(dot(t, next));
        let middle = unit([t[0] + next[0], t[1] + next[1]]);
        let (r, l) = if len([t[0] + next[0], t[1] + next[1]]) > 1e-6 { across(middle) } else { across(next) };
        let longer = 1.0 / (1.0 - dot(r, next).powi(2)).max(0.1).sqrt();
        let steps = (by.abs() * 5.729_577_5) as usize;
        if steps < 2 { put(line[i], [r[0] * longer, r[1] * longer], [l[0] * longer, l[1] * longer], STEM); }
        else {   // a round outer side; the inner side stays in the corner while the bend is under a right angle
            for k in 0..steps {
                let a = (k as f64 / (steps - 1) as f64 - 0.5) * by;
                let (mut rr, mut ll) = (turned(r, a), turned(l, a));
                if by.abs() < std::f64::consts::FRAC_PI_2 { if by > 0.0 { rr = [r[0] * longer, r[1] * longer]; } else { ll = [l[0] * longer, l[1] * longer]; } }
                put(line[i], rr, ll, STEM);
            }
        }
        t = next;
    }
    let (r, l) = across(t);
    let end = line[n - 1];
    put(end, r, l, STEM);
    put([end[0] + t[0] * 1.53125 * h, end[1] + t[1] * 1.53125 * h], r, l, 0.0);
    pairs.windows(2).flat_map(|w| [w[0][0], w[0][1], w[1][0], w[1][0], w[0][1], w[1][1]]).collect()
}

/// `spans`: metres from the route's start where the turn of every step starts and ends. `width`: the blue line in pixels, `point`: pixels per point.
pub fn arrows(xy: &[f32], along: &[f32], spans: &[[f64; 2]], current: usize, all: bool, width: f64, point: f64) -> Vec<Corner> {
    struct Arrow { step: usize, piece: usize, from: f64, to: f64, half: f64, shown: bool }
    let pieces = pieces(xy, along);
    let mut found: Vec<Arrow> = Vec::new();
    for (step, s) in spans.iter().enumerate() {
        if step == 0 || step + 1 == spans.len() || !(s[0] <= s[1]) { continue; }
        let Some((piece, end)) = pieces.iter().enumerate().find_map(|(i, p)| p.at_metre(s[1]).map(|r| (i, r))) else { continue };
        let p = &pieces[piece];
        let from = (p.at_metre(s[0]).unwrap_or(0.0).min(end) - 10.0 * point).max(0.0);
        let mut to = end + 10.0 * point;
        let half = width * if step == current { 0.6 } else { 0.475 };
        let head = HEAD * half;
        if to + head > p.total() { continue; }   // the head is off the screen
        let (tip, i) = (p.before(to + head), p.before(to));
        if tip != i && tip > 0 && tip + 1 < p.at.len() {
            let (a, b) = (sub(p.at[tip - 1], p.at[tip]), sub(p.at[tip + 1], p.at[tip]));
            if dot(a, b) / (len(a) * len(b)) > BEND {
                let past = p.run[tip + 1];
                to = if p.total() - past < head + width { past } else { past + width * 0.5 };
                if to + head > p.total() { continue; }
            }
        }
        if to - from < 0.5 { continue; }
        found.push(Arrow { step, piece, from, to, half, shown: true });
    }
    let mut last: Option<usize> = None;
    for i in 0..found.len() {
        if let Some(j) = last {
            let (a, b) = (&found[j], &found[i]);
            if a.piece == b.piece && b.from - TAIL * b.half <= a.to + HEAD * a.half {
                if b.step == current { found[j].shown = false; } else { found[i].shown = false; continue; }
            }
        }
        last = Some(i);
    }
    found.iter().filter(|a| a.shown && (all || a.step == current || a.step == current + 1))
        .flat_map(|a| band(&pieces[a.piece].cut(a.from, a.to), a.half, (a.step == current) as u8 as f32)).collect()
}

unsafe fn list<'a, T>(p: *const T, n: usize) -> &'a [T] { if p.is_null() || n == 0 { &[] } else { std::slice::from_raw_parts(p, n) } }

/// The triangles of the arrows, 5 numbers per corner (Corner); `count` = corners. Free with route_arrows_free.
/// # Safety
/// `xy` holds 2 * points numbers, `along` points, `spans` 2 * steps; `count` points to one number.
#[no_mangle]
pub unsafe extern "C" fn route_arrows(xy: *const f32, along: *const f32, points: usize, spans: *const f64, steps: usize, current: usize, all: bool,
                                      width: f64, point: f64, count: *mut usize) -> *mut Corner {
    let out = arrows(list(xy, 2 * points), list(along, points), list(spans as *const [f64; 2], steps), current, all, width, point).into_boxed_slice();
    *count = out.len();
    if out.is_empty() { std::ptr::null_mut() } else { Box::into_raw(out) as *mut Corner }
}
/// # Safety
/// `p` and `count` are from route_arrows, once.
#[no_mangle]
pub unsafe extern "C" fn route_arrows_free(p: *mut Corner, count: usize) {
    if !p.is_null() { drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(p, count))); }
}

#[cfg(test)]
mod tests {
    use super::*;
    // 400 px east, then 400 px south; one metre per pixel
    const XY: [f32; 6] = [0.0, 0.0, 400.0, 0.0, 400.0, 400.0];
    const ALONG: [f32; 3] = [0.0, 400.0, 800.0];
    fn reach(c: &[Corner], k: usize) -> (f32, f32) { c.iter().fold((f32::MAX, f32::MIN), |r, p| (r.0.min(p[k]), r.1.max(p[k]))) }

    #[test] fn an_arrow_goes_round_the_turn_and_ends_with_its_head() {
        let c = arrows(&XY, &ALONG, &[[0.0, 0.0], [395.0, 400.0], [800.0, 800.0]], 0, true, 20.0, 2.0);
        assert!(c.len() > 24 && c.len() % 3 == 0);
        // from 20 px before metre 395, with the round end; to 20 px after the corner, with the picture's rows of the head
        assert!((reach(&c, 0).0 - (375.0 - 0.9375 * 9.5)).abs() < 0.01, "{:?}", reach(&c, 0));
        assert!((reach(&c, 1).1 - (20.0 + 1.53125 * 9.5)).abs() < 0.01, "{:?}", reach(&c, 1));
        assert!((reach(&c, 0).1 - 409.5).abs() < 0.01);   // no wider than the band on the outside of the bend
        assert_eq!((reach(&c, 2), reach(&c, 3), reach(&c, 4)), ((0.0, 1.0), (0.0, 1.0), (0.0, 0.0)));
    }
    #[test] fn first_and_last_step_have_none_and_far_out_only_the_next_two() {
        let spans = [[0.0, 0.0], [100.0, 100.0], [200.0, 200.0], [300.0, 300.0], [600.0, 600.0], [800.0, 800.0]];
        let steps = |all, current| { let c = arrows(&XY, &ALONG, &spans, current, all, 8.0, 1.0); (c.iter().filter(|p| p[3] == 0.0).count() / 3, c.iter().any(|p| p[4] == 1.0)) };
        assert_eq!((steps(true, 1), steps(false, 1), steps(false, 4)), ((4, true), (2, true), (1, true)));
    }
    #[test] fn of_two_that_overlap_the_one_being_driven_stays() {
        let spans = [[0.0, 0.0], [100.0, 100.0], [110.0, 110.0], [800.0, 800.0]];
        for (current, bigger) in [(0, 0.0), (1, 1.0), (2, 1.0)] {
            let c = arrows(&XY, &ALONG, &spans, current, true, 8.0, 1.0);
            assert_eq!((c.iter().filter(|p| p[3] == 0.0).count(), c[0][4]), (3, bigger), "{current}");
        }
    }
    #[test] fn a_head_does_not_lie_on_a_bend() {
        let (xy, along) = ([0.0, 0.0, 400.0, 0.0, 400.0, 100.0, 400.0, 400.0], [0.0, 400.0, 500.0, 800.0]);
        let c = arrows(&xy, &along, &[[0.0, 0.0], [380.0, 385.0], [800.0, 800.0]], 0, true, 20.0, 1.0);
        assert!(reach(&c, 1).1 > 100.0, "{:?}", reach(&c, 1));   // moved to the point after the bend
    }
    #[test] fn gaps_and_ends_of_the_picture_are_left_out() {
        let xy = [0.0, 0.0, 100.0, 0.0, f32::NAN, f32::NAN, 300.0, 0.0, 400.0, 0.0];
        let along = [0.0, 100.0, f32::NAN, 300.0, 400.0];
        let at = |m: f64| arrows(&xy, &along, &[[0.0, 0.0], [m, m], [900.0, 900.0]], 0, true, 8.0, 1.0).len();
        assert!(at(50.0) > 0 && at(350.0) > 0);
        assert_eq!((at(95.0), at(200.0), at(500.0)), (0, 0, 0));
        assert!(arrows(&[], &[], &[], 0, true, 8.0, 1.0).is_empty());
    }
}
