#pragma once
// apple_directions — iOS Maps' own directions, asked from the phone in C++ (owner 2026-12-19: nav logic in C++, screens in
// Compose). Port of the test app's AppleDirections.java (iosmaps-nav-screens 99a9256, itself a golden-tested port of the box
// relay navroute/apple_directions.py + relay.compact): the same request bytes to gsp-ssl.ls.apple.com/directions.arpc
// (ARPC v1, request type 44, iOS 26.1 client capabilities from GeoServices 24B156), the same decoding and the same compact
// route JSON ({status, routes:[{name, label, distanceMeters, expectedTime, polyline, steps:[{maneuver, sign, spoken, lanes,
// signs ...}], arrival, signals ...}]}).
// Protobuf: schema-driven (data/directions_schema.json, written by tools/directions_schema.py from the same descriptors as
// the Java table, checked identical), presence-preserving ProtoJSON like Python's MessageToDict.
// Verification: tools/directions_golden.cpp replays the Java port's golden fixtures (8 request envelopes byte-for-byte,
// 4 captured routes' compact JSON, full ProtoJSON replies, scalar contracts, malformed headers). Live Apple call: phone.
// Threading: directions() blocks (two HTTPS requests in parallel); call it from a worker thread. Errors throw.
#include <nlohmann/json.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace iosmaps::core::directions {
using Json = nlohmann::json;

struct Request {
    double fromLat = 0, fromLng = 0, toLat = 0, toLng = 0;
    std::string mode = "drive";       // drive | transit | walk | cycle
    bool avoidTolls = false, avoidHighways = false;
    // Rust settings mask: stairs=1, hills=2, busy roads=4; zero preserves the existing request bytes.
    std::uint32_t pedestrianAvoids = 0;
    std::vector<std::array<double, 2>> stops;   // {lat, lng} on the way, in order: a route then carries the stretches after the first stop as "next"
    double departAt = 0, now = 0;     // route planner, Unix seconds: leave then (0 = now), and the time of asking
    bool liveTransit = false;         // route planner: departures as they really run now, not as in the timetable
    std::vector<int> avoidedTransit;  // route planner, Apple's TransitOptionsAvoidedModes: 1 metro, 2 rail, 3 light rail, 4 bus, 5 ferry
    double course = -1;               // the car's course 0..360 at the origin, -1 none
    bool live = false;                // a drive with traffic alerts: routes also carry "alerts" and what tripUpdate needs ("update")
};

// The exact ARPC request (written = with unabbreviated localisation capability, phonetic = without).
std::vector<std::uint8_t> envelope(const Request& request, bool phonetic);
// Both replies (with their 10-byte ARPC header) -> compact JSON. phonetic may be null/empty/malformed (optional).
Json compactFromResponses(const std::vector<std::uint8_t>& written, const std::vector<std::uint8_t>* phonetic, bool live = false,
                          Json* whole = nullptr);   // whole: gets the full decoded written reply
// The rows of the route planner from one written reply: {status, routes: [{name, expectedTime, distanceMeters, arrives (Unix seconds, public transport
// only, else 0), polyline, elevationCm, trafficColors, trafficColorOffsets, steps [text], climb {samples (metres, at even distances), up, down, low, high} or null,
// hills ("Gentle hill" or empty), stairs (how many), warnings [{title, details}], transit (public transport only: departures, leaves, price, signs, advisory, incidents, steps, parts, stations; written in
// apple_planner.cpp)}]}. Stops on the way are joined into one route.
Json plannedFromResponse(const std::vector<std::uint8_t>& written);
constexpr double kAppleEpoch = 978307200;   // Apple counts seconds from 2001, Unix from 1970
std::vector<std::uint8_t> bytesOf(const Json& base64);   // a bytes field of a decoded reply; anything else = empty
Json pointsOf(const Json& basicPoints);                  // one entry of Route.basicPoints -> [[lat, lng]]
// Trip update, as iOS asks every 2 minutes during a drive (owner 2026-12-24, traffic alerts): same address, ARPC type 48. ask = {route (a route's
// "update"), along (metres driven), lat, lng, course, speed, toLat, toLng, avoidTolls, avoidHighways, seconds (since the start), session [2 numbers as
// text], trip (16 characters), last (response id), shown (alert id)}. Reply = {status 0 = fine, last, sessionState, steps [[id, seconds]] still ahead,
// alerts, routes (compact, better or other ways from here)}. An alert = {id, style, type, title, subtitle, spoken (each {text, args}), show, hide,
// incident (metres left to the end of the route), seconds, min, pause, priority, kind (of incident), saved (seconds), buttons [[text, accept]], points}.
std::vector<std::uint8_t> tripUpdateEnvelope(const Json& ask);
Json tripUpdateFromResponse(const std::vector<std::uint8_t>& reply, const Json& ask);
Json tripUpdate(const Json& ask);   // network, blocks
// Network: both requests in parallel, phonetic waited for at most 3 s after the written reply; adds "ms".
Json directions(const Request& request);
Json plan(const Request& request);   // the route planner: one request, plannedFromResponse

// Schema-driven codec (exposed for the golden harness).
Json decode(const std::string& type, const std::uint8_t* bytes, std::size_t size);
std::vector<std::uint8_t> encode(const std::string& type, const Json& tree);

// The schema JSON text: apple_directions_schema.cpp on Android (embedded data/directions_schema.json); the host
// harness provides its own definition reading the file.
std::string_view schemaText();
}  // namespace iosmaps::core::directions
