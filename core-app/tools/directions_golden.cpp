// directions_golden.cpp — host parity harness for app/src/main/cpp/apple_directions.cpp: the same checks as the test app's
// GoldenTest.java (projects/iosmaps-core/navport/dirport/out), on the same fixtures: 8 request envelopes byte-for-byte,
// 4 captured routes' compact JSON, 8 full ProtoJSON replies, 6 compact edge cases, the scalar contracts, wire and ARPC
// header checks. Numbers compare with relative tolerance 1e-9; strings, booleans and nulls exactly; key sets exactly.
// Build + run (host, no Android): see tools/directions_golden.sh. Exit status 0 = all passed.
#include "apple_directions.hpp"
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

using iosmaps::core::directions::Json;
namespace dir = iosmaps::core::directions;

static std::string gSchemaPath, gRoot, gOut;
std::string_view dir::schemaText() {
    static const std::string text = [] { std::ifstream f(gSchemaPath, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); }();
    return text;
}
static std::vector<std::uint8_t> readBytes(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("missing " + p);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(f), {});
}
static bool exists(const std::string& p) { return std::ifstream(p).good(); }
static Json readJson(const std::string& p) { const auto b = readBytes(p); return Json::parse(b.begin(), b.end()); }
static int failures = 0; static long assertions = 0;

static void same(const Json& a, const Json& b, const std::string& path) {
    ++assertions;
    if (a.is_null() || b.is_null()) { if (!(a.is_null() && b.is_null())) throw std::runtime_error(path + " null mismatch"); return; }
    if (a.is_object() && b.is_object()) {
        for (const auto& [k, v] : a.items()) if (!b.contains(k)) throw std::runtime_error(path + " missing key " + k);
        for (const auto& [k, v] : b.items()) if (!a.contains(k)) throw std::runtime_error(path + " extra key " + k);
        for (const auto& [k, v] : a.items()) same(v, b.at(k), path + "." + k);
    } else if (a.is_array() && b.is_array()) {
        if (a.size() != b.size()) throw std::runtime_error(path + " lengths " + std::to_string(a.size()) + " != " + std::to_string(b.size()));
        for (std::size_t i = 0; i < a.size(); ++i) same(a[i], b[i], path + "[" + std::to_string(i) + "]");
    } else if (a.is_number() && b.is_number()) {
        const double x = a.get<double>(), y = b.get<double>();
        if (!(x == y || std::abs(x - y) <= 1e-9 * std::max(std::abs(x), std::abs(y))))
            throw std::runtime_error(path + " numbers " + a.dump() + " != " + b.dump());
    } else if (a.type() != b.type() || a != b) {
        throw std::runtime_error(path + " expected=" + a.dump() + " actual=" + b.dump());
    }
}
static void test(const std::string& name, const std::function<void()>& body) {
    try { body(); std::cout << "PASS " << name << "\n"; }
    catch (const std::exception& e) { ++failures; std::cout << "FAIL " << name << ": " << e.what() << "\n"; }
}
static void envelopes(const std::string& name, bool phonetic) {
    const Json c = readJson(gRoot + "/" + name + ".case.json");
    dir::Request r;
    r.fromLat = c["from"][0].get<double>(); r.fromLng = c["from"][1].get<double>(); r.toLat = c["to"][0].get<double>(); r.toLng = c["to"][1].get<double>();
    r.mode = c["mode"].get<std::string>();
    r.avoidTolls = c.value("avoid_tolls", false); r.avoidHighways = c.value("avoid_highways", false); r.course = c.value("course", -1.0);
    const auto actual = dir::envelope(r, phonetic);
    const auto expected = readBytes(gRoot + "/" + name + (phonetic ? ".ph" : ".wr") + ".req.bin");
    std::size_t first = 0;
    while (first < std::min(expected.size(), actual.size()) && expected[first] == actual[first]) ++first;
    ++assertions;
    if (expected != actual) throw std::runtime_error("envelope lengths " + std::to_string(expected.size()) + "/" + std::to_string(actual.size()) +
                                                     " first difference byte " + std::to_string(first));
}
static void compactCase(const std::string& name, bool extra) {
    const std::string base = extra ? gOut : gRoot;
    const std::string ph = base + "/" + name + ".ph.resp.bin";
    std::vector<std::uint8_t> phb;
    const bool hasPh = exists(ph);
    if (hasPh) phb = readBytes(ph);
    Json actual = dir::compactFromResponses(readBytes(base + "/" + name + ".wr.resp.bin"), hasPh ? &phb : nullptr);
    std::ofstream(gOut + "/" + name + ".cpp-actual.json") << actual.dump(2);
    // Added for the nav camera after the Java port's fixtures were made: checked here, then left out of the comparison.
    for (auto& r : actual.at("routes")) {
        if (!r.at("cameraMarks").is_array()) throw std::runtime_error("cameraMarks");
        r.erase("cameraMarks");
        for (auto& s : r.at("steps")) {
            if (!s.at("endsOnFreeway").is_boolean() || !s.at("maneuverNumber").is_number_integer()) throw std::runtime_error("nav camera step fields");
            s.erase("endsOnFreeway"); s.erase("maneuverNumber"); s.erase("timeParts"); s.erase("maneuverStartCm");
        }
    }
    same(readJson(base + "/" + name + ".expected.json"), actual, name);
}

