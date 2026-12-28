// nav_session.cpp — see nav_session.hpp. Claude 2026-12-19: port of NavSession.java + NavPrompter.java (+ NavRoute.parse,
// IosNavView.lineTextFor / spokenDistance) from the test app (iosmaps-nav-screens bb87df1). Java names kept.
// DELIBERATE DIFFERENCE: Java retried every failed route request because its callback got the exception class name
// (never "HTTP 4xx"); here a 4xx answer from Apple is not retried, as the Java comment intends.
#include "nav_session.hpp"
#include "apple_directions.hpp"
#include "diag.hpp"
#include "nav_alerts.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <thread>

namespace iosmaps::core::nav {
namespace {
using Json = directions::Json;
constexpr std::int64_t ETA_UPDATE_INTERVAL_MS = 120'000;   // NavigationConfig ETAUpdateInterval 120 s (REA)
constexpr std::int64_t FIRST_UPDATE_MS = 15'000;            // OURS: a faster way is offered soon after GO or a reroute

// ---- route data (NavRoute.parse port: only what the session/prompter need; screens read routesJson) ----
struct Line { std::string type; int start = 0, end = 0, distanceMeters = -1; std::vector<std::string> texts; };
struct Step { std::string maneuver, name0; int endIndex = -1, expectedTimeSec = 0, maneuverNumber = 0; double distanceMeters = 0; std::vector<Line> spoken; std::vector<std::array<double, 2>> timeParts; };
struct Route {
    Json json; std::string name; double distanceMeters = 0; int expectedTimeSec = 0; std::vector<std::array<double, 2>> tunnels;
    std::vector<std::array<double, 2>> polyline; std::vector<Step> steps; std::optional<Arrival> arrival;
    Json next = Json::array();               // the stretches after the first stop, compact routes; stays in json, the map draws them
    Json update; std::vector<Json> alerts;   // apple_directions.hpp tripUpdate; not in json, which goes to the screens
};
int optInt(const Json& o, const char* k, int fallback) {   // org.json optInt (numbers truncate, null/missing -> fallback)
    const auto it = o.find(k);
    if (it == o.end() || it->is_null()) return fallback;
    if (it->is_number()) return int(it->get<double>());
    if (it->is_string()) { try { return int(std::stod(it->get<std::string>())); } catch (...) { return fallback; } }
    return fallback;
}
double optDouble(const Json& o, const char* k, double fallback) {
    const auto it = o.find(k);
    if (it == o.end() || it->is_null() || !it->is_number()) return fallback;
    return it->get<double>();
}
std::string optString(const Json& o, const char* k) {
    const auto it = o.find(k);
    if (it == o.end() || it->is_null()) return "";
    return it->is_string() ? it->get<std::string>() : it->dump();
}
bool endsWith(const std::string& s, const std::string& t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }

std::vector<Route> parse(const Json& j) {
    std::vector<Route> out;
    if (optString(j, "status") != "DIRECTIONS_RESPONSE_STATUS_SUCCESS") return out;
    const auto rs = j.find("routes");
    if (rs == j.end() || !rs->is_array()) return out;
    for (const auto& r : *rs) {
        if (!r.is_object()) continue;
        Route n; n.json = r; n.name = optString(r, "name");
        if (const auto it = n.json.find("update"); it != n.json.end()) { n.update = std::move(*it); n.json.erase(it); }
        if (const auto it = n.json.find("alerts"); it != n.json.end()) { if (it->is_array()) n.alerts.assign(it->begin(), it->end()); n.json.erase(it); }
        if (const auto it = r.find("next"); it != r.end() && it->is_array()) n.next = *it;
        n.distanceMeters = optDouble(r, "distanceMeters", 0); n.expectedTimeSec = optInt(r, "expectedTime", 0);
        if (r.contains("polyline") && r["polyline"].is_array())
            for (const auto& p : r["polyline"]) if (p.is_array() && p.size() == 2) n.polyline.push_back({p[0].get<double>(), p[1].get<double>()});
        if (r.contains("arrival") && r["arrival"].is_object()) {
            const Json& arv = r["arrival"]; Arrival a;
            a.endOfRouteDistance = optDouble(arv, "endOfRouteDistance", -1); a.gateDistance = optDouble(arv, "gateDistance", -1);
            if (arv.contains("points") && arv["points"].is_array())
                for (const auto& p : arv["points"]) if (p.is_object() && p.contains("lat") && p.contains("lng"))
                    a.points.push_back({optDouble(p, "lat", 0), optDouble(p, "lng", 0), optDouble(p, "radius", 0)});
            if (arv.contains("regions") && arv["regions"].is_array())
                for (const auto& g : arv["regions"]) {
                    if (!g.is_object() || !g.contains("southLat")) continue;
                    const std::string act = optString(g, "action");
                    const double action = endsWith(act, "ISSUE_ARRIVAL") ? 2 : endsWith(act, "ISSUE_ARRIVAL_OFF_ROUTE") ? 3 : 0;
                    a.boxes.push_back({optDouble(g, "southLat", 0), optDouble(g, "westLng", 0), optDouble(g, "northLat", 0), optDouble(g, "eastLng", 0), action});
                }
            n.arrival = a;
        }
        if (r.contains("cameraMarks") && r["cameraMarks"].is_array())   // 0x10067: a tunnel (the camera lies flat in it, the estimate runs in it)
            for (const auto& m : r["cameraMarks"]) if (m.is_array() && m.size() == 4 && m[2].get<int>() == 0x10067) n.tunnels.push_back({m[0].get<double>(), m[1].get<double>()});
        if (r.contains("steps") && r["steps"].is_array())
            for (const auto& o : r["steps"]) {
                if (!o.is_object()) continue;
                Step s; s.maneuver = optString(o, "maneuver");
                if (o.contains("names") && o["names"].is_array() && !o["names"].empty()) s.name0 = o["names"][0].is_string() ? o["names"][0].get<std::string>() : "";
                s.distanceMeters = optDouble(o, "distanceMeters", 0); s.expectedTimeSec = optInt(o, "expectedTime", 0);
                s.endIndex = optInt(o, "endIndex", -1); s.maneuverNumber = optInt(o, "maneuverNumber", 0);
                if (o.contains("spoken") && o["spoken"].is_array())
                    for (const auto& x : o["spoken"]) {
                        if (!x.is_object()) continue;
                        Line l; l.type = optString(x, "type"); l.start = optInt(x, "start", 0); l.end = optInt(x, "end", 0);
                        if (x.contains("texts") && x["texts"].is_array()) for (const auto& t : x["texts"]) l.texts.push_back(t.is_string() ? t.get<std::string>() : "");
                        if (x.contains("args") && x["args"].is_array())
                            for (const auto& g : x["args"]) if (g.is_object() && optString(g, "token") == "{distance}" && g.contains("meters") && !g["meters"].is_null())
                                l.distanceMeters = optInt(g, "meters", -1);
                        s.spoken.push_back(std::move(l));
                    }
                if (o.contains("timeParts") && o["timeParts"].is_array())
                    for (const auto& p : o["timeParts"]) if (p.is_array() && p.size() == 2) s.timeParts.push_back({p[0].get<double>(), p[1].get<double>()});
                n.steps.push_back(std::move(s));
            }
        out.push_back(std::move(n));
    }
    return out;
}

int javaRoundF(float x) { return int(std::floor(x + 0.5f)); }   // Math.round(float)
std::string fmt1(float x) { char b[32]; std::snprintf(b, sizeof b, "%.1f", double(x)); return b; }
std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}
std::string lineTextFor(const Line& ln, bool metric) {   // IosNavView.lineTextFor: written variant 0, {distance} filled
    const std::string t = ln.texts.empty() ? "" : ln.texts[0];
    return replaceAll(t, "{distance}", ln.distanceMeters >= 0 ? spokenDistance(float(ln.distanceMeters), metric) : "a moment");
}
std::string durationText(double seconds, bool spoken) {   // "32 min" / "1 hr 5 min"; spoken "32 minutes" / "1 hour 5 minutes"
    const int total = std::max(1, int(std::lround(seconds / 60))), h = total / 60, m = total % 60;
    const auto part = [&](int n, const char* unit, const char* word) { return std::to_string(n) + " " + (spoken ? std::string(word) + (n == 1 ? "" : "s") : std::string(unit)); };
    return h == 0 ? part(m, "min", "minute") : part(h, "hr", "hour") + (m ? " " + part(m, "min", "minute") : "");
}
/// An alert's text with its {tokens} filled in; metres = to the incident now. On screen {distance} stays: the screen formats distances itself.
std::string alertText(const Json& f, double metres, bool metric, bool spoken) {
    std::string t = optString(f, "text");
    const auto args = f.find("args");
    if (args != f.end() && args->is_array()) for (const auto& a : *args) {
        const std::string token = optString(a, "token");
        if (token.empty()) continue;
        if (token.find("distance") != std::string::npos) { if (spoken) t = replaceAll(t, token, spokenDistance(float(metres), metric)); }
        else if (token.find("duration") != std::string::npos) t = replaceAll(t, token, durationText(optDouble(a, "value", 0), spoken));
        else t = replaceAll(t, token, optString(a, "text").empty() ? std::to_string(optInt(a, "value", 0)) : optString(a, "text"));
    }
    return t;
}
const char* phaseName(int p) { static const char* n[] = {"LOCATING", "LOADING", "FAILED", "GUIDING", "REROUTING", "ARRIVED", "AT_STOP"}; return n[p]; }
enum Phase { LOCATING, LOADING, FAILED, GUIDING, REROUTING, ARRIVED, AT_STOP };
struct Stop { double lat, lng; std::string name; };

// ---- the session thread (Java: Handler on the main looper) ----
struct Task { std::int64_t due; std::uint64_t order; std::function<void()> fn; };
struct Loop {
    std::mutex m; std::condition_variable cv; std::deque<Task> tasks; std::uint64_t order = 0; bool threadStarted = false, testMode = false;
    Clock clock = [] { return std::int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); };
    RouteSource source = [](const std::string& mode, bool live, double fLat, double fLng, double tLat, double tLng, bool tolls, bool highways, double course, const Places& stops) {
        directions::Request r; r.fromLat = fLat; r.fromLng = fLng; r.toLat = tLat; r.toLng = tLng; r.mode = mode;
        r.avoidTolls = tolls; r.avoidHighways = highways; r.course = course; r.live = live; r.stops = stops;
        return directions::directions(r).dump();
    };
    UpdateSource updates = [](const std::string& ask) { return directions::tripUpdate(Json::parse(ask)).dump(); };
    void post(std::function<void()> fn, std::int64_t delayMs = 0) {
        {
            std::lock_guard<std::mutex> l(m);
            tasks.push_back({clock() + delayMs, order++, std::move(fn)});
            if (!threadStarted && !testMode) { threadStarted = true; std::thread([this] { run(); }).detach(); }
        }
        cv.notify_all();
    }
    bool takeDue(Task& out) {   // caller holds m
        auto best = tasks.end();
        const std::int64_t now = clock();
        for (auto it = tasks.begin(); it != tasks.end(); ++it)
            if (it->due <= now && (best == tasks.end() || it->due < best->due || (it->due == best->due && it->order < best->order))) best = it;
        if (best == tasks.end()) return false;
        out = std::move(*best); tasks.erase(best); return true;
    }
    void run() {
        std::unique_lock<std::mutex> l(m);
        for (;;) {
            Task t;
            if (takeDue(t)) { l.unlock(); t.fn(); l.lock(); continue; }
            std::int64_t wait = 1000;
            for (const auto& x : tasks) wait = std::min(wait, std::max<std::int64_t>(1, x.due - clock()));
            cv.wait_for(l, std::chrono::milliseconds(wait));
        }
    }
};
Loop& loop() { static Loop* l = new Loop(); return *l; }   // process lifetime, never destroyed (detached thread)

