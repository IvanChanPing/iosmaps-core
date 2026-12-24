// trip_update_check — asks Apple with the app's own request code (apple_directions.cpp) for a drive with traffic alerts and for a trip update
// somewhere along it, prints what came back and saves both as the app would get them. Build box only, uses curl.
// Usage: trip_update_check <directions_schema.json> <out.json> fromLat fromLng toLat toLng metresAlong [slow]
//   slow = the first route avoids highways and tolls, the update does not: a "faster route" alert is due.
// The saved file {directions, update, along} is what tools/nav_session_check replays. How to find a live incident: tools-notes/etau/accident.py.
#include "apple_directions.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
namespace dir = iosmaps::core::directions;
using Json = dir::Json;
static std::string schemaFile;
namespace iosmaps::core::directions {
std::string_view schemaText() {
    static const std::string text = [] { std::ifstream in(schemaFile); std::stringstream s; s << in.rdbuf(); return s.str(); }();
    return text;
}
}  // namespace iosmaps::core::directions

static std::vector<std::uint8_t> post(const std::vector<std::uint8_t>& body, const std::string& tmp) {
    std::ofstream(tmp + ".req", std::ios::binary).write(reinterpret_cast<const char*>(body.data()), std::streamsize(body.size()));
    const std::string cmd = "curl -sS -m 40 -A 'geod/1 CFNetwork/3826.400.120 Darwin/25.1.0' --data-binary @'" + tmp + ".req' -o '" + tmp + ".resp' https://gsp-ssl.ls.apple.com/directions.arpc";
    if (std::system(cmd.c_str()) != 0) throw std::runtime_error("curl");
    std::ifstream in(tmp + ".resp", std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
static void show(const char* what, const Json& alerts) {
    for (const auto& a : alerts)
        std::printf("  %s: %s type %d \"%s\" / \"%s\" / \"%s\" %s show %.0f hide %.0f incident %.0f, %d s, priority %d, kind %d, buttons %s, %zu places\n", what,
                    a["style"].get<std::string>().c_str(), a["type"].get<int>(), a["title"]["text"].get<std::string>().c_str(), a["subtitle"]["text"].get<std::string>().c_str(),
                    a["spoken"]["text"].get<std::string>().c_str(), a["spoken"]["args"].dump().c_str(), a["show"].get<double>(), a["hide"].get<double>(), a["incident"].get<double>(),
                    a["seconds"].get<int>(), a["priority"].get<int>(), a["kind"].get<int>(), a["buttons"].dump().c_str(), a["points"].size());
}

int main(int argc, char** argv) {
    if (argc < 8) { std::fprintf(stderr, "usage: see the top of the file\n"); return 2; }
    schemaFile = argv[1];
    const std::string out = argv[2];
    dir::Request r;
    r.fromLat = std::atof(argv[3]); r.fromLng = std::atof(argv[4]); r.toLat = std::atof(argv[5]); r.toLng = std::atof(argv[6]); r.live = true;
    r.avoidTolls = r.avoidHighways = argc > 8;
    const double along = std::atof(argv[7]);
    const Json d = dir::compactFromResponses(post(dir::envelope(r, false), out), nullptr, true);
    if (d["routes"].empty()) { std::printf("no route: %s\n", d["status"].dump().c_str()); return 1; }
    const Json& route = d["routes"][0];
    std::printf("route %s %.0f m %d s, %zu steps\n", route["name"].dump().c_str(), route["distanceMeters"].get<double>(), route["expectedTime"].get<int>(), route["steps"].size());
    show("route", route["alerts"]);
    double lat = r.fromLat, lng = r.fromLng, done = 0;
    for (std::size_t i = 1; i < route["polyline"].size() && done < along; ++i) {
        const auto &a = route["polyline"][i - 1], &b = route["polyline"][i];
        const double k = std::cos(a[0].get<double>() * M_PI / 180);
        done += std::hypot(b[0].get<double>() - a[0].get<double>(), (b[1].get<double>() - a[1].get<double>()) * k) * 111195;
        lat = b[0]; lng = b[1];
    }
    const Json ask = {{"route", route["update"]}, {"along", along}, {"lat", lat}, {"lng", lng}, {"course", -1}, {"speed", 12}, {"toLat", r.toLat}, {"toLng", r.toLng},
                      {"avoidTolls", false}, {"avoidHighways", false}, {"seconds", 65}, {"session", {"1234567890123456789", "9876543210987654321"}},
                      {"trip", "abcdefghijklmnop"}, {"last", ""}, {"shown", ""}};
    const Json u = dir::tripUpdateFromResponse(post(dir::tripUpdateEnvelope(ask), out), ask);
    std::printf("update status %d, steps %s, %zu other routes", u["status"].get<int>(), u["steps"].dump().substr(0, 90).c_str(), u["routes"].size());
    for (const auto& n : u["routes"]) std::printf(" [%s %d s %zu steps]", n["name"].dump().c_str(), n["expectedTime"].get<int>(), n["steps"].size());
    std::printf("\n");
    show("update", u["alerts"]);
    std::ofstream(out) << Json{{"directions", d}, {"update", u}, {"along", along}}.dump();
    std::remove((out + ".req").c_str()); std::remove((out + ".resp").c_str());
    return u["status"] == 0 ? 0 : 1;
}
