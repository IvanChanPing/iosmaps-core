//! height_probe: reads the packed numbers of a real height tile and says how smooth the ground is for each starting size of the coder.
//! Usage (build box, tiles are not in the repo): height_probe <packed numbers> <width> <height> [starting size to write as text]
use navcam::heights::probe;
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let (data, w, h) = (std::fs::read(&a[1]).unwrap(), a[2].parse::<usize>().unwrap(), a[3].parse::<usize>().unwrap());
    if let Some(k) = a.get(4) {
        for n in probe(&data, w * h, k.parse().unwrap()).expect("not readable") { print!("{n} "); }
        return;
    }
    for k in 0..9 {
        match probe(&data, w * h, k) {
            None => println!("start {k}: not readable"),
            Some(v) => {
                let down: f64 = (w..w * h).map(|i| (v[i] as f64 - v[i - w] as f64).abs()).sum::<f64>() / (w * h - w) as f64;
                let least = v.iter().min().unwrap();
                println!("start {k}: least {least} most {} mean step to the row above {down:.1}", v.iter().max().unwrap());
            }
        }
    }
}
