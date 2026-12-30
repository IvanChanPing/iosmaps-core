// Checks the hiking readers on real, unpacked tile parts: contour_dump lines <161 or 164> ... | contour_dump points <161 or 164> (all points, to compare
// with renderer-core/tmesh.cpp) | contour_dump areas <168> <169>
use navcam::{contours, regions};
fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let file = |i: usize| std::fs::read(&a[i]).unwrap();
    match a[0].as_str() {
        "points" => for (i, s) in contours::read(&file(1)).expect("not readable").shape.strips.iter().enumerate() { for p in s { println!("{i} {} {} {}", p[0], p[1], p[2]); } },
        "areas" => for r in regions::read(&file(1), &file(2)).expect("not readable") {
            let all = || r.polygons.iter().flatten().flatten();
            let edge = |f: fn(f32, f32) -> f32, axis: usize, from: f32| all().map(|p| p[axis]).fold(from, f);
            println!("what {} kind {} id {} rings {:?} x {:.3}..{:.3} y {:.3}..{:.3}", r.what, r.kind, r.id, r.polygons.iter().map(|p| p.iter().map(|r| r.len()).collect::<Vec<_>>()).collect::<Vec<_>>(),
                     edge(f32::min, 0, 9.0), edge(f32::max, 0, -9.0), edge(f32::min, 1, 9.0), edge(f32::max, 1, -9.0));
        },
        _ => for i in 1..a.len() {
            let c = contours::read(&file(i)).expect("not readable");
            println!("{}: feet {} bold every {} lines {} strips {} looks {} heights {:?}..{:?}", a[i], c.feet, c.bold_every, c.heights.len(), c.shape.strips.len(), c.looks.len(), c.heights.iter().min(), c.heights.iter().max());
        },
    }
}
