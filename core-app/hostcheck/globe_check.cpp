// Purpose: gate map_globe.vert evaluation, the Standard zoom stop and tile selection.
// Invocation: g++ -std=c++20 -O1 -ffp-contract=off -Icore-app/app/src/main/cpp core-app/hostcheck/globe_check.cpp
//   core-app/app/src/main/cpp/{globe,camera}.cpp -o globe_check && ./globe_check
// Contract: WGS84 approximation and the z13 flat switch are informational.
// Verification: compare the packed polynomial in two precisions and reproduce
// the rim at the fitted centre of frame 026 (GLOBE_SPEC.md 20:45).
#include "globe.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

using namespace iosmaps::core;
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr double a = 6378137.0, b = 6356752.314245179;
constexpr float width = 1206, height = 2622, density = 3;
constexpr double captureLat = 24.16, captureLon = -95.68;
using Point = std::array<double, 3>;
using Clip = std::array<float, 4>;
double mercY(double phi) { return 0.5-std::asinh(std::tan(phi))/(2*pi); }
double phiAt(double y) { return std::atan(std::sinh(pi*(1-2*y))); }
double lonAt(double x) { return (2*x-1)*pi; }
double zoomAt(int z) { return z+std::log2(double(width)/density/256); }
double length(Point p) { return std::hypot(p[0],p[1],p[2]); }

// OURS: independent ellipsoid parametrization via reduced latitude.
Point exact(double x, double y) {
    const double t = std::atan(b/a*std::tan(phiAt(y))), lambda = lonAt(x);
    return {a*std::cos(t)*std::cos(lambda), a*std::cos(t)*std::sin(lambda), b*std::sin(t)};
}

Clip bernstein(float u) {
    const float s = 1-u;
    return {s*s*s, 3*u*s*s, 3*u*u*s, u*u*u};
}

// Match the shader's float grouping. No CPU sampling, fitting or projection
// helpers are shared with the reference position below.
Clip shader(const globe::TileRecord& r, float x, float y) {
    const auto& c = r.latCoeffs;
    const auto bu = bernstein(x), bv = bernstein(c[0]+c[1]*y+c[2]*(y*y)+c[3]*(y*y*y));
    float p[3]{};
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 3; ++k) {
            float row = 0;
            for (int j = 0; j < 4; ++j) row += bv[j]*r.controls[4*i+j][k];
            p[k] += bu[i]*row;
        }
    }
    Clip clip{};
    for (int i = 0; i < 4; ++i)
        clip[i] = p[0]*r.mvp[i] + p[1]*r.mvp[i+4] + p[2]*r.mvp[i+8] + r.mvp[i+12];
    return clip;
}

// OURS: evaluate the same packed coefficients, controls and MVP independently.
// Horner for latitude, then de Casteljau along each axis in double precision.
double cubic(double a0, double a1, double a2, double a3, double t) {
    const double s = 1-t;
    const double left = s*a0+t*a1, mid = s*a1+t*a2, right = s*a2+t*a3;
    return s*(s*left+t*mid)+t*(s*mid+t*right);
}

std::array<double,4> reference(const globe::TileRecord& r, double x, double y) {
    const auto& c = r.latCoeffs;
    const double v = ((c[3]*y+c[2])*y+c[1])*y+c[0];
    Point p{};
    for (int k = 0; k < 3; ++k) {
        double row[4];
        for (int i = 0; i < 4; ++i) {
            const auto* q = r.controls+4*i;
            row[i] = cubic(q[0][k],q[1][k],q[2][k],q[3][k],v);
        }
        p[k] = cubic(row[0],row[1],row[2],row[3],x);
    }
    std::array<double,4> clip{};
    for (int i = 0; i < 4; ++i)
        clip[i] = p[0]*r.mvp[i] + p[1]*r.mvp[i+4] + p[2]*r.mvp[i+8] + r.mvp[i+12];
    return clip;
}

struct Error {
    double precision = 0, metres = 0, visible = 0, hidden = 0;
};

