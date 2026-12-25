//! puck: the blue location dot of the browse map, its accuracy ring and the compass wedge (owner item 7, "use the location dot exactly
//! as iOS"). Pure maths: core.cpp feeds locations and compass values, asks once per frame and gets coloured triangles in pixels around
//! the dot's place on screen. One instance, called under core.cpp's mutex.
//!
//! Numbers read from Apple's code (iOS 24B156, spec in projects/iosmaps-core/JOURNAL.md "Item 7 SPEC"): sizes, pulse, when the ring
//! replaces the dot, wedge shape and fades, tilt. Colours checked against recordings of the real app (tmp/locdot).
//! OURS (not found in Apple's code): how the dot glides between two fixes (straight, over the time between them, at most 1 s), the greys of
//! the coin edge.
//! Grey (Maps.app 0x10006c8bc, 0x1000746fc; CLLocation _navigation_isStale is always no): not by age, only once the phone cannot get a
//! location any more: systemGray, no pulse, no wedge, ring fill 0.2. Who decides that on Android: UserDot.kt.

const DOT_R: f64 = 11.0;        // base circle 22 pt
const CENTRE_R: f64 = 8.0;      // blue centre 16 pt
const RING_FROM_R: f64 = 29.0;  // the ring replaces the dot from this radius on screen ...
const RING_FROM_M: f64 = 15.0;  // ... and from this uncertainty
const CONE_R: f64 = 44.0;       // wedge: from the dot's edge to here
const CONE_PAST_RING: f64 = 18.0;
const PULSE_S: f64 = 1.5;       // 10 steps one way, then back
const TINT: [f64; 3] = [0.0, 136.0, 255.0];   // systemBlue as the light map shows it: #0088ff
const LOST: [f64; 3] = [142.0, 142.0, 147.0];  // systemGray, light: no location any more
const WHITE: [f64; 3] = [255.0; 3];
const BLACK: [f64; 3] = [0.0; 3];
const COIN: [([f64; 3], f64); 3] = [([229., 229., 234.], 0.0), ([255., 255., 255.], 0.2), ([190., 190., 196.], 1.0)];   // OURS

/// Pixels from the dot's place (y down); rgba premultiplied, R in the low byte; edge / half as in marks.vert (half 0 = no soft edge).
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Vertex { pub x: f32, pub y: f32, pub rgba: u32, pub edge: f32, pub half: f32 }

/// The camera of one frame. points_per_m: screen points per ground metre at the dot; camera_m: eye to target.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct View { pub points_per_m: f64, pub bearing: f64, pub pitch: f64, pub camera_m: f64, pub density: f64 }

/// CSS-style cubic bezier (Core Animation "default" = 0.25, 0.1, 0.25, 1).
fn ease(t: f64) -> f64 {
    let t = t.clamp(0.0, 1.0);
    let b = |a: f64, c: f64, s: f64| 3.0 * (1.0 - s) * (1.0 - s) * s * a + 3.0 * (1.0 - s) * s * s * c + s * s * s;
    let (mut lo, mut hi) = (0.0, 1.0);
    for _ in 0..30 { let m = (lo + hi) / 2.0; if b(0.25, 0.25, m) < t { lo = m } else { hi = m } }
    b(0.1, 1.0, (lo + hi) / 2.0)
}
fn lerp(a: f64, b: f64, t: f64) -> f64 { a + (b - a) * t }

/// A value on its way from one number to another.
#[derive(Clone, Copy, Default)]
struct Move { from: f64, to: f64, start: f64, time: f64 }
impl Move {
    fn part(&self, now: f64) -> f64 { if self.time <= 0.0 { 1.0 } else { ((now - self.start) / self.time).clamp(0.0, 1.0) } }
    fn at(&self, now: f64, curve: fn(f64) -> f64) -> f64 { lerp(self.from, self.to, curve(self.part(now))) }
    fn go(&mut self, now: f64, to: f64, time: f64, curve: fn(f64) -> f64) { *self = Move { from: self.at(now, curve), to, start: now, time }; }
    fn running(&self, now: f64) -> bool { self.part(now) < 1.0 && self.from != self.to }
}
fn linear(t: f64) -> f64 { t }

