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

// ---- sentences ----
// Apple's colours are "RRGGBBAA"; ours 0xAARRGGBB. 0 = none.
std::uint32_t colour(const Json& v) {
    const std::string s = text(v);
    if (s.size() != 8 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return 0;
    const auto n = std::uint32_t(std::stoul(s, nullptr, 16));
    return n >> 8 | n << 24;
}
// A sign: a line {line, color, shape (Apple's number: 240387 = the diamond of an express), warn} or a picture {icon (Apple's number)}.
Json sign(const Json& art) {
    const Json& shield = at(art, "shield");
    const Json& own = shield.is_object() ? shield : at(art, "iconFallbackShield");
    if (!own.is_object()) return nullptr;
    const std::string word = text(at(own, "shieldText"));
    if (word.empty()) return {{"icon", number(at(own, "shieldEnumValue"))}};
    return {{"line", word}, {"color", colour(at(own, "shieldColor"))}, {"shape", number(at(own, "shieldEnumValue"))}, {"warn", text(at(art, "badge")) == "ARTWORK_BADGE_WARNING"}};
}
// Apple's sentence in pieces: "Board the {Line0} train" -> {t "Board the "}, a sign, {t " train"}. Metres (m), seconds (s; to = up to), money (price, currency)
// and times of day (at, Unix seconds) stay numbers, the app writes them its own way. A gap that cannot be filled is left out.
Json pieces(const Json& f) {
    const std::string s = text(at(at(f, "formatStrings"), std::int64_t(0)));
    Json out = Json::array();
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t open = s.find('{', i), close = open == std::string::npos ? open : s.find('}', open);
        if (close == std::string::npos) { out.push_back({{"t", s.substr(i)}}); break; }
        if (open > i) out.push_back({{"t", s.substr(i, open - i)}});
        const std::string token = s.substr(open, close - open + 1);
        i = close + 1;
        for (const auto& a : all(at(f, "formatArguments"))) if (text(at(a, "token")) == token) {
            const std::string kind = text(at(a, "format"));
            const Json& price = at(a, "price"); const Json& count = at(at(a, "numberData"), "value");
            if (at(a, "artwork").is_object()) { Json one = sign(at(a, "artwork")); if (!one.is_null()) out.push_back(std::move(one)); }
            else if (price.is_object()) out.push_back({{"price", number(at(price, "amount"))}, {"currency", text(at(price, "currencyCode"))}});
            else if (count.is_number()) out.push_back({{"t", std::to_string(std::int64_t(number(count)))}});
            else if (kind.find("DISTANCE") != std::string::npos) out.push_back({{"m", number(at(a, "valInt1"))}});
            else if (kind.find("FREQUENCY") != std::string::npos) out.push_back({{"s", number(at(a, "valInt1"))}, {"to", number(at(a, "valInt2"))}});   // "every 5–10 min"
            else if (kind.find("TIMESTAMP") != std::string::npos) out.push_back({{"at", number(at(a, "valInt1")) + kAppleEpoch}});
            else if (kind.find("DURATION") != std::string::npos) out.push_back({{"s", number(at(a, "valInt1"))}});
            else if (!text(at(a, "valString")).empty()) out.push_back({{"t", text(at(a, "valString"))}});
            break;
        }
    }
    return out;
}
std::string plain(const Json& f) {   // only the words
    std::string s;
    for (const auto& p : pieces(f)) s += text(at(p, "t"));
    return s;
}
// The next departures: {times (Unix seconds), words ["Train departs in {CountdownList}", "Train departs now, {CountdownList}", "Train departs now"] (or only the
// first and the last), live (Apple knows where the train is), late}. null = no countdown: a line that runs seldom has a sentence with a time of day instead.
Json departures(const Json& f) {
    for (const auto& a : all(at(f, "formatArguments"))) {
        const Json& c = at(a, "countdownData");
        if (!c.is_object()) continue;
        Json times = Json::array();
        for (const auto& t : all(at(c, "timestampValues"))) if (t.is_number()) times.push_back(number(t) + kAppleEpoch);
        const std::string status = text(at(at(f, "metaData"), "realtimeStatus"));
        const bool late = status == "REALTIME_STATUS_DELAYED";
        return {{"times", times}, {"words", all(at(c, "alternateFormatStrings"))}, {"live", late || status == "REALTIME_STATUS_ON_TIME" || status == "REALTIME_STATUS_EARLY"}, {"late", late}};
    }
    return nullptr;
}

