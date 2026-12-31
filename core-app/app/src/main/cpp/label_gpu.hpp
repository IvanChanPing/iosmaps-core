#pragma once
// Purpose: fresh display-only label pass for the requirements-driven text engine.
// Invocation: VkRenderer after its slot fence, before map render pass; draw follows map geometry.
// Contract: four1024-square RG8 coverage/SDF pages and two RGBA8 artwork/colour-glyph pages.
// 4096 quads, packed8-byte vertices/shared UInt16 indices. Individual freed slots retire behind both frame fences.
// Source meshes/runs/looks stay immutable; frame-owned glyph images use the native256/1023/200 LRU.
// Visual: bent road names, horizontal place names, original Apple badges/shields, global collision rejection.
// Verification: Actions shader/native/platform checks and actual road/place/POI/shield tour screenshots.
#include "text_engine.hpp"
#include "indoor.hpp"
#include "glyph_policy.hpp"
#include "label_draw.hpp"
#include "label_slots.hpp"
#include "fade_state.hpp"
#include "camera.hpp"
#include "globe.hpp"
#include "elevation_raster.hpp"
#include <volk.h>
#include <cctype>
#include <string>
#include <unordered_map>
#include <map>
#include <set>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <memory>
#include <chrono>
namespace iosmaps::core {
// Letters and digits only, small: "Joe's\nPizza" and "Joes Pizza" are one name.
inline std::string bareName(const std::string& s) {
    std::string out;
    for (const char c : s) { const auto u = static_cast<unsigned char>(c); if (u >= 0x80 || std::isalnum(u)) out += static_cast<char>(u < 0x80 ? std::tolower(u) : u); }
    return out;
}
// The place the selected pin stands for: its own icon and name are left out. Some of the map's names have no id; those are known by name and spot.
struct HiddenPlace { std::uint64_t id = 0; std::string name; double x = 0, y = 0, reach = 0;   // bareName, where on the map (0..1), how near is the same place
    bool operator==(const HiddenPlace& o) const { return id == o.id && name == o.name && x == o.x && y == o.y && reach == o.reach; } };
// A label the user can tap (icons with their names, station names): anchor in degrees, box in pixels around it.
struct LabelTap { double lat=0,lon=0;std::array<float,4> box{};std::string name;std::uint64_t place=0;
    struct Badge { std::array<float,4> box{};std::vector<std::uint64_t> lines; };   // a line's badge under a station name, and the lines it stands for
    std::vector<Badge> badges; };
class VkLabels {
public:
    std::vector<LabelTap> taps() const;   // render thread; the labels shown now
    std::uint64_t layouts() const { return layouts_; }   // counts committed layouts: taps() changed
private:
    std::uint64_t layouts_=0;
public:
    // globe: set while the globe is drawn (slice S4, owner 2026-12-17 "continent + ocean labels"): anchors are projected
    // through the globe view (tile point -> latitude/longitude -> WGS84 at height 0, GLOBE_SPEC L239) instead of transform.
    struct Tile { const MeshStyle* style;std::array<float,4> quant,transform,clip;TileKey family,source;std::uint64_t revision=0;float opacity=1;
                  const globe::View* globe=nullptr;
                  // Item 7: owner keeps the MeshStyle alive while the layout worker reads it; text is the render thread's
                  // MeshStyle::text pointer copied when the layout job is made (the worker never reads MeshStyle::text).
                  std::shared_ptr<const MeshStyle> owner; std::shared_ptr<const LabelData> text; };
    struct Stats { std::size_t roads=0,places=0,pois=0,shields=0,pending=0,quads=0,atlasBytes=0,gpuBytes=0,uploadedBytes=0,
        glyphs=0,evictions=0,rasters=0,glyphBytes=0,drawCalls=0,submittedQuads=0,descriptorBinds=0,pushes=0,commandsSkipped=0,
        alternates=0; // POI names placed on an iOS alternate spot (not the default PID224 spot) this layout
        double layoutWorkerMs=0; // item 7: worker time of the layout committed this frame (0 = none committed)
        bool retry=false; };
    VkLabels(VkPhysicalDevice physical,VkDevice device,VkRenderPass pass):physical_(physical),device_(device),pass_(pass),lastRasterCount_(glyphRasterCount()){
        layoutThread_=std::thread([this]{layoutLoop();});}   // item 7: label layout worker, joined in the destructor
    ~VkLabels();
    bool init(std::string&);
    bool prepare(VkCommandBuffer,unsigned,std::uint64_t,const std::vector<Tile>&,const CameraState&,FrameClock&,FadeTotals&,bool,Stats&,std::string&);
    bool fading() const;
    std::size_t activeCount() const;
    void draw(VkCommandBuffer,unsigned,const float[4],Stats&);
    // Current globe view (nullptr = flat map); set by the renderer every frame before prepare()/draw().
    // Places left out of the next layouts: all map icons ("Place Icons" setting; transit signs stay), or the one the selected pin stands for.
    bool setHidden(bool icons,const HiddenPlace& place){const bool changed=icons!=hideIcons_||!(place==hidePlace_);if(changed){hideIcons_=icons;hidePlace_=place;}return changed;}
    bool hideIcons_=false;HiddenPlace hidePlace_;
    void setFloors(const ShownFloors& floors){floors_=floors;}   // indoor maps: names of other floors are left out of the next layouts
    ShownFloors floors_;
    void setGlobe(const globe::View* view){globeOn_=view!=nullptr;if(view)globeView_=*view;}
    // Terrain-on step 3 (iOS PointLabelFeature::labelPointWithElevationUpdate 0x1b6a59b7c): point labels and pins sample
    // the style-58 chapter-101 elevation raster of the finest drawn detail tile under them. lift = G * sin(pitch), the
    // same factor map.vert raises street ground by (logical px = metres * lift * px per metre); 0 = flat. Set by the
    // renderer before prepare() on a layout frame. Line (road) labels keep their path: iOS's base LabelFeature path
    // 0x1b6a59b58 does no elevation sampling.
    struct Elevation { TileKey key; std::shared_ptr<const ElevationRaster> raster; };
    void setElevation(std::vector<Elevation> tiles,float lift,double zero){elevation_=std::move(tiles);elevationLift_=lift;elevationZero_=zero;}
    // Metres everything raised is lowered by in the picture being drawn (VkRenderer::streetZero * G); label heights are kept without it.
    void setGroundZero(double metres,bool raised){groundZero_=metres;groundRaised_=raised;}
    // Height a label is drawn at. h 0 = laid out while the ground was flat: it lies on the streets until it is laid out anew.
    static double overZero(double h,double zero,bool raised){return raised&&h!=0?h-zero:0;}
    void presented(); // called only after successful vkQueuePresentKHR, emits first-visible tile cost receipts
    // Purpose: Android onTrimMemory (memory list item 2). Invocation: VkRenderer::trimMemory after vkDeviceWaitIdle.
    // Contract: drops every label unit, glyph cell, atlas region and atlas page image (descriptor sets stay for reuse).
    struct TrimStats { std::size_t pages=0,bytes=0,glyphs=0; };
    TrimStats trim();
private:
    struct Buffer { VkBuffer buffer=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkDeviceSize bytes=0;void* mapped=nullptr; };
    struct Page { VkImage image=VK_NULL_HANDLE;VkImageView view=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;
        int channels=2;bool initialized=false,clear=true;std::uint64_t last=0;VkDeviceSize bytes=0;
        std::vector<std::array<int,4>> free={{0,0,1024,1024}}; };
    struct Region { unsigned page;int x,y,w,h; };
    struct Vertex { std::int16_t x,y;std::uint16_t u,v; };
    static_assert(sizeof(Vertex)==8,"compact label vertex");
    using Batch=LabelBatch;
    // Fixed compact quad slots; only changed geometry is copied after the corresponding slot fence.
    // A unit owns all of its artwork/text/shield quads and one fade. Fade ticks change no vertex bytes.
    struct QuadSlot { std::array<Vertex,4> vertices{};Batch batch{};bool used=false;unsigned dirty=3; };
    // globe: placed on the globe (owner 2026-12-17 "labels fly away and disappear and reappear"): draw() re-projects
    // lat/lon through the current globe view every frame (+ offX/offY, the anchor's screen offset from that point at
    // layout) instead of moving the label by flat-Mercator camera deltas, and skips it behind the horizon
    // (MapLibre projection.ts: anchors projected from tile units every frame; collision_index.ts: occluded = unplaceable).
    // Street names on the globe path (a turned or tilted map): where the first and the last letter are on the ground (radians) and the screen
    // direction from one to the other when the name was laid out; draw() turns the name with its street.
    struct RoadEnds { double lat[2]{},lon[2]{};float angle=0;bool set=false; };
    struct Unit { LabelFade fade;bool wanted=false,inheritTile=false;CameraState camera;TileKey family;std::uint64_t revision=0;float tileAlpha=1,anchorX=0,anchorY=0;std::vector<unsigned> quads;
        std::vector<std::string> images;unsigned kind=0;bool globe=false;double lat=0,lon=0,h=0;float offX=0,offY=0;std::string name;std::uint64_t place=0;std::array<float,4> box{};   // h: raised ground metres (3D-button view)
        RoadEnds ends;std::vector<LabelTap::Badge> badges; };
    std::array<QuadSlot,4096> quads_{};
    FreeLabelSlots<4096> freeSlots_; // rebuilt from quads_.used once per layout; preserves lowest-index allocation
    std::map<std::string,Unit> units_;
    // Purpose: reuse rank ordering across camera-only layouts without retaining pointers into a frame's Tile vector.
    // Invocation: prepare layout; Contract: rebuild on ordered source/payload changes, resolve tile indices each frame.
    // Verification: source identity/rank immutability audit and existing collision/tour gates.
    // Owner 2026-12-21: order = iOS outranksItem (PreparedLabel::ranks priority at the camera zoom, then min zoom, then tie,
    // then source order); re-sorted when the sources or the integer zoom change (sortedZoom_).
    struct Candidate { std::size_t tile,index; };
    std::vector<Candidate> candidates_;
    int sortedZoom_=-1;
    std::vector<const MeshStyle*> candidateSources_;
    std::vector<std::weak_ptr<const LabelData>> candidateTexts_; // expires on source removal; prevents allocator-address reuse
    CameraState camera_;
    bool globeOn_=false;globe::View globeView_{};
    std::vector<Elevation> elevation_;float elevationLift_=0;double elevationZero_=0,groundZero_=0;bool groundRaised_=false;   // zero: metres that are drawn at height 0
    // Item 7 (owner 2026-12-21 "label setup on the drawing thread"; phone: VkLabels::prepare >4 ms in 60-70% of seconds,
    // worst 22 ms): layout runs on layoutThread_ from a LayoutJob snapshot; prepare() only submits jobs and commits results.
    struct LayoutQuad { float x[4],y[4],u0,u1,v0,v1;const Word* image;float edge;
        float box[2]{};std::uint32_t tint=0; };   // box > 0: a shadow of that half size in pixels, edge = its blur, tint = its colour, image = any of the unit's pictures (its atlas page)
    // hold: its letters or its text are still being made; a label with this identity that is already shown stays as it is.
    struct PlannedUnit { std::string identity;bool hold=false;unsigned kind=0;std::uint32_t fill=0,halo=0;TileKey family;std::uint64_t revision=0;float opacity=1;
        float anchorX=0,anchorY=0;bool globe=false;double lat=0,lon=0,h=0;float offX=0,offY=0;std::string name;std::uint64_t place=0;std::array<float,4> box{};RoadEnds ends;std::vector<LabelTap::Badge> badges;std::vector<LayoutQuad> quads;
        std::shared_ptr<const LabelData> text; };
    struct LayoutJob { std::uint64_t frame=0,generation=0;std::vector<Tile> tiles;CameraState camera;bool globeOn=false;globe::View globeView{};
        std::vector<Elevation> elevation;float elevationLift=0;double elevationZero=0;bool hideIcons=false;HiddenPlace hidePlace;ShownFloors floors; };
    struct LayoutResult { std::uint64_t generation=0;CameraState camera;std::vector<PlannedUnit> units;
        std::vector<std::shared_ptr<GlyphCell>> held;std::size_t pending=0,alternates=0;bool again=false;double ms=0; };   // again: lay out once more, some names wait for the zoom to rest
    // Street names keep their place on the ground (owner 2026-12-24 "Loo at park av"): the last place of every name on screen (world 0..1),
    // so that new tiles or a new zoom step continue it there instead of on another piece of the road. Worker thread only.
    struct RoadKeep { double x=0,y=0;std::string identity,natural;std::uint32_t type=0,fill=0,halo=0;std::uint64_t layout=0;float px=0,py=0;double h=0; };   // h: metres it is raised in the 3D view
    // While the zoom changes a street name never goes to another place (owner 2026-12-24 "stree nam chang positio"): it stays, or fades out and
    // waits until the zoom has rested for kZoomRest. pointKeeps_: the same continuity for places, so new tiles do not fade a name into itself.
    // roadKeeps_: a street may show its name up to kNamePlaces times (roadKey: the name, then the name + "\x1f1", ...). signKeeps_: the signs of a road.
    std::unordered_map<std::string,RoadKeep> roadKeeps_,pointKeeps_,signKeeps_;
    static constexpr int kNamePlaces=3;   // OURS: Apple has no limit, only the distance between two of them
    static std::string roadKey(const std::string& name,int place){return place?name+"\x1f"+std::to_string(place):name;}
    static constexpr double kZoomRest=.25;   // seconds, OURS
    double layoutZoom_=-1;std::chrono::steady_clock::time_point zoomMoved_{};
    std::uint64_t layoutCount_=0;std::size_t roadsKept_=0,roadsSlid_=0,roadsWaited_=0,labelsHeld_=0,rowsBorrowed_=0;
    void layout(LayoutJob& job,LayoutResult& out);   // worker thread only
    bool commit(VkCommandBuffer,unsigned,std::uint64_t,LayoutResult&,FrameClock&,FadeTotals&,Stats&,std::string&);   // render thread
    void layoutLoop();
    std::thread layoutThread_;mutable std::mutex layoutMutex_;std::condition_variable layoutWake_;
    std::unique_ptr<LayoutJob> nextJob_;std::unique_ptr<LayoutResult> doneLayout_;bool layoutBusy_=false,layoutStop_=false;
    std::uint64_t layoutGeneration_=0,candidateGeneration_=~std::uint64_t{0};   // candidate order below is worker-owned
    mutable std::mutex glyphMutex_;   // glyphs_ is used by the worker (layout) and this thread (touch/finishFrame/trim)
    float groundLiftPx(const Tile& t,LabelPoint p,const LayoutJob& job)const;   // logical px a point label rises by (0 = no raster / flat)
    float groundMetres(const Tile& t,LabelPoint p,const std::vector<Elevation>& elevation,float none=0)const;   // ground metres under a label point (0 = no raster)
    FrameClock* clock_=nullptr;FadeTotals* totals_=nullptr;
    std::uint32_t memoryType(std::uint32_t,VkMemoryPropertyFlags);
    bool makeBuffer(Buffer&,VkDeviceSize,VkBufferUsageFlags,const void*,std::string&);
    void release(Buffer&);
    bool makePage(int,std::string&);
    bool createPageImage(Page&,std::string&); // image/memory/view for a new or released page slot (memory list item 4)
    void releasePage(Page&);                  // frees the page image; the slot and its descriptor set are reused later
    bool upload(VkCommandBuffer,unsigned,std::uint64_t,const Word&,Region&,Stats&,std::string&);
    VkPhysicalDevice physical_;VkDevice device_;VkRenderPass pass_;
    VkDescriptorSetLayout descriptors_=VK_NULL_HANDLE;VkDescriptorPool pool_=VK_NULL_HANDLE;VkSampler sampler_=VK_NULL_HANDLE;
    VkPipelineLayout layout_=VK_NULL_HANDLE;VkPipeline pipeline_=VK_NULL_HANDLE;
    // One mapped upload buffer per frame slot, filled from offset 0 each frame (was one new Vulkan buffer per glyph:
    // create + allocate + map + bind each time, lag run 50348875053). Cleared at prepare after the slot fence.
    Buffer indices_,vertices_[2],staging_[2];std::size_t stagingUsed_[2]{};std::vector<Page> pages_;
    VkPhysicalDeviceMemoryProperties memoryProperties_{};bool memoryKnown_=false; // read once, not per buffer
    std::unordered_map<std::string,Region> regions_;
    struct Retired { Region region;std::uint64_t frame; };
    std::vector<Retired> retired_;
    FrameGlyphCache<GlyphCell> glyphs_;
    std::size_t lastRasterCount_=0;
    struct Receipt { std::shared_ptr<const LabelData> text;std::size_t bytes=0; };
    std::vector<Receipt> receipts_;
    std::set<std::array<unsigned,4>> appearanceReceipts_;
    double completedShowMs_=-1,completedHideMs_=-1,lastCompletionSample_=-1,lastMidSample_=-1;
    std::size_t uploadedTotal_=0;bool retirementPending_=false;
};
}
