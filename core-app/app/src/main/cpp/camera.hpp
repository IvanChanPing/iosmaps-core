#pragma once
// camera — continuous map position, finger gestures, release motion and flat-view tile demand.
// World = Web-Mercator unit square, x east, y DOWN (same direction as tile y). Zoom Z is in 256-unit tiles (iOS camera
// tileSize 256): one world unit = 256 * 2^Z points; points * density = pixels.
// Facts (JOURNAL "SLICE 3 FACTS", VectorKit 24B156 REA): FlatTileSelector keeps a 256-unit tile at level L once its projected
// area <= exp2(1.98 - 2 bias) * 256^2 -> top-down L = ceil(Z - 0.99 + bias); data tiles are 512 px (manifest size 2), so the
// data tile is the selector tile's parent (adjustTileForSize, log2(256/512) = -1); style zoom = Z - 1 (currentStyleZoomLevel).
// OURS (labelled): bias0, zoom clamp minZoom..20.99 (minZoom = traced iOS zoom-out stop, set by core), x wraps at the
// antimeridian. Bearing/pitch and pan/zoom fling are supported; the optional45degree orthographic mode is app policy.
// Kotlin forwards raw pointers. core::touch handles pointer-set changes; followFingers consumes Rust TouchPath MOVE
// samples on the render thread before step()/snapshot(). Camera applies the view inverse and protects its state by mutex.
// Flat dataTiles uses selectorLevel-1; a turned/tilted or splined-globe view instead uses core::globeDataTiles/globe::selectTiles.
// Style zoom is a separate choice: changing it restyles retained geometry, rather than necessarily selecting another resource.
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace iosmaps::core {
struct TileKey {
    int z = 0;
    std::uint32_t x = 0, y = 0;
    bool operator==(const TileKey& o) const { return z == o.z && x == o.x && y == o.y; }
    bool operator!=(const TileKey& o) const { return !(*this == o); }
    bool operator<(const TileKey& o) const { return z != o.z ? z < o.z : x != o.x ? x < o.x : y < o.y; }
    TileKey parent() const { return {z - 1, x >> 1, y >> 1}; }
};

struct CameraState {
    double cx = 0, cy = 0;    // centre, world units
    double zoom = 0;          // Z, 256-unit tiles
    // Globe only (snapshot): log2(scale(cy)/scale(equator)). zoom + zoomShift = the distance-equivalent zoom, which a globe
    // pan keeps fixed (Camera::moveCentre); style zoom and the on-screen zoom read it so they do not change mid-pan.
    double zoomShift = 0;
    // Items 11/12 (owner 2026-12-17 "two fingr til an chang direc"): heading of the screen top, radians clockwise from
    // north, and tilt from straight down, radians. Non-zero values draw through the perspective (globe) camera at every
    // zoom (core.cpp); 0/0 keeps the original north-up paths unchanged.
    double bearing = 0, pitch = 0;
    bool perspective() const { return bearing != 0 || pitch != 0; }
    // Purpose: "really tilted" (two-finger tilt), as opposed to only rotated. 3D building walls, landmarks and Flyover need
    // this: owner 2026-12-18 phone log (build 8b11675) showed 31986-88194 building triangles and Flyover with pitch 0 and
    // only a heading, because both used perspective(). Threshold 0.5 degree (OURS) so a settle that ends a hair above 0
    // still counts as flat. Verification: hostcheck/camera_check.cpp, "buildings presented" log line.
    bool tilted() const { return pitch > 0.5 * 3.141592653589793 / 180; }
    float widthPx = 0, heightPx = 0, density = 1.f;
    // Purpose: one orthographic oblique transform shared by geometry, labels, touches and source demand.
    // Invocation: persisted3D mode; contract:45degrees, no animation, tile projected area never grows.
    // Verification: Actions inverse/coverage assertions and real UI 2D/3D capture phases.
    bool oblique = false;
    float groundCos() const { return oblique ? 0.7071067811865475f : 1.f; }
    float groundHeight() const { return heightPx / groundCos(); }
    float groundTop() const { return (heightPx-groundHeight())/2; }
    double pixelsPerWorld() const;   // 256 * 2^Z * density
};

class Camera {
public:
    Camera(double cx, double cy, double zoom);
    void setViewport(float widthPx, float heightPx, float density);
    bool setOblique(bool enabled);
    // Lowest zoom (the zoom-out stop). core passes globe::minOurZoom(width, density) each frame; default 3 = old flat limit.
    void setMinZoom(double zoom);
    // Globe pan (owner 2026-12-17 "Stil zo in when I pan"). While !oblique and zoom <= maxZoom, a pan/fling/pinch that moves
    // the centre row adds log2(scale(old cy)/scale(new cy)) to the zoom so the globe keeps its size (camera distance fixed,
    // MapLibre getZoomAdjustment; iOS DaVinci globe controller orbits at a fixed distance, Codex VectorKit trace 0x1b7441e2c),
    // the zoom-out stop becomes minZoom - log2(scale(cy)/scale(0.5)), and the flat-map edge limit is not applied.
    // scale = globe::groundScale (Mercator units per metre). core passes it each frame; scale == nullptr turns it off.
    void setGlobe(double maxZoom, double (*scale)(double cy));
    // Metres the picture raises the ground in the middle of the screen (3D view, core.cpp raisedAt), once per frame: a finger holds that ground,
    // not the one at sea level below it, so hills and high streets no longer slip while dragging, pinching or turning.
    void setGroundHeight(double metres);
    double groundMetres() const { std::lock_guard<std::mutex> l(mutex_); return groundHeight_; }
    // MotionEvent: action = getActionMasked(); the arrays hold the pointers that are DOWN after this event (Java leaves out
    // the pointer lifted by ACTION_POINTER_UP; ACTION_UP / ACTION_CANCEL send none). Returns true when the camera moved.
    // nowS (the clock of step()) is for the zoom fling; without it there is none.
    bool touch(int action, int count, const int* ids, const float* xs, const float* ys, double nowS = NAN);
    // Zoom fling (owner 2026-12-25 "Google has fling for zoom in an out"; not iOS): a pinch let go while it moves zooms on around its middle and
    // slows down. Zoom levels still to come, 0 = none.
    double zoomFling() const { std::lock_guard<std::mutex> l(mutex_); return zoomLeft_; }
    // The pinch that just ended: levels a second, how long the fingers rested before the first one lifted, how long until the last one, how many
    // points they were apart. For the log.
    struct Lift { double speed = 0, rest = 0, gap = 0, apart = 0; };
    Lift lift() const { std::lock_guard<std::mutex> l(mutex_); return lift_; }
    // Fling (2026-12-17, owner "Sling velocit"): after a one-finger pan lifts, the map keeps sliding and slows down with
    // the published UIScrollView deceleration model (d = 0.998 per ms, ends 0.1 pt from the end; camera.cpp). fling() starts it from the platform release speed (px/s,
    // Android VelocityTracker); step() advances it on the render thread and returns true while it moved; any new
    // touch-down stops it. Thread safety: same mutex as touch()/snapshot().
    void fling(float vxPxPerS, float vyPxPerS, double nowS);
    bool step(double nowS);
    // Seconds until a running move has shifted the picture by a quarter pixel; 0 = draw the next frame. A parked car gets a new glide with every
    // position (1 s each, once a second): without this the whole map was drawn 60 times a second standing still (owner 2026-12-25 "phone heats up").
    double restS(double nowS) const;
    bool flinging() const;   // also true while pitch/heading settle back or animateTo runs (step() keeps the frames coming)
    CameraState snapshot() const;
    // Purpose: move the map to a place for the app UI (REA screens port, owner 2026-12-18: search result, place card,
    // route overview). Invocation: core::flyTo from the UI thread; step() advances it on the render thread.
    // Contract: centre in world units (x wraps the short way), zoom < 0 keeps the current zoom, bearing/pitch radians (NaN
    // keeps; the zoom's pitch limit still applies unless lowView); durationS <= 0 jumps.
    // lowView: the nav camera may look flatter than a finger can tilt the map (Apple's lane-change camera: 85 deg); stays until a two-finger
    // gesture or the next move without it.
    // iOS EaseInEaseOut curve, eye height linear (camera.cpp step). A touch-down stops it.
    // The camera of a trip. Enter: the move into it, one move to the end. Follow: the next place to look at; while Enter still runs only its
    // goal moves along. iOS: one 1.5 s move, eased, aimed at the live camera (startWithPounce 0x1b74bbdbc -> animateCameraWithDuration 0x1b74be038).
    // Started anew at every position it took 6 s in steps on the phone (2026-12-25).
    enum class Glide { Plain, Enter, Follow };
    void animateTo(double cx, double cy, double zoom, double bearing, double pitch, double durationS, double nowS, bool lowView = false, Glide glide = Glide::Plain);

private:
    struct Pointer { int id; float x, y; };
    mutable std::mutex mutex_;
    CameraState state_;
    std::vector<Pointer> previous_;
    double minZoom_ = 3.0;
    double lowPitch_ = 0;   // pitch limit of a lowView move, 0 = the zoom's
    double flingVx_ = 0, flingVy_ = 0, flingLast_ = 0;   // points per ms, seconds
    bool flingActive_ = false;
    struct Spread { double at, levels, points; };   // seconds, log2 of the finger distance on the ground, the distance on the screen
    std::vector<Spread> spreads_;           // of the running pinch, the last 0.1 s
    double pinchX_ = 0, pinchY_ = 0;        // its middle, as Pointer
    double pinchSpeed_ = 0, pinchEnd_ = 0, pinchRest_ = 0, pinchApart_ = 0;  // zoom levels a second when the first finger went up, when that was, seconds since the last move, points apart
    Lift lift_;
    double zoomLeft_ = 0, zoomWay_ = 0, zoomStart_ = 0, zoomDecay_ = 5;
    void startZoomFling(double nowS);
    void zoomAbout(double by, double x, double y);
    double globeMaxZoom_ = 0;
    double groundHeight_ = 0;
    double (*globeScale_)(double) = nullptr;
    // Two-finger gesture (items 11/12). Undecided until the fingers move 10 pt; Tilt = both fingers move up/down together
    // while side by side (iOS pitch recogniser; its exact thresholds are in UIKit/MapKit, not read: OURS), else
    // PinchRotate (zoom + twist together, as iOS allows). Tilt holds until the finger set changes.
    enum class Two { None, Undecided, Tilt, PinchRotate };
    Two two_ = Two::None;
    float twoStart_[4] = {};   // x0, y0, x1, y1 when the second finger went down (ground-adjusted pixels)
    double beganPitch_ = 0;
    // Rotation hysteresis (item 15, owner 2026-12-21 "pinch at tilt seems to rotate earth"): iOS UIKit 24B156
    // -[_UIRotationGestureRecognizerDriver touchesMoved:withEvent:] 0x184f8e4dc (hysteresis on by default, init 0x184c452d4)
    // starts rotating only once the finger line turned more than (5 + 5*sqrt(min(|spread/startSpread - 1|, 1))) degrees,
    // then shifts its start angle by that amount (no jump). rotRef_ = angle the heading follows from once rotating_.
    bool rotating_ = false;
    double rotRef_ = 0, rotSpread0_ = 0;
    // Settle (OURS: 0.3 s ease-out cubic tween): pitch back inside the zoom's limit after the rubber band, heading back to
    // north once zoomed out to where iOS does not rotate (canRotate needs iOS zoom > 6).
    bool settling_ = false;
    double settleStart_ = 0, settleFrom_[2] = {}, settleTo_[2] = {};
    // Glide::Follow runs on a cubic curve that starts with the speed the map has and arrives at travelling speed, so it never stops at a position
    // (iOS VKRunningCurve appendPosition 0x1b6a8d5f8: handles of a third of the speed, at most half the way).
    bool curve_ = false; double curveV0_[5] = {}, curveV1_[5] = {};   // change over the whole piece at its start and end, as animTo_
    bool entering_ = false;    // the running animation is Glide::Enter
    bool animating_ = false;   // animateTo: cx, cy, zoom from/to
    double steppedAt_ = 0;   // time of the last picture: state_ is the place then
    double animStart_ = 0, animDuration_ = 0, animFrom_[5] = {}, animTo_[5] = {};   // cx, cy, zoom, bearing, pitch
    bool globeActive() const;
    double iosZoomNow() const;
    bool canRotate() const;
    double pitchLimit() const;
    // Perspective pan: move the centre so the ground point under screen (x0, y0) ends under (x1, y1). False if a ray misses.
    bool panScreen(double x0, double y0, double x1, double y1);
    double minZoomHere() const;
    void moveCentre(double cx, double cy);
    void clamp();
};

int selectorLevel(double zoom);                      // clamp(ceil(Z - 0.99), 1, 25), bias 0
// Labels (names, businesses, station dots, incidents) use the same zoom with its fraction: iOS LabelManager::layout 0x1b65083e8 takes the whole
// part of the camera zoom, and roadMetricsForZ 0x1b6a37994 takes the world as 768 x 2^z points = our zoom z + 1 .. z + 2. Proven on three iPhone
// pictures of New York (2026-12-25): at our zoom 9.0 and 9.4 no name with first zoom 9, at 10.0 39 of them; text sizes are those of zoom - 1.
inline double labelZoom(double zoom) { return zoom - 1.0; }
int styleZoom(double zoom);                          // floor(Z - 1) clamped 0..23 (slice 3a: integer; iOS uses 1/8 steps)
std::vector<TileKey> dataTiles(const CameraState&);  // level selectorLevel-1, covering the view, centre-first
// Tile (z,x,y) -> clip transform for map.vert: clip = tilePos * scale + offset (tile y up, clip y down). Doubles inside.
void tileTransform(const CameraState&, const TileKey&, float out[4]);
// Tile square in logical ground-plane pixels before oblique compression (x0,y0,x1,y1), unclipped.
void tileScreenRect(const CameraState&, const TileKey&, float out[4]);
}  // namespace iosmaps::core