// ---- public transport ----
bool isA(const Json& step, const char* what) { return text(at(step, "maneuverType")) == std::string("TRANSIT_STEP_MANEUVER_TYPE_") + what; }
const Json& instruction(const Json& step, const char* kind, const char* part) { return at(at(at(at(step, "instructions"), kind), part), std::int64_t(0)); }
constexpr const char* kSign = "transitSignInstruction";   // what the Steps page of the iPhone shows
constexpr const char* kList = "transitListInstruction";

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

Json transit(const Json& route, const Json& data, const Json& limits) {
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
    Json line = Json::array(), parts = Json::array(), dots = Json::array(), doors = Json::array(), steps = Json::array(), ride = nullptr, came = nullptr;   // came: the sign of the ride before
    const Json& advice = at(at(at(route, "advisoriesInfo"), "genericAdvisorys"), std::int64_t(0));
    std::string advisory = plain(at(advice, "noticeText"));
    std::vector<std::int64_t> which;   // the disruptions Apple names for this route
    for (const auto& item : all(at(advice, "advisoryItems"))) which.push_back(index(at(item, "transitIncidentIndex")));
    if (advisory.empty()) {   // nothing about this route: what Apple says about the whole trip ("Limited service")
        advisory = text(at(limits, "routingMessage"));
        for (const auto& i : all(at(limits, "transitIncidentIndexs"))) which.push_back(index(i));
    }
    const auto incident = [&](std::int64_t n) -> Json {
        const Json& i = at(at(data, "transitIncidents"), n);
        const std::string kind = text(at(i, "messageForIncidentType"));   // "Station skipped downtown", else only "Station skipped"
        return {{"title", kind.empty() ? text(at(i, "titleString")) : kind}, {"message", text(at(i, "messageString"))}, {"details", text(at(i, "longDescriptionString"))},
                {"updated", at(i, "updatedDatetime").is_number() ? number(at(i, "updatedDatetime")) + kAppleEpoch : 0}};
    };
    double metres = 0;
    std::uint32_t tint = 0;   // of the line being ridden
    // area: [south, west, north, east] around some points, null = none: where the map goes when a step is tapped
    const auto grow = [](Json& area, const Json& points) {
        for (const auto& p : all(points)) {
            const double lat = p[0].get<double>(), lng = p[1].get<double>();
            if (area.is_null()) area = Json::array({lat, lng, lat, lng});
            else area = Json::array({std::min(area[0].get<double>(), lat), std::min(area[1].get<double>(), lng), std::max(area[2].get<double>(), lat), std::max(area[3].get<double>(), lng)});
        }
    };
    const auto around = [&](const Json& points) { Json area = nullptr; grow(area, points); return area; };
    Json rideArea = nullptr;
    bool dotted = false;   // the last stop passed has a dot
    // Seconds since boarding at the stop a step starts at.
    const auto since = [](const Json& step) { return number(at(at(at(at(at(at(at(step, "instructions"), kList), "timeInstructions"), "primaryText"), "formatArguments"), std::int64_t(0)), "valInt1")); };
    const auto draw = [&](const Json& more, std::uint32_t c) {   // parts: {from, to (points of the line), color, 0 = on foot}
        const std::size_t from = line.empty() ? 0 : line.size() - 1;
        addLine(line, more);
        if (more.empty() || line.size() < 2 || line.size() - 1 <= from) return;
        if (!parts.empty() && parts.back()["color"] == c && parts.back()["to"] == from) parts.back()["to"] = line.size() - 1;
        else parts.push_back({{"from", from}, {"to", line.size() - 1}, {"color", c}});
    };
    const auto dot = [&](const Json& i, bool end) {
        const Json p = place(i);
        if (!p.empty()) dots.push_back({{"lat", p[0][0]}, {"lng", p[0][1]}, {"name", station(i)}, {"color", tint}, {"end", end}});
    };
    for (const Json* w : way) {
        const Json& s = *w;
        metres += number(at(s, "distanceInMeters"));
        const Json& title = instruction(s, kSign, "commandFormatteds"); const Json& note = instruction(s, kSign, "detailFormatteds");
        if (isA(s, "BOARD_VEHICLE")) {
            const Json& taken = at(at(data, "lines"), index(at(at(at(s, "vehicleInfos"), std::int64_t(0)), "lineIndex")));
            const Json& beside = at(at(data, "artworks"), index(at(at(s, "routeDetailsPrimaryArtworkIndexs"), std::int64_t(0))));   // the picture of the row: the line's sign, or the operator's logo (Apple's number) when more than one line will do
            const Json badge = sign(beside);
            Json lines = Json::array(), trips = Json::array(), troubles = Json::array();   // for the card of the line ("More") and the disruptions on the way
            for (const auto& v : all(at(s, "vehicleInfos"))) {
                const std::string id = text(at(at(at(data, "lines"), index(at(v, "lineIndex"))), "muid")), trip = text(at(v, "tripMuid"));
                if (!id.empty() && std::find(lines.begin(), lines.end(), Json(id)) == lines.end()) lines.push_back(id);
                if (!trip.empty() && trips.size() < 12) trips.push_back(trip);
            }
            const Json& stopped = at(at(data, "stations"), index(at(at(at(data, "halls"), index(at(stop(at(s, "startingStopIndex")), "hallIndex"))), "stationIndex")));
            const Json now = sign(at(taken, "artwork"));
            const bool changing = came.is_object() && now.is_object() && !dots.empty();
            if (changing) dots.back()["change"] = Json::array({came, now});   // where you get off and take the next one: "7 > E"
            came = now;
            tint = colour(at(taken, "lineColor"));
            if (!tint) tint = 0xFF8E8E93;
            dot(at(s, "startingStopIndex"), true);
            if (changing) dots.back()["quiet"] = true;   // its station is named where you got off
            Json next = nullptr, seldom = Json::array();   // the board of the station: one entry per departure, the words of the first one count
            for (const auto& e : all(at(at(s, "boardingInfo"), "entrys"))) {
                const Json& words = at(at(e, "mainTimeInstruction"), "primaryText");
                const Json one = departures(words);
                if (!one.is_object()) { if (next.is_null()) { seldom = pieces(words); break; } continue; }
                if (next.is_null()) next = one; else for (const auto& t : one["times"]) next["times"].push_back(t);
            }
            for (const auto n : which) {
                bool here = false;
                for (const auto& e : all(at(at(at(data, "transitIncidents"), n), "affectedEntitys"))) here = here || std::find(lines.begin(), lines.end(), at(e, "affectedMuid")) != lines.end();
                if (here) troubles.push_back(incident(n));
            }
            steps.push_back({{"station", text(at(stopped, "muid"))}, {"stationName", station(at(s, "startingStopIndex"))}, {"at", place(at(s, "startingStopIndex"))}, {"lines", lines}, {"trips", trips}, {"incidents", troubles},
                             {"sign", badge.is_object() && badge.contains("line") ? badge : Json(nullptr)}, {"every", pieces(at(at(at(s, "boardingInfo"), "endTimeInstruction"), "primaryText"))}, {"icon", "board"}, {"logo", number(at(at(beside, "icon"), "cartoId"))}, {"title", pieces(title)}, {"note", pieces(note)}, {"fare", pieces(instruction(s, kSign, "noticeFormatteds"))}, {"departures", next}, {"leaves", seldom}, {"area", around(place(at(s, "startingStopIndex")))}});
            ride = {{"color", tint}, {"from", station(at(s, "startingStopIndex"))}, {"to", ""}, {"text", Json::array()}, {"stops", Json::array()}, {"follow", Json::array()}};
            rideArea = around(place(at(s, "startingStopIndex")));
        } else if (isA(s, "GOTO_STOP") || isA(s, "WALK") || isA(s, "ARRIVE_AT_DESTINATION")) {
            const Json words = pieces(title);
            if (!words.empty()) steps.push_back({{"icon", isA(s, "WALK") ? "walk" : isA(s, "GOTO_STOP") ? "start" : "arrive"}, {"title", words}, {"note", pieces(note)},
                {"area", around(isA(s, "WALK") && index(at(s, "walkingIndex")) >= 0 ? pointsOf(at(at(at(at(data, "walkings"), index(at(s, "walkingIndex"))), "basicPoints"), std::int64_t(0))) : !isA(s, "ARRIVE_AT_DESTINATION") ? place(at(s, "endingStopIndex")) /* "Enter ... station" has no way of its own */
                    : line.empty() ? Json::array() : Json::array({line.back()}))}});
        } else if (isA(s, "PASS_STOP") && ride.is_object()) {
            // What a step says about time and skipping is about the stop it starts at. A skipped stop (an express) is no stop of this ride: Apple's own count leaves it out too.
            if (!ride["stops"].empty()) {
                if (text(at(at(at(s, "vehicleInfos"), std::int64_t(0)), "pickupDropoffType")) == "TRANSIT_VEHICLE_INFO_PICKUP_DROPOFF_TYPE_STOP_SKIPPED") {
                    ride["stops"].erase(ride["stops"].size() - 1);
                    if (dotted) dots.erase(dots.size() - 1);
                } else ride["stops"].back()["s"] = since(s);
            }
            ride["stops"].push_back({{"name", station(at(s, "endingStopIndex"))}, {"s", 0}});
            grow(rideArea, place(at(s, "endingStopIndex")));
            const std::size_t before = dots.size();
            dot(at(s, "endingStopIndex"), false);
            dotted = dots.size() > before;
        } else if (isA(s, "ALIGHT") && ride.is_object()) {
            ride["to"] = station(at(s, "endingStopIndex")); ride["s"] = since(s);
            if (!ride["stops"].empty()) ride["stops"].erase(ride["stops"].size() - 1);   // the last one is where you get off
            if (!dots.empty()) dots.back()["end"] = true;
            steps.push_back({{"icon", "exit"}, {"title", pieces(title)}, {"note", pieces(note)}, {"ride", std::move(ride)}, {"area", rideArea}});
            ride = nullptr; tint = 0;
        } else if ((isA(s, "LEAVE_STOP") || isA(s, "TRANSFER_STOP_TO_STOP")) && !steps.empty() && steps.back().contains("ride")) steps.back()["ride"]["follow"] = pieces(instruction(s, kList, "detailFormatteds"));   // "Follow signs for ...", "Transfer to the E train"
        for (const auto& way : all(at(s, "enterExitInfos"))) {   // the entrance or exit of the station you take
            const Json& door = at(at(data, "accessPoints"), index(at(way, "accessPointIndex"))); const Json& p = at(door, "location");
            if (at(p, "lat").is_number() && at(p, "lng").is_number()) doors.push_back({{"lat", at(p, "lat")}, {"lng", at(p, "lng")}, {"name", text(at(door, "exitNameDisplayString"))}});
        }
        const Json& folded = at(at(at(s, "instructions"), kList), "expandableListFormatted");   // "Ride 3 stops, 6 min"
        if (folded.is_object()) { if (ride.is_object()) ride["text"] = pieces(folded); else if (!steps.empty() && steps.back().contains("ride")) steps.back()["ride"]["text"] = pieces(folded); }
        // the line on the map
        Json rail = track(at(at(data, "zilchPoints"), index(at(s, "zilchIndex"))));
        Json door = track(at(at(data, "zilchPoints"), index(at(s, "accessPointZilchIndex"))));
        if (isA(s, "PASS_STOP") && rail.empty()) { rail = place(at(s, "startingStopIndex")); addLine(rail, place(at(s, "endingStopIndex"))); }   // no shape: straight
        if (!line.empty() && door.size() > 1 && apart(line.back(), door.back()) < apart(line.back(), door.front())) std::reverse(door.begin(), door.end());
        draw(door, 0);
        draw(pointsOf(at(at(at(at(data, "walkings"), index(at(s, "walkingIndex"))), "basicPoints"), std::int64_t(0))), 0);
        draw(rail, tint);
    }
    Json signs = Json::array();   // the row in the card: one list of signs per stretch
    for (const auto& stretch : all(at(route, "routePlanningArtworks"))) {
        Json row = Json::array();
        for (const auto& c : all(at(stretch, "clusters"))) for (const auto& item : all(at(c, "artworkItems"))) {
            Json one = sign(at(at(data, "artworks"), index(at(item, "artworkIndex"))));
            if (!one.is_null()) row.push_back(std::move(one));
            for (auto& p : pieces(at(item, "text"))) row.push_back(p);
        }
        if (!row.empty()) signs.push_back(std::move(row));
    }
    Json incidents = Json::array();
    for (const auto n : which) if (at(at(data, "transitIncidents"), n).is_object()) incidents.push_back(incident(n));
    const double from = number(at(route, "absStartTime")), to = number(at(route, "absEndTime"));
    const Json& display = at(route, "displayStrings"); const Json& planning = at(display, "planningDescription");
    const double seconds = from > 0 && to > from ? to - from : number(at(at(at(at(display, "duration"), "formatArguments"), std::int64_t(0)), "valInt1"));
    Json price = nullptr;
    for (const auto& a : all(at(planning, "formatArguments"))) if (at(a, "price").is_object()) price = {{"price", number(at(at(a, "price"), "amount"))}, {"currency", text(at(at(a, "price"), "currencyCode"))}};
    return {{"name", plain(at(display, "travelDescription"))}, {"expectedTime", seconds}, {"distanceMeters", metres}, {"arrives", to > 0 ? to + kAppleEpoch : 0}, {"polyline", line}, {"steps", Json::array()},
            {"transit", {{"departures", departures(planning)}, {"leaves", pieces(planning)}, {"price", price}, {"signs", signs}, {"advisory", advisory}, {"incidents", incidents},
                         {"every", pieces(at(at(planning, "alternativeString"), "formattedString"))}, {"doors", doors},
                         {"steps", steps}, {"parts", parts}, {"stations", dots}}}};
}

