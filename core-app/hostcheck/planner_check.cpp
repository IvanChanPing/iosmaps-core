// planner_check.cpp — the route planner's rows from three real replies of Apple's directions server (fixtures/planner, asked 2026-12-30:
// Grand Central to the Brooklyn Bridge by train, Coit Tower to the Ferry Building on foot, the first by car with a stop at Madison Square),
// and the request fields for a later departure and unwanted kinds of transport. Expected numbers are Apple's own, read from the replies.
// Usage: planner_check <directions_schema.json> <fixtures/planner>. Exit 0 = all passed.
#include "apple_directions.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>

using namespace iosmaps::core::directions;
static std::string schemaPath;
std::string_view iosmaps::core::directions::schemaText() {
    static const std::string text = [] { std::ifstream f(schemaPath, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); }();
    return text;
}
static int failed = 0;
static void check(bool ok, const std::string& what) { if (!ok) { ++failed; std::cout << "FAIL " << what << "\n"; } }
static double length(const Json& line) {
    double m = 0;
    for (std::size_t i = 1; i < line.size(); ++i) {
        const double lat = line[i][0].get<double>(), dy = (lat - line[i - 1][0].get<double>()) * 111194.93;
        const double dx = (line[i][1].get<double>() - line[i - 1][1].get<double>()) * 111194.93 * std::cos(lat * 0.017453292519943295);
        m += std::hypot(dx, dy);
    }
    return m;
}
static Json attributes(const Request& r) {
    const auto b = envelope(r, false);
    std::size_t at = 2;
    for (int i = 0; i < 3; ++i) at += 2 + ((std::size_t(b[at]) << 8) | b[at + 1]);
    at += 8;
    return decode("geo.DirectionsRequest", b.data() + at, b.size() - at).at("routeAttributes");
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    schemaPath = argv[1];
    const auto read = [&](const char* name) { std::ifstream f(std::string(argv[2]) + "/" + name, std::ios::binary); return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(f), {}); };
    try {
        const Json train = plannedFromResponse(read("transit.bin")).at("routes");
        check(train.size() == 1, "one train route");
        const Json& t = train.at(0);
        const Json& ride = t.at("transit");
        std::cout << ride.at("steps").dump(1) << "\n" << ride.at("signs").dump() << "\n" << t.at("name") << " " << length(t.at("polyline")) << " m\n";
        check(t.at("expectedTime") == 1640, "train seconds");
        check(t.at("distanceMeters") == 799 + 353 + 397 + 672 + 524 + 654 + 385 + 460 + 734 + 76 + 1030, "train metres");
        check(std::abs(length(t.at("polyline")) - t.at("distanceMeters").get<double>()) < 200, "the line is as long as the trip");
        check(t.at("arrives").get<double>() > 1798500000, "arrival is a Unix time");
        const auto say = [](const Json& pieces) {   // a sentence, the diamond of an express as <6>
            std::string s;
            for (const auto& p : pieces) s += p.contains("line") ? (p.at("shape") == 240387 ? "<" + p.at("line").get<std::string>() + ">" : p.at("line").get<std::string>()) : p.contains("t") ? p.at("t").get<std::string>() : "#";
            return s;
        };
        std::string order;
        for (const auto& s : ride.at("steps")) {
            order += s.at("icon").get<std::string>() + " ";
            check(!say(s.at("title")).empty() && say(s.at("title")).find('{') == std::string::npos, "a step has words: " + say(s.at("title")));
            if (s.at("icon") == "board") {
                check(say(s.at("title")) == "Board the 4, 5, 6 or <6> train", "the trains by name");
                check(s.at("title").at(1).at("color").get<std::uint32_t>() >> 24 == 0xFF, "a sign has its colour");
                check(!s.at("departures").at("times").empty(), "the board of the station");
                check(s.at("logo") == 11, "the logo of the operator (MTA Subway)");
                check(s.at("sign").is_null(), "several lines: the logo, not one sign");
                check(!s.at("station").get<std::string>().empty() && !s.at("trips").empty() && s.at("at").size() == 1, "what the card of the line needs");
            }
            if (s.at("icon") == "exit") {
                const Json& r = s.at("ride");
                check(r.at("from") == "Grand Central–42 St" && r.at("to") == "Brooklyn Bridge–City Hall" && r.at("stops").size() == 1 && r.at("stops")[0].at("name") == "14 St–Union Sq", "from, to and the one stop between: Apple says Ride 2 stops, seven stations are marked as skipped");
                check(!say(r.at("text")).empty(), "how long the ride is");
            }
        }
        check(ride.at("doors").size() == 1 && ride.at("doors")[0].at("name") == "Park Row / City Hall Park, S", "the exit to take");
        check(ride.at("steps")[1].at("every")[1].at("s") == 120, "how often the train runs");
        check(ride.at("incidents")[0].at("title") == "Station skipped Woodlawn-bound", "a warning by its full name");
        check(order == "start board exit walk arrive ", "the steps in order: " + order);
        check(ride.at("departures").at("words").size() == 3 && ride.at("departures").at("times").at(0) == 820332720 + 978307200 && !ride.at("departures").at("live").get<bool>(), "next trains, from the timetable");
        check(ride.at("price").at("price") == 3.0 && ride.at("price").at("currency") == "USD", "price");
        check(ride.at("signs").size() == 2 && ride.at("signs")[0].size() == 5 && ride.at("signs")[0][0].at("warn") == true && ride.at("signs")[1][1].at("s") == 867, "signs of the card");
        check(ride.at("advisory") == "Burnside Av skipped on 4" && ride.at("incidents").size() == 1, "warnings");
        std::size_t next = 0;
        for (const auto& p : ride.at("parts")) { check(p.at("from") == next && p.at("to") > p.at("from"), "the parts follow each other"); next = p.at("to").get<std::size_t>(); }
        check(next + 1 == t.at("polyline").size() && ride.at("parts").front().at("color") != 0 && ride.at("parts").back().at("color") == 0, "the parts cover the line: a ride, then a walk");
        const Json& dots = ride.at("stations");
        check(dots.size() == 3 && dots.front().at("end") == true && dots.back().at("end") == true && dots[1].at("end") == false, "stations of the ride");

        // Asked 2026-12-31, Flushing to Columbus Circle: Apple counts 7, 5, 1 / 14, 3 / 7, 5 stops; the E runs past three of its stations.
        int rides = 0, lines = 0;
        const Json express = plannedFromResponse(read("express.bin")).at("routes");   // named: a loop over a part of a temporary reads freed memory (before C++23)
        for (const auto& r : express) {
            ++lines;
            std::size_t shown = 0, counted = 0;
            for (const auto& s : r.at("transit").at("steps")) {
                check(s.at("area").is_array() && s.at("area").size() == 4 && s.at("area")[0] <= s.at("area")[2] && s.at("area")[1] <= s.at("area")[3], "where a step happens");
                if (s.at("icon") != "exit") continue;
                const Json& ride_ = s.at("ride"); ++rides;
                const std::string words = say(ride_.at("text"));
                check(words.rfind("Ride " + std::to_string(ride_.at("stops").size() + 1) + " stop", 0) == 0, "as many stops as Apple counts: " + words);
                double before = 0;
                for (const auto& stop : ride_.at("stops")) {
                    check(!stop.at("name").get<std::string>().empty() && stop.at("s").get<double>() > before, "minutes since boarding go up");
                    before = stop.at("s").get<double>();
                    check(stop.at("name") != "65 St" && stop.at("name") != "Northern Blvd" && stop.at("name") != "36 St", "a skipped station is not listed");
                }
                check(ride_.at("s").get<double>() > before, "the last station comes last");
                shown += ride_.at("stops").size() + 2;
            }
            counted = r.at("transit").at("stations").size();
            check(shown == counted, "a dot for every stop of the rides, none for skipped stations");
        }
        check(lines == 3 && rides == 7, "all rides of the reply");

        const Json paid = plannedFromResponse(read("tolls.bin")).at("routes");   // Grand Central to Newark Airport by car
        check(paid.size() == 3 && paid[0].at("label") == "Fastest" && paid[1].at("label") == "" && paid[2].at("label") == "Fewer turns", "Apple's words for the routes");
        check(paid[0].at("notices").size() == 2 && paid[0].at("notices")[0].at("text") == "Tolls required" && paid[0].at("notices")[0].at("kind") == 3 && paid[0].at("notices")[0].at("more") == false, "tolls");
        check(paid[0].at("notices")[1].at("text") == "Congestion charge and other advisories" && paid[0].at("notices")[1].at("more") == true && paid[0].at("warnings").size() == 2, "congestion charge with its cards");

        const Json foot = plannedFromResponse(read("walk.bin")).at("routes");
        check(foot.size() == 1 && foot[0].at("distanceMeters") == 1649 && foot[0].at("expectedTime") == 1489, "walk time and distance");
        const Json& c = foot[0].at("climb");
        check(c.at("samples").size() == 48 && c.at("up") == 4.05 && c.at("down") == 87.24, "climb");
        check(c.at("samples").front() == 85.88 && std::abs(c.at("samples").back().get<double>() - 2.69) < 1e-9, "climb from start to end");
        check(!foot[0].at("steps").empty() && foot[0].at("elevationCm").size() == foot[0].at("polyline").size(), "walk steps and heights");

        check(c.at("low") == 1.97 && c.at("high") == 87.06, "heights the chart spans");
        const Json& marks = foot[0].at("notes");
        check(marks.size() == 6 && marks[0].at("kind") == 3 && marks[2].at("kind") == 1 && marks[5].at("kind") == 2 && marks[5].at("title") == "Stairs" && marks[5].at("text") == "This area has stairs going up.", "stairs and their direction");
        check(length(Json::array({foot[0].at("polyline")[0], Json::array({marks[0].at("lat"), marks[0].at("lng")})})) < 38, "the first stairs lie 37 m along the way");
        check( foot[0].at("warnings").size() == 1 && foot[0].at("warnings")[0].at("title") == "Coastal Flood Warning" &&
              foot[0].at("warnings")[0].at("details").get<std::string>().find(" https://weatherkit.apple.com/") != std::string::npos, "stairs and the flood warning of the walk");

        const Json car = plannedFromResponse(read("stops.bin")).at("routes");
        check(car.size() == 1 && car[0].at("distanceMeters") == 2107 + 7554 && car[0].at("expectedTime") == 475 + 819, "both stretches of a trip with a stop");
        check(car[0].at("trafficColorOffsets") == Json::array({0, 2107}), "traffic goes on after the stop");
        check(std::abs(length(car[0].at("polyline")) - 9661) < 150, "line through the stop");
    } catch (const std::exception& e) { check(false, e.what()); }

    Request r; r.fromLat = 40.7527; r.fromLng = -73.9772; r.toLat = 40.7061; r.toLng = -73.9969; r.mode = "transit";
    check(!attributes(r).contains("timepoint") && !attributes(r).contains("transitOptions"), "leaving now asks as before");
    r.departAt = 1800000000; r.now = 1799990000; r.avoidedTransit = {4, 5};
    const Json a = attributes(r);
    check(a.at("timepoint").at("time") == 1800000000 - 978307200 && a.at("timepoint").at("currentUserTime") == 1799990000 - 978307200, "later departure");
    check(a.at("transitOptions").at("avoidedModes") == Json::array({"TRANSIT_OPTIONS_AVOIDED_MODES_AVOID_BUS", "TRANSIT_OPTIONS_AVOIDED_MODES_AVOID_FERRY"}), "no bus, no ferry");
    r = Request{}; r.fromLat = 40.7527; r.fromLng = -73.9772; r.toLat = 40.7061; r.toLng = -73.9969; r.mode = "transit"; r.liveTransit = true;
    check(attributes(r).at("transitOptions").contains("routingBehavior") && !attributes(r).at("transitOptions").contains("avoidedModes"), "live departures");
    const auto good = read("transit.bin");
    for (std::size_t n = 0; n < good.size(); n += 97) {   // damaged replies: an error or fewer rows, never a crash
        auto bad = good; bad[std::max<std::size_t>(n, 10)] ^= 0x15;
        try { plannedFromResponse(bad); } catch (const std::exception&) {}
    }
    std::cout << (failed ? "planner_check FAILED\n" : "planner_check passed\n");
    return failed ? 1 : 0;
}
