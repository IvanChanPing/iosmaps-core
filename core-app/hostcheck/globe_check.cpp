// Purpose: gate map_globe.vert evaluation, area and globe_base.frag coverage, the Standard stop and selection.
// Invocation: .github/workflows/build.yml links the production area builders and bundled tessellator.
// Contract: WGS84 approximation and the z13 flat switch are informational.
// Verification: compare the packed polynomial in two precisions and reproduce
// the rim at the fitted centre of frame 026 (GLOBE_SPEC.md 20:45).
#include "globe.hpp"
#include "camera.hpp"
#include "mesh.hpp"
#include <zlib.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <initializer_list>
#include <limits>
#include <iostream>
#include <memory>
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
    if (r.scaleCoeffs[3] > 0) {   // earthAxes + onGlobe
        const float lon = 6.283185307f*(r.scaleCoeffs[0]+x*r.scaleCoeffs[3]), t = std::exp(6.283185307f*(r.scaleCoeffs[1]+y*r.scaleCoeffs[3]));
        const float co = 2*t/(t*t+1), si = (t*t-1)/(t*t+1), n = 1/std::sqrt(1-0.00669437999014f*si*si);
        const float e[3] = {n*co*std::cos(lon), n*co*std::sin(lon), n*0.99330562000986f*si};
        for (int k = 0; k < 3; ++k) p[k] = r.controls[0][k]*e[0] + r.controls[1][k]*e[1] + r.controls[2][k]*e[2] + r.earthCentreLocal[k];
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
    if (r.scaleCoeffs[3] > 0) {
        const double turn = 2*std::acos(-1.0), lon = turn*(double(r.scaleCoeffs[0])+x*r.scaleCoeffs[3]), m = turn*(double(r.scaleCoeffs[1])+y*r.scaleCoeffs[3]);
        const double si = std::tanh(m), co = 1/std::cosh(m), n = 1/std::sqrt(1-0.00669437999014*si*si);
        const double e[3] = {n*co*std::cos(lon), n*co*std::sin(lon), n*0.99330562000986*si};
        for (int k = 0; k < 3; ++k) p[k] = r.controls[0][k]*e[0] + r.controls[1][k]*e[1] + r.controls[2][k]*e[2] + r.earthCentreLocal[k];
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

// OURS: reproduce af2e138's area cover on the 1080x2376 phone surface.
// Invoke from check() with the logged Mercator centres and the review camera.
// Measure the screen-space union of a dense ground patch, not a histogram of
// Mercator samples or a claim that every decoded ring fills its whole tile.
struct ScreenVertex { double x, y, horizon; };
constexpr int phoneWidth = 1080, phoneHeight = 2376;

// Pull the tangent plane back through the orthogonal x,y,w rows of viewProj.
// Equivalent to globeHorizon before float packing. Interpolate h/w on screen
// because map_globe.vert replaces z by w-h. The stop has positive w everywhere.
struct Horizon {
    double x, y, w, offset;

    explicit Horizon(const globe::View& v) {
        const auto& m = v.viewProj;
        const Point normal{v.eye[0]/(a*a),v.eye[1]/(a*a),v.eye[2]/(b*b)};
        auto component = [&](int row) {
            double dot = 0, norm = 0;
            for (int i = 0; i < 3; ++i) {
                dot += normal[i]*m[4*i+row];
                norm += m[4*i+row]*m[4*i+row];
            }
            return dot/norm;
        };
        double centre = -1;
        for (int i = 0; i < 3; ++i) centre += normal[i]*v.target[i];
        const double scale = 0.5*v.distanceM/centre;
        x = scale*component(0);
        y = scale*component(1);
        w = scale*component(3);
        offset = -scale-x*m[12]-y*m[13]-w*m[15];
    }

    ScreenVertex project(const Clip& q) const {
        if (!(q[3] > 0)) throw std::runtime_error("invalid stop projection");
        const double u = double(q[0])/q[3], v = double(q[1])/q[3];
        return {(1+u)*phoneWidth/2,(1+v)*phoneHeight/2,x*u+y*v+w+offset/q[3]};
    }
};

// One bit per footprint. Count each pixel centre once, even at shared edges.
// No face culling. Test both z clip inequalities on the interpolated triangle.
void markTriangle(std::vector<unsigned char>& pixels, unsigned char bit,
                  ScreenVertex p, ScreenVertex q, ScreenVertex r) {
    if (std::max({p.horizon,q.horizon,r.horizon}) < 0) return;
    const double area = (q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x);
    if (area == 0) return;
    const int x0 = std::max(0,int(std::ceil(std::min({p.x,q.x,r.x})-0.5)));
    const int x1 = std::min(phoneWidth-1,int(std::floor(std::max({p.x,q.x,r.x})-0.5)));
    const int y0 = std::max(0,int(std::ceil(std::min({p.y,q.y,r.y})-0.5)));
    const int y1 = std::min(phoneHeight-1,int(std::floor(std::max({p.y,q.y,r.y})-0.5)));
    for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
        const double dx = x+0.5-p.x, dy = y+0.5-p.y;
        const double u = (dx*(r.y-p.y)-dy*(r.x-p.x))/area;
        const double v = (dy*(q.x-p.x)-dx*(q.y-p.y))/area;
        if (u < 0 || v < 0 || u+v > 1) continue;
        const double h = (1-u-v)*p.horizon+u*q.horizon+v*r.horizon;
        if (h >= 0 && h <= 1) pixels[y*phoneWidth+x] |= bit;
    }
}

// Use the renderer owner's shared range decision when present. Build 2 has
// no such function and submits the mesh's original {0,6} cover unchanged.
// Keep this fallback red so removing the shared policy cannot silently pass.
template<class Batch>
DrawBatch areaDraw(const Batch& stencil, const Batch& cover) {
    if constexpr (requires { globeAreaCover(stencil,cover); })
        return globeAreaCover(stencil,cover);
    return cover;
}

// OURS: mirror vk_renderer.cpp globeBase and globe_base.frag on the host.
// Input is the logical phone viewport (identity rotation in both captures).
// Use the renderer's double pivot order before rounding the push data to float.
struct BaseShader {
    float matrix[16];
    Clip eye;

    explicit BaseShader(const globe::View& v) {
        double rows[4][8]{};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) rows[i][j] = v.viewProj[4*j+i];
            rows[i][4+i] = 1;
        }
        for (int j = 0; j < 4; ++j) {
            int pivot = j;
            for (int i = j+1; i < 4; ++i)
                if (std::abs(rows[i][j]) > std::abs(rows[pivot][j])) pivot = i;
            if (!(std::abs(rows[pivot][j]) > 1e-300)) throw std::runtime_error("singular base view");
            if (pivot != j) std::swap(rows[j],rows[pivot]);
            const double divisor = rows[j][j];
            for (double& value : rows[j]) value /= divisor;
            for (int i = 0; i < 4; ++i) if (i != j) {
                const double factor = rows[i][j];
                for (int k = 0; k < 8; ++k) rows[i][k] -= factor*rows[j][k];
            }
        }
        const double ratio = std::sqrt(1-0.0066943799901413165);
        const double scale[] = {1/a,1/a,1/(a*ratio),1};
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j)
            matrix[4*j+i] = float(scale[i]*rows[i][4+j]);
        for (int i = 0; i < 3; ++i) eye[i] = float(v.eye[i]*scale[i]);
        eye[3] = float(std::tan(80*pi/180)*ratio); // globeBase overlaps the top row
    }

    // Pixel centres, Vulkan depth 0..1. Keep the two homogeneous points so
    // the direction is defined even for a far point at infinity.
    enum class Hit { Space, Land, North };
    Hit at(int x, int y) const {
        const float u = 2*(x+0.5f)/phoneWidth-1, v = 2*(y+0.5f)/phoneHeight-1;
        Clip nearP{}, farP{};
        for (int i = 0; i < 4; ++i) {
            const float xy = matrix[i]*u+matrix[4+i]*v;
            nearP[i] = xy+matrix[12+i];
            farP[i] = xy+matrix[8+i]+matrix[12+i];
        }
        auto dot3 = [](const Clip& p, const Clip& q) {
            return p[0]*q[0]+p[1]*q[1]+p[2]*q[2];
        };
        Clip d{};
        for (int i = 0; i < 3; ++i) d[i] = nearP[3]*farP[i]-farP[3]*nearP[i];
        const float invLength = 1/std::sqrt(dot3(d,d));
        for (int i = 0; i < 3; ++i) d[i] *= invLength;
        const float along = dot3(eye,d);
        const float disc = along*along-(dot3(eye,eye)-1);
        if (!std::isfinite(disc)) throw std::runtime_error("nonfinite base discriminant");
        if (disc < 0) return Hit::Space;
        const float t = -along-std::sqrt(disc);
        if (t <= 0) return Hit::Space;
        const float hx = eye[0]+t*d[0], hy = eye[1]+t*d[1], hz = eye[2]+t*d[2];
        return hz > eye[3]*std::sqrt(hx*hx+hy*hy) ? Hit::North : Hit::Land;
    }
};

