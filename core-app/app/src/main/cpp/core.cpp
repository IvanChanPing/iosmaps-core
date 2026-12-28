// core.cpp — see core.hpp.
#include "core.hpp"
#include "text_engine.hpp"
#include "apple_tiles.hpp"
#include "camera.hpp"
#include "coverage_plan.hpp"
#include "hiking.hpp"
#include "indoor.hpp"
#include "detail_coverage.hpp"
#include "diag.hpp"
#include "globe.hpp"
#include "ground.hpp"
#include "landmark.hpp"
#include "flyover.hpp"
#include "route_drape.hpp"
#include "puck.hpp"
#include "road_decal.hpp"
#include "satellite.hpp"
#include "sat_heights.hpp"
#include "saved_versions.hpp"
#include "job_queue.hpp"
#include "mesh.hpp"
#include "house_numbers.hpp"
#include "net.hpp"
#include "scene.hpp"
#include "screen_ticks.hpp"
#include "style.hpp"
#include "mark_fades.hpp"
#include "traffic.hpp"
#include "transit.hpp"
#include "vk_renderer.hpp"
#include "vmp4.hpp"
#include <cctype>
#include <android/configuration.h>
#include <android/thermal.h>
#include <dirent.h>
#include <fcntl.h>
#include <openssl/sha.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <deque>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <map>
#include <vector>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>

namespace iosmaps::core {
namespace {
// The geod manifest request the old app used (NativeTileClient.MANIFEST, iOS 27.2.1 24B156 identity).
const char* MANIFEST_URL = "https://gspe35-ssl.ls.apple.com/geo_manifest/dynamic/config?application=geod&application_version=1"
                           "&country_code=US&hardware=iPhone17,1&os=ios&os_build=24B156&os_version=27.2.1";
// Start view: centre of tile 14/4823/6158 (Hudson River + west Manhattan, W 50s-60s) at camera zoom 15.0, so the data tiles
// are z14 shown at 512 points each (SLICE 3 FACTS). The CI checks name this tile.
constexpr int START_Z = 14, START_X = 4823, START_Y = 6158;
constexpr double START_ZOOM = 15.0;
// Fetch threads (item 7 of the 2026-12-21 list): iOS GeoServices 24B156 key GeoServicesConfig_MaxConcurrentTileRequests (id 214,
// metadata 0x1eb62d8c0 set up by 0x19200fe20) defaults to a GEOConfig.Value holding 0 = no app-level cap, so the URL session
// decides: developer.apple.com URLSessionConfiguration.httpMaximumConnectionsPerHost "The default value is 6" for HTTP/1.1
// (HTTP/2 multiplexes and ignores it). Our curl is HTTP/1.1 only (USE_NGHTTP2 OFF), so 6 parallel downloads, one per thread.
// OURS (labelled, no iOS source for this count): raw-byte store bound 512 tiles (charter rule 1 keeps raw
// bytes, ~10-50 KB each). GPU keep count IS iOS-sourced: World::purge keep ~ (9 + w/512) * (9 + h/512), per layer.
constexpr int kFetchThreads = 6;
constexpr int kGroundThreads = 3;   // ground (style 58/79) workers, see groundWorker (item 8 of the 2026-12-21 list); OURS count
constexpr std::size_t kRawStoreLimit = 512;
// Build-once counts are OURS: two local workers, one for geometry/cache/restyling and one for optional text;
// drawable geometry never waits behind font work or network downloads. 256 MB built-tile disk cache (least recently used removed);
// at most ~6 ms of GPU uploads per frame (the rest waits for the next frame); per-layer GPU byte budgets. iOS has per-layer
// byte budgets too (md::World::purge: 10/30/40/60/90 MB by layer type, REA 2026-12-08); which iOS layer type matches our
// two layers was not read, so the values here are ours.
constexpr int kLocalThreads = 2;
constexpr std::uint64_t kDiskBudget = 256ull << 20;
constexpr double kUploadBudgetMs = 6.0;
constexpr std::size_t kGpuBudget[kMeshLayers] = {60u << 20, 40u << 20, 60u << 20, 40u << 20, 8u << 20, 4u << 20, 40u << 20, 12u << 20, 24u << 20, 2u << 20, 16u << 20, 12u << 20}; // base,roads,detail,buildings,points,geolines (OURS: 4 MB),droads (= roads),traffic (OURS),transit (OURS),numbers (OURS, almost empty),indoor (OURS),heights (OURS); shared artwork lives in text budget

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

std::mutex mutex;
std::condition_variable changed, released, statusChanged;
std::condition_variable surfaceRedrawn;
std::uint64_t surfaceGeneration = 0, redrawRequested = 0, redrawCompleted = 0; // guarded by mutex
// Purpose: central redraw completion gate for frame/retirement/error paths; caller holds mutex.
// Contract: monotonic tickets, explicit reason, no timeout. Verification: uploaded receipts and Actions pixels.
void completeSurfaceRedrawLocked(std::uint64_t ticket, const char* reason) {
    if (ticket <= redrawCompleted) return;
    redrawCompleted = ticket;
    diag::log("surface redraw complete ticket=%llu generation=%llu reason=%s", static_cast<unsigned long long>(ticket),
              static_cast<unsigned long long>(surfaceGeneration), reason);
    surfaceRedrawn.notify_all();
}
bool started = false;
bool renderRunning = false;   // the render thread exists (guarded by mutex)
// Status (guarded by mutex).
std::string stage = "starting", loadLine, tileLine, decodeLine, gpuLine, frameLine, errorLine;
std::string publishedStatus = "iOS Maps Core — starting";
// Render-thread inputs (guarded by mutex).
ANativeWindow* pendingWindow = nullptr;
ANativeWindow* currentWindow = nullptr;
bool resized = false, goneRequested = false, goneDone = false;
bool dirty = false;   // camera moved or new tile geometry arrived: the render thread draws a frame
std::atomic<bool> placeIcons{true};std::atomic<std::uint64_t> pinnedVersion{0}; // map icons shown; counts changes of pinnedHide
std::atomic<bool> buildingLines{false}; // "Building lines": outlines around flat buildings
std::atomic<bool> markingsVisible{true}; // UI changes visibility only; immutable source data remains resident
// 3D switch (owner 2026-12-18 "u never fixed the 3d buildin always on prob"): raised buildings, landmark models and
// Flyover only while it is on - a two-finger tilt with it off stays flat (REA app rule: Flyover = Satellite + 3D on).
std::atomic<bool> buildings3d{false};
std::atomic<bool> navLook{false};   // a trip is on (setNavLook)
std::atomic<bool> navColours{true}; // "Navigation Colors" (the owner's flag, 2026-12-24): off = a trip changes nothing on the map, neither colours nor buildings
float density = 1.f;  // screen pixels per point (AConfiguration dpi / 160), set in start()
Camera camera((START_X + 0.5) / (1 << START_Z), (START_Y + 0.5) / (1 << START_Z), START_ZOOM);   // own mutex

// Tile store (guarded by mutex). Build-once change 2026-12-10 (user: "build the tile once and store it somewhere in a way that
// it never has to be built again"): a tile is downloaded once, built once into a compact mesh (mesh.hpp) and written to the
// disk cache; every later need (revisit, zoom back, new surface, GPU eviction) loads the built file - no download, no decode,
// no build. A new style zoom only restyles (a small batch list), never rebuilds or re-uploads geometry. Raw bytes are kept
// only between download and build (or when the disk write failed). Each tile has at most ONE geometry/style job at a time,
// through result consumption; optional text has an independent metadata-owner claim, never a second geometry build.
using Raw = std::shared_ptr<const std::vector<std::uint8_t>>;
using TileId = VkRenderer::TileId;
std::shared_ptr<const apple::Manifest> service;          // current manifest (tilesets + auth); replaced on refresh
std::shared_ptr<const style::Sheet> sheet;               // parsed stylesheet
std::uint64_t serviceRevision = 1;   // content identity, not credentials or camera zoom
std::uint64_t newestStreet = 0;                          // newest street version the map update file named (mapUpdate)
// Offline areas (navcam/src/offline.rs, Profile > Offline Maps): the map pieces the user keeps on the phone. offlineDir is set before start().
extern "C" { struct OfflineBytes { std::uint8_t* data; std::size_t size; };
std::size_t offline_open(const char* dir, std::size_t size); OfflineBytes offline_tile(std::uint32_t style, std::uint32_t z, std::uint32_t x, std::uint32_t y);
void offline_free(OfflineBytes b); std::size_t offline_count(); }
std::string offlineDir;
std::atomic<bool> noNetwork{false};   // the last request found no network: ask the kept areas first, until a request succeeds or Android reports a network
std::atomic<bool> offlineFirst{false};   // Only Use Offline Maps: what is on the phone is not asked from Apple; the rest still loads
std::atomic<std::uint64_t> offlineTiles{0};
bool savedManifestUsed = false;       // started from the kept version list: ask for a new one when the network is back (guarded by mutex)
bool offlineGaveUp = false;           // tiles that are not on the phone were given up without a network: asked again when it is back (guarded by mutex)
bool manifestRefreshWanted = false;                      // a tile was refused kTileRefusalsBeforeNewManifest times in a row
enum class Work : std::uint8_t { None, Load, Fetch, Build, Restyle, Text };
const char* workName(Work w) {
    switch (w) { case Work::Load: return "disk"; case Work::Fetch: return "fetch"; case Work::Build: return "net";
                 case Work::Restyle: return "restyle"; case Work::Text: return "text"; default: return "none"; }
}
struct Entry {
    Work work = Work::None;          // geometry/style job: queued, running, or result waiting for the render thread
    bool failed = false;             // failed for this manifest (cleared when a new manifest arrives)
    bool diskMiss = false;           // no usable built file: the next need downloads it
    Raw raw;                         // downloaded, not built yet (or the disk write failed)
    std::uint64_t lastWanted = 0;    // render frame number that last needed it
    std::size_t rank = 0;            // position in that frame's centre-first list (job priority)
    bool waiting = false;            // wanted while not on screen, since wantedSince (time-to-shown log)
    Clock::time_point wantedSince{};
    std::uint32_t builds = 0;        // geometry builds of this tile in this process (should never exceed 1)
    Clock::time_point dueAt{};       // traffic: when its live speeds are old, or when to try again after a failure (transit: only that)
    std::set<TileKey> ground;        // transit only: the street tiles whose ground height its lines already follow
    std::uint64_t line = 0;          // transit only: the line highlighted in it (transitLine); kNoLine = its last job was dropped
};
std::map<TileId, Entry> store;
// Purpose: capture immutable visited font variants on the render thread, never read a mutable text slot on a worker.
// Invocation: text admission below; Contract: one owner claim serializes extensions; other jobs leave text empty.
// Verification: syntax/caller audit and existing upload-before-text trace gate.
struct Job { TileId id; Work work; int zoom; std::shared_ptr<const MeshStyle> style; std::shared_ptr<const LabelData> text{}; };
std::vector<Job> netJobs, localJobs;   // downloads / disk loads + builds + restyles
// Purpose: isolate optional lettering from required geometry using the existing two local workers.
// Invocation: render-thread admission for resident sources; one local worker owns each role.
// Contract: one text claim per live metadata owner, independent of Entry.work; immutable results
// return through the same mutex/dirty wake pattern. Stale jobs release no geometry/cache state.
// Verification: real upload-before-text traces, queue staleness review and Android lifecycle tour.
std::vector<Job> textJobs;
std::set<const MeshStyle*> textPending;
struct TextResult { TileId id; std::shared_ptr<const MeshStyle> owner; std::shared_ptr<const LabelData> data; std::string error; };
std::vector<TextResult> readyText;
struct Built {
    TileId id; Work work;
    std::shared_ptr<TileMesh> mesh;            // null for a restyle
    std::shared_ptr<const MeshStyle> style;
    int zoom; std::vector<DrawBatch> batches;
    bool diskSaved;                            // build only: the built file is on disk, raw bytes can go
};
std::vector<Built> built;          // results waiting for the render thread
void groundWorker();               // globe ground worker (item 5), defined after globeDataTiles; started by load()
void landmarkWorker();             // 3D landmark model worker (item 13), defined after groundWorker; started by load()
void satelliteWorker();            // satellite imagery worker, defined after landmarkWorker; started by load()
void trafficWorker();              // live traffic (layer 7), defined before load(); started by load(), idle until the Traffic switch is on
constexpr std::uint8_t kTrafficLayer = 7;
constexpr auto kTrafficLife = std::chrono::seconds(120);   // Apple: lifetime of the style-12 tileset in the manifest
constexpr auto kTrafficRetry = std::chrono::seconds(15);   // OURS: pause after a failed traffic tile
std::atomic<bool> trafficOn{false};
std::vector<Job> trafficJobs;                              // under mutex, like netJobs
void transitWorker();              // train and bus lines (layer 8), defined after trafficWorker; started by load(), idle until Map Modes > Transit
constexpr std::uint8_t kTransitLayer = 8;
std::atomic<bool> transitOn{false};
std::atomic<std::uint64_t> transitLine{0};                 // the highlighted line, 0 = none (selectTransitLine)
constexpr std::uint64_t kNoLine = ~std::uint64_t{0};
std::vector<std::shared_ptr<const MeshStyle>> transitShown;   // under mutex: the transit tiles on screen, for taps on lines
int transitShownZoom = 0;                                  // under mutex: their style zoom
// Style key of a tile's batches in the renderer: the style zoom + kLookKeys x look (mesh.hpp kLook...). The looks stay in the
// renderer's small per-tile list, so a switch restyles tiles and never rebuilds them.
constexpr int kLookKeys = VkRenderer::kLookKeys;
bool hikingOn();
int currentLook() { return transitOn.load() ? kLookTransit : navLook.load() && navColours.load() ? kLookNav : hikingOn() ? kLookHiking : kLookBrowse; }
int lookKey(int zoom) { return zoom + kLookKeys * currentLook(); }
void numbersWorker();              // house numbers (layer 9), defined after transitWorker; started by load(), idle until zoomed in
constexpr std::uint8_t kNumberLayer = 9;
constexpr auto kNumberRetry = std::chrono::seconds(60);    // OURS: pause after a failed tile of house numbers
std::vector<Job> numberJobs;                               // under mutex, like netJobs
// Apple shows its number style from label zoom 16. Not on a trip and not on the transit map: there they would only be in the way (OURS).
bool numbersOn(const CameraState& cam) { return labelZoom(cam.zoom + cam.zoomShift) >= 16 && !navLook.load() && !transitOn.load(); }
// Indoor maps (layer 10, indoor.hpp). indoorShown is set once per frame (updateIndoor); the rest is under mutex.
constexpr std::uint8_t kIndoorLayer = 10;
std::atomic<bool> indoorWanted{true}, indoorShown{false};   // the switch in Preferences > Map / floor plans in this view
// Height lines of the hiking map (layer 11, hiking.hpp). heightsShown is set once per frame like indoorShown.
constexpr std::uint8_t kHeightLayer = 11;
std::atomic<bool> hikingWanted{false}, hikingFeet{false}, heightsShown{false};
// Like the iPhone (Maps.app sub_100880128): the open place lies in one of Apple's hiking areas, so the hiking map shows until it is closed. The number
// counts the places asked about; an answer for an older one is dropped.
std::atomic<bool> hikingPlace{false};
std::atomic<std::uint64_t> hikingPlaceTurn{0};
constexpr bool keepsAppleTile(std::uint8_t layer) { return layer == kIndoorLayer || layer == kHeightLayer; }   // on disk; built again in a few ms
ShownFloors floorChoice;                                    // the floors chosen with the button; kept until the app ends, like on the iPhone
indoor::Button indoorButton;                                // of the last frame, for indoorFloors()
struct TransitJob { Job job; std::vector<transit::Ground> ground; std::uint64_t line; };
std::vector<TransitJob> transitJobs;                       // under mutex
Clock::time_point trafficDue = Clock::time_point::max();   // under mutex: the next visible traffic tile that needs new speeds
std::string cacheDir;              // <app cache>/tiles; empty = disk cache off. Set in start() before any worker exists.
// Per-second pipeline counters (guarded by mutex; the render thread logs and resets them).
struct Counters {
    unsigned long long fetchStarted = 0, fetchShared = 0, fetched = 0, fetchBytes = 0, fetchFailed = 0;
    unsigned long long diskHits = 0, diskMisses = 0, diskBad = 0, diskWrites = 0, diskWriteBytes = 0, diskWriteFails = 0;
    unsigned long long builds = 0, duplicateBuilds = 0, loads = 0, restyles = 0, staleDropped = 0;
    double fetchMsMax = 0, buildMsMax = 0, loadMsMax = 0, restyleMsMax = 0;
} counters;
unsigned long long diskWritesTotal = 0;   // guarded by mutex; trims the disk cache every 64 writes
std::atomic<bool> touching{false};        // a finger is on the map (frame-gap measurement)
// The moves of the fingers between two pictures (navcam touch_path.rs). touchMutex also keeps the camera's touches in order.
extern "C" {
void* touch_path_new();
void touch_path_add(void* path, std::int64_t at, int n, const int* ids, const float* xs, const float* ys);
int touch_path_at(void* path, std::int64_t now, int* ids, float* xs, float* ys, std::int64_t* at);
int touch_path_end(void* path, int* ids, float* xs, float* ys, std::int64_t* at);
bool touch_path_moving(const void* path);
}
std::mutex touchMutex;
void* const touchPath = touch_path_new();
std::int64_t steadyNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
// Render thread, right before the camera is read: moves the map to where the fingers are now. Returns when that was, 0 = no new move.
std::int64_t followFingers(bool& more) {
    std::lock_guard<std::mutex> l(touchMutex);
    int ids[10]; float xs[10], ys[10]; std::int64_t at = 0;
    const int n = touch_path_at(touchPath, steadyNs(), ids, xs, ys, &at);
    if (n) camera.touch(2, n, ids, xs, ys, at * 1e-9);
    more = touch_path_moving(touchPath);
    return n ? at : 0;
}
// Map API (core.hpp project/unproject/mapCamera): the camera of the last presented frame, guarded by `mutex`.
// streets/lift: the street tiles' ground heights and how far the picture raised them (terrainG; 0 = flat), so that the map API finds what lies
// under a finger on raised ground (height audit: tap-hit-test, iOS MapDataAccess::heightAtCoordinate).
// relief: the mountains of the satellite view instead (sat_heights.hpp), lift = 1 then.
struct PresentedView { CameraState cam; bool globe = false; std::uint64_t id = 0; std::vector<transit::Ground> streets; float lift = 0; double zero = 0; std::shared_ptr<const SatRelief> relief; };
PresentedView presentedView;
// App pins / route lines (core.hpp markPin/markLine/markImage; drawn by VkMarks, marks_gpu.hpp), guarded by `mutex`.
// Kotlin pushes only changes; the render thread copies them when markVersion moved and projects them with each frame's
// camera, so they sit on the same pixels as the map in the same frame.
struct MarkPinState {
    int image = 0;
    double lat = 0, lon = 0;
    float u = 0.5f, v = 1.f, alpha = 1.f, rot = 0, z = 0;
    bool ground = false;
    int hiddenImage = 0;
    float hiddenAlpha = 1;
    float scale = 1, shiftY = 0;   // size around the anchor; the anchor moved down the screen, pixels (the selected pin's animation)
};
// heights: metres per point from routeHeights (item 22, empty = flat line); heightsLogged = last logged match state.
struct MarkLineState { std::vector<double> latLon; float width = 0; std::uint32_t argb = 0; float z = 0; std::uint32_t hidden = 0;
                       std::vector<float> heights; int heightsLogged = -1; RouteTraffic traffic; };
float markMinZoom = 15, markLiftPx = 0;
std::vector<GlassPiece> glassPieces; float glassSaturation = 1;   // under mutex: what setGlass last asked for
LocationPuck puck;                                       // under mutex: the location dot (setUserLocation / setUserHeading / hideUser)
std::atomic<int> maxPictures{0};   // pictures a second at most, 0 = as many as the display shows (MapSurface: battery saver)
Clock::time_point glideDue = Clock::time_point::max();   // under mutex: when a slow camera move has shifted the picture (Camera::restS)
Clock::time_point puckDue = Clock::time_point::max();    // under mutex: when its picture changes by itself (pulse, glide, fades)
double steadyS() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
struct MarkImageState { int w = 0, h = 0; std::shared_ptr<const std::vector<std::uint8_t>> rgba; };
std::map<std::int64_t, MarkPinState> markPins;
std::map<std::int64_t, MarkLineState> markLines;
std::map<std::int64_t, RouteArrows> markArrowsOf;   // by the line they lie on
// Route heights (owner 2026-12-21 "Blu rout lins don't follo roa exact ... Caused by heig", item 22): metres by exact lat/lon
// for the last kRouteHeightRoutes Apple routes (the directions polyline doubles, which Kotlin hands back unchanged through
// markLine), so a route line rises onto the raised roads like iOS RouteLineLogic (route point altitude). Guarded by `mutex`.
constexpr std::size_t kRouteHeightRoutes = 8;
std::map<std::pair<double, double>, std::pair<float, int>> routeHeightAt;   // point -> (metres, uses by kept routes)
std::deque<std::vector<std::pair<double, double>>> routeHeightRoutes;
std::map<int, MarkImageState> markImages;
std::vector<int> markImageChanges;   // ids set or released since the renderer took them (released = absent from markImages)
std::uint64_t markVersion = 0;
std::vector<LabelTap> labelTaps, dotTaps;   // under mutex: what answers a tap (placeAt); written by the render thread
struct PinnedWish { std::uint64_t id = 0; std::string name; double lat = 0, lon = 0; bool found = false, told = false; } pinnedWish;   // under mutex, see findPinned
HiddenPlace pinnedHide;   // under mutex: the place under the selected pin, its own icon and name hide
// Which label on the map is the place under the selected pin: the one with its id, else the nearest one of the same name within 60 m.
// A label that is already hidden is not among labelTaps, so no hit keeps what is set. mutex held; true = another label hides from now on.
bool findPinned() {
    if (!pinnedWish.id && pinnedWish.name.empty()) return false;
    std::uint64_t hit = 0; double best = 60;
    if (!pinnedWish.told) {   // once per pin: what the map itself has within 60 m
        std::string near; int n = 0;
        for (const auto& t : labelTaps) if (std::hypot(t.lat - pinnedWish.lat, (t.lon - pinnedWish.lon) * std::cos(pinnedWish.lat * 3.14159265358979 / 180)) * 111320 < 60 && n++ < 5)
            near += " | " + bareName(t.name) + " " + std::to_string(t.place);
        if (n) { pinnedWish.told = true; diag::log("pinned place: %s %llu, on the map there:%s", pinnedWish.name.c_str(), static_cast<unsigned long long>(pinnedWish.id), near.c_str()); }
    }
    for (const auto& t : labelTaps) {
        if (!t.place) continue;
        if (t.place == pinnedWish.id) { hit = t.place; break; }
        const std::string name = bareName(t.name);
        if (pinnedWish.found || pinnedWish.name.empty() || name != pinnedWish.name) continue;   // found: a second shop of the same chain stays
        const double north = (t.lat - pinnedWish.lat) * 111320, east = (t.lon - pinnedWish.lon) * 111320 * std::cos(pinnedWish.lat * 3.14159265358979 / 180);
        if (const double away = std::hypot(north, east); away < best) { best = away; hit = t.place; }
    }
    if (!hit) return false;
    pinnedWish.found = true;
    if (pinnedHide.id == hit) return false;
    pinnedHide.id = hit; ++pinnedVersion;
    diag::log("pinned place: the map has it under %s id, %.0f m away", hit == pinnedWish.id ? "the same" : "another", hit == pinnedWish.id ? 0. : best);
    return true;
}
struct ShownIncident { TrafficIncident what; float reach; };
std::vector<ShownIncident> incidentTaps;   // under mutex: the traffic icons on screen (incidentAt)
void worldFromLatLon(double lat, double lon, double& wx, double& wy);   // defined with project() below
void latLonFromWorld(double wx, double wy, double& lat, double& lon);
double raisedAt(const PresentedView& v, double lat, double lon);
std::uint64_t markImageLogs = 0;
// Defined with project() below: one lat/lon -> map-surface pixels for a given camera (NaN when not visible).
void projectWith(const CameraState& c, bool globeOn, const globe::View& view, double lat, double lon, float& x, float& y, double metres = 0);
// Both building passes and line taps use the same clipping. Flat projection already keeps offscreen points.
std::vector<float> projectLineWith(const CameraState& c, bool globeOn, const globe::View& view,
                                   const double* ll, std::size_t count, float margin) {
    if (globeOn) return globe::projectLineDegrees(view, ll, count, margin);
    std::vector<float> xy(2 * count);
    for (std::size_t i = 0; i < count; ++i)
        projectWith(c, false, view, ll[2*i], ll[2*i+1], xy[2*i], xy[2*i+1]);
    return xy;
}
std::uint64_t renderFrame = 0;     // render-thread frame counter (store bookkeeping)
Clock::time_point startClock = Clock::now();   // set again in start(); "tile frame ms since start" (charter rule 5)
// OURS (no iOS source for the count): after this many refusals in a row (401/403/429/5xx) the tile request stops reusing
// the same token and the load fetches a fresh manifest, so a revoked token or version cannot keep the map retrying forever.
constexpr int kTileRefusalsBeforeNewManifest = 4;
std::uint64_t networkEpoch = 0;   // bumped by networkChanged(); wakes getWithRetry's back-off (guarded by mutex)
bool resumed = false;             // MainActivity between onResume and onPause; requests only start while true (guarded by mutex)
int trimRequest = 0;              // highest Android onTrimMemory level not yet handled by the render thread (guarded by mutex)
std::uint64_t traceSeq = 0;       // orders lifecycle changes and request admissions in the log (guarded by mutex)

// Purpose: publish the small status overlay only when its source changes, without a UI timer or JNI callback.
// Invocation: stage/error/source events and bounded render summaries; caller holds mutex.
// Contract: one latest snapshot, no queue; the process-owned Kotlin waiter sleeps on statusChanged and reads only while
// resumed. Tile/CPU detail is coalesced by the render summary, never formatted or sent to Compose every frame.
// Verification: Actions startup/recovery/tour exercise foreground, pause and retained-state delivery.
void publishStatusLocked() {
    std::string s = "iOS Maps Core — " + stage;
    for (const auto* line : {&loadLine, &tileLine, &decodeLine, &gpuLine, &frameLine, &errorLine})
        if (!line->empty()) s += "\n" + *line;
    if (s == publishedStatus) return;
    publishedStatus = std::move(s);
    statusChanged.notify_one();
}
void setStage(const std::string& s) { std::lock_guard<std::mutex> l(mutex); stage = s; publishStatusLocked(); }
void fail(const std::string& what) {
    diag::log("ERROR %s", what.c_str());
    std::lock_guard<std::mutex> l(mutex);
    errorLine = what; stage = "failed";
    completeSurfaceRedrawLocked(redrawRequested, "error");
    publishStatusLocked();
}

// Keeps retrying transient failures until they succeed, so a network blip at start-up never leaves the map empty
// (CI run 48576626394: started before the emulator had DNS, gave up after 3 tries). Transient = a retryable transport
// failure (net::Response::retryable: DNS, connect, timeout, send/receive), 403 / 429 (CDN refusals seen from Apple's Fastly
// edge) and 5xx. Anything else (certificate, URL, other HTTP status) goes back to the caller and fails visibly.
// Back-off 1, 2, 4, 8, then 15 s; a default-network change reported by MainActivity (networkChanged, deduplicated there)
// ends the wait at once. Foreground only: a request is ADMITTED only while the activity is resumed (setResumed from
// MainActivity.onResume/onPause). Surface existence is not used for this: screen-off can pause the activity while its
// surface stays alive.
// Ends when the request succeeds or fails permanently; the process owns the thread. Every attempt is logged (start and
// result; at most one per 15 s after the first few, so the bounded log upload copes).
//
// admit — the single admission gate for every request of the load thread (first attempts included): waits until the
// activity is resumed and takes a sequence number under the same lock setResumed uses, so "lifecycle ... seq=N" and
// "attempt=N start seq=M" lines order exactly as the state changed, whatever order the log lines are written in.
// What is ordered is the admission, not the transfer: a pause that arrives just after a request was admitted does not stop
// it (the lock cannot be held across the download), so its transfer may begin a moment after the pause. Astra review F3.
// Logs "held (paused)" when a request had to wait. The CI recovery check relies on these lines.
std::uint64_t admit(const char* what, int attempt) {
    std::unique_lock<std::mutex> l(mutex);
    if (!resumed) {
        const std::uint64_t held = ++traceSeq;
        l.unlock();
        diag::log("%s attempt=%d held (paused) seq=%llu", what, attempt, static_cast<unsigned long long>(held));
        l.lock();
        changed.wait(l, [] { return resumed; });
    }
    return ++traceSeq;
}

// maxRefusals > 0: return the refused response after that many refusals in a row (the caller can renew credentials).
// iOS rule (GeoServices 24B156 _GEOVoltaireTileRequesterHandleStaleManifestForErrors 0x1915791b8): HTTP 410 = Apple retired this
// map version, so fetch the version list now (iOS otherwise asks every 12 h). OURS: once per set of loaded versions, so a tile
// that stays gone under the newest list cannot refresh in a loop. The tile itself fails until refreshService clears it.
void renewAfterGone(const char* what) {
    static std::string asked;   // guarded by mutex
    {
        std::lock_guard<std::mutex> l(mutex);
        if (!service) return;
        const std::string have = service->base.version + "/" + service->detail.version + "/" + service->satellite.version;
        if (asked == have) return;
        asked = have;
        manifestRefreshWanted = true;
    }
    diag::log("map update: %s answered 410, its version is retired; fetching the version list", what);
    changed.notify_all();
}

std::vector<std::uint8_t> readWholeFile(const std::string& path);
void writeWholeFile(const std::string& path, const std::vector<std::uint8_t>& bytes);
// The version list and the stylesheet are kept beside the offline areas, so the app also starts without internet. "" = not one of them.
std::string keptFile(const char* what) {
    if (offlineDir.empty() || (std::strcmp(what, "manifest") && std::strcmp(what, "stylesheet"))) return {};
    return offlineDir + "/" + what + ".kept";
}
// Without a network: the answer from what is kept on the phone. tileRequest (apple_tiles.cpp) puts the tile in its headers.
bool fromPhone(const net::Headers& headers, const char* what, net::Response& r) {
    if (const std::string file = keptFile(what); !file.empty()) {
        r.body = readWholeFile(file);
        if (r.body.empty()) return false;
        if (!std::strcmp(what, "manifest")) { std::lock_guard<std::mutex> l(mutex); savedManifestUsed = true; }
        diag::log("%s from the phone bytes=%zu", what, r.body.size());
    } else {
        std::uint32_t z = 99, x = 0, y = 0, style = 0;
        for (const auto& [name, value] : headers) {
            const auto number = [&](const std::string& s) { return static_cast<std::uint32_t>(std::strtoul(s.c_str(), nullptr, 10)); };
            if (name == "Maps-Tile-Z") z = number(value);
            else if (name == "Maps-Tile-X") x = number(value);
            else if (name == "Maps-Tile-Y") y = number(value);
            else if (name == "Maps-Tile-Style") { const auto at = value.find("style="); if (at != std::string::npos && value.find("&f=") == std::string::npos) style = number(value.substr(at + 6)); }
        }
        if (z > 30 || style == 0) return false;
        const OfflineBytes tile = offline_tile(style, z, x, y);
        if (!tile.data) return false;
        r.body.assign(tile.data, tile.data + tile.size);
        offline_free(tile);
        if (const auto n = ++offlineTiles; n == 1 || n % 100 == 0) diag::log("offline area: %llu tiles from the phone, last style %u %u/%u/%u", static_cast<unsigned long long>(n), style, z, x, y);
    }
    r.status = 200; r.error.clear();
    return true;
}

// The network is back (mutex held): a new version list if the kept one was used, and another try for the tiles given up meanwhile.
void networkBackLocked() {
    if (savedManifestUsed) { savedManifestUsed = false; manifestRefreshWanted = true; }
    if (offlineGaveUp) { offlineGaveUp = false; for (auto& [id, e] : store) e.failed = false; dirty = true; }
}

net::Response getWithRetry(const std::string& url, const net::Headers& headers, const char* what, int maxRefusals = 0,
                           const std::function<bool()>& cancel = {}) {
    net::Response r;
    if ((noNetwork.load() || (offlineFirst.load() && keptFile(what).empty())) && fromPhone(headers, what, r)) return r;
    int refusals = 0;
    for (int attempt = 1;; ++attempt) {
        if (cancel && cancel()) { r.cancelled = true; return r; }
        std::uint64_t epoch;
        { std::lock_guard<std::mutex> l(mutex); epoch = networkEpoch; }
        const std::uint64_t seq = admit(what, attempt);
        if (cancel && cancel()) { r.cancelled = true; return r; }
        const bool quiet = !std::strcmp(what, "route tile");   // thousands of them: only what goes wrong is logged
        if (!quiet) diag::log("%s attempt=%d start seq=%llu", what, attempt, static_cast<unsigned long long>(seq));
        r = net::get(url, headers, cancel);
        if (!quiet || (r.status != 200 && !r.cancelled)) diag::log("%s attempt=%d status=%ld bytes=%zu ms=%.0f %s", what, attempt, r.status, r.body.size(), r.seconds * 1000,
                  r.error.c_str());
        if (r.cancelled) return r;
        if (r.status != 0 && noNetwork.exchange(false)) {
            { std::lock_guard<std::mutex> l(mutex); networkBackLocked(); }
            changed.notify_all();
        }
        if (r.status == 200) { if (const std::string file = keptFile(what); !file.empty()) writeWholeFile(file, r.body); return r; }
        if (r.status == 0 && r.retryable) {
            noNetwork = true;
            if (fromPhone(headers, what, r)) return r;
            // Apple leaves some map kinds out of its offline areas (lanes, crosswalks). Waiting for those would keep all kFetchThreads busy and hold
            // back the tiles that are on the phone: one try, then again when the network is back. Only the tile workers ("tile ...") share threads.
            if (!std::strncmp(what, "tile ", 5) && offline_count() > 0) { std::lock_guard<std::mutex> l(mutex); offlineGaveUp = true; return r; }
        }
        if (r.status == 410) renewAfterGone(what);
        const bool refused = r.status == 401 || r.status == 403 || r.status == 429 || r.status >= 500;
        if (refused && maxRefusals > 0 && ++refusals >= maxRefusals) return r;
        if (!refused) refusals = 0;
        const bool transient = (r.status == 0 && r.retryable) || refused;
        if (!transient) return r;
        const int waitS = std::min(15, 1 << std::min(attempt - 1, 4));
        std::unique_lock<std::mutex> l(mutex);
        stage = std::string(what) + ": retry " + std::to_string(attempt) + " (" + r.error.substr(0, 60) + ")";
        publishStatusLocked();
        if (!cancel) changed.wait_for(l, std::chrono::seconds(waitS), [&] { return networkEpoch != epoch; });
        else {
            // Purpose: release obsolete retries while retaining the existing backoff for useful requests.
            // Contract: cancel reads the store under mutex, so invoke it only while unlocked; wait on events in bounded
            // 100 ms intervals until the original retry deadline. Cancellation is demand withdrawal, never tile failure.
            const auto deadline = Clock::now() + std::chrono::seconds(waitS);
            while (networkEpoch == epoch && Clock::now() < deadline) {
                l.unlock();
                const bool obsolete = cancel();
                l.lock();
                if (obsolete) { r.cancelled = true; return r; }
                changed.wait_until(l, std::min(deadline, Clock::now() + std::chrono::milliseconds(100)));
            }
        }
    }   // the next admit() holds the request while the activity is paused (foreground only)
}

bool refusedStatus(long status) { return status == 401 || status == 403 || status == 429 || status >= 500; }

const char* layerName(std::uint8_t layer) { return kMeshLayerNames[layer]; }
// Purpose: give every content layer the same request/cache/fallback ownership, without aliasing detail to roads.
// Invocation: workers, meshPath and render demand. Contract: layer IDs are the fixed MeshStyle kinds; optional detail
// has empty coverage when absent. Verification: Actions requests, per-layer disk reuse and detail tour counters.
const apple::Tileset& tilesetFor(const apple::Manifest& svc, std::uint8_t layer) {
    return layer == 0 ? svc.base : layer == 1 ? svc.roads : layer == 2 ? svc.detail : layer == 3 || layer == kNumberLayer ? svc.buildings :
           layer == 4 ? svc.pois : layer == kTrafficLayer ? svc.skeleton : layer == kTransitLayer ? svc.transit : layer == kIndoorLayer ? svc.indoor : layer == kHeightLayer ? svc.heights : svc.geolines;
}
std::string tileName(const TileId& id) {
    char t[64];
    std::snprintf(t, sizeof t, "%d/%u/%u %s", id.key.z, id.key.x, id.key.y, layerName(id.layer));
    return t;
}

// Purpose: isolate jobs/GPU entries when Apple changes content, without invalidating for a token renewal.
// Invocation: manifest publication under mutex. Contract: include all nonsecret request variants and the sheet digest;
// geometry matches style indices, so a sheet change creates a new generation too. Verification: identity field review;
// the assigned branch's CI compiles this publication owner alongside the decoder/mesh regression checks.
bool sameContent(const apple::Manifest& a, const apple::Manifest& b) {
    const auto same = [](const apple::Tileset& x, const apple::Tileset& y) {
        return x.style == y.style && x.version == y.version && x.endpoint == y.endpoint && x.query == y.query;
    };
    return same(a.base, b.base) && same(a.roads, b.roads) && same(a.detail, b.detail) && same(a.buildings,b.buildings) && same(a.pois,b.pois) && same(a.geolines,b.geolines) && same(a.skeleton,b.skeleton) && same(a.indoor,b.indoor) && same(a.satellite,b.satellite) && same(a.satellitePoles,b.satellitePoles) && same(a.satelliteNight,b.satelliteNight) && same(a.satelliteHeights,b.satelliteHeights) && a.stylesheetSha1 == b.stylesheetSha1;
}

// Fetches the manifest (and the stylesheet when its digest changed) and publishes them; load thread only.
// Returns false after fail() when the service cannot be used.
bool refreshService(std::array<std::uint8_t, SHA_DIGEST_LENGTH>& sheetDigest) {
    setStage("manifest");
    const auto m = getWithRetry(MANIFEST_URL, {}, "manifest");
    if (m.status != 200) { fail("manifest HTTP " + std::to_string(m.status) + " " + m.error); return false; }
    auto manifest = std::make_shared<apple::Manifest>(apple::readManifest(m.body.data(), m.body.size()));
    diag::log("manifest parsed style=%d version=%s zooms=%d coverage=%zu tokenBytes=%zu roads version=%s coverage=%zu stylesheet=%s",
              manifest->base.style, manifest->base.version.c_str(), __builtin_popcount(manifest->base.zooms),
              manifest->base.coverage.size(), manifest->tokenBytes, manifest->roads.version.c_str(), manifest->roads.coverage.size(),
              manifest->stylesheetName.c_str());
    diag::log("manifest detail style=%d version=%s coverage=%zu", manifest->detail.style,
              manifest->detail.version.c_str(), manifest->detail.coverage.size());
    diag::log("manifest satellite photos=%s poles=%s lights=%s heights=%s (zooms %x)", manifest->satellite.version.c_str(), manifest->satellitePoles.version.c_str(),
              manifest->satelliteNight.version.c_str(), manifest->satelliteHeights.version.c_str(), manifest->satelliteHeights.zooms);
    {
        std::lock_guard<std::mutex> l(mutex);
        loadLine = "manifest " + std::to_string(m.body.size()) + " B in " + std::to_string(static_cast<int>(m.seconds * 1000)) + " ms";
    }
    // Purpose: keep the stylesheet paired with the current manifest, including credential-refresh rounds.
    // Contract: reuse only an identical manifest digest; unsigned GET and verify decoded body before replacement.
    std::shared_ptr<const style::Sheet> current;
    { std::lock_guard<std::mutex> l(mutex); current = sheet; }
    if (!current || sheetDigest != manifest->stylesheetSha1) {
        setStage("stylesheet");
        const auto st = getWithRetry(manifest->stylesheetUrl, {}, "stylesheet");
        if (st.status != 200) { fail("stylesheet HTTP " + std::to_string(st.status) + " " + st.error); return false; }
        std::uint8_t digest[SHA_DIGEST_LENGTH];
        SHA1(st.body.data(), st.body.size(), digest);
        if (std::memcmp(digest, manifest->stylesheetSha1.data(), sizeof digest) != 0) {
            fail("stylesheet " + manifest->stylesheetName + " does not match the manifest SHA-1");
            return false;
        }
        const auto p0 = Clock::now();
        std::shared_ptr<const style::Sheet> parsed = style::Sheet::parse(st.body.data(), st.body.size());
        sheetDigest = manifest->stylesheetSha1;
        diag::log("stylesheet %s bytes=%zu sha1=ok styles=%zu nodes=%zu chains=%zu parse ms=%.1f (%s)",
                  manifest->stylesheetName.c_str(), st.body.size(), parsed->styleCount(), parsed->nodeCount(),
                  parsed->chainCount(), msSince(p0), parsed->checkSummary().c_str());
        current = std::move(parsed);
    }
    {
        std::lock_guard<std::mutex> l(mutex);
        if (service && !sameContent(*service, *manifest)) ++serviceRevision;
        sheet = std::move(current);   // sheet and manifest are one publication; workers cannot capture a mismatched pair
        service = std::move(manifest);
        manifestRefreshWanted = false;
        // Tiles refused under the old token get another try with the new one; a new manifest version means new file names.
        for (auto& [id, e] : store) { e.failed = false; e.diskMiss = false; }
        stage = "drawing";
        dirty = true;
        publishStatusLocked();
    }
    changed.notify_all();
    return true;
}

// Item 16: 1 when the tile lies in style-61 DaVinci coverage (bit1), else 0; blocks the calling worker until known.
std::uint32_t detailGround(const apple::Manifest& svc, const TileKey& key);
int detailCoverageBit(const apple::Manifest& svc, const TileKey& cell);
// ---- disk cache of built tiles -------------------------------------------------------------------------------------
std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}
// Built-tile file of this tile for the current manifest version + stylesheet (a new version or sheet = new name; old files
// are deleted by dropReplacedFiles). Empty when the disk cache is off. `cityGround` = detailGround of the tile (layer 2 only).
std::string builtPath(const TileId& id, const apple::Manifest& svc, bool cityGround) {
    if (cacheDir.empty() || id.layer == kTrafficLayer || id.layer == kTransitLayer) return {};   // live speeds and transit lines are never saved
    const apple::Tileset& set = tilesetFor(svc, id.layer);
    std::string key = set.endpoint + ":" + set.query + ":" + set.version + ":" + std::to_string(set.style) + ":";
    for (const auto b : svc.stylesheetSha1) { char t[3]; std::snprintf(t, sizeof t, "%02x", b); key += t; }
    key += ":IMC2";
    // Base-lines-v1 distinguishes the earlier area-only producer; labels-v2-chains retains stitched source names.
    // Detail keeps its existing cache identity; obsolete producers age out by the existing cache policy.
    if (id.layer == 0) key += ":base-lines-v1";
    // Source labels are required metadata, so old geometry-only artifacts cannot satisfy these producers.
    // Invocation: both base/road disk identities; detail caches and immutable GPU geometry format stay unchanged.
    if (id.layer < 2) key += id.layer == 1 ? ":labels-v5-one-way" : ":labels-v3-shields";
    if (id.layer == 2) key += ":flat-detail-v2";
    if (id.layer == 2 && cityGround) key += ":gm1";   // item 16: DaVinci-area detail matched with GroundMode 1
    // v4 (2026-12-14): zero-height real buildings are kept (buildingSliver), so cached v3 tiles that dropped them rebuild.
    if (id.layer == 3) key += ":buildings-v6-own-colours";   // v6 (2026-12-25): own colour and material slot per corner; v5: LDMK extension (ch147 landmarks)
    if (id.layer == 4) key += ":poi-points-v1";
    if (id.layer == 5) key += ":geolines-v1";
    if (id.layer == kNumberLayer) key += ":numbers-v1";
    if (keepsAppleTile(id.layer)) key += ":indoor-tile-v1";   // Apple's tile as it came
    if (id.layer == 6) key += ":droads-v3";   // style-66 roads + heights + distance along the line (v2) + labels (kind 6), signs joined (v3)
    char name[128];
    std::snprintf(name, sizeof name, "/%s-%d-%u-%u-%016llx.imc", layerName(id.layer), id.key.z, id.key.x, id.key.y,
                  static_cast<unsigned long long>(fnv1a(key)));
    return cacheDir + name;
}
std::string meshPath(const TileId& id, const apple::Manifest& svc) {
    return builtPath(id, svc, id.layer == 2 && !cacheDir.empty() && detailGround(svc, id.key) != 0);
}
// Owner 2026-12-25: saved tiles of a replaced map version are deleted, not kept until the disk budget is full. Nothing can open
// them any more (the version is in every name). Load thread, once the workers run and after every new version list.
void dropReplacedFiles() {
    if (cacheDir.empty()) return;
    std::shared_ptr<const apple::Manifest> svc;
    {
        std::lock_guard<std::mutex> l(mutex);
        svc = service;
        // A lagging Apple server can answer with an older list than the update file names: do not delete the newer tiles for it.
        if (!svc || std::strtoull(svc->base.version.c_str(), nullptr, 10) < newestStreet) return;
    }
    const std::map<std::string, std::string> versions{
        {"sat", svc->satellite.version}, {"satp", svc->satellitePoles.version}, {"satn", svc->satelliteNight.version}, {"sath", svc->satelliteHeights.version}, {"ground", svc->detail.version}, {"pole", svc->poles.version},
        {"dvmt", svc->materials.version}, {"lmodel", svc->models.version}, {"dvem", svc->detailCoverage.version}};
    const auto isCurrentBuilt = [&](const std::string& layer, int z, std::uint32_t x, std::uint32_t y, const std::string& name) {
        for (std::uint8_t i = 0; i < kMeshLayers; ++i) {
            if (layer != layerName(i)) continue;
            TileId id{};
            id.layer = i;
            id.key = {z, x, y};
            const std::string path = cacheDir + "/" + name;
            return path == builtPath(id, *svc, false) || (i == 2 && path == builtPath(id, *svc, true));
        }
        return true;   // a layer this build does not know: leave it to the disk budget
    };
    DIR* dir = opendir(cacheDir.c_str());
    if (!dir) return;
    const auto t0 = Clock::now();
    std::vector<std::string> old;
    std::size_t kept = 0;
    while (const dirent* e = readdir(dir)) {
        if (saved::replaced(e->d_name, versions, isCurrentBuilt)) old.push_back(cacheDir + "/" + e->d_name);
        else ++kept;
    }
    closedir(dir);
    std::uint64_t freed = 0;
    std::size_t removed = 0;
    for (const auto& path : old) {
        struct stat st;
        const bool sized = stat(path.c_str(), &st) == 0;
        if (std::remove(path.c_str()) == 0) { ++removed; if (sized) freed += static_cast<std::uint64_t>(st.st_size); }
    }
    diag::log("map update: deleted %zu saved files of replaced versions, %.1f MB; kept %zu (%.0f ms)", removed, freed / 1048576.0, kept, msSince(t0));
}
// Keeps the built-tile files under kDiskBudget: deletes the least recently used (mtime; every read touches its file) down
// to 90 % of the budget, and left-over .tmp files older than a minute. Local worker / load thread only.
void trimDisk() {
    if (cacheDir.empty()) return;
    DIR* dir = opendir(cacheDir.c_str());
    if (!dir) { diag::log("disk cache: cannot open %s: %s", cacheDir.c_str(), std::strerror(errno)); return; }
    struct File { std::string path; std::time_t mtime; std::uint64_t size; };
    std::vector<File> files;
    std::uint64_t total = 0;
    const std::time_t now = std::time(nullptr);
    while (const dirent* e = readdir(dir)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        const std::string p = cacheDir + "/" + n;
        struct stat st;
        if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".tmp") == 0) {
            if (st.st_mtime < now - 60) std::remove(p.c_str());
            continue;
        }
        files.push_back({p, st.st_mtime, static_cast<std::uint64_t>(st.st_size)});
        total += static_cast<std::uint64_t>(st.st_size);
    }
    closedir(dir);
    std::size_t removed = 0;
    std::uint64_t freed = 0;
    if (total > kDiskBudget) {
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.mtime < b.mtime; });
        for (const auto& f : files) {
            if (total <= kDiskBudget / 10 * 9) break;
            if (std::remove(f.path.c_str()) == 0) { total -= f.size; freed += f.size; ++removed; }
        }
    }
    diag::log("disk cache files=%zu MB=%.1f removed=%zu freed MB=%.1f budget MB=%llu", files.size() - removed,
              total / 1048576.0, removed, freed / 1048576.0, static_cast<unsigned long long>(kDiskBudget >> 20));
}

// Decodes one downloaded tile and builds its mesh ONCE (local worker), styled for `zoom`. Logs decode + style evidence with
// the tile name on every line (several workers log at the same time; core_style_check.py groups by that name), then the
// "tile scene" line with the compact sizes.
std::shared_ptr<TileMesh> buildMesh(const TileId& id, const std::vector<std::uint8_t>& raw,
                                    const std::shared_ptr<const style::Sheet>& styles, int zoom, StyledTile& styled, double& ms,
                                    std::uint32_t ground = 0) {
    const std::string name = tileName(id);
    const auto d0 = Clock::now();
    if(id.layer==4){
        // Source13 can contain only points; do not route absent line/polygon pools through road statistics.
        // Invocation: one local build; contract: preserve anchors/attrs/captions, all artwork stays shared.
        // Verification: Actions source13 fixture/cache and submitted colored POIs in tour images.
        const auto tile=decodeVectorTile(raw.data(),raw.size(),static_cast<unsigned>(id.key.z));
        auto mesh=std::make_shared<TileMesh>(buildPointMesh(tile,styles));styled=styleMesh(*mesh->style,zoom);ms=msSince(d0);
        diag::log("poi source [%s] points=%zu labels=%zu retained=%zu raw bytes=%zu ms=%.2f",name.c_str(),tile.points.shapes.size(),
            tile.placeLabels.size(),mesh->style->labels.size(),raw.size(),ms);return mesh;
    }
    if(id.layer==3){
        // Existing Apple decoder -> direct compact rings, no Java/expanded3D intermediate or zoom rebuild.
        // Invocation: independently scheduled style73 worker; absence of142 is valid empty content. Actions real fixture.
        const auto chapter=readTileChapter(raw.data(),raw.size(),142);
        const auto topology=chapter.empty()?iosmaps::BuildingTopology{}:iosmaps::building_topology(chapter.data(),chapter.size());
        auto mesh=std::make_shared<TileMesh>(buildFootprintMesh(topology,styles));styled=styleMesh(*mesh->style,zoom);ms=msSince(d0);
        // Item 13: chapter-147 landmarks of this building tile (absent chapter = none; a decode error keeps the buildings).
        const auto ch147=readTileChapter(raw.data(),raw.size(),147);
        try{if(!ch147.empty())mesh->landmarks=landmark::readLandmarks(ch147.data(),ch147.size());}
        catch(const std::exception& e){diag::log("ERROR landmarks [%s]: %s",name.c_str(),e.what());}
        diag::log("footprints [%s] parts=%zu rings=%u vertices=%zu indices=%zu landmarks=%zu gpu bytes=%zu ms=%.2f",name.c_str(),mesh->style->features.size()/2,mesh->rings,mesh->vertices.size(),mesh->indices.size(),mesh->landmarks.size(),mesh->gpuBytes(),ms);
        return mesh;
    }
    if (id.layer == kIndoorLayer) {
        auto mesh = std::make_shared<TileMesh>(indoor::build(raw, id.key, styles));
        styled = styleMesh(*mesh->style, zoom); ms = msSince(d0);
        // Most tiles have no indoor map at all: one line for those that do. unmatched = shapes Apple's stylesheet has no look for.
        if (raw.size() > 64) diag::log("indoor [%s] raw bytes=%zu floors=%zu parts=%u unmatched=%u draws=%zu names=%zu gpu bytes=%zu ms=%.1f", name.c_str(), raw.size(), mesh->style->floors.size(),
                                       mesh->featuresIn, mesh->unmatched, styled.batches.size(), mesh->style->labels.size(), mesh->gpuBytes(), ms);
        return mesh;
    }
    if (id.layer == kHeightLayer) {
        auto mesh = std::make_shared<TileMesh>(hiking::build(raw, styles, id.key.z, hikingFeet.load()));
        styled = styleMesh(*mesh->style, zoom); ms = msSince(d0);
        if (raw.size() > 64) diag::log("height lines [%s] raw bytes=%zu looks=%u unmatched=%u draws=%zu numbers=%zu gpu bytes=%zu ms=%.1f", name.c_str(), raw.size(), mesh->featuresIn, mesh->unmatched,
                                       styled.batches.size(), mesh->style->labels.size(), mesh->gpuBytes(), ms);
        return mesh;
    }
    if (id.layer == 2) {
        // Purpose: reuse the existing Apple-specific decoder, then pack the flat-map content once off the UI/render threads.
        // Contract: independent style-58 identity; no tag100 is valid empty content. MapFlatLayers' Mercator metre scale
        // is stored with the immutable mesh for lane widths. Native source Z stays the decoder's 3D contract, not this pass.
        // Verification: real-tile detail host check, packed bytes and content counts in the automatically uploaded log.
        const auto chapter = readTileChapter(raw.data(), raw.size(), 100);
        // Terrain-on step 5: the same chapter's tail places iOS's 3D trees (generic DVas library models, dv3d TreeResult).
        iosmaps::TreeResult trees;
        const auto surfaces = chapter.empty() ? std::vector<iosmaps::SurfaceMesh>() :
            iosmaps::read_surface_meshes(chapter.data(), chapter.size(), &trees);
        const double n = std::ldexp(1.0, id.key.z);
        const double metres = 40075016.686 / n / std::cosh(3.14159265358979323846 * (1 - 2 * (id.key.y + 0.5) / n));
        // Terrain-on step 3: the tile's chapter-101 terrain elevation raster (iOS DaVinciElevationRasterLayerDataSource,
        // elevation_raster.hpp); absent or undecodable -> no raster, point labels stay on the flat ground there.
        std::shared_ptr<const ElevationRaster> elevation;
        if (const auto ch101 = readTileChapter(raw.data(), raw.size(), 101); !ch101.empty()) {
            auto e = std::make_shared<ElevationRaster>();
            if (decodeElevationChapter(ch101.data(), ch101.size(), *e)) elevation = std::move(e);
            else diag::log("ERROR elevation [%s] chapter 101 bytes=%zu not decodable", name.c_str(), ch101.size());
        }
        auto mesh = std::make_shared<TileMesh>(buildDetailMesh(surfaces, styles, id.key.z, metres, elevation, ground));
        if (elevation) diag::log("elevation [%s] %ux%u scale=%.4f offset=%.1f", name.c_str(), elevation->width, elevation->height,
                                 elevation->scale, elevation->offset);
        layDecals(trees.decals, surfaces);
        mesh->decals = std::move(trees.decals);
        mesh->landmarks = std::move(trees.instances);   // drawn by VkRenderer's tree pass (instanced, step 5)
        if (!mesh->landmarks.empty() || !trees.error.empty())
            diag::log("trees [%s] instances=%zu renderables=%u error=%s", name.c_str(), mesh->landmarks.size(), trees.renderables,
                      trees.error.empty() ? "none" : trees.error.c_str());
        styled = styleMesh(*mesh->style, zoom);
        ms = msSince(d0);
        std::size_t crosswalks = 0, lanes = 0, areas = 0;
        for (const auto& f : mesh->style->features) {
            const auto material = attrValue(mesh->style->attrs[f.attrs], 100);
            if (!f.rings) ++lanes;
            else if (material && *material == 11) ++crosswalks;
            else ++areas;
        }
        diag::log("detail [%s] records=%zu surfaces=%zu lanes=%zu crosswalks=%zu unmatched=%u invisible=%zu", name.c_str(),
                  surfaces.size(), areas, lanes, crosswalks, mesh->unmatched, styled.invisible);
        diag::log("tile scene [%s] ms=%.1f vertices=%zu batches=%zu rings=%u segments=%u raw bytes=%zu indices=%zu mesh bytes=%zu",
                  name.c_str(), ms, mesh->vertices.size(), styled.batches.size(), mesh->rings, mesh->segments, raw.size(),
                  mesh->indices.size(), mesh->gpuBytes());
        mesh->unmatchedAttrs.clear(); mesh->unmatchedAttrs.shrink_to_fit();
        return mesh;
    }
    const auto tile = decodeVectorTile(raw.data(), raw.size(), static_cast<unsigned>(id.key.z));
    const double decodeMs = msSince(d0);
    diag::log("decode ms=%.1f tile %s lines shapes=%zu points=%zu features=%zu polygons shapes=%zu points=%zu features=%zu",
              decodeMs, name.c_str(), tile.lines.shapes.size(), tile.lines.xy.size() / 2, tile.lines.attrs.size() - 1,
              tile.polygons.shapes.size(), tile.polygons.xy.size() / 2, tile.polygons.attrs.size() - 1);
    const auto s0 = Clock::now();
    auto mesh = std::make_shared<TileMesh>(id.layer == 0 ? buildAreaMesh(tile, styles, id.key.z) :
                                           id.layer == 5 ? buildGeoLineMesh(tile, styles, id.key.z) :
                                           id.layer == 6 ? buildDaVinciRoadMesh(tile, styles, id.key.z) : buildRoadMesh(tile, styles, id.key.z));
    // Purpose: expose retained source-content counts through the existing bounded auto-uploader once per build.
    // Invocation: local tile worker, never per frame. Contract: no label text/user data and no new upload channel.
    // Verification: Actions tile logs distinguish road/place references from retained packed labels.
    diag::log("labels [%s] roads=%zu places=%zu retained=%zu", name.c_str(), tile.roadLabels.size(),
              tile.placeLabels.size(), mesh->style->labels.size());
    styled = styleMesh(*mesh->style, zoom);
    const double sceneMs = msSince(s0);
    ms = decodeMs + sceneMs;
    if (id.layer == 0) {
        diag::log("style [%s] zoom=%d polygons features=%u unmatched=%u invisible=%zu", name.c_str(), zoom, mesh->featuresIn,
                  mesh->unmatched, styled.invisible);
        // One line per distinct attribute list with its feature count (a tile can have hundreds of identical ones; one line
        // each flooded the 3000-line upload queue and pushed out the lines that matter). core_style_check.py sums the counts.
        std::map<std::string, std::size_t> unmatchedCounts;
        for (const auto& attrs : mesh->unmatchedAttrs) ++unmatchedCounts[attrs];
        for (const auto& [attrs, count] : unmatchedCounts)
            diag::log("style [%s] unmatched polygon attrs=%s count=%zu", name.c_str(), attrs.c_str(), count);
        // Build-only evidence through the existing bounded uploader; do not fold line counts into polygon statistics.
        diag::log("base lines [%s] features=%u unmatched=%u invisible=%zu segments=%u", name.c_str(),
                  mesh->baseLineFeatures, mesh->baseLineUnmatched, styled.baseLineInvisible, mesh->segments);
        unmatchedCounts.clear();
        for (const auto& attrs : mesh->unmatchedBaseLines) ++unmatchedCounts[attrs];
        for (const auto& [attrs, count] : unmatchedCounts)
            diag::log("base lines [%s] unmatched attrs=%s count=%zu", name.c_str(), attrs.c_str(), count);
    } else if(id.layer==1||id.layer==6) {
        diag::log("style [%s] zoom=%d roads features=%u unmatched=%u invisible=%zu", name.c_str(), zoom, mesh->featuresIn,
                  mesh->unmatched, styled.invisible);
        for (const auto& line : styled.roadClasses) diag::log("style [%s] road %s", name.c_str(), line.c_str());
    }
    diag::log("tile scene [%s] ms=%.1f vertices=%zu batches=%zu rings=%u segments=%u raw bytes=%zu indices=%zu mesh bytes=%zu",
              name.c_str(), sceneMs, mesh->vertices.size(), styled.batches.size(), mesh->rings, mesh->segments, raw.size(),
              mesh->indices.size(), mesh->gpuBytes());
    mesh->unmatchedAttrs.clear();
    mesh->unmatchedAttrs.shrink_to_fit();
    mesh->unmatchedBaseLines.clear();
    mesh->unmatchedBaseLines.shrink_to_fit();
    return mesh;
}

// Job picking (both queues, under mutex): a job for a tile no frame wanted in the last 2 frames goes back to None and is
// queued again if wanted later (raw bytes of a dropped build stay); otherwise the best-ranked (centre-first) job runs.
bool dropStale(const Job& j) {
    Entry& e = store[j.id];
    if (j.id.revision == serviceRevision && e.lastWanted + 2 >= renderFrame) return false;
    e.work = Work::None;
    ++counters.staleDropped;
    return true;
}
std::size_t rankOf(const Job& j) { return store[j.id].rank; }

// Purpose: reuse the existing two-frame demand lease for optional jobs without releasing geometry claims.
// Invocation: render admission and label-role job picking, under mutex. Contract: shared job/result owners
// keep pointer identities alive; revision/absence/staleness removes only the text claim. No artifact deletion.
// Verification: actual source generations and surface/pan/recovery tour; takeBestJob retains its tested erase/rank order.
bool dropTextJob(const Job& job) {
    const auto entry = store.find(job.id);
    if (job.id.revision == serviceRevision && entry != store.end() && entry->second.lastWanted + 2 >= renderFrame) return false;
    textPending.erase(job.style.get());
    ++counters.staleDropped;
    return true;
}

// Item 10 (owner 2026-12-21, phone logs: 10-15% of fetches repeated the same tile+style within 2 s): layers 5 and 6
// both use svc.geolines (style 66, tilesetFor), so each tile was downloaded twice. One download per identical REQUEST:
// a layer asking for a request already downloading waits in fetchWaiters and gets the same bytes; one downloaded in
// the last kFetchReuseSeconds is reused from recentFetches. Both guarded by mutex.
// The key is the WHOLE request (requestKey: URL + every header), like an HTTP cache key that includes the request
// headers the response depends on (RFC 9111 4.1). The first version, 512ccab, keyed by URL alone, but Apple's tile URL is
// the same for every tile (z/x/y/style/version travel in Maps-Tile-* headers), so unrelated tiles got the same bytes
// (phone log "fetch started=1 shared=7", the map showed another place; reverted 70b92ca). giveRaw also refuses any
// handoff whose tile key differs from the downloaded one. Cost: one ~200-byte string per download on the download
// threads, nothing on the drawing thread.
constexpr double kFetchReuseSeconds = 10.0;
struct SharedFetch { Raw raw; Clock::time_point at; TileKey key; };
std::map<std::string, std::vector<Job>> fetchWaiters;   // request in flight -> other layers' jobs
std::map<std::string, SharedFetch> recentFetches;       // request -> bytes, when downloaded, which tile they are
std::string requestKey(const apple::Request& r) {
    std::string k = r.url;
    for (const auto& [name, value] : r.headers) { k += '\n'; k += name; k += ": "; k += value; }
    return k;
}

// Under mutex: hand bytes downloaded for tile `from` to a waiting/reusing job and queue its one build (same as the
// owner's path). A job for any other z/x/y goes back on the download queue instead (logged).
void giveRaw(const Job& w, const Raw& raw, const TileKey& from) {
    if (!(w.id.key == from)) {
        diag::log("fetch share refused: %s asked for bytes of %d/%u/%u", tileName(w.id).c_str(), from.z, from.x, from.y);
        netJobs.push_back(w);
        return;
    }
    if (w.id.revision != serviceRevision) { store[w.id].work = Work::None; ++counters.staleDropped; return; }
    Entry& we = store[w.id];
    we.raw = raw;
    we.work = Work::Build;
    localJobs.push_back({w.id, Work::Build, -1, nullptr});
}

// Network worker (kFetchThreads): downloads one wanted tile, then hands the bytes to a local worker for the one build.
// ---- The map along a trip's route, fetched at its start (owner 2026-12-25 "nav shoul pre downloa entir rout at star"; again when the route
// changes, and with what the 3D view needs). iOS does it too, level 11..17 and the same kinds of tiles, but only a piece ahead
// (GEONavRoutePreloadStrategy, iOS 26.1). The files are kept as Apple sends them, in <cache>/route, and only built when the map gets there: that
// costs the phone no work now. netWorker looks here before it asks the network. Everything goes when the trip ends.
// Not in it: material files of streets, buildings and models not seen before (small, shared by the whole map).
extern "C" std::size_t route_tiles_cover(const double* line, std::size_t points, std::uint32_t z, double side, std::size_t most, std::uint32_t* out);
std::vector<std::uint8_t> readWholeFile(const std::string& path);
void writeWholeFile(const std::string& path, const std::vector<std::uint8_t>& bytes);
struct RouteJob { std::uint8_t layer; TileKey key; std::string path; double at; };
std::mutex routeMutex; std::condition_variable routeChanged;
std::vector<RouteJob> routeJobs; std::size_t routeNext = 0, routeBusy = 0, routeHad = 0, routeGot = 0, routeFailed = 0, routeBytes = 0;
std::atomic<std::uint64_t> routeRun{0}; std::atomic<bool> routeKept{false}; Clock::time_point routeStart;
std::string routePath(const apple::Tileset& set, const TileKey& k) {
    return cacheDir + "/route/" + std::to_string(set.style) + "-" + set.version + "-" + std::to_string(k.z) + "-" + std::to_string(k.x) + "-" + std::to_string(k.y) + ".vmp4";
}
std::vector<std::uint8_t> routeTile(const apple::Tileset& set, const TileKey& k) {
    return routeKept.load() && !cacheDir.empty() ? readWholeFile(routePath(set, k)) : std::vector<std::uint8_t>{};
}
void routeWorker() {
    pthread_setname_np(pthread_self(), "core-route");
    for (;;) {
        RouteJob job; std::uint64_t run;
        {
            std::unique_lock<std::mutex> l(routeMutex);
            routeChanged.wait(l, [] { return routeNext < routeJobs.size(); });
            job = routeJobs[routeNext++]; run = routeRun.load(); ++routeBusy;
        }
        bool had = false, got = false; std::size_t bytes = 0;
        try {
            struct stat st;
            had = stat(job.path.c_str(), &st) == 0 && st.st_size > 0;
            std::shared_ptr<const apple::Manifest> svc;
            if (!had) {   // the map on screen goes first
                std::unique_lock<std::mutex> l(mutex);
                while (routeRun.load() == run && !(service && netJobs.empty() && !manifestRefreshWanted)) changed.wait_for(l, std::chrono::seconds(1));
                svc = service;
            }
            if (!had && routeRun.load() == run) {
                if (job.key.z == 11) detailCoverageBit(*svc, job.key);   // which look the ground has there (style 61), kept by its own loader
                const auto request = apple::tileRequest(tilesetFor(*svc, job.layer), job.key.z, static_cast<int>(job.key.x), static_cast<int>(job.key.y));
                auto r = getWithRetry(request.url, request.headers, "route tile", kTileRefusalsBeforeNewManifest, [run] { return routeRun.load() != run; });
                if (r.status == 200 && routeRun.load() == run) { bytes = r.body.size(); writeWholeFile(job.path, std::vector<std::uint8_t>(r.body.begin(), r.body.end())); got = true; }
            }
        } catch (const std::exception& ex) { diag::log("ERROR route tile: %s", ex.what()); }
        std::lock_guard<std::mutex> l(routeMutex);
        if (routeRun.load() != run) continue;   // the counters belong to a newer route
        --routeBusy;
        routeHad += had; routeGot += got; routeFailed += !had && !got; routeBytes += bytes;
        if (routeNext == routeJobs.size() && !routeBusy)
            diag::log("route store done files=%zu kept=%zu fetched=%zu failed=%zu MB=%.1f seconds=%.0f", routeJobs.size(), routeHad, routeGot, routeFailed, routeBytes / 1048576.0, msSince(routeStart) / 1000);
    }
}

void netWorker() {
    pthread_setname_np(pthread_self(), "core-net");
    for (;;) {
        Job job;
        std::shared_ptr<const apple::Manifest> svc;
        {
            std::unique_lock<std::mutex> l(mutex);
            changed.wait(l, [] { return !netJobs.empty() && service && sheet && !manifestRefreshWanted; });
            const auto next = takeBestJob(netJobs, dropStale, rankOf);
            if (!next) continue;
            job = *next;
            svc = service;
        }
        std::string flightKey;   // set once this worker owns the download of request.url
        // Under mutex: the other layers that waited on this download.
        const auto takeWaiters = [&flightKey] {
            std::vector<Job> w;
            if (flightKey.empty()) return w;
            const auto it = fetchWaiters.find(flightKey);
            if (it != fetchWaiters.end()) { w = std::move(it->second); fetchWaiters.erase(it); }
            return w;
        };
        try {
            const apple::Tileset& set = tilesetFor(*svc, job.id.layer);
            const auto request = apple::tileRequest(set, job.id.key.z, static_cast<int>(job.id.key.x), static_cast<int>(job.id.key.y));
            const std::string reqKey = requestKey(request);
            {
                std::unique_lock<std::mutex> l(mutex);
                const auto now = Clock::now();
                for (auto it = recentFetches.begin(); it != recentFetches.end();)
                    it = std::chrono::duration<double>(now - it->second.at).count() > kFetchReuseSeconds ? recentFetches.erase(it) : std::next(it);
                if (const auto rec = recentFetches.find(reqKey); rec != recentFetches.end()) {
                    giveRaw(job, rec->second.raw, rec->second.key);
                    ++counters.fetchShared;
                    l.unlock();
                    changed.notify_all();
                    continue;
                }
                if (const auto fl = fetchWaiters.find(reqKey); fl != fetchWaiters.end()) {
                    fl->second.push_back(job);   // Entry.work stays Fetch, so admission never queues it twice
                    ++counters.fetchShared;
                    continue;
                }
                fetchWaiters[reqKey];
                flightKey = reqKey;
                ++counters.fetchStarted;
            }
            char what[64];
            std::snprintf(what, sizeof what, "tile %d/%u/%u style %d", job.id.key.z, job.id.key.x, job.id.key.y, set.style);
            const auto f0 = Clock::now();
            const auto cancelled = [id = job.id] {
                std::lock_guard<std::mutex> l(mutex);
                const auto it = store.find(id);
                return id.revision != serviceRevision || it == store.end() || it->second.lastWanted + 2 < renderFrame;
            };
            net::Response r;
            if (auto kept = routeTile(set, job.id.key); !kept.empty()) { r.status = 200; r.body.assign(kept.begin(), kept.end()); }
            else r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, cancelled);
            std::unique_lock<std::mutex> l(mutex);
            const auto waiters = takeWaiters();
            Entry& e = store[job.id];
            if (r.cancelled || job.id.revision != serviceRevision) {
                e.work = Work::None;
                ++counters.staleDropped;
                // The owner stopped being wanted; a waiting layer may still be wanted -> back on the queue for its own fetch.
                for (const Job& w : waiters) netJobs.push_back(w);
                l.unlock();
                if (!waiters.empty()) changed.notify_all();
                continue;
            }
            if (r.status == 200) {
                counters.fetchBytes += r.body.size();
                ++counters.fetched;
                counters.fetchMsMax = std::max(counters.fetchMsMax, msSince(f0));
                e.raw = std::make_shared<const std::vector<std::uint8_t>>(std::move(r.body));
                e.work = Work::Build;
                localJobs.push_back({job.id, Work::Build, -1, nullptr});
                for (const Job& w : waiters) giveRaw(w, e.raw, job.id.key);
                recentFetches[reqKey] = {e.raw, Clock::now(), job.id.key};
                tileLine = std::string("last tile ") + what + " " + std::to_string(e.raw->size()) + " B";
                l.unlock();
                changed.notify_all();
            } else if (refusedStatus(r.status)) {
                e.work = Work::None;   // tried again with a fresh manifest and token
                for (const Job& w : waiters) store[w.id].work = Work::None;   // re-queued by admission after the refresh
                manifestRefreshWanted = true;
                l.unlock();
                diag::log("tile refused %d times in a row (last HTTP %ld); fetching a fresh manifest and token",
                          kTileRefusalsBeforeNewManifest, r.status);
                changed.notify_all();
            } else {
                e.work = Work::None;
                e.failed = true;
                for (const Job& w : waiters) { Entry& we = store[w.id]; we.work = Work::None; we.failed = true; }   // same URL, same answer
                ++counters.fetchFailed;
                l.unlock();
                diag::log("tile %s failed HTTP %ld %s (%zu waiting layers)", tileName(job.id).c_str(), r.status, r.error.c_str(), waiters.size());
            }
        } catch (const std::exception& ex) {
            diag::log("ERROR tile %s fetch: %s", tileName(job.id).c_str(), ex.what());
            std::lock_guard<std::mutex> l(mutex);
            for (const Job& w : takeWaiters()) { Entry& we = store[w.id]; we.work = Work::None; we.failed = true; }
            Entry& e = store[job.id];
            e.work = Work::None;
            e.failed = true;
        }
    }
}

// Local worker (kLocalThreads): disk loads, the one build per tile (decode + mesh + write the built file), and restyles.
std::vector<std::uint8_t> readWholeFile(const std::string& path);
void writeWholeFile(const std::string& path, const std::vector<std::uint8_t>& bytes);

// ---- building colours (owner 2026-12-21 "colour should match iOS", 2026-12-25 "Buildings in their own colours"); the rule: building_look.hpp ----
// Which variant of the material: GroundMode 1 where Apple has its detailed city (detailGround), with Emphasis 2 as iOS logs it while browsing;
// elsewhere GroundMode 0, whose ranges give one plain tone per material (fitted to the iPhone's 3D frames, 2026-12-21).
// Navigation (2026-12-24): MapMode 3 (DaVinciNavigationMapEngineMode::didBecomeActive 0x1b75e40fc), white with opacity 0.8.
const ground::Client kBuildingClients[2][2] = {{{{0, 0}, {1, 0}, {69, 0}, {81, 0}}, {{0, 3}, {1, 0}, {69, 1}, {81, 0}}},
                                               {{{0, 0}, {1, 0}, {69, 2}, {81, 1}}, {{0, 3}, {1, 0}, {69, 1}, {81, 1}}}};   // [ground mode][trip]
std::mutex buildingColourMutex;
std::map<std::pair<std::array<std::uint64_t, kBuildingSlots>, std::uint32_t>, std::shared_ptr<const BuildingLook>> buildingLooks;   // (materials, ground mode)
std::set<std::uint64_t> buildingColourFailed;                              // fetch failed this run: no retry per tile

// One DvMt file from the disk cache or Apple; empty = not readable now (noted, not asked again this run). what = for the log.
std::vector<std::uint8_t> materialBytes(const apple::Manifest& svc, std::uint64_t id, const char* what, const std::function<bool()>& cancel = {}) {
    char name[160];
    std::snprintf(name, sizeof name, "/dvmt-%s-%016llx.bin", svc.materials.version.c_str(), static_cast<unsigned long long>(id));
    const std::string path = cacheDir.empty() ? std::string() : cacheDir + name;
    std::vector<std::uint8_t> bytes = path.empty() ? std::vector<std::uint8_t>() : readWholeFile(path);
    if (!bytes.empty()) return bytes;
    const auto request = apple::materialRequest(svc, id);
    char label[64]; std::snprintf(label, sizeof label, "%s dvmt %016llx", what, static_cast<unsigned long long>(id));
    auto r = getWithRetry(request.url, request.headers, label, kTileRefusalsBeforeNewManifest, cancel);
    if (r.cancelled) return {};   // asked again with the next tile
    if (r.status == 200) bytes = ground::gunzipIfNeeded(std::move(r.body));
    if (bytes.size() < 4 || std::memcmp(bytes.data(), "DvMt", 4) != 0) {
        diag::log("%s HTTP %ld %s (%zu bytes): not used", label, r.status, r.error.c_str(), bytes.size());
        std::lock_guard<std::mutex> l(buildingColourMutex);
        buildingColourFailed.insert(id);
        return {};
    }
    writeWholeFile(path, bytes);
    return bytes;
}

// Gives a building tile its look. After the tile is saved or loaded and before it is styled. True = the flat buildings changed.
bool colourBuildings(TileMesh& mesh, const apple::Manifest& svc, const TileKey& key) {
    if (!mesh.style || mesh.style->kind != 3 || mesh.solid.runs.empty()) return false;
    const auto materials = buildingMaterials(mesh.solid.runs);
    const std::uint32_t city = detailGround(svc, key) ? 1 : 0;
    std::shared_ptr<const BuildingLook> look;
    {
        std::lock_guard<std::mutex> l(buildingColourMutex);
        if (const auto it = buildingLooks.find({materials, city}); it != buildingLooks.end()) look = it->second;
    }
    if (!look) {
        auto made = std::make_shared<BuildingLook>();
        made->own = city != 0;
        for (auto& zoom : made->tones[1]) for (auto& t : zoom) { t.rgb = {1, 1, 1}; t.alpha = .8f; t.light = {.6f, .95f}; t.strength = {0, .8f}; }
        bool complete = true;
        for (std::size_t slot = 0; slot < materials.size(); ++slot) {
            const auto id = materials[slot];
            if (!id) continue;
            bool failed;
            { std::lock_guard<std::mutex> l(buildingColourMutex); failed = buildingColourFailed.count(id) > 0; }
            const auto bytes = failed || svc.materials.endpoint.empty() ? std::vector<std::uint8_t>() : materialBytes(svc, id, "building");
            if (bytes.empty()) { complete = complete && failed; continue; }   // keeps Apple's most common values
            try {
                for (int trip = 0; trip < 2; ++trip) for (int z = 0; z < 24; ++z) {
                    const auto m = ground::resolve(bytes.data(), bytes.size(), kBuildingClients[city][trip], trip ? std::max(z, 15) : z);   // on a trip Apple hides them below 15
                    auto& t = made->tones[trip][z][slot];
                    for (int i = 0; i < 3; ++i) t.rgb[i] = ground::srgbFromLinear(m.rgb[i]);
                    t.alpha = std::clamp(m.alpha, 0.f, 1.f); t.light = m.light; t.strength = m.strength;
                }
                const auto& t = made->tones[0][17][slot];
                diag::log("building dvmt %016llx city=%u z17 colour %.0f,%.0f,%.0f light %.2f-%.2f strength %.2f-%.2f trip alpha %.2f", static_cast<unsigned long long>(id), city,
                          double(t.rgb[0] * 255), double(t.rgb[1] * 255), double(t.rgb[2] * 255), double(t.light[0]), double(t.light[1]), double(t.strength[0]), double(t.strength[1]),
                          double(made->tones[1][17][slot].alpha));
            } catch (const std::exception& ex) {
                diag::log("building dvmt %016llx unreadable: %s", static_cast<unsigned long long>(id), ex.what());
            }
        }
        look = made;
        if (complete) { std::lock_guard<std::mutex> l(buildingColourMutex); buildingLooks[{materials, city}] = look; }
    }
    auto style = std::make_shared<MeshStyle>(*mesh.style);   // the shared table is read-only once other threads can see it
    style->buildings = look;
    mesh.style = std::move(style);
    return look->own;
}

// ---- colours of the street detail (owner 2026-12-24: yes to all street colours, "It needs to come from REA") ------------------------------
// APPLE, read from VectorKit 24B156 (JOURNAL 2026-12-24 "STREET MATERIALS"):
// - every street area names a DvMt material; the variant with the most matching selectors wins (gms::LinearResolver::matchAttributes 0x1b666e974);
// - style state, printed by iOS itself (log StyleLogic ClientStateDidChange): browse MapMode 0, Emphasis 2, GroundMode 1, IncreaseContrast 0;
// - layoutMaterialRenderables 0x1b75106a4: not drawn when key 11 is set and 0; colour key 27, alpha key 26, picture key 1; solid = alpha 1 and no
//   see-through picture; order within the layer: solid without key 9 first, then 2 * key 9 + (1 solid, 2 see-through), see-through without key 9 last;
// - _buildTileMeshes 0x1b65efb38: pattern position = dot(p - origin, direction) / |direction|^2, the same as our stripe mapping.
// OURS: iOS mixes in linear light, our framebuffer in sRGB: paint on the road gets the finished mix over the road as a solid colour, everything else
// the alpha that gives iOS's mix over the ground material. Lane lines name a material too (width key 10, LinePicture below).
// Navigation: the parks take Apple's navigation variant; streets keep the browse colours,
// because which variant iOS shows for them there is not traced yet. A material that cannot be read keeps the stylesheet's colour (lanes: not drawn).
const ground::Client kStreetNavClient = {{0, 3}, {1, 0}, {69, 1}, {81, 1}};
const ground::Client kStreetTransitClient = {{0, 0}, {1, 0}, {69, 0}, {81, 1}};   // Map Modes > Transit: iOS logs "Set emphasis: Muted"
using StreetPaint = MeshStyle::StreetPaint;
// Painted share of the stripe picture inside a material file: 0 = no picture, -1 = a picture we do not draw. Apple's pictures seen so far: crosswalk
// 60 x 32 (rows 16-31 painted), marks 100 x 80 (rows 72-79), and a rare 64 x 64 grid.
std::pair<int, int> pictureSize(const std::vector<std::uint8_t>& file) {   // 0, 0 = no picture; -1, -1 = cut off
    static constexpr std::uint8_t kPng[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    const auto at = std::search(file.begin(), file.end(), std::begin(kPng), std::end(kPng));
    if (at == file.end()) return {0, 0};
    if (file.end() - at < 24) return {-1, -1};
    const auto side = [&](int k) { return at[k] << 24 | at[k + 1] << 16 | at[k + 2] << 8 | at[k + 3]; };
    return {side(16), side(20)};
}
float stripeShareOf(const std::vector<std::uint8_t>& file) {
    const auto [w, h] = pictureSize(file);
    if (!w) return 0;
    return w == 60 && h == 32 ? 0.5f : w == 100 && h == 80 ? 0.1f : -1.f;
}
// The pictures in Apple's lane line files (white and yellow alike), all plain rows and columns, painted part last: dashed 6 x 180 (rows 120-179),
// double dashed 18 x 180, double solid 18 x 60 (columns 0-5 and 12-17), short dashes 14 x 196 = twice 98 rows (28-97). No picture = solid.
struct LinePicture { int w, h; float share, repeat; bool twin; };
constexpr LinePicture kLinePictures[] = {{6, 180, 1 / 3.f, 180 / 6.f, false}, {18, 180, 1 / 3.f, 180 / 18.f, true}, {18, 60, 0, 0, true},
                                         {14, 196, 5 / 7.f, 98 / 14.f, false}};
StreetPaint streetPaintOf(const std::vector<std::uint8_t>& own, const std::vector<std::uint8_t>& under, bool onRoad, bool landCover, bool line, bool decal = false) {
    StreetPaint out;
    if (decal) out.stripe = 0;   // its picture is a shape (road_decal.hpp), not a pattern
    else if (line) {
        if (const auto [w, h] = pictureSize(own); w) {
            const auto p = std::find_if(std::begin(kLinePictures), std::end(kLinePictures), [&, w = w, h = h](const auto& k) { return k.w == w && k.h == h; });
            if (p == std::end(kLinePictures)) diag::log("lane line picture %d x %d not known: drawn solid", w, h);
            else { out.stripe = p->share; out.repeat = p->repeat; out.twin = p->twin; }
        }
    } else out.stripe = stripeShareOf(own);
    if (out.stripe < 0) { out.stripe = 0; return out; }
    for (int look = 0; look < 3; ++look) for (int z = 0; z < 24; ++z) {
        const auto& client = look == kLookTransit ? kStreetTransitClient : look == kLookNav && landCover ? kStreetNavClient : ground::kGlobeClient;
        const auto m = ground::resolve(own.data(), own.size(), client, z);
        const float a = std::clamp(m.alpha, 0.f, 1.f);
        if (!m.visible || !(a > 0)) continue;
        out.width[std::size_t(look)][std::size_t(z)] = std::isfinite(m.width) ? std::max(m.width, 0.f) : 0.f;
        const bool solid = a >= 0.999999f && out.stripe == 0 && !out.twin;
        out.order[std::size_t(look)][std::size_t(z)] = std::uint16_t(m.zIndex > 0 ? std::min(2 * m.zIndex + (solid ? 1 : 2), 0xffe) : solid ? 0 : 0xfff);
        const auto u = a < 1 ? ground::resolve(under.data(), under.size(), client, z) : m;
        std::uint32_t c = 0;
        float moved = 0, whole = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const float mix = ground::srgbFromLinear(m.rgb[i] * a + u.rgb[i] * (1 - a)), full = ground::srgbFromLinear(m.rgb[i]);
            const float below = ground::srgbFromLinear(u.rgb[i]);
            moved += std::abs(mix - below); whole += std::abs(full - below);
            c = c << 8 | std::uint32_t(std::lround((onRoad ? mix : full) * 255.f));
        }
        const float alpha = onRoad ? 1.f : whole > 0.02f ? std::min(1.f, moved / whole) : a;
        out.argb[std::size_t(look)][std::size_t(z)] = std::uint32_t(std::lround(alpha * 255.f)) << 24 | c;
    }
    return out;
}
std::mutex streetPaintMutex;
std::map<std::uint64_t, StreetPaint> streetPaints;   // by material
std::map<std::uint64_t, std::shared_ptr<const DecalShape>> decalShapes;   // by material, null = nothing to draw; same lock
Clock::time_point streetPaintPause{};                 // no network for materials until then: tiles from the disk must not wait for it

std::shared_ptr<const DecalShape> decalShapeOf(std::uint64_t id, const std::vector<std::uint8_t>& file) {
    static constexpr std::uint8_t kPng[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    const auto at = std::search(file.begin(), file.end(), std::begin(kPng), std::end(kPng));
    if (at == file.end()) throw std::runtime_error("road paint without a picture");
    const auto image = satellite::decode(&*at, std::size_t(file.end() - at), true);
    std::vector<std::uint8_t> alpha(std::size_t(image.width) * std::size_t(image.height));
    for (std::size_t i = 0; i < alpha.size(); ++i) alpha[i] = image.rgba[4 * i + 3];
    auto shape = std::make_shared<DecalShape>(decalShape(alpha.data(), std::size_t(image.width), std::size_t(image.height)));
    diag::log("road paint %016llx picture %dx%d triangles %zu", static_cast<unsigned long long>(id), image.width, image.height, shape->triangles.size() / 3);
    return shape;
}
// Arrows and words of a tile, once colourStreets has read their materials. After the tile is saved, before it is styled for the screen.
bool paintRoads(TileMesh& mesh) {
    if (mesh.decals.empty()) return false;
    std::map<std::uint64_t, std::shared_ptr<const DecalShape>> shapes;
    {
        std::lock_guard<std::mutex> l(streetPaintMutex);
        for (const auto& d : mesh.decals) if (const auto it = decalShapes.find(d.material); it != decalShapes.end()) shapes.emplace(*it);
    }
    return addRoadDecals(mesh, shapes);
}

void colourStreets(TileMesh& mesh, const apple::Manifest& svc) {
    if (!mesh.style || mesh.style->kind != 2 || svc.materials.endpoint.empty()) return;
    constexpr std::uint64_t kRoad = 0x110200000000012eull, kGround = 0x11020000000000dfull;   // what lies under see-through areas
    std::map<std::uint64_t, StreetPaint> found;
    struct Where { bool onRoad, landCover, line, decal = false; };
    std::map<std::uint64_t, Where> missing;
    bool online;
    {
        std::scoped_lock l(streetPaintMutex, buildingColourMutex);
        online = Clock::now() >= streetPaintPause;
        for (std::size_t i = 0; i < mesh.style->features.size() && i < mesh.style->materials.size(); ++i) {
            const auto id = mesh.style->materials[i];
            if (!id || found.count(id) || buildingColourFailed.count(id)) continue;
            const auto kind = attrValue(mesh.style->attrs[mesh.style->features[i].attrs], 100);
            if (const auto it = streetPaints.find(id); it != streetPaints.end()) found.emplace(id, it->second);
            else if (!mesh.style->features[i].rings) missing.emplace(id, Where{true, false, true});   // lane lines lie on the road
            else missing.emplace(id, Where{kind && (*kind == 18 || *kind == 11), kind && *kind == 10, false});
        }
        for (const auto& d : mesh.decals) {
            if (!d.material || found.count(d.material) || buildingColourFailed.count(d.material)) continue;
            if (const auto it = streetPaints.find(d.material); it != streetPaints.end()) found.emplace(d.material, it->second);
            else missing.emplace(d.material, Where{true, false, false, true});
        }
    }
    if (!missing.empty()) {
        // About 30 small files on the first street tile ever, side by side; later ones come from the disk or the table above.
        std::map<std::uint64_t, std::vector<std::uint8_t>> files;
        for (const auto& m : missing) files[m.first];
        files[kRoad]; files[kGround];
        std::vector<std::pair<std::uint64_t, std::vector<std::uint8_t>*>> list;
        for (auto& [id, bytes] : files) list.emplace_back(id, &bytes);
        const auto deadline = Clock::now() + (online ? std::chrono::seconds(6) : std::chrono::seconds(0));
        std::atomic<std::size_t> next{0};
        const auto fetch = [&] {
            for (std::size_t k; (k = next++) < list.size();) {
                try { *list[k].second = materialBytes(svc, list[k].first, "street", [&] { return Clock::now() >= deadline; }); }
                catch (const std::exception& ex) { diag::log("street dvmt %016llx: %s", static_cast<unsigned long long>(list[k].first), ex.what()); }
            }
        };
        std::vector<std::thread> helpers;
        for (std::size_t k = 1; k < std::min<std::size_t>(8, list.size()); ++k) helpers.emplace_back(fetch);
        fetch();
        for (auto& t : helpers) t.join();
        if (online && Clock::now() >= deadline) {
            diag::log("street materials: no answer in 6 s, next try in 30 s");
            std::lock_guard<std::mutex> l(streetPaintMutex);
            streetPaintPause = Clock::now() + std::chrono::seconds(30);
        }
        for (const auto& [id, where] : missing) {
            const auto& own = files[id];
            const auto& under = files[where.onRoad ? kRoad : kGround];
            if (own.empty() || under.empty()) continue;
            try {
                const auto paint = streetPaintOf(own, under, where.onRoad, where.landCover, where.line, where.decal);
                std::shared_ptr<const DecalShape> shape;
                if (where.decal) shape = decalShapeOf(id, own);
                diag::log("street dvmt %016llx line=%d width z18 %.2f repeat %.0f double=%d road=%d stripe=%.2f order z18 %u colour z16 %08x z17 %08x z18 %08x navigation z18 %08x", static_cast<unsigned long long>(id),
                          where.line ? 1 : 0, double(paint.width[0][18]), double(paint.repeat), paint.twin ? 1 : 0, where.onRoad ? 1 : 0, double(paint.stripe), unsigned(paint.order[0][18]), paint.argb[0][16], paint.argb[0][17], paint.argb[0][18], paint.argb[kLookNav][18]);
                std::lock_guard<std::mutex> l(streetPaintMutex);
                streetPaints[id] = paint;
                if (where.decal) decalShapes[id] = std::move(shape);
                found.emplace(id, paint);
            } catch (const std::exception& ex) {
                diag::log("street dvmt %016llx unreadable: %s", static_cast<unsigned long long>(id), ex.what());
                std::lock_guard<std::mutex> l(buildingColourMutex);
                buildingColourFailed.insert(id);
            }
        }
    }
    if (found.empty()) return;
    auto style = std::make_shared<MeshStyle>(*mesh.style);   // the shared table is read-only once other threads can see it
    style->streetPaint = std::move(found);
    mesh.style = std::move(style);
}

// Never waits on the network, so built tiles reach the screen while downloads are slow.
// Purpose: keep required mesh/cache work independent of potentially long optional font preparation.
// Invocation: existing local-worker pair, one geometry role and one label role; total thread count unchanged.
// Contract: geometry persists/publishes before text is queued. Label jobs never take Entry.work, mutate
// live source fields or invalidate saved geometry on failure. Completed text waits for render-thread admission.
// Verification: real upload-before-text trace gate, unchanged cache/gesture/tour acceptance and auto-uploaded errors.
void localWorker(bool textOnly) {
    pthread_setname_np(pthread_self(), textOnly ? "core-label" : "core-build");
    for (;;) {
        Job job;
        std::shared_ptr<const apple::Manifest> svc;
        std::shared_ptr<const style::Sheet> styles;
        Raw raw;
        {
            std::unique_lock<std::mutex> l(mutex);
            changed.wait(l, [&] { return !(textOnly ? textJobs : localJobs).empty() && service && sheet && (!textOnly || resumed); });
            const auto next = textOnly ? takeBestJob(textJobs, dropTextJob, rankOf) : takeBestJob(localJobs, dropStale, rankOf);
            if (!next) continue;
            job = *next;
            svc = service; styles = sheet; raw = store[job.id].raw;
        }
        const int key = job.work == Work::Restyle ? job.zoom : [&]{ const CameraState s = camera.snapshot(); return lookKey(styleZoom(s.zoom + s.zoomShift)); }();
        const int zoom = key % kLookKeys, look = key / kLookKeys;
        const auto t0 = Clock::now();
        try {
            if (job.work == Work::Text) {
                auto data = prepareLabels(*job.style, svc->stylesheetSha1, tileName(job.id), job.zoom % kLookKeys, job.text, job.zoom / kLookKeys, float(camera.snapshot().density));
                {
                    std::lock_guard<std::mutex> l(mutex);
                    readyText.push_back({job.id, job.style, std::move(data), {}});
                    dirty = true;
                }
                changed.notify_all();
                continue;
            }
            if (job.work == Work::Restyle) {
                StyledTile styled = job.id.layer == kTrafficLayer ? traffic::style(*job.style, zoom) : job.id.layer == kTransitLayer ? transit::style(*job.style, zoom)
                                                                                                    : styleMesh(*job.style, zoom, look);
                {
                    std::lock_guard<std::mutex> l(mutex);
                    ++counters.restyles;
                    counters.restyleMsMax = std::max(counters.restyleMsMax, msSince(t0));
                    built.push_back({job.id, Work::Restyle, nullptr, job.style, key, std::move(styled.batches), false});
                    dirty = true;
                }
                changed.notify_all();
                continue;
            }
            if (job.work == Work::Load) {
                const std::string path = meshPath(job.id, *svc);
                auto mesh = std::make_shared<TileMesh>();
                std::string why;
                StyledTile plan;   // indoor maps are built from Apple's saved tile every time (a few ms)
                const auto load = [&] {
                    if (!keepsAppleTile(job.id.layer)) return readMesh(path, diskKind(job.id.layer), styles, *mesh, why);
                    const auto file = readWholeFile(path);
                    why = "missing";
                    double ms = 0;
                    if (file.empty()) return false;
                    try { mesh = buildMesh(job.id, file, styles, zoom, plan, ms); return true; } catch (const std::exception& ex) { why = ex.what(); return false; }
                };
                if (path.empty() || !load()) {
                    const bool bad = !path.empty() && why != "missing";
                    if (bad) {
                        diag::log("disk cache bad file %s: %s (deleted, downloading again)", tileName(job.id).c_str(), why.c_str());
                        std::remove(path.c_str());
                    }
                    {
                        std::lock_guard<std::mutex> l(mutex);
                        Entry& e = store[job.id];
                        e.diskMiss = true;
                        e.work = Work::Fetch;
                        netJobs.push_back({job.id, Work::Fetch, -1, nullptr});
                        ++(bad ? counters.diskBad : counters.diskMisses);
                    }
                    changed.notify_all();
                    continue;
                }
                utimensat(AT_FDCWD, path.c_str(), nullptr, 0);   // least-recently-used order: this file was just used
                colourBuildings(*mesh, *svc, job.id.key);
                colourStreets(*mesh, *svc);
                paintRoads(*mesh);
                preparePieces(*mesh);
                StyledTile styled = styleMesh(*mesh->style, zoom, look);
                {
                    std::lock_guard<std::mutex> l(mutex);
                    ++counters.diskHits; ++counters.loads;
                    counters.loadMsMax = std::max(counters.loadMsMax, msSince(t0));
                    auto style = mesh->style;
                    built.push_back({job.id, Work::Load, std::move(mesh), std::move(style), key, std::move(styled.batches), true});
                    dirty = true;
                }
                changed.notify_all();
                continue;
            }
            // Work::Build: the one geometry build of this tile.
            if (!raw) { std::lock_guard<std::mutex> l(mutex); store[job.id].work = Work::None; continue; }
            StyledTile styled;
            double ms = 0;
            auto mesh = buildMesh(job.id, *raw, styles, zoom, styled, ms, job.id.layer == 2 ? detailGround(*svc, job.id.key) : 0);
            colourStreets(*mesh, *svc);
            if (look != kLookBrowse || !mesh->style->streetPaint.empty()) styled = styleMesh(*mesh->style, zoom, look);   // buildMesh styles and logs the normal look
            bool saved = false;
            const std::string path = meshPath(job.id, *svc);
            if (!path.empty()) {
                std::string why;
                if (keepsAppleTile(job.id.layer)) { if (!raw->empty()) writeWholeFile(path, *raw); saved = true; }
                else saved = writeMesh(path, *mesh, why);
                if (!saved) diag::log("disk cache write failed %s: %s", tileName(job.id).c_str(), why.c_str());
            }
            if (colourBuildings(*mesh, *svc, job.id.key)) styled = styleMesh(*mesh->style, zoom, look);
            if (paintRoads(*mesh)) styled = styleMesh(*mesh->style, zoom, look);
            preparePieces(*mesh);
            bool trim = false;
            {
                std::lock_guard<std::mutex> l(mutex);
                Entry& e = store[job.id];
                if (++e.builds > 1) ++counters.duplicateBuilds;
                ++counters.builds;
                counters.buildMsMax = std::max(counters.buildMsMax, msSince(t0));
                if (saved) { ++counters.diskWrites; counters.diskWriteBytes += mesh->gpuBytes(); trim = ++diskWritesTotal % 64 == 0; }
                else if (!path.empty()) ++counters.diskWriteFails;
                auto style = mesh->style;
                built.push_back({job.id, Work::Build, std::move(mesh), std::move(style), key, std::move(styled.batches), saved});
                dirty = true;
            }
            changed.notify_all();
            if (trim) trimDisk();
        } catch (const std::exception& ex) {
            if (job.work == Work::Text) {
                diag::log("ERROR text %s: %s", tileName(job.id).c_str(), ex.what());
                {
                    std::lock_guard<std::mutex> l(mutex);
                    readyText.push_back({job.id, job.style, nullptr, ex.what()});
                    dirty = true;
                }
                changed.notify_all();
                continue;
            }
            diag::log("ERROR tile %s %s: %s", tileName(job.id).c_str(), workName(job.work), ex.what());
            std::lock_guard<std::mutex> l(mutex);
            Entry& e = store[job.id];
            e.work = Work::None;
            e.failed = true;
            e.raw.reset();
        }
    }
}

void load() {
    try {
        std::array<std::uint8_t, SHA_DIGEST_LENGTH> sheetDigest{};   // digest of the parsed sheet owned by this load
        pthread_setname_np(pthread_self(), "core-load");
        // Text assets/fonts load once here, before service publication and both worker pools, never on onCreate.
        initializeTextWorker();
        // VectorKit24B156 normal WorldType0 padding is trunc(5*scale): settings0x1b68a7634,
        // LabelManagerC2 scale0x1b68a74ec, renderer0x1b68a8160..8208. Android uses the same
        // physical-pixels/point scale as text height. Configure before any tile/raster worker exists.
        configureGlyphRaster(std::max(1,int(5*density)));
        if (!offlineDir.empty()) diag::log("offline areas: %zu map tiles on the phone", offline_open(offlineDir.data(), offlineDir.size()));
        if (!refreshService(sheetDigest)) return;
        trimDisk();   // size of what earlier runs left on disk (and the LRU trim if over budget)
        for (int i = 0; i < kFetchThreads; ++i) std::thread(netWorker).detach();
        static_assert(kLocalThreads >= 2, "geometry and optional labels require independent roles");
        for (int i = 0; i < kLocalThreads; ++i) std::thread(localWorker, i == kLocalThreads - 1).detach();
        for (int i = 0; i < kGroundThreads; ++i) std::thread(groundWorker).detach();   // globe ground (item 5), idle until wanted
        std::thread(landmarkWorker).detach(); // 3D landmarks (item 13), idle until a tilted frame places a landmark
        for (int i = 0; i < 2; ++i) std::thread(trafficWorker).detach();   // own threads: a slow traffic answer never delays the map
        for (int i = 0; i < 2; ++i) std::thread(transitWorker).detach();
        std::thread(numbersWorker).detach();
        for (int i = 0; i < 3; ++i) std::thread(routeWorker).detach();   // a trip's route, idle until setRouteTiles
        // A trip that ended because the app was closed left its files: they go when no trip has asked for a route after a minute (OURS; a trip that
        // comes back asks at once and keeps them).
        std::thread([] { std::this_thread::sleep_for(std::chrono::seconds(60)); if (routeRun.load() == 0) setRouteTiles({}); }).detach();
        std::thread(satelliteWorker).detach(); // satellite mode imagery: two fetch/decode workers (OURS; old app used 4)
        std::thread(satelliteWorker).detach();
        diag::log("tile workers started count=%d local=%d disk cache=%s", kFetchThreads, kLocalThreads,
                  cacheDir.empty() ? "off" : cacheDir.c_str());
        dropReplacedFiles();
        // From here this thread only renews the manifest + token when workers report repeated refusals (process lifetime).
        for (;;) {
            {
                std::unique_lock<std::mutex> l(mutex);
                changed.wait(l, [] { return manifestRefreshWanted; });
            }
            bool renewed = false;
            try { renewed = refreshService(sheetDigest); }
            catch (const std::exception& e) { fail(std::string("version list: ") + e.what()); }
            if (renewed) { dropReplacedFiles(); continue; }
            // Keep drawing with the versions already loaded: every tile worker waits while manifestRefreshWanted is set, and
            // this thread is the only one that renews. The next refusal or app open tries again.
            diag::log("map update: refresh failed, keeping the loaded map versions");
            std::lock_guard<std::mutex> l(mutex);
            manifestRefreshWanted = false;
            stage = "drawing";
            publishStatusLocked();
            changed.notify_all();
        }
    } catch (const std::exception& e) {
        fail(std::string("load: ") + e.what());
    }
}

// Purpose: convert the canonical Apple lookup + committed coverage into clipped draw dependencies.
// Invocation: renderLoop for each current resource tile. Contract: one layer/content revision; valid-empty residency
// covers a region; every exact/fallback is clipped to its assigned square. Previously presented sources stay eligible
// until a replacement covers them. Verification: coverage_check and CI's stationary area-loss assertions.
enum class Cover : std::uint8_t { Exact, Fallback, Partial, Blank };
const char* coverName(Cover c) {
    switch (c) { case Cover::Exact: return "exact"; case Cover::Fallback: return "fallback"; case Cover::Partial: return "partial";
                 default: return "blank"; }
}
struct Coverage { std::size_t exact = 0, descendants = 0, ancestorRegions = 0, blankRegions = 0; std::vector<std::string> blankNames;
    std::vector<CoverageGap> gaps; };
// Purpose: share the working source73 z15-child policy between scheduling and regional readiness.
// Invocation:3D demand at camera15+, including coarse retained cells. Contract: enumerate only the visible cell/view
// intersection, require advertised exactz15 resources, otherwise retain normal resourceTile semantics; no huge child fanout.
// Verification: Actions3D captures and regional coverage/cache counters.
std::vector<TileKey> sourceKeys(const apple::Tileset& set,std::uint8_t layer,const TileKey& cell,const CameraState& cam) {
    std::vector<TileKey> out;
    if(layer==3&&cam.oblique&&cam.zoom>=15&&cell.z<15&&set.covers(15)) {
        const double n=32768,cn=std::exp2(cell.z),scale=cam.pixelsPerWorld();
        const double x0=std::max(double(cell.x)/cn,cam.cx-cam.widthPx/(2*scale));
        const double x1=std::min((cell.x+1.0)/cn,cam.cx+cam.widthPx/(2*scale));
        const double y0=std::max(double(cell.y)/cn,cam.cy-cam.groundHeight()/(2*scale));
        const double y1=std::min((cell.y+1.0)/cn,cam.cy+cam.groundHeight()/(2*scale));
        if(x0<x1&&y0<y1){const auto index=[&](double v){return static_cast<std::uint32_t>(std::clamp(std::floor(v*n),0.0,n-1));};
            for(auto y=index(y0);y<=index(std::nextafter(y1,y0));++y)for(auto x=index(x0);x<=index(std::nextafter(x1,x0));++x){
                int z;std::uint32_t rx,ry;if(apple::resourceTile(set,15,x,y,z,rx,ry)&&z==15)out.push_back({z,rx,ry});}}
        if(!out.empty())return out;
    }
    int z;std::uint32_t x,y;if(apple::resourceTile(set,cell.z,cell.x,cell.y,z,x,y)&&(layer!=kTrafficLayer||z>=8))out.push_back({z,x,y});return out;   // live speeds start at zoom 8
}
// iOS raised roads (terrain-on step 2, 2026-12-20): in a flat-map cell where street detail (layer 2) is demanded, the roads
// come from layer 6 (style-66 DaVinci centre-line roads with heights and road labels, mesh.cpp buildDaVinciRoadMesh)
// INSTEAD of layer 1 (style 20): iOS DaVinci mode drops the legacy road layers and draws DaVinciCenterLineRoadsRenderLayer
// (Codex cx-roadlines2, resolveMode 0x1b65a2f68). Staging = the raised street ground's (OURS, step 1: detail present);
// the globe keeps style 20 (G = 0 there). Layer 6 is then the REQUIRED road layer, so region admission keeps the
// previous roads on screen until the style-66 tile is resident (no blank roads at the switch).
// Item 4 (2026-12-21, missing Rehoboth bridge): tile presence alone switched rural areas (s58 detail with no road surfaces +
// s66 tiles whose roads are hidden from style z16) into DaVinci roads, so every street vanished. iOS only desires DaVinci where
// the style-61 coverage bit1 is set (detail_coverage.hpp); Rehoboth's cell is 0 and iOS shows the flat standard map there.
// The z7 coverage tile loads on its own thread; until it is in, the cell counts as 0 (iOS: 0 = waiting -> normal map).
// OURS: one detached loader per z7 tile, disk-cached as dvem-<version>-7-x-y.vmp4; a failure is logged and keeps the normal map.
std::mutex dvemMutex;
std::map<std::uint64_t, std::shared_ptr<const coverage61::Plane>> dvemPlanes;   // z7 tile -> bit1 plane (null = failed)
std::set<std::uint64_t> dvemLoading;
// Single flight (phone bf65d71: 7/37/48 fetched 4x, 0.75 MB each, when the async loader and several worker threads missed the
// cache together): whoever inserts into dvemLoading loads; detailGround waits on dvemDone for a load already running.
std::condition_variable dvemDone;
std::shared_ptr<const coverage61::Plane> loadCoverage(const apple::Tileset& set, std::uint32_t tx, std::uint32_t ty) {
    char name[96]; std::snprintf(name, sizeof name, "/dvem-%s-7-%u-%u.vmp4", set.version.c_str(), tx, ty);
    const std::string path = cacheDir.empty() ? std::string() : cacheDir + name;
    std::vector<std::uint8_t> bytes = path.empty() ? std::vector<std::uint8_t>() : readWholeFile(path);
    const bool fromDisk = !bytes.empty();
    try {
        if (bytes.empty()) {
            const auto request = apple::tileRequest(set, 7, int(tx), int(ty));
            auto r = getWithRetry(request.url, request.headers, "dvem coverage", kTileRefusalsBeforeNewManifest);
            if (r.status != 200) throw std::runtime_error("HTTP " + std::to_string(r.status) + " " + r.error);
            bytes = std::move(r.body);
        }
        const auto ch = readTileChapter(bytes.data(), bytes.size(), 103);
        auto p = std::make_shared<coverage61::Plane>(coverage61::decode(ch));
        std::size_t on = 0; for (const auto b : p->bit1) on += std::size_t(__builtin_popcount(b));
        diag::log("dvem coverage 7/%u/%u n=%u detailed cells=%zu bytes=%zu source=%s", tx, ty, p->n, on, bytes.size(),
                  fromDisk ? "disk" : "net");
        if (!fromDisk && !path.empty()) writeWholeFile(path, bytes);
        return p;
    } catch (const std::exception& ex) {
        diag::log("dvem coverage 7/%u/%u failed: %s (normal map there)", tx, ty, ex.what());
        return nullptr;
    }
}
int detailCoverageBit(const apple::Manifest& svc, const TileKey& cell) {   // 1, 0, or -1 while loading/failed
    const auto& set = svc.detailCoverage;
    if (!set.covers(7)) return -1;
    const double s = std::ldexp(1.0, cell.z), wx = (cell.x + 0.5) / s, wy = (cell.y + 0.5) / s;
    const auto tx = std::uint32_t(wx * 128), ty = std::uint32_t(wy * 128);
    const std::uint64_t key = (std::uint64_t(tx) << 32) | ty;
    {
        std::lock_guard<std::mutex> l(dvemMutex);
        const auto it = dvemPlanes.find(key);
        if (it != dvemPlanes.end()) {
            if (!it->second) return -1;
            std::uint32_t cx, cy; coverage61::cellOf(*it->second, 7, tx, ty, wx, wy, cx, cy);
            return it->second->at(cx, cy) ? 1 : 0;
        }
        if (!dvemLoading.insert(key).second) return -1;
    }
    std::thread([set, tx, ty, key] {
        const auto plane = loadCoverage(set, tx, ty);
        { std::lock_guard<std::mutex> l(dvemMutex); dvemPlanes[key] = plane; dvemLoading.erase(key); }
        dvemDone.notify_all();
        { std::lock_guard<std::mutex> l(mutex); dirty = true; }   // replan: cells may switch to DaVinci roads now
        changed.notify_all();
    }).detach();
    return -1;
}
// Item 16 (worker threads only: may fetch the z7 coverage tile synchronously). Same cell rule as daVinciRoads; no style 61 in
// the manifest keeps GroundMode 0 (the pre-item-16 look). A failed load counts as 0 (normal map, like iOS 'unavailable').
std::uint32_t detailGround(const apple::Manifest& svc, const TileKey& key) {
    const auto& set = svc.detailCoverage;
    if (!set.covers(7)) return 0;
    const double s = std::ldexp(1.0, key.z), wx = (key.x + 0.5) / s, wy = (key.y + 0.5) / s;
    const auto tx = std::uint32_t(wx * 128), ty = std::uint32_t(wy * 128);
    const std::uint64_t k = (std::uint64_t(tx) << 32) | ty;
    // Workers never download: they start the one async loader (detailCoverageBit) and wait at most kDvemWait for it.
    // getWithRetry retries network errors forever, so an unbounded wait would stall every detail build offline (Pingora
    // cache lock: readers time out on their own, docs.rs pingora-cache lock.rs). Timed out -> GroundMode 0 for this build.
    constexpr auto kDvemWait = std::chrono::seconds(3);   // OURS
    std::shared_ptr<const coverage61::Plane> plane;
    {
        std::unique_lock<std::mutex> l(dvemMutex);
        const auto ready = [&] { return dvemPlanes.count(k) > 0; };
        if (!ready()) {
            l.unlock();
            detailCoverageBit(svc, key);   // starts the loader unless one is already running
            l.lock();
            if (!dvemDone.wait_for(l, kDvemWait, ready))
                diag::log("dvem coverage 7/%u/%u not ready after 3 s: tile %d/%u/%u built with GroundMode 0", tx, ty,
                          key.z, key.x, key.y);
        }
        const auto it = dvemPlanes.find(k);
        if (it != dvemPlanes.end()) plane = it->second;
    }
    if (!plane) return 0;
    std::uint32_t cx, cy; coverage61::cellOf(*plane, 7, tx, ty, wx, wy, cx, cy);
    return plane->at(cx, cy) ? 1u : 0u;
}
// ---- live traffic (owner item 8) ----------------------------------------------------------------------------------------
// One traffic tile needs three Apple tiles: the skeleton (style 22, this layer's own key), the road tile it counts roads in (same
// z/x/y: style 20, or style 66 with heights where the raised street map is drawn, so the lines lie on the roads we draw) and the
// live speeds above it (style 12, zoom 12, or 8 below that). Skeleton and roads stay in memory: a refresh only downloads the speeds.
struct TrafficSource { Raw roads, skeleton; bool raised = false; std::uint64_t used = 0; };
struct LiveSpeeds { Raw raw; Clock::time_point at; };
std::mutex trafficMutex;                             // the two maps
std::mutex trafficLiveGate;                          // one download per live tile: up to 64 traffic tiles share it
std::map<TileKey, TrafficSource> trafficSources;
std::map<TileKey, LiveSpeeds> trafficLive;
constexpr std::size_t kTrafficSources = 48;          // OURS: road + skeleton tiles kept
void trafficWorker() {
    pthread_setname_np(pthread_self(), "core-traffic");
    struct Stop { bool refused; std::string why; };   // no tile this time (why empty = no longer wanted)
    for (;;) {
        Job job;
        std::shared_ptr<const apple::Manifest> svc;
        std::shared_ptr<const style::Sheet> styles;
        {
            std::unique_lock<std::mutex> l(mutex);
            changed.wait(l, [] { return !trafficJobs.empty() && service && sheet && !manifestRefreshWanted; });
            const auto next = takeBestJob(trafficJobs, dropStale, rankOf);
            if (!next) continue;
            job = *next; svc = service; styles = sheet;
        }
        const TileKey key = job.id.key;
        const auto cancelled = [id = job.id] {
            if (!trafficOn.load()) return true;
            std::lock_guard<std::mutex> l(mutex);
            const auto it = store.find(id);
            return id.revision != serviceRevision || it == store.end() || it->second.lastWanted + 2 < renderFrame;
        };
        const auto get = [&](const apple::Tileset& set, const TileKey& k) -> Raw {
            const auto request = apple::tileRequest(set, k.z, int(k.x), int(k.y));
            char what[64];
            std::snprintf(what, sizeof what, "traffic %d/%u/%u style %d", k.z, k.x, k.y, set.style);
            auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, cancelled);
            if (r.cancelled) throw Stop{false, {}};
            if (r.status != 200) throw Stop{refusedStatus(r.status), std::string(what) + " HTTP " + std::to_string(r.status) + " " + r.error};
            return std::make_shared<const std::vector<std::uint8_t>>(std::move(r.body));
        };
        const auto finish = [&](Clock::time_point due, bool failed) {   // no mesh to hand over
            std::lock_guard<std::mutex> l(mutex);
            Entry& e = store[job.id];
            e.work = Work::None; e.failed = failed; e.dueAt = due; dirty = true;
        };
        const auto t0 = Clock::now();
        try {
            TrafficSource src;
            {
                std::lock_guard<std::mutex> l(trafficMutex);
                if (const auto it = trafficSources.find(key); it != trafficSources.end()) src = it->second;
            }
            const auto serves = [&](const apple::Tileset& set) {
                int z; std::uint32_t x, y;
                return apple::resourceTile(set, key.z, key.x, key.y, z, x, y) && z == key.z;
            };
            const bool known = src.skeleton != nullptr;
            if (!known) {
                src.raised = serves(svc->detail) && serves(svc->geolines) && detailGround(*svc, key) == 1;   // the daVinciRoads rule
                src.skeleton = get(svc->skeleton, key);
                src.roads = get(src.raised ? svc->geolines : svc->roads, key);
            }
            const int lz = key.z >= 12 ? 12 : 8;
            const TileKey up{lz, key.x >> (key.z - lz), key.y >> (key.z - lz)};
            LiveSpeeds live;
            {
                std::lock_guard<std::mutex> gate(trafficLiveGate);
                { std::lock_guard<std::mutex> l(trafficMutex); if (const auto it = trafficLive.find(up); it != trafficLive.end()) live = it->second; }
                if (!live.raw || Clock::now() - live.at >= kTrafficLife) {
                    live = {get(svc->traffic, up), Clock::now()};
                    std::lock_guard<std::mutex> l(trafficMutex);
                    for (auto it = trafficLive.begin(); it != trafficLive.end();) it = live.at - it->second.at >= kTrafficLife ? trafficLive.erase(it) : std::next(it);
                    trafficLive[up] = live;
                }
            }
            auto strokes = traffic::join(decodeVectorTile(src.roads->data(), src.roads->size(), unsigned(key.z)).lines, *src.skeleton, *live.raw);
            // The skeleton counts roads in the style-20 tile; style 66 has the same list at zoom 14-15 (checked) but not at 12.
            if (!known && src.raised && strokes.misfits * 10 > strokes.list.size()) {
                diag::log("traffic %d/%u/%u: %zu pieces do not fit the raised roads, using the flat ones", key.z, key.x, key.y, strokes.misfits);
                src.raised = false;
                src.roads = get(svc->roads, key);
                strokes = traffic::join(decodeVectorTile(src.roads->data(), src.roads->size(), unsigned(key.z)).lines, *src.skeleton, *live.raw);
            }
            if (!strokes.readable) throw Stop{false, "traffic tile not readable"};
            {
                static std::uint64_t uses = 0;   // under trafficMutex
                std::lock_guard<std::mutex> l(trafficMutex);
                src.used = ++uses;
                trafficSources[key] = src;
                while (trafficSources.size() > kTrafficSources)
                    trafficSources.erase(std::min_element(trafficSources.begin(), trafficSources.end(), [](const auto& a, const auto& b) { return a.second.used < b.second.used; }));
            }
            std::vector<float> side;
            const auto runs = traffic::runs(strokes, side);
            const std::vector<float> level(strokes.z.empty() ? side.size() : 0, 0.f);
            auto mesh = std::make_shared<TileMesh>(buildOffsetStrokeMesh(kTrafficLayer, styles, strokes.xy, strokes.z.empty() ? level : strokes.z, side, runs));
            bool readable = false;
            auto incidents = traffic::incidents(*live.raw, key, *styles, readable);
            if (!readable) diag::log("ERROR traffic incidents not readable %d/%u/%u bytes=%zu", key.z, key.x, key.y, live.raw->size());
            const std::size_t incidentCount = incidents.size();
            if (incidentCount) {
                float points = 0;
                for (const auto& i : incidents) for (const auto size : i.size) if (size) incidentPicture(i.kind, size, float(camera.snapshot().density), points);   // made here, not on the render thread
                auto own = std::make_shared<MeshStyle>(*mesh->style);
                own->incidents = std::move(incidents);
                mesh->style = std::move(own);
            }
            const int zoom = [] { const CameraState s = camera.snapshot(); return styleZoom(s.zoom + s.zoomShift); }();
            auto styled = traffic::style(*mesh->style, zoom);
            diag::log("traffic tile %d/%u/%u lines=%zu misfits=%zu raised=%d drawn looks=%zu zoom=%d speeds age=%.0fs refresh=%d ms=%.0f incidents=%zu", key.z, key.x, key.y,
                      strokes.list.size(), strokes.misfits, strokes.z.empty() ? 0 : 1, styled.batches.size(), zoom,
                      std::chrono::duration<double>(Clock::now() - live.at).count(), known ? 1 : 0, msSince(t0), incidentCount);
            {
                std::lock_guard<std::mutex> l(mutex);
                store[job.id].dueAt = live.at + kTrafficLife;
                auto style = mesh->style;
                built.push_back({job.id, Work::Build, std::move(mesh), std::move(style), zoom, std::move(styled.batches), true});
                dirty = true;
            }
        } catch (const Stop& s) {
            if (!s.why.empty()) diag::log("%s", s.why.c_str());
            if (s.refused) { std::lock_guard<std::mutex> l(mutex); manifestRefreshWanted = true; }
            finish(s.why.empty() ? Clock::time_point{} : Clock::now() + kTrafficRetry, !s.why.empty());
        } catch (const std::exception& ex) {
            diag::log("ERROR traffic %d/%u/%u: %s", key.z, key.x, key.y, ex.what());
            finish(Clock::now() + kTrafficRetry, true);
        }
        changed.notify_all();
    }
}
// ---- train and bus lines (owner item 9) ---------------------------------------------------------------------------------
// One style-37 tile, laid out for every zoom it is shown at (transit.hpp). The download stays in memory: when the ground height of more
// street tiles becomes known, the lines are built again on that ground without a new download.
std::mutex transitMutex;                             // the map below
struct TransitSource { Raw raw; std::uint64_t used = 0; };
std::map<TileKey, TransitSource> transitSources;
constexpr std::size_t kTransitSources = 64;          // OURS
void transitWorker() {
    pthread_setname_np(pthread_self(), "core-transit");
    for (;;) {
        TransitJob work;
        std::shared_ptr<const apple::Manifest> svc;
        std::shared_ptr<const style::Sheet> styles;
        {
            std::unique_lock<std::mutex> l(mutex);
            changed.wait(l, [] { return !transitJobs.empty() && service && sheet && !manifestRefreshWanted; });
            auto best = transitJobs.end();
            for (auto it = transitJobs.begin(); it != transitJobs.end();) {
                if (dropStale(it->job)) { Entry& e = store[it->job.id]; e.ground.clear(); e.line = kNoLine; it = transitJobs.erase(it); best = transitJobs.end(); it = transitJobs.begin(); continue; }
                if (best == transitJobs.end() || rankOf(it->job) < rankOf(best->job)) best = it;
                ++it;
            }
            if (best == transitJobs.end()) continue;
            work = std::move(*best); transitJobs.erase(best);
            svc = service; styles = sheet;
        }
        const TileId id = work.job.id;
        const auto fail = [&](bool failed) {   // no mesh to hand over
            std::lock_guard<std::mutex> l(mutex);
            Entry& e = store[id];
            e.work = Work::None; e.failed = failed; e.ground.clear(); e.line = kNoLine; e.dueAt = Clock::now() + kTrafficRetry; dirty = true;
        };
        const auto t0 = Clock::now();
        try {
            Raw raw;
            static std::uint64_t uses = 0;   // under transitMutex
            { std::lock_guard<std::mutex> l(transitMutex); if (const auto it = transitSources.find(id.key); it != transitSources.end()) { raw = it->second.raw; it->second.used = ++uses; } }
            const bool known = raw != nullptr;
            if (!known) {
                const auto request = apple::tileRequest(svc->transit, id.key.z, int(id.key.x), int(id.key.y));
                char what[64];
                std::snprintf(what, sizeof what, "transit %d/%u/%u style %d", id.key.z, id.key.x, id.key.y, svc->transit.style);
                auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, [id] {
                    if (!transitOn.load()) return true;
                    std::lock_guard<std::mutex> l(mutex);
                    const auto it = store.find(id);
                    return id.revision != serviceRevision || it == store.end() || it->second.lastWanted + 2 < renderFrame;
                });
                if (r.cancelled) { fail(false); changed.notify_all(); continue; }
                if (r.status != 200) {
                    diag::log("%s HTTP %ld %s", what, r.status, r.error.c_str());
                    if (refusedStatus(r.status)) { std::lock_guard<std::mutex> l(mutex); manifestRefreshWanted = true; }
                    fail(true); changed.notify_all(); continue;
                }
                raw = std::make_shared<const std::vector<std::uint8_t>>(std::move(r.body));
                std::lock_guard<std::mutex> l(transitMutex);
                transitSources[id.key] = {raw, ++uses};
                while (transitSources.size() > kTransitSources)
                    transitSources.erase(std::min_element(transitSources.begin(), transitSources.end(), [](const auto& a, const auto& b) { return a.second.used < b.second.used; }));
            }
            transit::Stats stats;
            auto mesh = std::make_shared<TileMesh>(transit::build(*raw, id.key, styles, work.ground, work.line, [](std::uint32_t type, const std::string& text, std::uint32_t argb) {
                try { return badgePicture(type, text, argb, camera.snapshot().density); }
                catch (const std::exception& e) { diag::log("transit badge %u '%s' failed: %s", type, text.c_str(), e.what()); return std::shared_ptr<const Picture>(); }   // the lines still show
            }, stats));
            const int zoom = [] { const CameraState s = camera.snapshot(); return styleZoom(s.zoom + s.zoomShift); }();
            auto styled = transit::style(*mesh->style, zoom);
            diag::log("transit tile %d/%u/%u bytes=%zu readable=%d curves=%d lines=%zu unstyled=%zu strips=%zu looks=%zu zoom=%d ground tiles=%zu raised points=%zu gpu=%zuKB again=%d ms=%.0f stations=%zu without dots=%zu marks=%zu badge rows=%zu badges without art=%zu transfers=%zu names=%zu signs=%zu line picked=%d",
                      id.key.z, id.key.x, id.key.y, raw->size(), stats.readable ? 1 : 0, stats.curves ? 1 : 0, stats.lines, stats.unstyled, stats.strips, styled.batches.size(), zoom,
                      work.ground.size(), stats.raised, mesh->gpuBytes() >> 10, known ? 1 : 0, msSince(t0), stats.stations, stats.plain, mesh->style->stations.size(), stats.rows, stats.noPicture, stats.transfers, stats.names, stats.signs, work.line ? 1 : 0);
            {
                std::lock_guard<std::mutex> l(mutex);
                auto style = mesh->style;
                built.push_back({id, Work::Build, std::move(mesh), std::move(style), zoom, std::move(styled.batches), true});
                dirty = true;
            }
        } catch (const std::exception& ex) {
            diag::log("ERROR transit %d/%u/%u: %s", id.key.z, id.key.x, id.key.y, ex.what());
            fail(true);
        }
        changed.notify_all();
    }
}
// ---- house numbers (owner 2026-12-25) ------------------------------------------------------------------------------------
// One building tile: the saved numbers, or the buildings of Apple's tile and Apple's address lookup for them (house_numbers.hpp).
void numbersWorker() {
    pthread_setname_np(pthread_self(), "core-numbers");
    for (;;) {
        TileId id;
        std::shared_ptr<const apple::Manifest> svc;
        std::shared_ptr<const style::Sheet> styles;
        {
            std::unique_lock<std::mutex> l(mutex);
            changed.wait(l, [] { return !numberJobs.empty() && service && sheet && !manifestRefreshWanted; });
            const auto next = takeBestJob(numberJobs, dropStale, rankOf);
            if (!next) continue;
            id = next->id; svc = service; styles = sheet;
        }
        const auto unwanted = [id] {
            std::lock_guard<std::mutex> l(mutex);
            const auto it = store.find(id);
            return id.revision != serviceRevision || it == store.end() || it->second.lastWanted + 2 < renderFrame;
        };
        const auto fail = [&](bool failed) {
            std::lock_guard<std::mutex> l(mutex);
            Entry& e = store[id];
            e.work = Work::None; e.failed = failed; e.dueAt = Clock::now() + kNumberRetry; dirty = true;
        };
        const auto t0 = Clock::now();
        try {
            const std::string path = builtPath(id, *svc, false);
            std::vector<numbers::Spot> spots;
            const bool saved = !path.empty() && numbers::load(readWholeFile(path), spots);
            std::size_t asked = 0;
            if (!saved) {
                char what[64];
                std::snprintf(what, sizeof what, "numbers %d/%u/%u", id.key.z, id.key.x, id.key.y);
                const auto request = apple::tileRequest(svc->buildings, id.key.z, int(id.key.x), int(id.key.y));
                const auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, unwanted);
                if (r.cancelled) { fail(false); changed.notify_all(); continue; }
                if (r.status != 200) {
                    if (refusedStatus(r.status)) { std::lock_guard<std::mutex> l(mutex); manifestRefreshWanted = true; }
                    fail(true); changed.notify_all(); continue;
                }
                const auto chapter = readTileChapter(r.body.data(), r.body.size(), 142);
                const auto middles = chapter.empty() ? std::vector<std::array<float, 2>>{} : numbers::buildings(iosmaps::building_topology(chapter.data(), chapter.size()), id.key);
                asked = middles.size();
                bool stopped = false;
                const bool ok = numbers::find(middles, id.key, [&](const std::string& body) -> std::vector<std::uint8_t> {
                    if (unwanted()) { stopped = true; return {}; }
                    admit(what, 1);   // waits while the app is in the background
                    auto a = net::post("https://gsp-ssl.ls.apple.com/dispatcher.arpc", body, {{"User-Agent", "geod/1 CFNetwork/3826.400.120 Darwin/25.1.0"}, {"Content-Type", "application/x-www-form-urlencoded"}});
                    if (a.status != 200) { diag::log("%s address lookup HTTP %ld %s", what, a.status, a.error.c_str()); return {}; }
                    return std::move(a.body);
                }, spots);
                if (!ok) {
                    if (!stopped) diag::log("%s address lookup failed, %zu buildings", what, asked);
                    fail(!stopped); changed.notify_all(); continue;
                }
                writeWholeFile(path, numbers::save(spots));
            }
            auto mesh = std::make_shared<TileMesh>(numbers::build(spots, styles));
            const int zoom = [] { const CameraState s = camera.snapshot(); return styleZoom(s.zoom + s.zoomShift); }();
            auto styled = styleMesh(*mesh->style, zoom);
            diag::log("numbers tile %d/%u/%u saved=%d buildings=%zu numbers=%zu labels=%zu ms=%.0f", id.key.z, id.key.x, id.key.y, saved ? 1 : 0, asked, spots.size(),
                      mesh->style->labels.size(), msSince(t0));
            std::lock_guard<std::mutex> l(mutex);
            auto style = mesh->style;
            built.push_back({id, Work::Build, std::move(mesh), std::move(style), zoom, std::move(styled.batches), true});
            dirty = true;
        } catch (const std::exception& ex) {
            diag::log("ERROR numbers %d/%u/%u: %s", id.key.z, id.key.x, id.key.y, ex.what());
            fail(true);
        }
        changed.notify_all();
    }
}
bool daVinciRoads(const apple::Manifest& svc,const TileKey& cell,const CameraState& cam,bool globe){
    if(globe||sourceKeys(svc.detail,2,cell,cam).empty()||sourceKeys(svc.geolines,6,cell,cam).empty())return false;
    if(svc.detailCoverage.endpoint.empty())return true;   // manifest without style 61: older tile-presence rule
    return detailCoverageBit(svc,cell)==1;
}
// Purpose: adapt regional admission to the app's twelve resource layers, filtered by their manifest and feature gates.
// Invocation: demanded frame after uploads. Contract: ground/roads required, detail/buildings/POIs optional;
// this adapter is not the native83-type enumeration. Actual source coordinates, content revision,
// valid-empty residency and disjoint geographic clips survive sparse manifest LODs and retained coverage.
// Existing compositor owns fades; available optional content never blocks structural admission.
// Verification: captured-manifest/upload regression, stationary coverage and Actions UI tour.
void addPlaceItems(const TileKey& key,const CameraState& cam,const VkRenderer& renderer,const apple::Manifest& svc,
                   std::uint64_t revision,const std::vector<CoverageSource>& retained,std::vector<CoverageSource>& selected,
                   std::vector<VkRenderer::DrawItem>& items,Coverage& cov,bool globe,bool sphere) {
    std::array<std::vector<TileKey>,coverageLayers> wanted;
    // Layer 5 (globe latitude lines) is wanted only on the real globe.
    // Layer 1 (style-20 roads) or layer 6 (style-66 DaVinci roads), never both, per daVinciRoads.
    const auto planWith=[&](bool dv){
        for(std::uint8_t layer=0;layer<kMeshLayers;++layer){
            wanted[layer].clear();
            if((layer!=5||sphere)&&(layer!=kTrafficLayer||trafficOn.load())&&(layer!=kTransitLayer||transitOn.load())&&(layer!=kNumberLayer||numbersOn(cam))&&(layer!=kIndoorLayer||indoorShown.load())&&(layer!=kHeightLayer||heightsShown.load())&&(layer==1?!dv:layer==6?dv:true))
                wanted[layer]=sourceKeys(tilesetFor(svc,layer),layer,key,cam);
        }
        CoverageMask required;required.set(0);required.set(dv?6:1);
        return planCoverage(key,wanted,required,[&](const CoverageSource& source){
            return renderer.hasTile({source.layer,source.key,revision});},retained);
    };
    const bool dv=daVinciRoads(svc,key,cam,sphere);   // sphere = the real globe; the 3D-button view uses layer 6 too
    auto plan=planWith(dv);
    // Owner 2026-12-25 "Sometims tils flas": the globe and the street view use different roads. At the switch the new ones were not loaded yet, and
    // a square without its roads shows nothing at all, for 0.05-0.4 s (phone log: "exact -> blank ... on gpu=1"). The other roads stay until then.
    if(!plan.missing.empty()&&daVinciRoads(svc,key,cam,!sphere)!=dv){
        auto before=planWith(!dv);
        if(before.missing.empty())plan=std::move(before);
        else planWith(dv);   // `wanted` as chosen, for the counters below
    }
    for(const auto& p:plan.pieces){
        if(std::find(selected.begin(),selected.end(),p.source)==selected.end())selected.push_back(p.source);
        const TileId id{p.source.layer,p.source.key,revision};
        VkRenderer::DrawItem item{};item.id=id;item.family=p.family;item.region=p.region;
        tileTransform(cam,id.key,item.transform);tileScreenRect(cam,p.region,item.rect);
        // Globe (S1): flat screen rectangles do not apply; the item covers the screen and is drawn unclipped (OURS: a
        // coarse stand-in is drawn whole under its children; iOS cuts it with subtileClipMask, GLOBE_SPEC 20:45 answer 2).
        if(globe){item.rect[0]=0;item.rect[1]=cam.groundTop();item.rect[2]=cam.widthPx;item.rect[3]=cam.heightPx-cam.groundTop();}
        if(item.rect[0]>=item.rect[2]||item.rect[1]>=item.rect[3])continue;
        item.clip=!globe;items.push_back(item);
        const auto& demand=wanted[id.layer];
        if(std::find(demand.begin(),demand.end(),id.key)!=demand.end())++cov.exact;
        else if(id.key.z>key.z)++cov.descendants;else++cov.ancestorRegions;
    }
    cov.blankRegions+=plan.missing.size();
    cov.gaps.insert(cov.gaps.end(),plan.missing.begin(),plan.missing.end());
}
// Purpose: measure actual presented-source coverage, rather than counting a resident prefetched tile as displayed.
// Invocation: joint scene and drop/timing observations. Contract: disjoint logical rectangles, view-clipped demand.
// Verification: Actions exact/fallback/partial coverage and phone wanted-to-present decomposition.
Cover tileCoverage(const TileId& id,const CameraState& cam,const std::vector<VkRenderer::DrawItem>& items,bool globe) {
    float r[4];tileScreenRect(cam,id.key,r);r[0]=std::max(r[0],0.f);r[1]=std::max(r[1],cam.groundTop());
    r[2]=std::min(r[2],cam.widthPx);r[3]=std::min(r[3],cam.heightPx-cam.groundTop());
    if(globe){r[0]=0;r[1]=cam.groundTop();r[2]=cam.widthPx;r[3]=cam.heightPx-cam.groundTop();}   // items are full-screen on the globe
    const double area=std::max(0.f,r[2]-r[0])*double(std::max(0.f,r[3]-r[1]));double covered=0,exact=0;
    for(const auto& item:items)if(item.id.layer==id.layer){
        const double overlap=std::max(0.f,std::min(r[2],item.rect[2])-std::max(r[0],item.rect[0]))*
            double(std::max(0.f,std::min(r[3],item.rect[3])-std::max(r[1],item.rect[1])));
        covered+=overlap;if(item.id==id)exact+=overlap;
    }
    if(area>0&&exact>=area-0.5)return Cover::Exact;
    if(area>0&&covered>=area-0.5)return Cover::Fallback;
    return covered>0?Cover::Partial:Cover::Blank;
}
// Purpose: data tiles for the globe. The 512-unit data tile is the parent of each 256-unit selector tile
// (GLOBE_SPEC 20:45 answer 2); selector order (centre first) is kept and duplicates dropped.
// Invocation: planned frames in globe mode. Verification: globe_check selection gate + "globe mode" log line.
// relief: raised satellite mountains, whose heights decide which squares reach into the picture (null = none).
std::vector<TileKey> globeDataTiles(const globe::View& view, double ground, const SatRelief* relief) {
    std::vector<TileKey> out;
    std::function<void(const TileKey&, double&, double&)> bounds;
    if (relief) bounds = [relief](const TileKey& k, double& low, double& high) { relief->bounds(k, low, high); };
    for (const auto& k : globe::selectTiles(view, 25, ground, bounds)) {
        const TileKey p = k.z > 0 ? k.parent() : k;
        if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    }
    return out;
}

// Purpose: a key whose finished result already waits in a worker's *Built list (not yet uploaded by the render thread)
// is not built again. Without it the ground/landmark/satellite workers rebuilt a still-wanted key from disk every few
// ms until the next render iteration (emulator run 50212806964: sat 13/2411/3079 built 65x, ground 6/19/24 27x).
// Contract: caller holds `mutex`. Verification: "satellite built"/"ground built" counts per key in the auto-uploaded log.
template <class K, class V> bool arriving(const std::vector<std::pair<K, V>>& built, const K& key) {
    return std::any_of(built.begin(), built.end(), [&](const auto& b) { return b.first == key; });
}

// ---- globe ground (item 5, owner "do al" list, 2026-12-17) ---------------------------------------------------------
// Purpose: iOS DaVinci land/ocean colours on the globe (ground.hpp builds, ground_gpu.hpp draws). Style-58 ground tiles +
// their DvMt (style-60) material assets. OURS: one dedicated worker so ground never waits behind or delays map tiles; the
// raw tile and every DvMt asset are kept in cacheDir (trimDisk bounds them with everything else).
// Invocation: the render thread publishes groundWanted (keys a globe frame draws that are not on the GPU, centre first);
// groundWorker builds the first one that is neither busy nor failed and hands it back through groundBuilt; the render
// thread uploads it. Contract: all four containers guarded by `mutex`; a failed key is retried only after a new manifest.
// Verification: auto-uploaded "ground built/upload" log lines; colours checked on the host (hostcheck/ground_check.cpp).
// Satellite mode (setSatellite): style-7 imagery workers (satelliteWorker), guarded by `mutex` like the ground containers.
std::atomic<bool> satelliteMode{false};
bool hikingOn() { return (hikingWanted.load() || hikingPlace.load()) && !satelliteMode.load() && !transitOn.load(); }
// iOS: a place comes into focus from zoom 16 (VenueLogic::runBeforeLayout 0x1b6518588); the 0.2 below it is OURS, so that it does not flicker at the limit.
// Not with standing 3D buildings, which would cover the plan (the iPhone cuts them open; ours do not yet), not on a trip, in satellite or in Transit.
void updateIndoor(const CameraState& cam) {
    const double zoom = labelZoom(cam.zoom + cam.zoomShift);
    indoorShown = indoorWanted.load() && !satelliteMode.load() && !navLook.load() && !transitOn.load() && !cam.oblique && !(buildings3d.load() && cam.tilted()) &&
                  zoom >= (indoorShown.load() ? 15.8 : 16.0);
}
// Pole photos (style 91) share these containers and VkSatellite under TileKey{ground::kPoleKeyBase + face, x, y}: always the zoom-4
// cube cells x, y in {7, 8}, which exactly hold the photographed cap (style 7 levels stay < 64).
constexpr int kSatPoleZoom = 4;
std::vector<TileKey> satWanted;
std::set<TileKey> satBusy, satFailed, satEmpty;
std::vector<std::pair<TileKey, std::shared_ptr<const satellite::Image>>> satBuilt;
// Flyover (item 13c-S2): the Kotlin loader (FlyoverLoader.kt) waits for flyWanted (flyoverAwaitPlan), reports empty tiles
// (flyoverEmpty) and hands decoded tiles over (flyoverOffer -> flyBuilt, at most kFlyPendingBytes waiting); the render
// thread uploads them and rebuilds flyWanted every frame. All guarded by `mutex`.
std::vector<TileKey> flyWanted;
std::uint64_t flyPlanId = 0;
std::condition_variable flyPlanChanged, flyRoom;
std::set<TileKey> flyEmptySet;
std::deque<TileKey> flyEmptyOrder;
std::vector<std::shared_ptr<flyover::Tile>> flyBuilt;
std::size_t flyPendingBytes = 0;
bool flyFlush = false;             // a new Flyover version is out: drop every loaded Flyover tile once (mapUpdate)
constexpr std::size_t kFlyPendingBytes = 96u << 20;    // OURS: decoded tiles waiting for upload
constexpr std::size_t kFlyEmptyMax = 4096;             // OURS: remembered empty tiles (oldest dropped)
constexpr std::size_t kFlyGpuBudget = 400u << 20;      // LiveFlyover GPU_BUDGET_MB (owner-approved 2026-12-01)
std::vector<TileKey> groundWanted;
std::set<TileKey> groundBusy, groundFailed;
std::vector<std::pair<TileKey, std::shared_ptr<const ground::GroundTile>>> groundBuilt;
std::uint64_t groundRevision = 0;

std::vector<std::uint8_t> readWholeFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
}
void writeWholeFile(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    if (path.empty()) return;
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary);
        if (!out && cacheDir.size() && path.compare(0, cacheDir.size(), cacheDir) == 0) {
            // The cache folder can vanish while the app runs (see writeMeshFile in mesh.cpp): make it again, retry once.
            const auto p = cacheDir.find_last_of('/');
            if (p != std::string::npos && p > 0) mkdir(cacheDir.substr(0, p).c_str(), 0700);
            mkdir(cacheDir.c_str(), 0700);
            out.open(tmp, std::ios::binary);
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())); if (!out) return;
    }
    std::rename(tmp.c_str(), path.c_str());
}

// Item 8 of the 2026-12-21 list (phone CPH2583 logs): a fresh ground tile took 252 ms mean / 1.6 s max, of which the style-58
// download alone was 210 ms mean (p90 464, max 1522) and the build ~25 ms (disk-loaded p50 24 ms); one ground thread fetched
// every tile and DvMt asset one after another. iOS sets no app-level cap on concurrent tile requests
// (GeoServicesConfig_MaxConcurrentTileRequests default 0, see kFetchThreads), so kGroundThreads workers now share the queue.
// OURS (labelled): the count 3. The DvMt caches below are shared by those workers under groundAssetMutex (never held over
// a download); GroundTile keeps no Material pointers, and each build holds shared_ptrs to the materials it used.
std::mutex groundAssetMutex;
std::map<std::uint64_t, std::shared_ptr<const std::vector<std::uint8_t>>> groundAssets;            // DvMt bytes by id (this manifest version)
std::map<std::pair<std::uint64_t, int>, std::shared_ptr<const ground::Material>> groundResolved;   // (id, zoom)
std::string groundAssetVersion;

void groundWorker() {
    pthread_setname_np(pthread_self(), "core-ground");
    for (;;) {
        TileKey key;
        std::shared_ptr<const apple::Manifest> svc;
        {
            std::unique_lock<std::mutex> l(mutex);
            const auto next = [&]() -> const TileKey* {
                for (const auto& k : groundWanted) if (!groundBusy.count(k) && !groundFailed.count(k) && !arriving(groundBuilt, k)) return &k;
                return nullptr;
            };
            changed.wait(l, [&] { return service && !manifestRefreshWanted && next(); });
            key = *next();
            groundBusy.insert(key);
            svc = service;
        }
        const auto t0 = Clock::now();
        const auto wanted = [key] {
            std::lock_guard<std::mutex> l(mutex);
            return std::find(groundWanted.begin(), groundWanted.end(), key) != groundWanted.end();
        };
        try {
            const bool pole = key.z >= ground::kPoleKeyBase;
            const int face = key.z - ground::kPoleKeyBase;
            if ((pole ? svc->poles.endpoint.empty() : svc->detail.endpoint.empty()) || svc->materials.endpoint.empty())
                throw ground::Error(pole ? "manifest without style 79/60" : "manifest without style 58/60");
            const std::string assetVersion = svc->materials.version;
            {
                std::lock_guard<std::mutex> al(groundAssetMutex);
                if (groundAssetVersion != assetVersion) { groundAssets.clear(); groundResolved.clear(); groundAssetVersion = assetVersion; }
            }
            char name[160];
            if (pole) std::snprintf(name, sizeof name, "/pole-%s-%d-%u-%u.vmp4", svc->poles.version.c_str(), face, key.x, key.y);
            else std::snprintf(name, sizeof name, "/ground-%s-%d-%u-%u.vmp4", svc->detail.version.c_str(), key.z, key.x, key.y);
            const std::string tilePath = cacheDir.empty() ? std::string() : cacheDir + name;
            std::vector<std::uint8_t> raw = tilePath.empty() ? std::vector<std::uint8_t>() : readWholeFile(tilePath);
            bool fromDisk = !raw.empty();
            if (raw.empty()) {
                const auto request = pole ? apple::poleRequest(svc->poles, face, static_cast<int>(key.x), static_cast<int>(key.y))
                                          : apple::tileRequest(svc->detail, key.z, static_cast<int>(key.x), static_cast<int>(key.y));
                char what[64];
                if (pole) std::snprintf(what, sizeof what, "pole face %d 3/%u/%u style 79", face, key.x, key.y);
                else std::snprintf(what, sizeof what, "ground %d/%u/%u style 58", key.z, key.x, key.y);
                auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, [&] { return !wanted(); });
                if (r.cancelled) { std::lock_guard<std::mutex> l(mutex); groundBusy.erase(key); continue; }
                if (r.status != 200) throw ground::Error("tile HTTP " + std::to_string(r.status) + " " + r.error);
                raw = std::move(r.body);
                writeWholeFile(tilePath, raw);
            } else {
                utimensat(AT_FDCWD, tilePath.c_str(), nullptr, 0);   // LRU order for trimDisk
            }
            std::size_t fetched = 0, failedAssets = 0;
            for (const auto id : ground::groundMaterialIds(raw.data(), raw.size())) {
                {
                    std::lock_guard<std::mutex> al(groundAssetMutex);
                    if (groundAssets.count(id)) continue;
                }
                char asset[160];
                std::snprintf(asset, sizeof asset, "/dvmt-%s-%016llx.bin", assetVersion.c_str(), static_cast<unsigned long long>(id));
                const std::string assetPath = cacheDir.empty() ? std::string() : cacheDir + asset;
                std::vector<std::uint8_t> bytes = assetPath.empty() ? std::vector<std::uint8_t>() : readWholeFile(assetPath);
                if (bytes.empty()) {
                    const auto request = apple::materialRequest(*svc, id);
                    char what[64]; std::snprintf(what, sizeof what, "dvmt %016llx", static_cast<unsigned long long>(id));
                    auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, [&] { return !wanted(); });
                    if (r.cancelled) break;
                    if (r.status == 200) {
                        bytes = ground::gunzipIfNeeded(std::move(r.body));
                        if (bytes.size() >= 4 && std::memcmp(bytes.data(), "DvMt", 4) == 0) { writeWholeFile(assetPath, bytes); ++fetched; }
                        else { diag::log("ground dvmt %016llx not a DvMt body (%zu bytes)", static_cast<unsigned long long>(id), bytes.size()); bytes.clear(); }
                    } else diag::log("ground dvmt %016llx HTTP %ld %s", static_cast<unsigned long long>(id), r.status, r.error.c_str());
                }
                if (bytes.empty()) { ++failedAssets; continue; }   // missing material: skipped like an unloaded one
                std::lock_guard<std::mutex> al(groundAssetMutex);
                if (groundAssetVersion == assetVersion)
                    groundAssets.emplace(id, std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes)));
            }
            if (!wanted()) { std::lock_guard<std::mutex> l(mutex); groundBusy.erase(key); continue; }
            // OURS: DvMt zoom ranges read at the data tile level (~ the style zoom on the globe); caps are level 3.
            const int zoom = pole ? 3 : key.z;
            std::vector<std::shared_ptr<const ground::Material>> used;   // keeps this build's materials alive past a cache clear
            const auto materialFor = [&](std::uint64_t id) -> const ground::Material* {
                std::shared_ptr<const std::vector<std::uint8_t>> bytes;
                std::shared_ptr<const ground::Material> m;
                {
                    std::lock_guard<std::mutex> al(groundAssetMutex);
                    if (const auto r = groundResolved.find({id, zoom}); r != groundResolved.end()) m = r->second;
                    else if (const auto b = groundAssets.find(id); b != groundAssets.end()) bytes = b->second;
                    else return nullptr;
                }
                if (!m) {   // resolve outside the lock; throws like before (the tile then fails)
                    m = std::make_shared<const ground::Material>(ground::resolve(bytes->data(), bytes->size(), ground::kGlobeClient, zoom));
                    std::lock_guard<std::mutex> al(groundAssetMutex);
                    if (groundAssetVersion == assetVersion) m = groundResolved.emplace(std::make_pair(id, zoom), m).first->second;
                }
                used.push_back(m);
                return m.get();
            };
            auto tile = std::make_shared<ground::GroundTile>(pole ? ground::buildPoleTile(raw.data(), raw.size(), face, int(key.x), int(key.y), materialFor)
                                                                  : ground::buildGroundTile(raw.data(), raw.size(), materialFor));
            diag::log("ground built %s%d/%u/%u disk=%d bytes=%zu draws=%zu vertices=%zu depthVertices=%zu raster=%dx%d climate=%dx%d palette=%dx%d ramp=%d missingMaterials=%zu dvmtFetched=%zu dvmtFailed=%zu skippedDirect=%zu gpuBytes=%zu ms=%.0f",
                      pole ? "pole face " : "", pole ? face : key.z, key.x, key.y, fromDisk ? 1 : 0, raw.size(), tile->draws.size(),
                      pole ? tile->poleVertices.size() : tile->vertices.size(), tile->depthVertices,
                      tile->rasterW, tile->rasterH, tile->climateW, tile->climateH, tile->paletteW, tile->paletteH, tile->hasRamp ? 1 : 0,
                      tile->missingMaterials, fetched, failedAssets, tile->skippedDirect, tile->gpuBytes(), msSince(t0));
            {
                std::lock_guard<std::mutex> l(mutex);
                groundBuilt.emplace_back(key, std::move(tile));
                groundBusy.erase(key);
                dirty = true;
            }
            changed.notify_all();
        } catch (const std::exception& ex) {
            diag::log("ERROR ground %d/%u/%u: %s", key.z, key.x, key.y, ex.what());
            std::lock_guard<std::mutex> l(mutex);
            groundBusy.erase(key);
            groundFailed.insert(key);
        }
    }
}

// ---- 3D landmarks (item 13, owner 2026-12-17 "col buildins in 3d") ----------------------------------------------------
// Purpose: build each (DVas asset, material map) a tilted frame places (style-73 ch147, vk_renderer landmark pass) into a
// drawable landmark::Model: style-59 model + its bound style-60 DvMt materials (colour + ASTC texture 0), all cached in
// cacheDir (dvmt files shared with the ground worker). Same structure as groundWorker; one worker, newest wanted first.
// Verification: host probe on CN Tower / Statue of Liberty (tmp/landmarks/run/lm_probe); "landmark built/upload" log lines.
std::vector<std::pair<std::uint64_t, std::uint64_t>> landmarkWanted;
std::set<std::pair<std::uint64_t, std::uint64_t>> landmarkBusy, landmarkFailed;
std::vector<std::pair<std::pair<std::uint64_t, std::uint64_t>, std::shared_ptr<const landmark::Model>>> landmarkBuilt;

void landmarkWorker() {
    pthread_setname_np(pthread_self(), "core-landmark");
    for (;;) {
        std::pair<std::uint64_t, std::uint64_t> key;
        std::shared_ptr<const apple::Manifest> svc;
        {
            std::unique_lock<std::mutex> l(mutex);
            const auto next = [&]() -> const std::pair<std::uint64_t, std::uint64_t>* {
                for (const auto& k : landmarkWanted) if (!landmarkBusy.count(k) && !landmarkFailed.count(k) && !arriving(landmarkBuilt, k)) return &k;
                return nullptr;
            };
            changed.wait(l, [&] { return service && !manifestRefreshWanted && next(); });
            key = *next();
            landmarkBusy.insert(key);
            svc = service;
        }
        const auto t0 = Clock::now();
        const auto wanted = [key] {
            std::lock_guard<std::mutex> l(mutex);
            return std::find(landmarkWanted.begin(), landmarkWanted.end(), key) != landmarkWanted.end();
        };
        std::size_t fetched = 0;
        try {
            if (svc->models.endpoint.empty() || svc->materials.endpoint.empty()) throw ground::Error("manifest without style 59/60");
            // One asset (model or DvMt): disk cache, else signed GET, gunzipped, written back. Empty = cancelled.
            const auto asset = [&](bool model, std::uint64_t id) -> std::vector<std::uint8_t> {
                char name[160];
                std::snprintf(name, sizeof name, model ? "/lmodel-%s-%016llx.bin" : "/dvmt-%s-%016llx.bin",
                              (model ? svc->models.version : svc->materials.version).c_str(), static_cast<unsigned long long>(id));
                const std::string path = cacheDir.empty() ? std::string() : cacheDir + name;
                std::vector<std::uint8_t> bytes = path.empty() ? std::vector<std::uint8_t>() : readWholeFile(path);
                if (!bytes.empty()) { utimensat(AT_FDCWD, path.c_str(), nullptr, 0); return bytes; }
                const auto request = model ? apple::modelRequest(*svc, id) : apple::materialRequest(*svc, id);
                char what[64]; std::snprintf(what, sizeof what, "%s %016llx", model ? "dvas" : "dvmt", static_cast<unsigned long long>(id));
                auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, [&] { return !wanted(); });
                if (r.cancelled) return {};
                if (r.status != 200) throw ground::Error(std::string(what) + " HTTP " + std::to_string(r.status) + " " + r.error);
                bytes = ground::gunzipIfNeeded(std::move(r.body));
                if (bytes.size() < 4 || std::memcmp(bytes.data(), model ? "DVas" : "DvMt", 4) != 0) throw ground::Error(std::string(what) + " bad body");
                writeWholeFile(path, bytes);
                ++fetched;
                return bytes;
            };
            const auto modelBytes = asset(true, key.first);
            if (modelBytes.empty()) { std::lock_guard<std::mutex> l(mutex); landmarkBusy.erase(key); continue; }
            const auto model = iosmaps::decode_dvas(modelBytes.data(), modelBytes.size());
            const auto mapId = landmark::mapOf(key.second);   // trees carry their level of detail in the key (landmark.hpp)
            const auto ids = landmark::modelMaterials(model, mapId);
            std::vector<std::uint32_t> argb;
            std::vector<std::vector<std::uint8_t>> textures;
            bool cancelled = false;
            for (const auto id : ids) {
                const auto bytes = asset(false, id);
                if (bytes.empty()) { cancelled = true; break; }
                auto tex = landmark::firstTexture(bytes);
                // OURS (old test app): textured parts without a key-8 colour are white, untextured grey.
                argb.push_back(landmark::baseColour(bytes, 16, tex.empty() ? 0xff808080u : 0xffffffffu));
                textures.push_back(std::move(tex));
            }
            if (cancelled) { std::lock_guard<std::mutex> l(mutex); landmarkBusy.erase(key); continue; }
            auto built = std::make_shared<landmark::Model>(landmark::buildModel(model, mapId, ids, argb, std::move(textures),
                                                                                   landmark::lodOf(key.second)));
            diag::log("landmark built %016llx/%016llx parts=%zu textured=%zu verts=%zu atlas=%dx%d gpuBytes=%zu fetched=%zu ms=%.0f",
                      static_cast<unsigned long long>(key.first), static_cast<unsigned long long>(key.second), built->parts, built->textured,
                      built->vertices.size(), built->atlasW, built->atlasH, built->gpuBytes(), fetched, msSince(t0));
            {
                std::lock_guard<std::mutex> l(mutex);
                landmarkBuilt.emplace_back(key, std::move(built));
                landmarkBusy.erase(key);
                dirty = true;
            }
            changed.notify_all();
        } catch (const std::exception& ex) {
            diag::log("ERROR landmark %016llx/%016llx: %s", static_cast<unsigned long long>(key.first),
                      static_cast<unsigned long long>(key.second), ex.what());
            std::lock_guard<std::mutex> l(mutex);
            landmarkBusy.erase(key);
            landmarkFailed.insert(key);
        }
    }
}

// ---- satellite mode imagery (Apple style 7) -----------------------------------------------------------------------------
// Purpose: fetch + decode each style-7 tile the render thread wants (satWanted, centre first). Cache: cacheDir/sat-<ver>-z-x-y.bin
// (raw body). A 4-byte body (or HTTP 204/404, OURS) is EMPTY: recorded in satEmpty so the tile draws its parent's image.
// Verification: host probe of the signed request (tmp/satprobe: HTTP 200, JPEG 512 x 512); "satellite built/empty" log lines.
void satelliteWorker() {
    pthread_setname_np(pthread_self(), "core-satellite");
    for (;;) {
        TileKey key;
        std::shared_ptr<const apple::Manifest> svc;
        {
            std::unique_lock<std::mutex> l(mutex);
            const auto next = [&]() -> const TileKey* {
                for (const auto& k : satWanted) if (!satBusy.count(k) && !satFailed.count(k) && !satEmpty.count(k) && !arriving(satBuilt, k)) return &k;
                return nullptr;
            };
            changed.wait(l, [&] { return service && !manifestRefreshWanted && next(); });
            key = *next();
            satBusy.insert(key);
            svc = service;
        }
        const auto t0 = Clock::now();
        const auto wanted = [key] {
            std::lock_guard<std::mutex> l(mutex);
            return std::find(satWanted.begin(), satWanted.end(), key) != satWanted.end();
        };
        const bool shade = key.z >= satellite::kShadeKeyBase;   // shaded ground (style 83) of the map square key.z - kShadeKeyBase, hiking map
        const bool heights = !shade && key.z >= satellite::kHeightKeyBase;   // height tile (style 92) of the map square key.z - kHeightKeyBase
        const bool night = !shade && !heights && key.z >= satellite::kNightKeyBase;   // city lights (style 33) of the map square key.z - kNightKeyBase
        const int face = !shade && !heights && !night && key.z >= ground::kPoleKeyBase ? key.z - ground::kPoleKeyBase : 0;   // 2 / 5 = a pole photo, 0 = style 7
        try {
            char name[160];
            if (face) std::snprintf(name, sizeof name, "/satp-%s-%d-%u-%u.bin", svc->satellitePoles.version.c_str(), face, key.x, key.y);
            else if (shade) std::snprintf(name, sizeof name, "/shade-%s-%d-%u-%u.bin", svc->hillshade.version.c_str(), key.z - satellite::kShadeKeyBase, key.x, key.y);
            else if (heights) std::snprintf(name, sizeof name, "/sath-%s-%d-%u-%u.bin", svc->satelliteHeights.version.c_str(), key.z - satellite::kHeightKeyBase, key.x, key.y);
            else if (night) std::snprintf(name, sizeof name, "/satn-%s-%d-%u-%u.bin", svc->satelliteNight.version.c_str(), key.z - satellite::kNightKeyBase, key.x, key.y);
            else std::snprintf(name, sizeof name, "/sat-%s-%d-%u-%u.bin", svc->satellite.version.c_str(), key.z, key.x, key.y);
            const std::string path = cacheDir.empty() ? std::string() : cacheDir + name;
            std::vector<std::uint8_t> raw = path.empty() ? std::vector<std::uint8_t>() : readWholeFile(path);
            const bool fromDisk = !raw.empty();
            if (raw.empty()) {
                const auto request = face ? apple::satellitePoleRequest(*svc, face, kSatPoleZoom, key.x, key.y)
                                   : shade ? apple::tileRequest(svc->hillshade, key.z - satellite::kShadeKeyBase, int(key.x), int(key.y))
                                   : heights ? apple::satelliteHeightRequest(*svc, key.z - satellite::kHeightKeyBase, key.x, key.y)
                                   : night ? apple::satelliteNightRequest(*svc, key.z - satellite::kNightKeyBase, key.x, key.y)
                                          : apple::satelliteRequest(*svc, key.z, key.x, key.y);
                char what[64]; std::snprintf(what, sizeof what, "satellite %d/%u/%u", key.z, key.x, key.y);
                auto r = getWithRetry(request.url, request.headers, what, kTileRefusalsBeforeNewManifest, [&] { return !wanted(); });
                if (r.cancelled) { std::lock_guard<std::mutex> l(mutex); satBusy.erase(key); continue; }
                if (r.status == 204 || r.status == 404) raw.assign(4, 0);   // OURS: no imagery here = EMPTY
                else if (r.status != 200) throw std::runtime_error("HTTP " + std::to_string(r.status) + " " + r.error);
                else raw = heights ? ground::gunzipIfNeeded(std::move(r.body)) : std::move(r.body);
                if (heights && raw.size() < 4) raw.assign(4, 0);   // no heights at this zoom here: a coarser tile covers it
                writeWholeFile(path, raw);
            } else utimensat(AT_FDCWD, path.c_str(), nullptr, 0);
            auto image = std::make_shared<satellite::Image>();
            if (shade) {
                auto picture = raw.size() > 4 ? hiking::shade(raw) : hiking::Shade{};
                if (picture.width && picture.block != 8) throw std::runtime_error("shaded ground: ASTC blocks of " + std::to_string(picture.block));
                image->empty = picture.width == 0;
                image->width = int(picture.width); image->height = int(picture.height); image->block = 8; image->rgba = std::move(picture.astc);
            } else if (heights) {
                auto metres = std::make_shared<HeightRaster>(decodeHeightTile(raw.data(), raw.size()));
                image->empty = metres->width == 0;
                if (!image->empty) {
                    diag::log("satellite heights %d/%u/%u %.0f..%.0f m", key.z - satellite::kHeightKeyBase, key.x, key.y, metres->low, metres->high);
                    image->width = int(metres->width); image->height = int(metres->height);
                    image->heights = std::move(metres);
                }
            } else *image = satellite::decode(raw.data(), raw.size());
            if (image->empty) {
                diag::log("satellite empty %d/%u/%u disk=%d", key.z, key.x, key.y, fromDisk ? 1 : 0);
                std::lock_guard<std::mutex> l(mutex);
                satEmpty.insert(key); satBusy.erase(key); dirty = true;
                changed.notify_all();
                continue;
            }
            diag::log("satellite built %d/%u/%u %dx%d bytes=%zu disk=%d ms=%.0f", key.z, key.x, key.y, image->width, image->height,
                      raw.size(), fromDisk ? 1 : 0, msSince(t0));
            {
                std::lock_guard<std::mutex> l(mutex);
                satBuilt.emplace_back(key, std::move(image));
                satBusy.erase(key);
                dirty = true;
            }
            changed.notify_all();
        } catch (const std::exception& ex) {
            diag::log("ERROR satellite %d/%u/%u: %s", key.z, key.x, key.y, ex.what());
            std::lock_guard<std::mutex> l(mutex);
            satBusy.erase(key);
            satFailed.insert(key);
        }
    }
}

// ---- process diagnostics (once a second / every 5 s on the render thread) -------------------------------------------
double processCpuSeconds() {   // user + system CPU of all threads, /proc/self/stat fields 14 + 15
    std::ifstream in("/proc/self/stat");
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto close = s.rfind(')');
    if (close == std::string::npos) return 0;
    std::istringstream rest(s.substr(close + 2));
    std::string field;
    unsigned long long utime = 0, stime = 0;
    for (int i = 3; i <= 15 && rest >> field; ++i) {
        if (i == 14) utime = std::strtoull(field.c_str(), nullptr, 10);
        if (i == 15) stime = std::strtoull(field.c_str(), nullptr, 10);
    }
    const long tick = sysconf(_SC_CLK_TCK);
    return tick > 0 ? static_cast<double>(utime + stime) / tick : 0;
}
double rssMb() {
    std::ifstream in("/proc/self/statm");
    unsigned long long size = 0, resident = 0;
    in >> size >> resident;
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / 1048576.0;
}
// CPU % per thread name over the interval (summed per name), top 8: shows unexpected work (e.g. a busy worker heating the phone).
std::string threadCpu(std::map<int, double>& last, double seconds) {
    std::map<std::string, double> byName;
    std::map<int, double> now;
    const long tick = sysconf(_SC_CLK_TCK);
    if (DIR* dir = opendir("/proc/self/task")) {
        while (const dirent* e = readdir(dir)) {
            const int tid = std::atoi(e->d_name);
            if (tid <= 0) continue;
            const std::string base = std::string("/proc/self/task/") + e->d_name;
            std::ifstream statIn(base + "/stat");
            std::string s((std::istreambuf_iterator<char>(statIn)), std::istreambuf_iterator<char>());
            const auto open = s.find('('), close = s.rfind(')');
            if (open == std::string::npos || close == std::string::npos || close < open) continue;
            const std::string name = s.substr(open + 1, close - open - 1);
            std::istringstream rest(s.substr(close + 2));
            std::string field;
            unsigned long long ut = 0, st = 0;
            for (int i = 3; i <= 15 && rest >> field; ++i) {
                if (i == 14) ut = std::strtoull(field.c_str(), nullptr, 10);
                if (i == 15) st = std::strtoull(field.c_str(), nullptr, 10);
            }
            const double cpu = tick > 0 ? static_cast<double>(ut + st) / tick : 0;
            now[tid] = cpu;
            const auto prev = last.find(tid);
            if (prev != last.end() && seconds > 0) byName[name] += (cpu - prev->second) / seconds * 100.0;
        }
        closedir(dir);
    }
    last = std::move(now);
    std::vector<std::pair<double, std::string>> top;
    for (const auto& [name, pct] : byName) if (pct >= 0.5) top.push_back({pct, name});
    std::sort(top.rbegin(), top.rend());
    std::string out;
    for (std::size_t i = 0; i < top.size() && i < 8; ++i) {
        char t[64];
        std::snprintf(t, sizeof t, "%s%s=%.0f", out.empty() ? "" : " ", top[i].second.c_str(), top[i].first);
        out += t;
    }
    return out.empty() ? "idle" : out;
}
// Purpose: read platform thermal diagnostics on every supported Android12+ device.
// Invocation: existing five-second render summary. Contract: typed NDK API; acquire/release stay on the
// render owner, with null-manager failure reported as before. Verification: Actions startup/tour diagnostics.
struct Thermal {
    AThermalManager* manager = AThermal_acquireManager();
    ~Thermal() { if(manager) AThermal_releaseManager(manager); }
    int now() const { return manager ? int(AThermal_getCurrentThermalStatus(manager)) : -1; }
    float room() const { return manager ? AThermal_getThermalHeadroom(manager, 0) : -1.f; }
};

// Results the render thread cannot use (no renderer): their tiles go back to None and reload from disk when wanted again.
void releaseResults(std::deque<Built>& pending) {
    std::lock_guard<std::mutex> l(mutex);
    for (const auto& b : pending) {
        const auto it = store.find(b.id);
        if (it != store.end()) {
            it->second.work = Work::None;
            if (b.diskSaved) { it->second.raw.reset(); it->second.diskMiss = false; }
        }
    }
    pending.clear();
}

// Hands the labels shown now to placeAt() (taps) after a new label layout. Render thread, no lock held.
void publishLabelTaps(const VkRenderer& renderer) {
    static const VkRenderer* from = nullptr;
    static std::uint64_t seen = 0;
    if (from == &renderer && seen == renderer.labelLayouts()) return;
    from = &renderer; seen = renderer.labelLayouts();
    auto taps = renderer.labelTaps();
    std::lock_guard<std::mutex> l(mutex);
    labelTaps = std::move(taps);
    if (findPinned()) { dirty = true; changed.notify_all(); }
}
HiddenPlace hiddenPlace;   // render thread: its copy of pinnedHide
void renderLoop() {
    pthread_setname_np(pthread_self(), "core-render");
    std::unique_ptr<VkRenderer> renderer;
    int frames = 0;
    bool redraw = false;
    // Per-second frame statistics (charter rule 4 / plan: frame time logged on the emulator and the phone).
    std::vector<double> secondCpu, secondLoop;
    std::array<std::size_t, 3> secondDetailDraws{};
    std::array<double, 5> secondVkStages{};
    std::size_t secondFallbackMax = 0;
    auto secondStart = Clock::now();
    auto lastStatusAt = Clock::time_point{};
    bool loggedFirstTileFrame = false;
    // Build-once change 2026-12-10: results wait here and are uploaded within kUploadBudgetMs per frame; the drop detector
    // compares each wanted tile's coverage with the previous frame ("tile drop" = it was drawn exactly and now is not).
    std::deque<Built> pendingUploads;
    std::map<TileId, Cover> lastCover;
    std::set<TileId> lastEvicted;
    CameraState lastCam{};
    bool haveLastCam = false;
    Clock::time_point lastPresent{};
    double gapMax = 0;
    int hitches = 0, dropLogs = 0, slowLogs = 0;
    std::size_t secUploads = 0, secRestyled = 0, secEvicted = 0, secDrops = 0, secDropsStill = 0, secShown = 0, secBlankMax = 0;
    std::size_t secEvictFar = 0, secEvictBytes = 0;   // memory list item 1: far-tile vs budget drops, bytes freed
    double secUploadMs = 0, secWaitMax = 0;
    Coverage lastCov;
    FadeTotals fadeTotals; // session lifetime exceeds Surface/device replacement
    std::vector<VkRenderer::DrawItem> frameItems;
    static const std::vector<VkRenderer::DrawItem> kNoItems;   // satellite mode: no vector items (no copy of frameItems)
    bool refreshFadeScene=true;
    std::vector<CoverageSource> committedPlaces; // actual sources from the last successful presentation
    std::uint64_t committedRevision = 0;
    using Rect = std::array<double, 4>;
    std::vector<Rect> previousRects[kMeshLayers];
    double coveragePct[kMeshLayers] = {}, lostPixels = 0;
    std::size_t lastPending = 0;
    bool wasActive = false;
    int lastMarkingsPresented = -1;
    Thermal thermal;
    double lastCpuSeconds = processCpuSeconds();
    auto lastCpuAt = Clock::now();
    Clock::time_point pictureDue{};   // with maxPictures: not before this
    std::map<int, double> threadLast;
    auto lastThreadAt = Clock::now();
    threadCpu(threadLast, 0);   // establish a counter baseline without reporting an invented first interval
    for (;;) {
        ANativeWindow* newWindow = nullptr;
        ANativeWindow* oldWindow = nullptr;   // replaced window; released after the renderer that used it is gone
        bool takeResize = false, takeGone = false,sceneChanged=false;
        int takeTrim = 0;
        std::uint64_t frameGeneration = 0, frameRedrawTicket = 0;
        {
            std::unique_lock<std::mutex> l(mutex);
            // Purpose: retain the presented map without planning/sorting/GPU work while idle, while preserving CI's
            // stationary coverage observations. Invocation: render-loop admission, same mutex as all producers.
            // Contract: only real demand reaches the render path. A foreground timeout reports the last PRESENTED
            // resource coverage; this thread alone changes GPU residency, so no frame means it has not changed.
            // No frame counter, camera, coverage baseline, UI status or GPU state is changed by this observation.
            // Paused/no-surface loops wait indefinitely. Verification: unchanged CI hold and whole-view assertions.
            const auto needsFrame = [&] { return pendingWindow || resized || goneRequested || trimRequest > 0 || (resumed&&currentWindow&&(dirty||redraw)); };
            if (!resumed || !currentWindow){if(renderer)renderer->pauseFades();changed.wait(l,needsFrame);}
            else if (!changed.wait_until(l, std::min({puckDue, glideDue, Clock::now() + std::chrono::seconds(1)}), needsFrame)) {
                if (Clock::now() >= glideDue) { glideDue = Clock::time_point::max(); dirty = true; continue; }
                if (Clock::now() >= puckDue) { puckDue = Clock::time_point::max(); dirty = true; continue; }   // the dot's next pulse step
                if (haveLastCam)
                    diag::log("coverage base pct=%.4f roads pct=%.4f lost still px=%.3f revision=%llu pending=%zu touch=%d idle=1",
                              coveragePct[0], coveragePct[1], lostPixels, static_cast<unsigned long long>(committedRevision),
                              lastPending, touching.load() ? 1 : 0);
                if (Clock::now() >= trafficDue) { trafficDue = Clock::time_point::max(); dirty = true; }   // plan a frame: it asks for new speeds
                continue;
            }
            // Battery saver on a display that still runs faster than 60 Hz (owner 2026-12-25 "60 FPS max wit bat sav on"). The next moment counts from
            // the last one, not from now, so a 90 Hz display shows 60 on average and not 45. Surface changes do not wait.
            if (const int most = maxPictures.load(); most > 0 && resumed && currentWindow) {
                const auto urgent = [&] { return pendingWindow || resized || goneRequested || trimRequest > 0 || !resumed; };
                if (!changed.wait_until(l, pictureDue, urgent)) {
                    const auto gap = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / most));
                    const auto now = Clock::now();
                    pictureDue = pictureDue + gap > now ? pictureDue + gap : now + gap;
                } else if (!resumed) continue;
            }
            if (resumed && currentWindow) {   // one picture per refresh of the screen, begun as late as possible: the finger is read after this
                l.unlock(); ticks::wait(); l.lock();
                if (!resumed) continue;
            }
            newWindow = pendingWindow; pendingWindow = nullptr;
            // Handed over in the same locked step: at every moment the window this thread may use is currentWindow, so
            // surfaceGone() can never see "no window" while a renderer is being built on one.
            if (newWindow) { oldWindow = currentWindow; currentWindow = newWindow; }
            takeResize = resized; resized = false;
            takeGone = goneRequested; goneRequested = false;
            takeTrim = trimRequest; trimRequest = 0;
            sceneChanged=dirty||!built.empty()||!pendingUploads.empty()||takeResize||newWindow||refreshFadeScene;
            refreshFadeScene=false;
            dirty = false;
            // Purpose: one writer publishes optional label payloads without changing drawable geometry.
            // Invocation: render admission, before every surface/lifecycle branch. Contract: job owner
            // identity plus revision fences late results; workers never read/write these mutable slots.
            // Completed payloads survive pause and need no GPU context; a failed row extension also
            // retains previously prepared rows, so returning to a visited zoom keeps its valid lettering.
            // Verification: actual upload-before-text order and surface/recovery tour; errors auto-upload and show here.
            for (auto& result : readyText) {
                if (result.id.revision == serviceRevision) {
                    if(result.data)result.owner->text = std::move(result.data);
                    result.owner->textFailed = !result.error.empty();
                    if (!result.error.empty()) { errorLine = "labels: " + result.error; publishStatusLocked(); }
                }
                textPending.erase(result.owner.get());
            }
            readyText.clear();
            frameGeneration = surfaceGeneration;
            frameRedrawTicket = redrawRequested;
            for (auto& b : built) pendingUploads.push_back(std::move(b));   // results move to this thread
            built.clear();
        }
        const auto loopStart = Clock::now();
        if (takeTrim > 0) {
            // Purpose: free memory while the app is hidden (owner memory list item 2, 2026-12-14). Before this nothing
            // handled Android's trim signals, so the app held every tile, atlas page and cache in the background.
            // Invocation: MainActivity.onTrimMemory -> trimMemory(); handled here on the render thread, between frames.
            // Contract: TRIM_MEMORY_UI_HIDDEN (20) keeps the tiles of the last view (instant resume) and drops the rest;
            // TRIM_MEMORY_BACKGROUND (40) or higher drops every tile. Both drop the label atlas/glyphs, idle store entries
            // and the decoded artwork/look caches. Everything reloads from the built-tile disk cache or is rebuilt on demand.
            // Verification: "memory trim" receipt in the auto-uploaded log (HOME press in the CI tour).
            const bool all = takeTrim >= 40;
            VkRenderer::Trimmed t;
            if (renderer) t = renderer->trimMemory(all);
            if (all) { committedPlaces.clear(); lastCover.clear(); }
            std::size_t storeDropped = 0;
            {
                std::lock_guard<std::mutex> l(mutex);
                for (auto it = store.begin(); it != store.end();)
                    if (it->second.work == Work::None) { it = store.erase(it); ++storeDropped; } else ++it;
            }
            const std::size_t caches = trimTextCaches();
            diag::log("memory trim level=%d all=%d tiles=%zu tile MB=%.2f atlas pages=%zu atlas MB=%.2f glyphs=%zu store=%zu text caches=%zu",
                      takeTrim, all ? 1 : 0, t.tiles, t.tileBytes / 1048576.0, t.atlasPages, t.atlasBytes / 1048576.0, t.glyphs,
                      storeDropped, caches);
        }
        if (takeGone) {
            std::string error;
            if(renderer&&!renderer->detachSurface(error)){fail("surface detach: "+error);renderer.reset();}
            if(!renderer)releaseResults(pendingUploads);
            if (oldWindow) ANativeWindow_release(oldWindow);
            std::lock_guard<std::mutex> l(mutex);
            if (currentWindow) ANativeWindow_release(currentWindow);
            currentWindow = nullptr;
            goneDone = true;
            completeSurfaceRedrawLocked(redrawRequested, "detached");
            released.notify_all();
            diag::log("render surface released");
            redraw = false;
            haveLastCam = false;
            continue;
        }
        if (newWindow) {
            // Surface lifetime is smaller than the GPU cache lifetime. Only an actual attach failure recreates device data.
            std::string error;
            if(renderer&&!renderer->attachSurface(newWindow,error)){
                diag::log("retained surface attach failed: %s; recreating device",error.c_str());renderer.reset();
            }
            haveLastCam = false;
            if (oldWindow) ANativeWindow_release(oldWindow);
            const auto t0 = Clock::now();
            if(!renderer){
                committedPlaces.clear();lastCover.clear();
                auto r=std::make_unique<VkRenderer>(newWindow,fadeTotals);
                if(!r->init(error)){fail("vulkan: "+error);continue;}renderer=std::move(r);
            }
            renderer->setDensity(density);
            std::lock_guard<std::mutex> l(mutex);
            gpuLine = renderer->describe() + " init " + std::to_string(static_cast<int>(msSince(t0))) + " ms";
            publishStatusLocked();
            takeResize = false;
            redraw = true;
        }
        if (!renderer) { releaseResults(pendingUploads); redraw = false; continue; }   // no surface: tiles reload from disk later
        if (!renderer->hasSurface()) { redraw=false; continue; } // retain completed claims until a surface can use them
        if (takeResize) {
            std::string error;
            if (!renderer->recreateSwapchain(error)) { fail("swapchain: " + error); renderer.reset(); releaseResults(pendingUploads); continue; }
            redraw = true;
        }
        camera.setViewport(renderer->logicalWidth(), renderer->logicalHeight(), density);
        camera.setMinZoom(globe::minOurZoom(renderer->logicalWidth(), density));   // traced iOS zoom-out stop
        camera.setGlobe(globe::globeMaxOurZoom(renderer->logicalWidth(), density), &globe::groundScale);   // globe pan keeps size
        {   // fingers hold the ground of the last picture at its own height
            PresentedView shown;
            { std::lock_guard<std::mutex> l(mutex); shown = presentedView; }
            double lat = 0, lon = 0;
            latLonFromWorld(shown.cam.cx, shown.cam.cy, lat, lon);
            camera.setGroundHeight(shown.id && shown.globe ? raisedAt(shown, lat, lon) : 0);
        }
        // Fling (Camera::fling): advance the sliding camera once per frame and ask for the next frame while it moves.
        // Logged once when it stops (uploaded diag log) so phone runs show distance/duration without the owner.
        {
            static bool wasFlinging = false;
            bool more = false;
            renderer->setFingerTime(followFingers(more));
            if (more) { std::lock_guard<std::mutex> l(mutex); dirty = true; }
            const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            camera.step(nowS);
            const bool still = camera.flinging();
            {
                const double rest = still ? camera.restS(nowS) : 0;
                std::lock_guard<std::mutex> l(mutex);
                glideDue = rest > 0 ? Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(rest)) : Clock::time_point::max();
                if (still && !(rest > 0)) dirty = true;
            }
            if (wasFlinging && !still) {
                const CameraState e = camera.snapshot();
                diag::log("fling end camera zoom=%.3f centre=%.7f,%.7f", e.zoom, e.cx, e.cy);
            }
            wasFlinging = still;
        }
        const CameraState cam = camera.snapshot();
        const int targetKey = lookKey(styleZoom(cam.zoom + cam.zoomShift)), targetZoom = targetKey % kLookKeys;   // zoomShift: globe pan keeps the style zoom
        // Back to 2D: the raised buildings stay while the map tilts down and go when it is flat (owner 2026-12-25 "they should til then dis").
        // OURS: a map that stays tilted keeps them 0.6 s after its last move down.
        static bool standing = false; static double pitchBefore = 0; static Clock::time_point sankAt{};   // render thread only
        if (buildings3d.load()) { standing = true; sankAt = Clock::now(); }
        else if (standing) {
            if (cam.pitch < pitchBefore) sankAt = Clock::now();
            if (!cam.tilted() || Clock::now() - sankAt > std::chrono::milliseconds(600)) standing = false;
        }
        pitchBefore = cam.pitch;
        const bool sinking = standing && !buildings3d.load();
        // Entering and leaving navigation is a soft change (owner 2026-12-24 "what I don't want is some obvious transition"): the old look stays
        // until every tile on screen has the new one (2 s at most), then the colours move over in 0.6 s. The raised buildings move with it.
        {
            static int look = kLookBrowse, from = -1; static bool trip = false; static float buildings = 0, buildingsFrom = 0;   // render thread only
            static Clock::time_point asked, started, tripAt; static bool running = false;
            const auto now = Clock::now(); const auto ease = [](double t) { t = std::clamp(t, 0.0, 1.0); return float(t * t * (3 - 2 * t)); };
            const auto since = [&](Clock::time_point t) { return std::chrono::duration<double>(now - t).count(); };
            if (const int want = targetKey / kLookKeys; want != look) {
                from = look;   // Transit too (owner 2026-12-25 "Do the fad for everyth")
                look = want; asked = now; running = false; renderer->expectLook();
                diag::log("map look %d", look);
            }
            float mix = 1;
            if (from >= 0) {
                if (!running && (renderer->lookReady() || since(asked) > 2)) { running = true; started = now; }
                mix = running ? ease(since(started) / 0.6) : 0;
                if (mix >= 1) from = -1;
            }
            if (const bool on = navLook.load() && navColours.load(); on != trip) { trip = on; tripAt = now; buildingsFrom = buildings; }
            buildings = buildingsFrom + ((trip ? 1.f : 0.f) - buildingsFrom) * ease(since(tripAt) / 0.6);
            renderer->setLook(from, mix, buildings, from >= 0 || buildings != (trip ? 1.f : 0.f));
        }
        // Purpose: the zoomed-out globe (owner 2026-12-16 "Mak it zoom out to the glob", GLOBE_SPEC slice S1).
        // Invocation: every frame, before both draw paths. Contract: iOS Standard type-2 camera (globe.cpp makeView);
        // globe drawing while the iOS centre zoom is <= 13 (daVinciGlobeSplinedMaxZoom), flat path above. OURS: the 3D
        // (oblique) mode stays flat. Verification: CI globe_check gate, emulator zoom-out screenshots, log line below.
        // Items 11/12: a tilted or rotated camera draws through this perspective camera at every zoom (the flat path is
        // north-up and straight down only); near zooms keep detail streets and POIs (vk_renderer globeNear_).
        const globe::View globeView = globe::makeView(cam.cx, cam.cy, cam.zoom, cam.widthPx, cam.heightPx, cam.density,
                                                      cam.bearing, cam.pitch);
        const bool globeSplined = globe::splined(globeView);
        const bool globeOn = !cam.oblique && (globeSplined || cam.perspective());
        {
            static double loggedPitch = 0, loggedBearing = 0;   // render thread only
            static auto loggedAt = std::chrono::steady_clock::time_point{};
            const auto t = std::chrono::steady_clock::now();
            if ((cam.pitch != loggedPitch || cam.bearing != loggedBearing) && t - loggedAt > std::chrono::milliseconds(500)) {
                loggedPitch = cam.pitch; loggedBearing = cam.bearing; loggedAt = t;
                diag::log("camera view pitch=%.1f bearing=%.1f zoom=%.3f iosZoom=%.2f globe=%d splined=%d",
                          cam.pitch * 57.29577951308232, cam.bearing * 57.29577951308232, cam.zoom,
                          globe::iosZoom(cam.zoom + cam.zoomShift, cam.widthPx, cam.density), globeOn ? 1 : 0, globeSplined ? 1 : 0);
            }
        }
        renderer->setGlobe(globeOn ? &globeView : nullptr);
        // Purpose: north polar cap colour of the globe ground (F2) = Apple's water fill. VectorKit 24B156
        // waterFeatureAttributes 0x1b6ca6e80 = {3,18},{5,2} plus client attributes; PID 92 resolved at the style zoom
        // (GLOBE_SPEC 23:50: style index 3278 on three Apple sheets, 0xFF8DD5F6 z0-3 / 0xFF88D9F6 z4 / 0xFF8DDCF7 z5+).
        // Invocation: globe frames; recomputed only when the sheet or style zoom changes. Fallback: the z0-3 value.
        if (globeOn) {
            static std::shared_ptr<const style::Sheet> capSheet;   // render thread only
            static int capZoom = -1;   // style key
            static std::uint32_t capArgb = 0xFF8DD5F6u;
            std::shared_ptr<const style::Sheet> styleSheet;
            { std::lock_guard<std::mutex> l(mutex); styleSheet = sheet; }
            if (styleSheet && (styleSheet != capSheet || targetKey != capZoom)) {
                capSheet = styleSheet; capZoom = targetKey; capArgb = 0xFF8DD5F6u;
                const style::Attrs water = lookAttrs({{3, 18}, {5, 2}, {65536, 0}, {65537, 0}, {65605, 2}, {65617, 0}}, targetKey / kLookKeys == kLookTransit ? kLookTransit : kLookBrowse);   // water as in the base layer
                const int index = styleSheet->match(water);
                if (index >= 0) styleSheet->resolve(index, water, targetZoom).colour(style::kFillColour, capArgb);
                diag::log("globe cap water style=%d zoom=%d argb=%08x", index, targetZoom, capArgb);
            }
            renderer->setGlobeCap(capArgb);
            // Purpose: sky colours (S2) = iOS SkyLogic::runBeforeLayout (VectorKit 24B156 0x1b64ee6f8, GLOBE_SPEC 2026-12-16):
            // style query {5:7} plus client attributes, PID 92 -> atmosphere midColor, PID 238 -> horizonColor, sampled at
            // z = max(1, camera zoom) (OURS: integer floor; the accessibility variant 489 is not applied). Fallback: the
            // renderer's kSkyDay defaults. Recomputed only when the sheet or zoom changes.
            static std::shared_ptr<const style::Sheet> skySheet;   // render thread only
            static int skyZoom = -1;
            static std::uint32_t skyMid = 0xFFB5DEEDu, skyHorizon = 0xFFEDEDEDu;
            const int zoomNow = std::clamp(static_cast<int>(std::floor(std::max(1.0, globeView.centreZoomIos))), 0, 23);
            if (styleSheet && (styleSheet != skySheet || zoomNow != skyZoom)) {
                skySheet = styleSheet; skyZoom = zoomNow; skyMid = 0xFFB5DEEDu; skyHorizon = 0xFFEDEDEDu;
                const style::Attrs skyAttrs{{5, 7}, {65536, 0}, {65537, 0}, {65605, 2}, {65617, 0}};
                const int index = styleSheet->match(skyAttrs);
                if (index >= 0) {
                    const auto values = styleSheet->resolve(index, skyAttrs, zoomNow);
                    values.colour(92, skyMid);
                    values.colour(238, skyHorizon);
                }
                diag::log("globe sky style=%d zoom=%d mid=%08x horizon=%08x", index, zoomNow, skyMid, skyHorizon);
            }
            renderer->setSkyColours(skyMid, skyHorizon);
        }
        static bool globeLogged = false;   // render thread only
        if (globeOn != globeLogged) {
            globeLogged = globeOn;
            diag::log("globe mode %s zoom=%.3f centreZoomIos=%.3f distanceKm=%.0f", globeOn ? "on" : "off", cam.zoom,
                      globeView.centreZoomIos, globeView.distanceM / 1000);
        }
        // Purpose: animate retained display state without tile selection/queues/geometry/coverage allocations.
        // Invocation: only a fade requested this frame. Contract: normal arrivals/touches still wake dirty; only
        // successful presentation acknowledges Android redraw. Verification: idle/fade/gesture/recreate tour gates.
        static bool marksFading=false;   // render thread only: pins, lines, station dots or traffic icons come or go
        if(!sceneChanged&&!marksFading&&!sinking&&pendingUploads.empty()&&renderer->fading()){
            std::string error;double cpu=0;VkRenderer::FrameStats stats;
            const auto result=renderer->drawTiles(satelliteMode?kNoItems:frameItems,targetKey,satelliteMode?0xFF7F7F7Fu:0xFFF9F5EDu,error,cpu,stats,false);
            publishLabelTaps(*renderer);
            redraw=renderer->fading()||stats.labels.retry;
            if(result==VkRenderer::Result::Failed){fail("fade draw: "+error);renderer.reset();releaseResults(pendingUploads);}
            else if(result==VkRenderer::Result::Recreate){refreshFadeScene=true;if(!renderer->recreateSwapchain(error)){fail("fade swapchain: "+error);renderer.reset();}redraw=true;}
            else if(result==VkRenderer::Result::Retry)redraw=true;
            else {std::lock_guard<std::mutex> lock(mutex);if(frameGeneration==surfaceGeneration&&!goneRequested)completeSurfaceRedrawLocked(frameRedrawTicket,"presented");}
            continue;
        }
        static SatRelief relief;    // render thread only: the satellite mountains of the last picture, renewed in the satellite part below
        bool reliefMoving = false;
        const auto data = globeOn ? globeDataTiles(globeView, camera.groundMetres(), satelliteMode && relief.strength > 0 ? &relief : nullptr) : dataTiles(cam);
        std::shared_ptr<const apple::Manifest> svc;
        std::uint64_t revision;
        { std::lock_guard<std::mutex> l(mutex); svc = service; revision = serviceRevision; }
        // Globe ground (item 5): the style-58 resource tile of each globe data tile, centre first; built tiles arriving from
        // groundWorker are uploaded here; keys not on the GPU are published as wanted. Flat frames want and draw none.
        {
            std::vector<TileKey> groundKeys;
            // Style-79 polar caps (item 5c): cells x, y in {3, 4} of faces 2 (north) and 5 (south), drawn first (iOS order base ->
            // 79 -> 58, Codex summary line 35). OURS: all 8 cells while the globe is drawn (iOS picks the visible ones; 8 small
            // tiles, the horizon clip hides the far cap).
            if (globeOn && globeSplined && !satelliteMode && svc && !svc->poles.endpoint.empty() && !svc->materials.endpoint.empty())
                for (const int face : {2, 5})
                    for (const std::uint32_t cx : {3u, 4u})
                        for (const std::uint32_t cy : {3u, 4u}) groundKeys.push_back({ground::kPoleKeyBase + face, cx, cy});
            if (globeOn && globeSplined && !satelliteMode && svc && !svc->detail.coverage.empty() && !svc->materials.endpoint.empty())
                for (const auto& k : data) {
                    // Style 58 starts at level 1 (coverage mask 0x3fffe): a z0 data tile is covered by its four z1 children.
                    const std::vector<TileKey> want = k.z > 0 ? std::vector<TileKey>{k} :
                        std::vector<TileKey>{{1, 0, 0}, {1, 1, 0}, {1, 0, 1}, {1, 1, 1}};
                    for (const auto& w : want) {
                        int rz; std::uint32_t rx, ry;
                        if (!apple::resourceTile(svc->detail, w.z, w.x, w.y, rz, rx, ry)) continue;
                        const TileKey g{rz, rx, ry};
                        if (std::find(groundKeys.begin(), groundKeys.end(), g) == groundKeys.end()) groundKeys.push_back(g);
                    }
                }
            std::vector<std::pair<TileKey, std::shared_ptr<const ground::GroundTile>>> arrived;
            { std::lock_guard<std::mutex> l(mutex); arrived.swap(groundBuilt); }
            for (const auto& [k, tile] : arrived) {
                std::string why;
                const auto g0 = Clock::now();
                const bool ok = renderer->uploadGround(k, *tile, why);
                diag::log("ground upload %d/%u/%u %s bytes=%zu ms=%.1f resident=%zu MB=%.1f %s", k.z, k.x, k.y, ok ? "ok" : "FAILED",
                          tile->gpuBytes(), msSince(g0), renderer->groundTiles(), renderer->groundBytes() / 1048576.0, why.c_str());
            }
            std::vector<TileKey> missing;
            for (const auto& k : groundKeys) if (!renderer->hasGround(k)) missing.push_back(k);
            {
                std::lock_guard<std::mutex> l(mutex);
                if (groundRevision != revision) { groundRevision = revision; groundFailed.clear(); landmarkFailed.clear(); satFailed.clear(); }
                if (missing != groundWanted) { groundWanted = std::move(missing); changed.notify_all(); }
            }
            renderer->setGroundKeys(std::move(groundKeys));
        }
        // Satellite mode: each data tile's style-7 tile (highest covered level <= its level, satellite::levelFor), drawn with
        // its own image, else its nearest resident ancestor's image cropped (<= 3 levels, OURS like the old app's stand-ins);
        // empty tiles (4-byte answers) always use an ancestor. Missing non-empty tiles are the workers' wanted list.
        {
            std::vector<std::pair<TileKey, std::shared_ptr<const satellite::Image>>> arrived;
            std::set<TileKey> emptyNow;
            { std::lock_guard<std::mutex> l(mutex); arrived.swap(satBuilt); emptyNow = satEmpty; }
            for (const auto& [k, image] : arrived) {
                std::string why;
                if (!renderer->uploadSatellite(k, *image, why))
                {
                    diag::log("satellite upload %d/%u/%u FAILED %s", k.z, k.x, k.y, why.c_str());
                    if (image->block) { std::lock_guard<std::mutex> l(mutex); satFailed.insert(k); }   // not again and again
                }
                else if (image->heights) relief.put({k.z - satellite::kHeightKeyBase, k.x, k.y}, image->heights);
            }
            std::vector<VkRenderer::SatPlan> plan;
            std::vector<TileKey> missing, holes;
            const bool sat = satelliteMode.load();
            if (sat && svc && !svc->satellite.endpoint.empty()) {
                std::set<TileKey> seen;
                for (const auto& k : data) {
                    const int level = satellite::levelFor(svc->satellite.zooms, k.z);
                    if (level < 0 || level > k.z) continue;
                    const TileKey s{level, k.x >> (k.z - level), k.y >> (k.z - level)};
                    if (!seen.insert(s).second) continue;
                    const bool emptyHere = emptyNow.count(s) != 0;
                    if (!emptyHere && !renderer->hasSatellite(s)) missing.push_back(s);
                    TileKey t = s;
                    const std::size_t before = plan.size();
                    for (int d = 0; d <= 3; ++d) {
                        if ((d > 0 || !emptyHere) && !emptyNow.count(t) && renderer->hasSatellite(t)) {
                            const double n = std::ldexp(1.0, d);
                            VkRenderer::SatPlan p{s, t, {float((s.x - (t.x << d)) / n), float((s.y - (t.y << d)) / n), float(1 / n), float(1 / n)}};
                            plan.push_back(p);
                            break;
                        }
                        if (t.z <= 1) break;
                        t = t.parent();
                    }
                    if (plan.size() == before) holes.push_back(s);
                }
            }
            // Mountains (sat_heights.hpp): the height tile of every square, asked together with its photo like iOS; while the finest one is not there yet
            // the next coarser one stands in. Then how far the ground is raised in this picture and which height is drawn at zero.
            for (auto it = relief.rasters.begin(); it != relief.rasters.end();) {
                if (renderer->hasSatellite({satellite::kHeightKeyBase + it->first.z, it->first.x, it->first.y})) { ++it; continue; }
                it = relief.rasters.erase(it);
                relief.ranges.clear();
            }
            {
                static double grown = 0;             // 0 .. 1: heights that arrive while the map is tilted rise in half a second
                static bool zeroKnown = false, logged = false;
                static auto at = Clock::now(), loggedAt = Clock::now();
                const double dt = std::min(msSince(at) / 1000, 0.1);
                at = Clock::now();
                float strength = 0;
                if (sat && svc && !svc->satelliteHeights.endpoint.empty()) {
                    std::vector<TileKey> wanted;
                    const auto want = [&](const TileKey& s) {
                        for (const int z : {13, 11, 7}) {   // the zooms that have heights (8, 9, 10 and 12 answered empty or with an error)
                            if (z > s.z || !svc->satelliteHeights.covers(z)) continue;
                            const TileKey k{satellite::kHeightKeyBase + z, s.x >> (s.z - z), s.y >> (s.z - z)};
                            if (emptyNow.count(k)) continue;
                            if (renderer->hasSatellite(k)) return;
                            if (std::find(wanted.begin(), wanted.end(), k) == wanted.end()) wanted.push_back(k);
                        }
                    };
                    for (const auto& p : plan) want(p.geom);
                    for (const auto& s : holes) want(s);
                    std::stable_sort(wanted.begin(), wanted.end(), [](const TileKey& a, const TileKey& b) { return a.z < b.z; });
                    missing.insert(cam.pitch > 0 ? missing.begin() : missing.end(), wanted.begin(), wanted.end());
                    const double* e = globeView.eye;
                    const double flat = std::hypot(e[0], e[1]), lat = std::atan2(e[2], flat * (1 - 0.00669437999014)), lon = std::atan2(e[1], e[0]);
                    double under[3], target = 0, below = 0, ex = 0, ey = 0;
                    globe::ecefFromLatLon(lat, lon, 0, under);
                    const double eye = std::sqrt((e[0] - under[0]) * (e[0] - under[0]) + (e[1] - under[1]) * (e[1] - under[1]) + (e[2] - under[2]) * (e[2] - under[2]));
                    const double full = globeOn ? satellite_relief_strength(cam.pitch, eye) : 0;
                    const bool known = relief.metres(cam.cx, cam.cy, target);
                    if (known || zeroKnown) {
                        grown = full > 0 ? std::min(1.0, grown + dt / 0.5) : 1;
                        strength = float(full * grown);
                        worldFromLatLon(lat * 57.29577951308232, lon * 57.29577951308232, ex, ey);
                        if (!relief.metres(ex, ey, below)) below = target;
                        const double goal = known ? satellite_relief_zero(target, below, eye, strength) : relief.zero;
                        relief.zero = !zeroKnown || !(full > 0) ? goal : relief.zero + (goal - relief.zero) * (1 - std::exp(-dt / 0.15));
                        if (std::abs(goal - relief.zero) < 0.1) relief.zero = goal;
                        zeroKnown = true;
                        reliefMoving = strength > 0 && (grown < 1 || relief.zero != goal);
                    }
                    if ((strength > 0) != logged || (strength > 0 && msSince(loggedAt) > 5000)) {
                        logged = strength > 0; loggedAt = Clock::now();
                        diag::log("satellite mountains strength=%.2f zero=%.0f m middle=%.0f m under camera=%.0f m camera=%.0f m heights=%zu wanted=%zu", strength,
                                  relief.zero, target, below, eye, relief.rasters.size(), wanted.size());
                    }
                } else { zeroKnown = false; grown = 0; }
                relief.strength = strength;
                renderer->setSatelliteRelief(strength, relief.zero);
            }
            // Pole photos on the globe, drawn first so the Mercator photos cover their outer ring (iOS clips them at |z| > 0.9954 of the
            // unit globe instead). A pole is wanted while the view reaches the first / last tile row or its centre lies beyond it.
            if (sat && globeOn && svc && !svc->satellitePoles.endpoint.empty()) {
                bool north = cam.cy < 0.01, south = cam.cy > 0.99;
                for (const auto& k : data) { north |= k.y == 0; south |= k.y + 1 == (1u << k.z); }
                std::vector<VkRenderer::SatPlan> poles;
                for (const int face : {2, 5}) {
                    if (!(face == 2 ? north : south)) continue;
                    for (const std::uint32_t cx : {7u, 8u})
                        for (const std::uint32_t cy : {7u, 8u}) {
                            const TileKey s{ground::kPoleKeyBase + face, cx, cy};
                            if (emptyNow.count(s)) continue;
                            if (renderer->hasSatellite(s)) poles.push_back({s, s, {0.f, 0.f, 1.f, 1.f}});
                            else missing.push_back(s);
                        }
                }
                plan.insert(plan.begin(), poles.begin(), poles.end());
            }
            // City lights for the night side: the same squares as the day photos, asked last and a little before night comes in (7,000 km).
            if (sat && globeOn && svc && !svc->satelliteNight.endpoint.empty() && renderer->globeAltitude() > 6e6) {
                std::set<TileKey> asked;
                for (const auto& p : plan) {
                    if (p.tex.z > satellite::kNightMaxZoom) continue;   // also skips the pole photos: iOS has only black there (style 95)
                    const TileKey lights{satellite::kNightKeyBase + p.tex.z, p.tex.x, p.tex.y};
                    if (!emptyNow.count(lights) && !renderer->hasSatellite(lights) && asked.insert(lights).second) missing.push_back(lights);
                }
            }
            // Receipt: how much imagery this frame draws (own image or ancestor stand-in) and what is still on its way.
            static std::size_t lastPlan = SIZE_MAX, lastMissing = SIZE_MAX;
            if (sat && (plan.size() != lastPlan || missing.size() != lastMissing)) {
                diag::log("satellite plan draws=%zu missing=%zu resident=%zu", plan.size(), missing.size(), renderer->satelliteTiles());
                lastPlan = plan.size(); lastMissing = missing.size();
            }
            renderer->setSatelliteDraws(std::move(plan), std::move(holes), sat);
            // Shaded ground of the hiking map: the pictures under the visible squares, loaded and kept like the photos.
            hiking::ShadeLook look;
            if (svc && hikingOn() && !data.empty()) {
                static std::shared_ptr<const style::Sheet> lookSheet; static int lookZoom = -1; static hiking::ShadeLook lastLook;
                std::shared_ptr<const style::Sheet> now;
                { std::lock_guard<std::mutex> l(mutex); now = sheet; }
                const int zoom = data.front().z;
                if (now && (now != lookSheet || zoom != lookZoom)) {
                    lastLook = hiking::shadeLook(*now, zoom); lookSheet = now; lookZoom = zoom;
                    diag::log("hiking shade look zoom=%d dark=%06x bright=%06x strength=%.2f", zoom, lastLook.dark & 0xffffffu, lastLook.bright & 0xffffffu, lastLook.strength);
                }
                look = lastLook;
                if (look.strength > 0) for (const auto& k : data) {
                    const int level = satellite::levelFor(svc->hillshade.zooms, k.z);
                    if (level < 1 || level > k.z) continue;
                    const TileKey s{satellite::kShadeKeyBase + level, k.x >> (k.z - level), k.y >> (k.z - level)};
                    if (!emptyNow.count(s) && !renderer->hasSatellite(s) && std::find(missing.begin(), missing.end(), s) == missing.end()) missing.push_back(s);
                }
            }
            renderer->setShade(look.dark, look.bright, look.strength, svc && svc->hillshade.zooms ? 31 - __builtin_clz(svc->hillshade.zooms) : 0);
            std::lock_guard<std::mutex> l(mutex);
            if (missing != satWanted) { satWanted = std::move(missing); changed.notify_all(); }
        }
        // Item 13 landmarks: models arriving from landmarkWorker are uploaded; the keys the last perspective frame could not
        // draw become the worker's wanted list (most recent first, as placed).
        {
            std::vector<std::pair<std::pair<std::uint64_t, std::uint64_t>, std::shared_ptr<const landmark::Model>>> arrived;
            { std::lock_guard<std::mutex> l(mutex); arrived.swap(landmarkBuilt); }
            for (const auto& [k, model] : arrived) {
                std::string why;
                const bool ok = renderer->uploadLandmark(k, *model, why);
                diag::log("landmark upload %016llx/%016llx %s verts=%zu textured=%zu bytes=%zu resident=%zu MB=%.1f %s",
                          static_cast<unsigned long long>(k.first), static_cast<unsigned long long>(k.second), ok ? "ok" : "FAILED",
                          model->vertices.size(), model->textured, model->gpuBytes(), renderer->landmarkModels(),
                          renderer->landmarkBytes() / 1048576.0, why.c_str());
            }
            auto missing = renderer->landmarkMissing();
            std::lock_guard<std::mutex> l(mutex);
            if (missing != landmarkWanted) { landmarkWanted = std::move(missing); changed.notify_all(); }
        }
        // Item 13c-S2 Flyover = LiveFlyover.kt doPlan + glFrame (old test app, phone-run 2026-12-02) on this camera:
        // satellite mode from iOS zoom 13 plans the screen-size quadtree (flyover::selectTiles) plus stand-ins <= 3 levels
        // coarser; tiles not resident, not empty and not arriving become the loader's wanted list (stand-ins coarsest first,
        // then the view nearest the centre first). Drawing needs the near perspective camera (tilted or rotated, not the
        // splined globe): each view tile once resident, else its nearest resident ancestor <= 3 levels (a tile covered by
        // a drawn ancestor is dropped); one shared height datum (finest drawn tile under the target, re-picked after 5 km);
        // a new tile fades in over 250 ms on top of what it replaces (clipped to its square). Uploads <= 4 ms per frame
        // (at least one), GPU <= 400 MB (finest, farthest, oldest unprotected tiles go first).
        bool flyoverNeedsFrame = false;
        {
            struct FlyState {
                std::deque<std::shared_ptr<flyover::Tile>> arrived;
                std::map<TileKey, Clock::time_point> shownAt;
                std::map<TileKey, std::vector<TileKey>> underOf;
                std::vector<TileKey> prevOut;
                double datum = std::nan(""), datumX = 0, datumY = 0;
                Clock::time_point summaryAt{};
                int uploads = 0, uploadFails = 0, sorts = 0;
                double uploadMsMax = 0;
            };
            static FlyState fly;   // render thread only
            {
                std::lock_guard<std::mutex> l(mutex);
                for (auto& t : flyBuilt) fly.arrived.push_back(std::move(t));
                flyBuilt.clear();
                if (flyFlush) {   // tiles of the old version, on screen or waiting: the plan below asks for them again
                    flyFlush = false;
                    fly.arrived.clear(); flyPendingBytes = 0;
                    flyEmptySet.clear(); flyEmptyOrder.clear();
                    diag::log("map update: dropping %zu Flyover tiles of the old version", renderer->flyoverTiles());
                    renderer->evictFlyover({}, 0, cam.cx, cam.cy);
                    flyRoom.notify_all();
                }
            }
            const auto u0 = Clock::now();
            int uploadedNow = 0;
            std::size_t freed = 0;
            while (!fly.arrived.empty()) {
                if (uploadedNow > 0 && msSince(u0) >= 4.0) break;
                const auto tile = std::move(fly.arrived.front());
                fly.arrived.pop_front();
                const auto t1 = Clock::now();
                std::string why;
                const bool ok = renderer->uploadFlyover(*tile, why);
                const double ms = msSince(t1);
                ++uploadedNow; freed += tile->bytes();
                if (ok) ++fly.uploads; else ++fly.uploadFails;
                fly.uploadMsMax = std::max(fly.uploadMsMax, ms);
                diag::log("flyover upload %d/%u/%u %s parts=%zu splatTris=%u ms=%.1f resident=%zu MB=%.1f %s", tile->key.z, tile->key.x,
                          tile->key.y, ok ? "ok" : "FAILED", tile->parts.size(), tile->splatVerts / 3, ms, renderer->flyoverTiles(),
                          renderer->flyoverBytes() / 1048576.0, why.c_str());
            }
            if (freed) {
                { std::lock_guard<std::mutex> l(mutex); flyPendingBytes -= std::min(flyPendingBytes, freed); }
                flyRoom.notify_all();
            }
            const bool sat = satelliteMode.load();
            const double iosZ = globe::iosZoom(cam.zoom + cam.zoomShift, cam.widthPx, cam.density);
            // Flyover only under a real two-finger tilt: Satellite on (flat or only rotated) = flat photos (owner 2026-12-18
            // "when I turn on satellite it's automatic flyo").
            const bool planOn = sat && standing && !cam.oblique && cam.tilted() && iosZ >= flyover::kMinZ;   // OURS: style 98 starts at z13
            std::vector<TileKey> view;
            if (planOn) view = flyover::selectTiles(globeView, cam.cx, cam.cy);
            const auto tileDist = [&](const TileKey& k) {   // centre distance in units of the tile's own size
                const double s = std::ldexp(1.0, -k.z);
                double dx = (k.x + 0.5) * s - cam.cx; dx -= std::round(dx);
                return std::hypot(dx, (k.y + 0.5) * s - cam.cy) / s;
            };
            std::sort(view.begin(), view.end(), [&](const TileKey& a, const TileKey& b) { return tileDist(a) < tileDist(b); });
            const std::set<TileKey> viewSet(view.begin(), view.end());
            std::vector<TileKey> standIns;
            for (const auto& k : view) {
                TileKey a = k;
                for (int i = 0; i < 3 && a.z > flyover::kMinZ; ++i) {
                    a = a.parent();
                    if (!viewSet.count(a) && std::find(standIns.begin(), standIns.end(), a) == standIns.end()) standIns.push_back(a);
                }
            }
            std::stable_sort(standIns.begin(), standIns.end(), [](const TileKey& a, const TileKey& b) { return a.z < b.z; });
            std::set<TileKey> emptyNow, arriving;
            for (const auto& t : fly.arrived) arriving.insert(t->key);
            {
                std::lock_guard<std::mutex> l(mutex);
                emptyNow = flyEmptySet;
                for (const auto& t : flyBuilt) arriving.insert(t->key);
                std::vector<TileKey> wanted;
                for (const auto* list : {&standIns, &view})
                    for (const auto& k : *list)
                        if (!renderer->hasFlyover(k) && !emptyNow.count(k) && !arriving.count(k)) wanted.push_back(k);
                if (wanted != flyWanted) { flyWanted = std::move(wanted); ++flyPlanId; flyPlanChanged.notify_all(); }
            }
            std::vector<VkRenderer::FlyDraw> draws;
            std::vector<TileKey> drawn;
            const auto related = [](const TileKey& a, const TileKey& b) {
                const TileKey& hi = a.z >= b.z ? a : b; const TileKey& lo = a.z >= b.z ? b : a;
                const int d = hi.z - lo.z;
                return (hi.x >> d) == lo.x && (hi.y >> d) == lo.y;
            };
            if (planOn && globeOn && !globeSplined) {
                std::vector<TileKey> pick;
                for (const auto& k : view) {
                    if (renderer->hasFlyover(k)) { if (std::find(pick.begin(), pick.end(), k) == pick.end()) pick.push_back(k); continue; }
                    if (emptyNow.count(k)) continue;
                    TileKey a = k;
                    for (int i = 0; i < 3 && a.z > flyover::kMinZ; ++i) {
                        a = a.parent();
                        if (renderer->hasFlyover(a)) { if (std::find(pick.begin(), pick.end(), a) == pick.end()) pick.push_back(a); break; }
                    }
                }
                const std::set<TileKey> pickSet(pick.begin(), pick.end());
                for (const auto& k : pick) {
                    bool covered = false; TileKey a = k;
                    for (int i = 0; i < 3 && a.z > flyover::kMinZ && !covered; ++i) { a = a.parent(); covered = pickSet.count(a) != 0; }
                    if (!covered) drawn.push_back(k);
                }
                // Shared height datum: the finest drawn tile under the camera target, re-picked after the target moved 5 km.
                const double mpu = 40075016.686 * std::cos(std::atan(std::sinh(3.141592653589793 * (1 - 2 * cam.cy))));
                double ddx = cam.cx - fly.datumX; ddx -= std::round(ddx);
                if (relief.strength > 0) { fly.datum = relief.zero; fly.datumX = cam.cx; fly.datumY = cam.cy; }   // the models stand on the mountains' own zero
                else if (std::isnan(fly.datum) || std::hypot(ddx, cam.cy - fly.datumY) * mpu > 5000) {
                    const TileKey* best = nullptr;
                    for (const auto& k : drawn) {
                        const double n = std::ldexp(1.0, k.z);
                        if (cam.cx * n >= k.x && cam.cx * n < k.x + 1 && cam.cy * n >= k.y && cam.cy * n < k.y + 1 && (!best || k.z > best->z)) best = &k;
                    }
                    double la, lo, g;
                    if (best && renderer->flyoverInfo(*best, la, lo, g)) {
                        diag::log("flyover height datum %.1f m from tile %d/%u/%u (was %.1f)", g, best->z, best->x, best->y, fly.datum);
                        fly.datum = g; fly.datumX = cam.cx; fly.datumY = cam.cy;
                    }
                }
                const auto now = Clock::now();
                for (const auto& k : drawn)
                    if (!fly.shownAt.count(k)) {
                        fly.shownAt[k] = now;
                        auto& under = fly.underOf[k];
                        for (const auto& q : fly.prevOut) if (q != k && related(q, k) && renderer->hasFlyover(q)) under.push_back(q);
                    }
                const std::set<TileKey> keep(drawn.begin(), drawn.end());
                for (auto it = fly.shownAt.begin(); it != fly.shownAt.end();) it = keep.count(it->first) ? std::next(it) : fly.shownAt.erase(it);
                for (auto it = fly.underOf.begin(); it != fly.underOf.end();) it = keep.count(it->first) ? std::next(it) : fly.underOf.erase(it);
                fly.prevOut = drawn;
                const auto fadeOf = [&](const TileKey& k) {
                    return static_cast<float>(std::clamp(std::chrono::duration<double, std::milli>(now - fly.shownAt[k]).count() / 250.0, 0.0, 1.0));
                };
                const auto add = [&](const TileKey& k, const TileKey* clipTo, float alpha) {
                    double la, lo, g;
                    if (!renderer->flyoverInfo(k, la, lo, g)) return;
                    VkRenderer::FlyDraw d{k, la, lo, std::isnan(fly.datum) ? 0.0 : g - fly.datum, alpha, {0, 0, 0, 0}};
                    if (clipTo) flyover::squareInTile(*clipTo, la, lo, d.clip);
                    draws.push_back(d);
                };
                for (const auto& k : drawn) if (fadeOf(k) >= 1.f) add(k, nullptr, 1.f);
                for (const auto& k : drawn) if (fadeOf(k) < 1.f) for (const auto& u : fly.underOf[k]) add(u, &k, 1.f);
                for (const auto& k : drawn) if (fadeOf(k) < 1.f) { add(k, nullptr, fadeOf(k)); flyoverNeedsFrame = true; }
            } else if (!fly.prevOut.empty()) {
                fly.shownAt.clear(); fly.underOf.clear(); fly.prevOut.clear();
            }
            const std::size_t drawCount = draws.size();
            renderer->setFlyoverDraws(std::move(draws));
            std::set<TileKey> protect(view.begin(), view.end());
            protect.insert(standIns.begin(), standIns.end());
            protect.insert(drawn.begin(), drawn.end());
            for (const auto& [k, under] : fly.underOf) protect.insert(under.begin(), under.end());
            renderer->evictFlyover(protect, kFlyGpuBudget, cam.cx, cam.cy);
            fly.sorts += renderer->flyoverSorts();
            flyoverNeedsFrame = flyoverNeedsFrame || !fly.arrived.empty() || renderer->flyoverPendingSorts() > 0;
            if (planOn && Clock::now() - fly.summaryAt > std::chrono::seconds(2)) {
                fly.summaryAt = Clock::now();
                std::map<int, int> byZ;
                for (const auto& k : drawn) ++byZ[k.z];
                std::string zs;
                for (const auto& [z, c] : byZ) zs += (zs.empty() ? "" : ",") + std::string("z") + std::to_string(z) + ":" + std::to_string(c);
                std::size_t wantedNow, pendingNow;
                { std::lock_guard<std::mutex> l(mutex); wantedNow = flyWanted.size(); pendingNow = flyPendingBytes; }
                diag::log("flyover frame view=%zu standIns=%zu wanted=%zu empty=%zu drawn=%zu [%s] draws=%zu resident=%zu MB=%.1f uploads=%d "
                          "uploadFails=%d uploadMsMax=%.1f arrived=%zu pendingMB=%.1f sorts=%d sortPending=%d datum=%.1f iosZoom=%.2f "
                          "pitch=%.1f perspective=%d", view.size(), standIns.size(), wantedNow, emptyNow.size(), drawn.size(), zs.c_str(),
                          drawCount, renderer->flyoverTiles(), renderer->flyoverBytes() / 1048576.0,
                          fly.uploads, fly.uploadFails, fly.uploadMsMax, fly.arrived.size(), pendingNow / 1048576.0, fly.sorts,
                          renderer->flyoverPendingSorts(), fly.datum, iosZ, cam.pitch * 57.29577951308232, (globeOn && !globeSplined) ? 1 : 0);
                fly.uploads = fly.uploadFails = fly.sorts = 0; fly.uploadMsMax = 0;
            }
        }
        if (committedRevision != revision) {
            committedPlaces.clear();
            haveLastCam = false; committedRevision = revision;
        }
        // Current viewport wins over the previous scheduling rank after a fast camera move. Obsolete artifacts remain
        // on disk; source-generation mismatch is rejected even when XYZ happens to match a new resource.
        const auto visibleNow = [&](const TileId& id) {
            if (globeOn) return true;   // globe: flat rectangles do not apply; demand comes from the globe selector
            float rect[4]; tileScreenRect(cam, id.key, rect);
            return rect[0] < cam.widthPx && rect[1] < cam.heightPx-cam.groundTop() && rect[2] > 0 && rect[3] > cam.groundTop();
        };
        std::stable_sort(pendingUploads.begin(), pendingUploads.end(), [&](const Built& a, const Built& b) {
            const bool av = visibleNow(a.id), bv = visibleNow(b.id);
            if (av != bv) return av;
            std::lock_guard<std::mutex> l(mutex);
            return store[a.id].rank < store[b.id].rank;
        });
        // Results: restyles are applied at once (a small batch list); meshes are uploaded until kUploadBudgetMs is used, the
        // rest waits for the next frame so a burst of arrivals never stalls a gesture. A tile's job ends only here.
        std::string error;
        bool uploadFailed = false;
        std::vector<TileId> finished, rawDone;
        const auto u0 = Clock::now();
        std::size_t frameUploads = 0;
        while (!pendingUploads.empty()) {
            Built& b = pendingUploads.front();
            bool stale;
            {
                std::lock_guard<std::mutex> l(mutex);
                const auto& e = store[b.id];
                stale = b.id.revision != revision || (!visibleNow(b.id) && e.lastWanted + 2 < renderFrame);
            }
            if (stale || (b.mesh && b.id.layer != kTrafficLayer && b.id.layer != kTransitLayer && renderer->hasTile(b.id))) {   // new speeds / new ground height replace the tile on screen
                if (b.diskSaved) rawDone.push_back(b.id);
                finished.push_back(b.id);
                pendingUploads.pop_front();
                continue;
            }
            if (b.mesh) {
                if (frameUploads > 0 && msSince(u0) > kUploadBudgetMs) break;
                if (!renderer->uploadTile(b.id, std::move(b.mesh), b.zoom, std::move(b.batches), workName(b.work), error)) {
                    uploadFailed = true;
                    break;
                }
                ++frameUploads;
                if (b.work == Work::Build && b.diskSaved) rawDone.push_back(b.id);
            } else if (renderer->setStyle(b.id, b.style.get(), b.zoom, std::move(b.batches))) {
                ++secRestyled;
            }
            finished.push_back(b.id);
            pendingUploads.pop_front();
        }
        secUploads += frameUploads;
        secUploadMs += msSince(u0);
        // Purpose: release every consumed claim even if a later upload in the batch fails.
        // Invocation: completion drain, before renderer teardown or new request admission. Contract: successfully saved
        // artifacts are disk-loadable again; an upload failure must not strand earlier tiles in Work::Build forever.
        // Verification: source ownership review; CI surface recreation exercises result release and disk reload.
        {
            std::lock_guard<std::mutex> l(mutex);
            for (const auto& id : finished) {
                const auto it = store.find(id);
                if (it != store.end()) it->second.work = Work::None;
            }
            for (const auto& id : rawDone) {
                const auto it = store.find(id);
                if (it != store.end()) { it->second.raw.reset(); it->second.diskMiss = false; }
            }
        }
        if (uploadFailed) { fail("upload: " + error); renderer.reset(); releaseResults(pendingUploads); continue; }

        updateIndoor(cam);
        heightsShown = hikingOn();   // which zooms have lines is up to Apple's tiles and stylesheet
        // Plan the frame: camera -> data tiles -> each layer's resource tiles -> store requests -> draw items.
        std::vector<TileKey> wanted[kMeshLayers];
        if (svc && !satelliteMode) {   // satellite mode draws no vector map: request none
            std::vector<bool> dvCells;   // per data cell: roads from layer 6 instead of layer 1 (daVinciRoads)
            // 3D-button view (perspective, not the real globe) takes style-66 raised roads too (owner 2026-12-21).
            for (const auto& k : data) dvCells.push_back(daVinciRoads(*svc, k, cam, globeOn && globeSplined));
            for (std::uint8_t layer = 0; layer < kMeshLayers; ++layer) {
                if (layer == 5 && !(globeOn && globeSplined)) continue;   // globe latitude lines: only the real globe draws them, not the turned or tilted map
                if (layer == kTrafficLayer && !trafficOn.load()) continue;
                if (layer == kTransitLayer && !transitOn.load()) continue;
                if (layer == kNumberLayer && !numbersOn(cam)) continue;
                if (layer == kIndoorLayer && !indoorShown.load()) continue;
                if (layer == kHeightLayer && !heightsShown.load()) continue;
                const apple::Tileset& set = tilesetFor(*svc, layer);
                for (std::size_t c = 0; c < data.size(); ++c) {
                    const auto& k = data[c];
                    if ((layer == 1 && dvCells[c]) || (layer == 6 && !dvCells[c])) continue;
                    for(const auto& r:sourceKeys(set,layer,k,cam))
                        if (std::find(wanted[layer].begin(), wanted[layer].end(), r) == wanted[layer].end()) wanted[layer].push_back(r);
                }
            }
        }
        // Coverage first (render thread only reads its own renderer): what each wanted tile draws this frame.
        std::vector<VkRenderer::DrawItem> fallback;
        std::vector<CoverageSource> selectedPlaces;
        Coverage cov;
        std::map<TileId, Cover> nowCover;
        if(svc)for(const auto& key:data)addPlaceItems(key,cam,*renderer,*svc,revision,committedPlaces,selectedPlaces,fallback,cov,globeOn,globeOn&&globeSplined);
        for (std::uint8_t layer = 0; layer < kMeshLayers; ++layer)
            for (const auto& key : wanted[layer]){
                const TileId id{layer,key,revision};const auto cover=tileCoverage(id,cam,fallback,globeOn);nowCover[id]=cover;
                if((cover==Cover::Blank||cover==Cover::Partial)&&cov.blankNames.size()<3)cov.blankNames.push_back(tileName(id));
            }
        const std::size_t fallbackCount = cov.descendants + cov.ancestorRegions;
        std::set<TileId> pins;
        for (const auto& item : fallback) pins.insert(item.id);
        // Exact resources remain pinned while their required regional partners are loading.
        for(std::uint8_t layer=0;layer<kMeshLayers;++layer)for(const auto& key:wanted[layer])pins.insert({layer,key,revision});
        // Purpose: prefetch coarse resources only for missing required geometry, not delayed optional content.
        // Invocation: demanded scene with uncovered regions. Contract: two parent levels are OUR policy, mapped
        // through sparse manifest coverage; pin prepared dependencies. Verification: regional trace/UI tour.
        std::vector<TileKey> coarse[kMeshLayers];
        if (svc && cov.blankRegions) for (std::uint8_t layer = 0; layer < kMeshLayers; ++layer) {
            const auto& set = tilesetFor(*svc, layer);
            for (const auto& key : data) {
                if(std::none_of(cov.gaps.begin(),cov.gaps.end(),[&](const auto& gap){
                    return gap.requiredMissing.test(layer)&&coverageContains(key,gap.region);}))continue;
                TileKey up = key;
                for (int n = 0; n < 2 && up.z > 1; ++n) up = up.parent();
                int z; std::uint32_t x, y;
                if (apple::resourceTile(set, up.z, up.x, up.y, z, x, y)) {
                    const TileKey c{z, x, y};
                    if (std::find(wanted[layer].begin(),wanted[layer].end(),c)==wanted[layer].end() &&
                        std::find(coarse[layer].begin(), coarse[layer].end(), c) == coarse[layer].end())
                        coarse[layer].push_back(c);
                    pins.insert({layer, c, revision});
                }
            }
        }
        renderer->pin(pins);
        // Drop detector: a wanted tile drawn exactly last frame and not now (the user's "tiles disappear and reappear").
        const bool still = haveLastCam && cam.cx == lastCam.cx && cam.cy == lastCam.cy && cam.zoom == lastCam.zoom && cam.oblique==lastCam.oblique&&cam.pitch==lastCam.pitch&&cam.bearing==lastCam.bearing;
        // This measures selected source rectangles before renderer fade, cull and presentation, not painted pixels.
        // It sums rather than unions overlaps (including whole-view globe rectangles), so a percentage may exceed100.
        // lostPixels sums all layers; disabling an optional overlay contributes too. `still` checks the camera only,
        // not unchanged layer demand. Correlate source IDs and submitted draws before treating this as a visual drop.
        std::vector<Rect> rects[kMeshLayers];
        const auto area = [](const Rect& r) { return std::max(0.0, r[2] - r[0]) * std::max(0.0, r[3] - r[1]); };
        const auto overlap = [&](const Rect& a, const Rect& b) {
            return area({std::max(a[0], b[0]), std::max(a[1], b[1]), std::min(a[2], b[2]), std::min(a[3], b[3])});
        };
        for (const auto& item : fallback)
            rects[item.id.layer].push_back({std::max(0.0, double(item.rect[0])), std::max(double(cam.groundTop()), double(item.rect[1])),
                std::min(double(cam.widthPx), double(item.rect[2])), std::min(double(cam.heightPx-cam.groundTop()), double(item.rect[3]))});
        for (std::size_t layer = 0; layer < kMeshLayers; ++layer) {
            double covered = 0;
            for (const auto& r : rects[layer]) covered += area(r);
            coveragePct[layer] = covered * 100.0 / std::max(1.0, double(cam.widthPx) * cam.groundHeight());
            if (still) for (const auto& old : previousRects[layer]) {
                double retained = 0;
                for (const auto& r : rects[layer]) retained += overlap(old, r);
                lostPixels += std::max(0.0, area(old) - retained);
            }
        }
        std::vector<TileId> shown;
        for (const auto& [id, c] : nowCover) {
            const auto prev = lastCover.find(id);
            const bool wasExact = prev != lastCover.end() && prev->second == Cover::Exact;
            if (c == Cover::Exact && !wasExact) shown.push_back(id);
            if (!wasExact || c == Cover::Exact) continue;
            ++secDrops;
            if (still) ++secDropsStill;
            if (dropLogs < 20) {
                ++dropLogs;
                diag::log("tile drop %s exact -> %s still=%d on gpu=%d evicted last frame=%d", tileName(id).c_str(), coverName(c),
                          still ? 1 : 0, renderer->hasTile(id) ? 1 : 0, lastEvicted.count(id) ? 1 : 0);
            }
        }
        secBlankMax = std::max(secBlankMax, cov.blankRegions);
        lastCov = cov;

        std::size_t pending = 0;
        {
            std::lock_guard<std::mutex> l(mutex);
            ++renderFrame;
            // Timing owns current visible demand only: never coarse prefetch, time away from the view, or pause time.
            for(auto& [id,e]:store)if(!nowCover.count(id))e.waiting=false;
            bool queued = false;
            trafficDue = Clock::time_point::max();
            const auto trafficNow = Clock::now();
            // Street tiles on the GPU whose ground height is known: transit lines lie on that ground. Kept for a while after a street tile is
            // gone, so that a rebuilt transit tile does not lose what it had.
            static std::vector<transit::Ground> transitGround;   // render thread only
            if (!transitOn.load()) transitGround.clear();
            else for (const auto& key : wanted[2])
                if (std::none_of(transitGround.begin(), transitGround.end(), [&](const auto& g) { return g.key == key; }))
                    if (const auto owner = renderer->styleOf({2, key, revision}); owner && owner->elevation) transitGround.push_back({key, owner->elevation});
            if (transitGround.size() > 256) transitGround.erase(transitGround.begin(), transitGround.end() - 192);
            for (std::uint8_t layer = 0; layer < kMeshLayers; ++layer) {
                std::vector<TileKey> demand = cov.blankRegions ? coarse[layer] : wanted[layer];
                const auto& tail = cov.blankRegions ? wanted[layer] : coarse[layer];
                demand.insert(demand.end(), tail.begin(), tail.end());
                for (const auto& item : fallback)
                    if (item.id.layer == layer && std::find(demand.begin(), demand.end(), item.id.key) == demand.end())
                        demand.push_back(item.id.key);
                for (std::size_t i = 0; i < demand.size(); ++i) {
                    const TileId id{layer, demand[i], revision};
                    Entry& e = store[id];
                    e.lastWanted = renderFrame;
                    e.rank = i;
                    const bool onGpu = renderer->hasTile(id);
                    if (layer == kTrafficLayer && e.work == Work::None) {   // first load, new speeds every 2 minutes, retry after a failure
                        if (trafficNow >= e.dueAt || (!onGpu && !e.failed)) {
                            e.work = Work::Fetch; e.failed = false;
                            trafficJobs.push_back({id, Work::Fetch, -1, nullptr});
                            queued = true;
                        } else trafficDue = std::min(trafficDue, e.dueAt);
                    }
                    if (layer == kNumberLayer && e.work == Work::None && !onGpu) {
                        if (e.failed && trafficNow < e.dueAt) trafficDue = std::min(trafficDue, e.dueAt);
                        else { e.work = Work::Fetch; e.failed = false; numberJobs.push_back({id, Work::Fetch, -1, nullptr}); queued = true; }
                    }
                    if (layer == kTransitLayer && e.work == Work::None) {   // first load, retry after a failure, more ground height known
                        std::vector<transit::Ground> known;
                        bool more = false;
                        for (const auto& g : transitGround) if (coverageContains(g.key, id.key) || coverageContains(id.key, g.key)) { known.push_back(g); more |= !e.ground.count(g.key); }
                        if (e.failed && trafficNow < e.dueAt) trafficDue = std::min(trafficDue, e.dueAt);
                        else if (const auto line = transitLine.load(); !onGpu || e.failed || more || e.line != line) {
                            e.work = Work::Fetch; e.failed = false;
                            for (const auto& g : known) e.ground.insert(g.key);
                            e.line = line;
                            transitJobs.push_back({{id, Work::Fetch, -1, nullptr}, std::move(known), line});
                            queued = true;
                        }
                    }
                    if (onGpu) {
                        const int textZoom=styleZoom(cam.zoom + cam.zoomShift);
                        const int textLook=targetKey/kLookKeys==kLookTransit?kLookTransit:kLookBrowse;   // navigation keeps the names as they are
                        if (auto owner = renderer->styleOf(id); owner && !owner->labels.empty() &&
                            (!owner->text||owner->text->look!=textLook||!(owner->text->preparedZooms&(std::uint32_t{1}<<textZoom))) &&
                            !owner->textFailed && textPending.insert(owner.get()).second) {
                            textJobs.push_back({id, Work::Text, textZoom + textLook * kLookKeys, owner, owner->text});
                            queued = true;
                        }
                        // On screen: only its colours/widths for a new style zoom may be missing - restyle, never rebuild.
                        // Also the style zoom the renderer is drawing all tiles with (a freshly loaded tile catches up to the
                        // others), then the zooms on either side, so a zoom step finds every on-screen tile already styled and
                        // the renderer switches all of them in the same frame (vk_renderer drawTiles frameZoom, owner 2026-12-18).
                        if (e.work == Work::None)
                            for (const int z : {targetKey, renderer->frameStyleZoom(), targetKey + 1, targetKey - 1}) {
                                if (z < 0 || z % kLookKeys > 23 || z / kLookKeys != targetKey / kLookKeys || renderer->hasStyle(id, z)) continue;
                                if (auto st = renderer->styleOf(id)) {
                                    e.work = Work::Restyle;
                                    localJobs.push_back({id, Work::Restyle, z, std::move(st)});
                                    queued = true;
                                }
                                break;
                            }
                    } else if (layer != kTrafficLayer && layer != kTransitLayer && layer != kNumberLayer && e.work == Work::None && !e.failed) {
                        if (e.raw) { e.work = Work::Build; localJobs.push_back({id, Work::Build, -1, nullptr}); }
                        else if (!e.diskMiss && !cacheDir.empty()) { e.work = Work::Load; localJobs.push_back({id, Work::Load, -1, nullptr}); }
                        else { e.work = Work::Fetch; netJobs.push_back({id, Work::Fetch, -1, nullptr}); }
                        queued = true;
                    }
                    const auto visible=nowCover.find(id);
                    if(visible!=nowCover.end()&&visible->second!=Cover::Exact&&!e.waiting){e.waiting=true;e.wantedSince=Clock::now();}
                    if (e.work != Work::None) ++pending;
                }
            }
            // Release stale queued label owners promptly even while another label tile is being prepared.
            textJobs.erase(std::remove_if(textJobs.begin(),textJobs.end(),dropTextJob),textJobs.end());
            // Store bound: drop the least recently wanted entries that no frame needs and that have no job.
            if (store.size() > kRawStoreLimit) {
                std::vector<std::pair<std::uint64_t, TileId>> idle;
                for (const auto& [id, e] : store)
                    if (e.lastWanted + 2 < renderFrame && e.work == Work::None) idle.push_back({e.lastWanted, id});
                std::sort(idle.begin(), idle.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                for (std::size_t i = 0; i < idle.size() && store.size() > kRawStoreLimit; ++i) store.erase(idle[i].second);
            }
            if (queued) changed.notify_all();
        }

        {   // App pins / route lines: new state only when it changed, images to a new renderer, this frame's camera.
            static std::uint64_t marksSeen = ~0ull;            // render thread only
            static const VkRenderer* marksRenderer = nullptr;
            static MarkFades<MarkPinState> pinSnap, tileMarks;   // the app's pins; station dots, line badges and traffic icons
            static MarkFades<MarkLineState> lineSnap;
            static std::map<std::int64_t, RouteArrows> arrowSnap;
            static std::vector<int> goneImages;   // released by the app, still in use by a pin that fades out
            const double fadeNow = steadyS();
            const auto samePin = [](const MarkPinState& a, const MarkPinState& b) { return a.image == b.image && a.lat == b.lat && a.lon == b.lon; };
            const auto ownPin = [](const MarkPinState& p) { return p.scale != 1 || p.alpha < 1; };   // it has its own animation (ResultPinMotion.kt: Apple's pin pops up, swings and fades by itself)
            std::vector<std::pair<int, MarkImageState>> images;
            std::vector<int> released;
            const bool newRenderer = marksRenderer != renderer.get();
            float minZoom, liftPx;
            {
                std::lock_guard<std::mutex> l(mutex);
                minZoom = markMinZoom;
                liftPx = markLiftPx;
                if (newRenderer || markVersion != marksSeen) {
                    marksSeen = markVersion;
                    pinSnap.update({markPins.begin(), markPins.end()}, fadeNow, samePin, ownPin);
                    lineSnap.update({markLines.begin(), markLines.end()}, fadeNow, [](const auto& a, const auto& b) { return a.argb == b.argb && a.width == b.width && a.latLon == b.latLon && a.traffic == b.traffic; }, [](const auto&) { return false; });
                    arrowSnap = markArrowsOf;
                    pinSnap.sort([](const auto& a, const auto& b) { return a.z < b.z; });
                    lineSnap.sort([](const auto& a, const auto& b) { return a.z < b.z; });
                }
                if (newRenderer) { for (const auto& kv : markImages) images.push_back(kv); }
                else for (int id : markImageChanges) {
                    const auto it = markImages.find(id);
                    if (it != markImages.end()) images.push_back(*it); else released.push_back(id);
                }
                markImageChanges.clear();
            }
            marksRenderer = renderer.get();
            for (auto& [id, im] : images) if (im.rgba) renderer->markImage(id, im.w, im.h, *im.rgba);
            marksFading = pinSnap.step(fadeNow); marksFading |= lineSnap.step(fadeNow);
            goneImages.insert(goneImages.end(), released.begin(), released.end());
            goneImages.erase(std::remove_if(goneImages.begin(), goneImages.end(), [&](int id) {
                if (std::any_of(images.begin(), images.end(), [&](const auto& im) { return im.first == id; })) return true;   // the number is in use again
                if (std::any_of(pinSnap.items().begin(), pinSnap.items().end(), [&](const auto& p) { return p.state.image == id || p.state.hiddenImage == id; })) return false;
                renderer->markImageRelease(id); return true; }), goneImages.end());
            MarkFrame mf;
            mf.width = static_cast<float>(cam.widthPx); mf.height = static_cast<float>(cam.heightPx);
            // Same camera and depth as solid_globe.vert. The raised street ground writes depth too,
            // so marks on it are lifted a little in this test (globe::liftDepth).
            if (globeOn && !satelliteMode && standing && cam.tilted() && cam.zoom > minZoom) {
                mf.ground = globe::groundDepth(globeView, liftPx);
                mf.depth = mf.ground.eye[3] > 0;
            }
            const bool mountains = satelliteMode && globeOn && relief.strength > 0;   // satellite view: everything stands on its raised ground
            // Item 22: route lines follow the raised roads. The first raised picture finds the height drawn at zero (streetZero); before that marks
            // would stand at full height above it for one picture (Las Vegas: 348 px, tools-notes/highground).
            const float lineG = mountains ? 1.f : renderer->streetZeroKnown() ? renderer->terrainG() : 0.f;
            const float lineZero = mountains ? 0.f : float(renderer->streetZero());   // the height that is drawn at zero
            constexpr double kLiftM = 1.5;   // OURS: how far lines and the car stand above the ground in the hidden test only
            constexpr double kCarHalfDp = 23;   // half the white car disc (NavMapLayer NAV_PUCK_DP 46), before the tilt flattens it
            auto ground = lineG > 0 && !mountains ? renderer->groundSampler() : VkRenderer::GroundSampler{};
            if (mountains && !data.empty()) {
                ground.relief = &relief;
                double west = 1, north = 1, east = 0, south = 0;
                for (const auto& k : data) {
                    const double s = std::ldexp(1.0, -k.z);
                    west = std::min(west, k.x * s); east = std::max(east, (k.x + 1) * s); north = std::min(north, k.y * s); south = std::max(south, (k.y + 1) * s);
                }
                latLonFromWorld(west, south, ground.area[0], ground.area[1]);
                latLonFromWorld(std::min(east, 1 - 1e-9), north, ground.area[2], ground.area[3]);
            }
            std::vector<DrapedLine> routes;   // raised lines with Apple heights: the car stands on them
            {   // The location dot, under the app's own lines and pins, on the raised ground like the pins below.
                double lat = 0, lon = 0, wait = 0;
                bool shown;
                {
                    std::lock_guard<std::mutex> l(mutex);
                    shown = puck.frame(steadyS(), {cam.pixelsPerWorld(), cam.bearing, cam.pitch, globeOn ? globeView.distanceM : 0, cam.density}, lat, lon, wait, mf.triangles);
                    puckDue = shown && wait < 60 ? Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(wait)) : Clock::time_point::max();
                }
                float x = NAN, y = NAN;
                if (shown) {
                    const float m = lineG > 0 ? ground.at(lat, lon) : NAN, h = std::isnan(m) ? 0.f : (m - lineZero) * lineG;
                    if (h != 0 && globeOn) {
                        bool vis = false; float d = -1;
                        globe::project(globeView, lat * 3.141592653589793 / 180, lon * 3.141592653589793 / 180, h, x, y, vis, d);
                        if (!vis) x = NAN;
                    } else {
                        projectWith(cam, globeOn, globeView, lat, lon, x, y);
                        if (h != 0 && cam.oblique) y -= float(h * cam.pixelsPerWorld() / (40075016.686 * std::cos(lat * 3.141592653589793 / 180)) * 0.7071067811865475);
                    }
                }
                const float far = 2000;   // well off screen (a big ring may still reach in)
                if (!(x > -far && x < cam.widthPx + far && y > -far && y < cam.heightPx + far)) {
                    mf.triangles.clear();
                    std::lock_guard<std::mutex> l(mutex); puckDue = Clock::time_point::max();   // out of view: no frames for its pulse
                }
                for (auto& c : mf.triangles) { c.x += x; c.y += y; }
                static int puckLogged = -1;   // render thread only
                if (puckLogged != int(!mf.triangles.empty())) {
                    puckLogged = !mf.triangles.empty();
                    diag::log("user dot drawn=%d triangles=%zu tilt=%.0f raised=%.1f", puckLogged, mf.triangles.size() / 3, cam.pitch * 57.3, lineG > 0 ? lineG : 0.f);
                }
            }
            mf.lines.reserve(lineSnap.items().size());
            for (const auto& item : lineSnap.items()) {
                const auto& ln = item.state; const float seen = item.at(fadeNow);
                const auto paler = [&](std::uint32_t argb) { return (argb & 0xFFFFFFu) | std::uint32_t(std::lround((argb >> 24) * seen)) << 24; };
                MarkFrame::Line o; o.halfWidth = ln.width / 2; o.argb = paler(ln.argb); o.fading = seen < 1;
                o.hidden = paler(ln.hidden);
                const std::size_t n = ln.latLon.size() / 2;
                const auto arrowsAt = arrowSnap.find(item.id);
                const RouteArrows* arrows = arrowsAt != arrowSnap.end() && item.to == 1 ? &arrowsAt->second : nullptr;
                // Allow the round cap and antialias fringe to finish outside the viewport.
                const float margin = arrows ? 3 * arrows->width + 10 * arrows->point : o.halfWidth + 2.f;   // the end of an arrow that begins off screen
                // Terrain on (G > 0, last frame's): the line runs at the height Apple gives the route, over and under other roads
                // (route_drape.hpp). The 3D-button view projects each point at height * G with its own depth
                // for the depth pass; the flat 3D view lifts it on screen like map.vert (metres * G * px per metre * sin 45).
                // Lines without Apple point heights (Google routes, other overlays) lie on the ground (iOS DrapingLogic).
                DrapedLine d;
                if (lineG > 0) d = drapeLine(ln.latLon, mountains ? std::vector<float>{} : ln.heights, ground.area, [&](double la, double lo) { return ground.at(la, lo); });
                const std::size_t dn = d.metres.size();
                if (dn > 1) {   // DBG/routez (owner 2026-12-23 "in 3D mode route lines are not attached"): drawn line vs ground
                    static double lastRouteZLog = 0;
                    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
                    if (ln.heights.size() == n && nowS - lastRouteZLog > 5) {
                        lastRouteZLog = nowS;
                        std::size_t known = 0, hi = 0, lo = 0; float most = -1e9f, least = 1e9f;
                        for (std::size_t i = 0; i < dn; ++i) {
                            const float g = ground.at(d.latLon[2 * i], d.latLon[2 * i + 1]), e = d.metres[i] - g;
                            if (std::isnan(e)) continue;
                            ++known;
                            if (e > most) { most = e; hi = i; }
                            if (e < least) { least = e; lo = i; }
                        }
                        if (known) diag::log("DBG/routez G=%.2f globe=%d n=%zu drawn=%zu on ground=%zu highest %+.1f at %.5f,%.5f h=%.1f lowest %+.1f at %.5f,%.5f h=%.1f",
                            lineG, globeOn ? 1 : 0, n, dn, known, most, d.latLon[2 * hi], d.latLon[2 * hi + 1], d.metres[hi],
                            least, d.latLon[2 * lo], d.latLon[2 * lo + 1], d.metres[lo]);
                    }
                }
                std::vector<double> path = dn > 1 ? d.latLon : ln.latLon;
                std::vector<float> h = dn > 1 ? d.metres : std::vector<float>{}, along, seenAlong;
                if (!ln.traffic.parts.empty() || arrows) trafficPoints(ln.traffic, path, h, along);   // slow traffic: its colours need points of their own
                const std::size_t pn = path.size() / 2;
                if (dn > 1 && globeOn) {
                    for (float& m : h) m = (m - lineZero) * lineG;
                    o.xy = globe::projectLineDegrees(globeView, path.data(), h.data(), pn, margin, mf.depth ? &o.depth : nullptr,
                                                     along.empty() ? nullptr : along.data(), along.empty() ? nullptr : &seenAlong);
                    o.slope.reserve(o.depth.size());
                    for (std::size_t i = 0; i < o.depth.size(); ++i) {
                        o.slope.push_back(globe::groundDepthSlope(globeView, o.xy[2 * i + 1], o.depth[i]));
                        o.depth[i] = globe::liftDepth(globeView, o.xy[2 * i + 1], o.depth[i], kLiftM, o.halfWidth);
                    }
                } else {
                    if (globeOn && !along.empty()) o.xy = globe::projectLineDegrees(globeView, path.data(), nullptr, pn, margin, nullptr, along.data(), &seenAlong);
                    else { o.xy = projectLineWith(cam, globeOn, globeView, path.data(), pn, margin); seenAlong = std::move(along); }
                    if (dn > 1 && cam.oblique && o.xy.size() == 2 * pn)
                        for (std::size_t i = 0; i < pn; ++i) {
                            const double ppm = cam.pixelsPerWorld() / (40075016.686 * std::cos(path[2 * i] * 3.141592653589793 / 180));
                            if (!std::isnan(o.xy[2 * i + 1])) o.xy[2 * i + 1] -= float((h[i] - lineZero) * lineG * ppm * 0.7071067811865475);
                        }
                }
                if (!seenAlong.empty() && !ln.traffic.parts.empty()) o.colours = trafficColours(ln.traffic, o.argb, seenAlong);
                if (arrows) {
                    const auto corners = routeArrows(*arrows, o.xy, seenAlong);
                    MarkFrame::Strip strip; strip.image = arrows->picture; strip.corners.reserve(2 * corners.size());
                    for (const int inside : {0, 1})   // the whole shape in the colour of the edge, then its inside (the picture's right half)
                        for (const auto& c : corners) strip.corners.push_back({c.x, c.y, (c.u + float(inside)) / 2, c.v, paler(arrows->colours[(c.current > 0 ? 2 : 0) + (inside ? 0 : 1)])});
                    static std::size_t arrowsLogged = ~std::size_t{0};   // render thread only
                    if (arrowsLogged != corners.size() / 3 && (arrowsLogged == ~std::size_t{0} || !arrowsLogged != corners.empty())) {
                        arrowsLogged = corners.size() / 3;
                        diag::log("route arrows triangles=%zu turns=%zu current=%d width=%.1f all=%d", arrowsLogged, arrows->spans.size() / 2, arrows->current, arrows->width, arrows->all ? 1 : 0);
                    }
                    if (!strip.corners.empty()) mf.strips.push_back(std::move(strip));
                }
                if (dn > 1 && ln.heights.size() == n) routes.push_back(std::move(d));
                mf.lines.push_back(std::move(o));
            }
            // Station dots of the transit lines in view, under the app's own pins (transit.hpp). Render thread only.
            static std::map<std::array<std::uint32_t, 4>, int> dotImages;   // size and shape, colour, length, density
            static int dotImage = 0x40000000;                               // image numbers far above the app's own
            static std::map<int, std::array<float, 2>> dotSizes;            // by image number, pixels
            static std::map<std::shared_ptr<const Picture>, int> badgeImages;   // keeps the pictures alive while their numbers are in use
            std::vector<std::pair<std::int64_t, MarkPinState>> mapPins;
            const auto placeId = [](double lat, double lon, double more) { std::size_t h = 0; for (const double v : {lat, lon, more}) h = h * 1000003 ^ std::hash<double>{}(v); return std::int64_t(h); };
            std::vector<LabelTap> shownDots;
            std::vector<std::shared_ptr<const MeshStyle>> shownLines;
            if (newRenderer) { dotImages.clear(); badgeImages.clear(); }
            if (transitOn.load() && !satelliteMode) {
                std::vector<std::shared_ptr<const MeshStyle>> owners;
                std::vector<const MeshStyle*> tiles;
                std::set<TileId> seen;
                for (const auto& item : fallback) if (item.id.layer == kTransitLayer && seen.insert(item.id).second)
                    if (auto owner = renderer->styleOf(item.id); owner) {
                        if (!owner->tracks.empty()) shownLines.push_back(owner);
                        if (!owner->stations.empty() || !owner->badges.empty()) { tiles.push_back(owner.get()); owners.push_back(std::move(owner)); }
                    }
                if (dotImages.size() > 512) { for (const auto& [k, id] : dotImages) renderer->markImageRelease(id); dotImages.clear(); dotSizes.clear(); }
                if (badgeImages.size() > 512) { for (const auto& [k, id] : badgeImages) renderer->markImageRelease(id); badgeImages.clear(); }
                const float density = float(cam.density);
                const double cs = std::cos(cam.bearing), sn = std::sin(cam.bearing);
                std::size_t white = 0;
                std::vector<transit::Taken> taken;
                for (const auto& d : transit::dots(tiles, labelZoom(cam.zoom + cam.zoomShift), targetZoom, cam.pixelsPerWorld(), density, taken)) {
                    const auto& m = *d.mark;
                    const auto [at, fresh] = dotImages.try_emplace({std::uint32_t(d.size) * 2 + m.white, m.argb, std::uint32_t(std::lround(m.length * 4)), std::uint32_t(std::lround(density * 100))}, dotImage);
                    auto& image = dotSizes[at->second];
                    if (fresh) {
                        auto pic = transit::picture(m, d.size, density);
                        image = {float(pic.w), float(pic.h)};
                        renderer->markImage(dotImage++, pic.w, pic.h, std::move(pic.rgba));
                    }
                    // East / north turned with the map to right / down on screen.
                    const double right = m.dir[0] * cs - m.dir[1] * sn, down = -(m.dir[0] * sn + m.dir[1] * cs);
                    MarkPinState p;
                    p.image = at->second; p.lat = m.lat; p.lon = m.lon;
                    p.u = .5f - float(right * m.offset * density) / image[0]; p.v = .5f - float(down * m.offset * density) / image[1];
                    p.rot = m.white ? float(std::atan2(down, right) * 180 / 3.141592653589793) : 0;
                    mapPins.push_back({placeId(m.lat, m.lon, m.offset), p});
                    if (m.place) { LabelTap t; t.lat = p.lat; t.lon = p.lon; t.place = m.place; const float r = 6 * density; t.box = {-r, -r, r, r}; shownDots.push_back(std::move(t)); }
                    white += m.white;
                }
                const std::size_t dotCount = mapPins.size();
                std::map<int, int> badgeCount;   // a badge moves along its line while zooming: known by its picture and how many came before it
                for (const auto& b : transit::badges(tiles, labelZoom(cam.zoom + cam.zoomShift), targetZoom, cam.pixelsPerWorld(), density, cam.bearing, std::move(taken))) {
                    const auto [at, fresh] = badgeImages.try_emplace(b.picture, dotImage);
                    if (fresh) renderer->markImage(dotImage++, b.picture->w, b.picture->h, b.picture->rgba);
                    MarkPinState p;
                    p.image = at->second; p.u = p.v = .5f;
                    p.lon = b.x / cam.pixelsPerWorld() * 360 - 180;
                    p.lat = std::atan(std::sinh(3.141592653589793 * (1 - 2 * b.y / cam.pixelsPerWorld()))) * 180 / 3.141592653589793;
                    mapPins.push_back({placeId(p.image, badgeCount[p.image]++, -1), p});
                }
                static std::array<std::size_t, 4> logged{};
                const std::array<std::size_t, 4> now{tiles.size(), dotCount, white, mapPins.size() - dotCount};
                static auto loggedAt = Clock::time_point{};
                if (now != logged && Clock::now() - loggedAt > std::chrono::seconds(2)) {
                    logged = now; loggedAt = Clock::now();
                    diag::log("transit dots tiles=%zu dots=%zu interchanges=%zu badges=%zu pictures=%zu zoom=%.2f", now[0], now[1], now[2], now[3], dotImages.size() + badgeImages.size(), cam.zoom + cam.zoomShift);
                }
            }
            // Accidents, roadwork and closures of the traffic tiles in view, over the transit dots. Render thread only.
            static std::map<std::shared_ptr<const Picture>, int> incidentImages;
            std::vector<ShownIncident> shownIncidents;
            if (newRenderer) incidentImages.clear();
            if (trafficOn.load() && !satelliteMode) {
                struct Found { const TrafficIncident* what; double x, y; float reach; std::shared_ptr<const Picture> picture; };
                std::vector<std::shared_ptr<const MeshStyle>> owners;
                std::set<TileId> seen;
                std::vector<Found> found;
                const float density = float(cam.density);
                const double zoom = labelZoom(cam.zoom + cam.zoomShift);
                const auto label = std::size_t(std::clamp(int(std::floor(zoom)), 0, 23));
                for (const auto& item : fallback) if (item.id.layer == kTrafficLayer && seen.insert(item.id).second)
                    if (auto owner = renderer->styleOf(item.id); owner && !owner->incidents.empty()) {
                        for (const auto& i : owner->incidents) {
                            if (!i.size[label] || zoom < i.from || zoom > i.to) continue;
                            float points = 0;
                            auto picture = incidentPicture(i.kind, i.size[label], density, points);
                            if (!picture) continue;
                            double wx, wy;
                            worldFromLatLon(i.lat, i.lon, wx, wy);
                            found.push_back({&i, wx * cam.pixelsPerWorld(), wy * cam.pixelsPerWorld(), points / 2 * density, std::move(picture)});
                        }
                        owners.push_back(std::move(owner));
                    }
                // OURS: the ones Apple shows from further out win, then accidents and closures; one that would touch a better one is left out.
                std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
                    const auto key = [](const Found& f) { return std::make_tuple(f.what->from, f.what->kind == 1 ? 0 : f.what->kind == 3 ? 1 : 2, f.what->kind, f.what->lat, f.what->lon); };
                    return key(a) < key(b); });
                std::vector<const Found*> kept;
                for (const auto& f : found) if (std::none_of(kept.begin(), kept.end(), [&](const auto* k) { return std::hypot(k->x - f.x, k->y - f.y) < k->reach + f.reach; })) kept.push_back(&f);
                for (auto it = kept.rbegin(); it != kept.rend(); ++it) {   // the best on top
                    const auto& f = **it;
                    const auto [at, fresh] = incidentImages.try_emplace(f.picture, dotImage);
                    if (fresh) renderer->markImage(dotImage++, f.picture->w, f.picture->h, f.picture->rgba);
                    MarkPinState p;
                    p.image = at->second; p.lat = f.what->lat; p.lon = f.what->lon; p.u = p.v = .5f;
                    shownIncidents.push_back({*f.what, f.reach});
                    mapPins.push_back({placeId(p.lat, p.lon, 1000 + f.what->kind), p});
                }
                static std::array<std::size_t, 2> logged{};
                static auto loggedAt = Clock::time_point{};
                if (const std::array<std::size_t, 2> now{found.size(), kept.size()}; now != logged && Clock::now() - loggedAt > std::chrono::seconds(2)) {
                    logged = now; loggedAt = Clock::now();
                    diag::log("traffic incidents in range=%zu shown=%zu tiles=%zu zoom=%.2f", now[0], now[1], owners.size(), zoom);
                }
            }
            { std::lock_guard<std::mutex> l(mutex); dotTaps = std::move(shownDots); incidentTaps.swap(shownIncidents); transitShown.swap(shownLines); transitShownZoom = targetZoom; }
            tileMarks.update(std::move(mapPins), fadeNow, [](const auto&, const auto&) { return false; }, [](const auto&) { return false; });
            marksFading |= tileMarks.step(fadeNow);
            mf.pins.reserve(tileMarks.items().size() + pinSnap.items().size());
            for (const auto* fades : {&tileMarks, &pinSnap}) for (const auto& item : fades->items()) {
                const auto& p = item.state;
                MarkFrame::Pin o; o.scale = p.scale; o.image = p.image; o.anchorU = p.u; o.anchorV = p.v; o.alpha = p.alpha * item.at(fadeNow); o.rotationDeg = p.rot;
                if (p.hiddenImage) {
                    o.hiddenImage = p.hiddenImage;
                    o.hiddenAlpha = p.hiddenAlpha;
                    o.squash = p.ground ? float(std::cos(cam.pitch)) : 1.f;
                    o.rotationDeg = std::isfinite(p.rot) ? p.rot - float(cam.bearing * 180 / 3.141592653589793) : 0.f;
                }
                // Pins and the location dot follow the raised ground (height audit pins/puck: iOS MercatorTerrainAnchor::
                // followsTerrain): anchor at ground metres * G; the 3D-button view projects it there with its own depth,
                // the flat 3D view lifts it on screen like map.vert. G = 0 (flat map, globe, terrain off): as before.
                // The car (an image lying on the map) takes its route's height within 20 m of it, so it stays on bridges.
                float pinM = NAN;
                if (p.ground) for (const auto& route : routes) if (std::isnan(pinM)) pinM = lineHeightNear(route, p.lat, p.lon, 20);
                if (std::isnan(pinM) && lineG > 0) pinM = ground.at(p.lat, p.lon);
                const float pinH = std::isnan(pinM) ? 0.f : (pinM - lineZero) * lineG;
                if (!std::isnan(pinM) && globeOn) {
                    bool vis = false; float d = -1;
                    globe::project(globeView, p.lat * 3.141592653589793 / 180, p.lon * 3.141592653589793 / 180, pinH, o.x, o.y, vis, d);
                    if (!vis) { o.x = NAN; o.y = NAN; }
                    else if (mf.depth) {
                        o.depth = globe::liftDepth(globeView, o.y, d, kLiftM, p.ground ? kCarHalfDp * o.squash * cam.density : 0);
                        if (p.ground) o.depthSlope = globe::groundDepthSlope(globeView, o.y, d);
                    }
                } else {
                    projectWith(cam, globeOn, globeView, p.lat, p.lon, o.x, o.y);
                    if (pinH != 0 && cam.oblique && !std::isnan(o.y))
                        o.y -= float(pinH * cam.pixelsPerWorld() / (40075016.686 * std::cos(p.lat * 3.141592653589793 / 180)) * 0.7071067811865475);
                }
                o.y += p.shiftY;
                if (!std::isnan(o.x) && !std::isnan(o.y)) mf.pins.push_back(o);
            }
            renderer->setMarks(std::move(mf));
        }
        { std::lock_guard<std::mutex> l(mutex); renderer->setGlass(glassPieces, glassSaturation); }
        double cpuMs = 0;
        VkRenderer::FrameStats stats;
        {   // The floor button: which place it belongs to now, and which floors are painted.
            static std::uint64_t place = 0;   // render thread only
            std::vector<std::shared_ptr<const MeshStyle>> plans;
            if (indoorShown.load()) for (const auto& item : fallback) if (item.id.layer == kIndoorLayer)
                if (auto owner = renderer->styleOf(item.id); owner && !owner->floors.empty() && std::find(plans.begin(), plans.end(), owner) == plans.end()) plans.push_back(std::move(owner));
            std::lock_guard<std::mutex> l(mutex);
            auto button = indoor::button(plans, cam.cx, cam.cy, place, floorChoice);
            if (!button.rows.empty() && button.first != button.shown) { floorChoice.chosen[button.venue] = button.first; button.shown = button.first; }
            const std::uint64_t now = button.rows.empty() ? 0 : button.venue;
            if (now != place) diag::log("indoor place %llu floors=%zu shown=%d", static_cast<unsigned long long>(now), button.rows.size(), button.shown);
            place = now;
            renderer->setFloors(floorChoice);
            indoorButton = std::move(button);
        }
        const bool frameMarkings=markingsVisible.load();renderer->setMarkingsVisible(frameMarkings);renderer->setBuildingLines(buildingLines.load());if(static std::uint64_t seen=~0ull;seen!=pinnedVersion.load()){std::lock_guard<std::mutex> l(mutex);seen=pinnedVersion.load();hiddenPlace=pinnedHide;}renderer->setHiddenPlaces(!placeIcons.load(),hiddenPlace);renderer->setBuildings3d(standing);renderer->setCamera(cam);
        frameItems=fallback;
        // Satellite mode: no vector items (no map, labels, buildings, landmarks); OURS grey where imagery is missing.
        const auto result = renderer->drawTiles(satelliteMode ? kNoItems : frameItems, targetKey,
                                                satelliteMode ? 0xFF7F7F7Fu : 0xFFF9F5EDu, error, cpuMs, stats);
        publishLabelTaps(*renderer);
        // Upload backlog draws another frame; all other arrivals and touches wake the condition variable.
        redraw = !pendingUploads.empty() || stats.labels.retry || renderer->fading() || flyoverNeedsFrame || reliefMoving || renderer->streetZeroMoving() || marksFading || sinking; // bounded atlas transfer/retirement backlog; rasters wake by event; Flyover fades/uploads/sorts
        if (result == VkRenderer::Result::Failed) { fail("draw: " + error); renderer.reset(); releaseResults(pendingUploads); continue; }
        if (result == VkRenderer::Result::Retry) { redraw = true; continue; }
        if (result == VkRenderer::Result::Recreate) {
            refreshFadeScene=true; // physical extent/pre-rotation may have changed; reproject retained world content
            if (!renderer->recreateSwapchain(error)) { fail("swapchain: " + error); renderer.reset(); releaseResults(pendingUploads); continue; }
            redraw = true;
            continue;
        }
        std::vector<transit::Ground> streets;   // for the map API below
        if (!satelliteMode && renderer->terrainG() > 0) {
            std::set<TileKey> had;
            for (const auto& item : frameItems) if (item.id.layer == 2 && had.insert(item.id.key).second)
                if (const auto owner = renderer->styleOf(item.id); owner && owner->elevation && owner->elevation->valid()) streets.push_back({item.id.key, owner->elevation});
        }
        // Only a presented frame becomes the comparison/continuity baseline. A retry or out-of-date swapchain did not
        // show this camera; treating it as presented would compare rectangles from two different views as stationary.
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (frameGeneration == surfaceGeneration && !goneRequested)
                completeSurfaceRedrawLocked(frameRedrawTicket, "presented");
            presentedView.cam = cam; presentedView.globe = globeOn; ++presentedView.id;   // map API (project/unproject)
            const bool mountains = satelliteMode && globeOn && relief.strength > 0;
            presentedView.relief = nullptr;
            if (mountains) {
                auto shown = std::make_shared<SatRelief>();   // without the ranges, which only the tile choice uses
                shown->strength = relief.strength; shown->zero = relief.zero; shown->rasters = relief.rasters;
                presentedView.relief = std::move(shown);
            }
            presentedView.lift = mountains ? 1.f : satelliteMode ? 0.f : renderer->terrainG(); presentedView.zero = mountains || satelliteMode ? 0 : renderer->streetZero(); presentedView.streets = std::move(streets);
            for(const auto& id:shown){auto it=store.find(id);if(it==store.end()||!it->second.waiting)continue;
                it->second.waiting=false;const double waited=msSince(it->second.wantedSince);++secShown;secWaitMax=std::max(secWaitMax,waited);
                if(waited>1000&&slowLogs<10){++slowLogs;diag::log("slow tile %s on screen after ms=%.0f builds=%u",tileName(id).c_str(),waited,it->second.builds);}
            }
        }
        // Log the actual presented option, not a newer UI value that may have arrived while this frame waited.
        if(lastMarkingsPresented!=int(frameMarkings)){
            lastMarkingsPresented=frameMarkings;diag::log("markings presented visible=%d lanes=%zu crosswalks=%zu",
                frameMarkings?1:0,stats.detailLanes,stats.detailCrosswalks);
        }
        // Purpose: expose actual displayed3D state/geometry through the existing bounded uploader, no polling.
        // Invocation: successful demanded presentation; contract: emit once per mode change, then existing summary cadence.
        // Verification: Actions3D/off phases reject a flag-only scene with no solid triangles.
        static int lastOblique=-1;
        if(lastOblique!=int(cam.oblique)){
            lastOblique=cam.oblique;
            diag::log("buildings presented oblique=%d triangles=%zu",cam.oblique?1:0,stats.solidTriangles);
        }
        lastCover = std::move(nowCover);
        lastCam = cam;
        haveLastCam = true;
        lastPending = pending;
        committedPlaces=std::move(selectedPlaces);
        for(std::size_t layer=0;layer<kMeshLayers;++layer)previousRects[layer]=std::move(rects[layer]);
        // Eviction AFTER the frame is recorded: a tile drawn this frame or uploaded in the last 2 frames is never dropped.
        const std::size_t keep = kMeshLayers * static_cast<std::size_t>((9 + cam.widthPx / 512) * (9 + cam.heightPx / 512));
        const auto evicted = renderer->evict(keep, kGpuBudget);
        lastEvicted.clear();
        for (const auto& ev : evicted) lastEvicted.insert(ev.id);
        secEvicted += evicted.size();
        for (const auto& ev : evicted) { if (ev.far) ++secEvictFar; secEvictBytes += ev.bytes; }

        ++frames;
        const auto presentedAt = Clock::now();
        const bool active = touching.load();
        if (lastPresent != Clock::time_point{} && active && wasActive) {
            const double gap = std::chrono::duration<double, std::milli>(presentedAt - lastPresent).count();
            gapMax = std::max(gapMax, gap);
            if (gap > 50) ++hitches;
        }
        lastPresent = presentedAt;
        wasActive = active;
        secondCpu.push_back(cpuMs);
        for (std::size_t i = 0; i < secondVkStages.size(); ++i)
            secondVkStages[i] = std::max(secondVkStages[i], stats.wallStages[i]);
        secondDetailDraws[0] = std::max(secondDetailDraws[0], stats.detailSurfaces);
        secondDetailDraws[1] = std::max(secondDetailDraws[1], stats.detailLanes);
        secondDetailDraws[2] = std::max(secondDetailDraws[2], stats.detailCrosswalks);
        secondLoop.push_back(msSince(loopStart));
        secondFallbackMax = std::max(secondFallbackMax, fallbackCount);
        if (frames <= 3) diag::log("frame %d presented cpu ms=%.2f tiles=%zu", frames, cpuMs, stats.tiles);
        if (renderer->takeJustPresentedScene() && !loggedFirstTileFrame) {
            loggedFirstTileFrame = true;
            diag::log("tile frame ms since start=%.0f", msSince(startClock));
        }
        if (Clock::now() - secondStart >= std::chrono::seconds(1)) {
            const double elapsed = std::chrono::duration<double>(Clock::now() - secondStart).count();
            std::sort(secondCpu.begin(), secondCpu.end());
            std::sort(secondLoop.begin(), secondLoop.end());
            // fallback = the most wanted-tile pieces drawn from another level in any one frame of this second.
            // Purpose: identify the actual wall-time owner behind the observed software-Vulkan frame gaps.
            // Invocation: existing once-per-second render diagnostics. Contract: maxima of disjoint frame intervals;
            // existing bounded uploader, no new timer/UI update, no GPU timestamp or CPU attribution claim.
            // Verification: next Actions tour and uploaded phone log; all frame/coverage acceptance stays intact.
            diag::log("vk stage wall ms max fence=%.2f acquire=%.2f record=%.2f submit=%.2f present=%.2f",
                      secondVkStages[0], secondVkStages[1], secondVkStages[2], secondVkStages[3], secondVkStages[4]);
            // Existing bounded upload/cadence, no extra timer or per-frame logging; counts prove submitted labels.
            // Actual command/quad counts expose batching through the existing bounded auto-uploader.
            diag::log("labels draw roads=%zu places=%zu pois=%zu shields=%zu quads=%zu pending=%zu atlas MB=%.2f uploadedBytes=%zu drawCalls=%zu submittedQuads=%zu alternates=%zu layoutWorkerMs=%.2f",stats.labels.roads,
                      stats.labels.places,stats.labels.pois,stats.labels.shields,stats.labels.quads,stats.labels.pending,stats.labels.atlasBytes/1048576.0,stats.labels.uploadedBytes,stats.labels.drawCalls,stats.labels.submittedQuads,stats.labels.alternates,stats.labels.layoutWorkerMs);
            diag::log("footprints draw parts=%zu",stats.footprints);
            diag::log("buildings presented oblique=%d triangles=%zu",cam.oblique?1:0,stats.solidTriangles);
            diag::log("frames n=%zu cpu ms p50=%.2f max=%.2f zoom=%.2f data z=%d wanted base=%zu roads=%zu drawn=%zu fallback=%zu "
                      "gpu tiles=%zu pending=%zu loop ms p50=%.2f max=%.2f gap max ms=%.0f hitches=%d", secondCpu.size(),
                      secondCpu[secondCpu.size() / 2], secondCpu.back(), cam.zoom, data.empty() ? -1 : data[0].z, wanted[0].size(),
                      wanted[1].size(), stats.tiles, secondFallbackMax, renderer->tileCount(), pending,
                      secondLoop[secondLoop.size() / 2], secondLoop.back(), gapMax, hitches);
            diag::log("pipeline uploads=%zu upload ms=%.1f waiting=%zu restyled=%zu evicted=%zu gpu MB base=%.2f roads=%.2f "
                      "cover exact=%zu below=%zu above=%zu blank=%zu blank max=%zu drops=%zu still=%zu shown=%zu wait max ms=%.0f detail MB=%.2f buildings MB=%.2f text MB=%.2f",
                      secUploads, secUploadMs, pendingUploads.size(), secRestyled, secEvicted, renderer->layerBytes(0) / 1048576.0,
                      renderer->layerBytes(1) / 1048576.0, lastCov.exact, lastCov.descendants, lastCov.ancestorRegions,
                      lastCov.blankRegions, secBlankMax, secDrops, secDropsStill, secShown, secWaitMax, renderer->layerBytes(2) / 1048576.0,
                      renderer->layerBytes(3)/1048576.0,stats.labels.gpuBytes/1048576.0);
            diag::log("coverage base pct=%.4f roads pct=%.4f lost still px=%.3f revision=%llu pending=%zu touch=%d",
                      coveragePct[0], coveragePct[1], lostPixels, static_cast<unsigned long long>(revision), pending, active ? 1 : 0);
            if (secEvicted)
                diag::log("memory evict far=%zu budget=%zu freed MB=%.2f gpu tiles=%zu", secEvictFar, secEvicted - secEvictFar,
                          secEvictBytes / 1048576.0, renderer->tileCount());
            // Purpose: retain actual colour-draw evidence beside decoded counts, once per existing summary interval.
            // Contract: per-frame maxima; no new timer, UI work or log sink. Verification: tour requires all three kinds.
            diag::log("detail draw surfaces=%zu lanes=%zu crosswalks=%zu", secondDetailDraws[0], secondDetailDraws[1], secondDetailDraws[2]);
            if (!lastCov.blankNames.empty()) {
                std::string names;
                for (const auto& n : lastCov.blankNames) names += (names.empty() ? "" : ", ") + n;
                diag::log("blank tiles (nothing above or below on the GPU): %s", names.c_str());
            }
            Counters c;
            std::size_t netQ, localQ, textQ;
            {
                std::lock_guard<std::mutex> l(mutex);
                c = counters;
                counters = Counters{};
                netQ = netJobs.size();
                localQ = localJobs.size();
                textQ = textPending.size();
            }
            diag::log("loading net queue=%zu local queue=%zu fetch started=%llu shared=%llu done=%llu KB=%.0f failed=%llu ms max=%.0f disk hit=%llu "
                      "miss=%llu bad=%llu write=%llu KB=%.0f fail=%llu builds=%llu duplicate=%llu ms max=%.0f loads=%llu ms max=%.0f "
                      "restyles=%llu ms max=%.1f stale dropped=%llu text pending=%zu", netQ, localQ, c.fetchStarted, c.fetchShared, c.fetched, c.fetchBytes / 1024.0,
                      c.fetchFailed, c.fetchMsMax, c.diskHits, c.diskMisses, c.diskBad, c.diskWrites, c.diskWriteBytes / 1024.0,
                      c.diskWriteFails, c.builds, c.duplicateBuilds, c.buildMsMax, c.loads, c.loadMsMax, c.restyles, c.restyleMsMax,
                      c.staleDropped, textQ);
            const double cpuNow = processCpuSeconds();
            const double cpuPct = (cpuNow - lastCpuSeconds) / std::max(1e-3, std::chrono::duration<double>(Clock::now() - lastCpuAt).count()) * 100.0;
            diag::log("process rss MB=%.0f cpu %%=%.0f thermal=%d headroom=%.2f log dropped=%llu log posts failed=%llu", rssMb(), cpuPct,
                      thermal.now(), thermal.room(), diag::dropped(), diag::failedPosts());
            // Purpose: keep per-thread CPU percentages meaningful after event-driven idle gaps and HOME/resume.
            // Invocation: existing bounded diagnostics only; no new wakeup or UI work. Contract: counter delta divided
            // by the measured steady-clock interval, never by five presumed render-summary ticks.
            // Verification: compare logged interval/percentages with TourTest's independent /proc samples on Actions.
            const auto threadAt = Clock::now();
            const double threadSeconds = std::chrono::duration<double>(threadAt - lastThreadAt).count();
            if (threadSeconds >= 5.0) {
                diag::log("threads cpu %% %s interval s=%.3f", threadCpu(threadLast, threadSeconds).c_str(), threadSeconds);
                lastThreadAt = threadAt;
            }
            (void)elapsed;
            lastCpuSeconds = cpuNow;
            lastCpuAt = Clock::now();
            secondCpu.clear();
            secondVkStages.fill(0);
            secondDetailDraws.fill(0);
            secondLoop.clear();
            secondFallbackMax = 0;
            gapMax = 0; hitches = 0; dropLogs = 0; slowLogs = 0;
            secUploads = secRestyled = secEvicted = secDrops = secDropsStill = secShown = secBlankMax = 0;
            secEvictFar = secEvictBytes = 0;
            secUploadMs = secWaitMax = 0;
            lostPixels = 0;
            secondStart = Clock::now();
        }
        // The small overlay follows the first frame, at most one moving summary per second, and the settled result.
        // This cadence is UI policy, not an iOS rendering rule; it never schedules a map frame or a background timer.
        if (lastStatusAt == Clock::time_point{} || presentedAt - lastStatusAt >= std::chrono::seconds(1) ||
            (!active && pending == 0 && !redraw)) {
            std::lock_guard<std::mutex> l(mutex);
            char text[160];
            std::snprintf(text, sizeof text, "zoom %.2f, data z%d, tiles %zu (+%zu pending), last cpu %.2f ms", cam.zoom + cam.zoomShift,
                          data.empty() ? -1 : data[0].z, stats.tiles, pending, cpuMs);
            frameLine = text;
            publishStatusLocked();
            lastStatusAt = presentedAt;
        }
    }
}
}  // namespace

void setOfflineDir(const std::string& dir) { offlineDir = dir; }
void setOfflineFirst(bool on) { offlineFirst = on; }
void start(AAssetManager* assets, const std::string& device, const std::string& diagUrl, const std::string& buildId,
           const std::string& tileCacheDir,const std::function<void()>& initializeText) {
    {
        std::lock_guard<std::mutex> l(mutex);
        if (started) return;
        started = true;
        startClock = Clock::now();
        cacheDir = tileCacheDir;   // before any worker thread exists (they are started by the load thread below)
        // Screen density for line widths (points -> pixels): dpi / 160, Android's definition of one density-independent point.
        if (AConfiguration* config = AConfiguration_new()) {
            AConfiguration_fromAssetManager(config, assets);
            const int dpi = AConfiguration_getDensity(config);
            AConfiguration_delete(config);
            if (dpi > 0 && dpi < 0xfffe) density = static_cast<float>(dpi) / 160.f;
        }
    }
    std::string pem;
    if (AAsset* a = AAssetManager_open(assets, "cacert.pem", AASSET_MODE_BUFFER)) {
        const auto* data = static_cast<const char*>(AAsset_getBuffer(a));
        if (data) pem.assign(data, static_cast<std::size_t>(AAsset_getLength(a)));
        AAsset_close(a);
    }
    const bool netReady = net::init(pem);
    diag::start(diagUrl, device, buildId);
    diag::log("session start device=%s build=%s caBytes=%zu density=%.2f upload=%s", device.c_str(), buildId.c_str(), net::caBytes(), density,
              diagUrl.empty() ? "off" : "on");
    if (pem.empty()) { fail("CA bundle asset missing"); return; }
    if (!netReady) { fail("curl_global_init failed"); return; }
    // Initialize short JNI class binding after TLS/auto-upload; core-load owns all asset/font initialization.
    // The synchronous callback retains no JNI environment after start returns. Verification: Actions startup/error path.
    try {initializeText();}catch(const std::exception& e){fail(std::string("text initialization: ")+e.what());return;}
    if (!cacheDir.empty() && mkdir(cacheDir.c_str(), 0700) != 0 && errno != EEXIST) {
        diag::log("disk cache off: mkdir %s: %s", cacheDir.c_str(), std::strerror(errno));   // the map still works, from the network
        std::lock_guard<std::mutex> l(mutex);
        cacheDir.clear();
    }
    // The render thread is the only owner of window references; surface()/surfaceGone() check renderRunning so that a
    // failed start can never leave a window reference held or a surfaceGone() waiting for a thread that does not exist.
    try {
        { std::lock_guard<std::mutex> l(mutex); renderRunning = true; }
        std::thread(renderLoop).detach();
    } catch (const std::exception& e) {
        { std::lock_guard<std::mutex> l(mutex); renderRunning = false; }
        fail(std::string("render thread: ") + e.what());
        return;
    }
    try {
        std::thread(load).detach();
    } catch (const std::exception& e) {
        fail(std::string("load thread: ") + e.what());
    }
}

void surface(ANativeWindow* window, int width, int height) {
    std::lock_guard<std::mutex> l(mutex);
    diag::log("surface %dx%d window=%p", width, height, static_cast<void*>(window));
    if (!renderRunning) {               // startup failed: nothing will ever draw into or release it
        ANativeWindow_release(window);
        return;
    }
    ++surfaceGeneration;
    completeSurfaceRedrawLocked(redrawRequested, "superseded");
    if (window == currentWindow || window == pendingWindow) {
        ANativeWindow_release(window);   // same window: only the size changed
        resized = true;
    } else {
        if (pendingWindow) ANativeWindow_release(pendingWindow);
        pendingWindow = window;
    }
    changed.notify_all();
}

void surfaceGone() {
    std::unique_lock<std::mutex> l(mutex);
    if (!renderRunning || (!currentWindow && !pendingWindow)) return;
    ++surfaceGeneration; // invalidate any in-flight acknowledgement before requesting actual release
    goneRequested = true; goneDone = false;
    changed.notify_all();
    // Android: after surfaceDestroyed returns the surface must not be touched, so this waits for the real release (no
    // give-up timeout). NOT time-bounded overall: image acquire waits at most 1 s, but fence waits and the device-idle wait
    // in teardown have no timeout (a hung GPU would hang here, which is logged every second, rather than use a dead surface).
    for (int seconds = 1; !released.wait_for(l, std::chrono::seconds(1), [] { return goneDone; }); ++seconds)
        diag::log("surfaceGone still waiting for the render thread (%d s)", seconds);
}

std::uint64_t requestSurfaceRedraw() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!renderRunning || goneRequested || (!currentWindow && !pendingWindow)) {
        diag::log("surface redraw skipped: no live render surface");
        return 0;
    }
    const auto ticket = ++redrawRequested;
    dirty = true;
    changed.notify_all();
    diag::log("surface redraw requested ticket=%llu generation=%llu", static_cast<unsigned long long>(ticket),
              static_cast<unsigned long long>(surfaceGeneration));
    return ticket;
}

void awaitSurfaceRedraw(std::uint64_t ticket) {
    std::unique_lock<std::mutex> lock(mutex);
    surfaceRedrawn.wait(lock, [&] { return redrawCompleted >= ticket; });
}

std::string status() {
    std::lock_guard<std::mutex> l(mutex);
    return publishedStatus;
}

// Purpose: event-driven JNI status delivery. Invocation: NativeCore's single process-owned background waiter.
// Contract: releases mutex while waiting; no timeout, Activity reference or rendering work. Pause suppresses delivery;
// resume wakes the predicate and replays the latest different snapshot. The existing status() remains a nonblocking read.
// Verification: Actions lifecycle scenarios and tour; no UI-thread caller may invoke this blocking API.
std::string awaitStatus(const std::string& previous) {
    std::unique_lock<std::mutex> l(mutex);
    statusChanged.wait(l, [&] { return resumed && publishedStatus != previous; });
    return publishedStatus;
}

// Purpose: Android onTrimMemory -> render thread (memory list item 2). Invocation: UI thread via JNI; only records the
// highest pending level and wakes the render loop, no GPU or cache work on the caller.
void trimMemory(int level) {
    {
        std::lock_guard<std::mutex> l(mutex);
        trimRequest = std::max(trimRequest, level);
    }
    changed.notify_all();
    diag::log("memory trim requested level=%d", level);
}

void setResumed(bool value) {
    std::uint64_t seq;
    {
        std::lock_guard<std::mutex> l(mutex);
        resumed = value;
        if(!value)for(auto& [id,e]:store)e.waiting=false;
        if (value) dirty = true;   // wake a retained surface after an indefinite background wait
        seq = ++traceSeq;   // same lock as admit(): the log order of lifecycle vs admissions is exact
    }
    changed.notify_all();
    statusChanged.notify_one();
    diag::log("lifecycle resumed=%d seq=%llu", value ? 1 : 0, static_cast<unsigned long long>(seq));
}

void mapUpdate(std::uint64_t street, std::uint64_t satellite, const std::string& sheetName, bool flyoverChanged) {
    const auto number = [](const apple::Tileset& t) { return std::strtoull(t.version.c_str(), nullptr, 10); };
    bool renew = false;
    std::string have = "not loaded yet";   // the first load fetches the newest list itself
    {
        std::lock_guard<std::mutex> l(mutex);
        if (flyoverChanged) { flyFlush = true; dirty = true; }
        newestStreet = street;
        if (service) {
            have = service->base.version + " satellite " + service->satellite.version + " " + service->stylesheetName;
            renew = number(service->base) < street || (!service->satellite.version.empty() && number(service->satellite) < satellite) ||
                    (number(service->base) == street && !sheetName.empty() && service->stylesheetName != sheetName);
            if (renew) manifestRefreshWanted = true;
        }
    }
    changed.notify_all();
    diag::log("map update: file street=%llu satellite=%llu %s flyoverChanged=%d; loaded %s; %s", static_cast<unsigned long long>(street),
              static_cast<unsigned long long>(satellite), sheetName.c_str(), flyoverChanged ? 1 : 0, have.c_str(),
              renew ? "fetching the new version list" : "nothing newer");
}

void textRasterReady(){
    {std::lock_guard<std::mutex> guard(mutex);dirty=true;}
    changed.notify_all();
}

// Called on ConnectivityManager's callback thread, possibly often (capability updates); logs the first 20 only.
// Raw pointers from the map surface's touch listener (UI thread). Fingers that come or go reach the camera here, their moves in followFingers().
// Logged: start and end of each gesture with the resulting camera (CI scenario 3 reads these).
void touch(int action, int count, const int* ids, const float* xs, const float* ys, std::int64_t atNs) {
    static int events = 0;
    static int maxPointers = 0;
    bool moved = true;
    {
        std::lock_guard<std::mutex> l(touchMutex);
        if (action == 2) touch_path_add(touchPath, atNs, count, ids, xs, ys);   // ACTION_MOVE: the render thread takes it (followFingers)
        else {
            int lastIds[10]; float lastX[10], lastY[10]; std::int64_t at = 0;
            if (const int n = touch_path_end(touchPath, lastIds, lastX, lastY, &at)) camera.touch(2, n, lastIds, lastX, lastY, at * 1e-9);
            moved = camera.touch(action, count, ids, xs, ys, atNs * 1e-9);
        }
    }
    touching.store(action != 1 && action != 3);   // ACTION_UP / ACTION_CANCEL end the gesture
    if (action == 0) { events = 0; maxPointers = 0; diag::log("gesture start"); }
    ++events;
    maxPointers = std::max(maxPointers, count);
    // The final UP/CANCEL is a real state change even when its coordinates equal the last MOVE: publish the settled
    // frame/status once rather than relying on an idle render heartbeat to notice that the gesture ended.
    if (moved || action == 1 || action == 3) {
        { std::lock_guard<std::mutex> l(mutex); dirty = true; }
        changed.notify_all();
    }
    if (action == 1 || action == 3) {
        const CameraState c = camera.snapshot();
        diag::log("gesture end events=%d pointers max=%d camera zoom=%.3f centre=%.7f,%.7f data z=%d", events, maxPointers, c.zoom,
                  c.cx, c.cy, selectorLevel(c.zoom) - 1);
        if (const Camera::Lift lift = camera.lift(); action == 1 && maxPointers == 2)
            diag::log("zoom fling levels=%+.2f speed=%+.2f restMs=%.0f gapMs=%.0f apartPt=%.0f", camera.zoomFling(), lift.speed, lift.speed != 0 ? lift.rest * 1000 : 0, lift.speed != 0 ? lift.gap * 1000 : 0, lift.apart);
    }
}

// Release speed from MainActivity's VelocityTracker (UI thread) after a one-finger pan; the render thread animates it.
void fling(float vxPxPerS, float vyPxPerS) {
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    camera.fling(vxPxPerS, vyPxPerS, nowS);
    const bool started = camera.flinging();
    diag::log("fling %s v=%.0f,%.0f px/s", started ? "start" : "skip (slow)", vxPxPerS, vyPxPerS);
    if (started) {
        { std::lock_guard<std::mutex> l(mutex); dirty = true; }
        changed.notify_all();
    }
}

// ---- Map API (core.hpp): Web Mercator world (0..1, y down) <-> WGS84, flat and globe/perspective projection ----------
namespace {
constexpr double kMapPi = 3.141592653589793;
void worldFromLatLon(double lat, double lon, double& wx, double& wy) {
    const double s = std::sin(std::clamp(lat, -85.05112878, 85.05112878) * kMapPi / 180);
    wx = (lon + 180) / 360;
    wy = 0.5 - std::log((1 + s) / (1 - s)) / (4 * kMapPi);
}
void latLonFromWorld(double wx, double wy, double& lat, double& lon) {
    wx -= std::floor(wx);
    lon = wx * 360 - 180;
    lat = std::atan(std::sinh(kMapPi * (1 - 2 * wy))) * 180 / kMapPi;
}
PresentedView presentedCopy() { std::lock_guard<std::mutex> l(mutex); return presentedView; }
// Metres the picture raised the ground at a place; 0 on a flat map and where no street tile is loaded.
double raisedAt(const PresentedView& v, double lat, double lon) {
    if (!(v.lift > 0)) return 0;
    double wx, wy;
    worldFromLatLon(lat, lon, wx, wy);
    if (v.relief) return v.relief->raised(wx, wy);
    int best = -1;
    float metres = 0;
    for (const auto& t : v.streets) {
        const double n = std::ldexp(1.0, t.key.z), u = wx * n - t.key.x, up = t.key.y + 1 - wy * n;
        float m = 0;
        if (t.key.z > best && u >= 0 && u <= 1 && up >= 0 && up <= 1 && t.raster->metresAt(float(u), float(up), m)) { best = t.key.z; metres = m; }
    }
    return best < 0 ? 0 : (double(metres) - v.zero) * v.lift;
}
}  // namespace

void flyTo(double lat, double lon, double zoom, double bearingDeg, double pitchDeg, double durationS) {
    double wx, wy;
    worldFromLatLon(lat, lon, wx, wy);
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    camera.animateTo(wx, wy, zoom, bearingDeg * kMapPi / 180, pitchDeg * kMapPi / 180, durationS, nowS);
    diag::log("map flyTo lat=%.6f lon=%.6f zoom=%.2f bearing=%.1f pitch=%.1f seconds=%.2f", lat, lon, zoom, bearingDeg, pitchDeg, durationS);
    { std::lock_guard<std::mutex> l(mutex); dirty = true; }
    changed.notify_all();
}

// The map along this way (lat, lon pairs, from the car on) is fetched and kept until the next call; empty = the trip is over, all of it goes.
void setRouteTiles(std::vector<double> line) {
    if (cacheDir.empty()) return;
    std::shared_ptr<const apple::Manifest> svc;
    { std::lock_guard<std::mutex> l(mutex); svc = service; }
    const std::uint64_t run = ++routeRun;
    std::thread([line = std::move(line), svc, run] {
        const std::string dir = cacheDir + "/route";
        constexpr std::size_t kMost = 8000;   // OURS: files of one route, about 300 MB; a longer one gets its near part and is asked again on the way
        std::vector<RouteJob> jobs; std::set<std::string> names;
        if (svc && line.size() >= 4) {
            std::vector<std::uint32_t> xy(2 * 40000);
            for (int z = 11; z <= 17; ++z) {
                const std::size_t n = route_tiles_cover(line.data(), line.size() / 2, std::uint32_t(z), z < 15 ? 1.0 : 0.75, xy.size() / 2, xy.data());
                for (std::size_t i = 0; i < n; ++i) for (const std::uint8_t layer : {0, 1, 2, 3, 4, 6}) {
                    const auto& set = tilesetFor(*svc, layer);
                    int rz; std::uint32_t x, y;
                    if (!apple::resourceTile(set, z, xy[2 * i], xy[2 * i + 1], rz, x, y) || rz < 11) continue;
                    RouteJob job{layer, {rz, x, y}, routePath(set, {rz, x, y}), double(i) / double(n)};
                    if (names.insert(job.path).second) jobs.push_back(std::move(job));
                }
            }
            // Near the car first, a twentieth of the way at a time, inside it the rough levels first.
            std::stable_sort(jobs.begin(), jobs.end(), [](const RouteJob& a, const RouteJob& b) { return int(a.at * 20) < int(b.at * 20); });
            if (jobs.size() > kMost) { jobs.resize(kMost); names.clear(); for (const auto& j : jobs) names.insert(j.path); }
        }
        std::lock_guard<std::mutex> l(routeMutex);
        if (routeRun.load() != run) return;   // a newer route is on its way
        std::size_t removed = 0;
        mkdir(dir.c_str(), 0700);
        if (DIR* d = opendir(dir.c_str())) {
            while (const dirent* e = readdir(d)) { const std::string p = dir + "/" + e->d_name; if (e->d_name[0] != '.' && !names.count(p)) removed += std::remove(p.c_str()) == 0; }
            closedir(d);
        }
        routeKept = !jobs.empty();
        diag::log("route store files=%zu removed=%zu points=%zu", jobs.size(), removed, line.size() / 2);
        routeJobs = std::move(jobs); routeNext = routeBusy = routeHad = routeGot = routeFailed = routeBytes = 0; routeStart = Clock::now();
        routeChanged.notify_all();
    }).detach();
    changed.notify_all();
}

// followTo (nav follow camera, 2026-12-19; NavMapLayer.kt): flyTo, but lat/lon lands on screen row `row` (0 top .. 1 bottom)
// of the camera it animates to, instead of the centre (iOS puck row, test app NavMapOverlay.followCarY). Solved on that target
// camera: the centre slides along the heading (ahead of the point when row > 0.5) until the point projects on the row
// (bisection, 48 steps, same projection as project()). Before the first frame (no size) it centres the point like flyTo.
void followTo(double lat, double lon, double zoom, double bearingDeg, double pitchDeg, double row, double durationS, int glide) {
    double wx, wy;
    worldFromLatLon(lat, lon, wx, wy);
    double cx = wx, cy = wy;
    const PresentedView v = presentedCopy();
    // The car stands on the raised ground: the camera looks at it up there, not at the spot below it at sea level.
    const double up = v.id && !(pitchDeg <= 0) ? raisedAt(v, lat, lon) : 0;
    if (v.id && v.cam.widthPx > 0 && std::isfinite(row) && (std::fabs(row - 0.5) > 1e-4 || up > 0)) {
        CameraState t = v.cam;
        if (zoom >= 0) t.zoom = zoom;
        if (!std::isnan(bearingDeg)) t.bearing = bearingDeg * kMapPi / 180;
        if (!std::isnan(pitchDeg)) t.pitch = pitchDeg * kMapPi / 180;
        const bool globeOn = !t.oblique && (v.globe || t.perspective());
        const double fx = std::sin(t.bearing), fy = -std::cos(t.bearing);   // heading in world units (y grows south)
        const double target = std::clamp(row, 0.02, 0.98) * t.heightPx;
        auto rowAt = [&](double d) {
            t.cx = wx + d * fx; t.cy = wy + d * fy;
            globe::View view;
            if (globeOn) view = globe::makeView(t.cx, t.cy, t.zoom, t.widthPx, t.heightPx, t.density, t.bearing, t.pitch);
            float x = NAN, y = NAN;
            projectWith(t, globeOn, view, lat, lon, x, y, up);
            return std::isfinite(y) ? double(y) : (d > 0 ? 1e9 : -1e9);   // behind the camera = past the bottom edge
        };
        const double span = 2.0 * t.heightPx / t.pixelsPerWorld();
        double lo = row > 0.5 && !(up > 0) ? 0 : -span, hi = row > 0.5 || up > 0 ? span : 0;
        for (int i = 0; i < 48; ++i) { const double mid = (lo + hi) / 2; (rowAt(mid) < target ? lo : hi) = mid; }
        cx = wx + (lo + hi) / 2 * fx; cy = wy + (lo + hi) / 2 * fy;
    }
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    camera.animateTo(cx, cy, zoom, bearingDeg * kMapPi / 180, pitchDeg * kMapPi / 180, durationS, nowS, true, glide == 1 ? Camera::Glide::Enter : glide == 2 ? Camera::Glide::Follow : Camera::Glide::Plain);
    { std::lock_guard<std::mutex> l(mutex); dirty = true; }
    changed.notify_all();
}

namespace {
void projectWith(const CameraState& c, bool globeOn, const globe::View& view, double lat, double lon, float& x, float& y, double metres) {
    if (globeOn) {
        bool visible = false;
        // The map API takes WGS84 degrees. The globe's ECEF projection takes radians.
        globe::project(view, lat * kMapPi / 180, lon * kMapPi / 180, metres, x, y, visible);
        if (!visible) { x = NAN; y = NAN; }
        return;
    }
    double wx, wy;
    worldFromLatLon(lat, lon, wx, wy);
    const double s = c.pixelsPerWorld();
    double dx = wx - c.cx; dx -= std::floor(dx + 0.5);   // the nearer copy across the antimeridian
    x = static_cast<float>(dx * s + c.widthPx / 2);
    // Flat path: ground y, compressed about the centre by the 3D (oblique) mode exactly as Camera::touch inverts it.
    y = static_cast<float>((wy - c.cy) * s * c.groundCos() + c.heightPx / 2);
    if (metres != 0 && c.oblique) y -= static_cast<float>(metres * s / (40075016.686 * std::cos(lat * kMapPi / 180)) * 0.7071067811865475);   // as the pins
}
}  // namespace

std::uint64_t project(const double* latLon, std::size_t count, float* xy) {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    if (!v.id || !(c.widthPx > 0)) { for (std::size_t i = 0; i < 2 * count; ++i) xy[i] = NAN; return 0; }
    globe::View view;
    if (v.globe) view = globe::makeView(c.cx, c.cy, c.zoom, c.widthPx, c.heightPx, c.density, c.bearing, c.pitch);
    for (std::size_t i = 0; i < count; ++i) projectWith(c, v.globe, view, latLon[2 * i], latLon[2 * i + 1], xy[2 * i], xy[2 * i + 1], raisedAt(v, latLon[2 * i], latLon[2 * i + 1]));
    return v.id;
}

std::vector<float> projectLine(const double* ll, std::size_t count, float margin) {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    if (!v.id || !(c.widthPx > 0)) return {};
    globe::View view;
    if (v.globe) view = globe::makeView(c.cx, c.cy, c.zoom, c.widthPx, c.heightPx, c.density, c.bearing, c.pitch);
    return projectLineWith(c, v.globe, view, ll, count, margin);
}

bool incidentAt(float x, float y, TrafficIncident& out) {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    if (!v.id || !(c.widthPx > 0)) return false;
    globe::View view;
    if (v.globe) view = globe::makeView(c.cx, c.cy, c.zoom, c.widthPx, c.heightPx, c.density, c.bearing, c.pitch);
    float best = INFINITY;
    std::size_t icons = 0;
    {
        std::lock_guard<std::mutex> l(mutex);
        icons = incidentTaps.size();
        for (const auto& t : incidentTaps) {
            float px = NAN, py = NAN;
            projectWith(c, v.globe, view, t.what.lat, t.what.lon, px, py, raisedAt(v, t.what.lat, t.what.lon));
            const float away = std::hypot(px - x, py - y);
            if (away < t.reach + 4 * float(c.density) && away < best) { best = away; out = t.what; }   // a finger may miss by 4 points (OURS)
        }
    }
    const bool hit = std::isfinite(best);
    if (icons) diag::log("map incident tap hit=%d kind=%u icons=%zu", hit ? 1 : 0, hit ? out.kind : 0, icons);
    return hit;
}

bool placeAt(float x, float y, TappedPlace& out) {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    if (!v.id || !(c.widthPx > 0)) return false;
    globe::View view;
    if (v.globe) view = globe::makeView(c.cx, c.cy, c.zoom, c.widthPx, c.heightPx, c.density, c.bearing, c.pitch);
    float best = 12 * c.density;   // a finger may miss by this much (OURS)
    bool found = false;
    std::lock_guard<std::mutex> l(mutex);
    for (const auto* list : {&dotTaps, &labelTaps}) for (const auto& t : *list) {
        float px = NAN, py = NAN;
        projectWith(c, v.globe, view, t.lat, t.lon, px, py, raisedAt(v, t.lat, t.lon));
        if (!std::isfinite(px) || !std::isfinite(py)) continue;
        const float dx = std::max({px + t.box[0] - x, x - px - t.box[2], 0.f}), dy = std::max({py + t.box[1] - y, y - py - t.box[3], 0.f});
        const float away = std::hypot(dx, dy);
        if (away < best) { best = away; out.id = t.place; out.name = t.name; out.lat = t.lat; out.lon = t.lon; found = true; }
    }
    diag::log("map tap x=%.0f y=%.0f hit=%d id=%d dots=%zu labels=%zu", x, y, found ? 1 : 0, found && out.id ? 1 : 0, dotTaps.size(), labelTaps.size());
    return found;
}

bool unproject(float x, float y, double& lat, double& lon) {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    if (!v.id || !(c.widthPx > 0)) return false;
    double wx, wy;
    if (v.globe) {
        const globe::View view = globe::makeView(c.cx, c.cy, c.zoom, c.widthPx, c.heightPx, c.density, c.bearing, c.pitch);
        if (v.relief ? !v.relief->under(view, x, y, wx, wy) : !globe::groundPoint(view, x, y, wx, wy)) return false;
        // Raised streets: move the aim until the place found there, at its own height, is the one under the finger.
        float ax = x, ay = y;
        for (int i = 0; i < 6 && v.lift > 0 && !v.relief; ++i) {
            latLonFromWorld(wx, wy, lat, lon);
            float px = NAN, py = NAN;
            projectWith(c, true, view, lat, lon, px, py, raisedAt(v, lat, lon));
            if (!std::isfinite(px) || !std::isfinite(py) || std::hypot(px - x, py - y) < 0.5f) break;
            ax += x - px; ay += y - py;
            double nx, ny;
            if (!globe::groundPoint(view, ax, ay, nx, ny)) break;
            wx = nx; wy = ny;
        }
    } else {
        const double s = c.pixelsPerWorld();
        wx = c.cx + (x - c.widthPx / 2) / s;
        wy = c.cy + ((y - c.heightPx / 2) / c.groundCos()) / s;
        if (wy < 0 || wy > 1) return false;
    }
    latLonFromWorld(wx, wy, lat, lon);
    return true;
}

std::vector<TransitLineInfo> transitLinesAt(float x, float y) {
    double lat = 0, lon = 0, wx = 0, wy = 0;
    if (!transitOn.load() || satelliteMode.load() || !unproject(x, y, lat, lon)) return {};
    worldFromLatLon(lat, lon, wx, wy);
    const CameraState c = presentedCopy().cam;
    std::vector<std::shared_ptr<const MeshStyle>> tiles;
    int zoom = 0;
    { std::lock_guard<std::mutex> l(mutex); tiles = transitShown; zoom = transitShownZoom; }
    std::vector<const MeshStyle*> list;
    for (const auto& t : tiles) list.push_back(t.get());
    auto out = transit::linesAt(list, wx, wy, zoom, c.pixelsPerWorld() / c.density);
    diag::log("map line tap x=%.0f y=%.0f lines=%zu tiles=%zu zoom=%d first='%s' '%s'", x, y, out.size(), tiles.size(), zoom, out.empty() ? "" : out[0].badge.c_str(), out.empty() ? "" : out[0].system.c_str());
    return out;
}

std::vector<TransitLineInfo> transitBadgeAt(float x, float y) {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    if (!transitOn.load() || satelliteMode.load() || !v.id || !(c.widthPx > 0)) return {};
    globe::View view;
    if (v.globe) view = globe::makeView(c.cx, c.cy, c.zoom, c.widthPx, c.heightPx, c.density, c.bearing, c.pitch);
    float best = 5 * c.density;   // a finger may miss by this much (OURS)
    std::vector<TransitLineInfo> out;
    std::lock_guard<std::mutex> l(mutex);
    const std::vector<std::uint64_t>* lines = nullptr;
    for (const auto& t : labelTaps) {
        if (t.badges.empty()) continue;
        float px = NAN, py = NAN;
        projectWith(c, v.globe, view, t.lat, t.lon, px, py, raisedAt(v, t.lat, t.lon));
        if (!std::isfinite(px) || !std::isfinite(py)) continue;
        for (const auto& b : t.badges) {
            const float away = std::hypot(std::max({px + b.box[0] - x, x - px - b.box[2], 0.f}), std::max({py + b.box[1] - y, y - py - b.box[3], 0.f}));
            if (away < best) { best = away; lines = &b.lines; }
        }
    }
    if (lines) for (const auto muid : *lines) for (const auto& t : transitShown) {
        const auto it = std::find_if(t->lines.begin(), t->lines.end(), [&](const auto& i) { return i.muid == muid; });
        if (it == t->lines.end()) continue;
        out.push_back(*it);
        break;
    }
    diag::log("map badge tap x=%.0f y=%.0f lines=%zu '%s'", x, y, out.size(), out.empty() ? "" : out[0].badge.c_str());
    return out;
}

bool selectTransitLine(std::uint64_t muid) {
    if (transitLine.load() == muid) return true;
    std::size_t tiles = 0;
    {
        std::lock_guard<std::mutex> l(mutex);
        for (const auto& t : transitShown) tiles += std::any_of(t->lines.begin(), t->lines.end(), [&](const auto& i) { return i.muid == muid; });
        // An id that no tile on screen knows would only turn every line grey.
        if (!muid || tiles) { transitLine = muid; dirty = true; }
    }
    diag::log("transit line select on=%d tiles with it=%zu", muid ? 1 : 0, tiles);
    changed.notify_all();
    return !muid || tiles;
}

std::vector<double> mapCamera() {
    const PresentedView v = presentedCopy();
    const CameraState& c = v.cam;
    double lat = 0, lon = 0;
    latLonFromWorld(c.cx, c.cy, lat, lon);
    // [9] daVinciHere (item 4, owner 2026-12-21 "Do what iOS does"): iOS shows its 3D button only where the style-61 DVem
    // bit1 ("regional detailed streets") is set at the view (sim: Rehoboth bit1 0 -> no 3D button at any zoom; NYC 1).
    // Non-blocking (detailCoverageBit starts the loader; not loaded yet = 0). Manifest without style 61 = 1 (old behaviour).
    double daVinciHere = 1;
    std::shared_ptr<const apple::Manifest> svc;
    { std::lock_guard<std::mutex> l(mutex); svc = service; }
    if (svc && !svc->detailCoverage.endpoint.empty()) {
        const int z = 16;
        const double n = std::ldexp(1.0, z), wx = c.cx - std::floor(c.cx), wy = std::clamp(c.cy, 0.0, 1.0 - 1e-12);
        daVinciHere = detailCoverageBit(*svc, TileKey{z, std::uint32_t(wx * n), std::uint32_t(wy * n)}) == 1 ? 1 : 0;
    }
    return {double(v.id), lat, lon, c.zoom, c.bearing * 180 / kMapPi, c.pitch * 180 / kMapPi, c.widthPx, c.heightPx, c.density,
            daVinciHere};
}

void networkChanged() {
    std::uint64_t epoch;
    {
        std::lock_guard<std::mutex> l(mutex);
        epoch = ++networkEpoch;
        noNetwork = false;
        networkBackLocked();
    }
    changed.notify_all();
    if (epoch <= 20) diag::log("network: default network usable (event %llu)", static_cast<unsigned long long>(epoch));
}
// ---- App pins / route lines (core.hpp). UI thread; each call is one short locked update + a render wake. ----
namespace {
void marksChangedLocked() { ++markVersion; dirty = true; }
}  // namespace
void markImage(int id, int width, int height, std::vector<std::uint8_t> rgba) {
    {
        std::lock_guard<std::mutex> l(mutex);
        markImages[id] = MarkImageState{width, height, std::make_shared<const std::vector<std::uint8_t>>(std::move(rgba))};
        markImageChanges.push_back(id);
        marksChangedLocked();
        if (++markImageLogs <= 40 || markImageLogs % 100 == 0)
            diag::log("marks image id=%d %dx%d live=%zu (#%llu)", id, width, height, markImages.size(), static_cast<unsigned long long>(markImageLogs));
    }
    changed.notify_all();
}
void markImageRelease(int id) {
    { std::lock_guard<std::mutex> l(mutex); if (markImages.erase(id)) { markImageChanges.push_back(id); marksChangedLocked(); } }
    changed.notify_all();
}
void markDepth(float minZoom, float liftPx) {
    {
        std::lock_guard<std::mutex> l(mutex);
        if (minZoom == markMinZoom && liftPx == markLiftPx) return;
        markMinZoom = minZoom;
        markLiftPx = liftPx;
        dirty = true;
    }
    changed.notify_all();
}
void markPin(std::int64_t id, int image, double lat, double lon, float anchorU, float anchorV, float alpha, float rotationDeg, float z,
             bool ground, int hiddenImage, float hiddenAlpha, float scale, float shiftY) {
    { std::lock_guard<std::mutex> l(mutex); markLines.erase(id); markPins[id] = MarkPinState{image, lat, lon, anchorU, anchorV, alpha, rotationDeg, z, ground, hiddenImage, hiddenAlpha, scale, shiftY}; marksChangedLocked(); }
    changed.notify_all();
}
void markArrows(std::int64_t id, RouteArrows arrows) {
    { std::lock_guard<std::mutex> l(mutex); if (arrows.spans.empty()) markArrowsOf.erase(id); else markArrowsOf[id] = std::move(arrows); marksChangedLocked(); }
    changed.notify_all();
}
void markLine(std::int64_t id, std::vector<double> latLon, float widthPx, std::uint32_t argb, float z, std::uint32_t hidden, RouteTraffic traffic) {
    {
        std::lock_guard<std::mutex> l(mutex);
        markPins.erase(id);
        auto& ln = markLines[id];
        ln.latLon = std::move(latLon); ln.width = widthPx; ln.argb = argb; ln.z = z; ln.hidden = hidden;
        if (ln.traffic.parts != traffic.parts) diag::log("mark line %lld traffic parts=%zu", static_cast<long long>(id), traffic.parts.size() / 2);
        ln.traffic = std::move(traffic);
        // Route heights (item 22): each point's metres from the Apple route it came from; points in between (the reveal's
        // interpolated end) take the index-interpolated value of their known neighbours; no known point = flat (empty).
        const std::size_t n = ln.latLon.size() / 2;
        ln.heights.assign(n, NAN);
        std::size_t known = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = routeHeightAt.find({ln.latLon[2 * i], ln.latLon[2 * i + 1]});
            if (it != routeHeightAt.end()) { ln.heights[i] = it->second.first; ++known; }
        }
        if (known == 0) ln.heights.clear();
        else {
            // A line cut at the car (or at the end of the driven part) has a point of its own between two route points: the height of the road there.
            const auto cutEnd = [&](std::size_t end, std::size_t next, int step) {   // next: the first point of the line that is one of the route's
                const std::pair<double, double> k{ln.latLon[2 * next], ln.latLon[2 * next + 1]};
                for (auto r = routeHeightRoutes.rbegin(); r != routeHeightRoutes.rend(); ++r) {
                    const auto at = std::find(r->begin(), r->end(), k);
                    if (at == r->end() || (step < 0 ? at == r->begin() : at + 1 == r->end())) continue;
                    const auto& o = *(at + step);
                    const auto h = routeHeightAt.find(o);
                    if (h == routeHeightAt.end()) continue;
                    ln.heights[end] = route_height_between(o.first, o.second, h->second.first, k.first, k.second, ln.heights[next], ln.latLon[2 * end], ln.latLon[2 * end + 1]);
                    return;
                }
            };
            if (n > 1 && std::isnan(ln.heights[0]) && !std::isnan(ln.heights[1])) cutEnd(0, 1, -1);
            if (n > 1 && std::isnan(ln.heights[n - 1]) && !std::isnan(ln.heights[n - 2])) cutEnd(n - 1, n - 2, 1);
            std::size_t prev = n;
            for (std::size_t i = 0; i < n; ++i) {
                if (std::isnan(ln.heights[i])) continue;
                if (prev == n) for (std::size_t j = 0; j < i; ++j) ln.heights[j] = ln.heights[i];
                else for (std::size_t j = prev + 1; j < i; ++j)
                    ln.heights[j] = ln.heights[prev] + (ln.heights[i] - ln.heights[prev]) * float(j - prev) / float(i - prev);
                prev = i;
            }
            for (std::size_t j = prev + 1; j < n; ++j) ln.heights[j] = ln.heights[prev];
        }
        const int state = known == 0 ? 0 : known == n ? 2 : 1;
        if (state != ln.heightsLogged) {
            ln.heightsLogged = state;
            diag::log("mark line %lld route heights matched=%zu/%zu", static_cast<long long>(id), known, n);
        }
        marksChangedLocked();
    }
    changed.notify_all();
}
void routeHeights(const std::vector<double>& latLon, const std::vector<float>& metres) {
    const std::size_t n = latLon.size() / 2;
    if (n < 2 || metres.size() != n) return;
    std::size_t kept = 0;
    {
        std::lock_guard<std::mutex> l(mutex);
        std::vector<std::pair<double, double>> keys;
        keys.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(metres[i])) continue;
            const std::pair<double, double> k{latLon[2 * i], latLon[2 * i + 1]};
            auto& v = routeHeightAt[k];
            v.first = metres[i]; ++v.second;
            keys.push_back(k);
        }
        kept = keys.size();
        routeHeightRoutes.push_back(std::move(keys));
        while (routeHeightRoutes.size() > kRouteHeightRoutes) {
            for (const auto& k : routeHeightRoutes.front()) {
                const auto it = routeHeightAt.find(k);
                if (it != routeHeightAt.end() && --it->second.second <= 0) routeHeightAt.erase(it);
            }
            routeHeightRoutes.pop_front();
        }
    }
    diag::log("route heights kept points=%zu of %zu", kept, n);
}
void markRemove(std::int64_t id) {
    { std::lock_guard<std::mutex> l(mutex); markArrowsOf.erase(id); if (markPins.erase(id) + markLines.erase(id)) marksChangedLocked(); }
    changed.notify_all();
}
void setUserLocation(double lat, double lon, float accuracyM) {
    { std::lock_guard<std::mutex> l(mutex); puck.location(steadyS(), lat, lon, accuracyM); dirty = true; }
    changed.notify_all();
}
void setUserHeading(float degrees, float accuracyDeg) {
    { std::lock_guard<std::mutex> l(mutex); puck.heading(steadyS(), degrees, accuracyDeg); dirty = true; }
    changed.notify_all();
}
void userLocationLost() {
    { std::lock_guard<std::mutex> l(mutex); puck.lost(); dirty = true; }
    changed.notify_all();
}
void setGlass(const float* pieces, std::size_t count, float saturation) {
    std::vector<GlassPiece> list(count);
    for (std::size_t i = 0; i < count; ++i) list[i] = {pieces[6 * i], pieces[6 * i + 1], pieces[6 * i + 2], pieces[6 * i + 3], pieces[6 * i + 4], pieces[6 * i + 5]};
    { std::lock_guard<std::mutex> l(mutex); glassPieces = std::move(list); glassSaturation = saturation; dirty = true; }
    changed.notify_all();
}
void hideUser() {
    { std::lock_guard<std::mutex> l(mutex); puck.hide(); dirty = true; }
    changed.notify_all();
}
void setBuildings3d(bool on) {
    if(buildings3d.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map buildings3d enabled=%d",on?1:0);changed.notify_all();
}
void setNavLook(bool on) {
    if(navLook.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map navigation look=%d",on?1:0);changed.notify_all();
}
void setNavColours(bool on) {
    if(navColours.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map navigation colours=%d",on?1:0);changed.notify_all();
}
void setPlaceIcons(bool on) {
    if(placeIcons.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map place icons=%d",on?1:0);changed.notify_all();
}
void setBuildingLines(bool on) {
    if(buildingLines.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map building lines=%d",on?1:0);changed.notify_all();
}
void setExactGlobe(bool on) {
    if(globe::setExactPieces(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map new land position=%d",on?1:0);changed.notify_all();
}
void setIndoor(bool on) {
    if(indoorWanted.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map indoor=%d",on?1:0);changed.notify_all();
}
void setHiking(bool on, bool feet) {
    hikingFeet = feet;
    if(hikingWanted.exchange(on)==on)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map hiking=%d feet=%d",on?1:0,feet?1:0);changed.notify_all();
}
void setHikingPlace(double lat, double lon) {
    const auto turn = ++hikingPlaceTurn;
    const auto show = [turn](bool on) {
        if (turn != hikingPlaceTurn.load() || hikingPlace.exchange(on) == on) return;
        { std::lock_guard<std::mutex> lock(mutex); dirty = true; }
        changed.notify_all();
    };
    if (!std::isfinite(lat) || !std::isfinite(lon) || std::abs(lat) > 85) { show(false); return; }
    std::thread([=] {
        constexpr int z = 12;   // the only zoom Apple has them at
        bool in = false;
        try {
            std::shared_ptr<const apple::Manifest> svc;
            {
                std::unique_lock<std::mutex> l(mutex);
                changed.wait(l, [&] { return service || turn != hikingPlaceTurn.load(); });
                svc = service;
            }
            if (turn != hikingPlaceTurn.load()) return;
            const double n = 1 << z, s = std::sin(lat * M_PI / 180);
            const double wx = (lon + 180) / 360 * n, wy = (0.5 - std::log((1 + s) / (1 - s)) / (4 * M_PI)) * n;
            const int x = std::clamp(int(wx), 0, int(n) - 1), y = std::clamp(int(wy), 0, int(n) - 1);
            if (svc->hikingAreas.covers(z)) {
                const auto request = apple::tileRequest(svc->hikingAreas, z, x, y);
                const auto r = getWithRetry(request.url, request.headers, "hiking areas", kTileRefusalsBeforeNewManifest, [&] { return turn != hikingPlaceTurn.load(); });
                if (r.cancelled) return;
                if (r.status == 200) in = hiking::inHikingArea({r.body.begin(), r.body.end()}, float(wx - x), float(1 - (wy - y)));   // y up
                diag::log("hiking area of the open place 12/%d/%d HTTP %ld bytes=%zu inside=%d", x, y, r.status, r.body.size(), in ? 1 : 0);
            } else diag::log("hiking areas: not in Apple's list of tiles");
        } catch (const std::exception& ex) { diag::log("ERROR hiking area: %s", ex.what()); }
        show(in);
    }).detach();
}
std::string indoorFloors() {
    std::lock_guard<std::mutex> lock(mutex);
    const auto& b=indoorButton;
    if(b.rows.size()<2)return {};   // VenueFloorViewController shouldBeHidden: fewer than two floors
    std::string s=std::to_string(static_cast<long long>(b.venue))+'\t'+std::to_string(b.shown)+'\n';
    for(const auto& r:b.rows){
        s+=std::to_string(r.ordinal);
        for(const auto* t:{&r.shortName,&r.name}){s+='\t';for(const char c:*t)s+=c=='\t'||c=='\n'?' ':c;}
        s+='\n';}
    return s;
}
void setFloor(std::uint64_t venue,int ordinal) {
    {std::lock_guard<std::mutex> lock(mutex);floorChoice.chosen[venue]=ordinal;if(indoorButton.venue==venue)indoorButton.shown=ordinal;dirty=true;}
    diag::log("indoor floor chosen: place %llu ordinal %d",static_cast<unsigned long long>(venue),ordinal);changed.notify_all();
}
void setPinnedPlace(std::uint64_t id,std::string name,double lat,double lon) {
    {std::lock_guard<std::mutex> lock(mutex);
        name=bareName(name);
        if(pinnedWish.id==id&&pinnedWish.name==name)return;   // still the same place: keep the label that was found for it
        pinnedWish={id,std::move(name),lat,lon};pinnedHide={id,pinnedWish.name,0,0,60/(40075016.7*std::max(.01,std::cos(lat*kMapPi/180)))};worldFromLatLon(lat,lon,pinnedHide.x,pinnedHide.y);++pinnedVersion;findPinned();dirty=true;}
    changed.notify_all();
}
void setMarkingsVisible(bool visible) {
    if(markingsVisible.exchange(visible)==visible)return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map markings visible=%d",visible?1:0);
    changed.notify_all();
}
void setMaxPictures(int perSecond) {
    if (maxPictures.exchange(perSecond) != perSecond) diag::log("map pictures a second at most=%d", perSecond);
}
void setTraffic(bool on) {
    if (trafficOn.exchange(on) == on) return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map traffic enabled=%d",on?1:0);changed.notify_all();
}
void setTransit(bool on) {
    if (transitOn.exchange(on) == on) return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map transit enabled=%d",on?1:0);changed.notify_all();
}
void setSatellite(bool enabled) {
    if (satelliteMode.exchange(enabled) == enabled) return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map satellite enabled=%d",enabled?1:0);changed.notify_all();
}
// Flyover loader boundary (FlyoverLoader.kt via core_jni.cpp). Keys packed z << 56 | x << 28 | y.
std::vector<std::int64_t> flyoverAwaitPlan(std::int64_t lastId) {
    std::unique_lock<std::mutex> l(mutex);
    flyPlanChanged.wait_for(l, std::chrono::seconds(1), [&] { return static_cast<std::int64_t>(flyPlanId) != lastId; });
    std::vector<std::int64_t> out{static_cast<std::int64_t>(flyPlanId)};
    if (static_cast<std::int64_t>(flyPlanId) != lastId)
        for (const auto& k : flyWanted)
            out.push_back((static_cast<std::int64_t>(k.z) << 56) | (static_cast<std::int64_t>(k.x) << 28) | static_cast<std::int64_t>(k.y));
    return out;
}
void flyoverEmpty(int z, std::uint32_t x, std::uint32_t y) {
    std::lock_guard<std::mutex> l(mutex);
    const TileKey k{z, x, y};
    if (flyEmptySet.insert(k).second) flyEmptyOrder.push_back(k);
    while (flyEmptyOrder.size() > kFlyEmptyMax) { flyEmptySet.erase(flyEmptyOrder.front()); flyEmptyOrder.pop_front(); }
    dirty = true;
    changed.notify_all();
}
int flyoverOffer(std::shared_ptr<flyover::Tile> tile) {
    if (!tile) return -1;
    std::unique_lock<std::mutex> l(mutex);
    const auto wanted = [&] { return std::find(flyWanted.begin(), flyWanted.end(), tile->key) != flyWanted.end(); };
    flyRoom.wait_for(l, std::chrono::milliseconds(250), [&] { return flyPendingBytes < kFlyPendingBytes || !wanted(); });
    if (!wanted()) return -1;
    if (flyPendingBytes >= kFlyPendingBytes) return 0;
    flyPendingBytes += tile->bytes();
    flyBuilt.push_back(std::move(tile));
    dirty = true;
    changed.notify_all();
    return 1;
}
void setOblique(bool enabled) {
    if(!camera.setOblique(enabled))return;
    {std::lock_guard<std::mutex> lock(mutex);dirty=true;}
    diag::log("map oblique enabled=%d",enabled?1:0);changed.notify_all();
}
}  // namespace iosmaps::core
