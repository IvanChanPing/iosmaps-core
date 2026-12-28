// SCRIPTLOOKUP_OK: checks our own mark_fades.hpp; no public tool knows its rules
// Pins, route lines, station dots and traffic icons fade in and out (mark_fades.hpp).
#include "mark_fades.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace iosmaps::core;
struct Pin { int image; double at; float scale = 1; };
static void require(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
int main() {
    MarkFades<Pin> f; const auto same = [](const Pin& a, const Pin& b) { return a.image == b.image && a.at == b.at; }; const auto own = [](const Pin& p) { return p.scale != 1; };
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
    f.update({{1, {5, 10}}}, 0, same, own);
    require(f.items().size() == 1 && f.items()[0].at(0) == 0 && near(f.items()[0].at(.125), .5f) && f.items()[0].at(.25) == 1, "a pin does not fade in");
    require(f.step(.1) && !f.step(.3), "a finished fade keeps drawing");
    f.update({{1, {5, 11}}}, 1, same, own); require(f.items()[0].at(1) == 1 && f.items()[0].state.at == 11 && !f.step(1), "a pin that moves fades again");
    f.update({{2, {5, 11}}}, 2, same, own); require(f.items().size() == 1 && f.items()[0].at(2) == 1, "the same pin under a new number fades again");
    f.update({}, 3, same, own); require(f.items().size() == 1 && near(f.items()[0].at(3.125), .5f), "a pin that goes does not fade out");
    f.update({{2, {5, 11}}}, 3.125, same, own); require(near(f.items()[0].at(3.125), .5f) && f.items()[0].at(3.375) == 1, "a change of mind jumps");
    f.update({{3, {6, 12}}}, 4, same, own); require(f.items().size() == 2 && f.items()[0].id == 2 && f.items()[1].id == 3, "the old pin does not lie under the new one");
    require(f.step(4.1) && f.items().size() == 2 && !f.step(4.3) && f.items().size() == 1, "a pin that went stays");
    f.update({{3, {6, 12}}, {4, {7, 1, .2f}}}, 5, same, own); require(f.items()[1].at(5) == 1, "a pin with its own animation got a second fade");
    f.update({{3, {6, 12}}}, 6, same, own); require(f.items().size() == 1, "a pin with its own animation left a ghost");
    std::cout << "marks fade in and out\n";
}
