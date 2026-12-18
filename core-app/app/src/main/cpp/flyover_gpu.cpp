// flyover_gpu.cpp — see flyover_gpu.hpp. Claude 2026-12-18 (item 13c-S2). Upload/lifetime patterns of landmark_gpu.cpp;
// draw order, sorting and blending of the old test app's live_flyover.hpp.
#include "flyover_gpu.hpp"
#include "diag.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <tuple>
#include <utility>

namespace iosmaps::core {
namespace {
struct MeshPush { float mvp[16], rotation[4], clip[4], misc[4], yuv[4]; };
struct SplatPush { float mvp[16], rotation[4], clip[4], misc[4]; };
static_assert(sizeof(MeshPush) == 128, "flyover mesh push block (<= 128 bytes)");
static_assert(sizeof(SplatPush) == 112, "flyover splat push block");
constexpr float kSortRel = 0.02f;          // live_flyover SORT_REL: re-sort after the eye moved 2 % of its distance
constexpr double kSortBudgetMs = 3.0;      // live_flyover SORT_BUDGET_MS
std::string vkFail(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")"; }
}  // namespace

VkFlyover::VkFlyover(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily)
    : device_(device), physical_(physical), queue_(queue), queueFamily_(queueFamily) {}

VkFlyover::~VkFlyover() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& [k, e] : tiles_) release(e);
    for (auto& e : retired_) release(e);
    releaseImage(dummy_);
    if (uploadFence_) vkDestroyFence(device_, uploadFence_, nullptr);
    if (uploadPool_) vkDestroyCommandPool(device_, uploadPool_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    for (auto p : {meshPipe_, fadePipe_, splatPipe_}) if (p) vkDestroyPipeline(device_, p, nullptr);
    if (meshLayout_) vkDestroyPipelineLayout(device_, meshLayout_, nullptr);
    if (splatLayout_) vkDestroyPipelineLayout(device_, splatLayout_, nullptr);
    if (setLayout_) vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
}