// ---- car, walk, ride: the stretches between stops as one route ----
constexpr std::size_t kSamples = 48;   // of the climb chart
Json climb(const std::vector<const Json*>& legs, const std::vector<double>& starts) {
    std::vector<double> along, heights;
    double up = 0, down = 0, low = 0, high = 0;   // low, high: the heights the chart has to span, so that a flat walk looks flat
    for (std::size_t i = 0; i < legs.size(); ++i) {
        const Json& e = at(*legs[i], "elevationProfile");
        if (all(at(e, "points")).empty()) return nullptr;
        for (const auto& p : at(e, "points")) { along.push_back(starts[i] + number(at(p, "offsetM"))); heights.push_back(number(at(p, "elevationCm")) / 100); }
        const Json& span = at(e, "minimumVisibleElevationRange");
        low = i ? std::min(low, number(at(span, "lowerBoundCm")) / 100) : number(at(span, "lowerBoundCm")) / 100;
        high = i ? std::max(high, number(at(span, "upperBoundCm")) / 100) : number(at(span, "upperBoundCm")) / 100;
        up += number(at(e, "sumElevationGainCm")) / 100; down += number(at(e, "sumElevationLossCm")) / 100;
    }
    std::vector<double> even(kSamples);
    if (!even_heights(along.data(), heights.data(), along.size(), even.data(), even.size())) return nullptr;
    return {{"samples", even}, {"up", up}, {"down", down}, {"low", low}, {"high", high}};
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
            if (!say.empty()) steps.push_back(say);
        }
        metres += number(at(part, "distanceMeters")); seconds += number(at(part, "expectedTime"));
    };
    add(route);
    for (const auto& next : all(at(route, "next"))) add(next);
    return {{"name", at(route, "name")}, {"expectedTime", seconds}, {"distanceMeters", metres}, {"arrives", 0}, {"polyline", line}, {"elevationCm", heights},
            {"trafficColors", slow ? colours : Json(nullptr)}, {"trafficColorOffsets", slow ? offsets : Json(nullptr)}, {"steps", steps},
            {"climb", legs.size() == starts.size() ? climb(legs, starts) : Json(nullptr)}, {"hills", ""}};
}
// What Apple marks on the way of a walk or a ride: {lat, lng, kind (1 stairs, 2 going up, 3 going down), title "Stairs", text "This area has stairs going down."}.
Json notes(const std::vector<const Json*>& legs, const Json& line) {
    Json out = Json::array();
    double before = 0;
    for (const Json* leg : legs) {
        for (const auto& n : all(at(*leg, "enrouteNotices"))) {
            const Json& mark = at(n, "routeAnnotation");
            double kind = 0;
            for (const auto& a : all(at(at(at(at(mark, "artwork"), "icon"), "styleAttributes"), "attributes"))) if (number(at(a, "key")) == 90) kind = number(at(a, "value"));
            if (kind < 1 || kind > 3 || !at(mark, "offsetMeters").is_number()) continue;
            double left = before + number(at(mark, "offsetMeters"));
            for (std::size_t i = 1; i < line.size(); ++i) {
                const double part = std::sqrt(apart(line[i - 1], line[i])) * 111194.93;
                if (left > part && i + 1 < line.size()) { left -= part; continue; }
                const double t = part > 0 ? std::min(1.0, left / part) : 0;
                const auto mid = [&](std::size_t k) { return line[i - 1][k].get<double>() + (line[i][k].get<double>() - line[i - 1][k].get<double>()) * t; };
                out.push_back({{"lat", mid(0)}, {"lng", mid(1)}, {"kind", kind}, {"title", plain(at(at(mark, "infoCard"), "title"))}, {"text", plain(at(at(mark, "infoCard"), "detail"))}});
                break;
            }
        }
        before += number(at(*leg, "distance"));
    }
    return out;
}
// Warnings for a walk or a ride ("Coastal Flood Warning"): {title, details}, the address of the source at the end of the details.
Json warnings(const Json& all_) {
    Json out = Json::array();
    for (const auto& one : all(all_)) for (const auto& item : all(at(one, "advisoryItems"))) {
        const Json& card = at(item, "advisoryCard");
        std::string details = plain(at(card, "details"));
        for (const auto& a : all(at(at(card, "metadata"), "formatArguments"))) { const std::string link = text(at(at(a, "urlData"), "url")); if (!link.empty()) details += (details.empty() ? "" : " ") + link; }
        const std::string title = plain(at(card, "title"));
        if (!title.empty()) out.push_back({{"title", title}, {"details", details}});
    }
    return out;
}
// The rows of a card about its route ("Tolls required", "Bike lanes and main roads"): {text, kind (Apple's picture: 3 money, 6 bicycle, else a warning), more (it has cards to open)}.
Json notices(const Json& all_) {
    Json out = Json::array();
    for (const auto& one : all(all_)) {
        const std::string words = plain(at(one, "noticeText"));
        if (words.empty()) continue;
        double kind = 0;
        for (const auto& a : all(at(at(at(at(one, "noticeArtwork"), "icon"), "styleAttributes"), "attributes"))) if (number(at(a, "key")) == 65618) kind = number(at(a, "value"));
        out.push_back({{"text", words}, {"kind", kind}, {"more", !warnings(Json::array({one})).empty()}});
    }
    return out;
}
}  // namespace

