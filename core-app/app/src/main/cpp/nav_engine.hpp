#pragma once
// nav_engine — live turn-by-turn tracking for a real route (owner 2026-12-19: nav logic in C++). Line-by-line port of the
// test app's NavEngine.java (iosmaps-nav-screens 84a1511), whose rules are iOS 24B156 code read with REA:
//   route matching   = -[GEORouteMatcher matchToRouteWithLocation:previousRouteMatch:] (1000 m window, course test
//                      courseAccuracy + 45 deg, score 1 - d / (accuracy + 50), best of 3; accuracy > 200 m keeps the match)
//   off route        = MNTurnByTurnLocationTracker: 5th miss in a row; reroute allowed by _allowRerouteForLocation (25 m,
//                      3 s, 5 per 30 s); pre-arrival region needs accuracy < 50 m
//   arrival          = _MNArrivalUpdaterState _checkForArrival with the server's arrival parameters, else GEOComposedRoute
//                      (< 10 m left on route, or within 30 m of the last point)
//   GPS gap          = MNTunnelLocationProjector: after 3 s without a fix on route, the car moves on at its last speed
//                      (never past the next maneuver); a real fix ends it only if accuracy <= 65 m, course and speed known.
// Values that are not iOS's are marked DESIGN in the Java original and kept identical here.
// Verification: tools/nav_engine_replay.sh drives the Java class and this one with the same scripted drives and compares
// every status field (host). Phone: UNVERIFIED. Threading: one instance per trip, one thread.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace iosmaps::core::nav {

struct Fix {   // one GPS fix; negative accuracy / course / speed = not available (CLLocation convention)
    double lat = 0, lng = 0, accuracy = -1, course = -1, courseAccuracy = -1, speed = -1;
    std::int64_t timeMs = 0;
};
struct Arrival {   // the server's arrival rules for this leg (negative = none)
    double endOfRouteDistance = -1, gateDistance = -1;
    std::vector<std::array<double, 3>> points;   // {lat, lng, radius}
    std::vector<std::array<double, 5>> boxes;    // {south, west, north, east, action}
};
struct Status {   // what the screen needs after each fix
    bool onRoute = false, offRoute = false, wantsReroute = false, arrived = false, projecting = false, goodMatch = false;
    int step = 0;                 // maneuver being approached
    double toManeuver = 0;        // m along the route to it
    double remaining = 0;         // m along the route to the end
    double remainingSec = 0;      // time left from the step times
    double along = 0;             // m from the route start to the car
    double lat = 0, lng = 0, course = 0;   // car snapped to the route + route direction there (deg)
    double distanceFromRoute = 0; // m from the raw fix to the route (0 projecting, -1 no match)
    double speed = 0;             // m/s of the last real fix (-1 unknown)
    int misses = 0;
    std::string note;             // "match", "miss", "ignored-accuracy", "projected", "arrived-...", "reroute-blocked: ..."
};

enum class Transport { Car = 0, Walk = 1, Cycle = 2 };
struct Match { double along = 0, lat = 0, lng = 0, distance = 0, score = 0; int seg = 0, step = -1; bool good = false; };   // step -1: from along
/// Where on the route a fix is. Trips on foot and by bike use Apple's own rules for them (nav_matcher.cpp); a car uses NavEngine::match.
class RouteMatcher {
public:
    virtual ~RouteMatcher() = default;
    virtual std::optional<Match> match(const Fix& f) = 0;
};
/// null for a car. stepEnds = NavEngine::stepEnds(); startsHere: the route was asked for from where the person is now (reroute, refresh).
std::unique_ptr<RouteMatcher> makeRouteMatcher(Transport transport, const std::vector<std::array<double, 2>>& line,
                                               const std::vector<int>& stepEnds, const std::vector<int>& maneuvers, bool startsHere);

