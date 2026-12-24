//! Draws a transit tile: `transit_picture ch128.bin ch129.bin looks.txt pixels point slide out.ppm`. looks.txt: one row per line,
//! "width gap outline group merge_colour merge_over" in screen points. For looking at transit_layout.rs on the build box.
use navcam::transit_layout::{layout, Look};
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let net = navcam::transit::read(&std::fs::read(&a[1]).unwrap(), &std::fs::read(&a[2]).unwrap()).expect("tile");
    let looks: Vec<Look> = std::fs::read_to_string(&a[3]).unwrap().lines().map(|l| { let v: Vec<f32> = l.split(' ').map(|x| x.parse().unwrap()).collect();
        Look { width: v[0], gap: v[1], outline: v[2], group: v[3] as u32, merge_colour: v[4] as u32, merge_over: v[5] as u32, selected: 0 } }).collect();
    let (size, point, slide): (usize, f32, f32) = (a[4].parse().unwrap(), a[5].parse().unwrap(), a[6].parse().unwrap());
    let o = layout(&net, &looks, point, slide);
    let mut img = vec![244u8; size * size * 3];
    let mut order: Vec<usize> = (0..o.list.len()).collect();
    order.sort_by_key(|i| looks[o.list[*i].line as usize].group);
    for pass in [true, false] { for i in &order {
        let s = &o.list[*i];
        let k = looks[s.line as usize];
        let half = (k.width / 2.0 + if pass { k.outline } else { 0.0 }) * point;
        if pass && k.outline == 0.0 { continue; }
        let rgb = if pass { [255; 3] } else { net.lines[s.line as usize].rgb };
        let r = s.points.first as usize..(s.points.first + s.points.count) as usize;
        let p: Vec<[f32; 2]> = o.xy[2 * r.start..2 * r.end].chunks(2).map(|c| [c[0], c[1]]).collect();
        let nrm = |i: usize| -> [f32; 2] {
            let d = |a: [f32; 2], b: [f32; 2]| { let (x, y) = (b[0] - a[0], b[1] - a[1]); let l = x.hypot(y).max(1e-12); [-y / l, x / l] };
            if i == 0 { return if s.ends[..2] != [0.0; 2] { [s.ends[0], s.ends[1]] } else { d(p[0], p[1]) }; }
            if i + 1 == p.len() { return if s.ends[2..] != [0.0; 2] { [s.ends[2], s.ends[3]] } else { d(p[i - 1], p[i]) }; }
            let (u, v) = (d(p[i - 1], p[i]), d(p[i], p[i + 1]));
            let (x, y) = (u[0] + v[0], u[1] + v[1]); let l = x.hypot(y).max(1e-6); let c = (x / l * v[0] + y / l * v[1]).max(0.5);
            [x / l / c, y / l / c]
        };
        let side: Vec<[[f32; 2]; 2]> = (0..p.len()).map(|i| { let n = nrm(i); let m = o.offset[r.start + i] * point;
            [half - m, -half - m].map(|h| [(p[i][0] + n[0] * h) * size as f32, (1.0 - p[i][1] - n[1] * h) * size as f32]) }).collect();
        for w in side.windows(2) { for t in [[w[0][0], w[0][1], w[1][0]], [w[1][0], w[0][1], w[1][1]]] { triangle(&mut img, size, t, rgb); } }
    } }
    let mut f = format!("P6\n{size} {size}\n255\n").into_bytes(); f.extend(img); std::fs::write(&a[7], f).unwrap();
    println!("strips {} points {}", o.list.len(), o.offset.len());
}
fn triangle(img: &mut [u8], size: usize, t: [[f32; 2]; 3], c: [u8; 3]) {
    let e = |a: [f32; 2], b: [f32; 2], x: f32, y: f32| (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
    let lo = |k: usize| t.iter().map(|p| p[k]).fold(f32::MAX, f32::min).floor().clamp(0.0, size as f32) as usize;
    let hi = |k: usize| t.iter().map(|p| p[k]).fold(f32::MIN, f32::max).ceil().clamp(0.0, size as f32) as usize;
    for y in lo(1)..hi(1) { for x in lo(0)..hi(0) {
        let (px, py) = (x as f32 + 0.5, y as f32 + 0.5);
        let v = [e(t[0], t[1], px, py), e(t[1], t[2], px, py), e(t[2], t[0], px, py)];
        if v.iter().all(|q| *q >= 0.0) || v.iter().all(|q| *q <= 0.0) { img[3 * (y * size + x)..][..3].copy_from_slice(&c); }
    } }
}
