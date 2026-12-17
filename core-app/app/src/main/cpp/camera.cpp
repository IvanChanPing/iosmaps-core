// camera.cpp — see camera.hpp.
#include "camera.hpp"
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

bool Camera::globeActive() const { return globeScale_ && !state_.oblique && state_.zoom <= globeMaxZoom_; }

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
    state_.oblique=enabled;previous_.clear();return true;
}

bool Camera::touch(int action, int count, const int* ids, const float* xs, const float* ys) {
    std::lock_guard<std::mutex> l(mutex_);
    if (action == kDown || action == kPointerDown) flingActive_ = false;   // a new touch catches the sliding map
    std::vector<Pointer> now;
    for (int i = 0; i < count; ++i) now.push_back({ids[i], xs[i], (ys[i]-state_.heightPx/2)/state_.groundCos()+state_.heightPx/2});
    std::sort(now.begin(), now.end(), [](const Pointer& a, const Pointer& b) { return a.id < b.id; });
    bool sameSet = now.size() == previous_.size() && !now.empty();
    for (std::size_t i = 0; sameSet && i < now.size(); ++i) sameSet = now[i].id == previous_[i].id;
    bool moved = false;
    if (action == kMove && sameSet && state_.widthPx > 0) {
        const double s0 = state_.pixelsPerWorld();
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
    (void)kDown; (void)kPointerDown; (void)kPointerUp;
    return moved;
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
    if (!flingActive_ || !(state_.widthPx > 0)) return false;
    const double dt = std::clamp(nowS - flingLast_, 0.0, 0.1);   // OURS: a stalled frame never jumps further than 100 ms
    flingLast_ = nowS;
    // Distance this tick = v (d^(1000 dt) - 1) / ln d with v in points per ms (integral of v d^t over dt*1000 ms).
    const double lnd = std::log(kDecelerationRate), f = std::pow(kDecelerationRate, 1000.0 * dt), k = (f - 1.0) / lnd;
    // Same direction as a finger pan (touch()): content follows the velocity; screen y is ground y / groundCos.
    const double s0 = state_.pixelsPerWorld();
    moveCentre(state_.cx - flingVx_ * k * state_.density / s0,
               state_.cy - flingVy_ * k * state_.density / state_.groundCos() / s0);
    clamp();
    flingVx_ *= f; flingVy_ *= f;
    if (std::hypot(flingVx_, flingVy_) / -lnd < kFlingThresholdPt) flingActive_ = false;   // distance still to go < 0.1 pt
    return true;
}

bool Camera::flinging() const { std::lock_guard<std::mutex> l(mutex_); return flingActive_; }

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
