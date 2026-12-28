#pragma once
// Purpose: port RoadLabelPath and LabelCollisionGrid without a managed per-frame geometry copy.
// Invocation: Vulkan text preparation for an actual camera/content change. Contract: pixel-space input,
// iOS24B156 chord+three-tangent direction; off-path rejection and0.8/0.6 bend gate; strict box overlap.
// Verification: Actions native path/collision fixture and real tour; no font shaping or tile mutation here.
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
namespace iosmaps::core {
struct Letter { float x, y, tx, ty; };
inline bool roadLetters(const std::vector<std::array<float,2>>& path, const std::vector<float>& cuts,
                        float scale, std::vector<Letter>& letters,float fraction=0.5f) {
    letters.clear();
    if (path.size() < 2 || cuts.size() < 2) return false;
    std::vector<float> cum(path.size());
    for (std::size_t i = 1; i < path.size(); ++i) cum[i] = cum[i-1] + std::hypot(path[i][0]-path[i-1][0],path[i][1]-path[i-1][1]);
    const float width = cuts.back()*scale, mid = cum.back()*fraction, start = mid-width/2, end = mid+width/2;
    if (!(width > 0) || start < 0 || end > cum.back()) return false;
    auto sample = [&](float distance) {
        // Purpose: avoid rescanning the road prefix for every glyph during map layout.
        // Invocation: start/mid/end and glyph samples on the existing cumulative-distance vector.
        // Contract: nondecreasing finite distances; upper_bound skips equal-distance plateaus exactly
        // like the former <= walk. Exclude the final endpoint and retain its zero-length backtrack.
        // Visual: identical positions, tangents, reading direction and bend/off-path rejection.
        // Verification: content_check compares every output bit on real roads and degenerate endpoints.
        std::size_t k = std::size_t(std::upper_bound(cum.begin()+1,cum.end()-1,distance)-cum.begin()-1);
        while (k && cum[k+1] == cum[k]) --k;
        const float len = cum[k+1]-cum[k];
        if (!(len > 0)) return Letter{path[k][0],path[k][1],0,0};
        const float t = (distance-cum[k])/len, dx = path[k+1][0]-path[k][0], dy = path[k+1][1]-path[k][1];
        return Letter{path[k][0]+dx*t,path[k][1]+dy*t,dx/len,dy/len};
    };
    const auto a=sample(start), b=sample(mid), c=sample(end);
    const float chord=std::hypot(c.x-a.x,c.y-a.y);
    if (!(chord > 0)) return false;
    const float dx=a.tx+b.tx+c.tx+3*(c.x-a.x)/chord, dy=a.ty+b.ty+c.ty+3*(c.y-a.y)/chord;
    if (dx == 0 && dy == 0) return false;
    const bool reverse=dx < 0 || (std::abs(dx) < 0.01f && dy > 0);
    float minDot=1;
    for (std::size_t i=0;i+1<cuts.size();++i) {
        const float d=(cuts[i]+cuts[i+1])*scale/2;
        auto p=sample(reverse ? end-d : start+d);
        if (reverse) { p.tx=-p.tx;p.ty=-p.ty; }
        if (!letters.empty()) minDot=std::min(minDot,p.tx*letters.back().tx+p.ty*letters.back().ty);
        letters.push_back(p);
    }
    return std::clamp(minDot,0.f,1.f) >= (letters.size() <= 3 ? 0.8f : 0.6f);
}
// The point of a road line nearest to (x, y): how far along the line (0..1), how far away, and the line's length, in pixels.
struct RoadSpot { float fraction=0, away=0, length=0; };
inline RoadSpot nearestOnRoad(const std::vector<std::array<float,2>>& path,float x,float y) {
    RoadSpot out;float best=-1,at=0;
    for(std::size_t i=1;i<path.size();++i){
        const float dx=path[i][0]-path[i-1][0],dy=path[i][1]-path[i-1][1],len=std::hypot(dx,dy);
        const float t=len>0?std::clamp(((x-path[i-1][0])*dx+(y-path[i-1][1])*dy)/(len*len),0.f,1.f):0;
        const float away=std::hypot(path[i-1][0]+dx*t-x,path[i-1][1]+dy*t-y);
        if(best<0||away<best){best=away;at=out.length+len*t;}
        out.length+=len;
    }
    out.away=best<0?0:best;out.fraction=out.length>0?at/out.length:0;
    return out;
}
// Where the name of a street, or its signs, may stand on its line, best place first (0..1 of the line). APPLE: LineLabelPlacer::doUpdatePositions
// (VectorKit 24B156 0x1b727d4d0): one place per `repeat` + the length of the name, rounded down to a power of two; the middle first, then the
// quarters, the eighths. A line for one or two gets its middle and a place `edge` from either end. With the middle alone nearly every name was
// gone close up, where a line is far longer than the screen (owner 2026-12-25). OURS: names keep their own length, Apple estimates it from the
// number of letters. All lengths in one unit. Verification: hostcheck/label_keep_check.cpp.
inline constexpr float kNameRepeat=300, kNameEdge=10;   // points
inline void roadSpots(float length,float name,float repeat,float edge,std::vector<float>& out) {
    out.assign(1,0.5f);
    if(!(length>0)||!(repeat+name>0))return;
    const int n=int(std::min(length/(repeat+name),4096.f));
    int k=0;for(int b=1;b<=n;b*=2)k=b;
    if(n>=1&&repeat+name+edge<length/2){out.push_back((edge+name/2)/length);out.push_back(1-(edge+name/2)/length);}
    if(k>2)for(int step=k/4;step>=1;step/=2)for(int i=step;i<k;i+=2*step)out.push_back(float(i)/float(k));
}
// Where the arrows of a one way street stand (0..1 of the line, points). APPLE: LineLabelPlacer::doUpdatePositions 0x1b727d4d0: a street whose
// name fits has the name in the middle and an arrow near either end, if half the name, two arrows and the edge fit in half the line; a street
// without a name, or too short for it, has arrows where names would stand, `every` apart. An arrow counts as 15 points (0x1b6a37994).
inline constexpr float kArrowWide=15;
inline void arrowSpots(float length,float name,float every,std::vector<float>& out) {
    out.clear();if(!(length>0))return;
    if(name>0&&name<=length){if(name/2+2*kArrowWide+kNameEdge<length/2){const float at=(kNameEdge+kArrowWide/2)/length;out={at,1-at};}return;}
    if(length>=kArrowWide)roadSpots(length,kArrowWide,every,kNameEdge,out);
}
// The point at that fraction of a road line. A name's kept place is the middle of its TEXT: keeping its middle letter instead moved a name of
// an even number of letters by half a letter at every layout (owner 2026-12-24 "they go back and forth really fast").
inline std::array<float,2> pointOnRoad(const std::vector<std::array<float,2>>& path,float fraction) {
    float total=0;for(std::size_t i=1;i<path.size();++i)total+=std::hypot(path[i][0]-path[i-1][0],path[i][1]-path[i-1][1]);
    float left=total*fraction;
    for(std::size_t i=1;i<path.size();++i){
        const float dx=path[i][0]-path[i-1][0],dy=path[i][1]-path[i-1][1],len=std::hypot(dx,dy);
        if(len>0&&left<=len)return {path[i-1][0]+dx*left/len,path[i-1][1]+dy*left/len};
        left-=len;
    }
    return path.empty()?std::array<float,2>{}:path.back();
}
// Purpose: draw a label that was laid out for an older picture (pixels ow x oh) in this one (w x h): its anchor goes from (ax, ay) to
// (bx, by) and it turns by `angle` around it, at the same size. Result: clip = m * old clip + t, m row by row.
// Invocation: VkLabels::draw for street names on a turned or tilted map. Verification: hostcheck/label_keep_check.cpp.
struct LabelMove { float m[4], t[2]; };
inline LabelMove moveLabel(float ax,float ay,float bx,float by,float angle,float ow,float oh,float w,float h) {
    const float c=std::cos(angle),s=std::sin(angle),x=ow/2-ax,y=oh/2-ay;
    return {{c*ow/w,-s*oh/w,s*ow/h,c*oh/h},{2*(bx+c*x-s*y)/w-1,2*(by+s*x+c*y)/h-1}};
}
class LabelCollision {
    using Box=std::array<float,4>;
    std::vector<Box> boxes_;
    std::vector<std::vector<std::size_t>> cells_;
    float cell_=1;int columns_=1, rows_=1;
    int col(float x) const { return std::clamp(static_cast<int>(std::floor(x/cell_)),0,columns_-1); }
    int row(float y) const { return std::clamp(static_cast<int>(std::floor(y/cell_)),0,rows_-1); }
public:
    void reset(float height,int width,int tall) {
        cell_=std::max(std::max(width,tall)/64.f,std::max(1.f,height*4));
        columns_=std::max(1,static_cast<int>(std::ceil(width/cell_))); rows_=std::max(1,static_cast<int>(std::ceil(tall/cell_)));
        boxes_.clear();cells_.resize(columns_*rows_);for(auto& c:cells_)c.clear();
    }
    // Purpose: reject already blocked labels before raster requests. Invocation: glyph preparation.
    // Contract: same strict overlap query as admission, without changing priority or reserving cells.
    // Verification: existing Actions collision fixture and real label tour.
    bool overlaps(const Box& box) const {
        for(int y=row(box[1]);y<=row(box[3]);++y)for(int x=col(box[0]);x<=col(box[2]);++x)
            for(auto i:cells_[y*columns_+x]) { const auto& b=boxes_[i];if(box[0]<b[2]&&b[0]<box[2]&&box[1]<b[3]&&b[1]<box[3])return true; }
        return false;
    }
    bool admit(const Box& box) {
        if(overlaps(box))return false;
        const auto i=boxes_.size();boxes_.push_back(box);
        for(int y=row(box[1]);y<=row(box[3]);++y)for(int x=col(box[0]);x<=col(box[2]);++x)cells_[y*columns_+x].push_back(i);
        return true;
    }
};
}
