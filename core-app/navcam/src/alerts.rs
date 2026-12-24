//! alerts: which of Apple's traffic alerts shows now during a drive ("Crash Ahead", "Change route to save 12 min?"; owner 2026-12-24).
//! Apple sends every alert with the stretch where it may show, how long, and how important it is; this picks one at a time.
//! Used by nav_session.cpp (nav_alerts.hpp) on the trip thread. Pure logic, no clock of its own.
//!
//! Read from Apple's code (Navigation, iOS 24B156, MNTrafficIncidentAlertUpdater): an alert is due while the car is inside its stretch
//! (showTriggerPoint .. hideTriggerPoint), the most important first; one that is due waits when a more important one starts within its
//! minimum time plus the pause between two (_nextAlert 0x1cdfe442c). It goes at the end of its stretch or when its bar has run out
//! (_updateActiveAlertForLocation 0x1cdfe4aa8). OURS: a shown alert is not replaced by a more important one before it goes, and one that
//! was shown does not come back during the trip.

/// Distances are metres left to the end of the route; times are seconds.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Alert { pub key: u64, pub show: f64, pub hide: f64, pub seconds: f64, pub min_seconds: f64, pub pause: f64, pub priority: u32 }

#[derive(Default)]
pub struct Alerts { list: Vec<Alert>, shown: Vec<u64>, active: Option<(Alert, f64)>, quiet_until: f64 }

impl Alerts {
    /// The alerts of a new reply or a new route. The one on screen stays until its own time is over.
    pub fn set(&mut self, list: &[Alert]) { self.list = list.iter().copied().filter(|a| a.key != 0 && a.show.is_finite() && a.hide.is_finite()).collect(); }
    /// The alert to show now, 0 = none. left: metres to the end of the route, speed in m/s.
    pub fn update(&mut self, now: f64, left: f64, speed: f64) -> u64 {
        if let Some((a, since)) = self.active {
            if left > a.hide && now - since < a.seconds { return a.key; }
            self.close(now);
        }
        if now < self.quiet_until { return 0; }
        let fresh = |a: &&Alert| !self.shown.contains(&a.key);
        let due = self.list.iter().filter(fresh).filter(|a| left <= a.show && left > a.hide)
            .max_by(|a, b| a.priority.cmp(&b.priority).then(a.hide.total_cmp(&b.hide))).copied();   // equal: the nearer one
        let Some(a) = due else { return 0 };
        let soon = left - speed.max(0.0) * (a.min_seconds + a.pause);
        if self.list.iter().filter(fresh).any(|b| b.priority > a.priority && b.show < left && b.show >= soon) { return 0; }
        self.shown.push(a.key);
        self.active = Some((a, now));
        a.key
    }
    /// The card is gone (X, a button, or its time is over).
    pub fn close(&mut self, now: f64) { if let Some((a, _)) = self.active.take() { self.quiet_until = now + a.pause; } }
}

/// # Safety
/// Free with alerts_free.
#[no_mangle]
pub unsafe extern "C" fn alerts_new() -> *mut Alerts { Box::into_raw(Box::default()) }
/// # Safety
/// a from alerts_new; list = count alerts.
#[no_mangle]
pub unsafe extern "C" fn alerts_set(a: *mut Alerts, list: *const Alert, count: usize) {
    if let Some(a) = a.as_mut() { a.set(if list.is_null() { &[] } else { std::slice::from_raw_parts(list, count) }); }
}
/// # Safety
/// a from alerts_new.
#[no_mangle]
pub unsafe extern "C" fn alerts_update(a: *mut Alerts, now: f64, left: f64, speed: f64) -> u64 { a.as_mut().map_or(0, |a| a.update(now, left, speed)) }
/// # Safety
/// a from alerts_new.
#[no_mangle]
pub unsafe extern "C" fn alerts_close(a: *mut Alerts, now: f64) { if let Some(a) = a.as_mut() { a.close(now); } }
/// # Safety
/// a from alerts_new or null, not used afterwards.
#[no_mangle]
pub unsafe extern "C" fn alerts_free(a: *mut Alerts) { if !a.is_null() { drop(Box::from_raw(a)); } }

#[cfg(test)]
mod tests {
    use super::*;
    fn alert(key: u64, show: f64, hide: f64, priority: u32) -> Alert { Alert { key, show, hide, seconds: 20.0, min_seconds: 15.0, pause: 10.0, priority } }
    #[test] fn shows_in_its_stretch_for_twenty_seconds_once() {   // numbers of the real A-2 alert
        let mut q = Alerts::default();
        q.set(&[alert(7, 17050.0, 14309.0, 56)]);
        assert_eq!(q.update(0.0, 17100.0, 30.0), 0);
        assert_eq!(q.update(2.0, 17040.0, 30.0), 7);
        q.set(&[alert(7, 17000.0, 14309.0, 56)]);   // the next reply names it again
        assert_eq!(q.update(21.0, 16500.0, 30.0), 7);
        assert_eq!(q.update(22.5, 16450.0, 30.0), 0);
        assert_eq!(q.update(60.0, 15000.0, 30.0), 0);
    }
    #[test] fn goes_when_the_incident_is_reached() {
        let mut q = Alerts::default();
        q.set(&[alert(7, 1000.0, 900.0, 56)]);
        assert_eq!(q.update(0.0, 950.0, 30.0), 7);
        assert_eq!(q.update(2.0, 890.0, 30.0), 0);
    }
    #[test] fn the_important_one_first_then_a_pause() {
        let mut q = Alerts::default();
        q.set(&[alert(1, 5000.0, 1000.0, 56), alert(2, 5000.0, 1000.0, 90)]);
        assert_eq!(q.update(0.0, 4900.0, 20.0), 2);
        q.close(5.0);
        assert_eq!(q.update(6.0, 4800.0, 20.0), 0);
        assert_eq!(q.update(15.0, 4700.0, 20.0), 1);
    }
    #[test] fn waits_for_a_more_important_one_that_starts_soon() {
        let mut q = Alerts::default();
        q.set(&[alert(1, 5000.0, 1000.0, 56), alert(2, 4600.0, 1000.0, 90)]);
        assert_eq!(q.update(0.0, 5000.0, 20.0), 0);      // 25 s at 20 m/s reach 4500
        assert_eq!(q.update(20.0, 4600.0, 20.0), 2);
        let mut q = Alerts::default();
        q.set(&[alert(1, 5000.0, 1000.0, 56), alert(2, 4000.0, 1000.0, 90)]);
        assert_eq!(q.update(0.0, 5000.0, 20.0), 1);
    }
}
