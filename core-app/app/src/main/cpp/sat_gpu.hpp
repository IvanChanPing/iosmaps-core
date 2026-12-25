#pragma once
// sat_gpu — Satellite mode imagery on the GPU (satellite.hpp). VkRenderer owns one VkSatellite: per resident style-7 tile one
// RGBA8 image + descriptor set; one shared 17 x 17 grid mesh (tile-local 0..1, y up); one opaque pipeline (sat.vert/.frag)
// on the globe record layout (set 0 = records, bound by VkRenderer; set 1 = the tile image). draw() takes the frame's list
// of (draw key, texture key, crop, record index / flat transform). Render thread only; retired images freed 2 frames later.
// Mountains (sat_heights.hpp): height tiles live here too, as one-number-per-point images; a raised draw uses a depth-tested pipeline and
// an edge skirt (iOS HeightMeshBuilder) that closes the gaps between neighbours of different detail.
#include "camera.hpp"
#include <volk.h>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace iosmaps::core {
class VkSatellite {
public:
    struct Draw { TileKey tex; float crop[4]; float transform[4]; std::uint32_t record = 0; bool globe = false; float alpha = 1; int face = 0;   // face 2 / 5 = pole photo
                  float dark = 0, sun[3] = {}; TileKey night{}; bool lights = false;   // dark = strength of the night side, sun = direction to it in the axes of the record; night = its city light photo, if there
                  TileKey heights{}; bool raised = false; float relief[4] = {}, area[4] = {}; };   // heights = its height tile, if there (raised); relief / area = sat.vert, relief[3] = 0: flat
    VkSatellite(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily);
    ~VkSatellite();
    VkSatellite(const VkSatellite&) = delete;
    VkSatellite& operator=(const VkSatellite&) = delete;
    bool init(VkRenderPass renderPass, VkDescriptorSetLayout records, const std::uint32_t* vs, std::size_t vsBytes,
              const std::uint32_t* fs, std::size_t fsBytes, std::string& error);
    bool upload(const TileKey& key, int width, int height, const std::uint8_t* rgba, std::uint64_t frame, std::string& error, bool metres = false, bool packed = false);   // metres: floats instead of colours; packed: ASTC 8x8 blocks
    bool has(const TileKey& key) const { return tiles_.count(key) != 0; }
    // One picture for a pipeline of the renderer's own (shaded ground), kept while it is used; null = not here.
    VkDescriptorSet picture(const TileKey& key, std::uint64_t frame) { const auto it = tiles_.find(key); if (it == tiles_.end()) return VK_NULL_HANDLE; it->second.lastFrame = frame; return it->second.set; }
    // records = the frame's bound globe descriptor set (VkRenderer binds it before; flat draws ignore it but the layout needs it).
    std::size_t draw(VkCommandBuffer cmd, const std::vector<Draw>& draws, const float rotation[4], float obliqueCos, std::uint64_t frame);
    void evict(std::size_t keep, std::uint64_t frame);
    void trim();
    void destroyRetired(std::uint64_t frame, bool all);
    std::size_t count() const { return tiles_.size(); }
    std::size_t bytes() const { return bytes_; }
    VkPipelineLayout layout() const { return layout_; }

private:
    struct Tile { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE;
                  VkDescriptorSet set = VK_NULL_HANDLE; std::size_t bytes = 0; std::uint64_t lastFrame = 0; };
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const;
    void release(Tile& t);
    VkDevice device_; VkPhysicalDevice physical_; VkQueue queue_; std::uint32_t queueFamily_;
    VkDescriptorSetLayout texLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipe_ = VK_NULL_HANDLE, fadePipe_ = VK_NULL_HANDLE;   // solid; blended = a photo that fades out
    VkPipeline reliefPipe_ = VK_NULL_HANDLE, reliefFadePipe_ = VK_NULL_HANDLE;   // the same two for raised ground: hidden behind nearer mountains
    VkSampler sampler_ = VK_NULL_HANDLE, heightSampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    VkFence uploadFence_ = VK_NULL_HANDLE;
    VkBuffer mesh_ = VK_NULL_HANDLE; VkDeviceMemory meshMemory_ = VK_NULL_HANDLE; VkDeviceSize indexOffset_ = 0; std::uint32_t indexCount_ = 0, skirtCount_ = 0;
    static constexpr std::uint32_t kMaxTiles = 160;   // OURS: descriptor sets in the pool (evict keeps fewer)
    std::map<TileKey, Tile> tiles_;
    std::vector<Tile> retired_;
    std::size_t bytes_ = 0;
};
}  // namespace iosmaps::core
