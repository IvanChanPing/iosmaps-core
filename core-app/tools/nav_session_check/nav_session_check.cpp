// nav_session_check — host check for nav_session.cpp (2026-12-19). The route source returns a golden compact route
// (navport/dirport/fx/*.expected.json, the same replies the directions golden test checks) or a scripted error; the
// clock and GPS are scripted. Checks: phases, 4xx not retried, transient retries, reroute (ok + failed keeps the route),
// prompts once per window and their text, alerts-only voice, steps-only, end, spokenDistance, traffic alerts and trip updates. Exit 0 = all passed.
// Run: tools/nav_session_check/run.sh <nlohmann single_include> <dirport fx dir>   (NAVCHECK_LOG=1 prints the session log)
#include "apple_directions.hpp"
#include "diag.hpp"
#include "nav_session.hpp"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>

namespace iosmaps::core {
namespace diag {
void log(const char* format, ...) {
    if (!std::getenv("NAVCHECK_LOG")) return;
    va_list a; va_start(a, format); std::vfprintf(stderr, format, a); va_end(a); std::fputc('\n', stderr);
}
}  // namespace diag
namespace directions {
Json directions(const Request&) { throw std::runtime_error("network not used on host"); }
Json tripUpdate(const Json&) { throw std::runtime_error("network not used on host"); }
}
}  // namespace iosmaps::core

using namespace iosmaps::core;
using Json = directions::Json;
static int failures = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static std::int64_t nowMs = 1'700'000'000'000;
static std::string reply;                  // route text the source returns
static std::vector<std::string> errors;    // scripted errors, used first (one per call)
static int calls = 0;
static std::string lastMode;                // drive / walk / cycle of the last request
static nav::Places lastStops;                // the stops of the last request
static bool lastLive = false;               // the last request asked for traffic alerts
static std::string updateReply;             // what the trip update returns
static Json lastAsk; static int updateCalls = 0;
static Json state() { return Json::parse(nav::awaitState(-1))["state"]; }
static void step(std::int64_t ms) { nowMs += ms; nav::testDrain(); }
static std::string phase() { return state()["phase"].get<std::string>(); }