// OURS: independent double reference for distance to the true WGS84 limb.
// In a radial view the projected polar axis is the ellipse's minor axis.
// In camera coordinates the shape matrix is Q = a² I + (b²-a²) pole pole^T.
// For either screen axis i the extreme slopes s solve the tangent condition
// (D²-Qzz)s² + 2 Qiz s - Qii = 0, where D is eye-to-earth-centre distance.
struct Limb {
    double nx, ny, centre, major, minor;

    explicit Limb(const globe::View& v) {
        const auto& m = v.viewProj;
        const double sx = std::hypot(m[0],m[4],m[8]), sy = std::hypot(m[1],m[5],m[9]);
        const double focal = phoneWidth*0.5*sx;
        const double px = m[8]/sx, py = m[9]/sy, pz = m[11];
        const double polar = std::hypot(px,py);
        nx = polar > 0 ? px/polar : 0;
        ny = polar > 0 ? py/polar : 1;
        const double distance = length({v.eye[0],v.eye[1],v.eye[2]});
        const double delta = b*b-a*a, denom = distance*distance-a*a-delta*pz*pz;
        const double offset = -delta*polar*pz/denom;
        centre = focal*offset;
        major = focal*a/std::sqrt(denom);
        minor = focal*std::sqrt((a*a+delta*polar*polar)/denom+offset*offset);
    }

    double distancePx(int x, int y) const {
        const double dx = x+0.5-phoneWidth/2, dy = y+0.5-phoneHeight/2;
        const double u = std::abs(dx*ny-dy*nx), v = std::abs(dx*nx+dy*ny-centre);
        // Reflect to one quadrant and bisect the distance derivative. Each
        // halving narrows the closest point's angular interval on the ellipse.
        double lo = 0, hi = pi/2;
        for (int i = 0; i < 36; ++i) {
            const double mid = (lo+hi)/2, c = std::cos(mid), s = std::sin(mid);
            if (major*u*s-minor*v*c < (major*major-minor*minor)*s*c) lo = mid;
            else hi = mid;
        }
        const double angle = (lo+hi)/2;
        return std::hypot(u-major*std::cos(angle),v-minor*std::sin(angle));
    }
};

