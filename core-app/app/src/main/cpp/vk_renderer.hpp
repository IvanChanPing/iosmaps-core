#pragma once
// vk_renderer — the fresh Vulkan renderer of iOS Maps Core (slice 1, 2026-12-10). Owns instance/device/swapchain for one
// ANativeWindow and draws a SceneGeometry (stencil-winding fills + extruded lines) fitted to the screen.
// Kept from the old app as KNOWLEDGE (vulkan_clear.cpp / vulkan_flat_data.hpp, proven on emulator and phone): FIFO present,
// UNORM swapchain format, opaque composite alpha, Android pre-rotation (surface transform applied in the vertex shader,
// image extent swapped for 90/270), minImageCount + 1 images. Everything else is new and minimal.
// Threading: every method is called on the core's render thread only.
#include "camera.hpp"
#include "globe.hpp"
#include "mesh.hpp"
#include "scene.hpp"
#include "label_gpu.hpp"
#include "tile_fade.hpp"
#include "draw_culling.hpp"
#include "ground_gpu.hpp"
#include "landmark_gpu.hpp"
#include "sat_fade.hpp"
#include "sat_gpu.hpp"
#include "marks_gpu.hpp"
#include "glass_gpu.hpp"
#include "flyover_gpu.hpp"
#include "satellite.hpp"
#include "sat_heights.hpp"
#include <android/native_window.h>
#include <volk.h>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace iosmaps::core {
class VkRenderer {
public:
    explicit VkRenderer(ANativeWindow* window,FadeTotals& fades);   // render-loop session owns cumulative fade counters
    ~VkRenderer();
    VkRenderer(const VkRenderer&) = delete;
    VkRenderer& operator=(const VkRenderer&) = delete;

