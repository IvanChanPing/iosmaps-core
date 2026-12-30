//! Draws the location dot to a picture the way marks.frag does, for comparing with a screenshot of the real app (build box only).
//! puck_picture out.ppm metres points_per_m heading|- heading_accuracy pitch_degrees seconds background_rrggbb [lost]
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let n = |i: usize| a[i].parse::<f64>().unwrap();
    let bg = u32::from_str_radix(&a[8], 16).unwrap();
    let (size, mid) = (400usize, 200.0f32);
    let mut img = vec![[(bg >> 16 & 255) as f32, (bg >> 8 & 255) as f32, (bg & 255) as f32]; size * size];
    let mut p = navcam::puck::Puck::default();
    p.location(0.0, 0.5, 0.5, n(2));
    if a[4] != "-" { p.heading(0.0, n(4), n(5)); }
    if a.get(9).is_some_and(|s| s == "lost") { p.lost(); }
    let v = navcam::puck::View { points_per_m: n(3), bearing: 0.0, pitch: n(6).to_radians(), camera_m: 1000.0, density: 3.0 };
    p.frame(n(7), &v);
    for t in p.triangles().chunks_exact(3) {
        let area = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[2].x - t[0].x) * (t[1].y - t[0].y);
        if area == 0.0 { continue; }
        let lim = |f: fn(f32, f32) -> f32, g: fn(&navcam::puck::Vertex) -> f32| f(f(g(&t[0]), g(&t[1])), g(&t[2])) + mid;
        let (x0, x1, y0, y1) = (lim(f32::min, |v| v.x), lim(f32::max, |v| v.x), lim(f32::min, |v| v.y), lim(f32::max, |v| v.y));
        for py in y0.max(0.0) as usize..=(y1 as usize).min(size - 1) { for px in x0.max(0.0) as usize..=(x1 as usize).min(size - 1) {
            let (x, y) = (px as f32 + 0.5 - mid, py as f32 + 0.5 - mid);
            let w = |a: usize, b: usize| ((t[b].x - t[a].x) * (y - t[a].y) - (x - t[a].x) * (t[b].y - t[a].y)) / area;
            let k = [w(1, 2), w(2, 0), w(0, 1)];
            // Shared sides belong to one triangle only (top-left rule stand-in).
            if k.iter().any(|v| *v < 0.0) || k.iter().zip([(1, 2), (2, 0), (0, 1)]).any(|(v, (i, j))| *v == 0.0 && (t[i].y, t[i].x) > (t[j].y, t[j].x)) { continue; }
            let mix = |f: &dyn Fn(&navcam::puck::Vertex) -> f32| k[0] * f(&t[0]) + k[1] * f(&t[1]) + k[2] * f(&t[2]);
            let half = t[0].half;
            let cover = if half > 0.0 { (half - mix(&|v| v.edge).abs()).clamp(0.0, 1.0) } else { 1.0 };
            let alpha = mix(&|v| (v.rgba >> 24) as f32) / 255.0 * cover;
            for c in 0..3 { let s = mix(&|v| (v.rgba >> (8 * c) & 255) as f32) * cover; let d = &mut img[py * size + px][c]; *d = s + *d * (1.0 - alpha); }
        } }
    }
    let mut out = format!("P6 {size} {size} 255\n").into_bytes();
    for p in img { out.extend(p.map(|c| c.round() as u8)); }
    std::fs::write(&a[1], out).unwrap();
}