Json plannedFromResponse(const std::vector<std::uint8_t>& raw) {
    Json reply;
    const Json compacted = compactFromResponses(raw, nullptr, false, &reply);
    Json routes = Json::array();
    for (const auto& r : all(at(reply, "suggestedRoutes"))) routes.push_back(transit(r, at(reply, "decoderData"), at(reply, "transitIncidentMessage")));
    // the raw legs, in the order compactFromResponses reads them
    std::vector<const Json*> legs, ways;   // ways: the route a leg belongs to
    for (const auto& w : all(at(reply, "waypointRoutes"))) for (const auto& l : all(at(w, "routeLegs"))) { legs.push_back(&l); ways.push_back(&w); }
    if (legs.empty()) for (const auto& r : all(at(reply, "routes"))) legs.push_back(&r);
    std::size_t used = 0;
    for (const auto& r : all(at(compacted, "routes"))) {
        const std::size_t n = 1 + all(at(r, "next")).size();
        std::vector<const Json*> own;
        if (used + n <= legs.size()) own.assign(legs.begin() + std::ptrdiff_t(used), legs.begin() + std::ptrdiff_t(used + n));
        routes.push_back(whole(r, own));
        routes.back()["notes"] = notes(own, at(routes.back(), "polyline"));
        routes.back()["warnings"] = used < ways.size() ? warnings(at(at(at(*ways[used], "routePlanningInfo"), "advisoriesInfo"), "genericAdvisorys")) : Json::array();
        const Json& info = used < ways.size() ? at(*ways[used], "routePlanningInfo") : kNone;
        routes.back()["notices"] = notices(at(at(info, "advisoriesInfo"), "genericAdvisorys"));
        routes.back()["label"] = plain(at(info, "labelDetailText"));   // "Fastest", "Fewer turns"
        if (used < ways.size()) routes.back()["hills"] = plain(at(at(at(*ways[used], "routePlanningInfo"), "routePlanningDescription"), "detail"));   // "Gentle hill"
        used += n;
    }
    return {{"status", at(compacted, "status")}, {"routes", routes}};
}
}  // namespace iosmaps::core::directions
