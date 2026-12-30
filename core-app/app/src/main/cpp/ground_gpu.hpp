#pragma once
// ground_gpu — the globe ground on the GPU (item 5, Claude 2026-12-17): one VkGround owned by VkRenderer uploads each
// style-58 ground tile (ground.hpp GroundTile: 8-byte vertices + UInt16 indices in one host-visible buffer, and four sampled
// images: R8 stack index, RG8 climate, RGBA8 palette, RGBA8 256 x 1 water ramp, one descriptor set) and draws the tiles a
// globe frame asks for with shaders/ground.vert + ground.frag, using the frame's globe record buffer (set 0, bound by
// VkRenderer with globeLayout_; the ground layout shares that set layout and push range, so set 0 stays valid).
// Invocation: render thread only (VkRenderer::uploadGround / drawTiles / evict / trimMemory). Uploads record a one-shot
// command buffer and wait on its fence (OURS: a ground tile arrives a few times per zoom-out, ~1.1 MB of images).
// Lifetime: evicted/trimmed tiles are destroyed only after the last frame that drew them is 2 frames old.
// Verification: Actions compile + emulator/phone globe frames; colours checked on the host (hostcheck/ground_check.cpp).
#include "camera.hpp"
#include "ground.hpp"
#include <volk.h>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace iosmaps::core {
class VkGround {
public:
    VkGround(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily);
    ~VkGround();
    VkGround(const VkGround&) = delete;
    VkGround& operator=(const VkGround&) = delete;
    // Creates the texture set layout, pipeline layout (set 0 = `records`, set 1 = textures, 96-byte push), pipeline,
    // samplers, descriptor pool and upload command pool.
    // vsEcef = ground_ecef.vert (style-79 caps, PoleVertex input, same layout and fragment stage).
    bool init(VkRenderPass renderPass, VkDescriptorSetLayout records, const std::uint32_t* vs, std::size_t vsBytes,
              const std::uint32_t* fs, std::size_t fsBytes, const std::uint32_t* vsEcef, std::size_t vsEcefBytes,
              const std::uint8_t* skyGrey, std::size_t skyGreyBytes, std::string& error);   // skyGrey: 6 x 8 x 8 RGBA8 sRGB faces
    bool upload(const TileKey& key, const ground::GroundTile& tile, std::uint64_t frame, std::string& error);
    bool has(const TileKey& key) const { return tiles_.count(key) != 0; }
    // ECEF box of an uploaded style-79 cap tile (false for style-58 tiles and missing keys): its record is globe::boxRecord.
    bool box(const TileKey& key, double centre[3], double half[3]) const;
    // Draws each uploaded tile of `tiles` (key, globe record index); missing keys are skipped. `push` = the frame's
    // 96-byte map push block (rotation used, the rest overwritten per tile). Returns the number of tiles drawn.
    // lightEcef = globe::dayLight for this frame (per-tile frame conversion inside).
    std::size_t draw(VkCommandBuffer cmd, const std::vector<std::pair<TileKey, std::uint32_t>>& tiles, const float rotation[4],
                     const double lightEcef[3], std::uint64_t frame, float normalW = 1.f, bool preserveHeight = false);
    // Drops least recently drawn tiles beyond `keep` tiles or `budget` bytes (never one drawn in the last 2 frames).
    void evict(std::size_t keep, std::size_t budget, std::uint64_t frame);
    void trim(std::uint64_t frame);             // drops every tile (onTrimMemory / background)
    void destroyRetired(std::uint64_t frame, bool all);
    std::size_t tileCount() const { return tiles_.size(); }
    std::size_t bytes() const { return bytes_; }

private:
    struct Image { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
    struct Tile {
        VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkDeviceSize indexOffset = 0;
        Image images[4];
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::vector<ground::GroundTile::Draw> draws;
        float quant[4]{};
        float params[4]{};   // ground.frag pc.color: climate on, ramp lo, ramp hi, ramp on
        bool ecef = false; double box[6]{};   // style-79 cap (PoleVertex buffer, ecefPipe_)
        std::size_t bytes = 0;
        std::uint64_t lastFrame = 0;
    };
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const;
    bool makeImage(VkFormat format, int w, int h, Image& out, std::string& error);
    void release(Tile& t);

    VkDevice device_; VkPhysicalDevice physical_; VkQueue queue_; std::uint32_t queueFamily_;
    VkDescriptorSetLayout texLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipe_ = VK_NULL_HANDLE, ecefPipe_ = VK_NULL_HANDLE;
    VkSampler nearest_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    Image sky_;   // sky20Grey cube (6 layers, linear RGBA8), shared by every tile's descriptor set (binding 4)
    bool uploadSky(const std::uint8_t* faces, std::size_t bytes, std::string& error);
    VkFence uploadFence_ = VK_NULL_HANDLE;
    static constexpr std::uint32_t kMaxTiles = 64;   // OURS: descriptor sets in the pool (evict keeps fewer)
    std::map<TileKey, Tile> tiles_;
    std::vector<Tile> retired_;
    std::size_t bytes_ = 0;
};
}  // namespace iosmaps::core
