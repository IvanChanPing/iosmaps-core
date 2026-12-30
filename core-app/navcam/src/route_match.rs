//! route_match: where on the route is someone on foot or on a bike? (owner 2026-12-24: GO for walking and cycling). Driving keeps
//! nav_engine.cpp's matcher. One instance per route, called from the trip thread (nav_matcher.cpp). Pure maths, no I/O.
//!
//! Read from Apple's code (GeoServices, iOS 24B156):
//!  on foot: GEOWalkingRouteMatcher. Every piece of the route gets a weighted score: distance 0x190e7d83c, how far one can have come since
//!    the last good match 0x190e7da0c, direction 0x190e7de44, just past a turn 0x190e7e000, near a U-turn 0x190e7e2cc, first time on
//!    the route 0x190e7e43c, sum 0x190e7e60c. If the best one is not good enough, the last 60 positions decide between the stretches that
//!    are near (0x190e7fb0c, 0x190e806cc): someone who has walked along a stretch for a while is on it.
//!  bike: GEOCyclingRouteMatcher 0x191b707fc: distance against the largest allowed one (0x191b70c8c) plus 0.3 for the direction; course
//!    filter MNCyclingTurnByTurnLocationTracker 0x1ce002b08.
//!  both: a new step counts only after several positions and some metres past its start (0x190e80140: 5 / 12 m, 0x191b70a68: 3 / 8 m).
//! OURS: Apple also matches to nearby roads and knows each road's width. We have neither for the route, so roads are left out and every
//! road has Apple's width for "unknown" (0x190635848). A missing speed or accuracy counts as 0 when working out how far one can have come.

const EARTH: f64 = 6367000.0;       // Apple's radius in these functions
const ROAD: f64 = 11.1;             // road width when unknown
const NEVER: (f64, f64) = (-10000.0, 10000.0);
const NONE: (f64, f64) = (0.0, 0.0);
const RECENT: usize = 60;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Fix { pub lat: f64, pub lng: f64, pub accuracy: f64, pub course: f64, pub course_accuracy: f64, pub speed: f64, pub time_s: f64 }
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Match { pub along: f64, pub lat: f64, pub lng: f64, pub distance: f64, pub score: f64, pub segment: i32, pub step: i32, pub good: i32 }
#[repr(C)]
#[derive(Clone, Copy)]
pub struct MatchStep { pub end_index: i32, pub maneuver: i32 }

#[derive(Clone, Copy, PartialEq)]
pub enum Mode { Walk, Cycle }
#[derive(Clone, Copy)]
struct Candidate { m: Match, info: [(f64, f64); 6] }   // info: score and weight of distance, travelled, course, step start, U-turn, first time
#[derive(Clone, Copy)]
struct Range(f64, f64);
impl Range { fn holds(&self, a: f64) -> bool { self.0 <= a && a <= self.1 } }
const EMPTY: Range = Range(f64::INFINITY, f64::NEG_INFINITY);

pub struct RouteMatch {
    mode: Mode, line: Vec<[f64; 2]>, cum: Vec<f64>, steps: Vec<MatchStep>,
    previous: Option<Match>, last_good: Option<(f64, f64)>, been_on_route: bool, step_changes: u32,
    expected: Range, wider: Range, widest: Range, expected_at: Option<f64>, u_turn: Option<usize>,
    recent: Vec<([f64; 2], bool)>, closest: Option<f64>,
    known_course: f64, valid_courses: f64,
}