// OURS: mirror createGlobeResources and the layer-0 background draw at the
// three stops. Reconstruct the packed R16G16_SNORM positions before applying
// push.transform. Zero normals and width leave the unit-tile position intact.
void markGroundGrid(std::vector<unsigned char>& grid, const Horizon& horizon,
                    const globe::TileRecord& record) {
    constexpr unsigned cells = 64, side = cells+1;
    std::array<float,side> coord{};
    for (unsigned i = 0; i < side; ++i) {
        const auto packed = static_cast<std::int16_t>(std::lround((2.0*i/cells-1.0)*32767.0));
        const float q = std::clamp(float(packed)/32767.f,-1.f,1.f);
        coord[i] = q*0.5f+0.5f;
    }
    std::vector<ScreenVertex> vertices;
    vertices.reserve(side*side);
    for (float y : coord) for (float x : coord)
        vertices.push_back(horizon.project(shader(record,x,y)));
    for (unsigned j = 0; j < cells; ++j) for (unsigned i = 0; i < cells; ++i) {
        const unsigned k = j*side+i, t = k+side;
        markTriangle(grid,1,vertices[k],vertices[k+1],vertices[t+1]);
        markTriangle(grid,1,vertices[k],vertices[t+1],vertices[t]);
    }
}

// Keep the dense bent mask independent of the renderer's quantized grid.
// OURS: compare 256-cell reference and 64-cell ground at pixel centres.
// An uncovered sample must touch the actual grid or analytic base along
// an edge. Diagonal contact and other tolerated misses do not qualify.
// Report raw misses and maximum four-neighbour distance for each camera.
bool checkBase(const char* name, const globe::View& view, const std::vector<unsigned char>& bent) {
    const BaseShader base(view);
    const Limb limb(view);
    const Horizon horizon(view);
    // As in core.cpp globeDataTiles, assume the selected parents are loaded.
    std::set<TileKey> drawn;
    for (const auto& key : globe::selectTiles(view,25))
        if (key.z == 2) drawn.insert(key.parent());
    std::vector<unsigned char> grid(bent.size());
    for (const auto& key : drawn) markGroundGrid(grid,horizon,globe::tileRecord(key,view));
    constexpr int unreachable = phoneWidth+phoneHeight;
    std::vector<int> toGround(bent.size(),unreachable);
    int uncovered = 0, firstX = -1, firstY = -1;
    int bentOnly = 0, baseOnly = 0, both = 0, beyond = 0, north = 0;
    double peak = 0;
    int peakX = -1, peakY = -1;
    for (int y = 0; y < phoneHeight; ++y) for (int x = 0; x < phoneWidth; ++x) {
        const auto hit = base.at(x,y);
        const auto pixel = y*phoneWidth+x;
        const bool tile = bent[pixel] != 0;
        const bool ground = hit != BaseShader::Hit::Space || grid[pixel] != 0;
        // Forward half of the Manhattan distance transform, seeded only
        // by covered pixels. Bounds checks prevent wrapping between rows.
        int& d = toGround[pixel];
        if (ground) d = 0;
        if (x > 0) d = std::min(d,toGround[pixel-1]+1);
        if (y > 0) d = std::min(d,toGround[pixel-phoneWidth]+1);
        if (tile && !ground) {
            if (uncovered == 0) { firstX = x; firstY = y; }
            ++uncovered;
        }
        if (hit != BaseShader::Hit::Space) {
            if (hit == BaseShader::Hit::North) ++north;
            if (tile) ++both;
            else ++baseOnly;
        } else if (tile) {
            ++bentOnly;
            const double distance = limb.distancePx(x,y);
            if (distance > peak) { peak = distance; peakX = x; peakY = y; }
            if (distance > 2.0) ++beyond;
        }
    }
    // Complete the distance from the right and below. Distance > 1 is
    // exactly the set of misses without any covered cardinal neighbour.
    int noNeighbour = 0, maxDistance = 0, interior = 0;
    for (int y = phoneHeight-1; y >= 0; --y) for (int x = phoneWidth-1; x >= 0; --x) {
        const int pixel = y*phoneWidth+x;
        int& d = toGround[pixel];
        if (x+1 < phoneWidth) d = std::min(d,toGround[pixel+1]+1);
        if (y+1 < phoneHeight) d = std::min(d,toGround[pixel+phoneWidth]+1);
        if (!bent[pixel] || d == 0) continue;
        maxDistance = std::max(maxDistance,d);
        if (d > 1) ++noNeighbour;
        if (x > 0 && x+1 < phoneWidth && y > 0 && y+1 < phoneHeight &&
            bent[pixel-1] && bent[pixel+1] && bent[pixel-phoneWidth] && bent[pixel+phoneWidth])
            ++interior;
    }
    std::cout << "base " << name << " both=" << both << " bent_only=" << bentOnly
              << " hit_only=" << baseOnly << " north=" << north
              << " bent_only_beyond_2px=" << beyond << " peak_px=" << peak
              << " pixel=" << peakX << ',' << peakY << '\n';
    std::cout << "ground " << name << " grids=" << drawn.size()
              << " grid_rescued=" << bentOnly-uncovered << " uncovered=" << uncovered
              << " no_covered_4_neighbour=" << noNeighbour << " interior=" << interior
              << " max_ground_distance_px=";
    if (maxDistance == unreachable) std::cout << "inf";
    else std::cout << maxDistance;
    if (uncovered) std::cout << " first_uncovered=" << firstX << ',' << firstY;
    std::cout << '\n';
    return noNeighbour == 0;
}