// ---- published state (any thread reads it through awaitState / routesJson) ----
std::mutex stateMutex; std::condition_variable stateChanged;
std::int64_t stateVersion = 0; std::string stateJson = R"({"active":false})"; std::string routesText = R"({"routeVersion":0,"routes":[]})";
Settings settings;   // session thread only (setSettings posts)

struct Prompt { std::int64_t seq; std::string text; std::vector<std::string> claimed; };

class Session {
public:
    Session(double lat, double lng, std::string name, bool steps, Transport by)
        : destLat(lat), destLng(lng), destName(std::move(name)), stepsOnly(steps), transport(by) {}
    const double destLat, destLng; const std::string destName; const bool stepsOnly; const Transport transport;
    const std::uint64_t id = ++ids;
    int phase = LOCATING; std::string failReason;
    std::vector<Route> routes;              // [0] = route being driven, rest = alternates
    std::unique_ptr<NavEngine> engine;
    std::optional<Status> status;
    std::optional<Fix> lastFix; std::int64_t lastFixMs = 0;
    bool precise = true, ended = false;
    int routeVersion = 0, requestGen = 0;
    std::int64_t lastRefreshMs = 0;
    std::vector<Stop> stops;                // still ahead, in order (the destination is not one)
    std::optional<std::vector<Stop>> wanted;   // a change that waits for its route
    int stopFailures = 0;                   // changes Apple had no route for: the screen says so
    bool atStop = false; double leaveScore = 0; int outsideInARow = 0;
    // traffic alerts (car only)
    AlertQueue queue; std::map<std::uint64_t, Json> alertsByKey; std::uint64_t showing = 0; std::int64_t alertSinceMs = 0;
    std::vector<Route> offered;             // the other ways of the last trip update, best first
    Json slow;                              // newest slow parts of the way ahead, class and metre from the route's start in pairs; null = as the route came
    std::string lastUpdateId, shownAlertId; int updates = 0; const std::int64_t startedMs = loop().clock();
    // prompter (NavPrompter)
    std::set<std::string> spoken; int pRouteVersion = -1, pStep = -1;
    std::int64_t voiceEpoch = 0, promptSeq = 0; std::deque<Prompt> prompts;
    std::mt19937 rng{std::random_device{}()};
    // Random names of this trip for the trip updates, as iOS makes them; new for every trip.
    std::array<std::uint64_t, 2> tripIds{(std::uint64_t(rng()) << 32) | rng(), (std::uint64_t(rng()) << 32) | rng()};
    std::string tripName = [this] { std::string s; for (int i = 0; i < 16; ++i) s += char('a' + rng() % 26); return s; }();
    static inline std::uint64_t ids = 0;