/// OURS: the dot fades in and out as everything on the map does (mark_fades.hpp).
const FADE_S: f64 = 0.25;

#[derive(Default)]
pub struct Puck {
    shown: bool, seen: Move,        // seen = 0..1, it comes and goes in FADE_S
    lost: bool, fixed_at: f64, x: Move, y: Move, metres: Move,
    ring: Option<Move>,             // 0 = dot, 1 = ring
    heading: Move, half_angle: Move, cone: Move,
    shadow: Vec<f64>, out: Vec<Vertex>,
}

/// Step 1..=10 of the pulse at `t` seconds.
fn pulse_step(t: f64) -> u32 {
    let t = t.rem_euclid(2.0 * PULSE_S);
    let one_way = if t < PULSE_S { t } else { 2.0 * PULSE_S - t };
    (ease(one_way / PULSE_S) * 10.0).floor().min(9.0) as u32 + 1
}

/// Darkness of a soft shadow (Gaussian, `sigma`) of a disc of radius DOT_R, at 0, 1, 2 ... 26 points from its middle.
fn disc_shadow(sigma: f64) -> Vec<f64> {
    (0..=26).map(|d| {
        let (mut sum, mut all) = (0.0, 0.0);
        for i in -30..=30 { for j in -30..=30 {
            let (u, v) = (i as f64 * 0.1 * sigma, j as f64 * 0.1 * sigma);
            let w = (-(u * u + v * v) / (2.0 * sigma * sigma)).exp();
            all += w;
            if (d as f64 + u).hypot(v) <= DOT_R { sum += w; }
        } }
        sum / all
    }).collect()
}