fn distance(a: [f64; 2], b: [f64; 2]) -> f64 {
    let (dla, dlo) = ((b[0] - a[0]).to_radians() / 2.0, (b[1] - a[1]).to_radians() / 2.0);
    let h = dla.sin().powi(2) + dlo.sin().powi(2) * a[0].to_radians().cos() * b[0].to_radians().cos();
    2.0 * EARTH * h.sqrt().atan2((1.0 - h).sqrt())
}
fn course(a: [f64; 2], b: [f64; 2]) -> f64 {
    let (p, q, dl) = (a[0].to_radians(), b[0].to_radians(), (b[1] - a[1]).to_radians());
    (dl.sin() * q.cos()).atan2(p.cos() * q.sin() - p.sin() * q.cos() * dl.cos()).to_degrees().rem_euclid(360.0)
}
fn turn(a: f64, b: f64) -> f64 { ((a - b + 180.0).rem_euclid(360.0) - 180.0).abs() }
fn sum(infos: &[(f64, f64)]) -> f64 {
    let (s, w) = infos.iter().fold((0.0, 0.0), |(s, w), i| (s + i.0 * i.1, w + i.1));
    if w.abs() < 1e-8 { -1.0 } else { (s / w).clamp(-1.0, 1.0) }
}

impl RouteMatch {
    pub fn new(mode: Mode, line: &[[f64; 2]], steps: &[MatchStep]) -> Self {
        let mut cum = vec![0.0; line.len()];
        for i in 1..line.len() { cum[i] = cum[i - 1] + distance(line[i - 1], line[i]); }
        RouteMatch { mode, line: line.to_vec(), cum, steps: steps.to_vec(), previous: None, last_good: None, been_on_route: false, step_changes: 0,
            expected: EMPTY, wider: EMPTY, widest: EMPTY, expected_at: None, u_turn: None, recent: Vec::new(), closest: None,
            known_course: -1.0, valid_courses: 0.0 }
    }
    /// This route was asked for from where the person is (a reroute): it begins at them (GEONavigationMapMatcher 0x19153de20).
    pub fn starts_here(&mut self) { self.previous = Some(Match { good: 1, ..Default::default() }); }

    fn total(&self) -> f64 { self.cum.last().copied().unwrap_or(0.0) }
    fn clip(&self, a: f64) -> f64 { a.clamp(0.0, self.total()) }
    fn vertex(&self, step: usize) -> usize { self.steps.get(step).map_or(0, |s| (s.end_index.max(0) as usize).min(self.line.len().saturating_sub(1))) }
    fn step_start(&self, step: usize) -> f64 { if step == 0 { 0.0 } else { self.cum[self.vertex(step - 1)] } }
    fn step_end(&self, step: usize) -> f64 { self.cum[self.vertex(step)] }
    fn step_of(&self, inside: impl Fn(usize) -> bool) -> usize { (0..self.steps.len()).find(|&s| inside(s)).unwrap_or(self.steps.len().saturating_sub(1)) }
    /// Nearest point of piece i: distance and metres along the route.
    fn nearest(&self, at: [f64; 2], i: usize) -> (f64, f64, [f64; 2]) {
        let (a, b, k) = (self.line[i], self.line[i + 1], at[0].to_radians().cos());
        let (dx, dy) = ((b[1] - a[1]) * k, b[0] - a[0]);
        let l = dx * dx + dy * dy;
        let t = if l <= 0.0 { 0.0 } else { (((at[1] - a[1]) * k * dx + (at[0] - a[0]) * dy) / l).clamp(0.0, 1.0) };
        let p = [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t];
        (distance(at, p), self.cum[i] + (self.cum[i + 1] - self.cum[i]) * t, p)
    }

