// See globe.hpp. No renderer state, shared mutable caches or platform dependencies.
#include "globe.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace iosmaps::core::globe {
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr double a = 6378137.0, e2 = 0.0066943799901413165;
constexpr double circumference = 40075017.0;
constexpr double maxLat = 85 * pi / 180;
constexpr double tileSize = 256;
using V = std::array<double, 3>;
V read3(const double* p) { return {p[0], p[1], p[2]}; }
V operator+(V x, V y) { return {x[0]+y[0], x[1]+y[1], x[2]+y[2]}; }
V operator-(V x, V y) { return {x[0]-y[0], x[1]-y[1], x[2]-y[2]}; }
V operator*(V x, double s) { return {x[0]*s, x[1]*s, x[2]*s}; }
double dot(V x, V y) { return x[0]*y[0] + x[1]*y[1] + x[2]*y[2]; }
V cross(V x, V y) {
    return {x[1]*y[2]-x[2]*y[1], x[2]*y[0]-x[0]*y[2], x[0]*y[1]-x[1]*y[0]};
}
V unit(V x) { return x * (1 / std::sqrt(dot(x, x))); }

double wrap(double x) { return x - std::floor(x); }
double longitude(double x) { return 2*pi*wrap(x) - pi; }
double latitude(double north) { return 2*std::atan(std::exp(2*pi*north - pi)) - pi/2; }
double mercator(double lat) { return std::log(std::tan(pi/4 + lat/2)) / (2*pi); }
double scale(double lat) {
    const double degree = 111132.92 - 559.82*std::cos(2*lat) + 1.175*std::cos(4*lat)
                          - 0.0023*std::cos(6*lat);
    return std::abs(mercator(lat+pi/360) - mercator(lat-pi/360)) / degree;
}

V ecef(double lat, double lon, double height = 0) {
    const double s = std::sin(lat), n = a / std::sqrt(1-e2*s*s);
    const double r = (n+height)*std::cos(lat);
    return {r*std::cos(lon), r*std::sin(lon), (n*(1-e2)+height)*s};
}
double latOf(V p) { // zero-height inverse
    return std::atan2(p[2], (1-e2)*std::hypot(p[0], p[1]));
}
double rowDot(const double* m, int i, V p) {
    return m[i]*p[0] + m[i+4]*p[1] + m[i+8]*p[2];
}
double tanHalfV() { return std::tan(pi/12); }
double zoomOffset(float width, float density) {
    return std::log2(double(width) / density / tileSize);
}

// OURS: pull back the six Vulkan clip inequalities into ECEF metres.
void extractPlanes(View& v) {
    const double* m = v.viewProj;
    for (int k = 0; k < 6; ++k) {
        double* p = v.planes[k];
        for (int i = 0; i < 16; i += 4)
            p[i/4] = (k == 4 ? 0.0 : m[i+3]) + (k%2 ? -1 : 1)*m[i+k/2];
        const double length = std::sqrt(dot(read3(p), read3(p)));
        for (int j = 0; j < 4; ++j) p[j] /= length;
    }
}

// 0x1b6664d68. Express the midpoint rotation as east, north and geodetic up.
// Geometry uses [0,0] metres. The selector's fallback range is [0,300].
struct Frame {
    double n, west, south;
    V origin, axes[3], lo{}, hi{};

    V local(V p) const {
        const V d = p-origin;
        return {dot(d, axes[0]), dot(d, axes[1]), dot(d, axes[2])};
    }
    V world(V q) const { return origin + axes[0]*q[0] + axes[1]*q[1] + axes[2]*q[2]; }

    Frame(const TileKey& tile, double top, double bottom = 0) {
        n = std::ldexp(1.0, tile.z);
        west = tile.x/n;
        south = (n-1-tile.y)/n;
        const double lon = longitude(west+0.5/n), lat = latitude(south+0.5/n);
        origin = ecef(lat, lon);
        axes[0] = {-std::sin(lon), std::cos(lon), 0};
        axes[2] = {std::cos(lat)*std::cos(lon), std::cos(lat)*std::sin(lon), std::sin(lat)};
        axes[1] = cross(axes[2], axes[0]);
        for (int j = 0; j < 3; ++j) {
            const double phi = latitude(south+0.5*j/n);
            for (int i = 0; i < 3; ++i) {
                const double lambda = longitude(west+0.5*i/n);
                for (double h : {bottom, top}) {
                    const V p = local(ecef(phi, lambda, h));
                    for (int k = 0; k < 3; ++k) {
                        lo[k] = std::min(lo[k], p[k]);
                        hi[k] = std::max(hi[k], p[k]);
                    }
                    if (top == bottom) break; // duplicate sample
                }
            }
        }
    }