struct Pen<'a> { out: &'a mut Vec<Vertex>, density: f64, squash: f64 }
impl Pen<'_> {
    fn vertex(&mut self, x: f64, y: f64, colour: [f64; 3], alpha: f64, edge: f64, half: f64) {
        let a = alpha.clamp(0.0, 1.0);
        let c = |v: f64| (v * a).round() as u32;
        self.out.push(Vertex { x: (x * self.density) as f32, y: (y * self.density * self.squash) as f32,
            rgba: c(colour[0]) | c(colour[1]) << 8 | c(colour[2]) << 16 | ((255.0 * a).round() as u32) << 24, edge: (edge * self.density) as f32, half: half as f32 });
    }
    fn quad(&mut self, p: [(f64, f64, [f64; 3], f64, f64); 4], half: f64) {
        for i in [0, 1, 2, 2, 1, 3] { let (x, y, c, a, e) = p[i]; self.vertex(x, y, c, a, e, half); }
    }
    fn sides(&self, r: f64) -> usize { ((r * self.density) as usize / 2).clamp(32, 160) }
    /// Full disc with a soft edge.
    fn disc(&mut self, cy: f64, r: f64, colour: [f64; 3], alpha: f64) {
        if r <= 0.0 || alpha <= 0.002 { return; }
        let (n, soft) = (self.sides(r), 0.5 / self.density);
        let half = r * self.density + 0.5;
        for i in 0..n {
            let (s0, c0) = (std::f64::consts::TAU * i as f64 / n as f64).sin_cos();
            let (s1, c1) = (std::f64::consts::TAU * (i + 1) as f64 / n as f64).sin_cos();
            self.vertex(0.0, cy, colour, alpha, 0.0, half);
            self.vertex((r + soft) * c0, cy + (r + soft) * s0, colour, alpha, r + soft, half);
            self.vertex((r + soft) * c1, cy + (r + soft) * s1, colour, alpha, r + soft, half);
        }
    }
    /// Band of width `w` centred on radius r, soft edges.
    fn band(&mut self, r: f64, w: f64, colour: [f64; 3], alpha: f64) {
        if alpha <= 0.002 { return; }
        let (n, h) = (self.sides(r), w / 2.0 + 0.5 / self.density);
        for i in 0..n {
            let (s0, c0) = (std::f64::consts::TAU * i as f64 / n as f64).sin_cos();
            let (s1, c1) = (std::f64::consts::TAU * (i + 1) as f64 / n as f64).sin_cos();
            self.quad([((r - h) * c0, (r - h) * s0, colour, alpha, -h), ((r + h) * c0, (r + h) * s0, colour, alpha, h),
                       ((r - h) * c1, (r - h) * s1, colour, alpha, -h), ((r + h) * c1, (r + h) * s1, colour, alpha, h)], w / 2.0 * self.density + 0.5);
        }
    }
    /// Colour fading along the radius through (radius, alpha) stops, over the angles a0..a1 (clockwise from up); a wedge gets soft sides.
    fn fade(&mut self, cy: f64, stops: &[(f64, f64)], colour: [f64; 3], a0: f64, a1: f64) {
        let whole = a1 - a0 >= std::f64::consts::TAU - 1e-6;
        let n = ((a1 - a0) / std::f64::consts::TAU * self.sides(stops[stops.len() - 1].0) as f64).ceil().max(8.0) as usize;
        let at = |r: f64, a: f64| (r * a.sin(), cy - r * a.cos());
        for w in stops.windows(2) {
            let ((r0, p0), (r1, p1)) = (w[0], w[1]);
            for i in 0..n {
                let (b0, b1) = (lerp(a0, a1, i as f64 / n as f64), lerp(a0, a1, (i + 1) as f64 / n as f64));
                let q = [at(r0, b0), at(r1, b0), at(r0, b1), at(r1, b1)];
                self.quad([(q[0].0, q[0].1, colour, p0, 0.0), (q[1].0, q[1].1, colour, p1, 0.0), (q[2].0, q[2].1, colour, p0, 0.0), (q[3].0, q[3].1, colour, p1, 0.0)], 0.0);
            }
            if whole { continue; }
            for (a, out) in [(a0, -1.0), (a1, 1.0)] {
                let slip = |r: f64| a + out / (r.max(1.0) * self.density);
                let q = [at(r0, a), at(r1, a), at(r0, slip(r0)), at(r1, slip(r1))];
                self.quad([(q[0].0, q[0].1, colour, p0, 0.0), (q[1].0, q[1].1, colour, p1, 0.0), (q[2].0, q[2].1, colour, 0.0, 0.0), (q[3].0, q[3].1, colour, 0.0, 0.0)], 0.0);
            }
        }
    }
    /// The side of the coin: from the raised top circle down to the bottom one, shaded left to right.
    fn coin_side(&mut self, height: f64) {
        let shade = |x: f64| {
            let t = (x / DOT_R + 1.0) / 2.0;
            let k = if t < COIN[1].1 { 0 } else { 1 };
            let f = ((t - COIN[k].1) / (COIN[k + 1].1 - COIN[k].1)).clamp(0.0, 1.0);
            std::array::from_fn(|i| lerp(COIN[k].0[i], COIN[k + 1].0[i], f))
        };
        let (n, soft) = (32, 0.5 / self.density);
        let half = 2.0 * DOT_R * self.density + 0.5;
        for i in 0..n {
            let col = |i: usize| { let x = -DOT_R * (std::f64::consts::PI * i as f64 / n as f64).cos(); (x, (DOT_R * DOT_R - x * x).max(0.0).sqrt() + soft) };
            let ((x0, y0), (x1, y1)) = (col(i), col(i + 1));
            let e = 2.0 * DOT_R + soft;
            self.quad([(x0, -height, shade(x0), 1.0, e - (y0 + height).min(e)), (x0, y0, shade(x0), 1.0, e),
                       (x1, -height, shade(x1), 1.0, e - (y1 + height).min(e)), (x1, y1, shade(x1), 1.0, e)], half);
        }
    }
}

impl Puck {
    pub fn hide(&mut self) { self.shown = false; }   // frame() fades it out
    /// The phone cannot get a location: the dot stays where it is and turns grey until the next location.
    pub fn lost(&mut self) { self.lost = true; }

    /// New location: x, y = place in the world (0..1, any map projection the caller uses), metres = how far off it may be.
    pub fn location(&mut self, now: f64, x: f64, y: f64, metres: f64) {
        if !(x.is_finite() && y.is_finite() && metres.is_finite()) { return; }
        let jump = !self.shown || (x - self.x.to).hypot(y - self.y.to) > 2.5e-5;   // first fix, or about 1 km: no glide
        let time = if jump { 0.0 } else { (now - self.fixed_at).clamp(0.0, 1.0) };
        self.x.go(now, x, time, linear);
        self.y.go(now, y, time, linear);
        self.metres.go(now, metres.max(0.0), time, linear);
        if jump { self.ring = None; }
        if self.lost && self.cone.to > 0.0 { self.cone = Move { from: 0.0, to: 1.0, start: now, time: 0.5 }; }   // the wedge comes back
        if !self.shown { self.seen.go(now, 1.0, FADE_S, linear); }
        self.lost = false;
        self.fixed_at = now;
        self.shown = true;
    }