    pub fn update(&mut self, fix: &Fix) -> Option<Match> {
        if self.line.len() < 2 || self.steps.is_empty() { return None; }
        let mut fix = *fix;
        if self.mode == Mode::Cycle { fix.course = self.bike_course(&fix); }
        let mut found = self.run(&fix);
        if found.is_none() {   // more than 1000 m from everything near the last match: look at the whole route once
            let mut fresh = RouteMatch::new(self.mode, &self.line, &self.steps);
            found = match self.mode { Mode::Walk => fresh.run(&fix), Mode::Cycle => fresh.anywhere([fix.lat, fix.lng]) };
        }
        self.previous = found;
        found
    }
    fn anywhere(&self, at: [f64; 2]) -> Option<Match> {
        (0..self.line.len() - 1).map(|i| (i, self.nearest(at, i))).min_by(|a, b| a.1.0.total_cmp(&b.1.0))
            .map(|(i, (d, along, p))| Match { along, lat: p[0], lng: p[1], distance: d, score: 0.0, segment: i as i32, step: self.step_of(|s| i < self.vertex(s)) as i32, good: 0 })
    }
    /// A bike's course: once a course is known it is used as it comes. Before that a vague one (20 degrees or worse) has to come four
    /// times in a row at more than 3 m/s.
    fn bike_course(&mut self, f: &Fix) -> f64 {
        if self.known_course >= 0.0 && f.course >= 0.0 || (0.0..20.0).contains(&f.course_accuracy) { self.known_course = f.course; return f.course; }
        if f.course < 0.0 { self.valid_courses = 1.0; }
        else if f.speed > 3.0 {
            self.valid_courses += 1.0;
            if self.valid_courses > 3.0 { self.valid_courses = 0.0; self.known_course = f.course; }
        }
        self.known_course
    }

    fn run(&mut self, fix: &Fix) -> Option<Match> {
        let at = [fix.lat, fix.lng];
        if self.mode == Mode::Walk { self.begin_walk(fix); }
        // walking looks at the whole route until the last match was a good one
        let far = if self.mode == Mode::Walk && !self.previous.is_some_and(|p| p.good != 0) { f64::MAX } else { 1000.0 };
        let first = self.previous.map_or(0, |p| { let s = self.step_of(|s| p.along < self.step_end(s)); if s == 0 { 0 } else { self.vertex(s - 1) } });
        let mut near: Vec<Candidate> = Vec::new();
        let mut best: Option<Candidate> = None;
        let mut closest: Option<Match> = None;
        for i in first..self.line.len() - 1 {
            let (d, along, p) = self.nearest(at, i);
            if d > far {
                if self.previous.is_some_and(|p| self.cum[i] > p.along) { break; }
                continue;
            }
            let step = self.step_of(|s| i < self.vertex(s));
            let mut c = Candidate { m: Match { along, lat: p[0], lng: p[1], distance: d, score: 0.0, segment: i as i32, step: step as i32, good: 0 }, info: [NONE; 6] };
            match self.mode {
                Mode::Walk => { c.info = self.walk_scores(fix, i, step, d, along); c.m.score = sum(&c.info); }
                Mode::Cycle => c.m.score = self.bike_score(fix, i, d),
            }
            c.m.good = (c.m.score > 0.0) as i32;
            if closest.is_none_or(|m| d < m.distance) { closest = Some(c.m); }
            if best.is_none_or(|b| c.m.score > b.m.score) { best = Some(c); }
            if self.mode == Mode::Walk && c.info[0].0 >= 0.0 { near.push(c); }
        }
        self.closest = closest.map(|m| m.along);
        let mut m = best?.m;
        if self.mode == Mode::Walk && m.good == 0 { if let Some(b) = self.by_recent_path(at, &near) { m = b; } }
        self.finish(fix, &mut m);
        Some(m)
    }

    // ---------------- bike ----------------
    fn bike_score(&self, f: &Fix, i: usize, d: f64) -> f64 {
        let good = self.previous.is_some_and(|p| p.good != 0);
        let reach = if f.accuracy < 0.0 { if good { 15.0 } else { 10.0 } } else { f.accuracy * if good { 1.5 } else { 1.0 } };
        let max = (reach + 3.7 + ROAD / 2.0).min(50.0);
        let (w, c) = if f.course < 0.0 { NONE } else { (0.3, (30.0 - turn(course(self.line[i], self.line[i + 1]), f.course).clamp(15.0, 30.0)) / 15.0) };
        ((max - d) / max + w * c) / (1.0 + w)
    }