    bool init(std::string& error);
    bool recreateSwapchain(std::string& error);
    // Purpose: keep immutable GPU tiles/atlas through Android Surface loss instead of reloading layer by layer.
    // Invocation: core's SurfaceHolder lifecycle, render thread only. Contract: idle before detaching, no retained
    // ANativeWindow ownership; attach checks the existing device/format. Verification: Actions HOME/resume uploads.
    bool detachSurface(std::string& error);
    bool attachSurface(ANativeWindow* window, std::string& error);
    bool hasSurface() const { return swapchain_ != VK_NULL_HANDLE; }
    bool fading() const { return nameWait_>=0||landmarkFading_||floorFade_<1||shadeFade_.active()||tileFades_.active()||(labels_&&labels_->fading())||layerFades_[0].active()||layerFades_[1].active()||paintFade_.active()||outlineFade_.active()||satellitePlan_.active()||lookBusy_||styleBusy_; }
    void pauseFades() { clock_.pause(); }
    void setMarkingsVisible(bool visible) { markingsVisible_ = visible; }
    void setBuildingLines(bool on) { buildingLines_ = on; }   // outlines around flat buildings; the iPhone shows none
    // Indoor maps: the chosen floors. A change fades: the floors shown until now go out while the new ones come in (OURS; the iPhone switches at once).
    void setFloors(const ShownFloors& floors) {
        if (floors.chosen == floors_.chosen) return;
        floorsBefore_ = std::move(floors_); floors_ = floors; floorFade_ = 0;
        if (labels_) { labels_->setFloors(floors_); labelRetry_ = true; }
    }
    void setHiddenPlaces(bool icons, const HiddenPlace& place) { if (labels_ && labels_->setHidden(icons, place)) labelRetry_ = true; }
    // Looks of the map (mesh.hpp kLook...): a style key = style zoom + kLookKeys x look. from >= 0: tiles still show look `from`, moving to the
    // drawn key's look by mix 0..1; buildings 0..1 = navigation colours of raised buildings. lookReady: every tile drawn since expectLook had it.
    static constexpr int kLookKeys = 100;
    void setLook(int from, float mix, float buildings, bool busy) { lookFrom_ = from; lookMix_ = mix; navBuildings_ = buildings; lookBusy_ = busy; }
    void expectLook() { lookReady_ = false; }
    bool lookReady() const { return lookReady_; }
    void setBuildings3d(bool on) { buildings3d_ = on; }   // 3D switch: walls/landmarks rise only while on
    void setCamera(const CameraState& camera) { camera_=camera; }
    // Purpose: the zoomed-out globe (owner 2026-12-16). Invocation: core, every drawn frame, before drawTiles: the frame's
    // geocentric view while the iOS spline gate is open (adjusted centre zoom <= 13), nullptr for the flat map.
    // Contract: globe frames draw layers 0/1 through map_globe.vert with one storage-buffer record per drawn tile, black space
    // behind, no screen-rect clips, no labels yet (S4). Verification: Actions globe_check + emulator globe screenshots.
    void setGlobe(const globe::View* view) { globeOn_ = view != nullptr; if (view) globeView_ = *view; }
    void setGlobeCap(std::uint32_t argb) { globeCapArgb_ = argb; }   // north polar cap of the globe ground (styled water)
    // Globe ground (item 5, ground_gpu.hpp): iOS DaVinci land/ocean colours from style-58 tiles. core uploads built tiles and
    // names the keys a globe frame draws; drawTiles paints them right after the base-area pass (they cover the style-1
    // areas where present; lines, roads, latitude lines and labels stay on top). Missing keys leave the style-1 areas.
    bool uploadGround(const TileKey& key, const ground::GroundTile& tile, std::string& error) {
        return ground_ && ground_->upload(key, tile, frameNumber_, error);
    }
    bool hasGround(const TileKey& key) const { return ground_ && ground_->has(key); }
    // Item 13 landmarks: models the last perspective frame placed but could not draw (not on the GPU), and their upload.
    std::vector<VkLandmarks::Key> landmarkMissing() const { return landmarkMissing_; }
    bool uploadLandmark(const VkLandmarks::Key& key, const landmark::Model& model, std::string& error) {
        return landmarks_ && landmarks_->upload(key, model, frameNumber_, error);
    }
    std::size_t landmarkBytes() const { return landmarks_ ? landmarks_->bytes() : 0; }
    // Satellite mode (style-7 imagery): this frame's tiles (geom = the tile square drawn, tex = the image used, crop = its
    // sub-rectangle when an ancestor stands in), resident check and upload.
    struct SatPlan { TileKey geom, tex; float crop[4]; };
    // holes = squares of the view that have no image at all yet: an old photo over one stays until there is (sat_fade.hpp).
    void setSatelliteDraws(std::vector<SatPlan> plan, std::vector<TileKey> holes, bool on) {
        satelliteOn_ = on;
        if (on) satellitePlan_.set(std::move(plan), std::move(holes)); else satellitePlan_.clear();
    }
    bool hasSatellite(const TileKey& key) const { return satellite_ && satellite_->has(key); }
    bool uploadSatellite(const TileKey& key, const satellite::Image& image, std::string& error) {
        if (image.heights) return satellite_ && satellite_->upload(key, int(image.heights->width), int(image.heights->height),
                                                                   reinterpret_cast<const std::uint8_t*>(image.heights->metres.data()), frameNumber_, error, true);
        if (image.block && !astc_) { error = "this graphics chip does not read ASTC pictures"; return false; }
        return satellite_ && satellite_->upload(key, image.width, image.height, image.rgba.data(), frameNumber_, error, false, image.block != 0);
    }
    // Shaded ground of the hiking map (hiking.hpp ShadeLook; pictures come through uploadSatellite). strength 0 = off; both ways it fades like Apple's 0.4 s.
    void setShade(std::uint32_t dark, std::uint32_t bright, float strength, int maxZoom) { shadeOn_ = strength > 0; if (shadeOn_) { shadeDark_ = float(dark & 0xffffffu); shadeBright_ = float(bright & 0xffffffu); shadeStrength_ = strength; shadeZoom_ = maxZoom; } }
    // Mountains of the satellite view (sat_heights.hpp): how far the ground is raised in the next pictures (0 = flat) and the height drawn at zero.
    void setSatelliteRelief(float strength, double zero) { satReliefStrength_ = strength; satReliefZero_ = zero; }
    // Camera height above the ground in metres on the globe, as of the last picture (below zero = no globe picture yet).
    double globeAltitude() const { return std::sqrt(globeView_.eye[0] * globeView_.eye[0] + globeView_.eye[1] * globeView_.eye[1] + globeView_.eye[2] * globeView_.eye[2]) - 6378137.0; }
    std::size_t satelliteTiles() const { return satellite_ ? satellite_->count() : 0; }
    // App pins / route lines (marks_gpu.hpp, map API for the REA screens): core sets the frame's marks (map-surface pixels,
    // projected with the same camera) before drawTiles; a fade-only frame keeps the last ones (same camera).
    void setMarks(MarkFrame frame) { marksFrame_ = std::move(frame); }
    /// Pieces of the screen that show the map blurred, in map-surface pixels; empty = none. Kept until the next call.
    void setGlass(std::vector<GlassPiece> pieces, float saturation) { glassPieces_ = std::move(pieces); glassSaturation_ = saturation; }
    // Terrain-on factor G of the last drawn frame (route lines rise by height * G like the raised roads; one frame behind).
    float terrainG() const { return terrainG_; }
    // The height that is drawn at zero in the 3D street view: the ground under the middle of the screen, metres above the sea (0 = flat map).
    double streetZero() const { return streetZero_; }
    bool streetZeroKnown() const { return streetZeroKnown_; }
    bool streetZeroMoving() const { return streetZeroMoving_; }
    // Ground metres at lat/lon (degrees) from the finest loaded street-detail elevation raster (the one point labels use), NaN
    // where none is loaded (0 is a real height: sea level). Render thread, this frame only. Pins / the location dot / route lines
    // follow the raised ground with it (height audit: iOS MercatorTerrainAnchor::followsTerrain, DrapingLogic).
    struct GroundSampler {
        struct Tile { TileKey key; const ElevationRaster* raster; };
        std::vector<Tile> tiles;
        double area[4] = {1, 1, -1, -1};   // south, west, north, east of the loaded ground; inverted = none
        const SatRelief* relief = nullptr;   // satellite view: its mountains instead, already raised metres
        float at(double lat, double lon) const;
    };
    GroundSampler groundSampler() const;
    void markImage(int id, int width, int height, std::vector<std::uint8_t> rgba) { if (marks_) marks_->setImage(id, width, height, std::move(rgba)); }
    void markImageRelease(int id) { if (marks_) marks_->releaseImage(id); }
    std::size_t satelliteBytes() const { return satellite_ ? satellite_->bytes() : 0; }
    std::size_t landmarkModels() const { return landmarks_ ? landmarks_->count() : 0; }
    // Flyover (item 13c-S2, satellite mode under the tilted/rotated camera): this frame's tiles (core.cpp draw list: centre,
    // local zero above the ellipsoid = tile ground - shared datum, fade alpha, clip rectangle in its local metres), upload,
    // residency and the GPU budget. Drawn right after the satellite imagery, only on the near perspective camera.
    struct FlyDraw { TileKey key; double lat, lon, h; float alpha; float clip[4]; };
    void setFlyoverDraws(std::vector<FlyDraw> draws) { flyDraws_ = std::move(draws); }
    bool uploadFlyover(const flyover::Tile& tile, std::string& error) { return flyover_ && flyover_->upload(tile, frameNumber_, error); }
    bool hasFlyover(const TileKey& key) const { return flyover_ && flyover_->has(key); }
    bool flyoverInfo(const TileKey& key, double& lat, double& lon, double& ground) const { return flyover_ && flyover_->info(key, lat, lon, ground); }
    void evictFlyover(const std::set<TileKey>& protect, std::size_t budget, double cx, double cy) {
        if (flyover_) flyover_->evict(protect, budget, cx, cy, frameNumber_);
    }
    std::size_t flyoverBytes() const { return flyover_ ? flyover_->bytes() : 0; }
    std::size_t flyoverTiles() const { return flyover_ ? flyover_->count() : 0; }
    int flyoverPendingSorts() const { return flyPending_; }
    int flyoverSorts() const { return flySorts_; }
    void setGroundKeys(std::vector<TileKey> keys) { groundKeys_ = std::move(keys); }
    std::size_t groundBytes() const { return ground_ ? ground_->bytes() : 0; }
    std::size_t groundTiles() const { return ground_ ? ground_->tileCount() : 0; }
    // Sky (S2) colours from the style query {5:7}: mid = PID 92 (sky fill), horizon = PID 238 (iOS SkyLogic).
    void setSkyColours(std::uint32_t midArgb, std::uint32_t horizonArgb) { skyMidArgb_ = midArgb; skyHorizonArgb_ = horizonArgb; }
    enum class Result { Presented, Retry, Recreate, Failed };
    const std::string& describe() const { return description_; }
    void setFingerTime(std::int64_t ns) { fingerAt_ = ns; }   // when the finger was where the next picture has it (monotonic clock), 0 = no move
    void setDensity(float density) { density_ = density > 0 ? density : 1.f; }   // pixels per point (Android dpi / 160)
    // True once after the first presented frame that carries a newly uploaded tile (core logs time since start).
    bool takeJustPresentedScene() { const bool v = justPresentedScene_; justPresentedScene_ = false; return v; }
    float logicalWidth() const { return static_cast<float>(logical_.width); }
    float logicalHeight() const { return static_cast<float>(logical_.height); }