    bool admitted(const View& view, int level) const {
        // 0x1b66082d0. A box straddling the limb can have a rear-facing centre.
        const V half = (hi-lo)*0.5;
        if (level <= 4 && dot(unit(read3(view.eye)), unit(world(lo+half))) <=
                          (lo[2]-hi[2])/half[0]) return false;
        // 0x1b66096f0. Test the positive support corner against each local plane.
        for (const auto& plane : view.planes) {
            const V normal = read3(plane);
            float support = float(dot(normal, origin) + plane[3]);
            for (int i = 0; i < 3; ++i) {
                const float c = float(dot(normal, axes[i]));
                support += c * float(c < 0 ? lo[i] : hi[i]);
            }
            if (support < 0) return false;
        }
        return true;
    }
};

// 0x1b6c4b98c. Eight normalized latitude samples, column-normalized least
// squares and a Cholesky solve. The design matrix uses double i/7 whereas
// the latitude sampler and its normalized result pass through float.
void fitLatitude(const Frame& f, float out[4]) {
    const double low = latitude(f.south), high = latitude(f.south+1/f.n);
    double gram[4][4]{}, rhs[4]{}, norm[4]{};
    for (int i = 0; i < 8; ++i) {
        const double t = i/7.0, powers[] = {1, t, t*t, t*t*t};
        const double phi = std::clamp(latitude(f.south+double(float(i)/7)/f.n), low, high);
        const float y = high == low ? 0.f : float((phi-low)/(high-low));
        for (int j = 0; j < 4; ++j) {
            rhs[j] += powers[j]*y;
            for (int k = 0; k <= j; ++k) gram[j][k] += powers[j]*powers[k];
        }
    }
    for (int j = 0; j < 4; ++j) norm[j] = std::sqrt(gram[j][j]);
    for (int i = 0; i < 4; ++i) {
        rhs[i] /= norm[i];
        for (int j = 0; j <= i; ++j) {
            double q = gram[i][j]/(norm[i]*norm[j]);
            for (int k = 0; k < j; ++k) q -= gram[i][k]*gram[j][k];
            gram[i][j] = i == j ? std::sqrt(std::max(q, 1e-9)) : q/gram[j][j];
        }
        for (int j = 0; j < i; ++j) rhs[i] -= gram[i][j]*rhs[j];
        rhs[i] /= gram[i][i];
    }
    for (int i = 3; i >= 0; --i) {
        for (int j = i+1; j < 4; ++j) rhs[i] -= gram[j][i]*rhs[j];
        rhs[i] /= gram[i][i];
    }
    out[0] = 0;
    out[1] = float(rhs[1]/norm[1]);
    out[2] = float(rhs[2]/norm[2]);
    out[3] = 1.f-out[1]-out[2];
}

// 0x1b665d890. Invert the Bernstein rows at 1/3 and 2/3 with endpoints
// fixed. OURS: separable inversion gives the same tensor-product solve as
// the edge then interior system, with double arithmetic before packing.
void solveThirds(V p0, V& p1, V& p2, V p3) {
    const V r = p1*27 - p0*8 - p3, s = p2*27 - p0 - p3*8;
    p1 = (r*2-s)*(1.0/18);
    p2 = (s*2-r)*(1.0/18);
}

void patch(const Frame& f, TileRecord& record) {
    const V extent = f.hi-f.lo;
    const double low = latitude(f.south), high = latitude(f.south+1/f.n);
    V samples[4][4];
    for (int j = 0; j < 4; ++j) {
        double phi = j == 0 ? low : high;
        if (j == 1 || j == 2) {
            const float third = float(low) + (float(high)-float(low))*(float(j)/3);
            const float fraction = float((0.5-f.south+mercator(third))*f.n);
            phi = latitude(f.south+fraction/f.n);
        }
        for (int i = 0; i < 4; ++i) {
            const V q = f.local(ecef(phi, longitude(f.west+i/(3*f.n)))) - f.lo;
            for (int k = 0; k < 3; ++k) samples[i][j][k] = q[k]/extent[k];
        }
        solveThirds(samples[0][j], samples[1][j], samples[2][j], samples[3][j]);
    }
    for (int i = 0; i < 4; ++i) {
        auto& row = samples[i];
        solveThirds(row[0], row[1], row[2], row[3]);
        for (int j = 0; j < 4; ++j) {
            float* dst = record.controls[4*i+j];
            for (int k = 0; k < 3; ++k) dst[k] = float(row[j][k]);
            dst[3] = 1;
        }
    }
}
} // namespace

void ecefFromLatLon(double lat, double lon, double h, double out[3]) {
    const V p = ecef(lat, lon, h);
    std::copy(p.begin(), p.end(), out);
}

double minOurZoom(float widthPx, float density) {
    // Standard map configuration, VectorKit 24B156 (GLOBE_SPEC 20:45).
    constexpr double worldTileSize = 512; // World styles 1/20, 0x1b69b388c
    constexpr double layerMinimum = 1;    // TileSelectionLogic, 0x1b6753a54
    if (!(widthPx > 0 && density > 0)) return 1;
    const double widthPt = double(widthPx)/density;
    const double z = std::clamp(layerMinimum + std::log2(worldTileSize/widthPt), 1.0, 25.0);
    return z + zoomOffset(widthPx, density);
}