    // ---------------- on foot ----------------
    /// The stretch of the route where one can be by now (0x190e7f2b8).
    fn begin_walk(&mut self, f: &Fix) {
        self.u_turn = None;
        if f.accuracy < 20.0 && self.last_good.is_some() {
            self.u_turn = (0..self.steps.len()).find(|&s| matches!(self.steps[s].maneuver, 35 | 88) && distance(self.line[self.vertex(s)], [f.lat, f.lng]) < 20.0);
        }
        if let Some((at, time)) = self.last_good {
            let from = match self.u_turn { Some(s) => self.step_end(s), None => at.max(self.expected_at.unwrap_or(at)) };
            let reach = f.accuracy.max(0.0) + f.speed.max(0.0) * (f.time_s - time);
            let range = |back: f64, ahead: f64| Range(self.clip(at - reach - back), self.clip(from + reach + ahead));
            (self.expected, self.wider, self.widest) = (range(0.0, 25.0), range(10.0, 50.0), range(100.0, 250.0));
            self.expected_at = Some(at);
        } else { (self.expected, self.wider, self.widest, self.expected_at) = (EMPTY, EMPTY, EMPTY, None); }
        // 15 positions off the route in a row, but they follow another part of it: expect to be there
        if self.recent.len() >= 15 && self.recent.iter().rev().take(15).all(|r| !r.1) {
            if let Some(at) = self.closest.filter(|&a| self.follows([f.lat, f.lng], a) > 0.75) {
                let r = Range(self.clip(at - 50.0), self.clip(at + 50.0));
                (self.expected, self.wider, self.widest, self.expected_at) = (r, r, r, Some(at));
            }
        }
    }
    fn walk_scores(&self, f: &Fix, i: usize, step: usize, d: f64, along: f64) -> [(f64, f64); 6] {
        let part = |a: f64, b: f64| if b == 0.0 { 1.0 } else { (a / b).clamp(0.0, 1.0) };
        let near = f.accuracy.max(20.0) + ROAD / 2.0;
        let reach = if self.been_on_route { near + 35.0 } else { near };
        let distance = if d <= near { (1.0 - 0.25 * part(d, near), 1.0) } else if d <= reach { (0.75 - 0.75 * part(d - near, reach - near), 1.0) } else { NEVER };
        let (e, w, x) = (self.expected, self.wider, self.widest);
        let travelled = if !self.been_on_route { NONE } else if e.holds(along) { (1.0, 1.5) } else if !x.holds(along) { NEVER }
            else if along < e.0 { if along < w.0 { (-1.0, 1.5) } else { (1.0 - part(e.0 - along, e.0 - w.0), 1.5) } }
            else if along > w.1 { (-part(along - w.1, x.1 - w.1), 1.5) }
            else { (1.0 - part(along - e.1, w.1 - e.1), 1.5) };
        let heading = if f.course < 0.0 || !(0.0..180.0).contains(&f.course_accuracy) { NONE }
            else { (1.0 - part(turn(course(self.line[i], self.line[i + 1]), f.course) - 15.0, 60.0), if f.course_accuracy < 70.0 { 0.3 } else { 0.1 }) };
        let past_turn = match self.previous {
            Some(p) if p.good != 0 && step == p.step as usize + 1 && (0.0..=20.0).contains(&(along - self.step_start(step))) => (1.0, 1.3), _ => NONE };
        let u_turn = match self.u_turn { Some(u) if step == u + 1 => (1.0, 1.5), Some(u) if step <= u => (-1.0, 1.5), _ => NONE };
        let first = if self.been_on_route { NONE } else if x.holds(along) { (0.0, 1.7) } else {   // the first match belongs near the start
            let l = self.total();
            let limit = (if l > 1609.344 { l - 804.672 } else { l * 0.5 }).max(804.672).min(l);
            if along > limit { NEVER } else { (-part(along, limit), 0.9) }
        };
        [distance, travelled, heading, past_turn, u_turn, first]
    }
    /// How well the last positions follow the route up to `along` (-1..1), 0x190e806cc.
    fn follows(&self, at: [f64; 2], along: f64) -> f64 {
        let (mut from, mut to, mut score) = (at, along, 0.0);
        for (p, _) in self.recent.iter().rev() {
            let d = distance(from, *p);
            let (off, there) = self.nearest_between(*p, self.clip(to - d - 30.0), self.clip(to - d + 10.0));
            let went = to - there;
            score += if off > 15.0 || went >= 13.8 { -1.0 } else if went >= 0.414 { 1.0 } else if went >= -0.207 { 0.0 } else { -1.0 };
            (from, to) = (*p, there);
        }
        score / RECENT as f64
    }
    fn nearest_between(&self, at: [f64; 2], a: f64, b: f64) -> (f64, f64) {
        let first = self.cum.partition_point(|&c| c <= a).saturating_sub(1).min(self.line.len() - 2);
        let mut best = (f64::MAX, a);
        for i in first..self.line.len() - 1 {
            if i > first && self.cum[i] >= b { break; }
            let (_, along, _) = self.nearest(at, i);
            let along = along.clamp(a, b);
            let d = distance(at, self.point(i, along));
            if d < best.0 { best = (d, along); }
        }
        best
    }
    fn point(&self, i: usize, along: f64) -> [f64; 2] {
        let l = self.cum[i + 1] - self.cum[i];
        let t = if l <= 0.0 { 0.0 } else { ((along - self.cum[i]) / l).clamp(0.0, 1.0) };
        [self.line[i][0] + (self.line[i + 1][0] - self.line[i][0]) * t, self.line[i][1] + (self.line[i + 1][1] - self.line[i][1]) * t]
    }
    /// No piece is good by itself: per unbroken stretch the nearest piece, if the last positions follow it, without "how far can one be".
    fn by_recent_path(&self, at: [f64; 2], near: &[Candidate]) -> Option<Match> {
        let mut best: Option<Match> = None;
        for stretch in near.chunk_by(|a, b| a.m.segment + 1 == b.m.segment) {
            let mut c = stretch[0];
            for o in stretch { if o.m.distance < c.m.distance { c = *o; } }
            let follows = self.follows(at, c.m.along);
            if follows < 0.7 { continue; }
            c.info[1] = (follows, 1.0);   // takes the place of "travelled"
            c.m.score = sum(&c.info);
            c.m.good = (c.m.score > -1.0) as i32;
            if best.is_none_or(|b| c.m.score > b.score) { best = Some(c.m); }
        }
        best
    }