class NavEngine {
public:
    // polyline {lat, lng}; per step: polyline index of its maneuver (-1 unknown -> its distance is used), metres, seconds.
    NavEngine(const std::vector<std::array<double, 2>>& polyline, const std::vector<int>& stepEndIndex,
              const std::vector<double>& stepDistance, const std::vector<int>& stepSeconds, std::optional<Arrival> arrival,
              double originSuppressM);
    /// Not by car: iOS on foot has no "bad accuracy keeps the match" rule and never moves the person on by itself (its walking tracker has no
    /// tunnel projector); a bike keeps both (MNCyclingTurnByTurnLocationTracker, GEONavigationBicycleMapMatcher).
    /// For the estimate in a tunnel: the route's tunnels {from, to metres} and, per step, Apple's finer times {metres, seconds} (may be empty).
    void useTunnels(std::vector<std::array<double, 2>> tunnels, std::vector<std::vector<std::array<double, 2>>> timeParts) {
        tunnels_ = std::move(tunnels); timeParts_ = std::move(timeParts);
    }
    void useMatcher(Transport transport, std::unique_ptr<RouteMatcher> matcher) { transport_ = transport; matcher_ = std::move(matcher); }
    const std::vector<int>& stepEnds() const { return stepEnd_; }
    double totalMeters() const { return total_; }
    int stepCount() const { return int(stepEnd_.size()); }
    double stepEndDistance(int i) const { return stepEndDist_[std::size_t(i)]; }

    Status onFix(const Fix& f);
    std::optional<Status> onTick(std::int64_t nowMs);   // about once a second
    /// New times from a trip update asked for at `along`: seconds per step, -1 = not given; for the step under way only what is left of it.
    void updateTimes(double along, const std::vector<int>& seconds);
    static void carryOver(const NavEngine& old, NavEngine& fresh);   // Java replaceRoute: reroute history + speed
    void noteReroute(const Fix& f);
    std::optional<std::string> rerouteBlockedReason(const Fix& f) const;   // nullopt = allowed

    std::array<double, 2> pointAt(double along) const;
    double courseAt(double along) const;
    static double hav(double la1, double lo1, double la2, double lo2);
    static double bearing(double la1, double lo1, double la2, double lo2);
    static double angleDiff(double a, double b);

private:
    std::optional<Match> match(const Fix& f) const;
    Status track(const Fix* f, const std::optional<Match>& m, bool projected);
    bool arrivedAt(const Fix& f, Status& s) const;
    double remainingSeconds(double along, int st) const;
    double afterSeconds(double along, double seconds) const;
    Status copyLast(const std::string& note) const;
    int stepStartIndex(int step) const { return step == 0 ? 0 : stepEnd_[std::size_t(step - 1)]; }
    int segAt(double along) const;
    int indexAt(double along) const;
    std::array<double, 2> closest(double la, double lo, double cosLat, int i) const;

    std::vector<double> lat_, lng_, cum_;
    std::vector<int> stepEnd_;
    std::vector<double> stepEndDist_;
    std::vector<int> stepTime_;
    std::vector<std::array<double, 2>> tunnels_;
    std::vector<std::vector<std::array<double, 2>>> timeParts_;
    std::optional<Arrival> arrival_;
    Transport transport_ = Transport::Car;
    std::unique_ptr<RouteMatcher> matcher_;
    double total_ = 0, originSuppressM_ = 0;
    // tracker state
    double prevAlong_ = -1; int prevSeg_ = -1, prevStep_ = 0, shownStep_ = 0;
    int misses_ = 0; bool offRoute_ = false, arrived_ = false;
    std::vector<std::int64_t> rerouteTimes_;
    std::optional<std::array<double, 2>> lastReroute_;
    std::int64_t lastRealMs_ = 0; double realAlong_ = 0; bool projecting_ = false;
    // OURS (phone log d70cf33 2026-12-23): projection only after a real fix that matched the route; and when the first
    // real fix on this route is off it (start off the road network, e.g. a car park), no reroute while the user is not
    // farther from the route than at that first fix (ArcGIS RouteTracker: no reroute until back on the network).
    bool lastRealGood_ = false, firstFixSeen_ = false; double startOffM_ = -1;
    double lastSpeed_ = -1;
    std::optional<Status> last_;
};
}  // namespace iosmaps::core::nav