void sample(const globe::View& v, TileKey key, int steps, Error& e) {
    const double n = std::ldexp(1.0,key.z);
    const auto r = globe::tileRecord(key, v);
    const auto& m = v.viewProj;
    // At zero pitch clip x,y,w are orthogonal scaled eye-space coordinates.
    // Invert these three rows to recover metres from the packed float MVP.
    double norm2[3]{};
    constexpr int rows[] = {0,1,3};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) norm2[i] += m[4*j+rows[i]]*m[4*j+rows[i]];
    for (int iy = 0; iy <= steps; ++iy) {
        for (int ix = 0; ix <= steps; ++ix) {
            const float u = float(ix)/steps, t = float(iy)/steps;
            const Point p = exact((double(key.x)+u)/n, (double(key.y)+1-t)/n);
            const Clip q = shader(r, u, t);
            const auto d = reference(r,u,t);
            const auto pixelError = [&](const auto& clip) {
                return std::hypot((double(q[0])/q[3]-clip[0]/clip[3])*width/2,
                                  (double(q[1])/q[3]-clip[1]/clip[3])*height/2);
            };
            if (!(q[3] > 0 && d[3] > 0 && std::isfinite(q[3]) && std::isfinite(d[3])))
                throw std::runtime_error("invalid patch projection");
            const double precision = pixelError(d);
            if (!std::isfinite(precision)) throw std::runtime_error("nonfinite shader error");
            e.precision = std::max(e.precision,precision);

            // Report the full patch's geodetic error separately, before clipping.
            double ref[4]{};
            for (int i = 0; i < 4; ++i) {
                ref[i] = m[12+i];
                for (int j = 0; j < 3; ++j) ref[i] += m[4*j+i]*p[j];
            }
            Point delta{};
            for (int i = 0; i < 3; ++i) {
                const double coeff = (q[rows[i]]-ref[rows[i]])/norm2[i];
                for (int j = 0; j < 3; ++j) delta[j] += coeff*m[4*j+rows[i]];
            }
            e.metres = std::max(e.metres,length(delta));
            const double facing = (p[0]*v.eye[0]+p[1]*v.eye[1])/(a*a) + p[2]*v.eye[2]/(b*b);
            const bool visible = facing >= 1 && ref[3] > 0 && std::abs(ref[0]) <= ref[3] &&
                                 std::abs(ref[1]) <= ref[3] && ref[2] >= 0 && ref[2] <= ref[3];
            double& peak = visible ? e.visible : e.hidden;
            peak = std::max(peak,pixelError(ref));
        }
    }
}

// OURS: an entire tile on the far hemisphere must have negative dot even
// at the closest meridian and both latitude endpoints. A limb tile can
// straddle the hemisphere despite a negative centre dot (spec L131).
bool whollyBehind(const globe::View& v, TileKey key) {
    const double n = std::ldexp(1.0, key.z);
    const double x = 0.5+std::atan2(v.eye[1],v.eye[0])/(2*pi);
    const double dx = std::abs(std::remainder((key.x+0.5)/n-x, 1.0));
    const double theta = 2*pi*std::max(0.0,dx-0.5/n);
    const double horizontal = std::hypot(v.eye[0],v.eye[1])*std::cos(theta);
    for (int i = 0; i <= 1; ++i) {
        const double phi = phiAt((key.y+i)/n);
        if (horizontal + v.eye[2]*(b*b/(a*a))*std::tan(phi) >= -1e-6) return false;
    }
    return true;
}

double switchError(const CameraState& cam, const globe::View& v, const std::vector<TileKey>& tiles) {
    double worst = 0;
    for (const auto& t : tiles) {
        float rect[4];
        tileScreenRect(cam,t,rect);
        const double n = std::ldexp(1.0,t.z);
        for (int i = 0; i < 2; ++i) for (int j = 0; j < 2; ++j) {
            float x, y;
            bool visible;
            globe::project(v, phiAt((t.y+j)/n), lonAt((t.x+i)/n), 0, x, y, visible);
            // Include corners outside the viewport on every admitted tile.
            worst = std::max(worst, std::hypot(double(x)-rect[2*i], double(y)-rect[2*j+1]));
        }
    }
    return worst;
}

