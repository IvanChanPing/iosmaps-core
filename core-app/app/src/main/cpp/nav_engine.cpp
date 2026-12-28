// nav_engine.cpp — see nav_engine.hpp. Claude 2026-12-19: line-by-line port of NavEngine.java (iosmaps-nav-screens 84a1511);
// Java method names and comments kept so the two read side by side. Math.toRadians/toDegrees use JDK 17's constants.
#include "nav_engine.hpp"
#include <algorithm>
#include <cmath>

namespace iosmaps::core::nav {
namespace {
// ---- iOS values (REA, see header) ----
constexpr double MAX_MATCH_DISTANCE_M = 1000;      // GEORouteMatcher field 0x20 = 1000.0
constexpr double ACCURACY_PAD_M = 50;              // score = 1 - d / (acc + 50)
constexpr double COURSE_PAD_DEG = 45;              // reject when |delta| > courseAccuracy + 45
constexpr double IGNORE_ACCURACY_ABOVE_M = 200;    // driving map matcher keeps the previous match
constexpr int OFF_ROUTE_MISSES = 5;                // state 3 once the count passes 4
constexpr double MIN_REROUTE_DISTANCE_M = 25;      // MinimumDistanceBetweenReroutes
constexpr std::int64_t MIN_REROUTE_INTERVAL_MS = 3'000;     // MinimumTimeBetweenReroutes
constexpr std::size_t REROUTE_THROTTLE_COUNT = 5;          // RerouteThrottleCount
constexpr std::int64_t REROUTE_THROTTLE_WINDOW_MS = 30'000; // RerouteThrottleInterval
constexpr std::int64_t GPS_OVERDUE_MS = 3'000;             // LocationOverdueTimeoutForTunnel
constexpr double PROJECTION_EXIT_ACCURACY_M = 65;  // accept a real fix while projecting
constexpr double TUNNEL_LEAD_M = 100;              // MNTunnelLocationProjector _tunnelRanges: a tunnel counts from 100 m before it
constexpr double ARRIVAL_LEFT_ON_ROUTE_M = 10;     // GEOComposedRoute checkDrivingArrival...
constexpr double ARRIVAL_RADIUS_M = 30;
constexpr double EARTH_R = 6367000;
constexpr double PRE_ARRIVAL_REROUTE_ACCURACY_M = 50;   // MinLocationAccuracyForPreArrivalReroute
double toRadians(double d) { return d * 0.017453292519943295; }   // JDK 17 Math.toRadians
double toDegrees(double r) { return r * 57.29577951308232; }      // JDK 17 Math.toDegrees
std::int64_t javaRound(double x) { return std::int64_t(std::floor(x + 0.5)); }   // Math.round
}  // namespace

NavEngine::NavEngine(const std::vector<std::array<double, 2>>& polyline, const std::vector<int>& stepEndIndex,
                     const std::vector<double>& stepDistance, const std::vector<int>& stepSeconds, std::optional<Arrival> arrival,
                     double originSuppressM)
    : arrival_(std::move(arrival)), originSuppressM_(originSuppressM) {
    const std::size_t n = polyline.size();
    lat_.resize(n); lng_.resize(n); cum_.assign(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        lat_[i] = polyline[i][0]; lng_[i] = polyline[i][1];
        if (i > 0) cum_[i] = cum_[i - 1] + hav(lat_[i - 1], lng_[i - 1], lat_[i], lng_[i]);
    }
    total_ = n == 0 ? 0 : cum_[n - 1];
    const std::size_t s = stepEndIndex.size();
    stepEnd_.assign(s, 0); stepEndDist_.assign(s, 0.0); stepTime_ = stepSeconds;
    double acc = 0;
    for (std::size_t i = 0; i < s; ++i) {
        acc += stepDistance[i];
        const int e = stepEndIndex[i];
        if (e >= 0 && std::size_t(e) < n) { stepEnd_[i] = e; stepEndDist_[i] = cum_[std::size_t(e)]; }
        else { stepEndDist_[i] = std::min(total_, acc); stepEnd_[i] = indexAt(stepEndDist_[i]); }
        if (i > 0 && stepEndDist_[i] < stepEndDist_[i - 1]) stepEndDist_[i] = stepEndDist_[i - 1];
    }
    if (s > 0) stepEndDist_[s - 1] = std::max(stepEndDist_[s - 1], total_);
}

Status NavEngine::onFix(const Fix& f) {
    if (projecting_) {
        if (f.accuracy < 0 || f.accuracy > PROJECTION_EXIT_ACCURACY_M || f.course < 0 || f.speed < 0) return copyLast("projected-ignore-fix");
        projecting_ = false;
    }
    if (transport_ != Transport::Walk && f.accuracy > IGNORE_ACCURACY_ABOVE_M && last_) return copyLast("ignored-accuracy");
    // only an accepted fix counts as "GPS alive" (review B03: rejected fixes must not stop projection)
    lastRealMs_ = f.timeMs;
    if (f.speed >= 0) lastSpeed_ = f.speed;
    return track(&f, matcher_ ? matcher_->match(f) : match(f), false);
}

// iOS MNTunnelLocationProjector (24B156): only in a tunnel of the route, 3 s without a position. From the last real position along the route
// for as long as the silence lasts, at the times Apple expects for each stretch (not at the last speed), never past the tunnel's end.
std::optional<Status> NavEngine::onTick(std::int64_t nowMs) {
    if (transport_ == Transport::Walk) return std::nullopt;
    if (!last_ || arrived_ || !last_->onRoute || lastRealMs_ == 0 || !lastRealGood_) return std::nullopt;
    if (nowMs - lastRealMs_ < GPS_OVERDUE_MS) return std::nullopt;
    const auto in = std::find_if(tunnels_.begin(), tunnels_.end(), [&](const auto& t) { return realAlong_ >= t[0] - TUNNEL_LEAD_M && realAlong_ <= t[1]; });
    if (in == tunnels_.end()) return std::nullopt;
    const double dt = double(nowMs - lastRealMs_) / 1000.0;
    projecting_ = true;
    const double along = std::min(std::min(total_, (*in)[1]), afterSeconds(realAlong_, dt));
    Match m; m.along = along; m.seg = segAt(along); m.good = true; m.distance = 0;
    const auto p = pointAt(along); m.lat = p[0]; m.lng = p[1];
    track(nullptr, m, true);
    last_->speed = (along - realAlong_) / dt;
    return last_;
}

void NavEngine::carryOver(const NavEngine& old, NavEngine& fresh) {
    fresh.rerouteTimes_.insert(fresh.rerouteTimes_.end(), old.rerouteTimes_.begin(), old.rerouteTimes_.end());
    fresh.lastReroute_ = old.lastReroute_;
    fresh.lastSpeed_ = old.lastSpeed_;
}

void NavEngine::noteReroute(const Fix& f) {
    rerouteTimes_.push_back(f.timeMs);
    while (rerouteTimes_.size() > REROUTE_THROTTLE_COUNT) rerouteTimes_.erase(rerouteTimes_.begin());
    lastReroute_ = std::array<double, 2>{f.lat, f.lng};
}

std::optional<std::string> NavEngine::rerouteBlockedReason(const Fix& f) const {
    if (originSuppressM_ > 0 && !lat_.empty() && hav(f.lat, f.lng, lat_[0], lng_[0]) < originSuppressM_) return "too close to origin";
    if (!rerouteTimes_.empty()) {
        if (lastReroute_ && hav(f.lat, f.lng, (*lastReroute_)[0], (*lastReroute_)[1]) < MIN_REROUTE_DISTANCE_M)
            return "too close to the previous reroute location";
        if (f.timeMs - rerouteTimes_.back() < MIN_REROUTE_INTERVAL_MS) return "previous reroute is too recent";
    }
    if (rerouteTimes_.size() >= REROUTE_THROTTLE_COUNT &&
        f.timeMs - rerouteTimes_[rerouteTimes_.size() - REROUTE_THROTTLE_COUNT] < REROUTE_THROTTLE_WINDOW_MS)
        return "throttled: " + std::to_string(REROUTE_THROTTLE_COUNT) + " reroutes in " + std::to_string(REROUTE_THROTTLE_WINDOW_MS / 1000) + " s";
    return std::nullopt;
}

// GEORouteMatcher: best of the segment candidates (none when no segment is within 1000 m).
std::optional<Match> NavEngine::match(const Fix& f) const {
    const int n = int(lat_.size());
    if (n < 2) return std::nullopt;
    // from the start of the step before the previous match's step, so a match that jumped past a turn too early can
    // come back (review B18)
    const int startSeg = prevAlong_ < 0 ? 0 : std::max(0, stepStartIndex(std::max(0, prevStep_ - 1)));
    const bool useCourse = f.course >= 0 && f.courseAccuracy >= 0;   // DESIGN: Android without bearing accuracy -> no course test
    const double acc = f.accuracy >= 0 ? f.accuracy : 0;
    std::optional<Match> top[3];
    const double cosLat = std::cos(toRadians(f.lat));
    for (int i = startSeg; i < n - 1; ++i) {
        const auto q = closest(f.lat, f.lng, cosLat, i);
        const double d = hav(f.lat, f.lng, q[0], q[1]);
        if (d > MAX_MATCH_DISTANCE_M) {
            if (prevSeg_ >= 0 && i > prevSeg_) break;   // past the previous match and far away: stop
            continue;
        }
        if (useCourse) {
            const double delta = angleDiff(bearing(lat_[std::size_t(i)], lng_[std::size_t(i)], lat_[std::size_t(i + 1)], lng_[std::size_t(i + 1)]), f.course);
            if (std::abs(delta) > f.courseAccuracy + COURSE_PAD_DEG) continue;
        }
        Match m;
        m.seg = i; m.lat = q[0]; m.lng = q[1]; m.distance = d;
        m.along = cum_[std::size_t(i)] + hav(lat_[std::size_t(i)], lng_[std::size_t(i)], q[0], q[1]);
        m.score = 1 - d / (acc + ACCURACY_PAD_M);
        m.good = m.score > 0;
        for (int k = 0; k < 3; ++k) {
            if (!top[k] || m.score > top[k]->score) {
                for (int j = 2; j > k; --j) top[j] = top[j - 1];
                top[k] = m; break;
            }
        }
    }
    return top[0];
}

Status NavEngine::track(const Fix* f, const std::optional<Match>& m, bool projected) {
    Status s;
    s.projecting = projected;
    s.speed = lastSpeed_;
    if (f) {
        lastRealGood_ = m && m->good;
        if (lastRealGood_) startOffM_ = -1;
        else if (!firstFixSeen_ && m) startOffM_ = m->distance;
        firstFixSeen_ = true;
    }
    if (m && m->good) {
        misses_ = 0; offRoute_ = false;
        if (!projected) realAlong_ = m->along;
        prevAlong_ = m->along; prevSeg_ = m->seg;
        s.goodMatch = true; s.note = projected ? "projected" : "match";
    } else {
        ++misses_;
        if (misses_ >= OFF_ROUTE_MISSES) offRoute_ = true;
        s.note = !m ? "miss-none-within-1000m" : "miss";
    }
    s.misses = misses_;
    s.offRoute = offRoute_;
    s.onRoute = !offRoute_;
    // Position shown: the snapped point while on route; the raw fix once off route.
    const double along = prevAlong_ < 0 ? 0 : prevAlong_;
    if (s.onRoute || !f) {
        const auto p = pointAt(along); s.lat = p[0]; s.lng = p[1]; s.course = courseAt(along);
    } else {
        s.lat = f->lat; s.lng = f->lng; s.course = f->course >= 0 ? f->course : courseAt(along);
    }
    s.distanceFromRoute = !m ? -1 : m->distance;
    s.along = along;
    int st = 0;   // movement-driven step: the first maneuver still ahead of the car (can go back, review B18)
    while (st < int(stepEndDist_.size()) - 1 && along >= stepEndDist_[std::size_t(st)]) ++st;
    if (m && m->good && m->step >= 0) shownStep_ = std::min(m->step, int(stepEndDist_.size()) - 1);
    if (matcher_ && !projected && !stepEndDist_.empty()) st = shownStep_;   // Apple changes the step some metres after the turn
    prevStep_ = st;
    s.step = st;
    s.toManeuver = stepEndDist_.empty() ? 0 : std::max(0.0, stepEndDist_[std::size_t(st)] - along);
    s.remaining = std::max(0.0, total_ - along);
    s.remainingSec = remainingSeconds(along, st);
    if (f && offRoute_ && !arrived_) {
        auto why = rerouteBlockedReason(*f);
        if (!why && startOffM_ >= 0 && m && m->distance <= startOffM_ + std::max(ACCURACY_PAD_M, f->accuracy))
            why = "off the road network, not moving away from the route start";
        // iOS _handleOffRouteForLocation: in the pre-arrival region no reroute unless accuracy < 50 m
        // (MinLocationAccuracyForPreArrivalReroute). DESIGN: pre-arrival region = within the server's arrival gate distance.
        if (!why && arrival_ && arrival_->gateDistance >= 0 && s.remaining <= arrival_->gateDistance &&
            (f->accuracy < 0 || f->accuracy >= PRE_ARRIVAL_REROUTE_ACCURACY_M))
            why = "pre-arrival and accuracy " + std::to_string(javaRound(f->accuracy)) + " m >= 50 m";
        s.wantsReroute = !why;
        if (why) s.note = "reroute-blocked: " + *why;
    }
    if (!arrived_ && f && arrivedAt(*f, s)) arrived_ = true;
    s.arrived = arrived_;
    if (arrived_) { s.wantsReroute = false; if (s.note.rfind("arrived", 0) != 0) s.note = "arrived"; }
    last_ = s;
    return s;
}

// _MNArrivalUpdaterState _checkForArrival order: (1) nothing before the gate distance; (2) on route: within
// endOfRouteDistance of the end; (3) regions: action 2 counts on route, action 3 off route (fix grown by its accuracy);
// (4) on route, arrival points are skipped; off route: within a point's radius.
bool NavEngine::arrivedAt(const Fix& f, Status& s) const {
    if (arrival_ && (arrival_->endOfRouteDistance >= 0 || !arrival_->points.empty() || !arrival_->boxes.empty())) {
        const Arrival& a = *arrival_;
        if (a.gateDistance >= 0 && s.remaining > a.gateDistance) return false;
        if (a.endOfRouteDistance >= 0 && s.onRoute && s.remaining <= a.endOfRouteDistance) { s.note = "arrived-end-of-route-distance"; return true; }
        const double grow = f.accuracy > 0 ? f.accuracy : 0;
        const double dLat = grow / 111'320.0, dLng = grow / (111'320.0 * std::max(0.01, std::cos(toRadians(f.lat))));
        for (const auto& b : a.boxes) {
            const bool counts = s.onRoute ? b[4] == 2 : b[4] == 3;
            if (counts && f.lat >= b[0] - dLat && f.lat <= b[2] + dLat && f.lng >= b[1] - dLng && f.lng <= b[3] + dLng) {
                s.note = "arrived-arrival-region"; return true;
            }
        }
        if (s.onRoute) return false;
        for (const auto& p : a.points) if (hav(f.lat, f.lng, p[0], p[1]) <= p[2]) { s.note = "arrived-arrival-point"; return true; }
        return false;
    }
    const double left = s.remaining + (s.onRoute ? 0 : std::max(0.0, s.distanceFromRoute));
    if (left < ARRIVAL_LEFT_ON_ROUTE_M) { s.note = "arrived-left-on-route"; return true; }
    const std::size_t n = lat_.size();
    if (n > 0 && hav(f.lat, f.lng, lat_[n - 1], lng_[n - 1]) <= ARRIVAL_RADIUS_M) { s.note = "arrived-radius"; return true; }
    return false;
}

