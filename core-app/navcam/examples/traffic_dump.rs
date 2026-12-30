//! Prints one Apple traffic tile, one row per line: `traffic_dump live|incidents|skeleton tile.bin`. Used on the build box to compare
//! src/traffic.rs with the output of Apple's own decoder (iosmaps-rea/claude-review/transit/traffic-samples).
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let tile = std::fs::read(&a[2]).expect("tile");
    if a[1] == "live" {
        for f in navcam::traffic::flows(&tile).expect("not a live tile") { println!("{} {} {} {}", f.id, f.from, f.to, f.class); }
    } else if a[1] == "incidents" {
        for i in navcam::traffic::incidents(&tile).expect("not a live tile").0 { println!("{:.7} {:.7} {} {} {} {}", i.lat, i.lon, i.kind, i.from, i.to, i.changed); }
    } else {
        for p in navcam::traffic::pieces(&tile).expect("not a skeleton tile") {
            println!("{} {} {} {} {} {} {} {} {}", p.road, p.section, p.start, p.length, p.id, p.side, p.from, p.to, p.class);
        }
    }
}