    fn finish(&mut self, fix: &Fix, m: &mut Match) {
        let (count, metres) = match self.mode { Mode::Walk => (5, 12.0), Mode::Cycle => (3, 8.0) };
        if self.mode == Mode::Walk {
            self.recent.push(([fix.lat, fix.lng], m.good != 0));
            if self.recent.len() > RECENT { self.recent.remove(0); }
        }
        if let Some(p) = self.previous.filter(|p| p.good != 0 && m.good != 0 && p.step != m.step) {
            self.step_changes += 1;
            if self.step_changes >= count && m.along >= self.step_start(m.step as usize) + metres { self.step_changes = 0; } else { m.step = p.step; }
        }
        if m.good != 0 { self.been_on_route = true; self.last_good = Some((m.along, fix.time_s)); }
        else if !self.been_on_route && m.step == 1 { m.step = 0; }
    }
}

// ---------------- C interface (nav_matcher.cpp) ----------------
/// # Safety
/// line = 2 * points doubles (lat, lng); steps as counted. transport 1 on foot, 2 bike. Free with route_match_free.
#[no_mangle]
pub unsafe extern "C" fn route_match_new(transport: i32, line: *const f64, points: usize, steps: *const MatchStep, step_count: usize) -> *mut RouteMatch {
    let line: &[[f64; 2]] = if line.is_null() { &[] } else { std::slice::from_raw_parts(line as *const [f64; 2], points) };
    let steps = if steps.is_null() { &[] } else { std::slice::from_raw_parts(steps, step_count) };
    Box::into_raw(Box::new(RouteMatch::new(if transport == 2 { Mode::Cycle } else { Mode::Walk }, line, steps)))
}
/// # Safety
/// m from route_match_new.
#[no_mangle]
pub unsafe extern "C" fn route_match_starts_here(m: *mut RouteMatch) { if let Some(m) = m.as_mut() { m.starts_here(); } }
/// # Safety
/// m from route_match_new; fix / out valid. Returns 0 when the route is empty.
#[no_mangle]
pub unsafe extern "C" fn route_match_update(m: *mut RouteMatch, fix: *const Fix, out: *mut Match) -> i32 {
    let (Some(m), Some(fix)) = (m.as_mut(), fix.as_ref()) else { return 0 };
    match m.update(fix) { Some(r) => { *out = r; 1 } None => 0 }
}
/// # Safety
/// m from route_match_new or null, not used afterwards.
#[no_mangle]
pub unsafe extern "C" fn route_match_free(m: *mut RouteMatch) { if !m.is_null() { drop(Box::from_raw(m)); } }

