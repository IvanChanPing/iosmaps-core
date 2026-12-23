//! Prints one Apple transit tile: `transit_dump chapter128.bin chapter129.bin`, one row per line, then one per track piece. Used on the build
//! box to compare src/transit.rs with the output of Apple's own decoder.
fn main() {
    let a: Vec<String> = std::env::args().collect();
    let file = |i: usize| std::fs::read(&a[i]).expect("chapter");
    let t = navcam::transit::read(&file(1), &file(2)).expect("not a transit tile");
    println!("systems {} lines {} links {} sections {} points {} curves {} stations {}", t.systems.len(), t.lines.len(), t.links.len(), t.sections.len(), t.xy.len() / 2, !t.control.is_empty(), t.stations.len());
    for l in &t.lines { println!("L {} {:02x}{:02x}{:02x} {} {:?}", l.system, l.rgb[0], l.rgb[1], l.rgb[2], l.muid, l.attrs); }
    for k in &t.links {
        println!("K {:?}", k.lines);
        for s in &t.sections[k.sections.first as usize..][..k.sections.count as usize] {
            let p: Vec<String> = t.xy[2 * s.first as usize..][..2 * s.count as usize].iter().map(|v| format!("{v:.6}")).collect();
            println!("S {}", p.join(" "));
        }
    }
    for s in &t.stations { println!("N {:?} {} {} {} {}..{} {:?} {:?}", s.xy, s.muid, s.parent, s.interchange as u8, s.from, s.to, s.lines, s.attrs); }
    for x in &t.transfers { println!("W {:?} {} {} {:?}", x.attrs, x.from, x.to, x.xy); }
}