struct Drive {   // scripted GPS along route 0 (a NavEngine is used only for its pointAt / courseAt geometry)
    std::unique_ptr<nav::NavEngine> geo; double total = 0;
    explicit Drive(const Json& r) {
        std::vector<std::array<double, 2>> poly;
        for (const auto& p : r["polyline"]) poly.push_back({p[0].get<double>(), p[1].get<double>()});
        std::vector<int> e, s; std::vector<double> d;
        for (const auto& st : r["steps"]) { e.push_back(st["endIndex"].get<int>()); d.push_back(st["distanceMeters"].get<double>()); s.push_back(st["expectedTime"].get<int>()); }
        geo = std::make_unique<nav::NavEngine>(poly, e, d, s, std::nullopt, 0);
        total = geo->totalMeters();
    }
    nav::Fix at(double along, double offsetM = 0) const {
        const auto p = geo->pointAt(along); const double c = geo->courseAt(along);
        nav::Fix f; f.lat = p[0]; f.lng = p[1]; f.accuracy = 5; f.course = c; f.courseAccuracy = 10; f.speed = 15; f.timeMs = nowMs;
        if (offsetM != 0) {   // sideways, to the right of the route
            const double b = (c + 90) * M_PI / 180;
            f.lat += offsetM * std::cos(b) / 111320.0; f.lng += offsetM * std::sin(b) / (111320.0 * std::cos(p[0] * M_PI / 180));
            f.course = -1;
        }
        return f;
    }
};

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: nav_session_check <dirport fx dir>\n"); return 2; }
    nav::testHooks([](const std::string& mode, bool live, double, double, double, double, bool, bool, double, const nav::Places& stops) -> std::string {
        lastMode = mode; lastLive = live; lastStops = stops;
        ++calls;
        if (!errors.empty()) { const std::string e = errors.front(); errors.erase(errors.begin()); throw std::runtime_error(e); }
        return reply;
    }, [] { return nowMs; }, [](const std::string& ask) { ++updateCalls; lastAsk = Json::parse(ask); return updateReply; });

    // spokenDistance (IosNavView) samples, worked by hand from the Java formulas
    CHECK(nav::spokenDistance(30, true) == "50 metres", "%s", nav::spokenDistance(30, true).c_str());
    CHECK(nav::spokenDistance(424, true) == "400 metres", "%s", nav::spokenDistance(424, true).c_str());
    CHECK(nav::spokenDistance(1500, true) == "1.5 kilometres", "%s", nav::spokenDistance(1500, true).c_str());
    CHECK(nav::spokenDistance(12600, true) == "13 kilometres", "%s", nav::spokenDistance(12600, true).c_str());
    CHECK(nav::spokenDistance(20, false) == "100 feet", "%s", nav::spokenDistance(20, false).c_str());
    CHECK(nav::spokenDistance(1609.344f, false) == "1 mile", "%s", nav::spokenDistance(1609.344f, false).c_str());
    CHECK(nav::spokenDistance(4000, false) == "2.5 miles", "%s", nav::spokenDistance(4000, false).c_str());

    for (const char* name : {"bk_long", "sf_drive"}) {
        std::ifstream in(std::string(argv[1]) + "/" + name + ".expected.json");
        std::stringstream ss; ss << in.rdbuf(); reply = ss.str();
        const Json golden = Json::parse(reply);
        const Json& r0 = golden["routes"][0];
        Drive drive(r0);
        const auto dest = drive.geo->pointAt(drive.total);
        std::printf("%s: %zu routes, %.0f m, %zu steps\n", name, golden["routes"].size(), drive.total, r0["steps"].size());

        // 1. whole drive with voice on
        nav::Settings set; set.metric = true; nav::setSettings(set);
        calls = 0; nav::start(dest[0], dest[1], name, false); step(0);
        CHECK(phase() == "LOCATING", "%s start phase %s", name, phase().c_str());
        nav::onFix(drive.at(0)); step(0);
        Json s = state();
        CHECK(s["phase"] == "GUIDING", "%s phase after first fix %s", name, s["phase"].dump().c_str());
        CHECK(calls == 1, "%s calls %d", name, calls);
        CHECK(s["routeVersion"] == 1 && s["alternates"] == golden["routes"].size() - 1, "%s %s", name, s.dump().c_str());
        const Json routes = Json::parse(nav::routesJson());
        CHECK(routes["routes"].size() == golden["routes"].size() && routes["routes"][0] == r0, "%s routesJson differs", name);
        std::set<std::int64_t> seqs; std::vector<std::string> texts; std::int64_t lastSeq = 0;
        for (double a = 15; a < drive.total + 40; a += 15) {
            nav::onFix(drive.at(std::min(a, drive.total))); step(1000);
            s = state();
            for (const auto& p : s["prompts"]) {
                const auto q = p["seq"].get<std::int64_t>();
                if (q > lastSeq) { lastSeq = q; texts.push_back(p["text"].get<std::string>()); CHECK(seqs.insert(q).second, "dup seq"); }
            }
            if (s["phase"] == "ARRIVED") break;
        }
        CHECK(s["phase"] == "ARRIVED", "%s end phase %s", name, s["phase"].dump().c_str());
        CHECK(texts.size() + 1 >= r0["steps"].size(), "%s only %zu prompts for %zu steps", name, texts.size(), r0["steps"].size());
        for (const auto& t : texts) CHECK(!t.empty() && t.find('{') == std::string::npos, "%s bad prompt text '%s'", name, t.c_str());
        std::printf("  drive: %zu prompts, route calls %d; first \"%s\", last \"%s\"\n", texts.size(), calls,
                    texts.empty() ? "" : texts.front().c_str(), texts.empty() ? "" : texts.back().c_str());

        // 2. 4xx is not retried; Try Again asks once more
        calls = 0; errors = {"HTTP 403"}; nav::start(dest[0], dest[1], name, false); step(0);
        nav::onFix(drive.at(0)); step(0);
        s = state();
        CHECK(s["phase"] == "FAILED" && calls == 1 && s["failReason"] == "HTTP 403", "%s 4xx: %s calls %d", name, s.dump().c_str(), calls);
        nav::retry(); step(0);
        CHECK(phase() == "GUIDING" && calls == 2, "%s retry: %s calls %d", name, phase().c_str(), calls);

        // 3. transient errors are retried (2 retries), then success
        calls = 0; errors = {"timeout", "timeout"}; nav::start(dest[0], dest[1], name, false); step(0);
        nav::onFix(drive.at(0)); step(0);
        CHECK(phase() == "LOADING", "%s transient 1: %s", name, phase().c_str());
        for (int i = 0; i < 10 && phase() != "GUIDING"; ++i) step(1000);
        CHECK(phase() == "GUIDING" && calls == 3, "%s transient: %s calls %d", name, phase().c_str(), calls);
        // 4. more transient errors than retries -> FAILED
        calls = 0; errors = {"timeout", "timeout", "timeout"}; nav::start(dest[0], dest[1], name, false); step(0);
        nav::onFix(drive.at(0)); step(0);
        for (int i = 0; i < 12 && phase() != "FAILED"; ++i) step(1000);
        CHECK(phase() == "FAILED" && calls == 3, "%s transient fail: %s calls %d", name, phase().c_str(), calls);
        errors.clear();

        // 5. reroute: 400 m off the route until the engine asks; a failed reroute keeps the old route, a later one replaces it
        calls = 0; nav::start(dest[0], dest[1], name, false); step(0);
        nav::onFix(drive.at(0)); step(0);
        for (double a = 15; a <= 300; a += 15) { nav::onFix(drive.at(a)); step(1000); }
        errors = {"HTTP 500", "HTTP 500", "HTTP 500"};
        int before = calls;
        for (int i = 0; i < 12 && calls == before; ++i) { nav::onFix(drive.at(300, 400)); step(1000); }
        for (int i = 0; i < 12 && calls < before + 3; ++i) step(1000);
        s = state();
        CHECK(calls == before + 3 && s["phase"] == "GUIDING" && s["routeVersion"] == 1, "%s failed reroute: calls %d->%d %s", name, before, calls, s.dump().c_str());
        before = calls;
        for (int i = 0; i < 60 && calls == before; ++i) { nav::onFix(drive.at(300 + 15.0 * i, 400)); step(1000); }   // moving on: iOS blocks a reroute within 25 m of the last one
        step(0);
        s = state();
        CHECK(calls == before + 1 && s["routeVersion"] == 2 && s["phase"] == "GUIDING", "%s reroute: calls %d->%d %s", name, before, calls, s.dump().c_str());

        // 6. alerts-only voice: no turn lines; steps-only trip: no prompts either
        set.voiceLevel = 1; nav::setSettings(set);
        nav::start(dest[0], dest[1], name, false); step(0);
        nav::onFix(drive.at(0)); step(0);
        for (double a = 15; a < 2000 && a < drive.total; a += 15) { nav::onFix(drive.at(a)); step(1000); }
        CHECK(state()["prompts"].empty(), "%s alerts-only spoke", name);
        set.voiceLevel = 0; nav::setSettings(set);
        nav::start(dest[0], dest[1], name, true); step(0);
        nav::onFix(drive.at(0)); step(0);
        for (double a = 15; a < 2000 && a < drive.total; a += 15) { nav::onFix(drive.at(a)); step(1000); }
        CHECK(state()["prompts"].empty(), "%s stepsOnly spoke", name);

        // 7. End Route
        nav::end("check"); step(0);
        s = state();
        CHECK(s["active"] == false && s["ended"] == true, "%s end: %s", name, s.dump().c_str());
    }
    // 8. on foot and by bike (nav_matcher.cpp -> navcam route_match.rs): a whole trip with a position 1 s apart that is a few metres off,
    // then leaving the route, then no positions at all
    {
        std::ifstream in(std::string(argv[1]) + "/sf_walk.expected.json");
        std::stringstream ss; ss << in.rdbuf(); reply = ss.str(); errors.clear();
        const Json golden = Json::parse(reply);
        const Json& r0 = golden["routes"][0];
        Drive drive(r0);
        const auto dest = drive.geo->pointAt(drive.total);
        const nav::Settings set; nav::setSettings(set);
        for (const auto by : {nav::Transport::Walk, nav::Transport::Cycle}) {
            const bool walk = by == nav::Transport::Walk; const char* name = walk ? "walk" : "cycle"; const double v = walk ? 1.4 : 5.0;
            const auto fix = [&](double a, int k, double side = 0) {   // up to 6 m off, course up to 25 degrees off
                nav::Fix f = drive.at(std::min(a, drive.total), side); f.speed = v; f.accuracy = 8; f.courseAccuracy = 15;
                f.lat += 6.0 * std::sin(k * 0.31) / 111320.0; f.lng += 6.0 * std::cos(k * 0.17) / (111320.0 * std::cos(f.lat * M_PI / 180));
                if (side == 0) f.course = std::fmod(f.course + 25.0 * std::sin(k * 0.23) + 360, 360);
                return f;
            };
            const auto geoStep = [&](double a) { int s = 0; while (s < drive.geo->stepCount() - 1 && a >= drive.geo->stepEndDistance(s)) ++s; return s; };
            calls = 0; nav::start(dest[0], dest[1], name, false, by); step(0);
            nav::onFix(fix(0, 0)); step(0);
            Json s = state();
            CHECK(s["phase"] == "GUIDING" && lastMode == name && s["transport"] == int(by), "%s start %s mode %s", name, s["phase"].dump().c_str(), lastMode.c_str());
            int k = 1, off = 0, late = 0, back = 0, lastStep = 0; double worst = 0, arrivedAt = -1; std::size_t spoken = 0; std::int64_t lastSeq = 0;
            for (double a = v; a < drive.total + 40; a += v, ++k) {
                nav::onFix(fix(a, k)); step(1000); s = state();
                for (const auto& p : s["prompts"]) if (p["seq"].get<std::int64_t>() > lastSeq) { lastSeq = p["seq"]; ++spoken; }
                if (s["phase"] == "ARRIVED") { arrivedAt = a; break; }
                const Json& t = s["status"]; const int st = t["step"];
                if (t["misses"] != 0) ++off;
                worst = std::max(worst, std::abs(t["along"].get<double>() - std::min(a, drive.total)));
                if (st < lastStep) ++back;
                lastStep = st;
                if (st < geoStep(a - 30)) ++late;   // the turn is 30 m behind and still shown
            }
            std::printf("%s: %d positions, %d off, worst %.1f m, %zu lines spoken, arrived %.0f m before the end, %d requests\n", name, k, off, worst, spoken, drive.total - arrivedAt, calls);
            // 25 m: where two turns are 15 m apart, Apple's weights put direction before distance and the match is already past both
            CHECK(arrivedAt > drive.total - 40 && off == 0 && worst < 25 && late == 0 && back == 0, "%s: arrived %.0f of %.0f, off %d, worst %.1f, late %d, back %d", name, arrivedAt, drive.total, off, worst, late, back);
            CHECK(spoken + 1 >= r0["steps"].size(), "%s only %zu lines for %zu steps", name, spoken, r0["steps"].size());

            // leaves the route sideways: a new route within 30 s, asked for in the same mode
            nav::start(dest[0], dest[1], name, false, by); step(0);
            k = 0; for (double a = 0; a <= 300; a += v, ++k) { nav::onFix(fix(a, k)); step(1000); }
            const int before = calls; int seconds = 0;
            for (double side = 0; side < 200 && calls == before; side += v, ++k, ++seconds) { nav::onFix(fix(300, k, side)); step(1000); }
            CHECK(calls == before + 1 && lastMode == name, "%s: no new route after leaving (%d s)", name, seconds);
            std::printf("  new route %d s after turning off\n", seconds);

            // no positions for 10 s outside a tunnel: nobody moves on by themselves (iOS)
            nav::start(dest[0], dest[1], name, false, by); step(0);
            k = 0; for (double a = 0; a <= 400; a += v, ++k) { nav::onFix(fix(a, k)); step(1000); }
            const double was = state()["status"]["along"];
            for (int i = 0; i < 10; ++i) step(1000);
            const double now = state()["status"]["along"];
            CHECK(now == was, "%s without positions: %.0f -> %.0f", name, was, now);
        }
    }
    // 8b. in a tunnel without positions (iOS MNTunnelLocationProjector): a real San Francisco route, its tunnel mark from the same reply
    {
        std::ifstream in(std::string(argv[1]) + "/sf_drive.expected.json");
        Json g = Json::parse(in); Json& r0 = g["routes"][0]; errors.clear();
        const double from = 2294, to = 3000;
        r0["cameraMarks"] = Json::array({Json::array({from, to, 0x10067, 0})});
        Drive drive(r0);
        const auto dest = drive.geo->pointAt(drive.total);
        const auto run = [&](double last, int seconds, nav::Transport by, double braking = 15) {   // positions up to `last`, then none
            reply = g.dump(); nav::start(dest[0], dest[1], "tunnel", false, by); step(0);
            nav::onFix(drive.at(0)); step(0);
            for (double a = 15; a < last; a += 15) { nav::onFix(drive.at(a)); step(1000); }
            nav::Fix f = drive.at(last); f.speed = braking; nav::onFix(f); step(0);
            for (int i = 0; i < seconds; ++i) step(1000);
            return state()["status"];
        };
        int st = 0; while (drive.geo->stepEndDistance(st) <= from) ++st;
        const double pace = (drive.geo->stepEndDistance(st) - drive.geo->stepEndDistance(st - 1)) / r0["steps"][st]["expectedTime"].get<double>();   // metres a second Apple expects here
        const Json two = run(2400, 2, nav::Transport::Car), twenty = run(2400, 20, nav::Transport::Car), slow = run(2400, 20, nav::Transport::Car, 1), end = run(2400, 600, nav::Transport::Car);
        const Json before = run(2210, 20, nav::Transport::Car), outside = run(1500, 20, nav::Transport::Car), foot = run(2400, 20, nav::Transport::Walk);
        const auto along = [](const Json& s) { return s["along"].get<double>(); };
        std::printf("tunnel: %.1f m/s expected; 2400 -> %.0f after 20 s, %.0f at the end\n", pace, along(twenty), along(end));
        CHECK(!two["projecting"].get<bool>() && std::abs(along(two) - 2400) < 2, "moved before 3 s: %s", two.dump().c_str());
        CHECK(twenty["projecting"].get<bool>() && std::abs(along(twenty) - 2400 - 20 * pace) < 5, "after 20 s at %.0f, pace %.2f", along(twenty), pace);
        CHECK(std::abs(along(slow) - along(twenty)) < 1, "braking at the entrance changes it: %.0f / %.0f", along(slow), along(twenty));
        CHECK(std::abs(along(end) - to) < 1 && !end["arrived"].get<bool>(), "does not wait at the end: %.0f", along(end));
        CHECK(before["projecting"].get<bool>() && along(before) > 2215, "not from 100 m before the tunnel: %.0f", along(before));
        CHECK(!outside["projecting"].get<bool>() && std::abs(along(outside) - 1500) < 2, "moves outside a tunnel: %.0f", along(outside));
        CHECK(!foot["projecting"].get<bool>(), "moves on foot");
        run(2400, 20, nav::Transport::Car); nav::onFix(drive.at(2700)); step(0);
        CHECK(!state()["status"]["projecting"].get<bool>() && std::abs(along(state()["status"]) - 2700) < 2, "a real position does not end it");
    }
    // 9. traffic alerts by car, on two real replies of tools/trip_update_check {directions, update, along}
    {
        const auto load = [&](const char* name) { std::ifstream in(std::string(argv[1]) + "/" + name + ".trip.json"); return Json::parse(in); };
        const auto begin = [&](const Drive& d, nav::Settings set, nav::Transport by = nav::Transport::Car) {
            errors.clear(); calls = updateCalls = 0; nav::setSettings(set);
            const auto dest = d.geo->pointAt(d.total); nav::start(dest[0], dest[1], "alerts", false, by); step(0); nav::onFix(d.at(0)); step(0);
        };
        const auto said = [](const char* what) { int n = 0; const Json s = state(); for (const auto& p : s["prompts"]) if (p["text"].get<std::string>().find(what) != std::string::npos) ++n; return n; };
        nav::Settings metric; metric.metric = true;
        {
            const Json f = load("drive_incident"); reply = f["directions"].dump(); updateReply = f["update"].dump();
            const Drive d(f["directions"]["routes"][0]);
            begin(d, metric);
            Json s = state(), a = s["alert"];
            CHECK(lastLive && a.is_object() && a["title"] == "Hazard Ahead" && a["kind"] == 5 && a["buttons"].empty() && a["points"].size() == 1, "incident card %s", a.dump().c_str());
            CHECK(a.is_object() && std::abs(a["metres"].get<double>() - 5469) < 60, "incident distance %s", a.dump().c_str());
            CHECK(said("Hazard ahead on A-2 in 5.4 kilometres") == 1, "incident not spoken: %s", s["prompts"].dump().c_str());
            const Json shown = Json::parse(nav::routesJson())["routes"][0];
            CHECK(!shown.contains("update") && !shown.contains("alerts"), "raw trip data went to the screens");
            const double before = s["status"]["remainingSec"];
            int seconds = 0, again = 0; double metres = 1e9; bool falls = true;
            for (double x = 15; x < 3000; x += 15) {
                nav::onFix(d.at(x)); step(1000); s = state();
                if (s["alert"].is_object()) { if (seconds >= 0) ++seconds; else ++again; falls = falls && s["alert"]["metres"].get<double>() < metres; metres = s["alert"]["metres"]; }
                else if (seconds > 0) seconds = -seconds;
            }
            CHECK(seconds <= -18 && seconds >= -20 && again == 0 && falls, "incident shown %d s, again %d, distance falls %d", -seconds, again, falls);
            CHECK(updateCalls == 2 && calls == 1, "updates %d, requests %d in 200 s", updateCalls, calls);
            CHECK(lastAsk["along"].get<double>() > 1900 && lastAsk["route"]["pathLeg"].is_string() && lastAsk["last"] == f["update"]["last"] && !lastAsk["shown"].get<std::string>().empty(), "ask along %s last %s shown %s", lastAsk["along"].dump().c_str(), lastAsk["last"].dump().c_str(), lastAsk["shown"].dump().c_str());
            const double left = s["status"]["remainingSec"];
            CHECK(s["routeVersion"] == 1 && left > 0 && left < before, "time left %.0f -> %.0f", before, left);
            std::printf("incident: shown %d s, time left %.0f -> %.0f s after 3 km\n", -seconds, before, left);
            begin(d, metric); nav::answerAlert(false); step(0);   // the X
            CHECK(state()["alert"].is_null() && state()["routeVersion"] == 1, "closed card stays");
            nav::Settings q = metric; q.voiceLevel = 1; begin(d, q); CHECK(said("Hazard") == 1 && state()["prompts"].size() == 1, "alerts-only voice");
            q.voiceLevel = 2; begin(d, q); CHECK(state()["prompts"].empty() && state()["alert"].is_object(), "muted voice");
            q = metric; q.trafficAlerts = false; begin(d, q);
            for (double x = 15; x < 2000; x += 15) { nav::onFix(d.at(x)); step(1000); if (state()["alert"].is_object()) break; }
            CHECK(!lastLive && state()["alert"].is_null() && updateCalls == 0 && said("Hazard") == 0, "switched off: live %d updates %d", lastLive, updateCalls);
            begin(d, metric); CHECK(state()["alert"].is_object(), "on again"); nav::setSettings(q); step(1000);
            CHECK(state()["alert"].is_null(), "switched off during the drive: card stays");
            begin(d, metric, nav::Transport::Cycle); CHECK(!lastLive, "alerts asked for by bike");
        }
        {
            const Json f = load("drive_faster"); reply = f["directions"].dump(); updateReply = f["update"].dump();
            const Drive d(f["directions"]["routes"][0]);
            const auto toCard = [&] { double x = 0; for (; x < 900 && !state()["alert"].is_object(); x += 15) { nav::onFix(d.at(x)); step(1000); } return x; };
            begin(d, metric); const double x = toCard();
            Json a = state()["alert"];
            CHECK(a.is_object() && a["title"] == "Change route to save 38 min?" && a["subtitle"] == "Faster route via DC-295 N" && a["buttons"].size() == 2 && x >= 225 && x < 420, "faster card at %.0f: %s", x, a.dump().c_str());
            CHECK(said("Save 38 minutes via DC-295 N.") == 1, "faster not spoken: %s", state()["prompts"].dump().c_str());
            nav::answerAlert(true); step(0);
            Json s = state();
            const Json now = Json::parse(nav::routesJson())["routes"][0];
            CHECK(s["routeVersion"] == 2 && s["phase"] == "GUIDING" && s["alert"].is_null() && now["name"] == f["update"]["routes"][0]["name"], "Yes: %s %s", s["routeVersion"].dump().c_str(), now["name"].dump().c_str());
            CHECK(std::abs(s["status"]["remainingSec"].get<double>() - f["update"]["routes"][0]["expectedTime"].get<double>()) < 60, "time after Yes %s", s["status"]["remainingSec"].dump().c_str());
            const Drive n(now); const int asked = calls;
            for (double y = 15; y < 1500; y += 15) { nav::onFix(n.at(y)); step(1000); }
            CHECK(state()["phase"] == "GUIDING" && calls == asked && state()["status"]["misses"] == 0, "on the new route: %s requests %d", state()["status"].dump().c_str(), calls - asked);
            begin(d, metric); toCard(); nav::answerAlert(false); step(0);
            for (double y = 600; y < 1200; y += 15) { nav::onFix(d.at(y)); step(1000); }
            CHECK(state()["routeVersion"] == 1 && state()["alert"].is_null(), "No: route changed or card back");
            begin(d, metric); toCard(); for (int i = 0; i < 25; ++i) step(1000);
            CHECK(state()["routeVersion"] == 1 && state()["alert"].is_null(), "no answer: route changed or card stays");
            updateReply = R"({"error":"HTTP 500"})"; begin(d, metric);
            for (double y = 15; y < 400; y += 15) { nav::onFix(d.at(y)); step(1000); }
            CHECK(updateCalls == 1 && calls == 2 && state()["phase"] == "GUIDING", "failed update: updates %d requests %d", updateCalls, calls);
        }
    }
    // 10. a stop on the way: Apple's reply for Washington DC -> College Park -> Baltimore (tools-notes etau/stops.py, 2026-12-24)
    {
        std::ifstream in(std::string(argv[1]) + "/drive_stop.route.json");
        std::stringstream ss; ss << in.rdbuf(); const std::string withStop = ss.str();
        const Json f = Json::parse(withStop); const Json r0 = f["routes"][0], later = r0["next"][0];
        const Drive one(r0), two(later);
        const auto dest = two.geo->pointAt(two.total), stop = one.geo->pointAt(one.total);
        Json plain = f; for (auto& r : plain["routes"]) r.erase("next");   // the same way without the stop
        const auto begin = [&] {
            errors.clear(); updateReply = R"({"error":"none"})"; nav::Settings set; set.metric = true; nav::setSettings(set);
            reply = plain.dump(); calls = 0; nav::start(dest[0], dest[1], "Baltimore", false); step(0); nav::onFix(one.at(0)); step(0);
        };
        CHECK(r0["next"].size() == 1 && later["steps"][0]["maneuver"].get<std::string>().find("RESUME_ROUTE") != std::string::npos, "two stretches");
        CHECK(std::abs(r0["distanceMeters"].get<double>() - one.total) < one.total * 0.01 && std::abs(later["distanceMeters"].get<double>() - two.total) < two.total * 0.01, "metres per stretch %s %.0f", r0["distanceMeters"].dump().c_str(), one.total);
        begin();
        CHECK(lastStops.empty() && state()["stops"].empty() && state()["phase"] == "GUIDING", "trip without stops");
        for (double x = 15; x < 300; x += 15) { nav::onFix(one.at(x)); step(1000); }
        // Apple has no route: the old one stays and the screen can say so
        errors = {"HTTP 403"}; nav::addStop(stop[0], stop[1], "College Park"); step(0);
        Json s = state();
        CHECK(s["phase"] == "GUIDING" && s["stops"].empty() && s["stopFailures"] == 1 && s["routeVersion"] == 1 && s["changingStops"] == false, "refused stop %s", s.dump().c_str());
        // a reply that leaves the stop out is refused too
        nav::addStop(stop[0], stop[1], "College Park"); step(0);
        CHECK(state()["stops"].empty() && state()["stopFailures"] == 2 && state()["routeVersion"] == 1, "reply without the stop taken");
        reply = withStop; nav::addStop(stop[0], stop[1], "College Park"); step(0); s = state();
        CHECK(lastStops.size() == 1 && std::abs(lastStops[0][0] - stop[0]) < 1e-9 && !lastLive, "request with the stop");
        CHECK(s["phase"] == "GUIDING" && s["routeVersion"] == 2 && s["stops"].size() == 1 && s["stops"][0]["name"] == "College Park" && s["alert"].is_null(), "stop added %s", s.dump().c_str());
        CHECK(Json::parse(nav::routesJson())["routes"][0]["next"].size() == 1, "the map gets the later stretch");
        std::string lastText; double x = 300;
        const auto toStop = [&] {
            for (; x < one.total + 60; x += 15) { nav::onFix(one.at(std::min(x, one.total))); step(1000); s = state(); if (!s["prompts"].empty()) lastText = s["prompts"].back()["text"]; if (s["phase"] != "GUIDING") break; }
        };
        toStop();
        CHECK(s["phase"] == "AT_STOP" && s["stops"].size() == 1, "at the stop: %s after %.0f of %.0f m", s["phase"].dump().c_str(), x, one.total);
        CHECK(lastText.find("first stop") != std::string::npos, "said at the stop: %s", lastText.c_str());
        // parked there for ten minutes, moving about a little: still at the stop
        for (int i = 0; i < 600; ++i) { nav::Fix p = one.at(one.total); p.lat += 25 * std::sin(i * 0.1) / 111320; p.speed = 0; p.course = -1; nav::onFix(p); step(1000); }
        CHECK(state()["phase"] == "AT_STOP" && state()["stops"].size() == 1, "left while parked");
        const int asked = calls; double left = -1;
        for (double y = 0; y < 2000; y += 10) { nav::onFix(two.at(y)); step(1000); s = state(); if (left < 0 && s["phase"] == "GUIDING") left = y; }
        CHECK(left > 60 && left < 260 && s["stops"].empty() && s["phase"] == "GUIDING" && s["routeVersion"].get<int>() >= 3, "drove on after %.0f m: %s", left, s["phase"].dump().c_str());
        CHECK(std::abs(s["status"]["along"].get<double>() - 1990) < 40 && s["status"]["misses"] == 0, "on the second stretch: %s", s["status"].dump().c_str());
        CHECK(Json::parse(nav::routesJson())["routes"][0]["steps"] == later["steps"], "second stretch's steps");
        std::printf("stop: arrived %.0f m before the end, drove on %.0f m after it, %d requests\n", one.total - x, left, calls - asked);
        reply = Json{{"status", f["status"]}, {"routes", Json::array({later})}}.dump();
        for (double y = 2000; y < two.total + 60; y += 15) { nav::onFix(two.at(std::min(y, two.total))); step(1000); if (phase() == "ARRIVED") break; }
        CHECK(phase() == "ARRIVED", "end of the trip: %s", phase().c_str());
        // by hand at the stop; leaving a stop out before it; the same stop added again at the stop
        begin(); reply = withStop; nav::addStop(stop[0], stop[1], "College Park"); step(0); x = 15; toStop();
        nav::nextStop(); step(0);
        CHECK(phase() == "GUIDING" && state()["stops"].empty() && Json::parse(nav::routesJson())["routes"][0]["steps"] == later["steps"], "Next Stop at the stop");
        begin(); reply = withStop; nav::addStop(stop[0], stop[1], "College Park"); step(0); reply = plain.dump(); nav::removeStop(0); step(0);
        CHECK(state()["stops"].empty() && state()["phase"] == "GUIDING" && lastStops.empty() && !Json::parse(nav::routesJson())["routes"][0].contains("next"), "stop removed");
        begin(); reply = withStop; nav::addStop(stop[0], stop[1], "College Park"); step(0); x = 15; toStop(); nav::addStop(stop[0], stop[1], "Again"); step(0);
        CHECK(state()["stops"].size() == 1 && state()["stops"][0]["name"] == "Again", "stop added while at a stop: %s", state()["stops"].dump().c_str());
        // before the first position: the first request already has the stop
        errors.clear(); reply = withStop; nav::start(dest[0], dest[1], "Baltimore", false); step(0); nav::addStop(stop[0], stop[1], "College Park"); step(0);
        nav::onFix(one.at(0)); step(0);
        CHECK(lastStops.size() == 1 && state()["phase"] == "GUIDING" && state()["stops"].size() == 1, "stop before the first position: %s", state()["phase"].dump().c_str());
    }
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