double groundScale(double cy) {
    return scale(std::clamp(latitude(1-std::clamp(cy, 0.0, 1.0)), -maxLat, maxLat));
}

double zoomForDistance(double latDeg, double distanceM, float widthPx, float heightPx, float density) {
    const double tx = tanHalfV()*widthPx/heightPx, s = scale(std::clamp(latDeg*pi/180, -maxLat, maxLat));
    return zoomOffset(widthPx, density) - std::log2(distanceM*2*tx*s);
}

double globeMaxOurZoom(float widthPx, float density) {
    if (!(widthPx > 0 && density > 0)) return 0;
    return 13 + zoomOffset(widthPx, density);
}

bool splined(const View& v) {
    // 0x1b6533610. OURS: S1 has no additional frame +0x27c zoom bias.
    return v.distanceM > 0 && std::max(1.0, v.centreZoomIos) <= 13;
}

View makeView(double cx, double cy, double ourZoom, float widthPx, float heightPx, float density, double bearing, double pitch) {
    View v{};
    if (!(widthPx > 0 && heightPx > 0 && density > 0) ||
        !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(ourZoom)) return v;
    v.widthPx = widthPx;
    v.heightPx = heightPx;
    v.density = density;
    const double lat = latitude(1-std::clamp(cy, 0.0, 1.0)), lon = longitude(cx);
    // 0x1b65a3898 and 0x1b65ebc64. Landscape stores the wider horizontal FOV.
    const double ty = tanHalfV(), tx = ty*widthPx/heightPx;
    const double s = scale(std::clamp(lat, -maxLat, maxLat));
    v.centreZoomIos = std::clamp(ourZoom-zoomOffset(widthPx, density), 1.0, 25.0);
    // Distance from the unfloored zoom: a globe pan toward a pole lowers the zoom below iOS 1 to keep this distance
    // (Camera globe pan, groundScale above); the floor at 1 would make the globe grow again there.
    v.distanceM = std::exp2(-std::min(ourZoom-zoomOffset(widthPx, density), 25.0))/(2*tx*s);
    const V target = ecef(lat, lon), up = unit(target);

    // 0x1b65eb924. Camera up is radial, distinct from geodetic up in the tile frame. Orthogonalize the longitude chord.
    const V north = unit(cross(up, ecef(lat, lon+1e-5)-target));
    const V east = unit(cross(north, up));
    // Heading then tilt about the focus point (items 11/12): forward = ground direction of the screen top; back = camera
    // +z (towards the eye); screen up = forward tipped up by the pitch. bearing = pitch = 0 gives east / north / up.
    const double cb = std::cos(bearing), sb = std::sin(bearing), cp = std::cos(pitch), sp = std::sin(pitch);
    const V forward = north*cb + east*sb, right = east*cb - north*sb;
    const V back = up*cp - forward*sp, screenUp = forward*cp + up*sp;
    const V eye = target + back*v.distanceM;
    std::copy(target.begin(), target.end(), v.target);
    std::copy(eye.begin(), eye.end(), v.eye);
    const double raw = scale(lat);
    const double q = v.distanceM*raw;
    const double nearM = std::max(5/circumference, double(0.15f)*q)/raw;
    // OURS: a tilted camera sees ground further away than iOS's zero-pitch far plane (2.3 x distance); the far plane grows
    // with sin(pitch) to 4.9 x distance at 75 deg (iOS's pitched far plane is not traced). It bounds tile selection only
    // (map_globe.vert replaces z with the horizon test).
    const double farM = std::max(600/circumference, double(2.3f)*q*(1 + 1.13*sp))/raw;
    const double depth = farM/(farM-nearM);
    const V rows[] = {right*(1/tx), screenUp*(-1/ty), back*(-depth), back*(-1)};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) v.viewProj[4*j+i] = rows[i][j];
        v.viewProj[12+i] = -dot(rows[i], eye);
    }
    v.viewProj[14] -= nearM*depth;
    // The same matrix split as proj * view (S2 sky): view rows right, screen up, back (camera looks along -back).
    const V basis[] = {right, screenUp, back};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) v.view[4*j+i] = basis[i][j];
        v.view[12+i] = -dot(basis[i], eye);
    }
    v.view[15] = 1;
    v.proj[0] = 1/tx; v.proj[5] = -1/ty; v.proj[10] = -depth; v.proj[14] = -nearM*depth; v.proj[11] = -1;
    extractPlanes(v);
    return v;
}

namespace {
void mul4(const double* x, const double* y, double* out) {   // out = x * y, column-major
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) {
        double s = 0;
        for (int k = 0; k < 4; ++k) s += x[4*k+r] * y[4*c+k];
        out[4*c+r] = s;
    }
}
} // namespace

