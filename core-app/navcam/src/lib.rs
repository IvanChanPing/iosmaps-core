//! navcam: the follow camera during turn-by-turn, exactly as iOS Maps works it out (owner 2026-12-23: "get exact camera angle for
//! every type of situation during nav"; new code in Rust). Pure maths, no I/O, one instance per trip, called from one thread.
//!
//! 1. attributes(): the situation (distance to the turn, kind of turn, freeway / ramp, how curvy the road ahead is, 2D or 3D) as Apple's
//!    style attributes. VKSceneConfiguration 24B156: distance buckets 20/100/180/310/500/1300/2400 m with 20 m stickiness
//!    (0x1b6ad055c), curviness 1.05/1.25/1.5/2.0 (0x1b6a8b1cc), maneuver class table 0x1b7739a79.
//! 2. pick(): Apple's own camera table (table.rs, from scene-1152.styl) -> tilt, height range, car position, what to keep in view.
//! 3. frame(): VKNavCameraController updatePointsToFrame 0x1b6a89c60 (road ahead that must be visible), calculateHeading 0x1b6a8b244,
//!    _updateDistanceFromTargetAndScreenPosition... 0x1b6a8b7f4 (car spot and camera height so that road fills the free screen area).
//!    iOS repeats step 3 every frame against its moving camera; here it is repeated until it settles and the app glides there.
//!
//! Differences from iOS, on purpose: freeway / ramp come from Apple's route steps (endsOnFwy / toFreeway), not from the matched map road;
//! the road's speed limit is not known (Apple's cameras for "unknown" are used); ground is flat here.
//!
//! Who picks what (Maps.app 24B156, 0x100075c94, 0x100077784, 0x1005b8ec4): lane change, slow traffic and untilted stretches are marks in
//! Apple's route reply, valid while the car is inside them; turns close to each other count as one group (0x1005b7180, 0x1005b6d08).
#![allow(clippy::too_many_arguments)]
pub mod alerts;
pub mod contours;
mod drape;
pub mod heights;
pub mod house_numbers;
pub mod model_view;
mod name_timer;
pub mod offline;
pub mod offline_search;
pub mod outline;
mod table;
pub mod touch_path;
pub mod packed;
pub mod puck;
pub mod regions;
pub mod route_match;
pub mod route_tiles;
mod route_arrows;
mod route_traffic;
pub mod small_issues;
pub mod sun;
pub mod traffic;
pub mod traffic_join;
pub mod transit;
pub mod transit_layout;
pub mod venues;
pub mod view_cells;
pub mod zilch;
use table::{FIRST_LANE, INCIDENT, RULES, STYLES};

