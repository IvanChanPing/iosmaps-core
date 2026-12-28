// glass_gpu.cpp — see glass_gpu.hpp.
#include "glass_gpu.hpp"
#include <algorithm>
#include <cmath>

namespace iosmaps::core {
namespace {
constexpr int kDown = 8;       // the blurred picture is 1/8 of the screen each way
constexpr int kReach = 11;     // its pixels around a piece the blur can reach: 2 steps x 4 taps x up to 1.3
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
std::string failed(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")"; }
VkImageMemoryBarrier barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src; b.dstAccessMask = dst; b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}
struct Box { int x0, y0, x1, y1; };   // in pixels of the 1/8 picture
}  // namespace

VkGlass::~VkGlass() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    release();
    for (auto p : {blur_, mask_}) if (p) vkDestroyPipeline(device_, p, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (setLayout_) vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    for (auto p : {blurPass_, screenPass_}) if (p) vkDestroyRenderPass(device_, p, nullptr);
}

bool VkGlass::pass(VkFormat format, bool screen, VkRenderPass& out, std::string& error) {
    VkAttachmentDescription a{};
    a.format = format; a.samples = VK_SAMPLE_COUNT_1_BIT; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.loadOp = screen ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = screen ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = screen ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{}; sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount = 1; sub.pColorAttachments = &color;
    // Before: the copies out of the screen, or the last reads and writes of the small picture. After: the next step samples it.
    VkSubpassDependency d[2]{};
    d[0].srcSubpass = VK_SUBPASS_EXTERNAL; d[0].dstSubpass = 0;
    d[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    d[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    d[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    d[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    d[1].srcSubpass = 0; d[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    d[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT; d[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    d[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; d[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo i{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    i.attachmentCount = 1; i.pAttachments = &a; i.subpassCount = 1; i.pSubpasses = &sub; i.dependencyCount = 2; i.pDependencies = d;
    if (const VkResult r = vkCreateRenderPass(device_, &i, nullptr, &out); r != VK_SUCCESS) { error = failed("glass render pass", r); return false; }
    return true;
}

bool VkGlass::pipeline(VkRenderPass pass, bool blend, const VkPipelineShaderStageCreateInfo* stages, VkPipeline& out, std::string& error) {
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState b{};
    b.blendEnable = blend; b.srcColorBlendFactor = VK_BLEND_FACTOR_ONE; b.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; b.colorBlendOp = VK_BLEND_OP_ADD;
    b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE; b.alphaBlendOp = VK_BLEND_OP_ADD;   // the screen stays opaque
    b.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &b;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo i{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    i.stageCount = 2; i.pStages = stages; i.pVertexInputState = &vin; i.pInputAssemblyState = &ia; i.pViewportState = &vp; i.pRasterizationState = &rs;
    i.pMultisampleState = &ms; i.pColorBlendState = &cb; i.pDynamicState = &ds; i.layout = layout_; i.renderPass = pass;
    if (const VkResult r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &i, nullptr, &out); r != VK_SUCCESS) { error = failed("glass pipeline", r); return false; }
    return true;
}

bool VkGlass::init(VkFormat color, const std::uint32_t* vs, std::size_t vsBytes, const std::uint32_t* fs, std::size_t fsBytes, std::string& error) {
    VkFormatProperties screen, small;
    vkGetPhysicalDeviceFormatProperties(physical_, color, &screen); vkGetPhysicalDeviceFormatProperties(physical_, kFormat, &small);
    constexpr VkFormatFeatureFlags from = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    constexpr VkFormatFeatureFlags both = from | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
    if ((screen.optimalTilingFeatures & from) != from || (small.optimalTilingFeatures & both) != both) { error = "this GPU cannot shrink the screen image"; return false; }
    if (!pass(kFormat, false, blurPass_, error) || !pass(color, true, screenPass_, error)) return false;
    VkResult r;
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR; sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if ((r = vkCreateSampler(device_, &sc, nullptr, &sampler_)) != VK_SUCCESS) { error = failed("glass sampler", r); return false; }
    const VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 1; si.pBindings = &b;
    if ((r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &setLayout_)) != VK_SUCCESS) { error = failed("glass set layout", r); return false; }
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = 2; di.poolSizeCount = 1; di.pPoolSizes = &size;
    if ((r = vkCreateDescriptorPool(device_, &di, nullptr, &pool_)) != VK_SUCCESS) { error = failed("glass descriptor pool", r); return false; }
    const VkDescriptorSetLayout layouts[2] = {setLayout_, setLayout_};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = pool_; ai.descriptorSetCount = 2; ai.pSetLayouts = layouts;
    if ((r = vkAllocateDescriptorSets(device_, &ai, sets_)) != VK_SUCCESS) { error = failed("glass descriptor sets", r); return false; }
    const VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1; li.pSetLayouts = &setLayout_; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &range;
    if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &layout_)) != VK_SUCCESS) { error = failed("glass pipeline layout", r); return false; }
    struct Modules { VkDevice d; VkShaderModule m[2]{}; ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(d, x, nullptr); } } modules{device_};
    const std::uint32_t* code[2] = {vs, fs}; const std::size_t sizes[2] = {vsBytes, fsBytes};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i])) != VK_SUCCESS) { error = failed("glass shader", r); return false; }
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT; stages[i].module = modules.m[i]; stages[i].pName = "main";
    }
    return pipeline(blurPass_, false, stages, blur_, error) && pipeline(screenPass_, true, stages, mask_, error);
}

