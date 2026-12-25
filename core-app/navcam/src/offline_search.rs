//! offline_search: finds places without internet in the search file of an offline area (offline.rs keeps the files, layer 3
//! LAYER_POI_SEARCH_AND_PLACES). AppleSearch.kt asks here when Apple's server cannot be reached.
//!
//! Read from Apple's own Denver file 2026-12-25 (58,043 places; projects/iosmaps-core/JOURNAL.md, tools-notes/offline/{search,words}.py). The file is one
//! marisa-trie (crate rsmarisa); every entry is "key TAB value":
//!   "word#c" -> the places with that whole word, "word#P" -> also those with a longer word that begins so ("coo" -> Coors). Values are Roaring lists of place
//!   numbers. Words are lower case without accents and apostrophes; address words are in it too.
//!   "<number>#L" -> the place (protobuf: 1 id, 2 latitude, 3 longitude, 5 popularity, 8 {10 names {3 text}}, 13 address), "<id>#m" -> its number.
//!
//! The order of the results is OURS: name fits, then popularity against distance. How iOS ranks (its ranker_* models) is not read.
use crate::offline::{fields, Value};
use roaring::RoaringBitmap;
use rsmarisa::{Agent, Trie};
use std::io;
use std::path::Path;

/// A word like "st" while typing has thousands of places; more than this are not looked at.
const MOST: usize = 5000;

pub struct Index { trie: Trie }
pub struct Found { pub id: u64, pub score: f64, pub record: Vec<u8> }

impl Index {
    /// The file stays on disk (mmap): the Denver one is 64 MB.
    pub fn open(path: &Path) -> io::Result<Index> {
        let mut trie = Trie::new();
        trie.mmap(path.to_str().ok_or(io::ErrorKind::InvalidInput)?)?;
        Ok(Index { trie })
    }
    /// The first value of a key.
    fn value(&self, key: &str) -> Option<Vec<u8>> {
        let query = format!("{key}\t");
        let mut agent = Agent::new();
        agent.set_query_bytes(query.as_bytes());
        self.trie.predictive_search(&mut agent).then(|| agent.key().as_bytes()[query.len()..].to_vec())
    }
    fn list(&self, word: &str, kind: &str) -> Option<RoaringBitmap> { RoaringBitmap::deserialize_from(&self.value(&format!("{word}#{kind}"))?[..]).ok() }

    /// `words`: all must fit. `typing`: the last one may still be growing.
    pub fn search(&self, words: &[&str], typing: bool, near: [f64; 2]) -> Vec<Found> {
        let mut hits: Option<RoaringBitmap> = None;
        for (i, w) in words.iter().enumerate() {
            let whole = if typing && i + 1 == words.len() { None } else { self.list(w, "c") };
            let Some(l) = whole.or_else(|| self.list(w, "P")) else { return Vec::new() };
            hits = Some(match hits { Some(h) => h & l, None => l });
        }
        let asked = words.join(" ");
        hits.unwrap_or_default().iter().take(MOST).filter_map(|n| rate(self.value(&format!("{n}#L"))?, &asked, near)).collect()
    }
    pub fn place(&self, id: u64) -> Option<Vec<u8>> {
        let number: u32 = String::from_utf8(self.value(&format!("{id}#m"))?).ok()?.parse().ok()?;
        self.value(&format!("{number}#L"))
    }
}