    void startTick() { tickLater(); }
    void tickLater() { const auto me = id; loop().post([me] { if (auto* s = current(me)) s->tick(); }, 1000); }
    static Session* current(std::uint64_t want);

    void tick() {   // 1 s clock: GPS-gap projection (NavEngine.onTick) and a redraw so "Locating" can appear
        if (ended) return;
        if (engine && (phase == GUIDING || phase == REROUTING)) {
            const auto s = engine->onTick(loop().clock());
            if (s) apply(*s, nullptr); else { stepAlerts(); notify(); }
        } else notify();
        tickLater();
    }
    void onFix(const Fix& f) {
        diag::log("DBG/navfix fix lat=%.6f lng=%.6f acc=%.1f speed=%.2f course=%.1f courseAcc=%.1f t=%lld precise=%d phase=%d",
                  f.lat, f.lng, f.accuracy, f.speed, f.course, f.courseAccuracy, (long long)f.timeMs, precise ? 1 : 0, phase);
        if (ended || !precise) return;
        lastFix = f; lastFixMs = f.timeMs;
        if (phase == FAILED) return;                 // waiting for Try Again
        if (phase == LOCATING) { requestRoute(f, false); return; }
        if (!engine) { notify(); return; }
        apply(engine->onFix(f), &f);
    }
    void apply(const Status& s, const Fix* f) {
        const std::optional<Status> prev = status;
        status = s;
        if (!prev || prev->step != s.step || prev->offRoute != s.offRoute || prev->arrived != s.arrived || prev->projecting != s.projecting)
            diag::log("nav engine step=%d toManeuver=%.0f remaining=%.0f sec=%.0f onRoute=%d misses=%d projecting=%d dFromRoute=%.0f note=%s",
                      s.step, s.toManeuver, s.remaining, s.remainingSec, s.onRoute ? 1 : 0, s.misses, s.projecting ? 1 : 0, s.distanceFromRoute, s.note.c_str());
        if (atStop) {
            if (f && phase == AT_STOP && leftStop(*f)) { nextStretch("left the stop"); return; }
            notify(); return;
        }
        if (s.arrived && !stops.empty() && !wanted) { atStop = true; leaveScore = 0; outsideInARow = 0; ++requestGen; setPhase(AT_STOP); return; }
        if (s.arrived && phase != ARRIVED && !wanted) { setPhase(ARRIVED); return; }
        if (s.wantsReroute && phase == GUIDING && f) { engine->noteReroute(*f); requestRoute(*f, true); return; }
        if (f && phase == GUIDING && s.onRoute && f->timeMs - lastRefreshMs >= (canUpdate() && updates == 0 ? FIRST_UPDATE_MS : ETA_UPDATE_INTERVAL_MS)) {
            if (canUpdate()) tripUpdate(*f); else refresh(*f);
        }
        stepAlerts();
        notify();
    }
    // ---- traffic alerts and trip updates (iOS GEOETAUpdater, MNTrafficIncidentAlertUpdater) ----
    bool live() const { return transport == Transport::Car && !stepsOnly && settings.trafficAlerts && stops.empty() && !wanted; }
    bool canUpdate() const { return live() && !routes.empty() && routes[0].update.is_object() && !optString(routes[0].update, "pathLeg").empty(); }
    static bool wantsNewRoute(const Json& a) {
        const auto b = a.find("buttons");
        if (b != a.end() && b->is_array()) for (const auto& x : *b) if (x.is_array() && x.size() == 2 && x[1] == true) return true;
        return false;
    }
    void useAlerts(const std::vector<Json>& list) {
        std::vector<NavAlert> due;
        for (const Json& a : list) {
            if (wantsNewRoute(a) && offered.empty()) continue;   // nothing to change to
            std::string id = optString(a, "id");
            if (id.empty()) id = optString(a, "style") + a.value("title", Json()).dump() + optString(a, "incident");
            const std::uint64_t key = std::hash<std::string>{}(id) | 1;
            due.push_back({key, optDouble(a, "show", 0), optDouble(a, "hide", 0), optDouble(a, "seconds", 20), optDouble(a, "min", 0), optDouble(a, "pause", 0),
                           std::uint32_t(std::max(0, optInt(a, "priority", 0)))});
            alertsByKey[key] = a;
        }
        queue.set(due);
    }
    double toIncident() const { return status ? std::max(0.0, status->remaining - optDouble(alertsByKey.at(showing), "incident", 0)) : 0; }
    void stepAlerts() {
        const double now = double(loop().clock()) / 1000;
        std::uint64_t key = 0;
        if (live() && phase == GUIDING && status) key = queue.update(now, status->remaining, status->speed); else queue.close(now);
        if (key == showing) return;
        showing = key;
        if (!key) { diag::log("nav alert gone"); return; }
        const Json& a = alertsByKey.at(key);
        alertSinceMs = loop().clock(); shownAlertId = optString(a, "id");
        const std::string say = alertText(a.value("spoken", Json::object()), toIncident(), settings.metric, true);
        diag::log("nav alert style=%s type=%d in %.0f m \"%s\"", optString(a, "style").c_str(), optInt(a, "type", 0), toIncident(), say.c_str());
        if (!say.empty() && settings.voiceLevel < 2) { Prompt p; p.seq = ++promptSeq; p.text = say; prompts.push_back(std::move(p)); }   // also with "Alerts Only"
    }
    void answerAlert(bool accept) {
        if (!showing) return;
        const bool change = accept && wantsNewRoute(alertsByKey.at(showing)) && !offered.empty();
        diag::log("nav alert answer=%d change=%d", accept ? 1 : 0, change ? 1 : 0);
        queue.close(double(loop().clock()) / 1000); showing = 0;
        if (change) {
            std::vector<Route> next = std::move(offered);
            offered.clear(); ++requestGen;
            if (install(std::move(next), "faster route", true)) { lastRefreshMs = loop().clock(); updates = 1; if (lastFix) { apply(engine->onFix(*lastFix), nullptr); return; } }
        }
        notify();
    }
    void tripUpdate(const Fix& f) {
        lastRefreshMs = f.timeMs; ++updates;
        const auto me = id; const int gen = requestGen, version = routeVersion; const double along = status->along;
        const Json ask = {{"route", routes[0].update}, {"along", along}, {"lat", status->lat}, {"lng", status->lng}, {"course", status->course}, {"speed", f.speed},
                          {"toLat", destLat}, {"toLng", destLng}, {"avoidTolls", settings.avoidTolls}, {"avoidHighways", settings.avoidHighways},
                          {"seconds", double(loop().clock() - startedMs) / 1000}, {"session", Json::array({std::to_string(tripIds[0]), std::to_string(tripIds[1])})},
                          {"trip", tripName}, {"last", lastUpdateId}, {"shown", shownAlertId}};
        auto work = [me, gen, version, along, f, text = ask.dump()] {
            Json reply; std::string error;
            try { reply = Json::parse(loop().updates(text)); if (reply.contains("error")) error = optString(reply, "error"); else if (optInt(reply, "status", 0) != 0) error = "status " + optString(reply, "status"); }
            catch (const std::exception& e) { error = e.what(); }
            loop().post([me, gen, version, along, f, reply = std::move(reply), error] {
                auto* s = current(me);
                if (!s || s->ended || gen != s->requestGen || version != s->routeVersion || s->phase != GUIDING || !s->status) return;
                if (!error.empty()) { diag::log("nav session trip update failed: %s", error.c_str()); s->refresh(f); return; }
                s->useUpdate(reply, along);
            });
        };
        if (loop().testMode) work(); else std::thread(work).detach();
    }
    void useUpdate(const Json& reply, double along) {
        Route& now = routes[0];
        lastUpdateId = optString(reply, "last");
        if (const auto t = reply.find("traffic"); t != reply.end() && t->is_object()) {
            const Json &c = t->at("colors"), &o = t->at("offsets");
            slow = Json::array();
            for (std::size_t i = 0; i < std::min(c.size(), o.size()); ++i) if (c[i].is_number() && o[i].is_number()) { slow.push_back(c[i].get<int>()); slow.push_back(int(std::lround(along + o[i].get<double>()))); }
        }
        if (reply.contains("sessionState")) now.update["sessionState"] = reply["sessionState"];
        std::map<int, int> byId;
        for (const auto& s : reply.value("steps", Json::array())) if (s.is_array() && s.size() == 2) byId[s[0].get<int>()] = s[1].get<int>();
        std::vector<int> seconds;
        for (const auto& s : now.update.value("steps", Json::array())) { const auto it = byId.find(s[0].get<int>()); seconds.push_back(it == byId.end() ? -1 : it->second); }
        if (seconds.size() == now.steps.size()) engine->updateTimes(along, seconds);
        offered = parse(Json{{"status", "DIRECTIONS_RESPONSE_STATUS_SUCCESS"}, {"routes", reply.value("routes", Json::array())}});
        offered.erase(std::remove_if(offered.begin(), offered.end(), [](const Route& r) { return r.steps.empty() || r.polyline.size() < 2; }), offered.end());
        const Json list = reply.value("alerts", Json::array());
        const double before = status->remainingSec;
        useAlerts(std::vector<Json>(list.begin(), list.end()));
        if (lastFix) apply(engine->onFix(*lastFix), nullptr);
        diag::log("nav session trip update steps=%zu alerts=%zu others=%zu sec=%.0f (was %.0f)", byId.size(), list.size(), offered.size(), status->remainingSec, before);
    }
    double courseFor(const Fix& f) const { return f.course >= 0 && f.speed > 0 ? f.course : -1; }   // course only when moving
    void requestRoute(const Fix& from, bool reroute) { requestRoute(from, reroute, 0, ++requestGen); }
    void requestRoute(const Fix& from, bool reroute, int attempt, int gen) {
        setPhase(reroute ? REROUTING : LOADING);
        diag::log("nav session request %s trip=%llu gen=%d attempt=%d", reroute ? "reroute" : "route", (unsigned long long)id, gen, attempt);
        fetch(from, [this, from, reroute, attempt, gen](std::optional<std::vector<Route>> got, std::string error) {
            if (gen != requestGen || ended) return;
            if (got) {
                if (got->empty() || (*got)[0].steps.empty() || (*got)[0].polyline.size() < 2) { fail(reroute, "no route in the reply"); return; }
                if ((*got)[0].next.size() != (wanted ? wanted->size() : stops.size())) { fail(reroute, "the reply leaves a stop out"); return; }
                if (!install(std::move(*got), reroute ? "reroute" : "route", reroute)) { fail(reroute, "no route in the reply"); return; }
                if (wanted) { stops = std::move(*wanted); wanted.reset(); }
                atStop = false;
                lastRefreshMs = loop().clock(); updates = 0;
                setPhase(GUIDING);
                if (lastFix) apply(engine->onFix(*lastFix), nullptr);
                return;
            }
            const bool transientError = error.find("HTTP 4") == std::string::npos;
            if (transientError && attempt < settings.routeRetries) {
                const double cap = std::min(4000.0, 1000.0 * double(1 << attempt));
                const auto waitMs = std::int64_t(std::uniform_real_distribution<double>(0, cap)(rng));
                diag::log("nav session %s retry %d/%d in %lldms after %s trip=%llu gen=%d", reroute ? "reroute" : "route", attempt + 1,
                          settings.routeRetries, (long long)waitMs, error.c_str(), (unsigned long long)id, gen);
                const auto me = id;
                loop().post([me, from, reroute, attempt, gen] {
                    if (auto* s = current(me); s && gen == s->requestGen && !s->ended) s->requestRoute(from, reroute, attempt + 1, gen);
                }, waitMs);
                return;
            }
            fail(reroute, error);
        });
    }
    // Runs the route source off the session thread (it blocks on the network) and posts the parsed answer back.
    void fetch(const Fix& from, std::function<void(std::optional<std::vector<Route>>, std::string)> done) {
        const auto me = id; const double fLat = from.lat, fLng = from.lng, tLat = destLat, tLng = destLng, course = courseFor(from);
        diag::log("DBG/navfix request from=%.6f,%.6f to=%.6f,%.6f course=%.1f", fLat, fLng, tLat, tLng, course);
        const bool car = transport == Transport::Car, tolls = car && settings.avoidTolls, highways = car && settings.avoidHighways;
        const std::string mode = car ? "drive" : transport == Transport::Walk ? "walk" : "cycle";
        const bool withAlerts = live();
        Places on; for (const auto& s : wanted ? *wanted : stops) on.push_back({s.lat, s.lng});
        auto work = [=] {
            std::optional<std::vector<Route>> got; std::string error;
            try {
                const Json j = Json::parse(loop().source(mode, withAlerts, fLat, fLng, tLat, tLng, tolls, highways, course, on));
                if (j.contains("error")) error = j["error"].is_string() ? j["error"].get<std::string>() : "error";
                else got = parse(j);
            } catch (const std::exception& e) { error = e.what(); }
            if (error.empty() && !got) error = "no route in the reply";
            loop().post([me, done, got = std::move(got), error]() mutable { if (current(me)) done(std::move(got), error); });
        };
        if (loop().testMode) work(); else std::thread(work).detach();
    }
    void fail(bool reroute, const std::string& reason) {
        diag::log("nav session %s failed: %s", reroute ? "reroute" : "route", reason.c_str());
        if (wanted) { ++stopFailures; wanted.reset(); }
        if (reroute && engine) { setPhase(atStop ? AT_STOP : GUIDING); return; }   // keep the old route; NavEngine asks again later
        failReason = reason;
        setPhase(FAILED);
    }
    // ---- stops on the way ----
    void changeStops(std::vector<Stop> to, const char* why) {
        diag::log("nav session stops %zu -> %zu %s", stops.size(), to.size(), why);
        if (engine && lastFix && phase != FAILED) { wanted = std::move(to); requestRoute(*lastFix, true); return; }
        stops = std::move(to);   // no route yet: the first one is asked with them
        if (phase == LOADING && lastFix) requestRoute(*lastFix, false); else notify();
    }
    // MNDepartureUpdater: with server regions that make the arrival (action 2) two positions in a row outside one; else the farthest arrival point
    // is more than 75 % of (125 m + its own distance from the end of the stretch) away, without points 250 m from the stop. The score never falls.
    bool leftStop(const Fix& f) {
        const Route& r = routes[0];
        const auto& end = r.polyline.back();
        bool regions = false, outside = false;
        if (r.arrival) for (const auto& b : r.arrival->boxes) if (b[4] == 2) { regions = true; outside = outside || f.lat < b[0] || f.lng < b[1] || f.lat > b[2] || f.lng > b[3]; }
        if (regions) { outsideInARow = outside ? outsideInARow + 1 : 0; return outsideInARow >= 2; }
        double away = 0, need = 0;
        if (r.arrival) for (const auto& p : r.arrival->points)
            if (const double d = NavEngine::hav(f.lat, f.lng, p[0], p[1]); d > away) { away = d; need = 125 + NavEngine::hav(end[0], end[1], p[0], p[1]); }
        if (!r.arrival || r.arrival->points.empty()) { away = NavEngine::hav(f.lat, f.lng, stops[0].lat, stops[0].lng); need = 250 + NavEngine::hav(end[0], end[1], stops[0].lat, stops[0].lng); }
        if (need > 0) leaveScore = std::max(leaveScore, away / need);
        return leaveScore > 0.75;
    }
    void nextStretch(const char* why) {
        if (stops.empty() || routes.empty() || !lastFix) return;
        diag::log("nav session next stretch: %s, %zu stops before", why, stops.size());
        stops.erase(stops.begin()); atStop = false;
        Json later = routes[0].next;
        std::vector<Route> one;
        if (!later.empty()) {
            Json first = later[0]; later.erase(0);
            if (!later.empty()) first["next"] = std::move(later);
            one = parse(Json{{"status", "DIRECTIONS_RESPONSE_STATUS_SUCCESS"}, {"routes", Json::array({first})}});
        }
        if (one.empty() || !install(std::move(one), "next stretch", true)) { requestRoute(*lastFix, true); return; }
        lastRefreshMs = loop().clock(); updates = 0;
        setPhase(GUIDING);
        apply(engine->onFix(*lastFix), nullptr);
    }
    void nextStop() {
        if (stops.empty()) return;
        if (atStop) nextStretch("asked for"); else changeStops({stops.begin() + 1, stops.end()}, "skip");
    }
    void refresh(const Fix& f) {   // silent route update (iOS ETAUpdateInterval)
        lastRefreshMs = f.timeMs;
        const int gen = requestGen;
        fetch(f, [this, gen](std::optional<std::vector<Route>> got, std::string error) {
            if (!got) { diag::log("nav session refresh failed %s", error.c_str()); return; }
            if (gen != requestGen || ended || phase != GUIDING || got->empty() || !status) return;
            const bool same = (*got)[0].next.size() == stops.size() && sameWay((*got)[0], routes.empty() ? nullptr : &routes[0], status->step);
            diag::log("nav session refresh same=%d sec=%d (was %.0f)", same ? 1 : 0, (*got)[0].expectedTimeSec, status->remainingSec);
            if (same && install(std::move(*got), "refresh", true) && lastFix) apply(engine->onFix(*lastFix), nullptr);
        });
    }
    static std::string key(const Step& s) { return s.maneuver + "|" + s.name0; }
    static bool sameWay(const Route& fresh, const Route* cur, int curStep) {   // same remaining maneuvers
        if (!cur) return false;
        std::vector<std::string> a, b;
        for (std::size_t i = 1; i < fresh.steps.size(); ++i) a.push_back(key(fresh.steps[i]));
        for (std::size_t i = std::size_t(std::max(curStep, 1)); i < cur->steps.size(); ++i) b.push_back(key(cur->steps[i]));
        return !a.empty() && a == b;
    }
    bool selectAlternate(int i) {
        if (ended || atStop || routes.empty() || i < 0 || std::size_t(i) + 1 >= routes.size()) return false;
        std::vector<Route> order;
        order.push_back(routes[std::size_t(i) + 1]);
        order.push_back(routes[0]);
        for (std::size_t k = 1; k < routes.size(); ++k) if (k != std::size_t(i) + 1) order.push_back(routes[k]);
        if (!install(std::move(order), "alternate picked", false)) return false;
        lastRefreshMs = loop().clock();
        if (lastFix) apply(engine->onFix(*lastFix), nullptr); else notify();
        return true;
    }
    bool install(std::vector<Route> rs, const char* why, bool startsHere) {
        const Route& r = rs[0];
        const std::size_t n = r.steps.size();
        if (n == 0 || r.polyline.size() < 2) { diag::log("nav session install %s rejected: empty route", why); return false; }
        std::vector<int> ends(n), secs(n), maneuvers(n); std::vector<double> dist(n);
        for (std::size_t i = 0; i < n; ++i) { ends[i] = r.steps[i].endIndex; maneuvers[i] = r.steps[i].maneuverNumber; dist[i] = r.steps[i].distanceMeters; secs[i] = r.steps[i].expectedTimeSec; }
        auto fresh = std::make_unique<NavEngine>(r.polyline, ends, dist, secs, r.arrival, settings.rerouteOriginSuppressM);
        std::vector<std::vector<std::array<double, 2>>> parts;
        for (const auto& s : r.steps) parts.push_back(s.timeParts);
        fresh->useTunnels(r.tunnels, std::move(parts));
        fresh->useMatcher(transport, makeRouteMatcher(transport, r.polyline, fresh->stepEnds(), maneuvers, startsHere));
        if (engine) NavEngine::carryOver(*engine, *fresh);
        engine = std::move(fresh);
        routes = std::move(rs);
        ++routeVersion;
        const Route& now = routes[0];
        slow = nullptr;
        offered.clear(); useAlerts(now.alerts);
        diag::log("nav session install %s name=%s steps=%zu m=%.0f s=%d arrival=%d alternates=%zu tunnels=%zu", why, now.name.c_str(), n, now.distanceMeters,
                  now.expectedTimeSec, now.arrival ? 1 : 0, routes.size() - 1, now.tunnels.size());
        {   // DBG/navfix: the installed route's geometry (capped at 40 points) to compare with the fixes
            std::string pts;
            for (std::size_t i = 0; i < now.polyline.size() && i < 40; ++i) {
                char b[48]; std::snprintf(b, sizeof b, "%s%.6f,%.6f", i ? " " : "", now.polyline[i][0], now.polyline[i][1]); pts += b;
            }
            diag::log("DBG/navfix route %s points=%zu line=%s", why, now.polyline.size(), pts.c_str());
        }
        publishRoutes();
        return true;
    }
    void setPhase(int p) {
        if (phase != p) diag::log("nav session phase %s -> %s%s trip=%llu gen=%d", phaseName(phase), phaseName(p),
                                  p == FAILED ? (" (" + failReason + ")").c_str() : "", (unsigned long long)id, requestGen);
        phase = p;
        notify();
    }
    void notify() { if (!ended && !stepsOnly) prompter(); publish(); }