// Time left: the rest of the current step's time (by distance share) plus every later step's time.
double NavEngine::remainingSeconds(double along, int st) const {
    if (stepTime_.empty()) return 0;
    double sec = 0;
    const double start = st == 0 ? 0 : stepEndDist_[std::size_t(st - 1)], len = stepEndDist_[std::size_t(st)] - start;
    const double frac = len <= 0 ? 0 : std::max(0.0, std::min(1.0, (stepEndDist_[std::size_t(st)] - along) / len));
    sec += stepTime_[std::size_t(st)] * frac;
    for (std::size_t i = std::size_t(st) + 1; i < stepTime_.size(); ++i) sec += stepTime_[i];
    return sec;
}

// Where the route's own times put you after so many seconds. A step's finer times are stretched to its length and its current time.
double NavEngine::afterSeconds(double along, double seconds) const {
    for (std::size_t i = 0; i < stepTime_.size(); ++i) {
        const double start = i == 0 ? 0 : stepEndDist_[i - 1], length = stepEndDist_[i] - start;
        if (length <= 0 || stepEndDist_[i] <= along) continue;
        std::vector<std::array<double, 2>> parts;
        if (i < timeParts_.size()) parts = timeParts_[i];
        double metres = 0, took = 0;
        for (const auto& p : parts) { metres += p[0]; took += p[1]; }
        if (metres <= 0 || took <= 0) { parts = {{1, 1}}; metres = took = 1; }
        double from = start;
        for (const auto& p : parts) {
            const double to = from + length * p[0] / metres, whole = to - from;
            if (whole > 0 && to > along) {
                const double need = stepTime_[i] * p[1] / took * (to - along) / whole;
                if (seconds < need) return along + (to - along) * seconds / need;
                seconds -= need; along = to;
            }
            from = to;
        }
    }
    return along;
}