/// Lower case, letters and digits only, one space between words: as the words in the file.
fn plain(s: &str) -> String {
    let kept: String = s.chars().filter(|c| !matches!(c, '\'' | '’')).map(|c| if c.is_alphanumeric() { c } else { ' ' }).collect();
    kept.to_lowercase().split_whitespace().collect::<Vec<_>>().join(" ")
}
fn rate(record: Vec<u8>, asked: &str, near: [f64; 2]) -> Option<Found> {
    let float = |v: &Value| if let Value::Bytes(b) = v { Some(f32::from_le_bytes((*b).try_into().ok()?) as f64) } else { None };
    let (mut id, mut lat, mut lon, mut popular, mut fits) = (0, None, None, 0.0, 0.0f64);
    for (f, v) in fields(&record)? {
        match (f, &v) {
            (1, Value::Number(n)) => id = *n,
            (2, _) => lat = float(&v),
            (3, _) => lon = float(&v),
            (5, _) => popular = float(&v).unwrap_or(0.0).max(0.0),
            (8, Value::Bytes(entity)) => for (f, v) in fields(entity)? {
                let (10, Value::Bytes(name)) = (f, v) else { continue };
                for (f, v) in fields(name)? {
                    let (3, Value::Bytes(text)) = (f, v) else { continue };
                    let name = plain(std::str::from_utf8(text).unwrap_or_default());
                    fits = fits.max(if name.starts_with(asked) { 2.0 } else if name.contains(asked) { 1.0 } else { 0.0 });
                }
            },
            _ => {}
        }
    }
    let (north, east) = ((lat? - near[0]) * 111.2, (lon? - near[1]) * 111.2 * near[0].to_radians().cos());
    let score = fits * 10.0 + popular.ln_1p() - north.hypot(east).ln_1p();
    (id != 0).then_some(Found { id, score, record })
}

/// The best `most` places of several areas, each once.
pub fn best(mut found: Vec<Found>, most: usize) -> Vec<Found> {
    found.sort_by(|a, b| b.score.total_cmp(&a.score));
    let mut seen = std::collections::HashSet::new();
    found.retain(|f| seen.insert(f.id));
    found.truncate(most);
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    /// testdata/places.marisa: three invented places in Apple's layout, written by the original C++ library (tools-notes/offline/fixture.py):
    /// 9001 Harbor Coffee (popularity 50), 9002 Coffee Harbour Inn (900), 9003 Coop Market (10).
    fn index() -> Index { Index::open(Path::new(concat!(env!("CARGO_MANIFEST_DIR"), "/testdata/places.marisa"))).unwrap() }
    fn ids(words: &[&str], typing: bool) -> Vec<u64> { best(index().search(words, typing, [41.5, -81.69]), 10).iter().map(|f| f.id).collect() }

    #[test] fn whole_words_must_all_fit() {
        assert_eq!(ids(&["harbor"], false), [9001]);
        assert_eq!(ids(&["harbor", "coffee"], false), [9001]);
        assert_eq!(ids(&["market", "coffee"], false), [0u64; 0]);
        assert_eq!(ids(&["nothing"], false), [0u64; 0]);
    }
    #[test] fn a_word_being_typed_finds_longer_ones() {
        assert_eq!(ids(&["harb"], true), [9001, 9002]);   // the name that begins so comes first, though the other one is better known
        assert_eq!(ids(&["harbor"], true), [9001]);
        assert_eq!(ids(&["coffee", "ha"], true), [9002, 9001]);
        assert_eq!(ids(&["coo"], false), [9003]);   // sent before the word was finished: still found
    }
    #[test] fn the_better_known_place_comes_first_when_both_names_fit() { assert_eq!(ids(&["coffee"], false), [9002, 9001]); }
    #[test] fn a_place_is_found_by_its_id() {
        assert_eq!(rate(index().place(9003).unwrap(), "", [41.6, -81.5]).unwrap().id, 9003);
        assert!(index().place(9004).is_none());
    }
    #[test] fn names_are_compared_like_the_words_in_the_file() { assert_eq!(plain("McDonald’s – Union  St."), "mcdonalds union st"); }
    #[test] fn the_same_place_of_two_areas_is_shown_once() {
        let mut twice = index().search(&["harbor"], false, [41.5, -81.69]);
        twice.extend(index().search(&["harbor"], false, [41.5, -81.69]));
        assert_eq!((twice.len(), best(twice, 10).len()), (2, 1));
    }
}
