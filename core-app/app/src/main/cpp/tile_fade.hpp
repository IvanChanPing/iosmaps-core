#pragma once
// Purpose: retain the actual presented world pieces beneath joint source-family fades in either zoom direction.
// Invocation: select on scene changes or while holding, advance on acquired frames, snapshot shown_ only after successful present.
// Contract: coverage_plan owns resource lookup. This class retains chosen geometry and may defer replacement during fast zoom.
// Selection can allocate; advance changes progress/transforms without rebuilding or uploading source meshes.
// Owner 2026-12-24 ("every road and change on zoom in or out should fade"; iOS has no such fade): a new tile fades in over the pieces it
// replaces during the first half of kSeconds, the old ones fade out during the second half, so what both show never gets paler half way.
// See-through paint would get darker while both show, so it changes places over the whole time (opacityThin). Labels fade on their own.
// Verification: Actions production transition fixture and presented midpoint/count/elapsed receipts.
#include "camera.hpp"
#include "fade_state.hpp"
#include <vector>
#include <limits>
#include <numeric>
namespace iosmaps::core {
inline bool tileContains(const TileKey& outer,const TileKey& inner){
    return outer.z<=inner.z&&(inner.x>>(inner.z-outer.z))==outer.x&&(inner.y>>(inner.z-outer.z))==outer.y;
}
// Purpose: draw a big tile once instead of once per map square it stands in (owner 2026-12-24 "check for lag"). The graphics chip runs a tile's
// whole geometry for every piece, whatever its clip: on the phone 60+ pieces gave a picture over 16.7 ms in 9 of 10 seconds, under 15 in 1 of 7.
// Invocation: VkRenderer::drawTiles, each frame, after the fades. Contract: pieces of one tile with the same opacities and stage become one with
// (pieces that have faded in completely also when their stages differ: on a trip squares keep coming in, and 250 tiles had grown to 1000 pieces, 14 ms
// of preparing instead of 3; phone log of build 193. What they show is on top of the others as before: they take the place of the last one),
// the square around them, only where every other square in use inside it is one of theirs, so no square shows a tile it did not show before
// (a square nothing is drawn in may, that is off screen). Else the first piece keeps its place in the order. Verification: hostcheck/fade_check.cpp.
template<class Item> void joinPieces(std::vector<Item>& items,const CameraState& camera){
    std::vector<TileKey> cells;cells.reserve(items.size());
    for(const auto& item:items)cells.push_back(item.region);
    std::sort(cells.begin(),cells.end());cells.erase(std::unique(cells.begin(),cells.end()),cells.end());
    std::vector<std::size_t> own,order(items.size());std::vector<bool> gone(items.size());
    std::iota(order.begin(),order.end(),std::size_t{0});   // the pieces of a tile next to each other, in their own order
    std::sort(order.begin(),order.end(),[&](std::size_t a,std::size_t b){return items[a].id==items[b].id?a<b:items[a].id<items[b].id;});
    const auto settled=[](const Item& item){return item.opacity==1&&item.opacityThin==1&&!item.leaving;};
    for(std::size_t at=0;at<order.size();++at){
        const auto i=order[at];
        if(gone[i])continue;
        own.assign(1,i);
        for(std::size_t next=at+1;next<order.size()&&items[order[next]].id==items[i].id;++next){const auto j=order[next];
            if(!gone[j]&&items[j].opacity==items[i].opacity&&items[j].opacityThin==items[i].opacityThin&&items[j].leaving==items[i].leaving&&
                (items[j].paintStage==items[i].paintStage||settled(items[i])))own.push_back(j);}
        if(own.size()<2)continue;
        const auto join=[&](auto&& self,const TileKey& square,const std::vector<std::size_t>& pieces)->void{
            if(pieces.size()<2)return;
            const bool free=std::all_of(cells.begin(),cells.end(),[&](const TileKey& cell){return !(tileContains(square,cell)||tileContains(cell,square))||
                std::any_of(pieces.begin(),pieces.end(),[&](std::size_t p){return tileContains(items[p].region,cell);});});
            if(free){
                const auto stays=items[pieces.front()].paintStage==items[pieces.back()].paintStage?pieces.front():pieces.back();
                items[stays].region=square;tileScreenRect(camera,square,items[stays].rect);
                for(const auto p:pieces)if(p!=stays)gone[p]=true;
                return;
            }
            for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x){
                const TileKey quarter{square.z+1,square.x*2+x,square.y*2+y};std::vector<std::size_t> inside;
                for(const auto p:pieces)if(tileContains(quarter,items[p].region))inside.push_back(p);
                self(self,quarter,inside);}
        };
        TileKey square=items[i].region;
        for(const auto p:own)while(!tileContains(square,items[p].region))square=square.parent();
        join(join,square,own);
    }
    std::size_t kept=0;
    for(std::size_t i=0;i<items.size();++i)if(!gone[i]){if(kept!=i)items[kept]=items[i];++kept;}
    items.resize(kept);
}
// Can this square be on screen? An old piece that is not is dropped at once instead of fading out (else pieces would pile up while the map moves).
// The flat rectangle knows no turn and no tilt: in the corners of a turned map it dropped pieces that were still in sight, and bare land stood
// there until the new ones had faded in (owner 2026-12-25 "same triangle thing underneath the roa"; measured with tools-notes/hostmap).
// Never says no to a square that is in sight; may say yes to one a little outside. Verification: hostcheck/fade_check.cpp.
// viewReach: how far the ground in sight reaches from the middle of the screen, in pixels east-west and north-south, on the safe side.
inline void viewReach(const CameraState& camera,double& x,double& y){
    const double w=camera.widthPx/2,h=camera.groundHeight()/2;
    const double c=std::abs(std::cos(camera.bearing)),s=std::abs(std::sin(camera.bearing));
    x=w*c+h*s;y=w*s+h*c;                    // half the size of the turned screen, measured along the tiles
    if(camera.pitch>0){                            // how far the ground reaches at the top of a tilted screen: half the view angle is 15 degrees
        constexpr double fifteen=0.2617993877991494,steepest=1.4835298641951802;   // 85 degrees: the horizon itself is endless
        const double top=std::min(camera.pitch+fifteen,steepest),eye=std::max(w,h)/std::tan(fifteen);
        x=y=std::hypot(eye*(std::tan(top)-std::tan(std::min<double>(camera.pitch,steepest))),std::max(w,h)*std::cos(camera.pitch)/std::cos(top));}
    // The globe: towards the poles its tiles are drawn smaller than the flat map says, by the cosine of the latitude; from far out it also bends.
    if(camera.zoom<14){const double f=camera.zoom<12?3:std::min(3.0,1.1*std::cosh(3.141592653589793*(1-2*camera.cy)));x*=f;y*=f;}
    x*=1.01;y*=1.01;                               // the round earth: up to 0.13 % more at zoom 14 (fade_check)
}
inline bool pieceInView(const TileKey& key,const CameraState& camera){
    float r[4];tileScreenRect(camera,key,r);double x,y;viewReach(camera,x,y);
    const double w=camera.widthPx/2,half=(double(r[2])-r[0])/2;
    const double dx=std::abs((double(r[0])+r[2])/2-w),dy=std::abs((double(r[1])+r[3])/2-camera.heightPx/2);
    return dx<half+x&&dy<half+y;
}
// An old tile stays in one piece under the new ones and goes when everything on top of it is there; a fast zoom keeps the tiles it has while they
// fill the screen, so the steps in between are not shown (OURS). Until build 200 every old tile was cut along the new ones and each part faded by
// itself: up to 464 pieces in a picture. Also tried: all together once every new tile is there, and one by one without waiting; the owner chose
// this one (2026-12-25 "Keep the standar one"), which also had the fewest late pictures in the phone log.
template<class Item> class TileFades {
    static constexpr std::size_t none=std::numeric_limits<std::size_t>::max();
    struct Group { TileKey family;std::uint64_t revision,stage;double started;float p; };   // p = 0..1 of kSeconds
    struct Paint { Item item;std::size_t group=none,coveredBy=none;float in=1;bool enabled=true;std::size_t coversAt=0,covers=0; };   // in = 0..1 of its own arrival; covers = of an uncut old tile: all groups on top of it, in covers_
    std::vector<Group> groups_;
    std::vector<Item> wanted_,asked_;   // asked_: as the core chose them; wanted_: what of it is shown, with the tiles that are kept for now
    std::vector<std::size_t> covers_;
    bool holding_=false,zoomKnown_=false;
    double speed_=0,zoomBefore_=0,chosenAt_=0;   // speed_: zoom levels a second
    static constexpr double kFast=2,kFar=1.6;   // OURS: levels a second, levels
    std::vector<Paint> paint_,shown_;
    std::uint64_t stage_=0;
    bool haveShown_=false,begun_=false;
    static float arrived(const Paint& old){return old.item.opacity>=1?old.in:old.item.opacity/2;}   // so that a change of mind goes on from what is seen
    static bool same(const Item& a,const Item& b){return a.id==b.id&&a.family==b.family&&a.region==b.region;}
public:
    static constexpr float kSeconds=.5f;
    bool holding()const{return holding_;}
    bool changed(const std::vector<Item>& items)const{
        if(items.size()!=asked_.size())return true;
        for(std::size_t i=0;i<items.size();++i){
            if(!same(items[i],asked_[i]))return true;
        }
        return false;
    }
    bool retains(const typename Item::Identity& id)const{for(const auto& p:paint_)if(p.enabled&&p.item.id==id)return true;return false;}
    // Is every part of the square that is on screen inside one of these pieces?
    static bool filled(const TileKey& square,const std::vector<Item>& pieces,const CameraState& camera){
        bool inside=false;
        for(const auto& p:pieces){if(tileContains(p.region,square))return true;inside|=tileContains(square,p.region);}
        if(!pieceInView(square,camera))return true;
        if(!inside)return false;
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x)if(!filled({square.z+1,square.x*2+x,square.y*2+y},pieces,camera))return false;
        return true;
    }
    // The new squares where the tiles shown now leave a part of the screen empty.
    std::vector<TileKey> open(const std::vector<Item>& items,const CameraState& camera)const{
        std::vector<TileKey> squares,out;
        for(const auto& i:items)if(std::find(squares.begin(),squares.end(),i.region)==squares.end())squares.push_back(i.region);
        for(const auto& s:squares)if(pieceInView(s,camera)&&!filled(s,wanted_,camera))out.push_back(s);
        return out;
    }
    // The tiles shown now, with the new ones only in those squares.
    std::vector<Item> kept(const std::vector<Item>& items,const std::vector<TileKey>& empty,const CameraState& camera)const{
        std::vector<Item> out;
        const auto in=[&](const TileKey& region){return std::any_of(empty.begin(),empty.end(),[&](const auto& s){return tileContains(s,region);});};
        for(const auto& w:wanted_)if(pieceInView(w.region,camera)&&!in(w.region))out.push_back(w);
        for(const auto& i:items)if(in(i.region))out.push_back(i);
        return out;
    }
    // The core's given/asked_ set follows current demand; wanted_ is the display selection after the fast-zoom hold.
    // shown_ is different again: only a successful presentation updates the reversal/retention baseline. Loading continues
    // outside this class. A hold fills newly exposed squares, and an exposed square during zoom-out releases it.
    // Trace these sets with family/revision and source IDs; GPU residency alone does not establish displayed coverage.
    void select(const std::vector<Item>& given,const CameraState& camera,double now,FadeTotals& totals){
        const bool fresh=changed(given);
        if(!fresh&&!holding_)return;
        bool hold=haveShown_&&!wanted_.empty()&&!given.empty()&&given.front().id.revision==wanted_.front().id.revision&&
            std::abs(speed_)>kFast&&std::abs(camera.zoom-chosenAt_)<kFar;
        std::vector<TileKey> empty;
        if(hold){
            empty=open(given,camera);
            // Zooming out the old tiles soon cover only the middle of the screen: with new ones around them, buildings and small streets stood in
            // that spot alone until the zoom stopped (owner 2026-12-25). So they are kept no longer than they fill the screen.
            if(!empty.empty()&&camera.zoom<chosenAt_)hold=false;
            else if(!fresh&&empty.empty())return;
        }
        asked_=given;
        std::vector<Item> items=hold?kept(given,empty,camera):given;
        if(!hold)chosenAt_=camera.zoom;
        holding_=hold;
        if(items.size()==wanted_.size()&&std::equal(items.begin(),items.end(),wanted_.begin(),same))return;
        std::vector<std::size_t> covers;
        std::vector<Group> next;next.reserve(items.size());
        const auto cohort=++stage_;begun_=true;
        for(const auto& item:items){if(std::any_of(next.begin(),next.end(),[&](const auto& g){return g.family==item.family&&g.revision==item.id.revision;}))continue;
            auto old=std::find_if(groups_.begin(),groups_.end(),[&](const auto& g){return g.family==item.family&&g.revision==item.id.revision;});
            const auto member=[&](const Item& candidate){return candidate.family==item.family&&candidate.id.revision==item.id.revision;};
            const auto hasId=[&](const std::vector<Item>& in,const Item& candidate){return std::any_of(in.begin(),in.end(),[&](const auto& value){return member(value)&&value.id==candidate.id;});};
            // Identity-only reuse: clip changes do not restart this group clock. Capture 51942258264, frames 27-29,
            // keeps stage 17 as clips grow from z19 to z18; below, the enlarged pieces restart at in=0 while
            // retained pieces already use this advanced clock for out (old opacity .6, incoming .0667).
            const bool sameSources=std::all_of(items.begin(),items.end(),[&](const auto& value){return !member(value)||hasId(wanted_,value);})&&
                std::all_of(wanted_.begin(),wanted_.end(),[&](const auto& value){return !member(value)||hasId(items,value);});
            if(old!=groups_.end()&&sameSources)next.push_back(*old);
            else {next.push_back({item.family,item.id.revision,cohort,now,0});++totals.tiles;}}
        const auto groupFor=[&](const Item& item){return std::size_t(std::find_if(next.begin(),next.end(),[&](const auto& g){return g.family==item.family&&g.revision==item.id.revision;})-next.begin());};
        std::vector<Paint> nextPaint;
        // Partition retained content only when selection changes. Each piece gets one foreground owner,
        // so completion merely flips enabled; no per-frame splitting, allocation, or geometry work.
        // A part of a source that was on screen goes on as it is; a source that grows over more ground fades in there like a new one.
        // Containment is required here: a same-source child clip cannot seed an enlarged parent clip. Its
        // arrival restarts independently of the identity-only group clock above; trace the two phases separately.
        const auto before=[&](const Item& item)->const Paint*{const Paint* best=nullptr;
            for(const auto& old:shown_)if(old.enabled&&old.item.id==item.id&&tileContains(old.item.region,item.region)&&(!best||arrived(old)>arrived(*best)))best=&old;
            return best;};
        const auto retain=[&](auto&& self,const Paint& old,const TileKey& region)->void{
            if(!pieceInView(region,camera))return;
            std::size_t cover=none;bool subdivide=false;
            for(const auto& item:items){
                if(tileContains(item.region,region)){cover=groupFor(item);break;}
                if(tileContains(region,item.region))subdivide=true;
            }
            if(cover==none&&subdivide){
                for(unsigned y=0;y<2;++y){
                    for(unsigned x=0;x<2;++x){
                        self(self,old,{region.z+1,region.x*2+x,region.y*2+y});
                    }
                }
                return;
            }
            // A source that goes on under a smaller clip or another family is not kept twice.
            if(cover!=none&&
                std::any_of(items.begin(),items.end(),[&](const auto& item){return item.id==old.item.id&&tileContains(item.region,region)&&before(item);}))return;
            if(cover!=none&&next[cover].p>=1)return;
            // Zooming on during a fade: what already goes out under a solid piece does not come back for the next one.
            if(cover!=none&&old.coveredBy!=none&&next[cover].p<=0&&groups_[old.coveredBy].p>=.5f)return;
            Paint p=old;p.covers=0;p.item.region=region;p.group=none;p.coveredBy=cover;p.in=arrived(old);p.enabled=true;
            nextPaint.push_back(p);
        };
        if(haveShown_)for(const auto& old:shown_)if(old.enabled){
            const bool continuing=std::any_of(items.begin(),items.end(),[&](const auto& item){return same(old.item,item);});
            if(continuing)continue;
            // Uncut, unless the same tile goes on in a part of its square or a part of the square has nothing new yet.
            const auto touches=[&](const Item& i){return tileContains(i.region,old.item.region)||tileContains(old.item.region,i.region);};
            if(std::none_of(items.begin(),items.end(),[&](const auto& i){return i.id==old.item.id&&touches(i);})&&
                pieceInView(old.item.region,camera)&&filled(old.item.region,items,camera)){
                const auto at=covers.size();bool waiting=false;
                for(const auto& i:items)if(touches(i)&&pieceInView(i.region,camera)){
                    const auto g=groupFor(i);if(std::find(covers.begin()+std::ptrdiff_t(at),covers.end(),g)==covers.end())covers.push_back(g);
                    waiting|=next[g].p<1;}
                const bool hidden=old.coveredBy!=none&&old.item.opacity<std::min(1.f,2*old.in)-1e-4f;   // going out under a solid piece already: it does not come back
                if(!waiting||hidden){covers.resize(at);continue;}
                Paint p=old;p.group=none;p.coveredBy=covers[at];p.coversAt=at;p.covers=covers.size()-at;p.in=arrived(old);p.enabled=true;
                nextPaint.push_back(p);continue;
            }
            retain(retain,old,old.item.region);
        }
        // The parts of one old tile leave together, so that joinPieces draws them as one.
        for(std::size_t i=0;i<nextPaint.size();++i)if(nextPaint[i].covers){
            const auto id=nextPaint[i].item.id;
            const auto part=[&](std::size_t j){return nextPaint[j].covers&&nextPaint[j].item.id==id;};
            bool first=true;for(std::size_t j=0;j<i&&first;++j)first=!part(j);
            if(!first)continue;
            std::vector<std::size_t> all;
            for(std::size_t j=i;j<nextPaint.size();++j)if(part(j))for(std::size_t c=0;c<nextPaint[j].covers;++c){
                const auto g=covers[nextPaint[j].coversAt+c];if(std::find(all.begin(),all.end(),g)==all.end())all.push_back(g);}
            const auto at=covers.size();covers.insert(covers.end(),all.begin(),all.end());
            for(std::size_t j=i;j<nextPaint.size();++j)if(part(j)){nextPaint[j].coversAt=at;nextPaint[j].covers=all.size();}
        }
        for(auto item:items){const auto group=groupFor(item);item.paintStage=next[group].stage;
            // Fade in only over something: a square that comes on screen while the map moves, or was empty, is there at once.
            const bool over=std::any_of(shown_.begin(),shown_.end(),[&](const auto& s){return s.enabled&&(tileContains(s.item.region,item.region)||tileContains(item.region,s.item.region));});
            const Paint* old=before(item);
            nextPaint.push_back({item,group,none,old?arrived(*old):over?0.f:1.f,true});}
        groups_=std::move(next);paint_=std::move(nextPaint);covers_=std::move(covers);wanted_=std::move(items);
        std::stable_sort(paint_.begin(),paint_.end(),[](const auto& a,const auto& b){return a.item.paintStage<b.item.paintStage;});
        shown_.reserve(paint_.size());
    }
    // The outgoing share is the slowest covering group, so an uncut old tile waits for all its replacements.
    // Solid paint arrives in the first half and leaves in the second; translucent paint uses opacityThin instead.
    // Renderer layer/style/material rules still apply afterwards; these values alone are not final fragment alpha.
    std::size_t advance(const CameraState& camera,double dt){
        if(dt>0){const double rest=std::exp(-30*dt);speed_=zoomKnown_?speed_*rest+(camera.zoom-zoomBefore_)/dt*(1-rest):0;zoomBefore_=camera.zoom;zoomKnown_=true;}
        // The frame that starts a fade may come after a long rest, and a slow frame must not skip it (as LayerFade).
        const float step=float(std::min(dt,begun_?1/60.:.1))/kSeconds;begun_=false;
        std::size_t completed=0;
        for(auto& g:groups_)if(g.p<1){g.p=std::min(1.f,g.p+step);completed+=g.p>=1;}
        for(auto& p:paint_){float out=p.coveredBy==none?0.f:groups_[p.coveredBy].p;
            for(std::size_t c=0;c<p.covers;++c)out=std::min(out,groups_[covers_[p.coversAt+c]].p);
            p.enabled=out<1;
            p.in=std::min(1.f,p.in+step);
            p.item.opacity=std::min(1.f,2*p.in)*std::min(1.f,2-2*out);p.item.opacityThin=p.in*(1-out);p.item.leaving=p.coveredBy!=none;
            tileTransform(camera,p.item.id.key,p.item.transform);tileScreenRect(camera,p.item.region,p.item.rect);p.item.clip=true;}
        return completed;
    }
    template<class Visit> void each(Visit visit)const{for(const auto& p:paint_)if(p.enabled)visit(p.item);}
    float opacity(TileKey,std::uint64_t)const{return 1;}   // names: they fade on their own (label_gpu), never with a tile
    std::size_t active()const{std::size_t count=holding_;for(const auto& g:groups_)count+=g.p<1;for(const auto& p:paint_)count+=p.enabled&&p.in<1;return count;}
    std::size_t size()const{return paint_.size();}
    void presented(){shown_.assign(paint_.begin(),paint_.end());haveShown_=true;}
    // Purpose: forget every kept piece (satellite mode: the core hands no vector items, and an empty selection covers
    // nothing, so select() alone would keep all pre-switch pieces on screen for as long as the mode lasts).
    // Invocation: VkRenderer::drawTiles while satellite mode has an empty selection. Verification: hostcheck/fade_check.cpp.
    void clear(){groups_.clear();wanted_.clear();asked_.clear();covers_.clear();holding_=false;paint_.clear();shown_.clear();haveShown_=false;}
};
} // namespace iosmaps::core