std::uint32_t VkFlyover::memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(physical_, &p);
    for (std::uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

bool VkFlyover::init(VkRenderPass renderPass, const std::uint32_t* meshVs, std::size_t meshVsBytes, const std::uint32_t* meshFs,
                     std::size_t meshFsBytes, const std::uint32_t* splatVs, std::size_t splatVsBytes, const std::uint32_t* splatFs,
                     std::size_t splatFsBytes, std::string& error) {
    VkResult r;
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                         {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 2; si.pBindings = b;
    if ((r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &setLayout_)) != VK_SUCCESS) { error = vkFail("flyover set layout", r); return false; }
    const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkPushConstantRange meshRange{stages, 0, sizeof(MeshPush)}, splatRange{stages, 0, sizeof(SplatPush)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1; li.pSetLayouts = &setLayout_; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &meshRange;
    if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &meshLayout_)) != VK_SUCCESS) { error = vkFail("flyover mesh layout", r); return false; }
    li.setLayoutCount = 0; li.pSetLayouts = nullptr; li.pPushConstantRanges = &splatRange;
    if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &splatLayout_)) != VK_SUCCESS) { error = vkFail("flyover splat layout", r); return false; }

    struct Modules { VkDevice d; VkShaderModule m[4]{}; ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(d, x, nullptr); } } modules{device_};
    const std::uint32_t* code[4] = {meshVs, meshFs, splatVs, splatFs};
    const std::size_t sizes[4] = {meshVsBytes, meshFsBytes, splatVsBytes, splatFsBytes};
    for (int i = 0; i < 4; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i])) != VK_SUCCESS) { error = vkFail("flyover shader", r); return false; }
    }
    // kind 0 = opaque mesh, 1 = fading mesh (blend + depth bias), 2 = splats (premultiplied, no depth writes)
    const auto makePipe = [&](int kind, VkPipeline& out) -> bool {
        VkPipelineShaderStageCreateInfo st[2]{};
        for (int i = 0; i < 2; ++i) {
            st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            st[i].module = modules.m[(kind == 2 ? 2 : 0) + i]; st[i].pName = "main";
        }
        VkVertexInputBindingDescription binding{0, 20, VK_VERTEX_INPUT_RATE_VERTEX};
        const VkVertexInputAttributeDescription meshAttrs[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 12}};
        const VkVertexInputAttributeDescription splatAttrs[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12},
                                                                 {2, 0, VK_FORMAT_R16G16_SFLOAT, 16}};
        VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &binding;
        vin.vertexAttributeDescriptionCount = kind == 2 ? 3 : 2; vin.pVertexAttributeDescriptions = kind == 2 ? splatAttrs : meshAttrs;
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.f;
        if (kind == 1) { rs.depthBiasEnable = VK_TRUE; rs.depthBiasConstantFactor = -1.f; rs.depthBiasSlopeFactor = -1.f; }   // glPolygonOffset(-1, -1)
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        dss.depthTestEnable = VK_TRUE; dss.depthWriteEnable = kind == 2 ? VK_FALSE : VK_TRUE; dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (kind != 0) {
            blend.blendEnable = VK_TRUE;
            blend.srcColorBlendFactor = kind == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.colorBlendOp = VK_BLEND_OP_ADD;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &blend;
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2; pi.pStages = st; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
        pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &dss; pi.pColorBlendState = &cb;
        pi.pDynamicState = &ds; pi.layout = kind == 2 ? splatLayout_ : meshLayout_; pi.renderPass = renderPass; pi.subpass = 0;
        if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &out)) != VK_SUCCESS) { error = vkFail("flyover pipeline", r); return false; }
        return true;
    };
    if (!makePipe(0, meshPipe_) || !makePipe(1, fadePipe_) || !makePipe(2, splatPipe_)) return false;

    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR; sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;   // GL_LINEAR_MIPMAP_LINEAR
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sc.maxLod = VK_LOD_CLAMP_NONE;
    if ((r = vkCreateSampler(device_, &sc, nullptr, &sampler_)) != VK_SUCCESS) { error = vkFail("flyover sampler", r); return false; }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kMaxSets};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; pci.maxSets = kMaxSets; pci.poolSizeCount = 1; pci.pPoolSizes = &size;
    if ((r = vkCreateDescriptorPool(device_, &pci, nullptr, &pool_)) != VK_SUCCESS) { error = vkFail("flyover descriptor pool", r); return false; }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cp.queueFamilyIndex = queueFamily_;
    if ((r = vkCreateCommandPool(device_, &cp, nullptr, &uploadPool_)) != VK_SUCCESS) { error = vkFail("flyover command pool", r); return false; }
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if ((r = vkCreateFence(device_, &fi, nullptr, &uploadFence_)) != VK_SUCCESS) { error = vkFail("flyover fence", r); return false; }
    const auto blits = [&](VkFormat f) {
        VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(physical_, f, &fp);
        const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        return (fp.optimalTilingFeatures & need) == need;
    };
    mipsRgba_ = blits(VK_FORMAT_R8G8B8A8_UNORM); mipsR8_ = blits(VK_FORMAT_R8_UNORM); mipsRg8_ = blits(VK_FORMAT_R8G8_UNORM);
    // The 1x1 dummy UV plane for RGBA atlases, uploaded through the same one-shot path.
    const std::uint8_t grey[2] = {128, 128};
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = uploadPool_; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    if ((r = vkAllocateCommandBuffers(device_, &ca, &cmd)) != VK_SUCCESS) { error = vkFail("flyover command buffer", r); return false; }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    std::vector<Staged> staged;
    bool ok = recordImage(cmd, VK_FORMAT_R8G8_UNORM, 1, 1, grey, 2, false, dummy_, staged, error);
    vkEndCommandBuffer(cmd);
    if (ok) {
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
        r = vkQueueSubmit(queue_, 1, &submit, uploadFence_);
        if (r == VK_SUCCESS) r = vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, 2'000'000'000ull);
        if (r != VK_SUCCESS) { vkDeviceWaitIdle(device_); error = vkFail("flyover dummy upload", r); ok = false; }
        vkResetFences(device_, 1, &uploadFence_);
    }
    vkFreeCommandBuffers(device_, uploadPool_, 1, &cmd);
    for (auto& s : staged) { vkDestroyBuffer(device_, s.buffer, nullptr); vkFreeMemory(device_, s.memory, nullptr); }
    if (!ok) return false;
    diag::log("vk flyover ready mips rgba=%d r8=%d rg8=%d maxSets=%u", mipsRgba_ ? 1 : 0, mipsR8_ ? 1 : 0, mipsRg8_ ? 1 : 0, kMaxSets);
    return true;
}

