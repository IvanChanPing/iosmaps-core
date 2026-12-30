// nav_engine_replay.cpp — C++ side of the NavEngine parity replay (run.sh): same input, same output format as
// NavEngineReplay.java. Host only, not shipped.
#include "nav_engine.hpp"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace iosmaps::core::nav;
static std::string fmt(double d) { char b[64]; std::snprintf(b, sizeof b, "%.17g", d); return b; }
static std::string tf(bool b) { return b ? "true" : "false"; }
static std::string line(const Status& s) {
    return s.note + "|" + tf(s.onRoute) + "|" + tf(s.offRoute) + "|" + tf(s.wantsReroute) + "|" + tf(s.arrived) + "|" + tf(s.projecting) + "|" +
           tf(s.goodMatch) + "|" + std::to_string(s.step) + "|" + std::to_string(s.misses) + "|" + fmt(s.toManeuver) + "|" + fmt(s.remaining) + "|" +
           fmt(s.remainingSec) + "|" + fmt(s.along) + "|" + fmt(s.lat) + "|" + fmt(s.lng) + "|" + fmt(s.course) + "|" + fmt(s.distanceFromRoute) +
           "|" + fmt(s.speed);
}
int main(int, char** argv) {
    std::ifstream r(argv[1]);
    int n; r >> n; std::vector<std::array<double, 2>> pl(static_cast<std::size_t>(n));
    for (auto& p : pl) r >> p[0] >> p[1];
    int s; r >> s; const auto ns = static_cast<std::size_t>(s); std::vector<int> end(ns), sec(ns); std::vector<double> dist(ns);
    for (int i = 0; i < s; ++i) r >> end[std::size_t(i)] >> dist[std::size_t(i)] >> sec[std::size_t(i)];
    std::string word, rest; r >> word; std::getline(r, rest);
    std::optional<Arrival> arr;
    if (rest.find("none") == std::string::npos) {
        Arrival a; std::istringstream h(rest); int np, nb; h >> a.endOfRouteDistance >> a.gateDistance >> np >> nb;
        for (int i = 0; i < np; ++i) { std::array<double, 3> p; r >> p[0] >> p[1] >> p[2]; a.points.push_back(p); }
        for (int i = 0; i < nb; ++i) { std::array<double, 5> b; r >> b[0] >> b[1] >> b[2] >> b[3] >> b[4]; a.boxes.push_back(b); }
        arr = a;
    }
    NavEngine e(pl, end, dist, sec, arr, 0);
    std::cout << "total|" << fmt(e.totalMeters()) << "|" << e.stepCount() << "\n";
    std::ifstream ev(argv[2]);
    for (std::string l; std::getline(ev, l);) {
        std::istringstream in(l); std::string k; in >> k;
        if (k == "T") { long long t; in >> t; auto st = e.onTick(t); std::cout << (st ? line(*st) : "null") << "\n"; continue; }
        Fix f; long long t; in >> f.lat >> f.lng >> f.accuracy >> f.course >> f.courseAccuracy >> f.speed >> t; f.timeMs = t;
        const Status st = e.onFix(f); std::cout << line(st) << "\n";
        if (st.wantsReroute) { e.noteReroute(f); std::cout << "noted\n"; }
    }
}
