// Purpose: exercise the real oblique camera inverse and iOS small-tile limit, not a second projection implementation.
// Invocation: Actions only. Contract: exact pointer anchoring, no jump after mode switch; 2D demand subset of3D demand.
// Verification: assertions below; actual images/option persistence belong to TourTest.
#include "camera.hpp"
#include "globe.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace iosmaps::core;
int main(){try{
    Camera camera(0.3,0.4,16);camera.setViewport(1080,1920,3);
    const auto flat=camera.snapshot();const auto a=dataTiles(flat);if(a.empty())throw std::runtime_error("empty flat view");
    camera.setOblique(true);const auto before=camera.snapshot();const auto b=dataTiles(before);
    for(const auto& t:a){bool found=false;for(const auto& u:b)found=found||u==t;if(!found)throw std::runtime_error("3D ground demand hole");}
    const int id=1;float x=400,y=600;camera.touch(0,1,&id,&x,&y);y+=100;camera.touch(2,1,&id,&x,&y);
    const auto after=camera.snapshot();const double delta=(before.cy-after.cy)*before.pixelsPerWorld()*before.groundCos();
    if(std::abs(delta-100)>0.001)throw std::runtime_error("oblique finger inverse");
    camera.setOblique(false);camera.touch(2,1,&id,&x,&y);
    if(camera.snapshot().cy!=after.cy)throw std::runtime_error("mode pointer anchor jumped");
    for(const auto& t:b){float r[4];tileScreenRect(before,t,r);const double area=(r[2]-r[0])*(r[3]-r[1])*before.groundCos()/(before.density*before.density);
        if(area>std::exp2(1.98)*256*256*4+1)throw std::runtime_error("tile bigger than iOS selector parent");}
    // Owner bug 2026-12-17 "drag down on the globe zooms in": at the globe stop (zoom 2, iPhone 1206 x 2622 @3) a long drag
    // down must stop where the view's top edge meets the world edge (iOS -[VKCamera setPosition:] 0x1b6a7d9d4), ~25.5 N.
    {Camera g(0.5,0.5,3);g.setViewport(1206,2622,3);g.setMinZoom(2);   // constructor clamps to the default minimum 3
     {const int ids[2]={1,2};float px[2]={300,900},py[2]={1300,1300};g.touch(0,1,ids,px,py);g.touch(5,2,ids,px,py);
      px[0]=550;px[1]=650;g.touch(2,2,ids,px,py);g.touch(6,1,ids,px,py);g.touch(1,0,nullptr,nullptr,nullptr);}   // pinch out to the stop
     if(g.snapshot().zoom!=2)throw std::runtime_error("pinch did not reach the globe stop");
     const int gid=7;float gx=600,gy=500;
     g.touch(0,1,&gid,&gx,&gy);for(int i=0;i<30;++i){gy+=100;g.touch(2,1,&gid,&gx,&gy);}g.touch(1,0,nullptr,nullptr,nullptr);
     const auto s=g.snapshot();const double half=2622.0/(2*s.pixelsPerWorld());
     const double lat=std::atan(std::sinh(3.141592653589793*(1-2*s.cy)))*180/3.141592653589793;
     std::cout<<"globe drag down: zoom="<<s.zoom<<" cy="<<s.cy<<" half="<<half<<" lat="<<lat<<"\n";
     if(std::abs(s.cy-half)>1e-12||s.zoom!=2||std::abs(lat-25.48)>0.1)throw std::runtime_error("globe drag down not held at the iOS edge limit");
     gy=500;g.touch(0,1,&gid,&gx,&gy);for(int i=0;i<30;++i){gy-=100;g.touch(2,1,&gid,&gx,&gy);}
     if(std::abs(g.snapshot().cy-(1-half))>1e-12)throw std::runtime_error("globe drag up not held at the iOS edge limit");}
    // Owner 2026-12-17 "Stil zo in when I pan" (phone 1080 x 2376 @3): with setGlobe the camera distance 2^-zoom / scale(cy)
    // (globe.cpp makeView) must stay the same through a long drag down and back up from the globe stop, and the centre is
    // no longer held at the flat-map edge limit. Test scale = 1/cos(lat) (globe::groundScale is the geodetic version).
    {Camera g(0.5,0.5,3);g.setViewport(1080,2376,3);g.setMinZoom(2);
     double (*sc)(double)=[](double cy){return 1/std::cos(std::atan(std::sinh(3.141592653589793*(1-2*cy))));};
     g.setGlobe(13+std::log2(360.0/256),sc);
     {const int ids[2]={1,2};float px[2]={240,840},py[2]={1188,1188};g.touch(0,1,ids,px,py);g.touch(5,2,ids,px,py);
      px[0]=490;px[1]=590;g.touch(2,2,ids,px,py);g.touch(6,1,ids,px,py);g.touch(1,0,nullptr,nullptr,nullptr);}
     const auto dist=[&](const CameraState& s){return std::exp2(-s.zoom)/sc(s.cy);};
     const auto latOf=[](double cy){return std::atan(std::sinh(3.141592653589793*(1-2*cy)))*180/3.141592653589793;};
     const double d0=dist(g.snapshot());double latMax=-90,latMin=90,zMin=99,worst=0;
     const int gid=9;float gx=540,gy=400;g.touch(0,1,&gid,&gx,&gy);
     for(int i=0;i<60;++i){gy+=(i<30?50:-50);g.touch(2,1,&gid,&gx,&gy);const auto s=g.snapshot();
      latMax=std::max(latMax,latOf(s.cy));latMin=std::min(latMin,latOf(s.cy));zMin=std::min(zMin,s.zoom);
      worst=std::max(worst,std::abs(dist(s)/d0-1));}
     g.touch(1,0,nullptr,nullptr,nullptr);
     std::cout<<"globe pan keeps size: lat "<<latMin<<".."<<latMax<<" min zoom "<<zMin<<" worst distance change "<<worst<<"\n";
     if(worst>1e-9)throw std::runtime_error("globe pan changed the camera distance (globe grows)");
     if(latMax<40)throw std::runtime_error("globe pan still held at the flat-map edge limit");}
    // Fling = published UIScrollView model (super-ultra/ScrollTimingParameters): 1000 pt/s travels 1000/(1000 ln(1/0.998))
    // = 499.5 pt (less < 0.1 pt left at the end) and lasts ln(0.1*1000 ln(1/0.998)/1000)/(1000 ln 0.998) = 4.25 s.
    {Camera f(0.5,0.5,16);f.setViewport(1080,1920,3);f.fling(3000,0,0.0);const double s0=f.snapshot().pixelsPerWorld();
     double t=0;int n=0;while(f.step(t+=1.0/120)&&n<6000)++n;const double movedPt=(0.5-f.snapshot().cx)*s0/3;
     std::cout<<"fling 1000 pt/s: moved "<<movedPt<<" pt in "<<t<<" s, flinging="<<f.flinging()<<"\n";
     if(f.flinging()||movedPt<499.4||movedPt>499.5+1e-9||std::abs(t-4.25)>0.02)throw std::runtime_error("fling does not match the published model");}
    // Zoom fling: a pinch let go while it moves goes on at its speed, keeps the place in its middle, slows down and stops; a slow, stopped or caught one does not.
    {struct End{double levels,first,slip,time,half;};
     const auto pinch=[](double perS,double pause,double gap,double pitch,bool caught,double apart=200){   // apart: points between the fingers at the end
       Camera z(0.3015,0.3758,18);z.setViewport(1080,2376,3);
       if(pitch>0){z.animateTo(0.3015,0.3758,18,0.4,pitch,0,0,true);z.step(0);}
       const int id[2]={1,2};float x[2],y[2];const double mx=400,my=1000;double t=1;
       const auto fingers=[&](int i){const double h=apart*3/std::sqrt(8.0)*std::exp2(perS*(i-24)/120);x[0]=float(mx-h);x[1]=float(mx+h);y[0]=float(my-h);y[1]=float(my+h);};fingers(0);
       z.touch(0,1,id,x,y,t);z.touch(5,2,id,x,y,t);
       for(int i=1;i<=24;++i){t+=1.0/120;fingers(i);z.touch(2,2,id,x,y,t);z.step(t);}
       const auto ground=[&](double& gx,double& gy){const auto s=z.snapshot();if(!globe::groundPoint(globe::makeView(s.cx,s.cy,s.zoom,s.widthPx,s.heightPx,s.density,s.bearing,s.pitch),float(mx),float(my),gx,gy))throw std::runtime_error("no ground under the pinch");};
       double ax,ay,bx,by;ground(ax,ay);const double from=z.snapshot().zoom;t+=pause;z.touch(6,1,id+1,x+1,y+1,t);t+=gap;z.touch(1,0,id,x,y,t);
       const double start=t;End e{};double last=from,step=1;bool first=true;
       while(z.flinging()&&t<start+5){t+=1.0/120;z.step(t);const double now=z.snapshot().zoom;if((now-last)*perS<-1e-9)throw std::runtime_error("a zoom fling turns back");
        if(std::abs(now-last)>step+0.0005)throw std::runtime_error("a zoom fling gets faster");step=std::abs(now-last);if(t-start<0.1387)e.half=step*120;
        if(first){e.first=(now-last)*120;first=false;if(caught)z.touch(0,1,id,x,y,t);}last=now;}
       ground(bx,by);e.levels=last-from;e.time=t-start;e.slip=std::hypot(ax-bx,ay-by)*z.snapshot().pixelsPerWorld();return e;};
     for(const double pitch:{0.0,0.6})for(const double v:{6.0,-6.0}){const End e=pinch(v,0.005,0.02,pitch,false);
       std::cout<<"zoom fling "<<v<<" levels/s, tilt "<<pitch<<": "<<e.levels<<" levels in "<<e.time<<" s, starts at "<<e.first<<", place slips "<<e.slip<<" px\n";
       if(e.levels*v<=0||std::abs(e.levels)<0.5||std::abs(e.levels)>2.5||e.time<1||e.time>1.8||std::abs(e.first/v-1)>0.15||std::abs(e.half/std::abs(e.first)-0.5)>0.05||e.slip>2)throw std::runtime_error("zoom fling");}
     if(std::abs(pinch(-20,0.005,0.02,0,false,300).levels+4)>0.01)throw std::runtime_error("the hardest pinch must go on 4 levels");
     // How far it goes follows the speed of the fingers: twice as fast = twice as far, and just as far whether they are close together or wide apart.
     const double one=pinch(-4,0.005,0.02,0,false).levels,two=pinch(-8,0.005,0.02,0,false).levels,close=pinch(-12,0.005,0.02,0,false,100).levels,wide=pinch(-4,0.005,0.02,0,false,300).levels;
     std::cout<<"zoom fling by finger speed: "<<one<<", twice as fast "<<two<<"; same finger speed close "<<close<<", wide "<<wide<<" levels\n";
     if(std::abs(two/one-2)>0.05||std::abs(close/wide-1)>0.05)throw std::runtime_error("the zoom fling does not follow the finger speed");
     if(pinch(2,0.005,0.02,0,false).levels<0.3||pinch(6,0.005,0.2,0,false).levels<0.3)throw std::runtime_error("a gentle pinch and fingers lifted one after the other must go on too");
     if(pinch(0.5,0.005,0.02,0,false).levels!=0||pinch(6,0.1,0.02,0,false).levels!=0||pinch(6,0.005,0.5,0,false).levels!=0)throw std::runtime_error("a slow or stopped pinch must not go on");
     if(pinch(6,0.005,0.02,0,true).levels>0.1)throw std::runtime_error("a finger must catch the zoom fling");}
    // Directions: a glide of 1 s per position. Parked = a few pictures a second, driving = every frame, and it always ends on its target.
    {const auto pictures=[](double movePx){Camera n(0.5,0.5,17.8);n.setViewport(1080,2376,3);const double to=0.5+movePx/n.snapshot().pixelsPerWorld();
      n.animateTo(to,0.5,17.8,NAN,NAN,1.0,0.0,true);int count=0;double t=0;
      while(n.flinging()&&count<1000){n.step(t);++count;const double r=n.restS(t);t+=r>0?r:1.0/60;}
      if(std::abs(n.snapshot().cx-to)>1e-12)throw std::runtime_error("a slow glide does not reach its target");return count;};
     const int still=pictures(0),jitter=pictures(1),drive=pictures(200);
     std::cout<<"glide pictures a second: parked "<<still<<", 1 px "<<jitter<<", 200 px "<<drive<<"\n";
     if(still>3||jitter>20||drive<58)throw std::runtime_error("a glide is drawn too often standing still, or not every frame while driving");}
    // The move into a trip (phone log 2026-12-25: 9.09 to 17.15 took 6 s in steps): one move, whatever positions come in on the way, no step back or jump.
    {const auto into=[](Camera::Glide follow,double& reached,double& jump){Camera n(0.5,0.5,9.09);n.setViewport(1080,2376,3);
      n.animateTo(0.5001,0.5001,17.15,1.3,0.35,1.5,0.0,true,Camera::Glide::Enter);double next=0.5,last=9.09,tilt=0;reached=0;jump=0;
      for(double t=1.0/60;t<12;t+=1.0/60){if(t>=next){next+=0.5;n.animateTo(0.5001+t*1e-8,0.5001,17.15,1.3,0.35,1.0,t,true,follow);}
       n.step(t);const auto s=n.snapshot();if(s.zoom<last-1e-9)jump=1e9;jump=std::max(jump,std::abs(s.pitch-tilt));last=s.zoom;tilt=s.pitch;if(!reached&&s.zoom>17.1)reached=t;}
      if(std::abs(n.snapshot().zoom-17.15)>1e-3||std::abs(n.snapshot().pitch-0.35)>1e-3)throw std::runtime_error("the move into a trip ends somewhere else");};
     double good,bad,j,k;into(Camera::Glide::Follow,good,j);into(Camera::Glide::Plain,bad,k);
     std::cout<<"into a trip: "<<good<<" s, tilt at most "<<j<<" a picture (started anew at every position: "<<bad<<" s)\n";
     if(good>1.5||j>0.01||bad<2)throw std::runtime_error("the move into a trip is not one move");}
    // Driving 15 m/s, a position about every second: the map never stops at a position, never runs back, and stands still when the car does.
    {const auto drive=[](Camera::Glide glide,double& slowest,double& fastest){Camera n(0.3,0.4,17);n.setViewport(1080,2376,3);const double metre=1/(40075016.686*0.757);
      double t=0,next=0,last=0.3,speed=0;slowest=1e9;fastest=0;int k=0;
      for(;t<60;t+=1.0/60){if(t>=next){const double x=0.3+std::min(t,40.0)*15*metre;n.animateTo(x,0.4,17,0.2*std::sin(t/5),0.8,glide==Camera::Glide::Follow?1.25:1.0,t,true,glide);next=t+0.95+0.1*(k++%3)/2;}
       n.step(t);const double x=n.snapshot().cx;speed=(x-last)/metre*60;last=x;if(t>5&&t<38){slowest=std::min(slowest,speed);fastest=std::max(fastest,speed);}
       if(speed<-0.01)throw std::runtime_error("the driving map runs backwards");}
      if(speed>0.01||std::abs(n.snapshot().cx-0.3-40*15*metre)>metre*0.6)throw std::runtime_error("the driving map does not come to rest at the car");};
     double a,b,c,d;drive(Camera::Glide::Follow,a,b);drive(Camera::Glide::Plain,c,d);
     std::cout<<"driving 15 m/s: map moves "<<a<<".."<<b<<" m/s (eased anew at every position: "<<c<<".."<<d<<")\n";
     if(a<10||b>20)throw std::runtime_error("the driving map does not keep its speed");}
    // A finger holds raised ground: the place 150 m up under the finger is under it again after a drag in the 3D view.
    {const auto slip=[](double told){Camera r(0.3015,0.3758,17);r.setViewport(1080,2376,3);r.animateTo(0.3015,0.3758,17,0.4,0.9,0,0,true);r.step(1);r.setGroundHeight(told);
      const auto view=[&]{const auto s=r.snapshot();return globe::makeView(s.cx,s.cy,s.zoom,s.widthPx,s.heightPx,s.density,s.bearing,s.pitch);};
      double ax,ay,bx,by;if(!globe::groundPoint(view(),500,1500,ax,ay,150))throw std::runtime_error("raised ground missed");
      const int id=3;float x=500,y=1500;r.touch(0,1,&id,&x,&y);for(int i=0;i<20;++i){x+=9;y+=11;r.touch(2,1,&id,&x,&y);}
      if(!globe::groundPoint(view(),x,y,bx,by,150))throw std::runtime_error("raised ground missed after the drag");
      return std::hypot(ax-bx,ay-by)*r.snapshot().pixelsPerWorld();};
     const double held=slip(150),before=slip(0);std::cout<<"raised ground under a finger slips "<<held<<" px (sea level: "<<before<<" px)\n";
     if(held>3||before<held)throw std::runtime_error("the ground slips under the finger in 3D");}
    // Only rotated (owner 2026-12-18 phone log: pitch 0, bearing -24) is NOT tilted: no 3D walls, landmarks or Flyover.
    {CameraState c;c.bearing=-0.42;if(!c.perspective()||c.tilted())throw std::runtime_error("heading-only camera counted as tilted");
     c.pitch=0.004;if(c.tilted())throw std::runtime_error("0.23 degree settle remainder counted as tilted");
     c.pitch=0.6;if(!c.tilted())throw std::runtime_error("two-finger tilt not counted as tilted");}
    std::cout<<"camera: oblique inverse, mode anchor, complete ground view, iOS small-tile limit, iOS edge limit, fling and tilted() passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