bool VkFlyover::hostBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, Buffer& out, bool keepMapped, std::string& error) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateBuffer(device_, &bi, nullptr, &out.buffer);
    if (r != VK_SUCCESS) { error = vkFail("flyover buffer", r); return false; }
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, out.buffer, &req);
    const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type == UINT32_MAX) { error = "flyover: no host-visible memory"; return false; }
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &out.memory)) != VK_SUCCESS) { error = vkFail("flyover buffer memory", r); return false; }
    if ((r = vkBindBufferMemory(device_, out.buffer, out.memory, 0)) != VK_SUCCESS) { error = vkFail("flyover buffer bind", r); return false; }
    void* mapped = nullptr;
    if ((r = vkMapMemory(device_, out.memory, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS) { error = vkFail("flyover map", r); return false; }
    if (data) std::memcpy(mapped, data, size);
    if (keepMapped) out.mapped = mapped; else vkUnmapMemory(device_, out.memory);
    return true;
}

bool VkFlyover::recordImage(VkCommandBuffer cmd, VkFormat format, std::uint32_t w, std::uint32_t h, const std::uint8_t* data,
                            std::size_t bytes, bool mips, Image& out, std::vector<Staged>& staged, std::string& error) {
    std::uint32_t levels = 1;
    if (mips) for (std::uint32_t m = std::max(w, h); m > 1; m >>= 1) ++levels;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = format; ii.extent = {w, h, 1}; ii.mipLevels = levels; ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(device_, &ii, nullptr, &out.image);
    if (r != VK_SUCCESS) { error = vkFail("flyover image", r); return false; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, out.image, &req);
    auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &out.memory)) != VK_SUCCESS) { error = vkFail("flyover image memory", r); return false; }
    if ((r = vkBindImageMemory(device_, out.image, out.memory, 0)) != VK_SUCCESS) { error = vkFail("flyover image bind", r); return false; }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    if ((r = vkCreateImageView(device_, &vi, nullptr, &out.view)) != VK_SUCCESS) { error = vkFail("flyover image view", r); return false; }
    Buffer stage;
    if (!hostBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data, stage, false, error)) {
        if (stage.buffer) vkDestroyBuffer(device_, stage.buffer, nullptr);
        if (stage.memory) vkFreeMemory(device_, stage.memory, nullptr);
        return false;
    }
    staged.push_back({stage.buffer, stage.memory});
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = out.image;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, stage.buffer, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    // Mip chain by linear blits (glGenerateMipmap in the old GLES pass): level i-1 -> i, each source then left in SRC.
    for (std::uint32_t i = 1; i < levels; ++i) {
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 1, 0, 1};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1};
        blit.srcOffsets[1] = {static_cast<std::int32_t>(std::max(1u, w >> (i - 1))), static_cast<std::int32_t>(std::max(1u, h >> (i - 1))), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
        blit.dstOffsets[1] = {static_cast<std::int32_t>(std::max(1u, w >> i)), static_cast<std::int32_t>(std::max(1u, h >> i)), 1};
        vkCmdBlitImage(cmd, out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    }
    VkImageMemoryBarrier fin[2]{b, b};
    std::uint32_t nb = 0;
    if (levels > 1) {
        fin[nb].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels - 1, 0, 1};
        fin[nb].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; fin[nb].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        fin[nb].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; fin[nb].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; ++nb;
    }
    fin[nb].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, levels - 1, 1, 0, 1};
    fin[nb].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; fin[nb].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fin[nb].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; fin[nb].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; ++nb;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, nb, fin);
    return true;
}

void VkFlyover::releaseImage(Image& im) {
    if (im.view) vkDestroyImageView(device_, im.view, nullptr);
    if (im.image) vkDestroyImage(device_, im.image, nullptr);
    if (im.memory) vkFreeMemory(device_, im.memory, nullptr);
    im = {};
}

