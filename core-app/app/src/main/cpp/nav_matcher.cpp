// nav_matcher.cpp — RouteMatcher (nav_engine.hpp) for trips on foot and by bike: hands the fixes to Apple's walking / cycling rules in the
// Rust library (core-app/navcam/src/route_match.rs, same field order below). Used by nav_session.cpp on the trip thread.
// Checked on the build box by tools/nav_session_check (a whole walk and a whole ride). Phone: UNVERIFIED.
#include "nav_engine.hpp"
#include <cstddef>
extern "C" {
struct RouteMatchFix { double lat, lng, accuracy, course, courseAccuracy, speed, timeS; };
struct RouteMatchResult { double along, lat, lng, distance, score; std::int32_t segment, step, good; };
struct RouteMatchStep { std::int32_t endIndex, maneuver; };
void* route_match_new(std::int32_t transport, const double* line, std::size_t points, const RouteMatchStep* steps, std::size_t stepCount);
void route_match_starts_here(void*);
std::int32_t route_match_update(void*, const RouteMatchFix*, RouteMatchResult*);
void route_match_free(void*);
}
namespace iosmaps::core::nav {
namespace {
class RustMatcher final : public RouteMatcher {
public:
    explicit RustMatcher(void* m) : m_(m) {}
    ~RustMatcher() override { route_match_free(m_); }
    RustMatcher(const RustMatcher&) = delete;
    RustMatcher& operator=(const RustMatcher&) = delete;
    std::optional<Match> match(const Fix& f) override {
        const RouteMatchFix fix{f.lat, f.lng, f.accuracy, f.course, f.courseAccuracy, f.speed, double(f.timeMs) / 1000.0};
        RouteMatchResult r{};
        if (!route_match_update(m_, &fix, &r)) return std::nullopt;
        return Match{r.along, r.lat, r.lng, r.distance, r.score, r.segment, r.step, r.good != 0};
    }
private:
    void* m_;
};
}  // namespace
std::unique_ptr<RouteMatcher> makeRouteMatcher(Transport transport, const std::vector<std::array<double, 2>>& line,
                                               const std::vector<int>& stepEnds, const std::vector<int>& maneuvers, bool startsHere) {
    if (transport == Transport::Car) return nullptr;
    std::vector<RouteMatchStep> steps;
    for (std::size_t i = 0; i < stepEnds.size(); ++i) steps.push_back({stepEnds[i], i < maneuvers.size() ? maneuvers[i] : 0});
    void* m = route_match_new(std::int32_t(transport), line.empty() ? nullptr : line[0].data(), line.size(), steps.data(), steps.size());
    if (startsHere) route_match_starts_here(m);
    return std::make_unique<RustMatcher>(m);
}
}  // namespace iosmaps::core::nav