void NavEngine::updateTimes(double along, const std::vector<int>& seconds) {
    int st = 0;
    while (st < int(stepEndDist_.size()) - 1 && along >= stepEndDist_[std::size_t(st)]) ++st;
    for (std::size_t i = std::size_t(st); i < std::min(seconds.size(), stepTime_.size()); ++i) {
        if (seconds[i] < 0) continue;
        const double start = i == 0 ? 0 : stepEndDist_[i - 1], length = stepEndDist_[i] - start;
        const double left = i == std::size_t(st) && length > 0 ? (stepEndDist_[i] - along) / length : 1;
        if (left > 0.02) stepTime_[i] = int(std::lround(seconds[i] / std::min(1.0, left)));   // nearly done: keep the old time
    }
}

Status NavEngine::copyLast(const std::string& note) const {
    Status s;
    if (!last_) { s.note = note; return s; }
    s = *last_;
    s.wantsReroute = false; s.projecting = projecting_; s.speed = lastSpeed_; s.note = note;
    return s;
}

// ---- geometry ----
int NavEngine::segAt(double along) const {
    int lo = 0, hi = int(cum_.size()) - 1;
    while (lo < hi - 1) { const int mid = int(unsigned(lo + hi) >> 1); if (cum_[std::size_t(mid)] <= along) lo = mid; else hi = mid; }
    return lo;
}
int NavEngine::indexAt(double along) const { return cum_.empty() ? 0 : std::min(int(cum_.size()) - 1, segAt(along) + 1); }

