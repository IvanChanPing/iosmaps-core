#pragma once
// core — iOS Maps Core engine: manifest/network/local workers prepare immutable tiles; the render thread owns Vulkan.
// Purpose: JNI lifecycle, input and status boundary. Invocation: NativeCore.kt.
// Contract: surfaceGone waits for actual surface release as Android requires (no overall timeout); awaitStatus blocks
// only the process-owned background observer. UI input/lifecycle calls do not perform network/decode work.
// Verification: Actions host, surface recovery and gesture/tour checks.
#include <android/asset_manager.h>
#include <android/native_window.h>
#include <string>
#include <functional>
#include <cstdint>
#include <memory>
#include <vector>
#include "route_drape.hpp"

namespace iosmaps::core {
namespace flyover { struct Tile; }
struct TransitLineInfo; struct TrafficIncident;   // mesh.hpp
// tileCacheDir: folder for built tiles (2026-12-10 build-once disk cache, created if missing); empty = no disk cache.
void setOfflineFirst(bool on);   // Offline Maps > Only Use Offline Maps
void setOfflineDir(const std::string& dir);   // before start(): folder of the offline areas (navcam/src/offline.rs)
void start(AAssetManager* assets, const std::string& device, const std::string& diagUrl, const std::string& buildId,
           const std::string& tileCacheDir,const std::function<void()>& initializeText);
void surface(ANativeWindow* window, int width, int height);   // takes ownership of one window reference
void surfaceGone();
// Purpose: Callback2 redraw handshake. Invocation: request on UI, await on background only.
// Contract: subsequent current-generation present, or explicit retirement; no JNI/Activity references retained.
// Verification: Actions immediate toggle/recreation screenshots reject black map pixels.
std::uint64_t requestSurfaceRedraw();
void awaitSurfaceRedraw(std::uint64_t ticket);
std::string status();
std::string awaitStatus(const std::string& previous);   // background only; latest changed snapshot while resumed
void networkChanged();   // the default network became usable: a load waiting to retry tries again now
// Purpose: glyph-worker completion -> existing demanded-frame condition. Invocation: raster worker.
// Contract: release publication precedes wake, no polling/UI/tile work. Verification: Actions still-frame tour.
void textRasterReady();
void setResumed(bool resumed);   // activity onResume/onPause: network retries only start while resumed
// The map update file (GitHub IvanChanPing/iosmaps-updates, FlyoverRules.kt) was read as the app came to the front: newest
// street (style 1) and satellite (style 7) versions, stylesheet name, and whether the Flyover version changed since the last
// read. Something newer than the loaded map = fetch Apple's version list now; tiles reload from Apple, old ones stay until then.
void mapUpdate(std::uint64_t street, std::uint64_t satellite, const std::string& sheetName, bool flyoverChanged);
// Android onTrimMemory level (20 UI hidden, 40 background): render thread frees tiles/atlas/caches (memory list item 2).
void trimMemory(int level);
// Purpose: immediate persisted UI option -> next demanded frame, no tile work. Invocation: NativeCore switch.
// Contract: atomic display flag and existing bounded uploader; Verification: Actions real UI off/on captures.
void setMarkingsVisible(bool visible);
void setExactGlobe(bool on);               // "New land position": off = the big pieces of the globe as they were before 2026-12-25
void setBuildingLines(bool on);            // outlines around flat buildings, off = as on the iPhone
// Indoor maps (indoor.hpp). indoorFloors: "place\tshown ordinal\n", then per floor, highest first, "ordinal\tshort name\tname\n" for the place in the middle of
// the map; empty = no floor button. setFloor: every building of the place shows that floor from now on. Any thread.
void setIndoor(bool on);
std::string indoorFloors();
void setFloor(std::uint64_t venue, int ordinal);
// Hiking map (hiking.hpp): height lines with their numbers. feet: Apple has a set of lines for each unit; it counts for tiles built from then on. Any thread.
void setHiking(bool on, bool feet);
// The place whose card is open; the hiking map shows with it when Apple says so (style 88). Not a number = none. Any thread, returns at once.
void setHikingPlace(double lat, double lon);
void setPlaceIcons(bool on);               // the map's own place icons with their names
// The place under the selected pin: the map's own icon and name of it hide. id = Apple's place id, 0 = none known; name and spot find the icon when
// the map has the place under another id (seen with suggestions, 2026-12-28). id 0 and no name = no pin. Any thread.
void setPinnedPlace(std::uint64_t id, std::string name, double lat, double lon);
// The blue location dot (puck.hpp): where the user is and how sure that is, which way the phone points (accuracy < 0 = unknown), off.
void setUserLocation(double lat, double lon, float accuracyM);
void setUserHeading(float degrees, float accuracyDeg);
void hideUser();
/// The map blurred behind pieces of the screen (glass_gpu.hpp). pieces: count x {x, y, width, height, corner radius, alpha} in map-surface pixels.
void setGlass(const float* pieces, std::size_t count, float saturation);
void userLocationLost();   // the dot stays and turns grey until the next setUserLocation
// 3D switch: raised buildings, landmark models and (in satellite mode) Flyover only while on; tilt alone stays flat.
void setBuildings3d(bool on);
void setNavLook(bool on);   // a trip is on: with the flag below, raised buildings are white and 80 % opaque over the roads, as iOS navigation draws them
void setNavColours(bool on);   // flag "Navigation Colors": Apple's navigation look during a trip; off = the map stays exactly as it is while browsing
// Purpose: persisted orthographic3D mode; invocation: Kotlin control, atomic camera update/wake only.
// Contract: no tile rebuild/upload on mode change. Verification: Actions UI/camera/cache/solid draw phases.
void setOblique(bool enabled);
// Satellite map mode (Apple style-7 imagery only, iOS mode 3): no vector map, labels or ground while on.
void setSatellite(bool enabled);
// Traffic switch: Apple's live speeds as coloured lines on the roads, new every 2 minutes while visible.
void setMaxPictures(int perSecond);       // 0 = as many as the display shows
void setTraffic(bool on);
void setTransit(bool on);   // Map Modes > Transit: train and bus lines
// Flyover (item 13c-S2) loader boundary, FlyoverLoader.kt background threads only:
//  flyoverAwaitPlan waits up to 1 s for a plan other than lastId; returns {planId, packed wanted keys...} (keys only when
//  the plan changed; z << 56 | x << 28 | y, stand-ins coarsest first, then the view nearest the centre first).
//  flyoverEmpty: Apple has no Flyover at this tile. flyoverOffer: 1 queued for upload, 0 upload queue full after 250 ms
//  (try again), -1 no longer wanted (drop it).
std::vector<std::int64_t> flyoverAwaitPlan(std::int64_t lastId);
void flyoverEmpty(int z, std::uint32_t x, std::uint32_t y);
int flyoverOffer(std::shared_ptr<flyover::Tile> tile);
// Slice 3a: map-surface touches (MotionEvent action masked; pointers still down after the event). Moves the camera.
void touch(int action, int count, const int* ids, const float* xs, const float* ys, std::int64_t atNs);   // atNs: when it happened, monotonic clock
// One-finger pan lifted with this release speed (px/s, Android VelocityTracker): the camera slides on (Camera::fling).
void fling(float vxPxPerS, float vyPxPerS);
// ---- Map API for the app UI (port of the iOS Maps REA screens: search, place cards, pins, directions; owner 2026-12-18) ----
// Coordinates are WGS84 degrees; screen points are the map surface's pixels (the same space as touch()).
// flyTo: animate the camera to lat/lon (zoom < 0 keeps the zoom) over durationS (<= 0 jumps). UI thread; wakes the render.
void flyTo(double lat, double lon, double zoom, double bearingDeg, double pitchDeg, double durationS);   // NaN angle = keep
void setRouteTiles(std::vector<double> latLon);   // the map along a trip's route, fetched at its start; empty = over
// followTo: flyTo with lat/lon placed on screen row `row` (0 top .. 1 bottom) of the target camera (nav follow camera).
void followTo(double lat, double lon, double zoom, double bearingDeg, double pitchDeg, double row, double durationS, int glide = 0);   // glide: 0 plain, 1 the move into a trip, 2 following it (camera.hpp Glide)
// project: lat/lon pairs -> screen x/y pairs of the LAST PRESENTED frame (so pins match the pixels on screen); a point that
// is not visible (behind the globe, outside a tilted view's ground) gets NaN. Returns that frame's id (0 = none presented).
std::uint64_t project(const double* latLon, std::size_t count, float* xy);
// Hit testing on the presented frame. Check edge taps against globe_check's crossing with margin in pixels.
std::vector<float> projectLine(const double* ll, std::size_t count, float margin);
// unproject: screen point -> lat/lon on the ground of the last presented frame; false off the ground or before any frame.
bool unproject(float x, float y, double& lat, double& lon);
// What a tap at x, y hits: a place icon or its name, a station dot or its name. id 0 = known by name only.
struct TappedPlace { std::uint64_t id = 0; std::string name; double lat = 0, lon = 0; };
bool placeAt(float x, float y, TappedPlace& out);
// The accident, roadwork or closure whose icon is under a tap.
bool incidentAt(float x, float y, TrafficIncident& out);
// Map Modes > Transit. The train and bus lines a tap at x, y hits, nearest first (transit.hpp linesAt).
std::vector<TransitLineInfo> transitLinesAt(float x, float y);
// The lines of the badge under a station name that a tap at x, y hits ("M15").
std::vector<TransitLineInfo> transitBadgeAt(float x, float y);
// Highlight one of them by its id, all others turn grey (bus lines are drawn only this way); 0 = none. False = no tile on screen has this line, nothing changed.
bool selectTransitLine(std::uint64_t muid);
// mapCamera: {frame id, centre lat, centre lon, zoom, bearing deg, pitch deg, width px, height px, density, daVinciHere} of
// the last presented frame (frame id 0 = nothing presented yet). daVinciHere 1 = Apple marks the view centre as a detailed
// city (style-61 bit1), so iOS would offer its 3D button there; 0 = no 3D there (or coverage not loaded yet).
std::vector<double> mapCamera();
// App pins / route lines, drawn by the map renderer in the same frame as the map (marks_gpu.hpp). UI thread; each call only
// records the change and wakes the render thread. Ids are the caller's (one id space for pins and lines).
// markImage: premultiplied RGBA8 pixels (tightly packed) for pins; markImageRelease: no pin uses it any more.
void markImage(int id, int width, int height, std::vector<std::uint8_t> rgba);
void markImageRelease(int id);
// markPin: image `image` with its (anchorU, anchorV) point on lat/lon, alpha 0..1, rotated clockwise; higher z on top.
void markDepth(float minZoom, float liftPx);
void markPin(std::int64_t id, int image, double lat, double lon, float anchorU, float anchorV, float alpha, float rotationDeg, float z,
             bool ground, int hiddenImage, float hiddenAlpha, float scale, float shiftY);   // scale: size around the anchor; shiftY: pixels down
// markLine: lat/lon pairs, stroke width in pixels, colour ARGB, round caps/joins; higher z on top (pins above all lines).
// traffic: slow parts of a route in Apple's colours (route_drape.hpp RouteTraffic); none = argb all along.
void markLine(std::int64_t id, std::vector<double> latLon, float widthPx, std::uint32_t argb, float z, std::uint32_t hidden, RouteTraffic traffic = {});
// The arrows at the turns, on that line (route_drape.hpp RouteArrows); no spans = none. They go with the line.
void markArrows(std::int64_t id, RouteArrows arrows);
// routeHeights: one Apple route polyline (lat/lon pairs, the exact doubles of the directions JSON) and each point's height in
// metres above sea level (elevationCm / 100), the same zero as our ground (no geoid term: that sank the line 32.7 m, phone log 2026-12-23). Kept for the last few routes so markLine can raise a route line onto the raised roads in the
// terrain-on 3D views (iOS RouteLineLogic + StandardRouteElevationSource 0x1b6b20c0c: the route point's own altitude).
void routeHeights(const std::vector<double>& latLon, const std::vector<float>& metres);
void markRemove(std::int64_t id);
}