bool checkCover(const char* name, double cx, double cy, bool& baseOk) {
    const auto view = globe::makeView(cx,cy,2,phoneWidth,phoneHeight,3);
    const Horizon horizon(view);
    constexpr unsigned steps = 256;
    std::vector<unsigned char> pixels(phoneWidth*phoneHeight), bentUnion(pixels.size());
    bool ok = true;
    for (int z : {1,2}) {
        int total = 0, lost = 0, remaining = 0;
        const unsigned n = 1u << z;
        for (unsigned y = 0; y < n; ++y) for (unsigned x = 0; x < n; ++x) {
            const auto record = globe::tileRecord({z,x,y},view);
            std::fill(pixels.begin(),pixels.end(),0);
            // mesh.cpp buildAreaMesh starts with the shared quad 012,023.
            // Append a curved reference surface as the paired stencil range.
            std::vector<ScreenVertex> vertices;
            vertices.reserve((steps+1)*(steps+1));
            for (unsigned j = 0; j <= steps; ++j) for (unsigned i = 0; i <= steps; ++i)
                vertices.push_back(horizon.project(shader(record,float(i)/steps,float(j)/steps)));
            const unsigned last = unsigned(vertices.size()-1);
            std::vector<unsigned> indices{0,steps,last,0,last,last-steps};
            indices.reserve(6+6*steps*steps);
            for (unsigned j = 0; j < steps; ++j) for (unsigned i = 0; i < steps; ++i) {
                const unsigned k = j*(steps+1)+i, t = k+steps+1;
                indices.insert(indices.end(),{k,k+1,t+1,k,t+1,t});
            }
            const auto draw = [&](DrawBatch batch, unsigned char bit) {
                if (batch.first > indices.size() || batch.count > indices.size()-batch.first ||
                    batch.count%3) throw std::runtime_error("invalid globe area draw range");
                for (unsigned i = batch.first; i < batch.first+batch.count; i += 3)
                    markTriangle(pixels,bit,vertices[indices[i]],vertices[indices[i+1]],vertices[indices[i+2]]);
            };
            const DrawBatch stencil{DrawBatch::Kind::Stencil,6,6*steps*steps,0,0,0,0};
            const DrawBatch quad{DrawBatch::Kind::Cover,0,6,0xfff9f5ed,0,0,0};
            const auto cover = areaDraw(stencil,quad);
            draw(stencil,1);
            draw(quad,2);
            draw(cover,4);
            ok &= cover.kind == quad.kind && cover.argb == quad.argb &&
                  cover.first == stencil.first && cover.count == stencil.count;
            if (z == 1) for (std::size_t i = 0; i < pixels.size(); ++i) bentUnion[i] |= pixels[i]&1;
            int bent = 0, chord = 0, miss = 0;
            for (const auto bits : pixels) {
                if (bits & 2) ++chord;
                if (!(bits & 1)) continue;
                ++bent;
                if (!(bits & 2)) ++miss;
                if (!(bits & 4)) ++remaining;
            }
            total += bent;
            lost += miss;
            std::cout << "cover " << name << ' ' << z << '/' << x << '/' << y
                      << " bent=" << bent << " chord=" << chord << " missed=" << miss << " fraction=";
            if (bent) std::cout << double(miss)/bent;
            else std::cout << "n/a";
            std::cout << '\n';
        }
        // Negative control: these views must expose the quad defect. The
        // actual cover must leave no marked pixel without a colour/reset draw.
        std::cout << "coverage " << name << " z=" << z << " bent=" << total
                  << " quad_missed=" << lost << " active_missed=" << remaining << '\n';
        ok &= total > 0 && lost > 0 && remaining == 0;
    }
    baseOk = checkBase(name,view,bentUnion);
    return ok;
}

// OURS: one unconditional style with a PID 92 fill. These tiny, hand-packed
// STYL chapters use one-bit field widths (style.cpp Sheet::parse). No capture,
// network access or private stylesheet is needed to exercise both builders.
std::shared_ptr<const style::Sheet> fillSheet() {
    using Bytes = std::vector<std::uint8_t>;
    Bytes file{'S','T','Y','L',4,0};
    file.resize(6+4*14);
    unsigned offset = 6;
    auto put = [&](unsigned value, int bytes) {
        for (int i = 0; i < bytes; ++i) file[offset++] = std::uint8_t(value >> (8*i));
    };
    auto chapter = [&](unsigned id, const Bytes& raw) {
        uLongf length = compressBound(raw.size());
        const auto start = file.size();
        file.resize(start+length);
        if (compress(file.data()+start,&length,raw.data(),raw.size()) != Z_OK)
            throw std::runtime_error("compressing globe test style");
        file.resize(start+length);
        put(id,2); put(start,4); put(file.size(),4); put(raw.size(),4);
    };
    chapter(1, {1,0,0,0,0,0,0xd0,0x40});      // property index 1, byte kind, length 4
    chapter(20,{7,0xff,0x56,0x34,0x12});      // one set, one ABGR value
    chapter(21,{0,0,0,2,2,0});                // one style, score 1, set 0
    chapter(30,{0,0,0,2,0x80,0xf8});          // empty condition chain, terminal root
    return style::Sheet::parse(file.data(),file.size());
}

