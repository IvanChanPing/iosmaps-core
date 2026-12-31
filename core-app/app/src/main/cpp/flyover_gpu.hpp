#pragma once
// flyover_gpu — Apple Flyover tiles on the GPU (item 13c-S2, satellite mode under the tilted/rotated camera). Claude
// 2026-12-18. Vulkan port of the old test app's live_flyover.hpp (GLES, phone-run 2026-12-02):
//  - each height layer (flyover::Part) = one host-visible vertex buffer (20-byte corners) + its atlas with a full mip chain
//    (RGBA8, or Y R8 + UV RG8 planes from the hardware HEVC decode, converted in the shader) + one descriptor set;
//  - splats = one vertex buffer (flyover.cpp gpuSplats) + two host-visible index buffers (one per frame slot) holding the
//    triangles sorted far -> near; re-sorted when the eye moved more than 2 % of its distance, nearest tiles first, within a
//    3 ms budget per frame (live_flyover SORT_REL / SORT_BUDGET_MS);
//  - draw(): pass 1 meshes (opaque; fading tiles alpha-blended with a depth bias), pass 2 splats far -> near, premultiplied,
//    depth-tested without depth writes. Satellite imagery writes no depth, so it never hides the mesh.
// Render thread only. Retired tiles are freed 2 frames after their last use. Phone look UNVERIFIED (CI builds only).
#include "flyover.hpp"
#include <volk.h>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace iosmaps::core {
class VkFlyover {
public:
    VkFlyover(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily);
    ~VkFlyover();
    VkFlyover(const VkFlyover&) = delete;
    VkFlyover& operator=(const VkFlyover&) = delete;
    bool init(VkRenderPass renderPass, const std::uint32_t* meshVs, std::size_t meshVsBytes, const std::uint32_t* meshFs,
              std::size_t meshFsBytes, const std::uint32_t* splatVs, std::size_t splatVsBytes, const std::uint32_t* splatFs,
              std::size_t splatFsBytes, std::string& error);
    bool upload(const flyover::Tile& tile, std::uint64_t frame, std::string& error);
    bool has(const TileKey& k) const { return tiles_.count(k) != 0; }
    // Centre (degrees) and ground (ellipsoid metres) of a resident tile.
    bool info(const TileKey& k, double& lat, double& lon, double& ground) const;
    struct Draw { TileKey key; float mvp[16]; float clip[4]; float alpha; float eye[3]; };
    // Returns how many splat tiles still wait for a re-sort; sorts = re-sorts done this frame.
    int draw(VkCommandBuffer cmd, const std::vector<Draw>& draws, const float rotation[4], std::uint32_t slot, std::uint64_t frame,
             int& sorts);
    // GPU budget: drop tiles outside `protect`, finest first, then farthest from the world centre (cx, cy), then least
    // recently used (LiveFlyover glFrame step 6), until bytes() <= budget.
    void evict(const std::set<TileKey>& protect, std::size_t budget, double cx, double cy, std::uint64_t frame);
    void trim();
    void destroyRetired(std::uint64_t frame, bool all);
    std::size_t bytes() const { return bytes_; }
    std::size_t count() const { return tiles_.size(); }

private:
    struct Image { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
    struct Buffer { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; void* mapped = nullptr; };
    struct PartGpu {
        Buffer vertices; std::uint32_t count = 0;
        Image tex, texUv; bool yuv = false; float colour[6]{};
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    struct Entry {
        double lat = 0, lon = 0, ground = 0;
        std::vector<PartGpu> parts;
        Buffer splats; std::uint32_t splatVerts = 0;
        Buffer index[2]; std::uint64_t slotVersion[2]{0, 0};
        std::vector<float> centroids;        // x, y, z per splat triangle (local metres)
        std::vector<std::uint32_t> order;    // current far -> near corner indices
        std::uint64_t version = 1; bool sorted = false; float sortedEye[3]{};
        std::size_t bytes = 0; std::uint64_t lastFrame = 0;
    };
    struct Staged { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const;
    bool hostBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, Buffer& out, bool keepMapped, std::string& error);
    // Records the copy (and mip blits) of one image into cmd; the staging buffer is kept in `staged` until the submit ends.
    bool recordImage(VkCommandBuffer cmd, VkFormat format, std::uint32_t w, std::uint32_t h, const std::uint8_t* data,
                     std::size_t bytes, bool mips, Image& out, std::vector<Staged>& staged, std::string& error);
    void sortTile(Entry& e, const float eye[3]);
    void release(Entry& e);
    void releaseImage(Image& im);
    void releaseBuffer(Buffer& b);

    VkDevice device_; VkPhysicalDevice physical_; VkQueue queue_; std::uint32_t queueFamily_;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout meshLayout_ = VK_NULL_HANDLE, splatLayout_ = VK_NULL_HANDLE;
    VkPipeline meshPipe_ = VK_NULL_HANDLE, fadePipe_ = VK_NULL_HANDLE, splatPipe_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    VkFence uploadFence_ = VK_NULL_HANDLE;
    Image dummy_;                                // 1x1 RG8 for binding 1 of RGBA atlases
    bool mipsRgba_ = false, mipsR8_ = false, mipsRg8_ = false;   // linear blit support per format
    static constexpr std::uint32_t kMaxSets = 1024;   // OURS: height layers resident at once (budget keeps far fewer)
    std::map<TileKey, Entry> tiles_;
    std::vector<Entry> retired_;
    std::size_t bytes_ = 0;
};
}  // namespace iosmaps::core