    // Slice 3a: every tile of every layer has its own GPU geometry (charter rule 3: one vertex buffer per tile).
    struct TileId {
        std::uint8_t layer;   // 0 = base (style 1), 1 = roads (style 20), 2 = flat detail (style 58)
        TileKey key;
        std::uint64_t revision = 0;   // content generation; token-only renewal does not change it
        bool operator<(const TileId& o) const { return revision != o.revision ? revision < o.revision : layer != o.layer ? layer < o.layer : key < o.key; }
        bool operator==(const TileId& o) const { return revision == o.revision && layer == o.layer && key == o.key; }
    };
    // Build-once change (2026-12-10): copies the compact mesh (8-byte vertices, then chunk-local 16-bit indices) into ONE buffer
    // and frees the CPU copy (charter rule 1); `batches` are the mesh styled for `styleZoom`. The tile keeps its small
    // MeshStyle so later zooms are restyled without rebuilding or re-uploading geometry. Logs one "vk upload tile" line.
    bool uploadTile(const TileId& id, std::shared_ptr<TileMesh> mesh, int styleZoom, std::vector<DrawBatch> batches,
                    const char* source, std::string& error);
    bool hasTile(const TileId& id) const { return tiles_.count(id) != 0; }
    bool hasStyle(const TileId& id, int styleZoom) const;   // batches for exactly this style zoom exist
    std::uint64_t labelLayouts() const { return labels_ ? labels_->layouts() : 0; }
    std::vector<LabelTap> labelTaps() const { return labels_ ? labels_->taps() : std::vector<LabelTap>{}; }   // render thread
    int frameStyleZoom() const { return lastFrameZoom_; }   // style zoom the last frame drew all tiles with (-1 = none yet)
    std::shared_ptr<const MeshStyle> styleOf(const TileId& id) const;
    // Stores batches for another style zoom; ignored (false) when the tile is gone or was replaced by a different mesh.
    bool setStyle(const TileId& id, const MeshStyle* owner, int styleZoom, std::vector<DrawBatch> batches);
    std::size_t tileCount() const { return tiles_.size(); }
    std::size_t layerBytes(std::uint8_t layer) const { return layerBytes_[layer]; }
    // Called AFTER drawTiles: drops least recently drawn tiles while the count exceeds `keep` or a layer exceeds its byte
    // budget. Never a pinned dependency (including empty content), tile drawn this frame or uploaded in the last 2 frames; buffers are destroyed after
    // their fence. Returns what it dropped (core logs it).
    // Owner request 2026-12-14 (memory list item 1, OUR policy, not iOS): besides the count/budget, a tile whose centre is
    // more than kFarHalfScreens view half-sizes from the camera centre, or more than 2 levels from every level that layer
    // currently has pinned,
    // is "far" and dropped even under budget; each layer's byte limit is min(budget, max(4 MB, 3 x bytes drawn in the last
    // 2 frames)); candidates go farthest first. Dropped tiles reload from the built-tile disk cache, not the network.
    struct Evicted { TileId id; std::size_t bytes; bool far = false; };
    std::vector<Evicted> evict(std::size_t keep, const std::size_t budget[kMeshLayers]);
    // Purpose: Android onTrimMemory (memory list item 2). Invocation: render thread, while no frame is being recorded.
    // Contract: waits for the GPU, drops every tile (all=true, TRIM_MEMORY_BACKGROUND) or every tile not pinned by the last
    // view (all=false, TRIM_MEMORY_UI_HIDDEN), and releases the label atlas, glyph cache and label units. Logged by core.
    struct Trimmed { std::size_t tiles = 0, tileBytes = 0, atlasPages = 0, atlasBytes = 0, glyphs = 0; };
    Trimmed trimMemory(bool all);
    // Purpose: protect selected coverage including valid-empty tiles before byte-budget eviction.
    // Invocation: core sets the complete frame dependency set; verification: CI coverage/gesture checks.
    void pin(std::set<TileId> ids) { pinned_ = std::move(ids); }
    // core::addPlaceItems creates these from admitted coverage; TileFades may retain/reclip copies during replacement.
    // id.key remains the geometry's resource coordinates; region is its geographic clip; family groups transition clocks.
    // Several items can reference one GPU tile. Style zoom is not part of TileId and can change without another upload.
    // Trace id/family/region together with both opacities and the final submit/present result, not a tile count alone.
    struct DrawItem {
        using Identity=TileId;
        TileId id;
        TileKey family,region; // joint selection identity and exact dyadic world clip
        float opacity=1,opacityThin=1;   // for solid and for see-through paint (tile_fade.hpp)
        std::uint64_t paintStage=0;
        std::uint64_t wave=0;   // its paintStage before the stages were joined: tiles of one wave never overlap
        bool leaving=false;     // an old piece under the new one that replaces it (tile_fade.hpp)
        float transform[4];   // tile -> logical clip (camera.cpp tileTransform)
        bool clip;            // fallback ancestor: draw only inside `rect` (iOS fallback node for one missing tile)
        float rect[4];        // logical pixels x0, y0, x1, y1
    };
    struct FrameStats {
        std::size_t tiles = 0, batches = 0, vertices = 0;
        // Purpose: distinguish renderer wall waits from command-recording cost in the existing auto-uploaded summary.
        // Invocation: drawTiles -> core render summary. Contract: five disjoint steady-clock intervals, not GPU timestamps
        // or thread CPU time; fence, acquire/retirement, record, submit and present. No per-frame log or extra GPU wait.
        // Verification: Actions frame diagnostics and unchanged tour; reported maxima need not belong to one frame.
        std::array<double, 5> wallStages{};
        VkLabels::Stats labels;
        std::size_t footprints=0,solidTriangles=0,indoor=0;
        // Actual colour submissions, not decoded features or stencil masks; reported at the existing summary cadence.
        std::size_t detailSurfaces = 0, detailLanes = 0, detailCrosswalks = 0;
        // Map-pass command counts (labels count their own): issued vs identical repeats skipped.
        std::size_t pushes = 0, scissors = 0, commandsSkipped = 0;
    };
    // Areas tile by tile, then road casing and road fill, each pass stable-sorted by Apple order over all drawn tiles.
    // Each tile draws with its batches for `styleZoom`, or the nearest style zoom it has until the restyle arrives.
    Result drawTiles(const std::vector<DrawItem>& items, int styleZoom, std::uint32_t background, std::string& error,
                     double& cpuMs, FrameStats& stats,bool sceneChanged=true);

private:
    bool createSwapchain(std::string& error);
    void destroySwapchain();
    bool createPipelines(std::string& error, bool onlyShade = false);
    bool createGlobeResources(std::string& error);
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const;
    void retire(VkBuffer buffer, VkDeviceMemory memory, std::uint64_t lastFrame);
    void destroyRetired(bool all);
    bool physicalScissor(const float rect[4], VkRect2D& out) const;