#[cfg(test)]
mod tests {
    use super::*;
    const LAT: f64 = 40.7;
    fn geo(e: f64, n: f64) -> [f64; 2] { [LAT + (n / EARTH).to_degrees(), -74.0 + (e / (EARTH * LAT.to_radians().cos())).to_degrees()] }
    fn line(p: &[(f64, f64)]) -> Vec<[f64; 2]> { p.iter().map(|p| geo(p.0, p.1)).collect() }
    fn step(end_index: i32, maneuver: i32) -> MatchStep { MatchStep { end_index, maneuver } }
    fn at(e: f64, n: f64, course: f64, t: f64) -> Fix { let p = geo(e, n); Fix { lat: p[0], lng: p[1], accuracy: 8.0, course, course_accuracy: 15.0, speed: 1.4, time_s: t } }
    fn corner(mode: Mode) -> RouteMatch { RouteMatch::new(mode, &line(&[(0., 0.), (0., 200.), (200., 200.)]), &[step(0, 17), step(1, 2), step(2, 18)]) }

    #[test] fn walks_round_a_corner_and_changes_step_late() {
        let mut r = corner(Mode::Walk);
        let mut changed = None;
        for k in 0..140 {   // 1.4 m/s, 4 m to the side
            let s = k as f64 * 2.8;
            let f = if s < 200.0 { at(4.0, s, 0.0, k as f64 * 2.0) } else { at(s - 200.0, 196.0, 90.0, k as f64 * 2.0) };
            let m = r.update(&f).unwrap();
            assert!(m.good != 0 && m.distance < 6.0, "{k} {m:?}");
            assert!((m.along - s).abs() < 9.0, "{k} {s} {m:?}");
            if m.step == 2 && changed.is_none() { changed = Some(m.along); }
        }
        assert!((212.0..222.0).contains(&changed.unwrap()), "{changed:?}");   // at least 12 m past the turn
    }
    #[test] fn out_and_back_on_the_same_street_stays_in_order() {
        // 300 m out, U-turn, back 6 m beside it: the way back is as near as the way out all the time. Within 20 m of the U-turn either side may win (Apple too)
        let mut r = RouteMatch::new(Mode::Walk, &line(&[(0., 0.), (0., 100.), (0., 200.), (0., 300.), (6., 300.), (6., 200.), (6., 100.), (6., 0.)]),
            &[step(0, 17), step(4, 35), step(7, 18)]);
        for k in 0..430 {
            let s = k as f64 * 1.4;
            let (f, want) = if s <= 300.0 { (at(3.0, s, 0.0, k as f64), s) } else { (at(3.0, 600.0 - s, 180.0, k as f64), s + 6.0) };
            let m = r.update(&f).unwrap();
            assert!(m.good != 0, "{k} {m:?}");
            if !(279.0..330.0).contains(&s) { assert!((m.along - want).abs() < 12.0, "{k} {s} {m:?}"); }
        }
    }
    #[test] fn leaving_and_joining_again() {
        for mode in [Mode::Walk, Mode::Cycle] {
            let mut r = corner(mode);
            for k in 0..20 { assert!(r.update(&at(0.0, k as f64 * 3.0, 0.0, k as f64)).unwrap().good != 0); }
            let mut bad = 0;
            for k in 0..60 { let m = r.update(&at(-3.0 * k as f64, 60.0, 270.0, 20.0 + k as f64)).unwrap(); if m.good == 0 { bad += 1; } }
            assert!(bad >= 30, "{bad}");
            for k in 0..60 { r.update(&at(-180.0 + 3.0 * k as f64, 60.0, 90.0, 80.0 + k as f64)); }
            let m = r.update(&at(0.0, 63.0, 0.0, 141.0)).unwrap();
            assert!(m.good != 0 && (m.along - 63.0).abs() < 1.0, "{m:?}");
        }
    }
    #[test] fn a_shortcut_is_followed_after_a_while() {
        // the walker crosses the park to the last street: 15 good metres are not enough, a minute along it is
        let mut r = RouteMatch::new(Mode::Walk, &line(&[(0., 0.), (0., 900.), (150., 900.), (150., 0.)]), &[step(0, 17), step(1, 2), step(2, 2), step(3, 18)]);
        for k in 0..30 { r.update(&at(0.0, k as f64 * 1.4, 0.0, k as f64)); }
        for k in 0..107 { r.update(&at(k as f64 * 1.4, 42.0, 90.0, 30.0 + k as f64)); }
        // back towards the end of the route (southward on the last street, from 700 m down)
        let (mut first, mut last) = (None, None);
        for k in 0..200 {
            let m = r.update(&at(150.0, 700.0 - 1.4 * k as f64, 180.0, 137.0 + k as f64)).unwrap();
            if m.good != 0 && first.is_none() { first = Some(k); }
            last = Some(m);
        }
        let (first, last) = (first.unwrap(), last.unwrap());
        assert!((30..=70).contains(&first), "{first}");
        assert!(last.good != 0 && (last.along - (1050.0 + 200.0 + 1.4 * 199.0)).abs() < 3.0, "{last:?}");
    }
    #[test] fn bike_numbers_worked_by_hand() {
        let mut r = corner(Mode::Cycle);
        // 10 m beside, accuracy 8, never matched: reach 8 + 3.7 + 5.55 = 17.25; (7.25 / 17.25 + 0.3) / 1.3
        let m = r.update(&at(10.0, 100.0, 0.0, 0.0)).unwrap();
        assert!((m.score - (7.25 / 17.25 + 0.3) / 1.3).abs() < 1e-3 && m.good == 1, "{m:?}");
        // good before: reach 12 + 9.25 = 21.25; 22.5 degrees off = half of the direction part
        let m = r.update(&at(10.0, 103.0, 22.5, 1.0)).unwrap();
        assert!((m.score - (11.25 / 21.25 + 0.15) / 1.3).abs() < 1e-3, "{m:?}");
        // wrong way at 20 m: not on the route
        assert!(r.update(&at(22.0, 103.0, 180.0, 2.0)).unwrap().good == 0);
    }
    #[test] fn vague_courses_need_four_in_a_row() {
        let mut r = corner(Mode::Cycle);
        let f = |course| Fix { course, course_accuracy: 40.0, speed: 5.0, ..Default::default() };
        assert_eq!([90.0, 91.0, 92.0, 93.0, 94.0, -1.0].map(|c| r.bike_course(&f(c))), [-1.0, -1.0, -1.0, 93.0, 94.0, 94.0]);
    }
    #[test] fn kilometres_away_is_a_miss_not_a_crash() {
        for mode in [Mode::Walk, Mode::Cycle] {
            let mut r = corner(mode);
            assert!(r.update(&at(0.0, 10.0, 0.0, 0.0)).unwrap().good != 0);
            let m = r.update(&at(9000.0, 0.0, 0.0, 5.0)).unwrap();
            assert!(m.good == 0 && m.distance > 8000.0, "{m:?}");
        }
        assert!(RouteMatch::new(Mode::Walk, &[], &[]).update(&at(0., 0., 0., 0.)).is_none());
    }
}
