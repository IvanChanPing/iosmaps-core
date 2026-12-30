// apple_directions_net.cpp — the network half of apple_directions.hpp (kept apart so tools/directions_golden.cpp needs no curl).
// Port of AppleDirections.directions/fetch: both requests (written + phonetic) at once; a written failure throws; the
// phonetic reply is optional and waited for at most 3 s after the written one. POST https://gsp-ssl.ls.apple.com/directions.arpc
// with iOS's User-Agent and the Content-Type the Python relay sent (urllib's default for a byte body), net.hpp (curl +
// BoringSSL, peer verified). Logging: "directions ..." lines in the core log (auto-uploaded). Status: phone UNVERIFIED.
#include "apple_directions.hpp"
#include "core.hpp"
#include "diag.hpp"
#include <cmath>
#include "net.hpp"
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <stdexcept>

extern "C" std::uint32_t ui_route_avoids(std::uint32_t transport);

namespace iosmaps::core::directions {
namespace {
std::vector<std::uint8_t> fetch(const std::vector<std::uint8_t>& request) {
    const net::Headers headers = {{"User-Agent", "geod/1 CFNetwork/3826.400.120 Darwin/25.1.0"},
                                  {"Content-Type", "application/x-www-form-urlencoded"}};
    const auto r = net::post("https://gsp-ssl.ls.apple.com/directions.arpc", std::string(request.begin(), request.end()), headers);
    if (r.status != 200) throw std::runtime_error("Apple directions HTTP " + std::to_string(r.status) + (r.error.empty() ? "" : " " + r.error));
    return r.body;   // ARPC header/body checked by compactFromResponses (written throws, phonetic optional)
}
// Detached worker + promise: unlike std::async, dropping the future never waits, so a late phonetic request (bounded by
// net.hpp's 30 s limit) does not hold up the route (Java: executor shutdown without waiting).
std::future<std::vector<std::uint8_t>> start(const Request& request, bool phonetic) {
    auto done = std::make_shared<std::promise<std::vector<std::uint8_t>>>();
    auto future = done->get_future();
    std::thread([done, request, phonetic] {
        try { done->set_value(fetch(envelope(request, phonetic))); } catch (...) { done->set_exception(std::current_exception()); }
    }).detach();
    return future;
}
void heights(const Json& result) {
    // Route heights (owner 2026-12-21 item 22): each route's polyline + elevationCm to core, so its route line can rise onto the
    // raised roads. One hook for both callers (NativeCore.directions preview and the nav session). Same doubles as the JSON
    // Kotlin gets, so markLine finds them by exact lat/lon.
    for (const auto& r : result["routes"]) {
        if (!r.is_object() || !r.contains("polyline") || !r.contains("elevationCm")) continue;
        const auto& pl = r["polyline"];
        const auto& el = r["elevationCm"];
        if (!pl.is_array() || !el.is_array() || pl.size() != el.size()) continue;
        std::vector<double> ll; std::vector<float> metres;
        ll.reserve(2 * pl.size()); metres.reserve(pl.size());
        bool ok = true;
        for (std::size_t i = 0; i < pl.size() && ok; ++i) {
            const auto& p = pl[i];
            ok = p.is_array() && p.size() >= 2 && p[0].is_number() && p[1].is_number();
            if (!ok) break;
            ll.push_back(p[0].get<double>()); ll.push_back(p[1].get<double>());
            metres.push_back(el[i].is_number() ? float(el[i].get<double>() / 100.0) : NAN);
        }
        if (ok) core::routeHeights(ll, metres);
    }
}
}  // namespace

Json directions(const Request& request) {
    const auto t0 = std::chrono::steady_clock::now();
    // Snapshot Rust's persisted preference values once, before either parallel request is launched.
    // Preview, reroute and live-trip callers therefore use identical options; defaults preserve golden requests.
    Request configured = request;
    configured.pedestrianAvoids = ui_route_avoids(request.mode == "walk" ? 2 : request.mode == "cycle" ? 3 : 0);
    auto written = start(configured, false);
    auto phonetic = start(configured, true);
    const auto wr = written.get();   // throws the written failure
    std::vector<std::uint8_t> ph;
    bool havePhonetic = false;
    if (phonetic.wait_for(std::chrono::seconds(3)) == std::future_status::ready) {
        try { ph = phonetic.get(); havePhonetic = true; } catch (const std::exception& e) { diag::log("directions phonetic failed: %s", e.what()); }
    } else diag::log("directions phonetic reply later than 3 s after the written one: not used");
    Json result = compactFromResponses(wr, havePhonetic ? &ph : nullptr, request.live);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    result["ms"] = ms;
    diag::log("directions %s routes=%zu phonetic=%d ms=%lld", request.mode.c_str(), result["routes"].size(), havePhonetic ? 1 : 0,
              static_cast<long long>(ms));
    heights(result);
    return result;
}

Json plan(const Request& request) {
    Request configured = request;
    configured.pedestrianAvoids = ui_route_avoids(request.mode == "walk" ? 2 : request.mode == "cycle" ? 3 : 0);
    configured.liveTransit = request.departAt <= 0;
    Json result = plannedFromResponse(fetch(envelope(configured, false)));
    diag::log("directions plan %s stops=%zu later=%d routes=%zu", request.mode.c_str(), request.stops.size(), request.departAt > 0 ? 1 : 0, result["routes"].size());
    heights(result);
    for (auto& r : result["routes"]) r.erase("elevationCm");   // the map has them now
    return result;
}

Json tripUpdate(const Json& ask) {
    Json result = tripUpdateFromResponse(fetch(tripUpdateEnvelope(ask)), ask);
    diag::log("directions trip update status=%d steps=%zu alerts=%zu routes=%zu", result["status"].get<int>(), result["steps"].size(), result["alerts"].size(), result["routes"].size());
    heights(result);
    return result;
}
}  // namespace iosmaps::core::directions
