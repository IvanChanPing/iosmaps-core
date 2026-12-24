// nav_session.cpp — see nav_session.hpp. Claude 2026-12-19: port of NavSession.java + NavPrompter.java (+ NavRoute.parse,
// IosNavView.lineTextFor / spokenDistance) from the test app (iosmaps-nav-screens bb87df1). Java names kept.
// DELIBERATE DIFFERENCE: Java retried every failed route request because its callback got the exception class name
// (never "HTTP 4xx"); here a 4xx answer from Apple is not retried, as the Java comment intends.
#include "nav_session.hpp"
#include "apple_directions.hpp"
#include "diag.hpp"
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

// ---- route data (NavRoute.parse port: only what the session/prompter need; screens read routesJson) ----
struct Line { std::string type; int start = 0, end = 0, distanceMeters = -1; std::vector<std::string> texts; };
struct Step { std::string maneuver, name0; int endIndex = -1, expectedTimeSec = 0, maneuverNumber = 0; double distanceMeters = 0; std::vector<Line> spoken; };
struct Route {
    Json json; std::string name; double distanceMeters = 0; int expectedTimeSec = 0;
    std::vector<std::array<double, 2>> polyline; std::vector<Step> steps; std::optional<Arrival> arrival;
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
const char* phaseName(int p) { static const char* n[] = {"LOCATING", "LOADING", "FAILED", "GUIDING", "REROUTING", "ARRIVED"}; return n[p]; }
enum Phase { LOCATING, LOADING, FAILED, GUIDING, REROUTING, ARRIVED };

// ---- the session thread (Java: Handler on the main looper) ----
struct Task { std::int64_t due; std::uint64_t order; std::function<void()> fn; };
struct Loop {
    std::mutex m; std::condition_variable cv; std::deque<Task> tasks; std::uint64_t order = 0; bool threadStarted = false, testMode = false;
    Clock clock = [] { return std::int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); };
    RouteSource source = [](const std::string& mode, double fLat, double fLng, double tLat, double tLng, bool tolls, bool highways, double course) {
        directions::Request r; r.fromLat = fLat; r.fromLng = fLng; r.toLat = tLat; r.toLng = tLng; r.mode = mode;
        r.avoidTolls = tolls; r.avoidHighways = highways; r.course = course;
        return directions::directions(r).dump();
    };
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
    // prompter (NavPrompter)
    std::set<std::string> spoken; int pRouteVersion = -1, pStep = -1;
    std::int64_t voiceEpoch = 0, promptSeq = 0; std::deque<Prompt> prompts;
    std::mt19937 rng{std::random_device{}()};
    static inline std::uint64_t ids = 0;

    void startTick() { tickLater(); }
    void tickLater() { const auto me = id; loop().post([me] { if (auto* s = current(me)) s->tick(); }, 1000); }
    static Session* current(std::uint64_t want);

    void tick() {   // 1 s clock: GPS-gap projection (NavEngine.onTick) and a redraw so "Locating" can appear
        if (ended) return;
        if (engine && (phase == GUIDING || phase == REROUTING)) {
            const auto s = engine->onTick(loop().clock());
            if (s) apply(*s, nullptr); else notify();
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
        if (s.arrived && phase != ARRIVED) { setPhase(ARRIVED); return; }
        if (s.wantsReroute && phase == GUIDING && f) { engine->noteReroute(*f); requestRoute(*f, true); return; }
        if (f && phase == GUIDING && f->timeMs - lastRefreshMs >= ETA_UPDATE_INTERVAL_MS && s.onRoute) refresh(*f);
        notify();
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
                if (!install(std::move(*got), reroute ? "reroute" : "route", reroute)) { fail(reroute, "no route in the reply"); return; }
                lastRefreshMs = loop().clock();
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
        auto work = [=] {
            std::optional<std::vector<Route>> got; std::string error;
            try {
                const Json j = Json::parse(loop().source(mode, fLat, fLng, tLat, tLng, tolls, highways, course));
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
        if (reroute && engine) { setPhase(GUIDING); return; }   // keep the old route; NavEngine asks again later
        failReason = reason;
        setPhase(FAILED);
    }
    void refresh(const Fix& f) {   // silent route update (iOS ETAUpdateInterval)
        lastRefreshMs = f.timeMs;
        const int gen = requestGen;
        fetch(f, [this, gen](std::optional<std::vector<Route>> got, std::string error) {
            if (!got) { diag::log("nav session refresh failed %s", error.c_str()); return; }
            if (gen != requestGen || ended || phase != GUIDING || got->empty() || !status) return;
            const bool same = sameWay((*got)[0], routes.empty() ? nullptr : &routes[0], status->step);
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
        if (ended || routes.empty() || i < 0 || std::size_t(i) + 1 >= routes.size()) return false;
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
        fresh->useMatcher(transport, makeRouteMatcher(transport, r.polyline, fresh->stepEnds(), maneuvers, startsHere));
        if (engine) NavEngine::carryOver(*engine, *fresh);
        engine = std::move(fresh);
        routes = std::move(rs);
        ++routeVersion;
        const Route& now = routes[0];
        diag::log("nav session install %s name=%s steps=%zu m=%.0f s=%d arrival=%d alternates=%zu", why, now.name.c_str(), n, now.distanceMeters,
                  now.expectedTimeSec, now.arrival ? 1 : 0, routes.size() - 1);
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
        if (phase == ARRIVED || phase == FAILED || ended) {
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
                  {"voiceEpoch", voiceEpoch}, {"status", nullptr}};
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

void testHooks(RouteSource source, Clock clock) {
    auto& lp = loop();
    std::lock_guard<std::mutex> l(lp.m);
    lp.testMode = true; lp.source = std::move(source); lp.clock = std::move(clock);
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