bool VkGlass::resize(const std::vector<VkImageView>& screens, VkExtent2D extent, std::string& error) {
    release();
    extent_ = extent;
    VkPhysicalDeviceMemoryProperties props; vkGetPhysicalDeviceMemoryProperties(physical_, &props);
    for (int i = 0; i < 4; ++i) {
        Picture& p = steps_[i];
        const std::uint32_t by = i == 0 ? 2 : i == 1 ? 4 : kDown;
        p.size = {(extent.width + by - 1) / by, (extent.height + by - 1) / by};
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D; ii.format = kFormat; ii.extent = {p.size.width, p.size.height, 1}; ii.mipLevels = ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = i < 2 ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
                         : VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkResult r = vkCreateImage(device_, &ii, nullptr, &p.image);
        if (r != VK_SUCCESS) { error = failed("glass picture", r); release(); return false; }
        VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, p.image, &req);
        VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mi.allocationSize = req.size; mi.memoryTypeIndex = UINT32_MAX;
        for (std::uint32_t t = 0; t < props.memoryTypeCount && mi.memoryTypeIndex == UINT32_MAX; ++t)
            if ((req.memoryTypeBits & (1u << t)) && (props.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) mi.memoryTypeIndex = t;
        if (mi.memoryTypeIndex == UINT32_MAX || (r = vkAllocateMemory(device_, &mi, nullptr, &p.memory)) != VK_SUCCESS ||
            (r = vkBindImageMemory(device_, p.image, p.memory, 0)) != VK_SUCCESS) { error = failed("glass picture memory", r); release(); return false; }
        if (i < 2) continue;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = p.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = kFormat; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if ((r = vkCreateImageView(device_, &vi, nullptr, &p.view)) != VK_SUCCESS) { error = failed("glass picture view", r); release(); return false; }
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = blurPass_; fi.attachmentCount = 1; fi.pAttachments = &p.view; fi.width = p.size.width; fi.height = p.size.height; fi.layers = 1;
        if ((r = vkCreateFramebuffer(device_, &fi, nullptr, &small_[i - 2])) != VK_SUCCESS) { error = failed("glass framebuffer", r); release(); return false; }
        const VkDescriptorImageInfo info{sampler_, p.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sets_[i - 2]; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &info;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    for (const VkImageView view : screens) {
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = screenPass_; fi.attachmentCount = 1; fi.pAttachments = &view; fi.width = extent.width; fi.height = extent.height; fi.layers = 1;
        VkFramebuffer f = VK_NULL_HANDLE;
        if (const VkResult r = vkCreateFramebuffer(device_, &fi, nullptr, &f); r != VK_SUCCESS) { error = failed("glass screen framebuffer", r); release(); return false; }
        framebuffers_.push_back(f);
    }
    return true;
}

void VkGlass::release() {   // the caller made sure the GPU is done with them
    for (auto f : framebuffers_) vkDestroyFramebuffer(device_, f, nullptr);
    framebuffers_.clear();
    for (auto& f : small_) { if (f) vkDestroyFramebuffer(device_, f, nullptr); f = VK_NULL_HANDLE; }
    for (auto& p : steps_) {
        if (p.view) vkDestroyImageView(device_, p.view, nullptr);
        if (p.image) vkDestroyImage(device_, p.image, nullptr);
        if (p.memory) vkFreeMemory(device_, p.memory, nullptr);
        p = {};
    }
}

void VkGlass::draw(VkCommandBuffer cmd, VkRect2D rect, VkExtent2D target, Push push) {
    const float w = float(target.width), h = float(target.height);
    push.dst[0] = float(rect.offset.x) / w * 2 - 1; push.dst[1] = float(rect.offset.y) / h * 2 - 1;
    push.dst[2] = float(rect.offset.x + int(rect.extent.width)) / w * 2 - 1; push.dst[3] = float(rect.offset.y + int(rect.extent.height)) / h * 2 - 1;
    vkCmdSetScissor(cmd, 0, 1, &rect);
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    vkCmdDraw(cmd, 4, 1, 0, 0);
}

void VkGlass::record(VkCommandBuffer cmd, std::uint32_t index, VkImage screen, const std::vector<GlassPiece>& pieces, VkExtent2D logical,
                     const float rotation[4], float blurPx, float saturation) {
    const float W = float(extent_.width), H = float(extent_.height);
    const VkExtent2D small = steps_[2].size;
    struct Shape { VkRect2D rect; Push push; };
    std::vector<Shape> shapes; std::vector<Box> boxes;
    for (const GlassPiece& p : pieces) {
        if (!(p.w > 1 && p.h > 1 && p.alpha > 0.01f)) continue;
        float c[4];   // two opposite corners in pixels of the screen image: window -> clip -> pre-rotated clip -> pixels
        for (int i = 0; i < 2; ++i) {
            const float x = (p.x + (i ? p.w : 0)) / float(logical.width) * 2 - 1, y = (p.y + (i ? p.h : 0)) / float(logical.height) * 2 - 1;
            c[2 * i] = (rotation[0] * x + rotation[1] * y + 1) / 2 * W; c[2 * i + 1] = (rotation[2] * x + rotation[3] * y + 1) / 2 * H;
        }
        const float x0 = std::min(c[0], c[2]), x1 = std::max(c[0], c[2]), y0 = std::min(c[1], c[3]), y1 = std::max(c[1], c[3]);
        const int ix0 = std::max(0, int(std::floor(x0))), iy0 = std::max(0, int(std::floor(y0)));
        const int ix1 = std::min(int(extent_.width), int(std::ceil(x1))), iy1 = std::min(int(extent_.height), int(std::ceil(y1)));
        if (ix1 <= ix0 || iy1 <= iy0) continue;   // off the screen
        Shape s{};
        s.rect = {{ix0, iy0}, {std::uint32_t(ix1 - ix0), std::uint32_t(iy1 - iy0)}};
        s.push.box[0] = (x0 + x1) / 2; s.push.box[1] = (y0 + y1) / 2; s.push.box[2] = (x1 - x0) / 2; s.push.box[3] = (y1 - y0) / 2;
        s.push.look[0] = std::clamp(p.radius, 0.f, std::min(s.push.box[2], s.push.box[3])); s.push.look[1] = std::min(p.alpha, 1.f); s.push.look[2] = saturation; s.push.look[3] = 1;
        s.push.tap[0] = 1 / float(kDown * small.width); s.push.tap[1] = 1 / float(kDown * small.height);
        shapes.push_back(s);
        boxes.push_back({std::max(0, ix0 / kDown - kReach), std::max(0, iy0 / kDown - kReach), std::min(int(small.width), (ix1 + kDown - 1) / kDown + kReach),
                         std::min(int(small.height), (iy1 + kDown - 1) / kDown + kReach)});
    }
    for (std::size_t i = 0; i < boxes.size(); ++i) for (std::size_t j = i + 1; j < boxes.size();) {   // overlapping surroundings are done once
        Box &a = boxes[i]; const Box b = boxes[j];
        if (a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1) {
            a = {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
            boxes.erase(boxes.begin() + std::ptrdiff_t(j)); j = i + 1;
        } else ++j;
    }

    // 1. shrink: screen -> 1/2 -> 1/4 -> 1/8
    constexpr auto kTransfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const auto wait = [&](VkPipelineStageFlags from, VkPipelineStageFlags to, const VkImageMemoryBarrier& b) { vkCmdPipelineBarrier(cmd, from, to, 0, 0, nullptr, 0, nullptr, 1, &b); };
    wait(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kTransfer, barrier(screen, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT));
    VkImage from = screen; VkExtent2D fromSize = extent_;
    for (int i = 0; i < 3 && !shapes.empty(); ++i) {
        const Picture& to = steps_[i]; const int by = i == 0 ? 2 : i == 1 ? 4 : kDown;
        wait(kTransfer | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kTransfer,
             barrier(to.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT));
        std::vector<VkImageBlit> blits;
        for (const Box& b : boxes) {
            VkImageBlit v{};
            v.srcSubresource = v.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            const auto corner = [&](int x, int y, int scale, VkExtent2D size) { return VkOffset3D{std::min(x * scale, int(size.width)), std::min(y * scale, int(size.height)), 0}; };
            v.srcOffsets[0] = corner(b.x0, b.y0, 2 * kDown / by, fromSize); v.srcOffsets[1] = corner(b.x1, b.y1, 2 * kDown / by, fromSize); v.srcOffsets[1].z = 1;
            v.dstOffsets[0] = corner(b.x0, b.y0, kDown / by, to.size); v.dstOffsets[1] = corner(b.x1, b.y1, kDown / by, to.size); v.dstOffsets[1].z = 1;
            blits.push_back(v);
        }
        vkCmdBlitImage(cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, std::uint32_t(blits.size()), blits.data(), VK_FILTER_LINEAR);
        if (i < 2) wait(kTransfer, kTransfer, barrier(to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT));
        else wait(kTransfer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, barrier(to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT));
        from = to.image; fromSize = to.size;
    }

    // 2. blur the 1/8 picture, sideways and down, twice. The test app's strength: 9 taps (sigma 2) on a picture shrunk by blurPx / 3.
    const auto target = [&](VkRenderPass pass, VkFramebuffer f, VkExtent2D size, VkPipeline pipe, VkDescriptorSet set) {
        const VkClearValue black{};
        VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = pass; rb.framebuffer = f; rb.renderArea = {{0, 0}, size}; rb.clearValueCount = 1; rb.pClearValues = &black;
        vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport view{0, 0, float(size.width), float(size.height), 0, 1}; vkCmdSetViewport(cmd, 0, 1, &view);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
    };
    const float step = std::clamp(2 * blurPx / 3 / (kDown * 2 * std::sqrt(2.f)), 0.25f, 1.3f);
    for (int i = 0; i < 4 && !shapes.empty(); ++i) {
        target(blurPass_, small_[1 - i % 2], small, blur_, sets_[i % 2]);
        Push push{};
        push.tap[0] = 1 / float(small.width); push.tap[1] = 1 / float(small.height);
        push.tap[2 + i % 2] = step * push.tap[i % 2];
        for (const Box& b : boxes) draw(cmd, {{b.x0, b.y0}, {std::uint32_t(b.x1 - b.x0), std::uint32_t(b.y1 - b.y0)}}, small, push);
        vkCmdEndRenderPass(cmd);
    }

    // 3. back onto the screen inside the rounded rectangles; also the change to the present layout when there is nothing to draw
    target(screenPass_, framebuffers_[index], extent_, mask_, sets_[0]);
    for (const Shape& s : shapes) draw(cmd, s.rect, extent_, s.push);
    vkCmdEndRenderPass(cmd);
}
}  // namespace iosmaps::core
