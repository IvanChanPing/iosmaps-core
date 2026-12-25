// camera.cpp — see camera.hpp.
#include "camera.hpp"
#include "globe.hpp"
#include <algorithm>
#include <cmath>

namespace iosmaps::core {
namespace {
// OURS (labelled): upper limit until the iOS camera limits are read. 20.99 keeps the data tile level <= 19.
// The lower limit is Camera::minZoom_ (core passes globe::minOurZoom, the traced iOS zoom-out stop, GLOBE_SPEC 20:45).
constexpr double kMaxZoom = 20.99;
// MotionEvent.getActionMasked values (android.view.MotionEvent).
constexpr int kDown = 0, kUp = 1, kMove = 2, kCancel = 3, kPointerDown = 5, kPointerUp = 6;
// Fling (owner 2026-12-17: "make up ur own flin from something created by ppl"): the published UIScrollView deceleration
// model, super-ultra/ScrollTimingParameters (ScrollTimingParameters.swift): v(t) = v0 d^(1000 t), x(t) = x0 + (d^(1000 t) - 1)
// / (1000 ln d) v0, ends when the distance still to go is below a threshold. d = UIScrollView.DecelerationRate.normal
// = 0.998 per ms (Apple SDK value); threshold 0.1 pt (the article's suggested epsilon). NOT iOS Maps' own numbers: the
// 24B156 dyld cache has no caller of VectorKit _dynamicValueAnimation (adrjmp/GOT scan, JOURNAL 2026-12-17 19:30).
// The minimum lift speed is OURS.
constexpr double kDecelerationRate = 0.998;
constexpr double kFlingThresholdPt = 0.1;
constexpr double kFlingMinPtPerS = 100;
// Zoom fling (owner 2026-12-25 "Fling shoul have easin like iOS an googl maps"): the slow-down of Google Maps' slide, read from libgoogle3.so 26.47
// (frame update 0x12eebc4, projects/gmaps-camera-engine pan_dynamics.cpp): speed * e^(-5 t), so it goes on for speed / 5; a finger that rests loses
// its speed with e^(-30 t). OURS: that the zoom uses it (no zoom value of Google's own was found), at most 4 levels, none under
// 0.7 levels a second (what 200 pt from the middle moves at Google's lowest slide, 100 pt/s), and the end, 0.0005 levels = 0.07 pt there.
// How far = how fast the fingers move on the screen (owner 2026-12-25 "Flin should be proportiona to how har"; MapLibre Android too: px/s * 2.5e-4).
// Levels a second are no measure for it: the same fingers 100 pt apart make three times as many as 300 pt apart. So the distance is what this finger
// speed gives at 200 pt apart, and the slow-down is fitted to it: it starts at the speed the map has, close fingers stop sooner, wide ones later
// (OURS: not slower than e^(-2.5 t), reached at 400 pt).
// Before: MapLibre's 1 - (1 - t)^2, over after 0.3 to 0.4 s, and 6 of 10 pinches of the owner had none (phone log of build 199).
constexpr double kZoomFlingMax = 4, kZoomDecay = 5, kZoomDecayMin = 2.5, kFingersPt = 200, kRestDecay = 30, kZoomFlingMin = 0.7, kZoomFlingEnd = 0.0005;
constexpr double kSpeedS = 0.1, kEventS = 0.02;   // speed over the last 0.1 s; up to 0.02 s between two events is no rest
// Items 11/12. iOS VKMapGestureCameraController updatePitch:translation: 0x1b7003354 (VectorKit 24B156, JOURNAL 23:45Z):
// newPitch = beganPitch - translation; past the limit a rubber band 1/(((max - p) 0.55)/4deg - 1) + 1 of a 4 deg band
// (0x0.0698131701 rad), result clamped to [0, max + 4 deg]. The points -> radians scale lives in MapKit (forbidden):
// OURS 0.5 deg per point = Mapbox GL touch pitch (degreesPerPixelMoved). Decision thresholds OURS.
constexpr double kPi = 3.14159265358979323846;
constexpr double kRubberBand = 0.0698131701, kRubberK = 0.55;
constexpr double kTiltRadPerPt = 0.5 * kPi / 180;
constexpr double kDecidePt = 10, kSpreadTolerance = 0.1, kTwistTolerance = 10 * kPi / 180;
constexpr double kSettleS = 0.3;
double wrapHalf(double d) { return d - std::floor(d + 0.5); }
double wrapAngle(double a) { return a - 2 * kPi * std::floor(a / (2 * kPi) + 0.5); }
}  // namespace

double CameraState::pixelsPerWorld() const { return 256.0 * std::exp2(zoom) * density; }

Camera::Camera(double cx, double cy, double zoom) { state_.cx = cx; state_.cy = cy; state_.zoom = zoom; clamp(); }

void Camera::setViewport(float widthPx, float heightPx, float density) {
    std::lock_guard<std::mutex> l(mutex_);
    state_.widthPx = widthPx; state_.heightPx = heightPx; state_.density = density > 0 ? density : 1.f;
}

void Camera::setMinZoom(double zoom) {
    std::lock_guard<std::mutex> l(mutex_);
    if (!(zoom > 0) || zoom >= kMaxZoom || zoom == minZoom_) return;
    minZoom_ = zoom; clamp();
}

void Camera::setGlobe(double maxZoom, double (*scale)(double)) {
    std::lock_guard<std::mutex> l(mutex_);
    globeMaxZoom_ = maxZoom; globeScale_ = scale;
}

void Camera::setGroundHeight(double metres) {
    std::lock_guard<std::mutex> l(mutex_);
    groundHeight_ = std::isfinite(metres) ? metres : 0;
}

bool Camera::globeActive() const { return globeScale_ && !state_.oblique && state_.zoom <= globeMaxZoom_; }

double Camera::iosZoomNow() const { return globe::iosZoom(state_.zoom + (globeActive() && globeScale_ ?
    std::log2(globeScale_(state_.cy) / globeScale_(0.5)) : 0.0), state_.widthPx, state_.density); }
bool Camera::canRotate() const { return !state_.oblique && iosZoomNow() > 6; }   // iOS canRotate: zoom > 6
double Camera::pitchLimit() const { return state_.oblique ? 0 : std::max(globe::maxPitch(iosZoomNow()), lowPitch_); }

bool Camera::panScreen(double x0, double y0, double x1, double y1) {
    const globe::View v = globe::makeView(state_.cx, state_.cy, state_.zoom, state_.widthPx, state_.heightPx,
                                          state_.density, state_.bearing, state_.pitch);
    double ax, ay, bx, by;
    if (!globe::groundPoint(v, float(x0), float(y0), ax, ay, groundHeight_) || !globe::groundPoint(v, float(x1), float(y1), bx, by, groundHeight_))
        return false;
    moveCentre(state_.cx + wrapHalf(ax - bx), state_.cy + (ay - by));
    return true;
}

// Globe: the stop keeps the equator globe size at every latitude (distance ~ 2^-zoom / scale(cy) fixed).
double Camera::minZoomHere() const {
    if (!globeActive()) return minZoom_;
    const double s = globeScale_(state_.cy), s0 = globeScale_(0.5);
    return s > 0 && s0 > 0 ? minZoom_ - std::log2(s / s0) : minZoom_;
}

// Every centre move (pan, pinch anchor, fling). On the globe the zoom follows the centre row so the camera distance and
// the globe size stay the same (owner 2026-12-17 "Stil zo in when I pan"; MapLibre vertical_perspective_camera_helper.ts
// handleMapControlsPan + globe_utils.ts getZoomAdjustment = log2(cos new / cos old); our scale is the geodetic one).
void Camera::moveCentre(double cx, double cy) {
    const bool globe = globeActive();
    const double s0 = globe ? globeScale_(state_.cy) : 0;
    state_.cx = cx; state_.cy = std::clamp(cy, 0.0, 1.0);
    if (!globe) return;
    const double s1 = globeScale_(state_.cy);
    if (s0 > 0 && s1 > 0) state_.zoom -= std::log2(s1 / s0);
}

void Camera::clamp() {
    state_.zoom = std::clamp(state_.zoom, minZoomHere(), kMaxZoom);
    // Globe (slice S1): panning across the antimeridian keeps going round, as in iOS (sim run 49892838630 pan rotates
    // the globe). The flat map already clamps tile indices, so wrapping changes nothing there.
    state_.cx -= std::floor(state_.cx);
    state_.cy = std::clamp(state_.cy, 0.0, 1.0);
    // Pitch never leaves [0, limit + rubber band] (iOS clamp); step() settles it inside the limit after the gesture.
    {
        const double limit = pitchLimit();
        state_.pitch = std::clamp(state_.pitch, 0.0, limit > 0 ? limit + kRubberBand : 0.0);
    }
    // iOS -[VKCamera setPosition:] 0x1b6a7d9d4 (VectorKit 24B156, REA cl-pan-vkcam-setpos): y = min(max(y, z*t), 1 - z*t)
    // with z = Mercator camera height, t = tanHalfVerticalFOV (+0x80, cl-cam-tanv); a pan keeps z (updatePan delta z = 0).
    // z*t = half the view height in world units, so the top and bottom view edges never leave the Mercator square.
    // Owner bug 2026-12-17 "drag down on the globe zooms in": without this a drag carried the centre to the pole and
    // globe.cpp makeView (distance ~ cos(lat)) moved the camera in. At the globe stop (zoom 2) this limits the centre to
    // about +-25.5 deg on a 402 x 874 pt screen. Superseded ON THE GLOBE (owner 2026-12-17 "Stil zo in when I pan": the
    // limit is 43 deg on a 360 pt phone and the globe still grew 1/cos): there moveCentre keeps the distance fixed and
    // this flat-map limit is skipped (iOS DaVinci globe controller has no viewport Y clamp, Codex trace 0x1b7441e2c).
    if (!globeActive() && state_.heightPx > 0 && state_.density > 0) {
        const double half = state_.heightPx / (2.0 * state_.pixelsPerWorld());
        state_.cy = std::min(std::max(state_.cy, half), 1.0 - half);
    }
}

bool Camera::setOblique(bool enabled) {
    std::lock_guard<std::mutex> l(mutex_);if(state_.oblique==enabled)return false;
    state_.oblique=enabled;previous_.clear();zoomLeft_=0;two_=Two::None;settling_=false;
    if(enabled){state_.pitch=0;state_.bearing=0;}   // the 3D button view is the flat 45-degree path: no tilt/heading
    return true;
}

// The place on a cubic curve from a to b at t 0..1; va, vb = its slope at the ends. speed = the slope at t.
static double curveAt(double a, double b, double va, double vb, double t, double& speed) {
    const double c3 = va + vb - 2 * (b - a), c2 = 3 * (b - a) - 2 * va - vb;
    speed = va + t * (2 * c2 + 3 * t * c3);
    return a + t * (va + t * (c2 + t * c3));
}

bool Camera::touch(int action, int count, const int* ids, const float* xs, const float* ys, double nowS) {
    std::lock_guard<std::mutex> l(mutex_);
    if (action == kDown || action == kPointerDown) { flingActive_ = false; animating_ = false; zoomLeft_ = 0; pinchSpeed_ = 0; }   // a new touch catches the moving map
    std::vector<Pointer> now;
    for (int i = 0; i < count; ++i) now.push_back({ids[i], xs[i], (ys[i]-state_.heightPx/2)/state_.groundCos()+state_.heightPx/2});
    std::sort(now.begin(), now.end(), [](const Pointer& a, const Pointer& b) { return a.id < b.id; });
    bool sameSet = now.size() == previous_.size() && !now.empty();
    for (std::size_t i = 0; sameSet && i < now.size(); ++i) sameSet = now[i].id == previous_[i].id;
    bool moved = false;
    // Two-finger gesture state (items 11/12): a new pair starts Undecided; any other finger count ends it.
    if (!sameSet) {
        if (action == kPointerUp && two_ == Two::PinchRotate && spreads_.size() > 1) {
            const double time = spreads_.back().at - spreads_.front().at;
            pinchRest_ = nowS - spreads_.back().at;
            pinchSpeed_ = time > 0.01 ? (spreads_.back().levels - spreads_.front().levels) / time * std::exp(-kRestDecay * std::max(0.0, pinchRest_ - kEventS)) : 0;
            pinchApart_ = spreads_.back().points;
            pinchEnd_ = nowS;
        }
        spreads_.clear();
        if (now.size() == 2) {
            two_ = Two::Undecided; beganPitch_ = state_.pitch; settling_ = false;
            twoStart_[0] = now[0].x; twoStart_[1] = now[0].y; twoStart_[2] = now[1].x; twoStart_[3] = now[1].y;
            rotating_ = false; rotRef_ = std::atan2(now[1].y - now[0].y, now[1].x - now[0].x);
            rotSpread0_ = std::hypot(now[1].x - now[0].x, now[1].y - now[0].y);
        } else {
            if (two_ != Two::None) lowPitch_ = 0;   // step() eases the pitch back inside the zoom's limit
            two_ = Two::None;
        }
    }
    std::vector<Pointer> before = previous_;
    if (action == kMove && sameSet && now.size() >= 2 && two_ == Two::Undecided && state_.widthPx > 0) {
        const double k = state_.density > 0 ? state_.density : 1.0;
        const double dy0 = (now[0].y - twoStart_[1]) / k, dy1 = (now[1].y - twoStart_[3]) / k;
        const double dx0 = (now[0].x - twoStart_[0]) / k, dx1 = (now[1].x - twoStart_[2]) / k;
        const double sx = twoStart_[2] - twoStart_[0], sy = twoStart_[3] - twoStart_[1];
        const double spread0 = std::hypot(sx, sy), spread1 = std::hypot(now[1].x - now[0].x, now[1].y - now[0].y);
        const double twist = wrapAngle(std::atan2(now[1].y - now[0].y, now[1].x - now[0].x) - std::atan2(sy, sx));
        const double ratio = spread0 > 1 ? spread1 / spread0 : 1.0;
        const bool sideBySide = std::abs(sy) < std::abs(sx);   // finger line within 45 deg of horizontal
        // Decide on the two fingers' MIDPOINT movement (Mapbox ShoveGestureDetector: average Y vs threshold; MapLibre
        // TwoFingersTouchPitchHandler: both fingers same vertical direction, pitch from the average), not per finger: a
        // per-finger max let the leading finger decide PinchRotate before the lagging one reached the tilt threshold
        // (owner 2026-12-20 "two finger tilt is hard to get to register"; host repro tmp/tiltrepro 3 of 4 failed).
        const double travel = std::hypot((dx0 + dx1) / 2, (dy0 + dy1) / 2);
        if (sideBySide && pitchLimit() > 0 && dy0 * dy1 > 0 && std::abs(dy0 + dy1) / 2 >= kDecidePt &&
            std::abs(ratio - 1) < kSpreadTolerance && std::abs(twist) < kTwistTolerance &&
            std::abs(dy0 + dy1) > std::abs(dx0 + dx1)) {
            two_ = Two::Tilt;
        } else if (travel >= kDecidePt || std::abs(ratio - 1) >= kSpreadTolerance || std::abs(twist) >= kTwistTolerance) {
            two_ = Two::PinchRotate;
            // Apply the whole movement since the second finger went down (nothing is lost to the decision dead zone).
            before = now;
            before[0].x = twoStart_[0]; before[0].y = twoStart_[1]; before[1].x = twoStart_[2]; before[1].y = twoStart_[3];
        }
    }
    if (action == kMove && sameSet && now.size() == 2 && two_ == Two::PinchRotate && std::isfinite(nowS)) {
        const double spread = std::hypot(now[0].x - now[1].x, now[0].y - now[1].y);
        if (spread > 1) spreads_.push_back({nowS, std::log2(spread), std::hypot(now[0].x - now[1].x, (now[0].y - now[1].y) * state_.groundCos()) / state_.density});
        while (!spreads_.empty() && nowS - spreads_.front().at > kSpeedS) spreads_.erase(spreads_.begin());
        pinchX_ = (now[0].x + now[1].x) / 2; pinchY_ = (now[0].y + now[1].y) / 2;
    }
    if (action == kMove && sameSet && state_.widthPx > 0 && now.size() >= 2 && two_ == Two::Tilt) {
        // iOS updatePitch:translation: translation = common vertical finger movement (points, y down); up tilts away.
        const double k = state_.density > 0 ? state_.density : 1.0;
        const double translation = ((now[0].y - twoStart_[1]) + (now[1].y - twoStart_[3])) / 2 / k;
        double p = beganPitch_ - translation * kTiltRadPerPt;
        const double limit = std::max(0.0, pitchLimit()), band = limit > 0 ? kRubberBand : 0.0;
        if (band > 0 && p > limit) p = limit + band * (1.0 / (((limit - p) * kRubberK) / band - 1.0) + 1.0);
        else if (band > 0 && p < 0) p = (1.0 / ((p * -kRubberK) / band + 1.0) - 1.0) * band;
        state_.pitch = std::clamp(p, 0.0, limit + band);
        moved = true;
    } else if (action == kMove && sameSet && state_.widthPx > 0 && now.size() >= 2 && two_ == Two::Undecided) {
        // dead zone: nothing moves until the gesture is recognised
    } else if (action == kMove && sameSet && state_.widthPx > 0 && !state_.oblique &&
               (state_.perspective() || (now.size() >= 2 && canRotate()))) {
        // Perspective / rotating path: ground-ray anchoring (globe::groundPoint), exact under any heading and tilt.
        if (now.size() == 1) {
            panScreen(before[0].x, before[0].y, now[0].x, now[0].y);
        } else {
            const double c0x = (before[0].x + before[1].x) / 2, c0y = (before[0].y + before[1].y) / 2;
            const double c1x = (now[0].x + now[1].x) / 2, c1y = (now[0].y + now[1].y) / 2;
            const double d0 = std::hypot(before[0].x - before[1].x, before[0].y - before[1].y);
            const double d1 = std::hypot(now[0].x - now[1].x, now[0].y - now[1].y);
            const globe::View v0 = globe::makeView(state_.cx, state_.cy, state_.zoom, state_.widthPx, state_.heightPx,
                                                   state_.density, state_.bearing, state_.pitch);
            double ax, ay;
            const bool anchored = globe::groundPoint(v0, float(c0x), float(c0y), ax, ay, groundHeight_);
            if (d0 > 1 && d1 > 1) state_.zoom = std::clamp(state_.zoom + std::log2(d1 / d0), minZoomHere(), kMaxZoom);
            // Twist: content follows the fingers, so a clockwise screen turn lowers the heading (screen y is down).
            // iOS rotation hysteresis (camera.hpp rotating_): no turn until the finger line passed the threshold.
            if (canRotate()) {
                const double cur = std::atan2(now[1].y - now[0].y, now[1].x - now[0].x);
                if (!rotating_) {
                    const double change = rotSpread0_ > 1 ? std::abs(d1 / rotSpread0_ - 1.0) : 0.0;
                    const double theta = (5.0 + 5.0 * std::sqrt(std::min(change, 1.0))) * kPi / 180.0;
                    const double diff = wrapAngle(cur - rotRef_);
                    if (std::abs(diff) > theta) { rotating_ = true; rotRef_ = wrapAngle(rotRef_ + (diff > 0 ? theta : -theta)); }
                }
                if (rotating_) {
                    state_.bearing = wrapAngle(state_.bearing - wrapAngle(cur - rotRef_));
                    rotRef_ = cur;
                }
            }
            const globe::View v1 = globe::makeView(state_.cx, state_.cy, state_.zoom, state_.widthPx, state_.heightPx,
                                                   state_.density, state_.bearing, state_.pitch);
            double bx, by;
            if (anchored && globe::groundPoint(v1, float(c1x), float(c1y), bx, by, groundHeight_))
                moveCentre(state_.cx + wrapHalf(ax - bx), state_.cy + (ay - by));
        }
        clamp();
        moved = true;
    } else if (action == kMove && sameSet && state_.widthPx > 0) {
        const double s0 = state_.pixelsPerWorld();
        const auto& previous_ = before;
        if (now.size() == 1) {   // pan: the world point under the finger follows the finger
            moveCentre(state_.cx - (now[0].x - previous_[0].x) / s0, state_.cy - (now[0].y - previous_[0].y) / s0);
        } else {                 // pan + zoom about the centroid of the first two pointers
            const auto centroid = [](const std::vector<Pointer>& p, double& x, double& y) { x = (p[0].x + p[1].x) / 2; y = (p[0].y + p[1].y) / 2; };
            const auto spread = [](const std::vector<Pointer>& p) { return std::hypot(p[0].x - p[1].x, p[0].y - p[1].y); };
            double c0x, c0y, c1x, c1y;
            centroid(previous_, c0x, c0y);
            centroid(now, c1x, c1y);
            const double d0 = spread(previous_), d1 = spread(now);
            const double wx = state_.cx + (c0x - state_.widthPx / 2) / s0, wy = state_.cy + (c0y - state_.heightPx / 2) / s0;
            if (d0 > 1 && d1 > 1) state_.zoom += std::log2(d1 / d0);
            state_.zoom = std::clamp(state_.zoom, minZoomHere(), kMaxZoom);
            const double s1 = state_.pixelsPerWorld();
            moveCentre(wx - (c1x - state_.widthPx / 2) / s1, wy - (c1y - state_.heightPx / 2) / s1);
        }
        clamp();
        moved = true;
    }
    // Any change of the pointer set (down, pointer down/up, up, cancel) re-anchors: no jump when a finger is added/lifted.
    previous_ = (action == kUp || action == kCancel) ? std::vector<Pointer>{} : now;
    if (action == kUp) { lift_ = {pinchSpeed_, pinchRest_, nowS - pinchEnd_, pinchApart_}; startZoomFling(nowS); }
    if (action == kUp || action == kCancel) pinchSpeed_ = 0;
    return moved;
}

void Camera::startZoomFling(double nowS) {
    // It slows down from the first finger that lifts, also while the other one still rests on the screen.
    const double speed = std::abs(pinchSpeed_) * std::exp(-kZoomDecay * (nowS - pinchEnd_));
    const double fingers = speed * pinchApart_ / kFingersPt;   // levels a second this finger speed makes at kFingersPt apart
    if (!(fingers >= kZoomFlingMin)) return;
    const double way = std::min({fingers / kZoomDecay, speed / kZoomDecayMin, kZoomFlingMax});
    zoomDecay_ = speed / way;
    zoomLeft_ = zoomWay_ = std::copysign(way, pinchSpeed_);
    zoomStart_ = nowS;
}

// Zoom with the ground under the screen point (x, y) staying there, as touch() does for two fingers.
void Camera::zoomAbout(double by, double x, double y) {
    const double to = std::clamp(state_.zoom + by, minZoomHere(), kMaxZoom);
    if (!state_.oblique && (state_.perspective() || canRotate())) {
        const auto ground = [&](double& gx, double& gy) {
            return globe::groundPoint(globe::makeView(state_.cx, state_.cy, state_.zoom, state_.widthPx, state_.heightPx, state_.density, state_.bearing, state_.pitch),
                                      float(x), float(y), gx, gy, groundHeight_); };
        double ax, ay, bx, by1;
        const bool held = ground(ax, ay);
        state_.zoom = to;
        if (held && ground(bx, by1)) moveCentre(state_.cx + wrapHalf(ax - bx), state_.cy + (ay - by1));
    } else {
        const double dx = x - state_.widthPx / 2, dy = y - state_.heightPx / 2, s0 = state_.pixelsPerWorld();
        state_.zoom = to;
        const double s1 = state_.pixelsPerWorld();
        moveCentre(state_.cx + dx / s0 - dx / s1, state_.cy + dy / s0 - dy / s1);
    }
    clamp();
}

void Camera::fling(float vxPxPerS, float vyPxPerS, double nowS) {
    std::lock_guard<std::mutex> l(mutex_);
    const double vx = vxPxPerS / state_.density, vy = vyPxPerS / state_.density;   // points per second
    flingActive_ = std::isfinite(vx) && std::isfinite(vy) && std::hypot(vx, vy) >= kFlingMinPtPerS;
    flingVx_ = vx * 0.001; flingVy_ = vy * 0.001;
    flingLast_ = nowS;
}

bool Camera::step(double nowS) {
    std::lock_guard<std::mutex> l(mutex_);
    const struct Stamp { double& at; double now; ~Stamp() { at = now; } } stamp{steppedAt_, nowS};
    if (!(state_.widthPx > 0)) return false;
    bool moved = false;
    // Settle (items 11/12): after a tilt the pitch eases back inside the zoom's limit; zoomed out to where iOS does not
    // rotate, the heading eases back to north. Not while two fingers are tilting/twisting.
    if (two_ == Two::None) {
        const double limit = std::max(0.0, pitchLimit());
        const double wantPitch = std::clamp(state_.pitch, 0.0, limit), wantBearing = canRotate() ? state_.bearing : 0.0;
        if (!settling_ && (wantPitch != state_.pitch || wantBearing != state_.bearing)) {
            settling_ = true; settleStart_ = nowS;
            settleFrom_[0] = state_.pitch; settleFrom_[1] = state_.bearing;
            settleTo_[0] = wantPitch; settleTo_[1] = wantBearing;
        }
    }
    if (settling_) {
        const double t = std::clamp((nowS - settleStart_) / kSettleS, 0.0, 1.0), e = 1 - std::pow(1 - t, 3);
        state_.pitch = settleFrom_[0] + (settleTo_[0] - settleFrom_[0]) * e;
        state_.bearing = wrapAngle(settleFrom_[1] + wrapAngle(settleTo_[1] - settleFrom_[1]) * e);
        if (t >= 1) { state_.pitch = settleTo_[0]; state_.bearing = settleTo_[1]; settling_ = false; }
        moved = true;
    }
    if (animating_) {   // animateTo (UI fly-to), iOS VKMapCameraController: kCAMediaTimingFunctionEaseInEaseOut over the eye position
        const double t = animDuration_ > 0 ? std::clamp((nowS - animStart_) / animDuration_, 0.0, 1.0) : 1.0;
        // cubic-bezier (0.42,0)(0.58,1) (Apple docs JSON): solve bx(u) = t for u by bisection, e = by(u).
        const auto bez = [](double u, double p1, double p2) { const double v = 1 - u; return 3 * v * v * u * p1 + 3 * v * u * u * p2 + u * u * u; };
        double lo = 0, hi = 1, u = t;
        for (int i = 0; i < 30; ++i) { u = (lo + hi) / 2; (bez(u, 0.42, 0.58) < t ? lo : hi) = u; }
        const double e = t >= 1 ? 1.0 : bez(u, 0.0, 1.0);
        if (curve_) {
            double at[5];
            for (int i = 0; i < 5; ++i) { double speed; at[i] = curveAt(animFrom_[i], animTo_[i], curveV0_[i], curveV1_[i], t, speed); }
            state_.cx = at[0]; state_.cy = at[1]; state_.zoom = at[2]; state_.bearing = wrapAngle(at[3]); state_.pitch = std::max(0.0, at[4]);
        } else {
        state_.cx = animFrom_[0] + (animTo_[0] - animFrom_[0]) * e;
        state_.cy = animFrom_[1] + (animTo_[1] - animFrom_[1]) * e;
        // iOS moves the eye in a straight line: height (proportional to 2^-zoom) changes linearly, zoom = -log2(lerped height).
        const double h0 = std::exp2(-animFrom_[2]), h1 = std::exp2(-animTo_[2]);
        state_.zoom = -std::log2(h0 + (h1 - h0) * e);
        state_.bearing = wrapAngle(animFrom_[3] + (animTo_[3] - animFrom_[3]) * e);
        state_.pitch = animFrom_[4] + (animTo_[4] - animFrom_[4]) * e;
        }
        clamp();
        if (t >= 1) animating_ = false;
        moved = true;
    }
    if (zoomLeft_ != 0) {
        double left = zoomWay_ * std::exp(-zoomDecay_ * std::max(0.0, nowS - zoomStart_));
        if (std::abs(left) < kZoomFlingEnd) left = 0;
        zoomAbout(zoomLeft_ - left, pinchX_, pinchY_);
        zoomLeft_ = left;
        if ((zoomWay_ > 0 && state_.zoom >= kMaxZoom) || (zoomWay_ < 0 && state_.zoom <= minZoomHere())) zoomLeft_ = 0;   // at the end of the zoom range
        moved = true;
    }
    if (!flingActive_) return moved;
    const double dt = std::clamp(nowS - flingLast_, 0.0, 0.1);   // OURS: a stalled frame never jumps further than 100 ms
    flingLast_ = nowS;
    // Distance this tick = v (d^(1000 dt) - 1) / ln d with v in points per ms (integral of v d^t over dt*1000 ms).
    const double lnd = std::log(kDecelerationRate), f = std::pow(kDecelerationRate, 1000.0 * dt), k = (f - 1.0) / lnd;
    // Same direction as a finger pan (touch()): content follows the velocity; screen y is ground y / groundCos.
    const double s0 = state_.pixelsPerWorld();
    if (state_.perspective()) {   // tilted/rotated: slide the ground under the screen centre along the screen velocity
        const double cx = state_.widthPx / 2, cy = state_.heightPx / 2;
        if (!panScreen(cx, cy, cx + flingVx_ * k * state_.density, cy + flingVy_ * k * state_.density)) flingActive_ = false;
    } else
    moveCentre(state_.cx - flingVx_ * k * state_.density / s0,
               state_.cy - flingVy_ * k * state_.density / state_.groundCos() / s0);
    clamp();
    flingVx_ *= f; flingVy_ *= f;
    if (std::hypot(flingVx_, flingVy_) / -lnd < kFlingThresholdPt) flingActive_ = false;   // distance still to go < 0.1 pt
    return true;
}

bool Camera::flinging() const { std::lock_guard<std::mutex> l(mutex_); return flingActive_ || settling_ || animating_ || zoomLeft_ != 0; }

double Camera::restS(double nowS) const {
    std::lock_guard<std::mutex> l(mutex_);
    if (!animating_ || flingActive_ || settling_) return 0;
    const double left = animStart_ + animDuration_ - nowS;
    if (!(left > 0)) return 0;
    CameraState to = state_; to.zoom = std::max(animFrom_[2], animTo_[2]);
    const double half = std::hypot(state_.widthPx, state_.heightPx) / 2;
    // Farthest any point on screen travels, in pixels; doubled for the near ground of a tilted view (OURS, on the safe side).
    const double pixels = 2 * (std::hypot(animTo_[0] - animFrom_[0], animTo_[1] - animFrom_[1]) * to.pixelsPerWorld()
        + (std::abs(animTo_[2] - animFrom_[2]) * 0.6931 + std::abs(animTo_[3] - animFrom_[3]) + 2 * std::abs(animTo_[4] - animFrom_[4])) * half);
    if (pixels <= 0.25) return left;
    const double wait = std::min(left, 0.25 * animDuration_ / (1.75 * pixels));   // 1.75 = steepest part of the ease curve
    return wait < 1.0 / 45 ? 0 : wait;
}

void Camera::animateTo(double cx, double cy, double zoom, double bearing, double pitch, double durationS, double nowS, bool lowView, Glide glide) {
    std::lock_guard<std::mutex> l(mutex_);
    flingActive_ = false; zoomLeft_ = 0;
    const bool same = glide == Glide::Follow && entering_ && animating_ && nowS < animStart_ + animDuration_;   // start, time and place it came from stay
    double speed[5] = {};   // of the running curve, per second
    // A running curve goes on from the last picture and its time (as Compose Animatable does): from now it would stand still for one picture.
    const double from = glide == Glide::Follow && curve_ && animating_ && steppedAt_ >= animStart_ && nowS - steppedAt_ < 0.1 ? std::min(steppedAt_, nowS) : nowS;
    if (glide == Glide::Follow && curve_ && animating_ && animDuration_ > 0 && nowS < animStart_ + animDuration_)
        for (int i = 0; i < 5; ++i) { curveAt(animFrom_[i], animTo_[i], curveV0_[i], curveV1_[i], std::max(0.0, from - animStart_) / animDuration_, speed[i]); speed[i] /= animDuration_; }
    else if (glide == Glide::Follow && curve_ && nowS < animStart_ + animDuration_ + 0.5)   // the next position came a little late: go on as it arrived
        for (int i = 0; i < 5; ++i) speed[i] = curveV1_[i] / animDuration_;
    if (!same) { animFrom_[0] = state_.cx; animFrom_[1] = state_.cy; animFrom_[2] = state_.zoom; }
    animTo_[0] = animFrom_[0] + wrapHalf(cx - animFrom_[0]);   // clamp() wraps x back into 0..1 afterwards
    animTo_[1] = std::clamp(cy, 0.0, 1.0);
    animTo_[2] = zoom >= 0 ? std::clamp(zoom, minZoomHere(), kMaxZoom) : state_.zoom;
    if (!same) { animFrom_[3] = state_.bearing; animFrom_[4] = state_.pitch; }
    animTo_[3] = std::isnan(bearing) || state_.oblique ? state_.bearing : same ? animTo_[3] + wrapAngle(bearing - animTo_[3]) : state_.bearing + wrapAngle(bearing - state_.bearing);
    animTo_[4] = std::isnan(pitch) || state_.oblique ? state_.pitch : std::max(0.0, pitch);
    lowPitch_ = lowView ? std::max(animFrom_[4], animTo_[4]) : 0;
    settling_ = false;
    if (same) return;
    entering_ = glide == Glide::Enter;
    animStart_ = from; animDuration_ = std::max(0.0, durationS);
    animating_ = true;   // step() applies it (a zero duration lands on the next frame)
    curve_ = glide == Glide::Follow && animDuration_ > 0;
    if (!curve_) return;
    const double way = std::hypot(animTo_[0] - animFrom_[0], animTo_[1] - animFrom_[1]), v = std::hypot(speed[0], speed[1]) * animDuration_;
    const double hold = v > 0 ? std::min(1.0, 1.5 * way / v) : 0;   // a handle is a third of the speed and at most half the way
    for (int i = 0; i < 2; ++i) { curveV0_[i] = speed[i] * animDuration_ * hold; curveV1_[i] = animTo_[i] - animFrom_[i]; }
    for (int i = 2; i < 5; ++i) {   // zoom, heading and tilt come to rest at their goal, without going past it
        const double d = animTo_[i] - animFrom_[i], s = speed[i] * animDuration_;
        curveV0_[i] = d * s > 0 ? std::copysign(std::min(std::abs(s), 2 * std::abs(d)), d) : 0; curveV1_[i] = 0; }
}

CameraState Camera::snapshot() const {
    std::lock_guard<std::mutex> l(mutex_);
    CameraState s = state_;
    if (globeActive()) {
        const double a = globeScale_(s.cy), b = globeScale_(0.5);
        if (a > 0 && b > 0) s.zoomShift = std::log2(a / b);
    }
    return s;
}

int selectorLevel(double zoom) { return std::clamp(static_cast<int>(std::ceil(zoom - 0.99)), 1, 25); }

int styleZoom(double zoom) { return std::clamp(static_cast<int>(std::floor(zoom - 1.0)), 0, 23); }

std::vector<TileKey> dataTiles(const CameraState& c) {
    std::vector<TileKey> out;
    if (!(c.widthPx > 0) || !(c.heightPx > 0)) return out;
    const int z = std::max(0, selectorLevel(c.zoom) - 1);
    const double n = std::exp2(z), s = c.pixelsPerWorld();
    const double hx = c.widthPx / 2 / s, hy = c.groundHeight() / 2 / s;
    const double maxIndex = n - 1;
    const auto index = [&](double w) { return static_cast<std::uint32_t>(std::clamp(std::floor(w * n), 0.0, maxIndex)); };
    const std::uint32_t x0 = index(c.cx - hx), x1 = index(c.cx + hx), y0 = index(c.cy - hy), y1 = index(c.cy + hy);
    for (std::uint32_t y = y0; y <= y1; ++y)
        for (std::uint32_t x = x0; x <= x1; ++x) out.push_back({z, x, y});
    // Centre-first: fetch order (iOS requests what is under the user first; exact iOS order not read - labelled OURS).
    std::sort(out.begin(), out.end(), [&](const TileKey& a, const TileKey& b) {
        const auto d = [&](const TileKey& t) { const double dx = (t.x + 0.5) / n - c.cx, dy = (t.y + 0.5) / n - c.cy; return dx * dx + dy * dy; };
        return d(a) < d(b);
    });
    return out;
}

void tileScreenRect(const CameraState& c, const TileKey& t, float out[4]) {
    const double n = std::exp2(t.z), s = c.pixelsPerWorld();
    out[0] = static_cast<float>((t.x / n - c.cx) * s + c.widthPx / 2);
    out[1] = static_cast<float>((t.y / n - c.cy) * s + c.heightPx / 2);
    out[2] = static_cast<float>(((t.x + 1) / n - c.cx) * s + c.widthPx / 2);
    out[3] = static_cast<float>(((t.y + 1) / n - c.cy) * s + c.heightPx / 2);
}

void tileTransform(const CameraState& c, const TileKey& t, float out[4]) {
    // Tile-local (u, v), v up: screen x = left + u * size, screen y = bottom - v * size (pixels, y down);
    // clip = screen / extent * 2 - 1 (Vulkan clip y down).
    float r[4];
    tileScreenRect(c, t, r);
    const double size = static_cast<double>(r[2]) - r[0];
    out[0] = static_cast<float>(2.0 * size / c.widthPx);
    out[1] = static_cast<float>(-2.0 * size / c.heightPx);
    out[2] = static_cast<float>(2.0 * r[0] / c.widthPx - 1.0);
    out[3] = static_cast<float>(2.0 * r[3] / c.heightPx - 1.0);
}
}  // namespace iosmaps::core
