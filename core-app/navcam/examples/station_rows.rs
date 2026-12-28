//! Prints the badge row under every station name: `station_rows systems.bin network.bin names.bin` (chapters 128, 129 and 10 of a style-37 tile).
fn main() {
    let f: Vec<Vec<u8>> = std::env::args().skip(1).map(|p| std::fs::read(p).expect("chapter")).collect();
    let text = |at: u32| String::from_utf8_lossy(f[2].get(at as usize..).unwrap_or(&[]).split(|c| *c == 0).next().unwrap_or(&[])).into_owned();
    let net = navcam::transit::read(&f[0], &f[1]).expect("not a transit tile");
    for s in &net.stations {
        let row: Vec<String> = s.row.iter().map(|l| net.lines[*l as usize].badge.map_or("-".into(), |b| b.1.map_or(format!("#{}", b.0), |t| text(t)))).collect();
        println!("{:<34} {:?} art {:?} stop there {}", s.name.map_or("-".into(), &text), row, s.row_art, s.lines.len());
    }
}