    // NavPrompter.onSession: of the current step's lines, the one whose window [end, start] holds the distance to the
    // maneuver (several -> smallest start), once; dropped (voiceEpoch) on a new route or a new step.
    void prompter() {
        if (phase == ARRIVED || phase == AT_STOP || phase == FAILED || ended) {
            if (pStep != -2) { ++voiceEpoch; pStep = -2; diag::log("nav prompt idle phase=%s", phaseName(phase)); }
            return;
        }
        if (routes.empty() || !status || phase != GUIDING) return;
        if (routeVersion != pRouteVersion) { pRouteVersion = routeVersion; spoken.clear(); ++voiceEpoch; pStep = -1; }
        const int st = status->step;
        if (st != pStep) { if (pStep >= 0) ++voiceEpoch; pStep = st; }
        if (st < 0 || std::size_t(st) >= routes[0].steps.size()) return;
        const Step& rs = routes[0].steps[std::size_t(st)];
        const double left = status->toManeuver;
        int pick = -1;
        for (std::size_t i = 0; i < rs.spoken.size(); ++i) {
            const Line& ln = rs.spoken[i];
            if (left > ln.start || left < ln.end || spoken.count(pkey(st, int(i)))) continue;
            if (pick < 0 || ln.start < rs.spoken[std::size_t(pick)].start) pick = int(i);
        }
        if (pick < 0 || settings.voiceLevel != 0) return;   // alerts only / muted: no turn lines
        const Line& ln = rs.spoken[std::size_t(pick)];
        Prompt p; p.seq = ++promptSeq; p.text = lineTextFor(ln, settings.metric);
        for (std::size_t i = 0; i < rs.spoken.size(); ++i)
            if (rs.spoken[i].start >= ln.start && spoken.insert(pkey(st, int(i))).second) p.claimed.push_back(pkey(st, int(i)));
        diag::log("nav prompt step=%d type=%s window=%d..%d at=%.0f \"%s\"", st, ln.type.c_str(), ln.end, ln.start, left, p.text.c_str());
        prompts.push_back(std::move(p));
        while (prompts.size() > 16) prompts.pop_front();
    }
    static std::string pkey(int step, int i) { return std::to_string(step) + ":" + std::to_string(i); }
    void spokenResult(std::int64_t seq, bool ok) {
        if (ok) return;
        for (const auto& p : prompts) if (p.seq == seq) {
            for (const auto& k : p.claimed) spoken.erase(k);
            diag::log("nav prompt not delivered (focus refused) -> retry while its window lasts");
        }
    }

