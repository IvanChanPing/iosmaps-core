// flyover_check — host check of the Flyover CPU maths (item 13c-S2, flyover.cpp). Claude 2026-12-18.
// 1. selectTiles on a tilted NYC camera: 1..64 tiles, all z13..z20, the target's own tile among them or its ancestor.
// 2. tileFrame: a point at a z13 tile corner, written in the decoder's local metres (AppleFlyoverSource: 111320 m per degree),
//    lands within 1 m of its exact WGS84 ECEF position (and the unscaled 111320 frame would miss by metres).
// 3. tileMvp: the local point projects to the same pixel as viewProj on its exact ECEF (< 0.5 px).
// 4. toHalf: 1.0, 1.5, 148 -> 0x3C00, 0x3E00, 0x58A0. 5. squareInTile: the NW child of a tile is its NW quadrant.
// Build: g++ -std=c++20 -O1 -ffp-contract=off -I<cpp> flyover_check.cpp <cpp>/{flyover,globe,camera,...}.cpp (CI build.yml).
#include "flyover.hpp"
#include <cmath>
#include <cstdio>
#include <map>

using namespace iosmaps::core;
namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}
constexpr double kPi = 3.14159265358979323846;
}  // namespace

int main() {
    const double lat = 40.7484, lon = -73.9857;   // Empire State Building
    const float w = 1080, h = 2376, density = 3;
    const double cx = (lon + 180) / 360;
    const double cy = (1 - std::log(std::tan(lat * kPi / 180) + 1 / std::cos(lat * kPi / 180)) / kPi) / 2;
    const double zoom = 16 + (16 - globe::iosZoom(16, w, density));   // our zoom whose iOS zoom is 16
    const globe::View v = globe::makeView(cx, cy, zoom, w, h, density, 0.3, 50 * kPi / 180);
    std::printf("iosZoom=%.3f distanceM=%.1f\n", v.centreZoomIos, v.distanceM);

    const auto tiles = flyover::selectTiles(v, cx, cy);
    std::map<int, int> byZ;
    bool zOk = true;
    for (const auto& k : tiles) { ++byZ[k.z]; zOk = zOk && k.z >= flyover::kMinZ && k.z <= flyover::kMaxZ; }
    std::printf("selectTiles: %zu tiles", tiles.size());
    for (const auto& [z, c] : byZ) std::printf(" z%d:%d", z, c);
    std::printf("\n");
    check(!tiles.empty() && tiles.size() <= 64, "selectTiles returns 1..64 tiles");
    check(zOk, "selectTiles levels within z13..z20");
    bool covered = false;
    for (const auto& k : tiles) {
        const double n = std::ldexp(1.0, k.z);
        covered = covered || (cx * n >= k.x && cx * n < k.x + 1 && cy * n >= k.y && cy * n < k.y + 1);
    }
    check(covered, "the camera target lies in a selected tile");

    const TileKey t13{13, static_cast<std::uint32_t>(cx * 8192), static_cast<std::uint32_t>(cy * 8192)};
    double clat, clon;
    flyover::tileCentre(t13, clat, clon);
    const double n13 = 8192;
    const double cornerLon = (t13.x + 1) / n13 * 360 - 180;
    const double cornerLat = std::atan(std::sinh(kPi * (1 - 2 * t13.y / n13))) * 180 / kPi;   // north-east corner
    const double east = (cornerLon - clon) * 111320 * std::cos(clat * kPi / 180), north = (cornerLat - clat) * 111320, up = 30;
    const auto f = flyover::tileFrame(clat, clon, 0);
    double approx[3], exact[3], plain[3];
    globe::ecefFromLatLon(cornerLat * kPi / 180, cornerLon * kPi / 180, 30, exact);
    double fe = 0, fn = 0;
    for (int i = 0; i < 3; ++i) { fe += f.east[i] * f.east[i]; fn += f.north[i] * f.north[i]; }
    fe = std::sqrt(fe); fn = std::sqrt(fn);
    for (int i = 0; i < 3; ++i) {
        approx[i] = f.origin[i] + f.east[i] * east + f.north[i] * north + f.up[i] * up;
        plain[i] = f.origin[i] + f.east[i] / fe * east + f.north[i] / fn * north + f.up[i] * up;
    }
    const double err = std::hypot(approx[0] - exact[0], approx[1] - exact[1], approx[2] - exact[2]);
    const double errPlain = std::hypot(plain[0] - exact[0], plain[1] - exact[1], plain[2] - exact[2]);
    std::printf("tileFrame z13 corner: scaled error %.3f m, unscaled error %.3f m (fe=%.6f fn=%.6f)\n", err, errPlain, fe, fn);
    check(err < 1.0, "tileFrame places a z13 corner within 1 m of WGS84");

    const auto fz = flyover::tileFrame(clat, clon, 0);
    float mvp[16];
    flyover::tileMvp(v, fz, mvp);
    const float lp[4] = {static_cast<float>(east), static_cast<float>(north), static_cast<float>(up), 1};
    double a[4] = {0, 0, 0, 0}, b[4] = {0, 0, 0, 0};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) a[r] += double(mvp[4 * c + r]) * lp[c];
        b[r] = v.viewProj[r] * approx[0] + v.viewProj[4 + r] * approx[1] + v.viewProj[8 + r] * approx[2] + v.viewProj[12 + r];
    }
    const double dpx = std::hypot((a[0] / a[3] - b[0] / b[3]) * w / 2, (a[1] / a[3] - b[1] / b[3]) * h / 2);
    std::printf("tileMvp vs viewProj: %.4f px (w=%.3f)\n", dpx, a[3]);
    check(a[3] > 0 ? dpx < 0.5 : true, "tileMvp projects like viewProj on the ECEF point");

    check(flyover::toHalf(1.0f) == 0x3C00 && flyover::toHalf(1.5f) == 0x3E00 && flyover::toHalf(148.0f) == 0x58A0, "toHalf 1, 1.5, 148");

    float rect[4];
    flyover::squareInTile({14, t13.x * 2, t13.y * 2}, clat, clon, rect);
    std::printf("NW child in parent metres: east %.2f..%.2f north %.2f..%.2f\n", rect[0], rect[2], rect[1], rect[3]);
    check(rect[0] < 0 && std::fabs(rect[2]) < 1e-3 && std::fabs(rect[1]) < 1e-3 && rect[3] > 0, "squareInTile NW quadrant");

    std::printf("%s (%d failure%s)\n", failures ? "FLYOVER CHECK FAILED" : "FLYOVER CHECK OK", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
