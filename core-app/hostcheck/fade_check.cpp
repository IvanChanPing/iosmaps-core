// Purpose: exercise the actual native fade/retention owners, including interrupted bidirectional selection.
// Invocation: Actions only; no alternate renderer, generated pixels or fake platform API.
// Contract: production p clamps/easing/cutoff and exact previously-presented source identities/regions.
// Verification: assertions below; shader/pixel presentation is covered by the real Android tour receipts/images.
#include "tile_fade.hpp"
#include "globe.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <tuple>
using namespace iosmaps::core;
struct Item {
    struct Identity { TileKey key;std::uint64_t revision=1;bool operator==(const Identity& o)const{return key==o.key&&revision==o.revision;}
        bool operator<(const Identity& o)const{return revision!=o.revision?revision<o.revision:key<o.key;} };
    Identity id;TileKey family,region;float opacity=1,opacityThin=1;std::uint64_t paintStage=0;bool leaving=false;float transform[4]{},rect[4]{};bool clip=true;
};
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
Item source(TileKey key){Item item;item.id.key=item.family=item.region=key;return item;}
int main(){try{
    FadeTotals totals;LabelFade label;label.advance(0,16,totals);
    require(std::abs(label.p-.1f)<.0001f&&std::abs(label.alpha-.19f)<.0001f,"native show floor/QuadOut");
    // Keep this reversal above sqrt(.1), otherwise the native hide-completion snap is the result.
    label.advance(.12,16,totals);const auto progress=label.p;
    label.target(false,16,0,totals);label.advance(0,16,totals);
    require(label.p==progress&&std::abs(label.alpha-progress*progress)<.0001f,"hide reversal restarted progress");
    label.target(true,16,.12,totals);label.advance(0,16,totals);
    require(label.p==progress&&label.state==LabelFade::State::Showing,"show reversal restarted progress");
    label.advance(.4,16,totals);require(label.p==1&&label.alpha==1&&!label.active(),"show snap completion");
    LabelFade terminal;terminal.advance(.08,16,totals);terminal.target(false,16,0,totals);terminal.advance(0,16,totals);
    require(terminal.p==0&&terminal.alpha==0&&terminal.state==LabelFade::State::Hidden,"hide alpha threshold did not snap progress to zero");
    LabelFade nearEnd;nearEnd.advance(.24,16,totals);
    require(nearEnd.p==1&&nearEnd.alpha==1,"show alpha threshold did not snap progress to one");
    nearEnd.target(false,16,0,totals);nearEnd.advance(0,16,totals);
    require(std::abs(nearEnd.p-.9f)<.0001f&&std::abs(nearEnd.alpha-.81f)<.0001f,"visible-to-hide progress clamp");
    label.target(false,16,1,totals);label.advance(0,16.399f,totals);require(label.state==LabelFade::State::Hiding,"zoom cutoff early");
    label.advance(0,16.401f,totals);require(label.alpha==0&&totals.zoomCuts==1,"own-zoom cutoff");
    CameraState camera;camera.zoom=4;camera.widthPx=camera.heightPx=1024;
    const TileKey parent{3,4,4},child{4,8,8};camera.cx=4.5/8;camera.cy=4.5/8;
    // A turned map: whatever lies under any point of the screen is in view, whichever way it is turned; what is far away is not.
    for(const double turn:{0.,.2,-.35,.785,1.5707,2.5,-3.1})for(const double way:{1.,-1.}){
        CameraState t;t.zoom=18.05;t.widthPx=540;t.heightPx=1188;t.cx=.3;t.cy=.4;t.bearing=turn;
        for(int gx=0;gx<=8;++gx)for(int gy=0;gy<=8;++gy){
            const double px=(gx/8.-.5)*539,py=(gy/8.-.5)*1187,co=std::cos(turn*way),si=std::sin(turn*way),n=std::exp2(17);
            const double wx=t.cx+(px*co-py*si)/t.pixelsPerWorld(),wy=t.cy+(px*si+py*co)/t.pixelsPerWorld();
            require(pieceInView({17,std::uint32_t(wx*n),std::uint32_t(wy*n)},t),"a piece in sight on a turned map was dropped");}
        require(!pieceInView({17,std::uint32_t(t.cx*std::exp2(17))+9,std::uint32_t(t.cy*std::exp2(17))},t),"a piece far off screen was kept");}
    // Zoomed out the map is the globe: everything seen lies within viewReach there too (it was three times too wide up to zoom 14).
    {double most=0;for(const double z:{12.,12.6,13.3,13.99,14.,14.7})for(const double y:{.5,.42,.37,.3,.25,.62,.72})for(const double turn:{0.,.6,1.57,2.8})for(const double tilt:{0.,.4,.8,1.1}){
        CameraState t;t.zoom=z;t.widthPx=1080;t.heightPx=2376;t.density=3;t.cx=.3;t.cy=y;t.bearing=turn;t.pitch=tilt;
        const auto view=globe::makeView(t.cx,t.cy,t.zoom,t.widthPx,t.heightPx,t.density,t.bearing,t.pitch);double rx,ry;viewReach(t,rx,ry);
        for(int gx=0;gx<=8;++gx)for(int gy=0;gy<=16;++gy){double wx,wy;if(!globe::groundPoint(view,float(gx*1080/8.),float(gy*2376/16.),wx,wy))continue;
            const double k=std::max(std::abs(wx-t.cx)*t.pixelsPerWorld()/rx,std::abs(wy-t.cy)*t.pixelsPerWorld()/ry);
            if(k>most){most=k;std::cout<<"reach used "<<k<<" zoom "<<z<<" y "<<y<<" turn "<<turn<<" tilt "<<tilt<<"\n";}}}
     require(most<=1,"the map in sight reaches further than viewReach says");}
    TileFades<Item> tiles;auto coarse=source(parent),fine=source(child);
    tiles.select({coarse},camera,0,totals);tiles.advance(camera,.5);tiles.presented();
    const auto count=totals.tiles;tiles.select({coarse},camera,.6,totals);require(totals.tiles==count,"identical reupload restarted fade");
    // Owner 2026-12-24: the new tile comes in over the old one, then the old one goes; what both show is never paler than one full layer.
    const auto run=[&](TileFades<Item>& t,const TileKey& in,const TileKey& out,const char* what){
        float last=0;int frames=0;
        for(;t.active()||!frames;++frames){t.advance(camera,1/60.);float a=0,b=0;
            t.each([&](const Item& i){if(!tileContains(i.region,child))return;if(i.id.key==in)a=std::max(a,i.opacity);if(i.id.key==out)b=std::max(b,i.opacity);});
            require(a>=last-1e-5f&&a-last<.09f,what);require(std::max(a,b)>.9999f,what);last=a;t.presented();require(frames<60,what);}
        require(frames>=28&&frames<=32,"a tile fade is not half a second");};
    tiles.advance(camera,.5);tiles.presented();
    tiles.select({fine},camera,1,totals);run(tiles,child,parent,"zoom in jumped or let the background through");
    unsigned left=0;tiles.each([&](const Item& i){left+=i.id.key==parent&&tileContains(i.region,child);});require(!left,"old tile stayed after the fade");
    tiles.select({coarse},camera,1.3,totals);run(tiles,parent,child,"zoom out jumped or let the background through");
    // Changing direction half way goes on from what is seen.
    tiles.select({fine},camera,2,totals);for(int i=0;i<8;++i)tiles.advance(camera,1/60.);tiles.presented();
    float seen=0;tiles.each([&](const Item& i){if(i.id.key==child)seen=i.opacity;});
    tiles.select({coarse},camera,2.2,totals);tiles.advance(camera,1/60.);float now=0;bool whole=false;
    tiles.each([&](const Item& i){if(i.id.key==child)now=i.opacity;whole|=i.id.key==parent&&i.region==child&&i.opacity==1;});
    require(whole&&std::abs(now-seen)<.09f,"a change of direction jumped");
    // Continuing a still-fading parent under a split clip must not submit that parent twice there.
    TileFades<Item> split;split.select({coarse},camera,0,totals);split.advance(camera,1/60.);split.presented();
    auto remaining=coarse;remaining.region={4,9,8};split.select({remaining,fine},camera,.25,totals);split.advance(camera,1/60.);
    unsigned retainedCopies=0;split.each([&](const Item& item){if(item.id.key==parent&&item.region==remaining.region)++retainedCopies;});
    require(retainedCopies==1,"continued parent duplicated inside split clip");
    // A changed member set (3D source arrival) is a new joint family even when base IDs are unchanged.
    TileFades<Item> changed;changed.select({coarse},camera,0,totals);changed.advance(camera,.5);changed.presented();
    auto building=fine;building.family=parent;
    changed.select({coarse,building},camera,1,totals);changed.advance(camera,1/60.);
    bool base=false;changed.each([&](const Item& item){base|=item.id.key==parent&&item.opacity==1;});
    require(base,"changed family blanked its unchanged base layer");
    // Satellite mode: an empty selection keeps every presented piece (nothing covers it); the renderer then clears the
    // owner so no map piece stays over the opaque imagery (emulator run 50212806964), and the map returns fresh after.
    TileFades<Item> satellite;satellite.select({coarse},camera,0,totals);satellite.advance(camera,0);satellite.presented();
    satellite.select({},camera,1,totals);satellite.advance(camera,1);
    unsigned kept=0;satellite.each([&](const Item&){++kept;});require(kept==1,"empty selection no longer keeps the presented piece");
    satellite.clear();satellite.advance(camera,1);kept=0;satellite.each([&](const Item&){++kept;});
    require(kept==0&&satellite.size()==0,"clear() left a map piece over the satellite imagery");satellite.presented();
    satellite.select({coarse},camera,2,totals);satellite.advance(camera,2);kept=0;
    satellite.each([&](const Item& item){kept+=item.id.key==parent&&item.opacity==1;});require(kept==1,"map did not return after clear()");
    // Moving the map: a square that comes in at the edge has nothing under it, so it is there at once instead of showing the background.
    TileFades<Item> pan;auto west=source({3,4,4}),east=west;west.region=west.family={4,8,8};east.region=east.family={4,9,8};
    pan.select({west},camera,0,totals);pan.advance(camera,1/60.);pan.presented();
    pan.select({west,east},camera,1,totals);pan.advance(camera,1/60.);unsigned whole2=0;pan.each([&](const Item& i){whole2+=i.opacity==1;});
    require(whole2==2,"a square coming in at the edge faded in from the background");
    // The ways to change while zooming (Preferences > Map while zooming). One tile gives way to the four in it.
    {std::vector<Item> kids;for(unsigned k=0;k<4;++k)kids.push_back(source({4,8+k%2,8+k/2}));
     const auto begin=[&](TileFades<Item>& t,ZoomChange how){t.style(how,true);t.select({coarse},camera,0,totals);for(int i=0;i<40;++i)t.advance(camera,1/60.);t.presented();};
     struct Seen{unsigned old=0,fresh=0,cut=0;float least=1;};
     const auto look=[&](const TileFades<Item>& t){Seen s;float strong[4]{};t.each([&](const Item& i){
         if(i.id.key==parent){++s.old;s.cut+=!(i.region==parent);}else s.fresh+=i.opacity==1;
         for(unsigned k=0;k<4;++k)if(tileContains(i.region,kids[k].region))strong[k]=std::max(strong[k],i.opacity);});
         for(const float o:strong)s.least=std::min(s.least,o);return s;};
     TileFades<Item> whole;begin(whole,ZoomChange::Whole);whole.select(kids,camera,2,totals);int frames=0;std::size_t most=0;
     for(;whole.active()||!frames;++frames){whole.advance(camera,1/60.);const auto s=look(whole);std::size_t n=0;whole.each([&](const Item&){++n;});most=std::max(most,n);
         require(s.old<=1&&!s.cut&&s.least>.9999f,"a whole old tile was cut or let the background through");whole.presented();require(frames<60,"a whole tile never left");}
     require(frames>=28&&frames<=32&&look(whole).old==0&&look(whole).fresh==4&&most==5,"whole tiles: wrong time, or more pieces than tiles");
     // Back again half way: still one piece, nothing pale.
     TileFades<Item> back;begin(back,ZoomChange::Whole);back.select(kids,camera,2,totals);for(int i=0;i<8;++i)back.advance(camera,1/60.);back.presented();
     back.select({coarse},camera,2.2,totals);for(int i=0;i<40;++i){back.advance(camera,1/60.);require(look(back).least>.9999f,"whole tiles: a change of direction let the background through");back.presented();}
     require(look(back).old==1&&look(back).fresh==0,"whole tiles: the way back did not end");
     // A fast zoom keeps its tile, and changes when it slows down or has gone far.
     for(const bool far:{false,true}){
         TileFades<Item> fast;auto cam=camera;begin(fast,ZoomChange::Whole);double now=2;
         for(int i=0;i<8;++i){cam.zoom+=.1;fast.advance(cam,1/60.);fast.presented();}   // 6 levels a second
         for(int i=0;i<(far?16:5);++i){now+=1/60.;cam.zoom+=.1;fast.select(kids,cam,now,totals);fast.advance(cam,1/60.);fast.presented();
             require(look(fast).least>.9999f,"a fast zoom let the background through");}
         require(fast.holding()!=far,"a fast zoom must keep its tiles for 1.6 levels and no longer");
         for(int i=0;i<60;++i){now+=1/60.;fast.select(kids,cam,now,totals);fast.advance(cam,1/60.);fast.presented();}
         require(!fast.holding()&&!fast.active()&&look(fast).fresh==4&&!look(fast).old,"the new tiles did not come after a fast zoom");}
     {TileFades<Item> fast;auto cam=camera;begin(fast,ZoomChange::Whole);for(int i=0;i<8;++i){cam.zoom+=.1;fast.advance(cam,1/60.);fast.presented();}
      fast.select(kids,cam,2,totals);fast.advance(cam,1/60.);require(fast.holding()&&look(fast).old==1&&!look(fast).cut&&fast.size()==1,"a fast zoom changed its tiles on the way");
      auto edge=kids;edge.push_back(source({4,10,8}));fast.presented();fast.select(edge,cam,2.02,totals);fast.advance(cam,1/60.);bool there=false;
      fast.each([&](const Item& i){there|=i.id.key==(TileKey{4,10,8})&&i.opacity==1;});
      require(fast.holding()&&there==pieceInView({4,10,8},cam),"a square that came on screen during a fast zoom stayed empty");}
     // A fast zoom out never shows two levels of detail side by side (owner 2026-12-25: buildings stayed in one spot until the zoom stopped).
     for(const auto how:{ZoomChange::Whole,ZoomChange::Together}){TileFades<Item> wide;auto cam=camera;cam.zoom=18.4;cam.cx=.3;cam.cy=.4;double now=0;int held=0;
         for(int i=0;i<40;++i){const int level=int(cam.zoom)-1;const double n=std::exp2(level);std::vector<Item> given;
             const long mx=long(cam.cx*n),my=long(cam.cy*n);
             for(long y=my-6;y<=my+6;++y)for(long x=mx-6;x<=mx+6;++x)if(const TileKey k{level,std::uint32_t(x),std::uint32_t(y)};pieceInView(k,cam))given.push_back(source(k));
             wide.style(how,i<3);wide.select(given,cam,now,totals);wide.advance(cam,1/60.);wide.presented();held+=wide.holding();
             int least=99,most=0;wide.each([&](const Item& i){if(!i.leaving){least=std::min(least,i.id.key.z);most=std::max(most,i.id.key.z);}});
             require(least==most,"a fast zoom out shows two levels of detail side by side");
             now+=1/60.;cam.zoom-=.1;}
         std::cout<<"fast zoom out: kept its tiles in "<<held<<" of 40 pictures, one level at a time\n";}
     // All together: nothing changes before all are there, or after a second; then all fade in one go, over an old tile that stays in one piece.
     const auto finish=[&](TileFades<Item>& t,const char* what){int n=0;for(;t.active()||!n;++n){t.advance(camera,1/60.);const auto s=look(t);
         float low=2,high=-1;t.each([&](const Item& i){if(!(i.id.key==parent)){low=std::min(low,i.opacity);high=std::max(high,i.opacity);}});
         require(s.old<=1&&!s.cut&&s.least>.9999f&&high-low<1e-5f,what);t.presented();require(n<60,what);}
         require(n>=28&&n<=32&&look(t).fresh==4&&!look(t).old,what);};
     for(const bool late:{false,true}){TileFades<Item> google;begin(google,ZoomChange::Together);google.style(ZoomChange::Together,false);
         google.select(kids,camera,2,totals);google.advance(camera,1/60.);google.presented();require(google.holding()&&look(google).old==1&&google.size()==1,"all together: changed too early");
         if(!late)google.style(ZoomChange::Together,true);
         google.select(kids,camera,late?3.1:2.1,totals);require(!google.holding(),"all together: still waiting");finish(google,"all together: not one fade of whole tiles");}
     // One by one: starts at once, also in a fast zoom.
     {TileFades<Item> lone;auto cam=camera;begin(lone,ZoomChange::Single);for(int i=0;i<8;++i){cam.zoom+=.1;lone.advance(cam,1/60.);lone.presented();}
      lone.select(kids,cam,2,totals);require(!lone.holding()&&lone.size()==5,"one by one: a new tile waited");finish(lone,"one by one: not a fade of whole tiles");}
     std::cout<<"map while zooming: whole tiles at most "<<most<<" pieces, "<<frames<<" pictures; fast zoom, all together and one by one passed\n";}
    // joinPieces: every square in use shows the same tiles, equally strong and in the same order, with fewer pieces. 4000 made-up screens.
    std::size_t pieces=0,joined=0,most=0;std::uint32_t seed=1;const auto roll=[&](std::uint32_t n){seed=seed*1664525u+1013904223u;return (seed>>16)%n;};
    double ms=0;
    for(int screen=0;screen<4000;++screen){
        std::vector<Item> before;const unsigned deep=roll(4),z=10+deep,x0=(500u<<deep)+roll(8),y0=(300u<<deep)+roll(8),w=1+roll(6),h=1+roll(9);
        const unsigned fadeEvery=roll(3)?0:2+roll(5),missingEvery=roll(3)?0:3+roll(6);
        for(unsigned layer=0;layer<5;++layer)for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const TileKey cell{int(z),x0+x,y0+y};
            if(layer&&missingEvery&&roll(missingEvery)==0)continue;   // no tile of this layer in this square
            TileKey from=cell;for(unsigned up=roll(4)?deep:roll(deep+1);up;--up)from=from.parent();
            Item item=source(from);item.id.revision=1+layer;item.region=item.family=cell;item.paintStage=1+roll(3);   // squares that came in at different moments
            if(fadeEvery&&roll(fadeEvery)==0)item.opacity=item.opacityThin=.5f;
            before.push_back(item);}
        std::stable_sort(before.begin(),before.end(),[](const auto& a,const auto& b){return a.paintStage<b.paintStage;});   // as TileFades hands them over
        auto after=before;const auto t0=std::chrono::steady_clock::now();joinPieces(after,camera);
        ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
        pieces+=before.size();joined+=after.size();most=std::max(most,before.size());
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const TileKey cell{int(z),x0+x,y0+y};
            const auto shown=[&](const std::vector<Item>& items){std::vector<std::tuple<std::uint64_t,int,std::uint32_t,std::uint32_t,float>> out;
                for(const auto& i:items)if(tileContains(i.region,cell))out.push_back({i.id.revision,i.id.key.z,i.id.key.x,i.id.key.y,i.opacity});
                std::sort(out.begin(),out.end());return out;};
            require(shown(before)==shown(after),"joined pieces show something else in a square");}}
    require(joined<pieces,"nothing was joined");
    // A trip: four squares of one tile came in one after the other. Faded in, they are one piece in the last one's place; while the last one fades it stays apart.
    for(const bool fading:{false,true}){
        std::vector<Item> trip;for(unsigned k=0;k<4;++k){Item item=source({14,8000,6000});item.region=item.family={15,16000+k%2,12000+k/2};item.paintStage=1+k;trip.push_back(item);}
        Item other=source({15,16002,12000});other.paintStage=2;trip.insert(trip.begin()+2,other);
        if(fading)trip.back().opacityThin=.4f;
        joinPieces(trip,camera);
        if(fading)require(trip.size()>2,"a piece that is still fading was joined with finished ones");
        else require(trip.size()==2&&trip[1].id.key==(TileKey{14,8000,6000})&&trip[1].region==(TileKey{14,8000,6000})&&trip[0].region==other.region,"squares of one tile that came in one by one are drawn one by one");}
    std::cout<<"joined pieces: "<<pieces<<" -> "<<joined<<" on 4000 screens (at most "<<most<<" in one), "<<ms/4000*1000<<" us per screen\n";
    std::cout<<"production fades: clamps, easing, reversals, zoom cutoff, half-second tile change, identical source, retained refinement/coarsening passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
