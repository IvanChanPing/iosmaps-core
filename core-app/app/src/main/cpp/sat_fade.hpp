#pragma once
// sat_fade: satellite photos change with a fade when another zoom level (or the sharper photo of the same square) takes over
// (owner 2026-12-25 "Nee to fad"). The iPhone has no such fade: its RasterRenderLayer draws every photo solid. The time is the street map's.
// The new photo is drawn solid at once and the old one stays ON TOP and fades out, so the grey behind the map never shows. An old photo
// waits, solid, while a square under it has no photo at all yet. Photos over nothing (first picture, new edge while moving) appear at once.
// Invocation: VkRenderer::setSatelliteDraws (new plan), drawTiles (advance, draw). Verification: hostcheck/sat_fade_check.cpp.
#include "tile_fade.hpp"
#include <algorithm>
#include <vector>
namespace iosmaps::core {
template<class Plan> class SatFades {   // Plan has geom (the square) and tex (the photo in it)
public:
    static constexpr float kSeconds = .5f;
    static constexpr int kFirstPole = 64;      // keys from here on are pole photos (ground::kPoleKeyBase + face), not map squares
    static constexpr std::size_t kMost = 64;   // old photos kept during a fast zoom; the oldest go first
    struct Old { Plan plan; float alpha = 1; };
    void set(std::vector<Plan> plan, std::vector<TileKey> holes) {
        const auto same = [](const Plan& a, const Plan& b) { return a.geom == b.geom && a.tex == b.tex; };
        const auto touches = [&](const TileKey& k) {
            return std::any_of(plan.begin(), plan.end(), [&](const Plan& p) { return meet(k, p.geom); }) || covers(holes, k);
        };
        if (old_.empty()) begun_ = true;
        old_.erase(std::remove_if(old_.begin(), old_.end(), [&](const Old& o) { return !touches(o.plan.geom); }), old_.end());
        for (const auto& p : now_)
            if (std::none_of(plan.begin(), plan.end(), [&](const Plan& n) { return same(n, p); }) && touches(p.geom)) old_.push_back({p, 1});
        if (old_.size() > kMost) old_.erase(old_.begin(), old_.end() - std::ptrdiff_t(kMost));
        now_ = std::move(plan); holes_ = std::move(holes);
    }
    void advance(double dt) {
        const float step = float(std::min(dt, begun_ ? 1 / 60. : .1)) / kSeconds;   // the first picture after a rest must not eat the fade
        begun_ = false;
        for (auto& o : old_) if (!covers(holes_, o.plan.geom)) o.alpha -= step;
        old_.erase(std::remove_if(old_.begin(), old_.end(), [](const Old& o) { return o.alpha <= 0; }), old_.end());
    }
    bool active() const { return std::any_of(old_.begin(), old_.end(), [&](const Old& o) { return !covers(holes_, o.plan.geom); }); }
    void clear() { now_.clear(); old_.clear(); holes_.clear(); }
    std::size_t leaving() const { return old_.size(); }
    // Bottom to top: the photos of now, then the ones that leave, the oldest on top.
    template<class F> void each(F&& f) const {
        for (const auto& p : now_) f(p, 1.f);
        for (auto o = old_.rbegin(); o != old_.rend(); ++o) f(o->plan, o->alpha);
    }
private:
    static bool meet(const TileKey& a, const TileKey& b) {
        return a.z >= kFirstPole || b.z >= kFirstPole ? a == b : tileContains(a, b) || tileContains(b, a);
    }
    static bool covers(const std::vector<TileKey>& holes, const TileKey& k) {
        return std::any_of(holes.begin(), holes.end(), [&](const TileKey& h) { return meet(h, k); });
    }
    std::vector<Plan> now_;
    std::vector<Old> old_;
    std::vector<TileKey> holes_;
    bool begun_ = false;
};
}  // namespace iosmaps::core