void check() {
    std::string failures;
    auto require = [&](bool ok, const std::string& message) {
        if (!ok) failures += "\n  " + message;
    };
    std::cout << std::fixed << std::setprecision(6)
              << "1206x2622 px @3x, geodetic peaks (report only), visible/hidden px\n";
    double worst = 0;
    // OURS: retain the level sweep including off-node samples and high latitudes.
    for (int z = 1; z <= 13; ++z) {
        Error err;
        const double n = std::ldexp(1.0,z);
        for (const int lat : {0,45,80}) {
            const double cy = mercY(lat*pi/180);
            const TileKey key{z, std::uint32_t(0.25*n), std::uint32_t(cy*n)};
            const auto v = globe::makeView((key.x+0.5)/n,cy,zoomAt(z),width,height,density);
            sample(v,key,32,err);
        }
        worst = std::max(worst,err.precision);
        std::cout << "patch z=" << z << " max_m=" << err.metres
                  << " px=" << err.visible << "/" << err.hidden << '\n';
    }

    const double minimum = globe::minOurZoom(width,density);
    require(std::abs(minimum-2) < 1e-12 && globe::minOurZoom(1024,2) == 2 &&
            globe::minOurZoom(2048,2) == 3, "minimum zoom conversion");
    const auto stop = globe::makeView(0.5+captureLon/360,mercY(captureLat*pi/180),
                                      minimum,width,height,density);
    // OURS: perspective silhouette of the 150 km atmosphere shell at frame 026.
    constexpr double rim = b+150000;
    const double eye = length({stop.eye[0],stop.eye[1],stop.eye[2]});
    const double focal = width/2*std::hypot(stop.viewProj[0],stop.viewProj[4],stop.viewProj[8]);
    const double diameter = 2*focal*rim/std::sqrt(eye*eye-rim*rim);
    std::cout << "stop ourZoom=" << minimum << " centre=" << stop.centreZoomIos
              << " distance_m=" << stop.distanceM << " rim_px=" << diameter << '\n';
    require(std::abs(diameter-995) <= 3, "stop rim outside 995 +/- 3 px");

    auto selection = [&](const globe::View& v, const std::string& where) {
        const auto tiles = globe::selectTiles(v,25);
        std::set<TileKey> unique(tiles.begin(),tiles.end());
        require(!tiles.empty(), "empty selection"+where);
        require(unique.size() == tiles.size(), "duplicate tile"+where);
        for (const auto& t : tiles)
            require(!whollyBehind(v,t), "wholly far-side tile"+where);
        return tiles;
    };
    for (const double degrees : {0.0,captureLat,45.0,80.0}) {
        const double lat = degrees*pi/180, cy = mercY(lat);
        const double lon = degrees == captureLat ? captureLon : 0;
        for (const int z : {1,3,6,10,13}) {
            const CameraState cam{0.5+lon/360,cy,z == 1 ? minimum : zoomAt(z),width,height,density};
            const auto v = globe::makeView(cam.cx,cy,cam.zoom,width,height,density);
            const std::string where = " lat="+std::to_string(degrees)+" centre="+std::to_string(v.centreZoomIos);
            const auto tiles = selection(v,where);
            const double centre = z == 1 ? std::log2(1024.0/402) : z;
            require(globe::splined(v) && std::abs(v.centreZoomIos-centre)<1e-10, "zoom"+where);
            float x, y;
            bool visible;
            globe::project(v,lat,lon*pi/180,0,x,y,visible);
            require(visible && std::hypot(x-width/2,y-height/2)<0.01, "centre"+where);
            globe::project(v,-lat,lon*pi/180+pi,0,x,y,visible);
            require(!visible, "antipode"+where);

            // OURS: sample whole selector squares and unique data parents, no mask.
            const int steps = z <= 6 ? 256 : 32;
            std::set<TileKey> parents;
            Error selector, parent;
            for (const auto& t : tiles) {
                sample(v,t,steps,selector);
                parents.insert(t.parent());
            }
            for (const auto& t : parents) sample(v,t,steps,parent);
            worst = std::max({worst,selector.precision,parent.precision});
            std::cout << "select" << where << " tiles=" << tiles.size() << " parents=" << parents.size()
                      << " selector_px=" << selector.visible << "/" << selector.hidden
                      << " parent_px=" << parent.visible << "/" << parent.hidden << '\n';
            if (z == 13)
                std::cout << "switch lat=" << degrees << " max_px=" << switchError(cam,v,tiles) << '\n';
        }
    }
    // OURS: the equatorial z6 viewport spans four rows across the seam.
    // Test every crossing at both equivalent longitudes, including the edge rows.
    for (double cx : {0.0,1.0}) {
        const auto seam = globe::makeView(cx,0.5,zoomAt(6),width,height,density);
        const auto tiles = selection(seam," antimeridian cx="+std::to_string(cx));
        for (std::uint32_t y = 30; y <= 33; ++y)
            for (std::uint32_t x : {0u,63u})
                require(std::find(tiles.begin(),tiles.end(),TileKey{6,x,y}) != tiles.end(),
                        "antimeridian gap x="+std::to_string(x)+" y="+std::to_string(y));
    }
    std::cout << "shader float vs double max_px=" << worst << " limit=0.05\n";
    require(worst <= 0.05, "shader precision exceeds 0.05 px");
    require(!globe::splined(globe::makeView(0.5,0.5,zoomAt(13)+0.01,width,height,density)),
            "spline gate above 13");
    if (!failures.empty()) throw std::runtime_error("globe check failures:"+failures);
    std::cout << "PASS shader precision, stop rim, selection and antimeridian coverage\n";
}
} // namespace

int main() {
    try {
        check();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