    ANativeWindow* window_;
    CameraState camera_;
    // Purpose: one acquired-frame clock and reusable draw scratch for both fade owners.
    // Invocation: render thread only. Contract: source geometry remains immutable; alpha-only frames
    // change pushes, not retained buffers. Session counters outlive this device. Actions verifies receipts.
    FrameClock clock_;FadeTotals& fades_;FadeTotals loggedFades_;
    TileFades<DrawItem> tileFades_;
    std::vector<DrawItem> paintItems_;
    // Owner-designed 0.5 s fades of [0] flat detail streets (layer 2) and [1] buildings (layer 3); the last drawn items of a
    // layer are kept so a fade-out can keep drawing them (re-placed for the current camera) after core stops sending them.
    std::array<LayerFade,2> layerFades_{};
    LayerFade shadeFade_{};   // the shaded ground of the hiking map
    bool shadeOn_ = false, shadeTried_ = false, shadeReady_ = false; float shadeDark_ = 0, shadeBright_ = 0, shadeStrength_ = 0; int shadeZoom_ = 0;
    VkDescriptorSetLayout shadeSetLayout_ = VK_NULL_HANDLE; VkPipelineLayout shadeLayout_ = VK_NULL_HANDLE;
    std::map<VkPipeline, VkPipeline> shadePipes_;   // area pipeline -> the same one with shading; made when first needed
    LayerFade paintFade_{1.f,true}, outlineFade_{};   // the switches for road paint and for the lines around flat buildings
    std::array<std::vector<DrawItem>,2> layerRetained_;
    std::array<bool,2> layerFadeWasActive_{};
    std::array<std::size_t,6> commandCounts_{}; // per-second: map pushes, scissors, skipped; label binds, pushes, skipped
    std::vector<VkLabels::Tile> textTiles_;
    struct Live;
    std::vector<Live> live_;
    std::vector<std::pair<const Live*,const DrawBatch*>> run_;
    std::vector<std::uint8_t> shownFloors_;        // scratch: which floors of a tile are painted, by DrawBatch::floor
    std::vector<std::uint64_t> sheets_;   // drawTiles: the layers of street pieces with heights of their own, bottom first
    std::vector<std::size_t> buildingSelection_; // render-owned scratch; grid order is restored before submission
    std::vector<TileId> solidDrawn_;
    CameraState layoutCamera_;
    bool labelRetry_=true,fadeWasActive_=false;double fadeLogAt_=0;
    double nameWait_=-1;   // since when changed names wait for their next layout (navcam name_timer.rs), -1 = nothing waits
    bool buildingLines_ = false;
    bool markingsVisible_ = true; // render-owned display option; skips only style58 lane/crosswalk passes
    int lookFrom_ = -1; float lookMix_ = 1, navBuildings_ = 0; bool lookBusy_ = false, lookReady_ = false;   // setLook, each frame
    // The whole style zoom the colours have faded to (-1 = none yet): moves to the camera's in kStyleSeconds and is never more than one behind.
    static constexpr double kStyleSeconds = .5;
    double styleAt_ = -1; bool styleBusy_ = false;
    std::vector<std::vector<DrawBatch>> mixed_;   // this frame's tiles between two looks
    bool buildings3d_ = false;    // 3D switch (core.cpp buildings3d), copied each frame
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    std::uint32_t queueFamily_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkFormat colorFormat_ = VK_FORMAT_UNDEFINED, stencilFormat_ = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkSurfaceTransformFlagBitsKHR transform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkExtent2D extent_{}, logical_{};
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> rendered_;
    VkImage stencilImage_ = VK_NULL_HANDLE;
    VkDeviceMemory stencilMemory_ = VK_NULL_HANDLE;
    VkImageView stencilView_ = VK_NULL_HANDLE;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkRenderPass glassMapPass_ = VK_NULL_HANDLE;      // the map pass of a frame with frosted glass
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline stencilPipe_ = VK_NULL_HANDLE, coverPipe_ = VK_NULL_HANDLE, linePipe_ = VK_NULL_HANDLE,
               groundDepthPipe_ = VK_NULL_HANDLE,   // linePipe_ + depth test/write: raised street ground (terrain-on step 4)
               lineMaskPipe_ = VK_NULL_HANDLE,solidPipe_ = VK_NULL_HANDLE,fadeSurfacePipe_ = VK_NULL_HANDLE,
               fadeGroundPipe_ = VK_NULL_HANDLE, groundDepthOnlyPipe_ = VK_NULL_HANDLE, globeFadeSurfacePipe_ = VK_NULL_HANDLE,   // fade-claim with height test, its depth, on the globe
               solidGlobePipe_ = VK_NULL_HANDLE, solidGlobeDepthPipe_ = VK_NULL_HANDLE,   // items 11-13: buildings under the perspective camera
               globeGroundDepthOnlyPipe_ = VK_NULL_HANDLE, globeGroundDepthPipe_ = VK_NULL_HANDLE;   // map_globe + depth test/write: raised ground, 3D-button view
    // Globe path (see setGlobe): own pipeline layout = map push block + one read-only storage buffer of tile records,
    // the four map pipelines with map_globe.vert, and one persistently mapped record buffer per frame in flight.
    static constexpr std::size_t kGlobeRecords = 1024;   // OURS: records per frame (384 B each); overflow is logged and skipped
    static constexpr std::size_t kGlobeHeaderBytes = 16;  // map_globe.vert Records: vec4 horizon, then records (std430 offset 16)
    bool globeOn_ = false, layoutGlobe_ = false;          // layoutGlobe_: globe state of the last label layout
    globe::View globeView_{};
    VkDescriptorSetLayout globeSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout globeLayout_ = VK_NULL_HANDLE;
    VkPipeline globeStencilPipe_ = VK_NULL_HANDLE, globeCoverPipe_ = VK_NULL_HANDLE, globeLinePipe_ = VK_NULL_HANDLE,
               globeLineMaskPipe_ = VK_NULL_HANDLE;
    // Globe ground (F2, shaders/globe_base.*): full-screen ellipsoid hit, own push-only layout.
    VkPipelineLayout globeBaseLayout_ = VK_NULL_HANDLE;
    VkPipeline globeBasePipe_ = VK_NULL_HANDLE;
    std::uint32_t globeCapArgb_ = 0xFF8DD5F6u;
    // Globe sky (S2, shaders/sky_atmo.* + sky_stars.*, globe::sky): atmosphere ring (201 vec4 + 600 UInt16, iOS
    // buildAtmosphereModel) and 10000 stars (vec4) in one host-visible buffer, drawn before the globe ground.
    // Fallback colours = iOS kSkyDayDefaultFillColor (0.71, 0.87, 0.93) / kSkyDayDefaultHorizonColor (0.93) as sRGB bytes.
    static constexpr std::uint32_t kSkyRimVertices = 201, kSkyIndices = 600;
    static constexpr VkDeviceSize kSkyIndexOffset = kSkyRimVertices * 16, kSkyStarOffset = kSkyIndexOffset + kSkyIndices * 2;
    VkPipelineLayout skyLayout_ = VK_NULL_HANDLE;
    VkPipeline skyAtmoPipe_ = VK_NULL_HANDLE, skyStarsPipe_ = VK_NULL_HANDLE;
    VkBuffer skyBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory skyMemory_ = VK_NULL_HANDLE;
    std::uint32_t skyStarCount_ = 0;
    bool largePoints_ = false;   // VkPhysicalDeviceFeatures::largePoints enabled: stars use the density as point size
    std::uint32_t skyMidArgb_ = 0xFFB5DEEDu, skyHorizonArgb_ = 0xFFEDEDEDu;
    // Globe ground grid (F2b): one shared kGlobeGrid x kGlobeGrid cell mesh over the unit tile (MeshVertex, UInt16 indices),
    // drawn under every globe tile with that tile's record, so the background follows the same bent surface as its areas.
    static constexpr std::uint32_t kGlobeGrid = 64;
    static constexpr std::uint32_t kGlobeGridIndices = kGlobeGrid * kGlobeGrid * 6;
    static constexpr VkDeviceSize kGlobeGridIndexOffset = (kGlobeGrid + 1) * (kGlobeGrid + 1) * 8;   // sizeof(MeshVertex)
    VkBuffer globeGridBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory globeGridMemory_ = VK_NULL_HANDLE;
    VkDescriptorPool globePool_ = VK_NULL_HANDLE;
    struct GlobeFrame { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; void* mapped = nullptr; VkDescriptorSet set = VK_NULL_HANDLE; };
    GlobeFrame globeFrames_[2];
    std::size_t globeOverflowLogged_ = 0;
    std::unique_ptr<VkLabels> labels_;
    std::unique_ptr<VkGround> ground_;
    std::unique_ptr<VkLandmarks> landmarks_;          // item 13: DVas landmark models (landmark_gpu.hpp)
    std::unique_ptr<VkSatellite> satellite_;          // satellite mode imagery (sat_gpu.hpp)
    std::unique_ptr<VkMarks> marks_;                  // app pins / route lines (marks_gpu.hpp)
    std::unique_ptr<VkGlass> glass_;                  // the map blurred behind the trip screen (glass_gpu.hpp)
    std::vector<GlassPiece> glassPieces_; float glassSaturation_ = 1; bool glassFailed_ = false, glassLogged_ = false;
    void prepareGlass(bool canCopy);
    MarkFrame marksFrame_;
    std::unique_ptr<VkFlyover> flyover_;              // item 13c-S2: Apple Flyover tiles (flyover_gpu.hpp)
    std::vector<FlyDraw> flyDraws_;
    int flyPending_ = 0, flySorts_ = 0;                // last frame: splat tiles waiting for a re-sort / re-sorts done
    SatFades<SatPlan> satellitePlan_;
    float satReliefStrength_ = 0;
    double satReliefZero_ = 0;
    bool nightShown_ = false;   // last logged state of the night side
    bool satelliteOn_ = false;
    bool landmarkFading_ = false;   // a flat special building is still fading in
    std::vector<VkLandmarks::Key> landmarkMissing_;   // keys placed this frame without a resident model
    std::vector<std::pair<std::uint64_t, std::uint64_t>> treeKeys_;   // step 5: (model, map) groups of one tile, reused
    std::array<std::vector<float>, 3> treeInst_;                     // step 5: one group's instances (20 floats each) per level of detail, reused
    std::uint64_t treesDrawn_ = 0;                                   // step 5: tree instances drawn (logged with the frame stats)
    bool astc_ = false;                               // device samples VK_FORMAT_ASTC_8x8_UNORM_BLOCK
    std::vector<TileKey> groundKeys_;
    std::vector<std::pair<TileKey, std::uint32_t>> groundDraw_;   // this frame's (key, globe record index)
    static constexpr std::size_t kGroundKeep = 32;               // OURS: resident ground tiles (~1.4 MB each at z1)
    static constexpr std::size_t kGroundBudget = 64u << 20;
    struct Frame { VkCommandPool pool = VK_NULL_HANDLE; VkCommandBuffer cmd = VK_NULL_HANDLE; VkSemaphore acquired = VK_NULL_HANDLE; VkFence fence = VK_NULL_HANDLE; };
    Frame frames_[2];
    std::uint32_t frame_ = 0;
    struct GpuTile {
        VkBuffer buffer = VK_NULL_HANDLE;           // vertices at 0, indices at indexOffset
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize allocBytes = 0, indexOffset = 0;
        VkIndexType indexType = VK_INDEX_TYPE_UINT16;
        float quant[4] = {1, 1, 0, 0};              // mesh quantisation, folded into the tile transform per draw
        std::shared_ptr<const MeshStyle> style;     // per-feature table for restyling (small)
        std::vector<MeshChunk> chunks;             // immutable UInt16 index domains, shared by every style
        PieceBlocks blocks;                        // a piece of this tile draws only its own part
        std::vector<MeshChunk> solidChunks;
        VkDeviceSize solidVertexOffset=0,solidIndexOffset=0;
        std::size_t solidIndexCount=0;
        float heightScale=1;
        // Street-detail ground heights (TileMesh::heights) at heightOffset, binding 1; heightMetres 0 = tile has none.
        VkDeviceSize heightOffset=0;
        float heightMetres=0;
        std::map<int, std::shared_ptr<const PreparedBatches>> styled; // exact zoom; identical draws share bounds/index, at most4 keys
        // Last successfully presented style: leaving geometry keeps this look while its replacement fades in.
        // Shared ownership preserves it through style-cache pruning; tile eviction releases it.
        std::shared_ptr<const PreparedBatches> shownStyle;
        int shownStyleKey = -1, fadeStyleKey = -1;
        double shownStyleAt = -1;
        std::size_t vertexCount = 0, indexCount = 0;
        std::uint64_t lastFrame = 0;                // frame number that last drew it (set at upload: protected 2 frames)
        double lastUsed = 0;                        // clock_ time of that
        std::vector<iosmaps::TreeInstance> landmarks;   // style-73 ch147 placements (item 13), CPU only
    };
    std::map<TileId, GpuTile> tiles_;
    std::set<TileId> pinned_;
    ShownFloors floors_, floorsBefore_;
    float floorFade_ = 1;                          // 0..1 of the change to floors_
    std::size_t layerBytes_[kMeshLayers] = {};      // independent base, roads and detail allocation budgets
    struct Retired { VkBuffer buffer; VkDeviceMemory memory; std::uint64_t lastFrame; };
    std::vector<Retired> retired_;
    std::uint64_t frameNumber_ = 0;       // frames submitted so far; frame N's fence is waited before frame N+2 records
    bool newTileSincePresent_ = false;
    bool retainedPresentation_ = false; // report actual reused resources only after their first new-surface presentation
    std::chrono::steady_clock::time_point lastPresentLog_{};
    bool justPresentedScene_ = false;
    // Purpose: locate in-app recording stalls without an external phone connection.
    // Invocation: every successfully presented drawTiles call, including fade-only frames.
    // Contract: render-thread-owned, constant storage; one auto-uploaded report per second of drawing.
    // Parts belong to the same worst record interval: setup, label preparation, map, label draw/end.
    // Verification: source parsing and interval-order checks; phone timing awaits an authorized build.
    std::array<double, 4> worstRecordParts_{};
    std::array<std::size_t, 2> worstBuildingWork_{}; // candidate/total batch counts from the same worst-record frame
    double worstRecordMs_ = 0;
    // When a picture was really on the screen (VK_GOOGLE_display_timing), counted from its start and from the finger it shows.
    struct Sent { std::uint32_t id = 0; std::int64_t started = 0, finger = 0; };
    bool displayTiming_ = false;
    std::uint32_t presentId_ = 0;
    std::int64_t fingerAt_ = 0;
    std::array<Sent, 16> sent_{};
    std::vector<double> startToScreen_, fingerToScreen_;   // ms, this second
    std::size_t recordSamples_ = 0;
    bool worstRecordLayout_ = false;
    std::chrono::steady_clock::time_point lastRecordReport_{};
    // Graphics-chip time per frame (owner 2026-12-18 lag list item 4): two timestamps per frame slot, written at the start
    // and end of the command buffer, read after that slot's fence; reported per second next to the record breakdown.
    VkQueryPool timestamps_ = VK_NULL_HANDLE;
    double timestampMsPerTick_ = 0;
    std::uint64_t timestampMask_ = 0;
    bool timestampWritten_[2]{};
    double gpuMsMax_ = 0, gpuMsSum_ = 0;
    // Every slow picture is logged with what was in it (owner 2026-12-25 "If it only shows one worst frame then you mis all the others"):
    // graphics time over one 90 Hz step, or more than 8 ms spent on writing its commands. The good ones go into one average to compare with.
    // As Google's tools do it: JankStats reports every frame with the state of the app during it (developer.android.com/topic/performance/jankstats),
    // Android Performance Tuner counts every frame in time ranges and uploads the counts (developer.android.com/games/sdk/performance-tuner/custom-engine).
    static constexpr std::array<double, 7> kTimeRanges{2, 4, 8, 11.1, 16.7, 22.2, 33.3};   // ms, the last range is everything above
    std::array<std::size_t, 8> gpuRanges_{}, cpuRanges_{};
    struct Picture { double gpu = 0; std::array<double, 4> parts{}; double gapMs = 0; std::size_t tiles = 0, batches = 0, vertices = 0, solid = 0, models = 0, letters = 0, letterBytes = 0, fading = 0; float zoom = 0; bool moving = false, layout = false, scene = false; };
    std::array<Picture, 2> pictures_{};   // the graphics time of a picture is read two pictures later
    std::vector<Picture> slowPictures_;
    Picture goodSum_{};
    std::size_t goodPictures_ = 0, letterBytesSeen_ = 0;
    // Item 8 (owner 2026-12-21 "stutters while touching"): one log line per late frame (present gap > 50 ms), max 10 a
    // second, so each hitch can be split into GPU time, render-thread record parts and time spent outside drawTiles.
    std::chrono::steady_clock::time_point lastPresentAt_{};double lastGpuMs_ = 0;std::size_t hitchLogs_ = 0;
    std::chrono::steady_clock::time_point hitchWindow_{};
    std::size_t gpuSamples_ = 0;
    // Road style consistency (owner 2026-12-18 road flicker): frames per second, and how many drew base/road tiles with
    // more than one style zoom; lastFrameZoom_ = the style zoom the last frame drew (core restyles tiles to it).
    std::size_t styleFrames_ = 0, styleMixedFrames_ = 0;
    // Item 20 (owner "Missing brudg", roads gone at zoom 16.8): raised-road (layer 6) tiles drawn this second with zero
    // batches, the first one's key and the style zoom it was drawn with vs the frame's. Logged once a second.
    std::size_t emptyRoadDraws_ = 0; TileKey emptyRoadKey_{}; int emptyRoadPicked_ = -1, emptyRoadFrame_ = -1;
    int lastFrameZoom_ = -1;
    float density_ = 1.f;
    // iOS terrain-on factor G = e * g * f for this frame (Tile::Transform field 9): street-detail ground lift and building
    // base. e = street-detail layer fade (OURS staging until the coarse ground is raised too), g = groundElevationScale, f = 1.
    float terrainG_ = 0.f;
    // Apple gives its camera the height of the ground (md::CameraLogic::runBeforeLayout 0x1b65af5e0 stores ElevationContext + 0x178 in the camera).
    // Ours lowers everything raised by that height instead, as the satellite view does (sat_heights.hpp): the flat pieces then lie at street height
    // too. Before 2026-12-25 the camera stayed at sea level, so in Denver (1600 m) the streets were above it from zoom 17 on.
    double streetZero_ = 0; bool streetZeroKnown_ = false, streetZeroMoving_ = false;
    void updateStreetZero(const std::vector<DrawItem>& items);
    float streetLit_ = 0.f;   // 0 = flat map, plain colours; 1 = 3D view, street areas fully lit (Apple: 1 - StyleTransitionToFlat)
    float labelLift_ = 0.f;   // G * sin(pitch) used by the last label layout (point labels on raised ground, label_gpu)
    std::string description_;
};
}  // namespace iosmaps::core
