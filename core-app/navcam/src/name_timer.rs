//! name_timer: when the names on the map are laid out again (owner 2026-12-25: "phone also heats up while running maps"; the phone log showed
//! 87 layouts a second on a moving map). Called every picture by app/src/main/cpp/vk_renderer.cpp drawTiles; between two layouts the placed
//! names move and turn with the map (label_gpu.cpp draw).
//!
//! Read from VectorKit 24B156, md::LabelManager::layout 0x1b65083e8: a change starts a timer unless one runs already, the names are laid out
//! when it fires. updateIntervalInMs 0x1b6677124 = 100 ms while browsing (table 0x1b7739930). OURS: 100 ms on a trip too, which entry of the
//! table iOS uses there is not known; and what cannot wait (new tiles, another screen size) is laid out at once.

const INTERVAL: f64 = 0.1;

/// `since`: when the running timer started, negative = none runs. True = lay the names out in this picture.
fn due(since: &mut f64, changed: bool, at_once: bool, now: f64) -> bool {
    if !at_once {
        if *since < 0.0 {
            if changed { *since = now; }
            return false;
        }
        if now - *since < INTERVAL { return false; }
    }
    *since = -1.0;
    true
}

/// # Safety
/// `since` points to a number only this caller uses, -1 at the start.
#[no_mangle]
pub unsafe extern "C" fn name_layout_due(since: *mut f64, changed: bool, at_once: bool, now: f64) -> bool {
    since.as_mut().map_or(true, |s| due(s, changed, at_once, now))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test] fn a_moving_map_lays_names_out_eight_to_nine_times_a_second() {
        let mut s = -1.0;
        let n = (0..900).filter(|i| due(&mut s, true, false, *i as f64 / 90.0)).count();   // 10 seconds at 90 pictures a second
        assert!((900 / 11..=900 / 10).contains(&n), "{n}");   // 100 ms = 9 pictures, or 10 by rounding, and the next change starts the next wait
    }
    #[test] fn the_last_change_is_never_forgotten_and_a_still_map_rests() {
        let mut s = -1.0;
        assert!(!due(&mut s, true, false, 5.0) && s == 5.0);
        assert!(!due(&mut s, false, false, 5.05));
        assert!(due(&mut s, false, false, 5.11) && s < 0.0);
        assert!((0..100).all(|i| !due(&mut s, false, false, 5.2 + i as f64)) && s < 0.0);
    }
    #[test] fn what_cannot_wait_goes_at_once_and_ends_the_wait() {
        let mut s = -1.0;
        assert!(due(&mut s, true, true, 1.0) && s < 0.0);
        assert!(!due(&mut s, true, false, 1.01));
        assert!(due(&mut s, true, true, 1.02) && s < 0.0);
        assert!(!due(&mut s, false, false, 1.2));
    }
    #[test] fn a_long_gap_between_pictures_does_not_lose_the_layout() {
        let mut s = -1.0;
        assert!(!due(&mut s, true, false, 0.0));   // a timer started at zero counts as running
        assert!(due(&mut s, true, false, 30.0));
    }
}
