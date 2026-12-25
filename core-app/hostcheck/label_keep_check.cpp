// Purpose: a street name stays on its street while the map zooms and turns, also while it fades (owner 2026-12-24 "Park av flew off the stree as
// it fad"), and keeps its place when the next tiles bring the same street in other pieces.
// Invocation: .github/workflows/build.yml. Contract: the production globe view, roadLetters, nearestOnRoad and moveLabel; the matrix is applied
// as shaders/label.vert does. Verification: the old way (start of the line + fixed pixels) is measured next to it and must fail.
#include "globe.hpp"
#include "label_layout.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace iosmaps::core;
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr float W = 1080, H = 2376, density = 3;
void require(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
struct At { float x, y; };
At on(const globe::View& v, double lat, double lon) { At p{}; bool visible = false; globe::project(v, lat, lon, 0, p.x, p.y, visible); return p; }
globe::View viewAt(double lat, double lon, double zoom, double bearing, double pitch) {
    return globe::makeView((lon + 180) / 360, .5 - std::asinh(std::tan(lat * pi / 180)) / (2 * pi), zoom, W, H, density, bearing, pitch);
}
float offLine(const std::vector<std::array<float, 2>>& line, float x, float y) { return nearestOnRoad(line, x, y).away; }
}
int main() {
    try {
        // An avenue of 1.2 km in Manhattan, 29 degrees off north, 25 points.
        std::vector<std::array<double, 2>> street;
        for (int i = 0; i < 25; ++i) { const double m = -600 + 50 * i;
            street.push_back({(40.7395 + m * std::cos(.506) / 111050) * pi / 180, (-73.9868 + m * std::sin(.506) / 84400) * pi / 180}); }
        const auto lineIn = [&](const globe::View& v) { std::vector<std::array<float, 2>> out; for (const auto& p : street) { const At a = on(v, p[0], p[1]); out.push_back({a.x, a.y}); } return out; };
        const std::vector<float> cuts = {0, 20, 40, 60, 80, 90, 110, 130, 150, 160, 180};   // "PARK AVE S" at 32 pixels
        float worstOld = 0, worstNew = 0;
        for (const double pitch : {0., .5}) for (const double turned : {0., .12, -.2}) for (const double zoomed : {0., .35, -.3}) {
            const auto then = viewAt(40.7395, -73.9868, 15.2, .25, pitch), now = viewAt(40.7392, -73.9865, 15.2 + zoomed, .25 + turned, pitch);
            const auto before = lineIn(then), after = lineIn(now);
            std::vector<Letter> letters;
            require(roadLetters(before, cuts, 1.2f, letters), "the name does not fit its street");
            const auto& mid = letters[letters.size() / 2];
            // As VkLabels::layout: the ground under the middle, first and last letter.
            const auto ground = [&](float x, float y) {
                std::array<double, 2> out{}; float best = 1e9f;
                for (std::size_t i = 1; i < before.size(); ++i) {
                    const float dx = before[i][0] - before[i-1][0], dy = before[i][1] - before[i-1][1];
                    const float f = std::clamp(((x - before[i-1][0]) * dx + (y - before[i-1][1]) * dy) / (dx * dx + dy * dy), 0.f, 1.f), away = std::hypot(before[i-1][0] + dx * f - x, before[i-1][1] + dy * f - y);
                    if (away < best) { best = away; out = {street[i-1][0] + (street[i][0] - street[i-1][0]) * f, street[i-1][1] + (street[i][1] - street[i-1][1]) * f}; }
                }
                return out;
            };
            const auto gm = ground(mid.x, mid.y), ga = ground(letters.front().x, letters.front().y), gb = ground(letters.back().x, letters.back().y);
            const At m0 = on(then, gm[0], gm[1]), a0 = on(then, ga[0], ga[1]), b0 = on(then, gb[0], gb[1]), m1 = on(now, gm[0], gm[1]), a1 = on(now, ga[0], ga[1]), b1 = on(now, gb[0], gb[1]);
            const float angle = std::remainder(std::atan2(b1.y - a1.y, b1.x - a1.x) - std::atan2(b0.y - a0.y, b0.x - a0.x), float(2 * pi));
            const auto move = moveLabel(mid.x, mid.y, m1.x + mid.x - m0.x, m1.y + mid.y - m0.y, angle, W, H, W, H);
            const At start0 = on(then, street[0][0], street[0][1]), start1 = on(now, street[0][0], street[0][1]);
            for (const auto& l : letters) {
                const float cx = l.x / W * 2 - 1, cy = l.y / H * 2 - 1;
                const float x = (move.m[0] * cx + move.m[1] * cy + move.t[0] + 1) * W / 2, y = (move.m[2] * cx + move.m[3] * cy + move.t[1] + 1) * H / 2;
                worstNew = std::max(worstNew, offLine(after, x, y));
                worstOld = std::max(worstOld, offLine(after, l.x + start1.x - start0.x, l.y + start1.y - start0.y));
            }
        }
        std::cout << "letters off their street, worst: " << worstOld << " px pinned to the start of the line, " << worstNew << " px pinned to the name\n";
        require(worstOld > 30, "the old way no longer shows the fault: this check proves nothing");
        require(worstNew < 3, "a street name leaves its street while the map zooms or turns");
        // 200 layouts during a slow zoom, as VkLabels::layout: the name keeps its spot. The way of build 149 (the middle letter is kept, the text is
        // centred there) is measured next to it and must creep.
        for (const double pitch : {0., .5}) {
            const auto nowAt = [&](int i) { return viewAt(40.7395, -73.9868, 15.2 + i * .003, .25, pitch); };
            const auto groundAt = [&](const std::vector<std::array<float, 2>>& line, float x, float y) {
                std::array<double, 2> out{}; float best = 1e9f;
                for (std::size_t i = 1; i < line.size(); ++i) {
                    const float dx = line[i][0] - line[i-1][0], dy = line[i][1] - line[i-1][1];
                    const float f = std::clamp(((x - line[i-1][0]) * dx + (y - line[i-1][1]) * dy) / (dx * dx + dy * dy), 0.f, 1.f), away = std::hypot(line[i-1][0] + dx * f - x, line[i-1][1] + dy * f - y);
                    if (away < best) { best = away; out = {street[i-1][0] + (street[i][0] - street[i-1][0]) * f, street[i-1][1] + (street[i][1] - street[i-1][1]) * f}; }
                }
                return out;
            };
            const auto line0 = lineIn(nowAt(0)); const auto c0 = pointOnRoad(line0, .5f);
            const auto home = groundAt(line0, c0[0], c0[1]); auto creeping = home;
            float off = 0, creep = 0;
            for (int i = 0; i < 200; ++i) {
                const auto view = nowAt(i); const auto line = lineIn(view); const At want = on(view, home[0], home[1]);
                const auto place = pointOnRoad(line, nearestOnRoad(line, want.x, want.y).fraction);
                off = std::max(off, std::hypot(place[0] - want.x, place[1] - want.y));
                const At was = on(view, creeping[0], creeping[1]); std::vector<Letter> old;
                if (!roadLetters(line, cuts, 1.2f, old, nearestOnRoad(line, was.x, was.y).fraction)) break;
                creeping = groundAt(line, old[old.size() / 2].x, old[old.size() / 2].y);
                const At now = on(view, creeping[0], creeping[1]); creep = std::max(creep, std::hypot(now.x - want.x, now.y - want.y));
            }
            std::cout << "200 layouts while zooming: name moves " << off << " px along its street, " << creep << " px the way of build 149\n";
            require(creep > 60, "the old way no longer creeps: this check proves nothing");
            require(off < 1, "a street name creeps along its street while zooming");
        }
        // The same camera changes nothing.
        const auto same = moveLabel(300, 700, 300, 700, 0, W, H, W, H);
        require(std::abs(same.m[0] - 1) + std::abs(same.m[1]) + std::abs(same.m[2]) + std::abs(same.m[3] - 1) + std::abs(same.t[0]) + std::abs(same.t[1]) < 1e-4f, "a label moved without a camera change");
        // The next tiles have the street in other pieces: the name is put back on the same spot, not on the middle of a piece.
        const std::vector<std::array<float, 2>> whole = {{400, 0}, {300, 2000}}, piece = {{375, 500}, {325, 1500}};
        std::vector<Letter> first, next;
        require(roadLetters(whole, cuts, 1.2f, first, .4f), "first place");
        const auto& was = first[first.size() / 2];
        const auto spot = nearestOnRoad(piece, was.x, was.y);
        require(spot.away < 1 && roadLetters(piece, cuts, 1.2f, next, spot.fraction), "the kept place is not on the new piece");
        const auto& is = next[next.size() / 2];
        require(std::hypot(is.x - was.x, is.y - was.y) < 25, "the name moved when the tiles changed");
        // Close up a street is far longer than the screen: its name must have places all along it, the middle first (Apple's order).
        std::vector<float> spots;
        roadSpots(1000, 100, kNameRepeat, kNameEdge, spots);
        require(spots.size() == 3 && spots[0] == .5f && std::abs(spots[1] - .06f) < 1e-4f && std::abs(spots[2] - .94f) < 1e-4f, "places of a street for two names");
        roadSpots(3300, 100, kNameRepeat, kNameEdge, spots);
        require(spots.size() == 9 && spots[0] == .5f && spots[3] == .25f && spots[4] == .75f && spots[5] == .125f && spots[8] == .875f, "places of a long street");
        roadSpots(200, 100, kNameRepeat, kNameEdge, spots);
        require(spots == std::vector<float>({.5f}), "places of a short street");
        for (float length = 800; length < 9000; length += 37) { roadSpots(length, 90, kNameRepeat, kNameEdge, spots); std::sort(spots.begin(), spots.end());
            float last = 0; for (const float s : spots) { require((s - last) * length < 792, "a stretch of street longer than the screen has no place for its name"); last = s; } }
        std::cout << "street names: stay on the street, turn with it, keep their place over a tile change, have places all along a long street\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
