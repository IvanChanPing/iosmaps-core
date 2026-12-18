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
    double course = -1;               // the car's course 0..360 at the origin, -1 none
};

// The exact ARPC request (written = with unabbreviated localisation capability, phonetic = without).
std::vector<std::uint8_t> envelope(const Request& request, bool phonetic);
// Both replies (with their 10-byte ARPC header) -> compact JSON. phonetic may be null/empty/malformed (optional).
Json compactFromResponses(const std::vector<std::uint8_t>& written, const std::vector<std::uint8_t>* phonetic);
// Network: both requests in parallel, phonetic waited for at most 3 s after the written reply; adds "ms".
Json directions(const Request& request);

// Schema-driven codec (exposed for the golden harness).
Json decode(const std::string& type, const std::uint8_t* bytes, std::size_t size);
std::vector<std::uint8_t> encode(const std::string& type, const Json& tree);

// The schema JSON text: apple_directions_schema.cpp on Android (embedded data/directions_schema.json); the host
// harness provides its own definition reading the file.
std::string_view schemaText();
}  // namespace iosmaps::core::directions