    Json snapshot() const {
        Json s = {{"active", !ended}, {"ended", ended}, {"trip", id}, {"phase", phaseName(phase)}, {"failReason", failReason},
                  {"destName", destName}, {"destLat", destLat}, {"destLng", destLng}, {"stepsOnly", stepsOnly}, {"transport", int(transport)}, {"precise", precise},
                  {"routeVersion", routeVersion}, {"alternates", routes.empty() ? 0 : routes.size() - 1}, {"lastFixMs", lastFixMs},
                  {"voiceEpoch", voiceEpoch}, {"status", nullptr}, {"alert", nullptr}, {"stops", Json::array()}, {"stopFailures", stopFailures}, {"changingStops", bool(wanted)}, {"slow", slow}};
        for (const auto& x : stops) s["stops"].push_back({{"name", x.name}, {"lat", x.lat}, {"lng", x.lng}});
        if (showing) {   // the card: {distance} in the subtitle is `metres`; the bar runs from `sinceMs` for `seconds`
            const Json& a = alertsByKey.at(showing);
            s["alert"] = {{"key", std::to_string(showing)}, {"style", optString(a, "style")}, {"kind", optInt(a, "kind", 0)}, {"metres", toIncident()},
                          {"title", alertText(a.value("title", Json::object()), 0, settings.metric, false)}, {"subtitle", alertText(a.value("subtitle", Json::object()), 0, settings.metric, false)},
                          {"sinceMs", alertSinceMs}, {"seconds", optInt(a, "seconds", 20)}, {"buttons", a.value("buttons", Json::array())}, {"points", a.value("points", Json::array())}};
        }
        if (status) {
            const Status& t = *status;
            s["status"] = {{"onRoute", t.onRoute}, {"offRoute", t.offRoute}, {"arrived", t.arrived}, {"projecting", t.projecting},
                           {"step", t.step}, {"toManeuver", t.toManeuver}, {"remaining", t.remaining}, {"remainingSec", t.remainingSec},
                           {"along", t.along}, {"lat", t.lat}, {"lng", t.lng}, {"course", t.course}, {"distanceFromRoute", t.distanceFromRoute},
                           {"speed", t.speed}, {"misses", t.misses}, {"note", t.note}};
        }
        Json ps = Json::array();
        for (const auto& p : prompts) ps.push_back({{"seq", p.seq}, {"text", p.text}});
        s["prompts"] = ps;
        return s;
    }
    void publish() const {
        const std::string text = snapshot().dump(-1, ' ', true);
        { std::lock_guard<std::mutex> l(stateMutex); stateJson = text; ++stateVersion; }
        stateChanged.notify_all();
    }
    void publishRoutes() const {
        Json rs = Json::array(), lines = Json::array();
        for (const auto& r : routes) rs.push_back(r.json);
        if (!routes.empty()) for (const auto& st : routes[0].steps) for (const auto& ln : st.spoken) lines.push_back(lineTextFor(ln, settings.metric));
        const std::string text = Json{{"routeVersion", routeVersion}, {"routes", rs}, {"voiceLines", lines}}.dump(-1, ' ', true);
        std::lock_guard<std::mutex> l(stateMutex); routesText = text;
    }
};
std::unique_ptr<Session> currentSession;   // session thread only
Session* Session::current(std::uint64_t want) { return currentSession && currentSession->id == want ? currentSession.get() : nullptr; }
Session* active() { return currentSession && !currentSession->ended ? currentSession.get() : nullptr; }
}  // namespace