std::array<double, 2> NavEngine::pointAt(double along) const {
    const std::size_t n = lat_.size();
    if (n == 0) return {0, 0};
    if (n == 1 || along <= 0) return {lat_[0], lng_[0]};
    if (along >= total_) return {lat_[n - 1], lng_[n - 1]};
    const std::size_t i = std::size_t(segAt(along));
    const double seg = cum_[i + 1] - cum_[i], t = seg <= 0 ? 0 : (along - cum_[i]) / seg;
    return {lat_[i] + (lat_[i + 1] - lat_[i]) * t, lng_[i] + (lng_[i + 1] - lng_[i]) * t};
}

double NavEngine::courseAt(double along) const {
    const int n = int(lat_.size());
    if (n < 2) return 0;
    int i = std::min(n - 2, segAt(std::max(0.0, std::min(total_, along))));
    while (i < n - 2 && cum_[std::size_t(i + 1)] - cum_[std::size_t(i)] < 0.5) ++i;
    return bearing(lat_[std::size_t(i)], lng_[std::size_t(i)], lat_[std::size_t(i + 1)], lng_[std::size_t(i + 1)]);
}

// Nearest point of segment i to (la, lo), in a local flat frame (segments are short).
std::array<double, 2> NavEngine::closest(double la, double lo, double cosLat, int i) const {
    const std::size_t a = std::size_t(i), b = a + 1;
    const double ax = lng_[a] * cosLat, ay = lat_[a], bx = lng_[b] * cosLat, by = lat_[b], px = lo * cosLat, py = la;
    const double dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    const double t = len2 <= 0 ? 0 : std::max(0.0, std::min(1.0, ((px - ax) * dx + (py - ay) * dy) / len2));
    return {lat_[a] + (lat_[b] - lat_[a]) * t, lng_[a] + (lng_[b] - lng_[a]) * t};
}

double NavEngine::hav(double la1, double lo1, double la2, double lo2) {
    const double a = std::sin(toRadians(la2 - la1) / 2), b = std::sin(toRadians(lo2 - lo1) / 2);
    const double h = a * a + b * b * std::cos(toRadians(la1)) * std::cos(toRadians(la2));
    return 2 * EARTH_R * std::atan2(std::sqrt(h), std::sqrt(1 - h));
}

// Initial bearing p1 -> p2, degrees 0..360 (same formula iOS's candidate test uses).
double NavEngine::bearing(double la1, double lo1, double la2, double lo2) {
    const double p1 = toRadians(la1), p2 = toRadians(la2), dl = toRadians(lo2 - lo1);
    const double y = std::sin(dl) * std::cos(p2), x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    const double b = std::fmod(toDegrees(std::atan2(y, x)), 360.0);
    return b < 0 ? b + 360 : b;
}

// a - b folded into -180..180.
double NavEngine::angleDiff(double a, double b) {
    double d = std::fmod(std::fmod(a, 360.0) + 360, 360.0) - std::fmod(std::fmod(b, 360.0) + 360, 360.0);
    if (d < -180) d += 360; else if (d > 180) d -= 360;
    return d;
}
}  // namespace iosmaps::core::nav
