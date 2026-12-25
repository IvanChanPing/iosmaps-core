#pragma once
// landmark_gpu — iOS 3D landmark models on the GPU (item 13). VkRenderer owns one VkLandmarks: each built model
// (landmark.hpp Model: 28-byte non-indexed vertices + optional ASTC 8x8 atlas) gets one host-visible vertex buffer, one
// image (the atlas, or a shared 1x1 white image when untextured / when the device has no ASTC sampling) and one
// descriptor set. draw() = one call per placed instance with the instance MVP in push constants. Depth-tested with the
// map's 3D buildings (same render pass depth attachment). Render thread only; retired models freed 2 frames later.
#include "landmark.hpp"
#include <volk.h>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace iosmaps::core {
class VkLandmarks {
public:
    using Key = std::pair<std::uint64_t, std::uint64_t>;   // (DVas asset, material map)
    VkLandmarks(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily, bool astc);
    ~VkLandmarks();
    VkLandmarks(const VkLandmarks&) = delete;
    VkLandmarks& operator=(const VkLandmarks&) = delete;
    // ivs: landmark_inst.vert (instanced trees, step 5); its pipeline reads 80-byte instances (MVP + light) from binding 1.
    bool init(VkRenderPass renderPass, const std::uint32_t* vs, std::size_t vsBytes, const std::uint32_t* fs, std::size_t fsBytes,
              const std::uint32_t* ivs, std::size_t ivsBytes, std::string& error);
    // Instanced trees (terrain-on step 5): beginFrame(slot) once per frame (slot = the renderer's frame-in-flight index) resets
    // that slot's instance arena; drawInstanced copies `count` instances (20 floats each: MVP column-major + light) into it
    // and draws them in one call. Returns how many were drawn (the arena holds kMaxInstances per frame; extra are skipped).
    void beginFrame(unsigned slot);
    std::uint32_t drawInstanced(VkCommandBuffer cmd, const Key& key, const float* instances, std::uint32_t count,
                                const float rotation[4], std::uint64_t frame);
    static constexpr std::uint32_t kMaxInstances = 16384;   // OURS: per frame (80 B each -> 1.3 MB per slot)
    bool upload(const Key& key, const landmark::Model& model, std::uint64_t frame, std::string& error);
    bool has(const Key& key) const { return models_.count(key) != 0; }
    // push: mvp (16 floats, column-major), light (cos yaw, sin yaw, ambient, sun), rotation (4).
    void draw(VkCommandBuffer cmd, const Key& key, const float mvp[16], const float light[4], const float rotation[4], std::uint64_t frame);
    // The model pressed flat and seen from above, for a map that lies flat. iOS keeps the same models there and only takes their height away (one
    // height scale per tile, BaseMapTileDataRenderable::adjustZScale, called by DaVinciGroundRenderLayer::updateWithContext 0x1b7506de0).
    // mvp's third row only orders the model's own parts (near = high). Paints over what is there and leaves depth 1 behind, so streets drawn
    // later lie on it. opacity 0..1; a model just loaded fades in by itself. True = still fading in, draw another picture.
    bool drawFlat(VkCommandBuffer cmd, const Key& key, const float mvp[16], const float light[4], const float rotation[4], float opacity,
                  VkViewport viewport, std::uint64_t frame);
    void evict(std::size_t keep, std::size_t budget, std::uint64_t frame);
    // Leave half the descriptor pool for incoming models while retired sets await their fence.
    // Post-present eviction still applies the byte limit. Check resident and MB in upload logs.
    static constexpr std::size_t residentLimit() { return kMaxModels / 2; }
    void trim();
    void destroyRetired(std::uint64_t frame, bool all);
    std::size_t bytes() const { return bytes_; }
    // The box around a loaded model (3 lowest, 3 highest, model units), null = not loaded. For navcam model_view.rs.
    const float* box(const Key& key) const { const auto it = models_.find(key); return it == models_.end() ? nullptr : it->second.box; }
    std::size_t corners() const { return corners_; }   // triangle corners of trees and special buildings since beginFrame
    std::size_t count() const { return models_.size(); }
    bool astc() const { return astc_; }

private:
    struct Image { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
    struct Entry {
        VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; std::uint32_t indices = 0;
        VkDeviceSize indexAt = 0; VkIndexType indexType = VK_INDEX_TYPE_UINT16; float box[6]{};   // triangles behind the corners in `buffer`; lowest, highest corner
        Image atlas; bool textured = false;
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::size_t bytes = 0; std::uint64_t lastFrame = 0;
        double shown = 0;   // steady clock seconds of its first picture, 0 = none yet
    };
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const;
    bool makeImage(VkFormat format, std::uint32_t w, std::uint32_t h, const std::uint8_t* data, std::size_t bytes, Image& out, std::string& error);
    void release(Entry& e);
    void releaseImage(Image& im);

    VkDevice device_; VkPhysicalDevice physical_; VkQueue queue_; std::uint32_t queueFamily_; bool astc_;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipe_ = VK_NULL_HANDLE;
    VkPipeline instPipe_ = VK_NULL_HANDLE;   // instanced trees (landmark_inst.vert)
    VkPipeline farPipe_ = VK_NULL_HANDLE, depthPipe_ = VK_NULL_HANDLE, fadePipe_ = VK_NULL_HANDLE;   // drawFlat: depth always / depth only / colour at the blend constant
    struct Arena { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; void* mapped = nullptr; std::uint32_t used = 0; };
    Arena arenas_[2];   // one per frame in flight (VkRenderer frames_[2])
    unsigned slot_ = 0;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    VkFence uploadFence_ = VK_NULL_HANDLE;
    Image white_;
    static constexpr std::uint32_t kMaxModels = 256;   // OURS: descriptor sets in the pool (evict keeps fewer; a flat map shows many at once)
    std::map<Key, Entry> models_;
    std::vector<Entry> retired_;
    std::size_t bytes_ = 0, corners_ = 0;
};
}  // namespace iosmaps::core