void VkFlyover::releaseBuffer(Buffer& b) {
    if (b.mapped && b.memory) vkUnmapMemory(device_, b.memory);
    if (b.buffer) vkDestroyBuffer(device_, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(device_, b.memory, nullptr);
    b = {};
}

void VkFlyover::release(Entry& e) {
    for (auto& p : e.parts) {
        if (p.set) vkFreeDescriptorSets(device_, pool_, 1, &p.set);
        releaseImage(p.tex); releaseImage(p.texUv); releaseBuffer(p.vertices);
        p.set = VK_NULL_HANDLE;
    }
    e.parts.clear();
    releaseBuffer(e.splats); releaseBuffer(e.index[0]); releaseBuffer(e.index[1]);
}

bool VkFlyover::info(const TileKey& k, double& lat, double& lon, double& ground) const {
    const auto it = tiles_.find(k);
    if (it == tiles_.end()) return false;
    lat = it->second.lat; lon = it->second.lon; ground = it->second.ground;
    return true;
}

bool VkFlyover::upload(const flyover::Tile& t, std::uint64_t frame, std::string& error) {
    if (tiles_.count(t.key)) return true;
    if (t.parts.empty() && t.splatVerts == 0) { error = "flyover: empty tile"; return false; }
    Entry e;
    e.lat = t.lat; e.lon = t.lon; e.ground = t.ground; e.lastFrame = frame;
    std::vector<Staged> staged;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    const auto cleanup = [&] {
        if (cmd) vkFreeCommandBuffers(device_, uploadPool_, 1, &cmd);
        for (auto& s : staged) { vkDestroyBuffer(device_, s.buffer, nullptr); vkFreeMemory(device_, s.memory, nullptr); }
        staged.clear(); cmd = VK_NULL_HANDLE;
    };
    const auto fail = [&](const std::string& why) { error = why; cleanup(); release(e); return false; };
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = uploadPool_; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkResult r = vkAllocateCommandBuffers(device_, &ca, &cmd);
    if (r != VK_SUCCESS) { cmd = VK_NULL_HANDLE; return fail(vkFail("flyover command buffer", r)); }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    std::string why;
    for (const auto& p : t.parts) {
        if (p.count == 0 || p.verts.size() < static_cast<std::size_t>(p.count) * 5 || p.width <= 0 || p.height <= 0) return fail("flyover: bad part");
        const auto w = static_cast<std::uint32_t>(p.width), h = static_cast<std::uint32_t>(p.height);
        PartGpu g;
        g.count = p.count; g.yuv = p.yuv; std::copy(p.colour, p.colour + 6, g.colour);
        e.parts.push_back(g);
        PartGpu& gp = e.parts.back();
        if (!hostBuffer(static_cast<VkDeviceSize>(p.count) * 20, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, p.verts.data(), gp.vertices, false, why)) return fail(why);
        e.bytes += static_cast<std::size_t>(p.count) * 20;
        if (p.yuv) {
            const std::uint32_t cw = (w + 1) / 2, ch = (h + 1) / 2;
            if (p.y.size() < static_cast<std::size_t>(w) * h || p.uv.size() < static_cast<std::size_t>(cw) * ch * 2) return fail("flyover: short YUV planes");
            if (!recordImage(cmd, VK_FORMAT_R8_UNORM, w, h, p.y.data(), static_cast<std::size_t>(w) * h, mipsR8_, gp.tex, staged, why) ||
                !recordImage(cmd, VK_FORMAT_R8G8_UNORM, cw, ch, p.uv.data(), static_cast<std::size_t>(cw) * ch * 2, mipsRg8_, gp.texUv, staged, why))
                return fail(why);
            e.bytes += (static_cast<std::size_t>(w) * h + static_cast<std::size_t>(cw) * ch * 2) * 4 / 3;
        } else {
            if (p.rgba.size() < static_cast<std::size_t>(w) * h * 4) return fail("flyover: short RGBA atlas");
            if (!recordImage(cmd, VK_FORMAT_R8G8B8A8_UNORM, w, h, p.rgba.data(), static_cast<std::size_t>(w) * h * 4, mipsRgba_, gp.tex, staged, why))
                return fail(why);
            e.bytes += static_cast<std::size_t>(w) * h * 4 * 4 / 3;
        }
    }
    if (t.splatVerts >= 3 && t.splats.size() >= static_cast<std::size_t>(t.splatVerts) * flyover::kSplatStride) {
        const std::uint32_t tris = t.splatVerts / 3;
        e.splatVerts = tris * 3;
        const auto gpu = flyover::gpuSplats(t);
        if (!hostBuffer(gpu.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, gpu.data(), e.splats, false, why)) return fail(why);
        e.order.resize(e.splatVerts);
        for (std::uint32_t i = 0; i < e.splatVerts; ++i) e.order[i] = i;
        for (auto& ib : e.index)
            if (!hostBuffer(static_cast<VkDeviceSize>(e.splatVerts) * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, e.order.data(), ib, true, why)) return fail(why);
        e.slotVersion[0] = e.slotVersion[1] = e.version;
        e.centroids.resize(static_cast<std::size_t>(tris) * 3);
        for (std::uint32_t tri = 0; tri < tris; ++tri)
            for (int a = 0; a < 3; ++a) {
                float sum = 0;
                for (int v = 0; v < 3; ++v) { float f; std::memcpy(&f, t.splats.data() + (3 * tri + v) * flyover::kSplatStride + 4 * a, 4); sum += f; }
                e.centroids[3 * tri + a] = sum / 3.f;
            }
        e.bytes += gpu.size() + static_cast<std::size_t>(e.splatVerts) * 8;
    }
    vkEndCommandBuffer(cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    r = vkQueueSubmit(queue_, 1, &submit, uploadFence_);
    if (r == VK_SUCCESS) r = vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, 2'000'000'000ull);
    if (r != VK_SUCCESS) vkDeviceWaitIdle(device_);
    vkResetFences(device_, 1, &uploadFence_);
    if (r != VK_SUCCESS) return fail(vkFail("flyover upload", r));
    cleanup();
    for (auto& p : e.parts) {
        VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsa.descriptorPool = pool_; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &setLayout_;
        if ((r = vkAllocateDescriptorSets(device_, &dsa, &p.set)) != VK_SUCCESS) { p.set = VK_NULL_HANDLE; return fail(vkFail("flyover descriptor set", r)); }
        VkDescriptorImageInfo info[2] = {{sampler_, p.tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                         {sampler_, p.yuv ? p.texUv.view : dummy_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet wr[2]{};
        for (std::uint32_t i = 0; i < 2; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr[i].dstSet = p.set; wr[i].dstBinding = i;
            wr[i].descriptorCount = 1; wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr[i].pImageInfo = &info[i];
        }
        vkUpdateDescriptorSets(device_, 2, wr, 0, nullptr);
    }
    bytes_ += e.bytes;
    tiles_.emplace(t.key, std::move(e));
    return true;
}

void VkFlyover::sortTile(Entry& e, const float eye[3]) {
    const std::size_t tris = e.centroids.size() / 3;
    std::vector<std::uint64_t> keys(tris);
    for (std::size_t i = 0; i < tris; ++i) {
        const float dx = e.centroids[3 * i] - eye[0], dy = e.centroids[3 * i + 1] - eye[1], dz = e.centroids[3 * i + 2] - eye[2];
        const float d2 = dx * dx + dy * dy + dz * dz;   // >= 0, so the float bits sort like the value
        std::uint32_t bits; std::memcpy(&bits, &d2, 4);
        keys[i] = (static_cast<std::uint64_t>(~bits) << 32) | static_cast<std::uint32_t>(i);   // far first
    }
    std::sort(keys.begin(), keys.end());
    for (std::size_t j = 0; j < tris; ++j) {
        const auto i = static_cast<std::uint32_t>(keys[j] & 0xffffffffu);
        e.order[3 * j] = 3 * i; e.order[3 * j + 1] = 3 * i + 1; e.order[3 * j + 2] = 3 * i + 2;
    }
    ++e.version; e.sorted = true;
    std::copy(eye, eye + 3, e.sortedEye);
}

int VkFlyover::draw(VkCommandBuffer cmd, const std::vector<Draw>& draws, const float rotation[4], std::uint32_t slot, std::uint64_t frame,
                    int& sorts) {
    sorts = 0;
    if (draws.empty()) return 0;
    slot &= 1;
    // Pass 1: meshes in the given order (settled, replaced-and-clipped, fading).
    VkPipeline bound = VK_NULL_HANDLE;
    for (const auto& d : draws) {
        const auto it = tiles_.find(d.key);
        if (it == tiles_.end()) continue;
        Entry& e = it->second;
        e.lastFrame = frame;
        const VkPipeline pipe = d.alpha < 0.999f ? fadePipe_ : meshPipe_;
        if (pipe != bound) { vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); bound = pipe; }
        MeshPush p{};
        std::copy(d.mvp, d.mvp + 16, p.mvp); std::copy(rotation, rotation + 4, p.rotation); std::copy(d.clip, d.clip + 4, p.clip);
        for (const auto& part : e.parts) {
            p.misc[0] = d.alpha; p.misc[1] = part.yuv ? 1.f : 0.f; p.misc[2] = part.colour[0]; p.misc[3] = part.colour[1];
            std::copy(part.colour + 2, part.colour + 6, p.yuv);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshLayout_, 0, 1, &part.set, 0, nullptr);
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &part.vertices.buffer, &zero);
            vkCmdPushConstants(cmd, meshLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
            vkCmdDraw(cmd, part.count, 1, 0, 0);
        }
    }
    // Pass 2: splats. Re-sort nearest tiles first within the budget (always at least one), then draw far -> near.
    std::vector<std::pair<float, std::size_t>> order;
    for (std::size_t i = 0; i < draws.size(); ++i) {
        const auto it = tiles_.find(draws[i].key);
        if (it == tiles_.end() || it->second.splatVerts == 0) continue;
        const float* eye = draws[i].eye;
        order.emplace_back(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2], i);
    }
    if (order.empty()) return 0;
    int pending = 0;
    std::sort(order.begin(), order.end());
    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& [d2, i] : order) {
        Entry& e = tiles_.at(draws[i].key);
        const float* eye = draws[i].eye;
        const float dist = std::sqrt(d2);
        const float mx = eye[0] - e.sortedEye[0], my = eye[1] - e.sortedEye[1], mz = eye[2] - e.sortedEye[2];
        if (e.sorted && std::sqrt(mx * mx + my * my + mz * mz) <= kSortRel * dist) continue;
        const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (sorts > 0 && spent > kSortBudgetMs) { ++pending; continue; }
        sortTile(e, eye);
        ++sorts;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, splatPipe_);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const Draw& d = draws[it->second];
        Entry& e = tiles_.at(d.key);
        Buffer& ib = e.index[slot];
        if (e.slotVersion[slot] != e.version) {   // this slot's previous frame finished (drawTiles waited for its fence)
            std::memcpy(ib.mapped, e.order.data(), e.order.size() * 4);
            e.slotVersion[slot] = e.version;
        }
        SplatPush p{};
        std::copy(d.mvp, d.mvp + 16, p.mvp); std::copy(rotation, rotation + 4, p.rotation); std::copy(d.clip, d.clip + 4, p.clip);
        p.misc[0] = d.alpha;
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &e.splats.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, ib.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdPushConstants(cmd, splatLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        vkCmdDrawIndexed(cmd, e.splatVerts, 1, 0, 0, 0);
    }
    return pending;
}

void VkFlyover::evict(const std::set<TileKey>& protect, std::size_t budget, double cx, double cy, std::uint64_t frame) {
    if (bytes_ <= budget) return;
    constexpr double pi = 3.14159265358979323846;
    std::vector<std::pair<std::tuple<int, double, std::uint64_t>, TileKey>> victims;
    for (const auto& [k, e] : tiles_) {
        if (protect.count(k)) continue;
        const double x = (e.lon + 180.0) / 360.0;
        const double y = (1 - std::log(std::tan(e.lat * pi / 180) + 1 / std::cos(e.lat * pi / 180)) / pi) / 2;
        double dx = x - cx; dx -= std::round(dx);
        victims.push_back({{-k.z, -std::hypot(dx, y - cy), e.lastFrame}, k});   // finest, farthest, oldest first
    }
    std::sort(victims.begin(), victims.end());
    for (const auto& v : victims) {
        if (bytes_ <= budget) break;
        auto it = tiles_.find(v.second);
        bytes_ -= std::min(bytes_, it->second.bytes);
        it->second.lastFrame = std::max(it->second.lastFrame, frame);   // the current frame may still have drawn it
        retired_.push_back(std::move(it->second));
        tiles_.erase(it);
    }
}

void VkFlyover::trim() {
    for (auto& [k, e] : tiles_) retired_.push_back(std::move(e));
    tiles_.clear();
    bytes_ = 0;
}

void VkFlyover::destroyRetired(std::uint64_t frame, bool all) {
    std::size_t kept = 0;
    for (auto& e : retired_) {
        if (all || e.lastFrame + 2 <= frame) release(e);
        else retired_[kept++] = std::move(e);
    }
    retired_.resize(kept);
}
}  // namespace iosmaps::core
