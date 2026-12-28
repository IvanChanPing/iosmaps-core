#pragma once
// nav_session — one LIVE trip in C++ (owner 2026-12-19: nav logic in C++, screens in Compose). Port of the test app's
// NavSession.java (phases, route request / reroute / 120 s refresh, retries, alternates) + NavPrompter.java (which iOS
// turn line to speak) + IosNavView.lineTextFor/spokenDistance (the spoken text), driving apple_directions (routes) and
// nav_engine (tracking). Kotlin keeps only what needs Android: GPS + foreground service + notification (NavService),
// the voice (NavVoice), settings storage and the "Resume Route" save.
//
// Phases (shown by the screen, nothing silent): Locating (no fix yet), Loading ("Getting directions"), Failed
// ("Directions Not Available", failReason), Guiding, Rerouting, Arrived (iOS AutomaticallyEndOnArrival = false: the trip
// stays until End Route). Refresh every 120 s (iOS NavigationConfig ETAUpdateInterval): a fresh route that does the same
// remaining maneuvers replaces the current one silently. By car with traffic alerts on, Apple's own trip update is asked instead (new step
// times, alerts, faster routes; apple_directions tripUpdate); the old refresh is the fallback. Reroute: NavEngine decides; asked from the fix with its course.
// Stops on the way (owner 2026-12-24 "in nav search and select must work"): Apple plans one stretch per stop (apple_directions "next"). A new stop
// is the next one, as iOS insertWaypoint; the old route stays until the new one is here. At a stop the phase is AtStop until the car leaves it by
// iOS's rule (MNDepartureUpdater 24B156) or nextStop() is called; then the next stretch is driven. No traffic alerts while a stop is ahead.
// Threading: everything runs on one session thread (like the Java Handler on the main looper); the JNI calls post to it.
// Kotlin reads the state with awaitState() (blocking, returns a JSON snapshot when it changed) and the routes with
// routesJson(). Spoken prompts travel in the snapshot ("prompts" with increasing seq; "voiceEpoch" bumps = drop pending).
// Logging: "nav session ..." / "nav engine ..." / "nav prompt ..." lines in the core log (auto-uploaded).
// Verification: tools/nav_session_check.cpp (host, scripted trip with the golden routes as the route source).
// Phone: UNVERIFIED.
#include "nav_engine.hpp"
#include <cstdint>
#include <functional>
#include <string>

namespace iosmaps::core::nav {
struct Settings { bool avoidTolls = false, avoidHighways = false, metric = false; int voiceLevel = 0; double rerouteOriginSuppressM = 0; int routeRetries = 2; bool trafficAlerts = true; };

using Places = std::vector<std::array<double, 2>>;   // {lat, lng}
// Route source: (fromLat, fromLng, toLat, toLng, avoidTolls, avoidHighways, course, stops) -> compact route JSON text, or throws.
using RouteSource = std::function<std::string(const std::string& mode, bool live, double, double, double, double, bool, bool, double, const Places&)>;   // mode drive | walk | cycle; live = with traffic alerts
using UpdateSource = std::function<std::string(const std::string& ask)>;   // directions::tripUpdate, as text
using Clock = std::function<std::int64_t()>;   // wall-clock ms (the same clock Kotlin stamps fixes with)

// Session control (any thread; work runs on the session thread).
void start(double destLat, double destLng, const std::string& name, bool stepsOnly, Transport transport = Transport::Car);
void setSettings(const Settings& s);
void onFix(const Fix& f);                // an accepted fix (Kotlin already dropped stale ones, > 10 s old)
void setPrecise(bool precise);
void serviceFailed(const std::string& reason);
void retry();                            // "Try Again"
void selectAlternate(int index);
void addStop(double lat, double lng, const std::string& name);   // the next stop
void removeStop(int index);
void nextStop();                         // at a stop: drive on; before it: leave it out
void spokenResult(std::int64_t seq, bool ok);   // the voice could not play prompt seq (audio focus refused): may retry
void end(const std::string& why);
void answerAlert(bool accept);           // the traffic alert's card: true = "Yes" (drive the faster route), false = "No" / X
// State for Kotlin: blocks until the state version differs from lastVersion (or 1 s passed), returns the JSON snapshot.
std::string awaitState(std::int64_t lastVersion);
std::string routesJson();                // {routeVersion, routes:[current, alternates...] (compact JSON), voiceLines:[...]}

// Host checks only: replace the route source / clock and run the session thread's queue until idle.
void testHooks(RouteSource source, Clock clock, UpdateSource updates = {});
void testDrain();

// Pure text helpers (IosNavView ports), exposed for the host check.
std::string spokenDistance(float meters, bool metric);
}  // namespace iosmaps::core::nav