Sky sky(const View& v) {
    Sky s{};
    if (!(v.distanceM > 0)) return s;
    constexpr double b = 6356752.314245179, A = 150000, B = 0.5;   // daVinciAtmosphereMaxHeight / ColorMidpoint defaults
    const V eye = read3(v.eye);
    const double h = std::max(100.0, std::sqrt(dot(eye, eye)) - b);
    if (h < A) return s;   // inside: sky band needs a visible horizon (pitch); stars only below zoom 4 (see globe.hpp)
    const double k = std::clamp((h - A) / A, 0.0, 1.0);
    s.horizonDistance = float(std::sqrt((h + 2*b) * h) / b);
    const double r0 = h + b + s.horizonDistance * tanHalfV() * 1.1 * b;   // cam +0x1c8 = vertical FOV (tanHalfV = tan 15 deg)
    s.outerRadius = float(r0 + (double(float(A + b)) - r0) * k);
    s.colorMidPoint = float(1 - k * B);
    s.starFade = float(k);
    s.atmosphere = s.stars = true;
    // earthCoronaModelview: rotation taking camera forward f onto a = camera -> Earth centre, axis expressed in view space.
    const V f = unit(V{-v.view[2], -v.view[6], -v.view[10]});   // world direction of view -z
    const V toCentre = unit(eye * -1.0);
    double rot[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const double c = dot(toCentre, f);
    if (c < 0.9999999) {
        const V w = cross(f, toCentre);
        V axis = {v.view[0]*w[0] + v.view[4]*w[1] + v.view[8]*w[2], v.view[1]*w[0] + v.view[5]*w[1] + v.view[9]*w[2],
                  v.view[2]*w[0] + v.view[6]*w[1] + v.view[10]*w[2]};
        axis = unit(axis);
        const double th = std::acos(std::clamp(c, -1.0, 1.0)), sn = std::sin(th/2);
        const double X = axis[0]*sn, Y = axis[1]*sn, Z = axis[2]*sn, W = std::cos(th/2);
        const double m[9] = {1-2*Y*Y-2*Z*Z, 2*X*Y+2*Z*W, 2*X*Z-2*Y*W,  2*X*Y-2*Z*W, 1-2*X*X-2*Z*Z, 2*Y*Z+2*X*W,
                             2*X*Z+2*Y*W, 2*Y*Z-2*X*W, 1-2*X*X-2*Y*Y};
        for (int col = 0; col < 3; ++col) for (int row = 0; row < 3; ++row) rot[4*col+row] = m[3*col+row];
    }
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {   // transpose(rot) * view, both rotations
        double sum = 0;
        for (int k = 0; k < 3; ++k) sum += rot[4*i+k] * v.view[4*j+k];
        s.ringFromWorld[3*i+j] = float(sum);
    }
    rot[12] = v.view[12]; rot[13] = v.view[13]; rot[14] = v.view[14];   // Translate(V.col3): Earth centre in view space
    double out[16];
    mul4(v.proj, rot, out);
    for (int i = 0; i < 16; ++i) s.atmosphereMvp[i] = float(out[i]);
    double rotOnly[16] = {v.view[0], v.view[1], v.view[2], 0, v.view[4], v.view[5], v.view[6], 0,
                          v.view[8], v.view[9], v.view[10], 0, 0, 0, 0, 1};
    mul4(v.proj, rotOnly, out);
    for (int i = 0; i < 16; ++i) s.starsMvp[i] = float(out[i]);
    return s;
}

std::vector<float> starVertices(const unsigned char* data, std::size_t size) {
    std::vector<float> out;
    const std::size_t n = size / 12;
    if (!data || n < 2 || size % 12) return out;
    const auto at = [&](std::size_t i, int f) { float x; std::memcpy(&x, data + 12*i + 4*f, 4); return x; };
    const float magFirst = at(0, 2), magLast = at(n - 1, 2);
    if (!(magLast != magFirst)) return out;
    out.reserve(4 * n);
    for (std::size_t i = 0; i < n; ++i) {
        const float a0 = at(i, 0), b0 = at(i, 1), m = at(i, 2);
        out.insert(out.end(), {1e7f * std::cos(b0) * std::cos(a0), 1e7f * std::cos(b0) * std::sin(a0), 1e7f * std::sin(b0),
                               (magLast - m) * 2.f / (magLast - magFirst)});
    }
    return out;
}

// Haze over the satellite photos (iOS FlyoverRenderLayer::layout 0x1b71c3314): how far a place is beyond the camera's own height, as a share of the way to the
// horizon (half of it near the ground, all of it from 8 km up). perMetre = the record's units in one metre, axes = its axes in Earth's.
static void haze(const View& v, double perMetre, const V axes[3], bool squared, TileRecord& r) {
    const V eye = read3(v.eye); const double p = std::hypot(eye[0], eye[1]);
    if (!(p > 0)) return;
    constexpr double b = a*0.9966471893352525;
    const double t = std::atan2(eye[2]*a, p*b), lat = std::atan2(eye[2]+42841.31151331357*std::pow(std::sin(t),3), p-42697.67270717997*std::pow(std::cos(t),3));
    const double height = p*std::cos(lat)+eye[2]*std::sin(lat)-a*std::sqrt(1-e2*std::sin(lat)*std::sin(lat)), up = std::max(height, 1.0);
    const double horizon = std::sqrt(up*up+up*12742017.5428)-height, near = std::min(up, 8000.0)/8000, reach = horizon*(0.5+0.5*near*near*(3-2*near));
    for (int k = 0; k < 3; ++k) r.controls[k][3] = float(dot(eye, axes[k])/reach);
    r.controls[3][3] = float(height/reach);
    r.boundsScale[3] = float(1/(reach*perMetre));
    r.scaleCoeffs[2] = squared ? 1.f : 0.f;
}

static std::atomic<bool> exactPieces{true};
bool setExactPieces(bool on) { return exactPieces.exchange(on); }

TileRecord tileRecord(const TileKey& tile, const View& v) {
    TileRecord r{};
    // 0x1b6600e80 and 0x1b67dbc14, ground at zero height, default D off.
    const Frame f(tile, 0);
    const V extent = f.hi-f.lo, base = f.world(f.lo), centre = f.local({0,0,0})-f.lo;
    const float s = float(f.n/circumference);
    for (int col = 0; col < 3; ++col) {
        r.earthCentreLocal[col] = float(centre[col]/extent[col]);
        r.boundsScale[col] = float(extent[col]*s);
        for (int row = 0; row < 4; ++row)
            r.mvp[4*col+row] = float(rowDot(v.viewProj, row, f.axes[col])*extent[col]);
    }
    r.earthCentreLocal[3] = 1;
    for (int i = 0; i < 4; ++i) r.mvp[12+i] = float(rowDot(v.viewProj, i, base)+v.viewProj[12+i]);
    fitLatitude(f, r.latCoeffs);
    const bool exact = tile.z <= kExactLevels && exactPieces.load(std::memory_order_relaxed);
    if (!exact) patch(f, r);
    haze(v, s, f.axes, tile.z <= 7, r);   // iOS: squares up to level 7 have a city light photo and use the FlyoverNight shader, where the haze counts twice
    if (!exact) return r;
    // The big pieces: earthAxes / onGlobe in the shaders instead of Apple's patch.
    r.scaleCoeffs[0] = float(f.west-0.5); r.scaleCoeffs[1] = float(f.south-0.5); r.scaleCoeffs[3] = float(1/f.n);
    for (int axis = 0; axis < 3; ++axis)
        for (int k = 0; k < 3; ++k) r.controls[axis][k] = float(f.axes[k][axis]*a/extent[k]);
    return r;
}

TileRecord boxRecord(const double centre[3], const double half[3], const View& v) {
    TileRecord r{};
    for (int col = 0; col < 3; ++col) {
        V axis{0, 0, 0}; axis[std::size_t(col)] = 1;
        for (int row = 0; row < 4; ++row) r.mvp[4*col+row] = float(rowDot(v.viewProj, row, axis)*half[col]);
        // ground_ecef.vert lighting: (pos - earthCentreLocal) * boundsScale = ECEF position (Earth centre at -c/h in the box).
        r.earthCentreLocal[col] = float(-centre[col]/half[col]);
        r.boundsScale[col] = float(half[col]);
    }
    r.earthCentreLocal[3] = 1;
    for (int row = 0; row < 4; ++row) r.mvp[12+row] = float(rowDot(v.viewProj, row, read3(centre))+v.viewProj[12+row]);
    const V earth[3] = {{1,0,0}, {0,1,0}, {0,0,1}};
    haze(v, 1, earth, v.centreZoomIos < 7.5, r);
    return r;
}

void dayLight(double cx, double cy, double out[3]) {
    const double sx = (std::floor(wrap(cx)*2048)+0.5)/2048, sy = (std::floor(std::clamp(cy, 0.0, 1.0)*2048)+0.5)/2048;
    const double lat = std::clamp(latitude(1-sy), -maxLat, maxLat), lon = longitude(sx);
    const V east = {-std::sin(lon), std::cos(lon), 0};
    const V north = {-std::sin(lat)*std::cos(lon), -std::sin(lat)*std::sin(lon), std::cos(lat)};
    const V up = {std::cos(lat)*std::cos(lon), std::cos(lat)*std::sin(lon), std::sin(lat)};
    const V l = east*-0.36599815 + north*-0.21130913 + up*0.90630779;
    std::copy(l.begin(), l.end(), out);
}

RingLight ringLight(const Sky& s, double cx, double cy, double iosZoom, double night, const double* sun) {
    const auto linear = [](double byte) { return std::pow((byte/255+0.055)/1.055, 2.4); };
    // scene style Lighting-Base with GroundMode 1 (also in satellite): key 16 light 219, key 15 ambient 204 below zoom 3, 187 from there.
    const double direct = linear(219), ambient = linear(std::max(1.0, iosZoom) < 3 ? 204 : 187), k = s.starFade;
    double fixed[3]; dayLight(cx, cy, fixed);
    const V l = read3(sun ? sun : fixed);
    const double lat = latitude(1-std::clamp(cy, 0.0, 1.0)), lon = longitude(cx);
    const V up = {std::cos(lat)*std::cos(lon), std::cos(lat)*std::sin(lon), std::sin(lat)};
    // The light goes out while the sun is 0.2 to 0.1 radians above the horizon of the map centre; the fixed light stands at 65 degrees.
    const double strength = 10*std::clamp(std::asin(std::clamp(dot(up, l), -1.0, 1.0))-0.1, 0.0, 0.1);
    const auto inRing = [&](int row) { return float(s.ringFromWorld[3*row]*l[0]+s.ringFromWorld[3*row+1]*l[1]+s.ringFromWorld[3*row+2]*l[2]); };
    return {inRing(0), inRing(1), float(1-k+k*ambient*(1-night)), float(k*direct*strength)};
}

void lightInTile(const TileKey& tile, const double lightEcef[3], float out[3]) {
    const Frame f(tile, 0);
    for (int k = 0; k < 3; ++k) out[k] = float(dot(read3(lightEcef), f.axes[k]));
}

void upClip(const TileKey& tile, const View& v, double out[4]) {
    const Frame f(tile, 0);
    for (int row = 0; row < 4; ++row) out[row] = rowDot(v.viewProj, row, f.axes[2]);
}

std::vector<TileKey> selectTiles(const View& v, int maxLevel, double ground,
                                 const std::function<void(const TileKey&, double&, double&)>& bounds) {
    std::vector<TileKey> tiles;
    if (!(v.distanceM > 0 && v.heightPx > 0 && v.density > 0)) return tiles;
    const V target = read3(v.target);
    const double lat = latOf(target);
    // 0x1b660665c. Ordinary pass, bias zero, argument 1, latitude bias enabled.
    const double k = 2*tileSize*tanHalfV()*v.density/(v.heightPx*std::cos(lat));
    const double d = v.distanceM/circumference;
    const int z = std::max(2, int(std::clamp(-0.5*std::log2(d*d*k*k), 0.0,
                                             double(std::clamp(maxLevel, 0, 25)))));
    const auto n = std::uint32_t(1) << z;
    const double x = wrap(0.5+std::atan2(target[1], target[0])/(2*pi));
    const double y = 0.5-mercator(std::clamp(lat, -maxLat, maxLat));
    std::vector<TileKey> queue;
    std::unordered_set<std::uint64_t> seen;
    auto enqueue = [&](std::uint32_t col, std::uint32_t row) {
        col &= n-1;
        row &= n-1;
        if (seen.insert(std::uint64_t(row)*n+col).second) queue.push_back({z, col, row});
    };
    enqueue(std::uint32_t(x*n), std::uint32_t(y*n));
    for (std::size_t next = 0; next < queue.size(); ++next) {
        const TileKey tile = queue[next];
        // iOS GlobeTileSelector 0x1b660665c: from the ground under the middle of the screen to 300 m above it. OURS: from sea level when that is
        // lower, because iOS then takes the known heights of the tile itself (elevationBoundsForTile 0x1b6b83af0), which are not known here.
        double low = 0, high = 0;
        if (bounds) bounds(tile, low, high);
        if (!Frame(tile, std::max({ground, high, 0.0}) + 300, std::min({ground, low, 0.0})).admitted(v, z)) continue;
        tiles.push_back(tile);
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (dx || dy) enqueue(tile.x+dx, tile.y+dy);
    }
    return tiles;
}

double iosZoom(double ourZoom, float widthPx, float density) {
    return widthPx > 0 && density > 0 ? ourZoom - zoomOffset(widthPx, density) : ourZoom;
}

double maxPitch(double iosZoomValue) {
    const int z = int(std::floor(iosZoomValue));
    const double deg = z < 3 ? 0 : z <= 14 ? 35 : z == 15 ? 60 : z <= 17 ? 70 : 75;
    return deg * pi / 180;
}

// Same ray as groundRay, parameterized in equatorial radii. Keep the small eye clearance
// in double until after subtraction. Zero lift matches the surface used by projectLineDegrees.
GroundDepth groundDepth(const View& v, float liftPx) {
    GroundDepth g{};
    if (!(v.distanceM > 0 && v.heightPx > 0 && v.proj[0] > 0 && v.proj[5] < 0)) return g;
    const double lift = std::isfinite(liftPx) ? -2 * v.distanceM * liftPx / (v.heightPx * v.proj[5]) : 0;
    const double radius = a + lift, polar = a*std::sqrt(1-e2) + lift;
    if (!(radius > 0 && polar > 0)) return g;
    const V eye{v.eye[0]/radius, v.eye[1]/radius, v.eye[2]/polar};
    g.eye[3] = float(dot(eye, eye) - 1);
    for (int k = 0; k < 3; ++k) {
        const double scale = k == 2 ? radius/polar : 1;
        g.eye[k] = float(eye[k]);
        g.dx[k] = float(scale*v.view[4*k]/v.proj[0]);
        g.dy[k] = float(scale*v.view[4*k+1]/v.proj[5]);
        g.forward[k] = float(-scale*v.view[4*k+2]);
    }
    g.dx[3] = float(-v.proj[10]);
    g.dy[3] = float(v.proj[14]/radius);
    return g;
}

bool groundRay(const View& v, float px, float py, double ecefOut[3], double metres) {
    if (!(v.distanceM > 0 && v.widthPx > 0 && v.heightPx > 0)) return false;
    const double ty = tanHalfV(), tx = ty*v.widthPx/v.heightPx;
    const double nx = 2.0*px/v.widthPx - 1, ny = 2.0*py/v.heightPx - 1;
    // Camera-space direction (x right, y up, z back) -> world through the view rows (right, screen up, back).
    const double d[3] = {nx*tx, -ny*ty, -1};
    V dir{};
    for (int k = 0; k < 3; ++k) dir[k] = v.view[4*k]*d[0] + v.view[4*k+1]*d[1] + v.view[4*k+2]*d[2];
    const double wide = a+metres, b = a*std::sqrt(1-e2)+metres;
    const V o = {v.eye[0]/wide, v.eye[1]/wide, v.eye[2]/b}, r = {dir[0]/wide, dir[1]/wide, dir[2]/b};
    const double A = dot(r, r), B = 2*dot(o, r), C = dot(o, o) - 1, disc = B*B - 4*A*C;
    if (!(A > 0) || disc < 0) return false;
    const double t = (-B - std::sqrt(disc)) / (2*A);
    if (!(t > 0)) return false;
    const V p = read3(v.eye) + dir*t;
    std::copy(p.begin(), p.end(), ecefOut);
    return true;
}

bool groundPoint(const View& v, float px, float py, double& worldX, double& worldY, double metres) {
    double p[3];
    if (!groundRay(v, px, py, p, metres)) return false;
    const double lat = std::clamp(latOf(read3(p)), -maxLat, maxLat), lon = std::atan2(p[1], p[0]);
    worldX = wrap(0.5 + lon/(2*pi));
    worldY = 0.5 - mercator(lat);
    return true;
}

void project(const View& v, double lat, double lon, double h, float& px, float& py, bool& visible) {
    px = py = 0;
    visible = false;
    const V p = ecef(lat, lon, h);
    const double w = rowDot(v.viewProj, 3, p)+v.viewProj[15];
    if (!(w > 0)) return;
    px = float((1+(rowDot(v.viewProj, 0, p)+v.viewProj[12])/w)*v.widthPx/2);
    py = float((1+(rowDot(v.viewProj, 1, p)+v.viewProj[13])/w)*v.heightPx/2);
    for (const auto& plane : v.planes)
        if (dot(read3(plane), p)+plane[3] < 0) return;
    // OURS: closest point of the eye-to-anchor segment in unit-sphere space.
    // Elevated anchors can remain visible past the ground tangent.
    // Below the ellipsoid (a valley of the satellite mountains, sat_heights.hpp) the Earth that hides it is smaller by that much, or it would always be hidden.
    const double wide = a + std::min(h, 0.0), polar = a*std::sqrt(1-e2) + std::min(h, 0.0);
    const auto scaled = [&](V x) { return V{x[0]/wide, x[1]/wide, x[2]/polar}; };
    const V origin = scaled(read3(v.eye)), anchor = scaled(p), ray = anchor-origin;
    const V nearest = origin + ray*std::clamp(-dot(origin, ray)/dot(ray, ray), 0.0, 1.0);
    visible = dot(nearest, nearest) >= std::min(1.0, dot(anchor, anchor))-1e-12;
}

// Used by drawing and taps. globe_check exercises the tilted crossing and offscreen turn.
std::vector<float> projectLineDegrees(const View& v, const double* latLon, std::size_t count, float margin) {
    return projectLineDegrees(v, latLon, nullptr, count, margin, nullptr);
}

void project(const View& v, double lat, double lon, double h, float& px, float& py, bool& visible, float& depth) {
    project(v, lat, lon, h, px, py, visible);
    const V p = ecef(lat, lon, h);
    const double w = rowDot(v.viewProj, 3, p)+v.viewProj[15];
    depth = w > 0 ? float((rowDot(v.viewProj, 2, p)+v.viewProj[14])/w) : -1.f;
}

std::vector<float> projectLineDegrees(const View& v, const double* latLon, const float* heightM, std::size_t count, float margin,
                                      std::vector<float>* depth, const float* value, std::vector<float>* values) {
    std::vector<float> xy;
    if (depth) depth->clear();
    if (values) values->clear();
    if (count < 2 || !(v.widthPx > 0 && v.heightPx > 0)) return xy;
    xy.reserve(2 * count);
    if (depth) depth->reserve(count);
    // Clip the centreline before perspective division. Leave room for the stroke at each edge.
    const double sx = 1 + 2 * margin / v.widthPx, sy = 1 + 2 * margin / v.heightPx;
    const V horizon{v.eye[0]/(a*a), v.eye[1]/(a*a), v.eye[2]/(a*a*(1-e2))};
    struct Point { double x, y, w; std::array<double, 7> distances; double z; };
    const auto point = [&](std::size_t i) {
        const double h = heightM && std::isfinite(heightM[i]) ? double(heightM[i]) : 0.0;
        const V p = ecef(latLon[2*i]*pi/180, latLon[2*i+1]*pi/180, h);
        const auto row = [&](int j) { return rowDot(v.viewProj, j, p) + v.viewProj[12+j]; };
        const double x = row(0), y = row(1), z = row(2), w = row(3);
        // Horizon test stays on the ground under the point: a raised point is hidden exactly when its ground point is.
        const V g = h != 0 ? ecef(latLon[2*i]*pi/180, latLon[2*i+1]*pi/180) : p;
        return Point{x, y, w, {sx*w+x, sx*w-x, sy*w+y, sy*w-y, z, w-z, dot(horizon, g)-1}, z};
    };
    Point from = point(0);
    bool connected = false;
    for (std::size_t i = 1; i < count; ++i) {
        const Point to = point(i);
        double lo = 0, hi = 1;
        for (std::size_t j = 0; j < from.distances.size(); ++j) {
            const double u = from.distances[j], b = to.distances[j];
            if (!std::isfinite(u) || !std::isfinite(b) || (u < 0 && b < 0)) { hi = -1; break; }
            if (u < 0) lo = std::max(lo, u/(u-b));
            if (b < 0) hi = std::min(hi, u/(u-b));
        }
        const auto mix = [](double x, double y, double t) { return (1-t)*x + t*y; };
        const auto w = [&](double t) { return mix(from.w, to.w, t); };
        const auto append = [&](double t) {
            xy.push_back(float((1 + mix(from.x, to.x, t)/w(t))*v.widthPx/2));
            xy.push_back(float((1 + mix(from.y, to.y, t)/w(t))*v.heightPx/2));
            if (depth) depth->push_back(float(mix(from.z, to.z, t)/w(t)));
            if (values) values->push_back(float(mix(value[i-1], value[i], t)));
        };
        if (lo <= hi && w(lo) > 0 && w(hi) > 0) {
            if (!connected || lo > 0) {
                if (!xy.empty()) { xy.insert(xy.end(), {NAN, NAN}); if (depth) depth->push_back(NAN); if (values) values->push_back(NAN); }
                append(lo);
            }
            append(hi);
            connected = hi == 1;
        } else connected = false;
        from = to;
    }
    return xy;
}

namespace {
// How far down one metre along the view axis goes for the ray of screen row py (1 = straight down, 0 = at the horizon).
double rowDown(const View& v, float py) {
    const V up = unit(read3(v.eye));
    const double cosT = v.view[2]*up[0] + v.view[6]*up[1] + v.view[10]*up[2];
    return cosT + (2.0*py/v.heightPx - 1)*(-1/v.proj[5])*std::sqrt(std::max(0.0, 1 - cosT*cosT));
}
}  // namespace

float liftDepth(const View& v, float py, float depth, double metres, double halfPx) {
    if (!(depth >= 0) || !(v.proj[14] < 0) || !(v.heightPx > 0)) return depth;
    const double inv = (double(depth) + v.proj[10])/v.proj[14];   // depth = -proj10 + proj14/w
    if (!(inv > 0)) return depth;
    const double w = 1/inv, down = std::max(rowDown(v, py), 0.2), metresPerPx = -2*w/(v.heightPx*v.proj[5]);
    const double toward = (metres + 0.12*halfPx*metresPerPx/down)/down + 0.001*w;
    return std::max(0.f, float(-v.proj[10] + v.proj[14]/(w - std::min(toward, 0.5*w))));
}

float groundDepthSlope(const View& v, float py, float depth) {
    if (!(depth >= 0) || !(v.proj[14] < 0) || !(v.heightPx > 0)) return 0;
    const double inv = (double(depth) + v.proj[10])/v.proj[14], down = rowDown(v, py);
    if (!(inv > 0 && down > 0.02)) return 0;
    const double perPx = (rowDown(v, py + 1) - rowDown(v, py))/down;   // rowDown is linear in py, and 1/w follows it on level ground
    return float(v.proj[14]*inv*perPx);
}
} // namespace iosmaps::core::globe