    /// Compass: degrees clockwise from north and how far off it may be; accuracy < 0 = no compass, the wedge fades out.
    pub fn heading(&mut self, now: f64, degrees: f64, accuracy: f64) {
        let visible = degrees.is_finite() && accuracy >= 0.0;
        if visible {
            let first = self.cone.to == 0.0 && !self.cone.running(now);
            let shown = self.heading.at(now, ease);
            let to = shown + (degrees - shown + 180.0).rem_euclid(360.0) - 180.0;   // the short way round
            self.heading.go(now, to, if first { 0.0 } else { 0.25 }, ease);
            let half = accuracy.clamp(20.0, 90.0);
            if half != self.half_angle.to { self.half_angle.go(now, half, if first { 0.0 } else { 0.25 }, ease); }
        }
        let to = visible as u32 as f64;
        if to != self.cone.to { self.cone.go(now, to, 0.5, linear); }
    }

    /// Triangles of this frame. None = nothing to show; else (x, y in the world, seconds until the picture changes by itself).
    pub fn frame(&mut self, now: f64, v: &View) -> Option<(f64, f64, f64)> {
        self.out.clear();
        if !self.shown && self.seen.to > 0.0 { self.seen.go(now, 0.0, FADE_S, linear); }
        let seen = self.seen.at(now, linear);
        if !self.shown && seen <= 0.0 || !(v.points_per_m > 0.0 && v.density > 0.0) { return None; }
        if self.shadow.is_empty() { self.shadow = disc_shadow(5.0); }   // blur 10 = Gaussian 5
        let metres = self.metres.at(now, linear);
        let radius = (metres * v.points_per_m).max(DOT_R);
        let want = (radius >= RING_FROM_R && metres >= RING_FROM_M) as u32 as f64;
        match &mut self.ring {
            None => self.ring = Some(Move { from: want, to: want, start: now, time: 0.0 }),
            Some(m) if m.to != want => m.go(now, want, 1.0, linear),   // Apple: 0.25 s + 0.75 s x change / limit; no limit set = 1 s
            _ => {}
        }
        let change = self.ring.unwrap();
        let grown = change.at(now, linear);
        let ring_r = lerp(DOT_R, radius, ease(grown));
        let swap = (20.0 / (radius - DOT_R).max(1.0)).clamp(0.15, 0.4);   // the two trade places early, while the ring is small
        let ring = (grown / swap).min(1.0);
        let dot = 1.0 - ring;

        let flat = 1.0 - v.pitch.cos();
        let mut pen = Pen { out: &mut self.out, density: v.density, squash: v.pitch.cos() };
        let tint = if self.lost { LOST } else { TINT };
        let cone = if self.lost { 0.0 } else { self.cone.at(now, linear) };
        if cone > 0.002 {
            let mid = self.heading.at(now, ease).to_radians() - v.bearing;
            let half = self.half_angle.at(now, ease).to_radians();
            if dot > 0.002 {
                let a = |r: f64| { let t = r / CONE_R; if t < 0.5 { lerp(0.8, 0.25, t * 2.0) } else { lerp(0.25, 0.0, t * 2.0 - 1.0) } };
                let stops = [DOT_R - 1.0, CONE_R / 2.0, CONE_R].map(|r| (r, a(r) * cone * dot));
                pen.fade(0.0, &stops, TINT, mid - half, mid + half);
            }
            if ring > 0.002 {
                let end = ring_r + CONE_PAST_RING;
                pen.fade(0.0, &[(ring_r * 0.45, 0.0), (ring_r, 0.28 * cone * ring), (end, 0.0)], TINT, mid - half, mid + half);
            }
        }
        if ring > 0.002 {
            let shade = lerp(0.06, 0.5, flat);
            let blur = |d: f64| 0.5 * (libm_erf((d + 2.0) / (4.0 * std::f64::consts::SQRT_2)) - libm_erf((d - 2.0) / (4.0 * std::f64::consts::SQRT_2)));
            let stops: Vec<(f64, f64)> = (-6..=6).map(|k| 2.0 * k as f64).filter(|d| ring_r + d > 0.0).map(|d| (ring_r + d, blur(d) * shade * ring)).collect();
            pen.fade(1.0, &stops, BLACK, 0.0, std::f64::consts::TAU);
            pen.disc(0.0, ring_r, tint, if self.lost { 0.2 } else { 0.14 } * ring);
            pen.band(ring_r - 1.5, 3.0, WHITE, ring);
        }
        if dot > 0.002 {
            let near = 1.0 - (v.camera_m.clamp(1440.0, 23000.0) - 1440.0) / 21560.0;
            let height = flat * 12.0 * near;
            let dark = lerp(0.25, 0.5, flat) * dot;
            let stops: Vec<(f64, f64)> = self.shadow.iter().enumerate().map(|(d, s)| (d as f64, s * dark)).collect();
            pen.fade(1.0 + 2.0 * flat, &stops, BLACK, 0.0, std::f64::consts::TAU);
            if height > 0.05 && dot > 0.99 { pen.coin_side(height); }
            pen.disc(-height, DOT_R, WHITE, dot);
            let step = if self.lost { 10 } else { pulse_step(now) };
            pen.disc(-height, CENTRE_R * (0.8125 + 0.1875 * step as f64 / 10.0), tint, dot);
        }
        if seen < 1.0 { for p in self.out.iter_mut() { p.rgba = u32::from_le_bytes(p.rgba.to_le_bytes().map(|c| (c as f64 * seen).round() as u8)); } }
        // When to draw again: fades every frame, the wedge 30 times a second (Apple's rate), a glide when it has gone a quarter pixel (GPS
        // jitter while standing still must not keep the whole map redrawing), and the next pulse step.
        let mut wait = f64::INFINITY;
        if self.seen.running(now) || change.running(now) || !self.lost && self.cone.running(now) { wait = 0.0; }
        if !self.lost && (self.heading.running(now) || self.half_angle.running(now)) { wait = wait.min(1.0 / 30.0); }
        let pixels_per_world = v.points_per_m * v.density * 40075016.686 * self.y_cos();
        let mut glide = |m: &Move, scale: f64| if m.running(now) {
            let pixels = (m.to - m.from).abs() * scale;
            let left = m.start + m.time - now;
            wait = wait.min(if pixels > 0.25 { (0.25 * m.time / pixels).min(left) } else { left });
        };
        glide(&self.x, pixels_per_world);
        glide(&self.y, pixels_per_world);
        if ring > 0.0 { glide(&self.metres, v.points_per_m * v.density); }
        if dot > 0.002 && !self.lost {
            let step = pulse_step(now);
            wait = wait.min((1..=300).map(|i| i as f64 * 0.005).find(|d| pulse_step(now + d) != step).unwrap_or(1.0));
        }
        Some((self.x.at(now, linear), self.y.at(now, linear), wait))
    }
    /// Ground metres shrink with the cosine of the latitude on the Mercator map.
    fn y_cos(&self) -> f64 { 1.0 / ((0.5 - self.y.to) * std::f64::consts::TAU).cosh() }
    pub fn triangles(&self) -> &[Vertex] { &self.out }
}