int main(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: directions_golden <directions_schema.json> <dirport dir>\n"; return 2; }
    gSchemaPath = argv[1]; gRoot = std::string(argv[2]) + "/fx"; gOut = std::string(argv[2]) + "/out";
    std::cout << "Offline C++ parity tests (apple_directions.cpp); no network calls\n";
    const char* cases[] = {"sf_drive", "sf_avoid_course", "sf_walk", "bk_long"};
    // Captured SF walk coordinates; both variants must carry the actual walking/cycling preference fields.
    // Request headers have three length-prefixed strings, unlike the fixed ten-byte response header.
    test("walking and cycling preference wire fields", [&] {
        const auto c = readJson(gRoot + "/sf_walk.case.json");
        for (const std::string mode : {"walk", "cycle"}) {
            dir::Request r;
            r.fromLat = c["from"][0]; r.fromLng = c["from"][1]; r.toLat = c["to"][0]; r.toLng = c["to"][1];
            r.mode = mode; r.pedestrianAvoids = 7;
            for (const bool phonetic : {false, true}) {
                const auto bytes = dir::envelope(r, phonetic);
                std::size_t offset = 2;
                for (int string = 0; string < 3; ++string) {
                    if (offset + 2 > bytes.size()) throw std::runtime_error("request header truncated");
                    const auto length = (std::size_t(bytes[offset]) << 8) | bytes[offset + 1];
                    offset += 2 + length;
                }
                if (offset + 8 > bytes.size()) throw std::runtime_error("request metadata truncated");
                offset += 8; // request type and body byte count, each u32 big endian
                const auto decoded = dir::decode("geo.DirectionsRequest", bytes.data() + offset, bytes.size() - offset);
                const auto& a = decoded.at("routeAttributes");
                const auto& prefs = mode == "walk" ? a.at("walkingOptions").at("walkingUserPreferences")
                                                   : a.at("cyclingOptions").at("cyclingUserPreferences");
                same(Json{{"avoidStairs", true}, {"avoidHills", true}, {"avoidBusyRoads", true}}, prefs, mode);
            }
        }
    });
    for (const char* n : cases) {
        const std::string name = n;
        test(name + " written envelope bytes", [&] { envelopes(name, false); });
        test(name + " phonetic envelope bytes", [&] { envelopes(name, true); });
        test(name + " compact JSON", [&] { compactCase(name, false); });
    }
    for (const char* n : cases) for (const char* kind : {"wr", "ph"}) {
        const std::string name = n, k = kind;
        test(name + " " + k + " full ProtoJSON", [&] {
            const auto raw = readBytes(gRoot + "/" + name + "." + k + ".resp.bin");
            same(readJson(gOut + "/" + name + "." + k + ".resp.bin.raw.json"), dir::decode("geo.DirectionsResponse", raw.data() + 10, raw.size() - 10), "raw");
        });
    }
    for (const char* n : {"extra_null_sf_drive", "extra_null_sf_avoid_course", "extra_null_sf_walk", "extra_null_bk_long", "extra_basic", "extra_plain"}) {
        const std::string name = n;
        test(name + " compact JSON", [&] { compactCase(name, true); });
    }
    const Json scalars = readJson(gOut + "/scalar-tests.json");
    test("scalar contracts (" + std::to_string(scalars.size()) + ")", [&] {
        for (std::size_t i = 0; i < scalars.size(); ++i) {
            const Json& s = scalars[i];
            const std::string type = s["type"].get<std::string>();
            // base64 via the codec's own bytes decoding: wrap in a bytes-typed JSON round trip is not available, so decode here
            static const std::string A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::vector<std::uint8_t> bytes; std::uint32_t acc = 0; int bits = 0;
            for (char ch : s["bytes"].get<std::string>()) { if (ch == '=') break; acc = (acc << 6) | std::uint32_t(A.find(ch)); bits += 6;
                if (bits >= 8) { bits -= 8; bytes.push_back(std::uint8_t((acc >> bits) & 0xFF)); } }
            const Json& expected = s["expected"];
            same(expected, dir::decode(type, bytes.data(), bytes.size()), "scalar[" + std::to_string(i) + "]");
            const std::string text = expected.dump();
            if (text.find("Infinity") == std::string::npos && text.find("NaN") == std::string::npos) {
                const auto enc = dir::encode(type, expected);
                same(expected, dir::decode(type, enc.data(), enc.size()), "scalar roundtrip[" + std::to_string(i) + "]");
            }
        }
    });
    test("unknown field ignored; singular message merge; expanded/packed repeated", [&] {
        const std::uint8_t unknown[] = {0xf8, 0x7f, 1};
        same(Json::object(), dir::decode("geo.Step", unknown, 3), "unknown");
        const Json expected = Json::parse(R"({"waypointLocation":{"location":{"latLng":{"lat":1,"lng":2}}}})");
        auto a = dir::encode("geo.WaypointTyped", Json::parse(R"({"waypointLocation":{"location":{"latLng":{"lat":1}}}})"));
        const auto b = dir::encode("geo.WaypointTyped", Json::parse(R"({"waypointLocation":{"location":{"latLng":{"lng":2}}}})"));
        a.insert(a.end(), b.begin(), b.end());
        same(expected, dir::decode("geo.WaypointTyped", a.data(), a.size()), "merge");
        const std::uint8_t packed[] = {0xb0, 1, 0, 0xb2, 1, 2, 1, 2};
        same(Json::parse(R"({"trafficColors":[0,1,2]})"), dir::decode("geo.Route", packed, sizeof packed), "packed");
    });
    test("ARPC rejects version/type/length/truncation", [&] {
        const auto raw = readBytes(gRoot + "/sf_drive.wr.resp.bin");
        for (std::size_t offset : {1, 5, 9}) {
            auto bad = raw; bad[offset] ^= 1; bool threw = false;
            try { dir::compactFromResponses(bad, nullptr); } catch (const std::exception&) { threw = true; }
            ++assertions; if (!threw) throw std::runtime_error("bad header at " + std::to_string(offset));
        }
        for (std::size_t length : {std::size_t(0), std::size_t(9), raw.size() - 1}) {
            const std::vector<std::uint8_t> cut(raw.begin(), raw.begin() + std::ptrdiff_t(length)); bool threw = false;
            try { dir::compactFromResponses(cut, nullptr); } catch (const std::exception&) { threw = true; }
            ++assertions; if (!threw) throw std::runtime_error("truncation " + std::to_string(length));
        }
        const std::vector<std::uint8_t> empty;
        same(dir::compactFromResponses(raw, nullptr), dir::compactFromResponses(raw, &empty), "optional malformed phonetic");
    });
    std::cout << "Assertions: " << assertions << "; failures: " << failures << "\n";
    if (failures) { std::cout << failures << " test groups failed\n"; return 1; }
    std::cout << "ALL TESTS PASSED\n";
    return 0;
}
