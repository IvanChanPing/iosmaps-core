use super::*;
const LAT: f64 = 40.7;
fn line(pts: &[(f64, f64)]) -> Vec<[f64; 2]> {   // (east m, north m), densified to 10 m
    let mut out = Vec::new();
    for w in pts.windows(2) {
        let n = ((w[1].0 - w[0].0).hypot(w[1].1 - w[0].1) / 10.0).ceil().max(1.0) as usize;
        for k in 0..n { let t = k as f64 / n as f64; out.push((w[0].0 + (w[1].0 - w[0].0) * t, w[0].1 + (w[1].1 - w[0].1) * t)); }
    }
    out.push(*pts.last().unwrap());
    out.iter().map(|(e, n)| [LAT + (n / EARTH).to_degrees(), -74.0 + (e / (EARTH * LAT.to_radians().cos())).to_degrees()]).collect()
}
fn input(cam: &NavCam, along: f64, step: usize) -> Input {
    let p = cam.at(along); let q = cam.at(along + 5.0);
    Input { lat: p.0, lng: p.1, course: bearing(p, q), along, to_maneuver: cam.end_of(step) - along, step: step as i32, width: 412.0, height: 915.0,
        top: 170.0, bottom: 150.0, half_puck: 26.0, zoom_ios: 17.0, ..Default::default() }
}
/// 3000 m north, right turn (type 2), 2000 m east, arrive (type 18).
fn town(freeway: bool) -> NavCam {
    let l = line(&[(0.0, 0.0), (0.0, 3000.0), (2000.0, 3000.0)]);
    let f = freeway as u8;
    let s = [Step { end_index: 0, maneuver: 17, meters: 0.0, ends_on_freeway: 0, to_freeway: f },
        Step { end_index: 300, maneuver: if freeway { 30 } else { 2 }, meters: 3000.0, ends_on_freeway: f, to_freeway: 0 }, Step { end_index: 500, maneuver: 18, meters: 2000.0, ..Default::default() }];
    NavCam::new(&l, &s, &[])
}
fn settle(cam: &mut NavCam, i: Input) -> Output { let mut o = cam.update(&i).unwrap(); for _ in 0..8 { o = cam.update(&i).unwrap(); } o }
/// Independent projection: where does a ground point show for this output?
fn show(i: &Input, o: &Output, p: (f64, f64)) -> (f64, f64) {
    let (sh, ch) = o.heading.to_radians().sin_cos(); let (sp, cp) = o.pitch.to_radians().sin_cos();
    let n = (p.0 - o.center_lat).to_radians() * EARTH; let e = (p.1 - o.center_lng).to_radians() * EARTH * LAT.to_radians().cos();
    let (f, r) = (n * ch + e * sh, e * ch - n * sh);
    let eye = (-o.distance * sp, o.distance * cp);              // behind / above the target
    let (df, du) = (f - eye.0, -eye.1);
    let (depth, up) = (df * sp - du * cp, df * cp + du * sp);
    let k = i.height / 2.0 / TAN_HALF_V;
    (i.width / 2.0 + k * r / depth, i.height / 2.0 - k * up / depth)
}
#[test] fn ordinary_road_tilts_like_the_table() {
    let mut c = town(false);
    for (left, pitch, name) in [(2000.0, 58.0, "Simple.NoGroups-CurrentFar-Straight-Elevated"), (400.0, 58.0, "Simple.NoGroups-CurrentFar-Straight-Elevated"),
        (250.0, 20.0, "Simple.NoGroups-CurrentNear-Elevated"), (90.0, 0.0, "Simple.NoGroups-CurrentImmediate-Elevated"), (10.0, 0.0, "Simple.NoGroups-CurrentImmediate-Elevated")] {
        let i = input(&c, 3000.0 - left, 1); let o = settle(&mut c, i);
        assert_eq!((o.pitch, RULES[o.rule as usize].name), (pitch, name), "{left} m before the turn");
    }
}
#[test] fn freeway_uses_the_highway_cameras() {
    let mut c = town(true); let i = input(&c, 500.0, 1); let o = settle(&mut c, i);
    assert_eq!((o.pitch, RULES[o.rule as usize].name), (68.0, "HighSpeed.CurrentFar-Straight-Elevated"));
}
#[test] fn flat_mode_and_flat_stretch_never_tilt() {
    let mut c = town(false); let mut i = input(&c, 500.0, 1); i.flat = 1;
    assert!(RULES[settle(&mut c, i).rule as usize].name.ends_with("-Flat"));
    let mut c = NavCam { flat_from_to: vec![[400.0, 600.0]], ..town(false) }; let i = input(&c, 500.0, 1);
    assert_eq!(settle(&mut c, i).pitch, 0.0);
    let i = input(&c, 700.0, 1); assert_eq!(settle(&mut c, i).pitch, 58.0);
}
#[test] fn car_lands_on_its_spot_and_height_stays_in_range() {
    for fwy in [false, true] { let mut c = town(fwy);
        for left in [2500.0, 1200.0, 450.0, 300.0, 200.0, 120.0, 60.0, 15.0] {
            let i = input(&c, 3000.0 - left, 1); let o = settle(&mut c, i);
            let s = &STYLES[RULES[o.rule as usize].style[0] as usize];
            let (x, y) = show(&i, &o, (i.lat, i.lng));
            assert!((x - o.puck_x).abs() < 0.6 && (y - o.puck_y).abs() < 0.6, "car at {x},{y} wanted {},{}", o.puck_x, o.puck_y);
            let h = o.distance * o.pitch.to_radians().cos();
            assert!(h >= s.min_height - 1.0 && h <= s.max_height + 1.0, "height {h}");
            assert!(y > i.top && y < i.height - i.bottom, "car hidden at {y}");
            println!("fwy={fwy} left={left} {} pitch={} height={h:.0} car={x:.0},{y:.0}", RULES[o.rule as usize].name, o.pitch);
        }
    }
}
#[test] fn the_turn_is_visible_when_near() {
    let mut c = town(false);
    for left in [300.0, 200.0, 120.0, 60.0] {
        let i = input(&c, 3000.0 - left, 1); let o = settle(&mut c, i); let (x, y) = show(&i, &o, c.at(3000.0));
        assert!(x > 0.0 && x < i.width && y > i.top - 2.0 && y < i.height - i.bottom, "{left} m: turn at {x},{y}");
    }
}
#[test] fn curvy_road_tilts_less() {
    let mut pts = vec![(0.0, 0.0)]; for k in 1..60 { pts.push((if k % 2 == 1 { 60.0 } else { 0.0 }, k as f64 * 50.0)); }
    let l = line(&pts); let end = l.len() as i32 - 1;
    let mut c = NavCam::new(&l, &[Step { end_index: 0, maneuver: 17, ..Default::default() }, Step { end_index: end, maneuver: 1, meters: 4600.0, ..Default::default() }], &[]);
    let i = input(&c, 500.0, 1); let o = settle(&mut c, i);
    assert!(o.sinuosity > 1.25 && o.pitch < 58.0 && o.pitch > 0.0, "{o:?}");
}
#[test] fn buckets_follow_apples_limits() {
    assert_eq!([20.0, 20.1, 100.0, 180.0, 310.0, 500.0, 1300.0, 2400.0, 2401.0].map(plain_bucket), [1, 2, 2, 3, 4, 5, 6, 7, 8]);
    assert_eq!((sticky_bucket(190.0, 3), sticky_bucket(201.0, 3), sticky_bucket(201.0, 2)), (4, 3, 4));
}
#[test] fn bad_input_gives_no_camera() {
    let mut c = town(false); let mut i = input(&c, 500.0, 1); i.lat = f64::NAN; assert!(c.update(&i).is_none());
    i = input(&c, 500.0, 1); i.width = 0.0; assert!(c.update(&i).is_none());
    assert!(NavCam::new(&[], &[], &[]).update(&input(&c, 1.0, 1)).is_none());
}
