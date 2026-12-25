#pragma once
// Purpose: what stands on the map by itself (app pins, route lines, station dots, traffic icons) fades in and out instead of popping
// (owner 2026-12-25 "Do the fad for everyth"). OURS: 0.25 s, the length the location dot uses too (navcam/src/puck.rs).
// Invocation: core.cpp render thread; update() with everything there is now, step() every picture. Contract: something that went keeps its last
// state until it is gone; a change of mind goes on from what is seen; a new number for the same thing at the same place does not fade again;
// something the app animates itself (own) gets no second fade. Gone ones come first, so they lie under what replaces them.
// Verification: hostcheck/mark_fades_check.cpp, tools-notes/appears (pops).
#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>
namespace iosmaps::core {
template <class State> class MarkFades {
public:
    static constexpr double kSeconds = .25;
    struct Item {
        std::int64_t id; State state; float from = 1, to = 1; double start = -1e9;
        float at(double now) const { return from + (to - from) * float(std::clamp((now - start) / kSeconds, 0.0, 1.0)); }
        bool moving(double now) const { return from != to && now - start < kSeconds; }
    };
    const std::vector<Item>& items() const { return items_; }
    template <class Same, class Own> void update(std::vector<std::pair<std::int64_t, State>> now, double t, const Same& same, const Own& own) {
        std::map<std::int64_t, Item*> old;
        for (auto& i : items_) old.emplace(i.id, &i);
        std::map<std::int64_t, bool> here;
        for (const auto& n : now) here[n.first] = true;
        std::vector<Item*> gone;
        for (auto& i : items_) if (!here.count(i.id)) gone.push_back(&i);
        std::vector<Item> next, live;
        live.reserve(now.size());
        std::vector<Item*> taken;
        for (auto& [id, state] : now) {
            Item n{id, std::move(state)};
            Item* before = nullptr;
            if (const auto at = old.find(id); at != old.end()) before = at->second;
            else for (auto* g : gone) if (std::find(taken.begin(), taken.end(), g) == taken.end() && same(g->state, n.state)) { before = g; taken.push_back(g); break; }
            if (before) {
                n.from = before->from; n.to = before->to; n.start = before->start;
                if (n.to < 1) { n.from = before->at(t); n.to = 1; n.start = t; }
            } else if (!own(n.state)) { n.from = 0; n.to = 1; n.start = t; }
            live.push_back(std::move(n));
        }
        for (auto* g : gone) {
            if (std::find(taken.begin(), taken.end(), g) != taken.end() || own(g->state)) continue;
            if (g->to > 0) { g->from = g->at(t); g->to = 0; g->start = t; }
            if (g->at(t) > 0) next.push_back(std::move(*g));
        }
        for (auto& l : live) next.push_back(std::move(l));
        items_ = std::move(next);
    }
    template <class Less> void sort(const Less& less) { std::stable_sort(items_.begin(), items_.end(), [&](const Item& a, const Item& b) { return less(a.state, b.state); }); }
    // Drops what is gone; true = the next picture looks different.
    bool step(double t) {
        items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const Item& i) { return i.to <= 0 && !i.moving(t); }), items_.end());
        return std::any_of(items_.begin(), items_.end(), [&](const Item& i) { return i.moving(t); });
    }
private:
    std::vector<Item> items_;
};
}  // namespace iosmaps::core
