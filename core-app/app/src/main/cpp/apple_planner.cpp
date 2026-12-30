// apple_planner.cpp — Apple's directions reply as the rows of the route planner (Directions.kt): every way to travel, stops on the way as one
// route, public transport, and the climb of a walk or a ride. Contract: apple_directions.hpp plannedFromResponse.
// Public transport: a route is the steps its sections name, in order; the steps point into decoderData (stops, walkings, zilchPoints).
// The track shapes and the even height samples are read in Rust (navcam zilch.rs). Check: hostcheck/planner_check.cpp on real replies.
#include "apple_directions.hpp"
#include <algorithm>
#include <cmath>

extern "C" std::size_t zilch_points(const std::uint8_t* data, std::size_t size, double (*out)[2], std::size_t room);
extern "C" bool even_heights(const double* at, const double* heights, std::size_t n, double* out, std::size_t count);

namespace iosmaps::core::directions {
namespace {
const Json kNone = nullptr;
const Json& at(const Json& o, const char* k) { if (o.is_object()) { const auto it = o.find(k); if (it != o.end()) return *it; } return kNone; }
const Json& at(const Json& a, std::int64_t i) { return a.is_array() && i >= 0 && i < std::int64_t(a.size()) ? a[std::size_t(i)] : kNone; }
double number(const Json& v, double none = 0) { return v.is_number() ? v.get<double>() : none; }
std::int64_t index(const Json& v) { return v.is_number_integer() ? v.get<std::int64_t>() : -1; }
std::string text(const Json& v) { return v.is_string() ? v.get<std::string>() : std::string(); }
// iterating anything that is not a list gives nothing
const Json& all(const Json& v) { static const Json empty = Json::array(); return v.is_array() ? v : empty; }

void addLine(Json& line, const Json& more) {
    for (const auto& p : all(more)) if (line.empty() || line.back() != p) line.push_back(p);
}

// ---- public transport ----
// Apple's sentence with its {tokens} filled in: "Board the {Line0} train" -> "Board the G train". Empty when one cannot be filled.
// Two lines can carry the same sign (6 and 6 Express differ in its shape only): the later one then gets its name from [lines].
std::string sentence(const Json& f, const Json& lines = kNone) {
    std::vector<std::string> used;
    std::string s = text(at(at(f, "formatStrings"), std::int64_t(0)));
    for (const auto& a : all(at(f, "formatArguments"))) {
        const std::string token = text(at(a, "token"));
        const Json& art = at(a, "artwork");
        std::string word = text(at(at(art, "shield"), "shieldText"));
        if (word.empty()) word = text(at(at(art, "iconFallbackShield"), "shieldText"));
        if (word.empty()) word = text(at(art, "accessibilityString"));
        if (word.empty()) word = text(at(a, "valString"));
        if (token.empty() || word.empty()) continue;
        if (std::find(used.begin(), used.end(), word) != used.end())
            for (const auto& l : all(lines)) if (at(at(l, "artwork"), "accessibilityString") == at(art, "accessibilityString") && at(l, "nameDisplayString").is_string()) word = text(at(l, "nameDisplayString"));
        used.push_back(word);
        for (std::size_t p = s.find(token); p != std::string::npos; p = s.find(token, p + word.size())) s.replace(p, token.size(), word);
    }
    return s.find('{') == std::string::npos ? s : std::string();
}
std::string instruction(const Json& step, const char* part, const Json& lines) {
    const Json& both = at(step, "instructions");
    for (const char* kind : {"transitListInstruction", "transitSignInstruction"}) {
        const std::string s = sentence(at(at(at(both, kind), part), std::int64_t(0)), lines);
        if (!s.empty()) return s;
    }
    return {};
}
bool isA(const Json& step, const char* what) { return text(at(step, "maneuverType")) == std::string("TRANSIT_STEP_MANEUVER_TYPE_") + what; }

Json track(const Json& base64) {
    const auto bytes = bytesOf(base64);
    std::vector<std::array<double, 2>> p(zilch_points(bytes.data(), bytes.size(), nullptr, 0));
    if (!p.empty()) zilch_points(bytes.data(), bytes.size(), reinterpret_cast<double (*)[2]>(p.data()), p.size());
    return Json(p);
}
double apart(const Json& a, const Json& b) {   // only for comparing
    const double lat = a[0].get<double>() - b[0].get<double>(), lng = (a[1].get<double>() - b[1].get<double>()) * std::cos(a[0].get<double>() * 0.017453292519943295);
    return lat * lat + lng * lng;
}

Json transit(const Json& route, const Json& data) {
    std::vector<const Json*> way;
    for (const auto& s : all(at(route, "sections"))) for (const auto& i : all(at(s, "stepIndexs"))) {
        const Json& step = at(at(data, "steps"), index(i));
        if (step.is_object()) way.push_back(&step);
    }
    const auto stop = [&](const Json& i) -> const Json& { return at(at(data, "stops"), index(i)); };
    // A stop is one platform and may be called after its trains ("Downtown via Express"); its hall has the name of the station.
    const auto station = [&](const Json& i) {
        const std::string hall = text(at(at(at(data, "halls"), index(at(stop(i), "hallIndex"))), "nameDisplayString"));
        return hall.empty() ? text(at(stop(i), "nameDisplayString")) : hall;
    };
    const auto place = [&](const Json& i) {
        const Json& p = at(stop(i), "latLng");
        return at(p, "lat").is_number() && at(p, "lng").is_number() ? Json::array({Json::array({at(p, "lat"), at(p, "lng")})}) : Json::array();
    };
    Json line = Json::array(), steps = Json::array();
    double metres = 0;
    for (std::size_t n = 0; n < way.size(); ++n) {
        const Json& s = *way[n];
        metres += number(at(s, "distanceInMeters"));
        // the line on the map
        const Json walk = pointsOf(at(at(at(at(data, "walkings"), index(at(s, "walkingIndex"))), "basicPoints"), std::int64_t(0)));
        Json ride = track(at(at(data, "zilchPoints"), index(at(s, "zilchIndex"))));
        Json door = track(at(at(data, "zilchPoints"), index(at(s, "accessPointZilchIndex"))));
        if (isA(s, "PASS_STOP") && ride.empty()) { ride = place(at(s, "startingStopIndex")); addLine(ride, place(at(s, "endingStopIndex"))); }   // no shape: straight
        if (!line.empty() && door.size() > 1 && apart(line.back(), door.back()) < apart(line.back(), door.front())) std::reverse(door.begin(), door.end());
        addLine(line, door); addLine(line, walk); addLine(line, ride);
        // the words in the list
        if (isA(s, "BOARD_VEHICLE")) {
            std::string on; Json names = Json::array(), time = at(s, "startingTime");
            for (const auto& v : all(at(s, "vehicleInfos"))) {
                const Json& name = at(at(at(data, "lines"), index(at(v, "lineIndex"))), "nameDisplayString");
                if (name.is_string() && std::find(names.begin(), names.end(), name) == names.end()) { names.push_back(name); on += (on.empty() ? "" : " / ") + text(name); }
            }
            const Json& first = at(at(at(at(s, "vehicleInfos"), std::int64_t(0)), "departureTime"), "absTime");
            if (first.is_number()) time = first;
            std::string say = instruction(s, "commandFormatteds", at(data, "lines")), between = station(at(s, "startingStopIndex"));
            for (std::size_t k = n + 1; k < way.size(); ++k) if (isA(*way[k], "ALIGHT")) {
                const std::string off = station(at(*way[k], "endingStopIndex"));
                if (!off.empty()) between += (between.empty() ? "" : " → ") + off;
                break;
            }
            steps.push_back({{"text", say.empty() ? on : say}, {"stops", between}, {"meters", 0}, {"at", time.is_number() ? number(time) + kAppleEpoch : 0}});
        } else if (isA(s, "WALK") || isA(s, "LEAVE_STOP")) {
            const std::string say = instruction(s, isA(s, "WALK") ? "commandFormatteds" : "detailFormatteds", at(data, "lines"));
            if (!say.empty()) steps.push_back({{"text", say}, {"stops", ""}, {"meters", number(at(s, "distanceInMeters"))}, {"at", 0}});
        }
    }
    const double from = number(at(route, "absStartTime")), to = number(at(route, "absEndTime"));
    const Json& display = at(route, "displayStrings");
    const double seconds = from > 0 && to > from ? to - from : number(at(at(at(at(display, "duration"), "formatArguments"), std::int64_t(0)), "valInt1"));
    return {{"name", sentence(at(display, "travelDescription"))}, {"expectedTime", seconds}, {"distanceMeters", metres}, {"arrives", to > 0 ? to + kAppleEpoch : 0},
            {"polyline", line}, {"steps", steps}};
}

// ---- car, walk, ride: the stretches between stops as one route ----
constexpr std::size_t kSamples = 48;   // of the climb chart
Json climb(const std::vector<const Json*>& legs, const std::vector<double>& starts) {
    std::vector<double> along, heights;
    double up = 0, down = 0;
    for (std::size_t i = 0; i < legs.size(); ++i) {
        const Json& e = at(*legs[i], "elevationProfile");
        if (all(at(e, "points")).empty()) return nullptr;
        for (const auto& p : at(e, "points")) { along.push_back(starts[i] + number(at(p, "offsetM"))); heights.push_back(number(at(p, "elevationCm")) / 100); }
        up += number(at(e, "sumElevationGainCm")) / 100; down += number(at(e, "sumElevationLossCm")) / 100;
    }
    std::vector<double> even(kSamples);
    if (!even_heights(along.data(), heights.data(), along.size(), even.data(), even.size())) return nullptr;
    return {{"samples", even}, {"up", up}, {"down", down}};
}
Json whole(const Json& route, const std::vector<const Json*>& legs) {
    Json line = Json::array(), heights = Json::array(), colours = Json::array(), offsets = Json::array(), steps = Json::array();
    double metres = 0, seconds = 0;
    std::vector<double> starts;
    bool slow = false;
    const auto add = [&](const Json& part) {
        starts.push_back(metres);
        const Json& points = all(at(part, "polyline")); const Json& high = at(part, "elevationCm");
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (!line.empty() && line.back() == points[i]) continue;
            line.push_back(points[i]); heights.push_back(at(high, std::int64_t(i)));
        }
        const Json& c = all(at(part, "trafficColors")); const Json& o = all(at(part, "trafficColorOffsets"));
        if (c.empty() || c.size() != o.size()) { colours.push_back(4); offsets.push_back(std::int64_t(metres)); }   // free
        else for (std::size_t i = 0; i < c.size(); ++i) { colours.push_back(c[i]); offsets.push_back(std::int64_t(metres + number(o[i]))); slow = true; }
        for (const auto& s : all(at(part, "steps"))) {
            const std::string say = text(at(s, "list")).empty() ? text(at(s, "sign")) : text(at(s, "list"));
            if (!say.empty()) steps.push_back({{"text", say}, {"stops", ""}, {"meters", 0}, {"at", 0}});
        }
        metres += number(at(part, "distanceMeters")); seconds += number(at(part, "expectedTime"));
    };
    add(route);
    for (const auto& next : all(at(route, "next"))) add(next);
    return {{"name", at(route, "name")}, {"expectedTime", seconds}, {"distanceMeters", metres}, {"arrives", 0}, {"polyline", line}, {"elevationCm", heights},
            {"trafficColors", slow ? colours : Json(nullptr)}, {"trafficColorOffsets", slow ? offsets : Json(nullptr)}, {"steps", steps},
            {"climb", legs.size() == starts.size() ? climb(legs, starts) : Json(nullptr)}};
}
}  // namespace

Json plannedFromResponse(const std::vector<std::uint8_t>& raw) {
    Json reply;
    const Json compacted = compactFromResponses(raw, nullptr, false, &reply);
    Json routes = Json::array();
    for (const auto& r : all(at(reply, "suggestedRoutes"))) routes.push_back(transit(r, at(reply, "decoderData")));
    // the raw legs, in the order compactFromResponses reads them
    std::vector<const Json*> legs;
    for (const auto& w : all(at(reply, "waypointRoutes"))) for (const auto& l : all(at(w, "routeLegs"))) legs.push_back(&l);
    if (legs.empty()) for (const auto& r : all(at(reply, "routes"))) legs.push_back(&r);
    std::size_t used = 0;
    for (const auto& r : all(at(compacted, "routes"))) {
        const std::size_t n = 1 + all(at(r, "next")).size();
        std::vector<const Json*> own;
        if (used + n <= legs.size()) own.assign(legs.begin() + std::ptrdiff_t(used), legs.begin() + std::ptrdiff_t(used + n));
        used += n;
        routes.push_back(whole(r, own));
    }
    return {{"status", at(compacted, "status")}, {"routes", routes}};
}
}  // namespace iosmaps::core::directions