/// Error function (Abramowitz and Stegun 7.1.26, good to 1.5e-7).
fn libm_erf(x: f64) -> f64 {
    let t = 1.0 / (1.0 + 0.3275911 * x.abs());
    let p = t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))));
    (1.0 - p * (-x * x).exp()) * x.signum()
}

// ---- C door (app/src/main/cpp/puck.cpp) ----
#[no_mangle]
pub extern "C" fn puck_new() -> *mut Puck { Box::into_raw(Box::default()) }
/// # Safety
/// `p` comes from puck_new and is used by one thread at a time (all functions below).
#[no_mangle]
pub unsafe extern "C" fn puck_hide(p: *mut Puck) { (*p).hide() }
/// # Safety
/// See puck_hide.
#[no_mangle]
pub unsafe extern "C" fn puck_lost(p: *mut Puck) { (*p).lost() }
/// # Safety
/// See puck_hide.
#[no_mangle]
pub unsafe extern "C" fn puck_location(p: *mut Puck, now: f64, x: f64, y: f64, metres: f64) { (*p).location(now, x, y, metres) }
/// # Safety
/// See puck_hide.
#[no_mangle]
pub unsafe extern "C" fn puck_heading(p: *mut Puck, now: f64, degrees: f64, accuracy: f64) { (*p).heading(now, degrees, accuracy) }
/// false = nothing to show. `place` gets x, y and the seconds until the picture changes by itself.
/// # Safety
/// See puck_hide; the triangles live until the next call.
#[no_mangle]
pub unsafe extern "C" fn puck_frame(p: *mut Puck, now: f64, view: *const View, place: *mut [f64; 3], triangles: *mut *const Vertex, count: *mut usize) -> bool {
    let Some((x, y, wait)) = (*p).frame(now, &*view) else { return false };
    *place = [x, y, wait];
    let t = (*p).triangles();
    *triangles = t.as_ptr(); *count = t.len();
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    fn view(ppm: f64) -> View { View { points_per_m: ppm, bearing: 0.0, pitch: 0.0, camera_m: 1000.0, density: 3.0 } }
    fn reach(p: &Puck, blue: bool) -> f32 { p.triangles().iter().filter(|v| (v.rgba == 0xffff8800) == blue).map(|v| v.x.hypot(v.y)).fold(0.0, f32::max) }
    #[test] fn pulse_has_ten_steps_and_takes_three_seconds() {
        assert_eq!((pulse_step(0.0), pulse_step(1.4999), pulse_step(1.5), pulse_step(2.9999), pulse_step(3.0)), (1, 10, 10, 1, 1));
        let steps: Vec<u32> = (0..1500).map(|i| pulse_step(i as f64 * 0.001)).collect();
        assert!(steps.windows(2).all(|w| w[1] == w[0] || w[1] == w[0] + 1));
    }
    #[test] fn the_dot_has_apples_sizes() {
        let mut p = Puck::default();
        p.location(-1.0, 0.3, 0.4, 5.0);
        let (x, y, wait) = p.frame(1.499, &view(0.27)).unwrap();
        assert_eq!((x, y), (0.3, 0.4));
        assert!((reach(&p, true) - 24.5).abs() < 0.01, "{}", reach(&p, true));   // 16 pt across at 3 px per pt, plus half a pixel
        p.frame(0.0, &view(0.27)).unwrap();
        assert!((reach(&p, true) - 19.95 - 0.5).abs() < 0.2);                      // 13.3 pt
        assert!(wait > 0.0 && wait < 1.0);
    }
    #[test] fn ring_only_when_big_on_screen_and_really_vague() {
        // The recording of the real app: about 3.7 m per point, 65 m = dot, 200 m = ring.
        let ring = |m: f64, ppm: f64| { let mut p = Puck::default(); p.location(0.0, 0.5, 0.5, m); p.frame(0.0, &view(ppm)); p.ring.unwrap().to == 1.0 };
        assert!(!ring(65.0, 0.27) && ring(200.0, 0.27));
        assert!(!ring(14.0, 5.0) && ring(15.0, 5.0));
    }
    #[test] fn dot_and_ring_trade_places_within_a_second() {
        let mut p = Puck::default();
        p.location(0.0, 0.5, 0.5, 5.0); p.frame(0.0, &view(0.27));
        p.location(10.0, 0.5, 0.5, 200.0);
        for i in 0..=40 { p.frame(10.0 + i as f64 * 0.05, &view(0.27)); }
        assert_eq!(p.ring.unwrap().at(12.0, linear), 1.0);
        assert!((reach(&p, false) / 3.0 - (54.0 + 12.0 + 1.0)).abs() < 0.5);   // ring 54 pt + its shadow
        assert!(p.frame(13.0, &view(0.27)).unwrap().2.is_infinite());          // the ring does not pulse: no more frames
    }
    #[test] fn glides_to_the_next_fix_and_jumps_when_far() {
        let mut p = Puck::default();
        p.location(0.0, 0.5, 0.5, 5.0); p.location(1.0, 0.500001, 0.5, 5.0);
        assert!((p.frame(1.5, &view(1.0)).unwrap().0 - 0.5000005).abs() < 1e-12);
        p.location(3.0, 0.6, 0.5, 5.0);
        assert_eq!(p.frame(3.0, &view(1.0)).unwrap().0, 0.6);
    }
    #[test] fn standing_still_draws_only_the_pulse() {
        let mut p = Puck::default();
        p.location(0.0, 0.5, 0.5, 5.0);
        let (mut frames, mut now, mut fix) = (0, 0.0, 1.0);
        while now < 30.0 {   // a fix every second, each a few centimetres away
            let wait = p.frame(now, &view(0.27)).unwrap().2.max(1.0 / 60.0);
            frames += 1;
            now += wait;
            if now >= fix { now = fix; p.location(fix, 0.5 + 2e-9 * (fix as i64 % 3) as f64, 0.5, 5.0); fix += 1.0; }
        }
        assert!(frames < 30 * 10, "{frames} frames in 30 s");
        // Moving at 15 m/s close up needs smooth frames.
        p.location(30.5, 0.5, 0.5, 5.0); p.location(31.5, 0.5 + 3.7e-7, 0.5, 5.0);
        assert!(p.frame(31.6, &view(4.0)).unwrap().2 < 1.0 / 60.0);
    }
    #[test] fn wedge_turns_the_short_way_and_fades() {
        let mut p = Puck::default();
        p.location(0.0, 0.5, 0.5, 5.0);
        p.heading(0.0, 350.0, 5.0);
        assert_eq!(p.half_angle.to, 20.0);
        p.heading(2.0, 10.0, 60.0);
        assert!((p.heading.to - p.heading.from - 20.0).abs() < 1e-9 && p.half_angle.to == 60.0);
        p.heading(3.0, 10.0, -1.0);
        assert!((p.cone.at(3.25, linear) - 0.5).abs() < 1e-9 && p.cone.at(4.0, linear) == 0.0);
    }
    #[test] fn without_a_location_it_is_grey_and_still() {
        let mut p = Puck::default();
        p.location(0.0, 0.5, 0.5, 5.0); p.heading(0.0, 0.0, 5.0);
        let has = |p: &Puck, rgba: u32| p.triangles().iter().any(|v| v.rgba == rgba);
        p.frame(5.0, &view(0.27)); let with_wedge = p.triangles().len();
        assert!(has(&p, 0xffff8800) && !has(&p, 0xff938e8e));
        p.lost();
        assert!(p.frame(6.0, &view(0.27)).unwrap().2.is_infinite());   // no pulse: no frames of its own
        assert!(!has(&p, 0xffff8800) && has(&p, 0xff938e8e) && p.triangles().len() < with_wedge);
        p.location(20.0, 0.5, 0.5, 5.0); p.frame(21.0, &view(0.27));
        assert!(has(&p, 0xffff8800) && !has(&p, 0xff938e8e) && p.triangles().len() == with_wedge);
    }
    #[test] fn it_fades_in_and_out() {
        let mut p = Puck::default();
        let most = |p: &Puck| p.triangles().iter().map(|v| v.rgba >> 24).max().unwrap_or(0);
        p.location(0.0, 0.5, 0.5, 5.0);
        assert_eq!(p.frame(0.125, &view(0.27)).unwrap().2, 0.0);
        assert!((most(&p) as i32 - 128).abs() < 2);
        p.frame(1.0, &view(0.27)); assert_eq!(most(&p), 255);
        p.hide(); assert!(p.frame(2.0, &view(0.27)).is_some());
        p.frame(2.125, &view(0.27)); assert!((most(&p) as i32 - 128).abs() < 2);
        assert!(p.frame(2.3, &view(0.27)).is_none());
    }
    #[test] fn hidden_or_bad_input_shows_nothing() {
        let mut p = Puck::default();
        assert!(p.frame(0.0, &view(1.0)).is_none());
        p.location(0.0, f64::NAN, 0.5, 5.0);
        assert!(p.frame(0.0, &view(1.0)).is_none());
        p.location(0.0, 0.5, 0.5, 5.0); p.hide();
        assert!(p.frame(0.0, &view(1.0)).is_none());
    }
}
