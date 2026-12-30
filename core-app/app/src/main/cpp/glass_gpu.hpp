#pragma once
// glass_gpu — frosted glass: the map blurred behind the trip screen's buttons and cards (owner 2026-12-24 "the blur behind the nav buttons and
// all pieces doesn't show up"). The map is a SurfaceView, so Compose cannot read its pixels; the map renderer does it at the end of every frame.
// Port of the test app's GlassBlurPass (GLES) to Vulkan.
//
// How: the finished frame is shrunk to 1/2, 1/4, 1/8 around each piece (blits), blurred at 1/8 (Gaussian, twice each way) and drawn back inside
// the piece's rounded rectangle. Compose then draws the see-through white or black over it. Without pieces nothing here runs and the map pass is
// the same as before.
// Pieces come from Compose (MapGlass.kt -> NativeCore.setGlass -> core.cpp): map-surface pixels, y down.
// If the GPU cannot copy from the screen image or a step fails, the pass stays off and says so once in the log ("glass off: ..."); the pieces are
// then only tinted. Threading: render thread. Check: hostcheck/glass_check.cpp draws it with a software Vulkan and saves pictures.
#include <volk.h>
#include <cstdint>
#include <string>
#include <vector>

namespace iosmaps::core {
struct GlassPiece { float x, y, w, h, radius, alpha; };

class VkGlass {
public:
    VkGlass(VkDevice device, VkPhysicalDevice physical) : device_(device), physical_(physical) {}
    ~VkGlass();
    VkGlass(const VkGlass&) = delete;
    VkGlass& operator=(const VkGlass&) = delete;
    bool init(VkFormat color, const std::uint32_t* vs, std::size_t vsBytes, const std::uint32_t* fs, std::size_t fsBytes, std::string& error);
    bool resize(const std::vector<VkImageView>& screens, VkExtent2D extent, std::string& error);   // the screen images' views, at their size
    void release();                                                                               // before the screen images go
    bool ready() const { return !framebuffers_.empty(); }
    /// screen: finished frame in TRANSFER_SRC layout, left in PRESENT_SRC. logical + rotation: the window and its pre-rotation (rotationFor).
    /// blurPx as in the test app (12 dp); saturation 1 = as it is.
    void record(VkCommandBuffer cmd, std::uint32_t index, VkImage screen, const std::vector<GlassPiece>& pieces, VkExtent2D logical,
                const float rotation[4], float blurPx, float saturation);

private:
    struct Picture { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkExtent2D size{}; };
    struct Push { float dst[4], box[4], look[4], tap[4]; };
    bool pass(VkFormat format, bool screen, VkRenderPass& out, std::string& error);
    bool pipeline(VkRenderPass pass, bool blend, const VkPipelineShaderStageCreateInfo* stages, VkPipeline& out, std::string& error);
    void draw(VkCommandBuffer cmd, VkRect2D rect, VkExtent2D target, Push push);

    VkDevice device_; VkPhysicalDevice physical_;
    VkRenderPass blurPass_ = VK_NULL_HANDLE, screenPass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE; VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline blur_ = VK_NULL_HANDLE, mask_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE; VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[2]{};
    Picture steps_[4];                       // 1/2, 1/4, then the two 1/8 pictures the blur goes back and forth between
    VkFramebuffer small_[2]{};               // of the 1/8 pictures
    std::vector<VkFramebuffer> framebuffers_;   // of the screen images
    VkExtent2D extent_{};
};
}  // namespace iosmaps::core