std::string spokenDistance(float meters, bool metric) {   // IosNavView.spokenDistance
    if (metric) {
        if (meters < 1000) return std::to_string(std::max(50, javaRoundF(meters / 50.f) * 50)) + " metres";
        const float km = meters / 1000.f;
        return km >= 10 ? std::to_string(javaRoundF(km)) + " kilometres" : fmt1(km) + " kilometres";
    }
    const float mi = meters / 1609.344f;
    if (mi < 0.1f) return std::to_string(std::max(100, javaRoundF(meters * 3.28084f / 100.f) * 100)) + " feet";
    if (mi >= 10) return std::to_string(javaRoundF(mi)) + " miles";
    const std::string v = fmt1(mi);
    return v == "1.0" ? "1 mile" : v + " miles";
}

void start(double destLat, double destLng, const std::string& name, bool stepsOnly, Transport transport) {
    loop().post([=] {
        if (auto* s = active()) s->ended = true, diag::log("nav session end why=replaced trip=%llu", (unsigned long long)s->id);
        currentSession = std::make_unique<Session>(destLat, destLng, name, stepsOnly, transport);
        diag::log("nav session start dest=%s trip=%llu steps=%d transport=%d", name.c_str(), (unsigned long long)currentSession->id, stepsOnly ? 1 : 0, int(transport));
        { std::lock_guard<std::mutex> l(stateMutex); routesText = R"({"routeVersion":0,"routes":[],"voiceLines":[]})"; }
        currentSession->publish();
        currentSession->startTick();
    });
}
void setSettings(const Settings& s) { loop().post([s] { settings = s; if (auto* a = active()) a->publishRoutes(); }); }
void onFix(const Fix& f) { loop().post([f] { if (auto* s = active()) s->onFix(f); }); }
void setPrecise(bool p) {
    loop().post([p] {
        auto* s = active();
        if (!s || s->precise == p) return;
        s->precise = p; diag::log("nav session precise=%d", p ? 1 : 0);
        if (!p) s->fail(false, "precise"); else s->notify();
    });
}
void serviceFailed(const std::string& reason) {
    loop().post([reason] {
        auto* s = active();
        if (!s) return;
        diag::log("nav session service failed: %s", reason.c_str());
        s->failReason = reason; ++s->requestGen; s->setPhase(FAILED);
    });
}
void retry() {
    loop().post([] {
        auto* s = active();
        if (!s) return;
        diag::log("nav session retry");
        if (!s->precise) { s->fail(false, "precise"); return; }
        if (!s->lastFix) { s->setPhase(LOCATING); return; }   // Kotlin restarts GPS / the service before calling retry
        s->requestRoute(*s->lastFix, false);
    });
}
void selectAlternate(int index) { loop().post([index] { if (auto* s = active()) s->selectAlternate(index); }); }
void addStop(double lat, double lng, const std::string& name) {
    loop().post([=] { if (auto* s = active()) { auto to = s->wanted ? *s->wanted : s->stops; if (s->atStop && !s->wanted && !to.empty()) to.erase(to.begin()); to.insert(to.begin(), {lat, lng, name}); s->changeStops(std::move(to), "add"); } });
}
void removeStop(int index) {
    loop().post([index] {
        auto* s = active();
        if (!s || index < 0) return;
        if (index == 0 && s->atStop && !s->wanted) { s->nextStop(); return; }
        auto to = s->wanted ? *s->wanted : s->stops;
        if (std::size_t(index) < to.size()) { to.erase(to.begin() + index); s->changeStops(std::move(to), "remove"); }
    });
}
void nextStop() { loop().post([] { if (auto* s = active()) s->nextStop(); }); }
void answerAlert(bool accept) { loop().post([accept] { if (auto* s = active()) s->answerAlert(accept); }); }
void spokenResult(std::int64_t seq, bool ok) { loop().post([seq, ok] { if (auto* s = active()) s->spokenResult(seq, ok); }); }
void end(const std::string& why) {
    loop().post([why] {
        auto* s = active();
        if (!s) return;
        s->ended = true; ++s->requestGen;
        diag::log("nav session end why=%s trip=%llu", why.c_str(), (unsigned long long)s->id);
        s->publish();
    });
}
std::string awaitState(std::int64_t lastVersion) {
    std::unique_lock<std::mutex> l(stateMutex);
    stateChanged.wait_for(l, std::chrono::seconds(1), [&] { return stateVersion != lastVersion; });
    return std::string(R"({"version":)") + std::to_string(stateVersion) + R"(,"state":)" + stateJson + "}";
}
std::string routesJson() { std::lock_guard<std::mutex> l(stateMutex); return routesText; }

void testHooks(RouteSource source, Clock clock, UpdateSource updates) {
    auto& lp = loop();
    std::lock_guard<std::mutex> l(lp.m);
    lp.testMode = true; lp.source = std::move(source); lp.clock = std::move(clock);
    lp.updates = updates ? std::move(updates) : [](const std::string&) { return std::string(R"({"error":"not in this check"})"); };
}
void testDrain() {
    auto& lp = loop();
    for (;;) {
        Task t;
        { std::lock_guard<std::mutex> l(lp.m); if (!lp.takeDue(t)) return; }
        t.fn();
    }
}
}  // namespace iosmaps::core::nav
