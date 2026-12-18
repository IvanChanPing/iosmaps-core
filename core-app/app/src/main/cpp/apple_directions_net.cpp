// apple_directions_net.cpp — the network half of apple_directions.hpp (kept apart so tools/directions_golden.cpp needs no curl).
// Port of AppleDirections.directions/fetch: both requests (written + phonetic) at once; a written failure throws; the
// phonetic reply is optional and waited for at most 3 s after the written one. POST https://gsp-ssl.ls.apple.com/directions.arpc
// with iOS's User-Agent and the Content-Type the Python relay sent (urllib's default for a byte body), net.hpp (curl +
// BoringSSL, peer verified). Logging: "directions ..." lines in the core log (auto-uploaded). Status: phone UNVERIFIED.
#include "apple_directions.hpp"
#include "diag.hpp"
#include "net.hpp"
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <stdexcept>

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
}  // namespace

Json directions(const Request& request) {
    const auto t0 = std::chrono::steady_clock::now();
    auto written = start(request, false);
    auto phonetic = start(request, true);
    const auto wr = written.get();   // throws the written failure
    std::vector<std::uint8_t> ph;
    bool havePhonetic = false;
    if (phonetic.wait_for(std::chrono::seconds(3)) == std::future_status::ready) {
        try { ph = phonetic.get(); havePhonetic = true; } catch (const std::exception& e) { diag::log("directions phonetic failed: %s", e.what()); }
    } else diag::log("directions phonetic reply later than 3 s after the written one: not used");
    Json result = compactFromResponses(wr, havePhonetic ? &ph : nullptr);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    result["ms"] = ms;
    diag::log("directions %s routes=%zu phonetic=%d ms=%lld", request.mode.c_str(), result["routes"].size(), havePhonetic ? 1 : 0,
              static_cast<long long>(ms));
    return result;
}
}  // namespace iosmaps::core::directions