// Check the real packed Fill across a chunk boundary. In flat space the
// area is known exactly in signed 16-bit coordinates. On the globe the
// reference samples the analytic rectangle minus its hole on a finer grid,
// independently of the triangulator and of the choice of cell diagonals.
void checkGridFill() {
    VectorTile tile;
    auto& p = tile.polygons;
    p.attrs.emplace_back();
    constexpr unsigned features = 5; // force a second UInt16 domain with Pre64
    for (unsigned f = 1; f <= features; ++f) {
        p.attrs.push_back({{1,f}});
        auto ring = [&](std::initializer_list<float> xy) {
            p.shapes.push_back({std::uint32_t(p.xy.size()/2),std::uint32_t(xy.size()/2)});
            p.shapeAttrs.push_back(f);
            p.xy.insert(p.xy.end(),xy);
        };
        ring({0,0, 1,0, 1,1, 0,1});
        ring({.375f,.125f, .375f,.25f, .625f,.25f, .625f,.125f});
    }
    const auto mesh = buildAreaMesh(tile,fillSheet(),1);
    const auto styled = styleMesh(*mesh.style,1);
    if (styled.batches.size() != features || mesh.chunks.size() < 2)
        throw std::runtime_error("missing globe fills or UInt16 split");
    auto packed = [](double x) { return std::lround((2*x-1)*32767); };
    const auto hole = (packed(.625)-packed(.375))*(packed(.25)-packed(.125));
    const auto expected = 2*(65534LL*65534-hole);
    std::vector<std::array<MeshVertex,3>> triangles;
    unsigned next = 6; // reserved tile quad
    for (const auto& batch : styled.batches) {
        if (batch.kind != DrawBatch::Kind::Fill || batch.pass || batch.argb != 0xff123456 ||
            batch.halfWidthPt != 0 || !batch.count || batch.count%3 || batch.first != next)
            throw std::runtime_error("invalid base Fill batch");
        next += batch.count;
        triangles.clear();
        long long area = 0;
        for (const auto& chunk : mesh.chunks) {
            const auto end = std::min(next,chunk.first+chunk.count);
            for (auto i = std::max(batch.first,chunk.first); i < end; i += 3) {
                std::array<MeshVertex,3> tri;
                for (unsigned j = 0; j < 3; ++j) {
                    const auto index = mesh.indices.at(i+j);
                    if (index > 65535) throw std::runtime_error("wide globe index");
                    tri[j] = mesh.vertices.at(chunk.vertexOffset+index);
                    if (tri[j].nx || tri[j].ny) throw std::runtime_error("extruded Fill");
                }
                const auto& [a,b,c] = tri;
                area += std::abs(1LL*(b.x-a.x)*(c.y-a.y)-1LL*(c.x-a.x)*(b.y-a.y));
                triangles.push_back(tri);
            }
        }
        if (area != expected || triangles.size()*3 != batch.count)
            throw std::runtime_error("wrong packed Fill area or chunk coverage");
    }
    if (next != mesh.indices.size()) throw std::runtime_error("unsubmitted Fill indices");

    constexpr int w = phoneWidth, h = phoneHeight, steps = 256;
    const auto view = globe::makeView(.25,.43,2.062,w,h,3);
    const Horizon horizon(view);
    std::vector<unsigned char> mask(w*h);
    for (unsigned row : {0u,1u}) {
        const auto record = globe::tileRecord({1,0,row},view);
        auto project = [&](float x, float y) { return horizon.project(shader(record,x,y)); };
        auto vertex = [&](MeshVertex v) {
            return project(v.x/32767.f*mesh.quant[0]+mesh.quant[2],
                           v.y/32767.f*mesh.quant[1]+mesh.quant[3]);
        };
        // All five features have the same rings. Use the final batch so
        // earlier draws cannot hide a missing chunk or a filled hole.
        for (const auto& t : triangles)
            markTriangle(mask,1,vertex(t[0]),vertex(t[1]),vertex(t[2]));
        std::array<ScreenVertex,steps+1> lower{}, upper{};
        for (int y = 0; y <= steps; ++y) {
            for (int x = 0; x <= steps; ++x)
                upper[x] = project(float(x)/steps,float(y)/steps);
            if (y) for (int x = 0; x < steps; ++x) {
                const bool insideHole = x >= 3*steps/8 && x < 5*steps/8 &&
                                        y > steps/8 && y <= steps/4;
                const unsigned char bit = insideHole ? 4 : 2;
                markTriangle(mask,bit,lower[x],lower[x+1],upper[x+1]);
                markTriangle(mask,bit,lower[x],upper[x+1],upper[x]);
            }
            lower.swap(upper);
        }
    }
    // Exclude one pixel around the reference silhouette and hole boundary
    // only. Eroding the tested mask would hide cracks along the equator.
    int missed = 0, leaked = 0, water = 0, land = 0;
    for (int y = 1; y < h-1; ++y) for (int x = 1; x < w-1; ++x) {
        const int i = y*w+x;
        const int ref = mask[i]&2;
        if ((mask[i-w]&2) != ref || (mask[i+w]&2) != ref ||
            (mask[i-1]&2) != ref || (mask[i+1]&2) != ref) continue;
        if (ref) { ++water; missed += !(mask[i]&1); }
        else { land += bool(mask[i]&4); leaked += mask[i]&1; }
    }
    std::cout << "grid Fill chunks=" << mesh.chunks.size() << " water=" << water
              << " hole=" << land << " missed=" << missed << " leaked=" << leaked << '\n';
    if (!water || !land || missed || leaked) throw std::runtime_error("globe Fill coverage");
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
        // The land must not move when the level changes (owner 2026-12-25: it jumped up to 29 pixels between levels 2 and 1).
        if (z <= globe::kExactLevels + 1) require(err.visible < 0.5, "level " + std::to_string(z) + " is off its place");
    }

    {   // The setting "New land position": off must give Apple's bent patch back, on again the exact place.
        const auto v = globe::makeView(0.25, 0.37, zoomAt(1), width, height, density);
        globe::setExactPieces(false);
        const auto bent = globe::tileRecord({1, 0, 0}, v);
        globe::setExactPieces(true);
        const auto placed = globe::tileRecord({1, 0, 0}, v);
        const Clip p = shader(bent, 0.9f, 0.3f), q = shader(placed, 0.9f, 0.3f);
        const double apart = std::hypot((p[0]/p[3]-q[0]/q[3])*width/2, (p[1]/p[3]-q[1]/q[3])*height/2);
        std::cout << "old and new land position are " << apart << " px apart\n";
        require(bent.scaleCoeffs[3] == 0 && placed.scaleCoeffs[3] > 0 && apart > 1, "the land position setting does nothing");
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
    // af2e138 CPH2583 gesture-end centres before and after the one-finger pan.
    const auto coverage = [&](const char* name, double cx, double cy, const std::string& where) {
        bool baseOk = false;
        require(checkCover(name,cx,cy,baseOk), "area cover misses stencil "+where);
        require(baseOk, "bent z1 sample has no covered four-neighbour "+where);
    };
    coverage("pinch",0.3519624,0.4767680,"at phone stop");
    coverage("pan",0.2563305,0.4725417,"after pan");
    coverage("review",0.5-60.0/360,mercY(50*pi/180),"at 50N 60W");
    checkGridFill();
    // S2 sky at the zoom-out stop (iOS GlobeSkyRenderLayer::layout): outside branch, k = 1, ring to A + b, star alpha 1,
    // stars around the camera (rotation only). The ring's outer edge on screen is compared with the iOS simulator frame
    // (run 50109034027, 177 s): globe 478.5 px radius, ring black from +24 px (ratio 1.050) on a 1206 x 2622 @3 screen.
    {
        const auto v = globe::makeView(0.5, 0.5, globe::minOurZoom(width, density), width, height, density);
        const auto s = globe::sky(v);
        require(s.atmosphere && s.stars && s.starFade == 1.f && std::abs(s.colorMidPoint - 0.5f) < 1e-6f &&
                std::abs(s.outerRadius - float(150000 + b)) < 1.f, "sky outside branch at the stop");
        const auto screenX = [&](const float* m, double x, double y, double z) {
            const double cx = m[0]*x + m[4]*y + m[8]*z + m[12], cw = m[3]*x + m[7]*y + m[11]*z + m[15];
            return (1 + cx/cw) * width / 2;
        };
        // Rim vertex along +x through the vertex-shader bend: p = (R,0,0); p.z += R/hd; renormalise to R.
        const double R = s.outerRadius, z = R / s.horizonDistance, n = R / std::hypot(R, z);
        const double ringPx = screenX(s.atmosphereMvp, R*n, 0, z*n) - width/2;
        double globePx = 0;
        for (int i = 0; i <= 2000; ++i) {   // widest visible equator point
            float px, py; bool visible;
            globe::project(v, 0, -pi/2 + pi*i/2000.0 + lonAt(0.5), 0, px, py, visible);
            if (visible) globePx = std::max(globePx, double(px) - width/2);
        }
        std::cout << "sky ring outer px=" << ringPx << " globe px=" << globePx << " ratio=" << ringPx/globePx
                  << " (iOS frame 1.050) hd=" << s.horizonDistance << '\n';
        require(ringPx/globePx > 1.0 && ringPx/globePx < 1.1, "sky ring outside the globe by a few percent");
        const std::vector<unsigned char> none;
        require(globe::starVertices(none.data(), 0).empty(), "empty star file");
        // Light of the ring on the regular map, numbers from Apple's code and style (VectorKit 24B156): azimuth 240, altitude 65 = east -0.3660,
        // north -0.2113, up 0.9063; light 219/255 = 0.7084 and ambient 204/255 = 0.6038 in linear colour. The camera turns the light, nothing else does.
        const auto light = [&](double bearingDeg, double pitchDeg, double x, double y, const char* what) {
            const auto sky = globe::sky(globe::makeView(0.5, 0.5, globe::minOurZoom(width, density), width, height, density, bearingDeg*pi/180, pitchDeg*pi/180));
            const auto l = globe::ringLight(sky, 0.5, 0.5, 1, 0, nullptr);
            std::cout << "ring light " << what << " x=" << l.x << " y=" << l.y << " base=" << l.base << " gain=" << l.gain << '\n';
            require(std::abs(l.x - x) < 0.004 && std::abs(l.y - y) < 0.004 && std::abs(l.base - 0.6038) < 0.001 && std::abs(l.gain - 0.7084) < 0.001, std::string("ring light ") + what);
        };
        light(0, 0, -0.3660, -0.2113, "north up");
        light(90, 0, 0.2113, -0.3660, "east up");
        light(0, 35, -0.3660, 0.3467, "tilted 35");   // y = north * cos 35 + up * sin 35
        // Satellite: no light left when the sun is under the horizon of the map centre, the full light when it stands above it.
        const double above[3] = {std::cos(lonAt(0.5)), std::sin(lonAt(0.5)), 0}, under[3] = {-above[0], -above[1], 0};
        const auto noon = globe::ringLight(s, 0.5, 0.5, 1, 1, above), dark = globe::ringLight(s, 0.5, 0.5, 1, 1, under);
        require(std::abs(noon.gain - 0.7085) < 0.001 && std::abs(noon.base) < 1e-6 && dark.gain == 0 && std::abs(dark.base) < 1e-6, "satellite ring light");
    }
    {   // Items 11/12: tilt + heading camera, ground-ray inverse, two-finger gestures (owner 2026-12-17).
        const double cx = 0.5 + 2.35/360, cy = mercY(48.86*pi/180);   // Paris
        for (const double z : {6.5, 12.0, 16.0, 18.5})
            for (const double bearingDeg : {0.0, 90.0, -135.0})
                for (const double pitchDeg : {0.0, 35.0, 60.0, 75.0}) {
                    if (pitchDeg*pi/180 > globe::maxPitch(z) + 0.0698131701) continue;   // iOS never tilts that far here
                    const auto v = globe::makeView(cx, cy, zoomAt(z), width, height, density, bearingDeg*pi/180, pitchDeg*pi/180);
                    const std::string where = " z=" + std::to_string(z) + " b=" + std::to_string(bearingDeg) + " p=" + std::to_string(pitchDeg);
                    float px, py; bool vis;
                    globe::project(v, phiAt(cy), lonAt(cx), 0, px, py, vis);
                    require(vis && std::hypot(px-width/2, py-height/2) < 0.01, "tilted centre" + where);
                    for (const float fy : {0.55f, 0.75f, 0.95f}) {   // ground-ray round trip below the centre
                        double wx, wy;
                        if (!globe::groundPoint(v, width*0.3f, height*fy, wx, wy)) { require(false, "ray miss" + where); continue; }
                        float qx, qy; bool qv;
                        globe::project(v, phiAt(wy), lonAt(wx), 0, qx, qy, qv);
                        require(qv && std::hypot(qx-width*0.3f, qy-height*fy) < 0.05, "ray round trip" + where);
                    }
                    const auto tiles = globe::selectTiles(v, 25);
                    require(!tiles.empty() && tiles.size() <= 400, "tilted selection count " + std::to_string(tiles.size()) + where);
                    if (bearingDeg == 0 && pitchDeg == 75 && z == 16.0) std::cout << "tilt 75 z16 selector tiles=" << tiles.size() << '\n';
                }
        // Brooklyn route crossing the view at guidance tilt. Point culling loses the entire stroke.
        const double route[] = {40.7026055, -73.9923269, 40.7043229, -73.9944898, 40.7026055, -73.9923269};
        for (double heading : {-46.5, -7.6, 41.6}) {
            const auto view = globe::makeView(0.5+(route[1]+route[3])/720, mercY((route[0]+route[2])*pi/360),
                                              18.64, width, height, density, heading*pi/180, 57.9*pi/180);
            const auto line = globe::projectLineDegrees(view, route, 2, 0);
            // Compare the float mark shader with the independent double ground pick and building projection.
            const auto g = globe::groundDepth(view, 0);
            for (float x : {0.1f, 0.5f, 0.9f}) for (float y : {0.25f, 0.5f, 0.9f}) {
                double hit[3];
                require(globe::groundRay(view, width*x, height*y, hit), "Brooklyn ground ray missed");
                double z = view.viewProj[14], w = view.viewProj[15];
                float b = 0, norm = 0;
                for (int k = 0; k < 3; ++k) {
                    z += view.viewProj[4*k+2]*hit[k];
                    w += view.viewProj[4*k+3]*hit[k];
                    const float ray = g.forward[k] + (2*x-1)*g.dx[k] + (2*y-1)*g.dy[k];
                    b -= g.eye[k]*ray;
                    norm += ray*ray;
                }
                const float depth = g.dx[3] + g.dy[3]*((b + std::sqrt(b*b - norm*g.eye[3]))/g.eye[3]);
                require(std::abs(depth - z/w) <= 8*std::numeric_limits<float>::epsilon(), "navigation ground depth mismatch");
            }
            require(line.size() == 4 && std::isfinite(line[0]) && std::isfinite(line[3]), "tilted crossing lost");
            if (heading == 41.6) {
                require(std::abs(line[0]-width) < 0.01 && std::abs(line[2]) < 0.01, "route must span both edges");
                const double half[] = {(route[0]+route[2])/2, (route[1]+route[3])/2, route[2], route[3]};
                const auto edge = globe::projectLineDegrees(view, half, 2, 12);
                require(edge.size() == 4 && std::abs(edge[0]-width/2) < 0.01 && std::abs(edge[2]+12) < 0.01,
                        "partial crossing lost the stroke margin");
                const auto back = globe::projectLineDegrees(view, route, 3, 0);
                require(back.size() == 10 && std::isnan(back[4]) && std::isnan(back[5]), "joined across offscreen turn");
            }
        }
        // Heading 90: the screen top faces east, so a point east of the centre is above it.
        const auto east = globe::makeView(cx, cy, zoomAt(14), width, height, density, pi/2, 0);
        float ex, ey; bool ev;
        globe::project(east, phiAt(cy), lonAt(cx) + 1e-5, 0, ex, ey, ev);
        std::cout << "bearing 90 east point px=" << ex << "," << ey << " visible=" << ev << '\n';
        require(ev && ey < height/2 - 10 && std::abs(ex - width/2) < 1, "bearing 90 puts east at the top");
        // Two-finger tilt: side by side, both up 100 pt -> pitch rises, rubber band <= limit + 4 deg, settles to the limit.
        Camera cam(cx, cy, zoomAt(16));
        cam.setViewport(width, height, density);
        cam.setGlobe(globe::globeMaxOurZoom(width, density), &globe::groundScale);
        const int ids[2] = {0, 1};
        float xs[2] = {400, 800}, ys[2] = {1400, 1400};
        cam.touch(0, 1, ids, xs, ys);
        cam.touch(5, 2, ids, xs, ys);
        for (int i = 1; i <= 20; ++i) { ys[0] = ys[1] = 1400 - 15.f*density*i; cam.touch(2, 2, ids, xs, ys); }
        const double limit = globe::maxPitch(16.0);
        const auto tilted = cam.snapshot();
        std::cout << "tilt gesture pitch=" << tilted.pitch*180/pi << " deg (limit " << limit*180/pi << ")\n";
        require(tilted.pitch > limit && tilted.pitch <= limit + 0.0698131701 + 1e-9, "tilt rubber band");
        require(std::abs(tilted.cx - cx) < 1e-12 && std::abs(tilted.cy - cy) < 1e-12, "tilt keeps the focus point");
        cam.touch(6, 1, ids, xs, ys);
        cam.touch(1, 0, ids, xs, ys);
        for (int i = 0; i <= 40; ++i) cam.step(100.0 + i*0.01);
        require(std::abs(cam.snapshot().pitch - limit) < 1e-9 && !cam.flinging(), "tilt settles to the limit");
        // Two-finger twist 30 deg clockwise about the screen centre: heading -30 deg, centre ground point unchanged.
        Camera turn(cx, cy, zoomAt(16));
        turn.setViewport(width, height, density);
        float tx[2] = {width/2 - 300, width/2 + 300}, ty[2] = {height/2, height/2};
        turn.touch(0, 1, ids, tx, ty);
        turn.touch(5, 2, ids, tx, ty);
        for (int i = 1; i <= 30; ++i) {
            const double ang = i*pi/180;
            tx[0] = float(width/2 - 300*std::cos(ang)); ty[0] = float(height/2 - 300*std::sin(ang));
            tx[1] = float(width/2 + 300*std::cos(ang)); ty[1] = float(height/2 + 300*std::sin(ang));
            turn.touch(2, 2, ids, tx, ty);
        }
        const auto turned = turn.snapshot();
        std::cout << "twist gesture bearing=" << turned.bearing*180/pi << " deg centre shift=" << std::hypot(turned.cx-cx, turned.cy-cy) << '\n';
        // Item 15 (6db4ab1): iOS UIKit rotation hysteresis (_UIRotationGestureRecognizerDriver touchesMoved 0x184f8e4dc):
        // theta = 5 + 5*sqrt(min(|spread/startSpread - 1|, 1)) deg; the start angle moves by theta once the twist passes it.
        // Finger spread is constant here -> theta = 5 deg, so a 30 deg twist turns the map 25 deg (was 30 before the port).
        require(std::abs(turned.bearing*180/pi + 25) < 0.5, "twist sets the heading");
        // Below the 5 deg threshold the map must not turn at all.
        Camera still(cx, cy, zoomAt(16));
        still.setViewport(width, height, density);
        float sx[2] = {width/2 - 300, width/2 + 300}, sy[2] = {height/2, height/2};
        still.touch(0, 1, ids, sx, sy);
        still.touch(5, 2, ids, sx, sy);
        for (int i = 1; i <= 4; ++i) {
            const double ang = i*pi/180;
            sx[0] = float(width/2 - 300*std::cos(ang)); sy[0] = float(height/2 - 300*std::sin(ang));
            sx[1] = float(width/2 + 300*std::cos(ang)); sy[1] = float(height/2 + 300*std::sin(ang));
            still.touch(2, 2, ids, sx, sy);
        }
        std::cout << "small twist bearing=" << still.snapshot().bearing*180/pi << " deg\n";
        require(std::abs(still.snapshot().bearing) < 1e-9, "small twist does not rotate");
        require(std::hypot(turned.cx-cx, turned.cy-cy) < 1e-7, "twist turns about the finger centre");
        // Zoomed out to where iOS does not rotate (zoom <= 6), the heading settles back to north.
        Camera globeTurn(cx, cy, zoomAt(5));
        globeTurn.setViewport(width, height, density);
        float gx[2] = {300, 900}, gy[2] = {1300, 1300};
        globeTurn.touch(0, 1, ids, gx, gy); globeTurn.touch(5, 2, ids, gx, gy);
        gy[0] = 1200; gy[1] = 1400; globeTurn.touch(2, 2, ids, gx, gy);
        require(globeTurn.snapshot().bearing == 0, "no rotation at iOS zoom <= 6");
    }
    if (!failures.empty()) throw std::runtime_error("globe check failures:"+failures);
    std::cout << "PASS shader precision, stop rim, selection, antimeridian, area and ground coverage\n";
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