pub struct Style {
    pub pitch: f64, pub pitch_far: f64, pub max_pitch: f64,   // tilt; below iOS zoom 15; most from zoom 16 on
    pub tracking: f64,                                         // > 0: always this many metres away, nothing is framed
    pub min_pitch: f64, pub heading: u8, pub heading_delta: f64, pub heading_min: f64, pub max_height: f64, pub min_height: f64,
    pub maneuvers: u8, pub max_maneuvers: u8, pub all_grouped: bool, pub max_distance: f64, pub after: f64, pub ignore_behind: bool,
    pub puck: [f64; 2], pub puck_min: [f64; 2], pub puck_max: [f64; 2],
    pub inset: [f64; 4], pub inset_prop: [f64; 4],   // top, left, bottom, right
    pub dead_h: [f64; 2], pub dead_v: [f64; 2],
}
pub struct Rule { pub name: &'static str, pub allow: [u32; ATTRS], pub style: [u16; 10] }
/// ATTR order of Rule::allow: elevated, nav state, distance bucket, next step bucket, maneuver class, road class, ramp, next ramp, sinuosity,
/// grouped turns, slow traffic.
const ATTRS: usize = 11;
/// Marks of the route reply (style attributes): untilted stretch, lane change, slow traffic.
const FLAT: u32 = 0x10067;
const LANE_CHANGE: u32 = 0x10064;
const TRAFFIC: u32 = 0x1006c;
/// Steps up to this long belong to a group: any turn, a roundabout, a step that ends in a ramp.
const GROUP_M: f64 = 100.0;
const GROUP_ROUNDABOUT_M: f64 = 150.0;
const GROUP_RAMP_M: f64 = 1000.0;
const LIMITS: [f64; 7] = [20.0, 100.0, 180.0, 310.0, 500.0, 1300.0, 2400.0];
const CLASS: [u8; 88] = [1, 1, 0, 5, 0, 6, 6, 0, 0, 0, 7, 8, 0, 0, 0, 13, 10, 12, 0, 4, 4, 14, 0, 15, 11, 5, 1, 1, 7, 7, 0, 0, 12, 12, 5, 0, 0, 0, 13, 0,
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 2, 2, 3, 3, 9, 9, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 12, 12, 10, 11, 0, 5];
const TAN_HALF_V: f64 = 0.2679491924311227;   // tan 15 deg, the map camera's vertical half angle (globe.cpp tanHalfV)
const EARTH: f64 = 6371008.8;

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Step { pub end_index: i32, pub maneuver: i32, pub meters: f64, pub ends_on_freeway: u8, pub to_freeway: u8 }
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Input {
    pub lat: f64, pub lng: f64, pub course: f64,           // car on the route, degrees
    pub along: f64, pub to_maneuver: f64,                  // metres along the route / to the next maneuver
    pub step: i32,                                         // maneuver being approached
    pub arrived: u8, pub flat: u8,                         // flat = the user chose 2D
    pub transport: u8,                                     // 0 car, 1 on foot, 2 bike
    pub width: f64, pub height: f64,                       // screen, points
    pub top: f64, pub bottom: f64,                         // points covered by the sign / the road pill and tray
    pub half_puck: f64,                                    // points
    pub zoom_ios: f64,                                     // current iOS zoom (tilt limit by zoom)
}
#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq)]
pub struct Output {
    pub center_lat: f64, pub center_lng: f64, pub distance: f64,   // camera target and its distance, metres
    pub heading: f64, pub pitch: f64,                              // degrees
    pub puck_x: f64, pub puck_y: f64,                              // where the car lands, points
    pub rule: i32, pub sinuosity: f64,
}

/// A stretch of the route Apple marked, metres from its start. lanes: lanes that lead on (lane change only, 0 = not said).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Mark { pub from: f64, pub to: f64, pub key: u32, pub lanes: u32 }

pub struct NavCam { lat: Vec<f64>, lng: Vec<f64>, cum: Vec<f64>, steps: Vec<Step>, grouped: Vec<u8>, marks: Vec<Mark>, bucket: u8, height: f64, focus: Option<(f64, f64, f64)>,
    incident: Vec<(f64, f64)> }

fn hav(a: (f64, f64), b: (f64, f64)) -> f64 {
    let (p, q) = (a.0.to_radians(), b.0.to_radians());
    let (dp, dl) = (q - p, (b.1 - a.1).to_radians());
    let h = (dp / 2.0).sin().powi(2) + p.cos() * q.cos() * (dl / 2.0).sin().powi(2);
    2.0 * EARTH * h.sqrt().min(1.0).asin()
}
fn bearing(a: (f64, f64), b: (f64, f64)) -> f64 {
    let (p, q, dl) = (a.0.to_radians(), b.0.to_radians(), (b.1 - a.1).to_radians());
    (dl.sin() * q.cos()).atan2(p.cos() * q.sin() - p.sin() * q.cos() * dl.cos()).to_degrees().rem_euclid(360.0)
}
fn plain_bucket(d: f64) -> u8 { LIMITS.iter().position(|l| d <= *l).map_or(8, |i| i as u8 + 1) }
/// setDistanceToCurrentManeuver 0x1b6ad055c (asm 0x1b6ad0658..06d4): one bucket up keeps the old bucket while more than 20 m past the limit.
fn sticky_bucket(d: f64, before: u8) -> u8 {
    let b = plain_bucket(d);
    if b >= 3 && before + 1 == b && d > LIMITS[b as usize - 2] + 20.0 { before } else { b }
}
fn sinuosity_level(s: f64) -> u8 { [1.05, 1.25, 1.5, 2.0].iter().position(|l| s <= *l).map_or(4, |i| i as u8) }
fn maneuver_class(m: i32) -> u8 { if (1..=88).contains(&m) { CLASS[m as usize - 1] } else { 0 } }

/// Turns that belong together, per step: from the back, a run of short steps counts up; the step before the run counts itself too.
fn groups(steps: &[Step]) -> Vec<u8> {
    let mut out = vec![0; steps.len()];
    let mut run = 0u8;
    for (i, s) in steps.iter().enumerate().rev() {
        let short = s.meters > 0.0 && (s.meters <= GROUP_M || s.meters <= GROUP_ROUNDABOUT_M && matches!(s.maneuver, 6 | 7 | 41..=59)
            || s.meters <= GROUP_RAMP_M && s.to_freeway != 0);
        if short { run = run.saturating_add(1); out[i] = run; } else { out[i] = if run > 0 { run.saturating_add(1) } else { 0 }; run = 0; }
    }
    out
}

impl NavCam {
    pub fn new(line: &[[f64; 2]], steps: &[Step], marks: &[Mark]) -> NavCam {
        let (lat, lng): (Vec<f64>, Vec<f64>) = line.iter().map(|p| (p[0], p[1])).unzip();
        let mut cum = vec![0.0; lat.len()];
        for i in 1..lat.len() { cum[i] = cum[i - 1] + hav((lat[i - 1], lng[i - 1]), (lat[i], lng[i])); }
        NavCam { lat, lng, cum, steps: steps.to_vec(), grouped: groups(steps), marks: marks.to_vec(), bucket: 0, height: 0.0, focus: None, incident: Vec::new() }
    }
    fn end_of(&self, step: usize) -> f64 {
        let i = self.steps[step].end_index;
        if i >= 0 && (i as usize) < self.cum.len() { self.cum[i as usize] } else { *self.cum.last().unwrap() }
    }
    fn at(&self, along: f64) -> (f64, f64) {
        let n = self.cum.len();
        let i = self.cum.partition_point(|c| *c <= along).clamp(1, n - 1);
        let len = self.cum[i] - self.cum[i - 1];
        let t = if len > 0.0 { ((along - self.cum[i - 1]) / len).clamp(0.0, 1.0) } else { 0.0 };
        (self.lat[i - 1] + (self.lat[i] - self.lat[i - 1]) * t, self.lng[i - 1] + (self.lng[i] - self.lng[i - 1]) * t)
    }
    /// While a traffic alert shows: the places Apple names in it, each moved onto the route (Maps.app 0x100112b00). The camera then looks straight
    /// down on the car and these places. Empty = no alert.
    pub fn set_incident(&mut self, places: &[[f64; 2]]) {
        self.incident = places.iter().filter_map(|p| {
            let k = p[0].to_radians().cos();
            (1..self.lat.len()).map(|i| {
                let (ax, ay) = ((self.lng[i - 1] - p[1]) * k, self.lat[i - 1] - p[0]);
                let (dx, dy) = ((self.lng[i] - self.lng[i - 1]) * k, self.lat[i] - self.lat[i - 1]);
                let l = dx * dx + dy * dy;
                let t = if l > 0.0 { (-(ax * dx + ay * dy) / l).clamp(0.0, 1.0) } else { 0.0 };
                let (x, y) = (ax + dx * t, ay + dy * t);
                (x * x + y * y, (self.lat[i - 1] + (self.lat[i] - self.lat[i - 1]) * t, self.lng[i - 1] + (self.lng[i] - self.lng[i - 1]) * t))
            }).min_by(|a, b| a.0.total_cmp(&b.0)).map(|b| b.1)
        }).collect();
    }
    fn mark(&self, key: u32, along: f64) -> Option<&Mark> { self.marks.iter().find(|m| m.key == key && along >= m.from && along <= m.to) }
    /// The route points strictly between two distances plus the end point.
    fn stretch(&self, from: f64, to: f64, out: &mut Vec<(f64, f64)>) {
        for i in self.cum.partition_point(|c| *c <= from)..self.cum.len() {
            if self.cum[i] >= to { break; }
            out.push((self.lat[i], self.lng[i]));
        }
        out.push(self.at(to));
    }
    /// updatePointsToFrame: current step up to max_distance from the car, further maneuvers, then `after` metres past the last one.
    /// Returns the points and the focus (last point before the `after` stretch) with its distance along the route.
    fn points(&self, s: &Style, along: f64, step: usize) -> (Vec<(f64, f64)>, Option<(f64, f64, f64)>) {
        let mut out = Vec::new();
        let (mut from, mut cut, mut last) = (along, false, along);
        // updateManeuversToFrame 0x1b6a89bc8
        let turns = if s.all_grouped { self.grouped[step].max(1).min(s.max_maneuvers) } else { s.maneuvers };
        let end = (step + turns as usize).min(self.steps.len());
        for i in step..end {
            let mut to = self.end_of(i).max(from);
            if s.max_distance > 0.0 && to - along > s.max_distance { to = along + s.max_distance; cut = true; }
            if to > from { self.stretch(from, to, &mut out); from = to; last = to; }
            if cut { break; }
        }
        let focus = out.last().map(|p| (p.0, p.1, last));
        if !cut && s.after > 0.0 && end < self.steps.len() {
            let to = (from + s.after).min(self.end_of(end));
            if to > from { self.stretch(from, to, &mut out); }
        }
        (out, focus)
    }
    fn attributes(&mut self, i: &Input, step: usize, sinuosity: f64) -> [u8; ATTRS] {
        let s = self.steps[step];
        let came_by_freeway = step > 0 && self.steps[step - 1].to_freeway != 0;
        let freeway = came_by_freeway && s.ends_on_freeway != 0;
        let ramp = came_by_freeway && !freeway;
        self.bucket = sticky_bucket(i.to_maneuver, self.bucket);
        let class = maneuver_class(s.maneuver);
        let state = if i.arrived != 0 { 6 } else if class == 10 { 1 } else { 2 };   // 1 "proceed to the route" while the start step is current
        [(i.flat == 0) as u8, state, self.bucket, self.steps.get(step + 1).map_or(8, |n| plain_bucket(n.meters)), class,
            if freeway { 6 } else { 3 }, ramp as u8, (!freeway && !ramp && s.to_freeway != 0) as u8, sinuosity_level(sinuosity),
            (self.grouped[step] > 0) as u8, self.mark(TRAFFIC, i.along).is_some() as u8]
    }
    pub fn update(&mut self, i: &Input) -> Option<Output> {
        let finite = [i.lat, i.lng, i.along, i.to_maneuver, i.width, i.height, i.top, i.bottom].iter().all(|v| v.is_finite());
        if self.cum.len() < 2 || self.steps.is_empty() || !finite || i.width <= 0.0 || i.height <= 0.0 { return None; }
        let step = (i.step.max(0) as usize).min(self.steps.len() - 1);
        let puck = (i.lat, i.lng);
        // Curviness uses the focus of the previous update, like iOS (0x1b6a8af68: route metres to it / straight metres).
        let sinuosity = match self.focus {
            Some((la, lo, at)) if at > i.along => { let d = hav(puck, (la, lo)); if d > 0.0 { (at - i.along) / d } else { 1.0 } }
            _ => 1.0,
        };
        let a = self.attributes(i, step, sinuosity);
        let lanes = self.mark(LANE_CHANGE, i.along).map_or(0, |m| m.lanes as usize);
        let incident = !self.incident.is_empty() && i.transport == 0 && i.arrived == 0;
        let rule = if incident {
            INCIDENT
        } else if i.transport > 0 {
            FIRST_LANE + 4 + 3 * (i.transport.min(2) as usize - 1) + match a[1] { 1 => 0, 6 => 2, _ => 1 }
        } else if (1..=4).contains(&lanes) && a[0] == 1 && a[1] == 2 {
            FIRST_LANE + lanes - 1
        } else {
            RULES.iter().position(|r| r.allow.iter().zip(a).all(|(m, v)| m >> v & 1 == 1))?
        };
        let flat_here = self.mark(FLAT, i.along).is_some();
        let s = &STYLES[RULES[rule].style[a[8] as usize * 2 + flat_here as usize] as usize];
        let (mut points, focus) = if incident { (self.incident.clone(), None) } else if s.tracking > 0.0 { (Vec::new(), None) } else { self.points(s, i.along, step) };
        // The slow-traffic camera also shows where the slow stretch ends (updatePointsToFrame, alternate source 4).
        if RULES[rule].name == "Traffic.Traffic" { if let Some(m) = self.mark(TRAFFIC, i.along) { points.push(self.at(m.to)); } }
        self.focus = focus;
        let heading = self.heading(s, i, puck, focus);
        // Tilt limit by zoom, style PINE-Camera-Base-Pitch: 0 below iOS zoom 12, 50 to 14, 68 to 16, then the style's
        // own limit (84, lane changes with 3 lanes 85).
        let limit: f64 = if i.zoom_ios < 12.0 { 0.0 } else if i.zoom_ios < 14.0 { 50.0 } else if i.zoom_ios < 16.0 { 68.0 } else { s.max_pitch };
        let pitch = (if i.zoom_ios < 15.0 { s.pitch_far } else { s.pitch }).clamp(s.min_pitch, limit.max(s.min_pitch));
        let (h, x, y) = frame(s, i, puck, &points, heading, pitch, if s.tracking > 0.0 { s.tracking * pitch.to_radians().cos() } else if self.height > 0.0 { self.height } else { s.min_height });
        self.height = h;
        let distance = h / pitch.to_radians().cos();
        let (center_lat, center_lng) = center(i, puck, heading, pitch, distance, x, y);
        Some(Output { center_lat, center_lng, distance, heading, pitch, puck_x: x, puck_y: y, rule: rule as i32, sinuosity })
    }
    fn heading(&self, s: &Style, i: &Input, puck: (f64, f64), focus: Option<(f64, f64, f64)>) -> f64 {
        let course = if i.course.is_finite() { i.course.rem_euclid(360.0) } else { 0.0 };
        let want = match s.heading {
            0 => return 0.0,
            3 => return bearing((self.lat[0], self.lng[0]), (self.lat[self.lat.len() - 1], self.lng[self.lng.len() - 1])),
            2 => match focus { Some(f) if hav(puck, (f.0, f.1)) > 0.5 => bearing(puck, (f.0, f.1)), _ => course },
            _ => return course,
        };
        let turn = (want - course + 180.0).rem_euclid(360.0) - 180.0;
        if turn.abs() < s.heading_min { course } else { (course + turn.clamp(-s.heading_delta, s.heading_delta)).rem_euclid(360.0) }
    }
}

/// Free screen area [left, top, right, bottom] in points (0x1b6a892c4): the area between sign and pill minus the style's margins.
fn free_area(s: &Style, i: &Input) -> [f64; 4] {
    let (w, h) = (i.width, (i.height - i.top - i.bottom).max(0.0));
    let mut m = [0.0; 4];
    for k in 0..4 { m[k] = s.inset[k] + s.inset_prop[k] * if k % 2 == 0 { h } else { w }; }
    for (a, b, size) in [(1, 3, w), (0, 2, h)] {   // always leave 25 points
        if size - m[b] < m[a] + 25.0 { let d = (m[a] + 25.0 - size + m[b]) * 0.5 + 12.5; m[a] -= d; m[b] -= d; }
    }
    [m[1], i.top + m[0].max(-i.top), w - m[3], i.height - i.bottom - m[2].max(-i.bottom)]
}

/// Car spot and camera height (metres) so the points fill the free area: 0x1b6a8b7f4, repeated until it settles.
fn frame(s: &Style, i: &Input, puck: (f64, f64), points: &[(f64, f64)], heading: f64, pitch: f64, start: f64) -> (f64, f64, f64) {
    let v = free_area(s, i);
    let hp = i.half_puck;
    let spot = |x: f64, lo: f64, hi: f64| if lo + hp > hi - hp { (lo + hi) / 2.0 } else { x.clamp(lo + hp, hi - hp) };
    let base = [spot(v[0] + s.puck[0] * (v[2] - v[0]), v[0], v[2]), spot(v[1] + (1.0 - s.puck[1]) * (v[3] - v[1]), v[1], v[3])];
    let (sp, cp) = pitch.to_radians().sin_cos();
    let (sh, ch) = heading.to_radians().sin_cos();
    let k = i.height / (2.0 * TAN_HALF_V);   // points per unit of tangent
    // Metres ahead / right of the car.
    let coslat = puck.0.to_radians().cos();
    let local: Vec<(f64, f64)> = points.iter().map(|p| {
        let n = (p.0 - puck.0).to_radians() * EARTH;
        let e = ((p.1 - puck.1 + 180.0).rem_euclid(360.0) - 180.0).to_radians() * EARTH * coslat;
        (n * ch + e * sh, e * ch - n * sh)
    }).collect();
    let (mut h, mut at) = (start.clamp(s.min_height, s.max_height), base);
    if local.is_empty() { return (h, at[0], at[1]); }
    for _ in 0..60 {
        let d = h / cp;
        let (of, or) = offset(i, d, sp, cp, at[0], at[1]);
        let mut r = [at[0], at[1], at[0], at[1]];
        for (f, x) in &local {
            let (f, x) = (f + of, x + or);
            let depth = (d + f * sp).max(0.02 * d);
            let px = i.width / 2.0 + k * x / depth;
            let mut py = i.height / 2.0 - k * f * cp / depth;
            if s.ignore_behind { py = py.min(at[1]); }
            r = [r[0].min(px), r[1].min(py), r[2].max(px), r[3].max(py)];
        }
        let target = [at[0] + base[0] - (r[0] + s.puck[0] * (r[2] - r[0])), at[1] + base[1] - (r[1] + (1.0 - s.puck[1]) * (r[3] - r[1]))];
        let next = [spot(target[0].clamp(base[0] - s.puck_min[0], base[0] + s.puck_max[0]), v[0], v[2]),
                    spot(target[1].clamp(base[1] - s.puck_min[1], base[1] + s.puck_max[1]), v[1], v[3])];
        // Extent of the road on each side of the car, against the room on that side.
        let part = |used: f64, room: f64| if room > 1e-6 { used / room } else { 0.0 };
        let kx = part(at[0] - r[0], next[0] - v[0]).max(part(r[2] - at[0], v[2] - next[0]));
        let ky = part(r[3] - at[1], v[3] - next[1]).max(part(at[1] - r[1], next[1] - v[1]));
        let (nx, ny) = ((kx * h).clamp(s.min_height, s.max_height), (ky * h).clamp(s.min_height, s.max_height));
        let still = |n: f64, dead: [f64; 2]| n >= h - dead[0] && n < h + dead[1];
        let mut nh = if still(ny, s.dead_v) { h } else { ny };
        if !still(nx, s.dead_h) { nh = nh.max(nx); }
        let moved = (nh - h).abs() / h + (next[0] - at[0]).abs() / i.width + (next[1] - at[1]).abs() / i.height;
        // Half steps: iOS's own camera also moves only part of the way per frame, which keeps this from swinging.
        h += (nh - h) * 0.5; at = [at[0] + (next[0] - at[0]) * 0.5, at[1] + (next[1] - at[1]) * 0.5];
        if moved < 1e-5 { break; }
    }
    (h, at[0], at[1])
}

/// Ground metres (ahead, right) from the camera target to the screen spot (x, y).
fn offset(i: &Input, d: f64, sp: f64, cp: f64, x: f64, y: f64) -> (f64, f64) {
    let k = 2.0 * TAN_HALF_V / i.height;
    let (u, v) = ((x - i.width / 2.0) * k, (i.height / 2.0 - y) * k);
    let t = d * cp / (cp - v * sp).max(1e-3);
    (t * (sp + v * cp) - d * sp, t * u)
}
fn center(i: &Input, puck: (f64, f64), heading: f64, pitch: f64, d: f64, x: f64, y: f64) -> (f64, f64) {
    let (sp, cp) = pitch.to_radians().sin_cos();
    let (sh, ch) = heading.to_radians().sin_cos();
    let (f, r) = offset(i, d, sp, cp, x, y);
    let (n, e) = (-(f * ch - r * sh), -(f * sh + r * ch));
    let lat = puck.0 + (n / EARTH).to_degrees();
    (lat, puck.1 + (e / (EARTH * puck.0.to_radians().cos().max(0.01))).to_degrees())
}

// ---------------- C interface (navcam.h) ----------------
/// # Safety
/// line = 2 * points doubles (lat, lng); steps / marks as counted. Free with navcam_free.
#[no_mangle]
pub unsafe extern "C" fn navcam_new(line: *const f64, points: usize, steps: *const Step, step_count: usize, marks: *const Mark, mark_count: usize) -> *mut NavCam {
    unsafe fn list<'a, T>(p: *const T, n: usize) -> &'a [T] { if p.is_null() || n == 0 { &[] } else { std::slice::from_raw_parts(p, n) } }
    Box::into_raw(Box::new(NavCam::new(list(line as *const [f64; 2], points), list(steps, step_count), list(marks, mark_count))))
}
/// # Safety
/// cam from navcam_new or null; input / output valid. Returns 0 when there is no camera (no route, no screen size).
#[no_mangle]
pub unsafe extern "C" fn navcam_update(cam: *mut NavCam, input: *const Input, output: *mut Output) -> i32 {
    let (Some(cam), Some(input)) = (cam.as_mut(), input.as_ref()) else { return 0 };
    match cam.update(input) { Some(o) if [o.center_lat, o.center_lng, o.distance, o.heading].iter().all(|v| v.is_finite()) => { *output = o; 1 } _ => 0 }
}
/// # Safety
/// cam from navcam_new or null; places = 2 * count doubles (lat, lng).
#[no_mangle]
pub unsafe extern "C" fn navcam_incident(cam: *mut NavCam, places: *const f64, count: usize) {
    if let Some(cam) = cam.as_mut() { cam.set_incident(if places.is_null() || count == 0 { &[] } else { std::slice::from_raw_parts(places as *const [f64; 2], count) }); }
}
/// Name of a rule in Apple's table (UTF-8, not NUL-terminated; length in *len).
/// # Safety
/// len must be valid.
#[no_mangle]
pub unsafe extern "C" fn navcam_rule_name(rule: i32, len: *mut usize) -> *const u8 {
    let n = usize::try_from(rule).ok().and_then(|r| RULES.get(r)).map_or("", |r| r.name);
    *len = n.len(); n.as_ptr()
}
/// # Safety
/// cam from navcam_new or null, not used afterwards.
#[no_mangle]
pub unsafe extern "C" fn navcam_free(cam: *mut NavCam) { if !cam.is_null() { drop(Box::from_raw(cam)); } }

#[cfg(test)]
mod tests;
