// landmark_gpu.cpp — see landmark_gpu.hpp. Claude 2026-12-18 (item 13). Same upload/lifetime patterns as ground_gpu.cpp.
#include "landmark_gpu.hpp"
#include "diag.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>

namespace iosmaps::core {
namespace {
struct LandmarkPush { float mvp[16], light[4], rotation[4], misc[4]; };
static_assert(sizeof(LandmarkPush) == 112, "landmark push block (<= 128 bytes)");
constexpr double kFadeInS = .5;   // as a tile (tile_fade.hpp)
double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string vkFail(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")"; }
}  // namespace

VkLandmarks::VkLandmarks(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily, bool astc)
    : device_(device), physical_(physical), queue_(queue), queueFamily_(queueFamily), astc_(astc) {}

VkLandmarks::~VkLandmarks() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& [k, e] : models_) release(e);
    for (auto& e : retired_) release(e);
    releaseImage(white_);
    if (uploadFence_) vkDestroyFence(device_, uploadFence_, nullptr);
    if (uploadPool_) vkDestroyCommandPool(device_, uploadPool_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    if (pipe_) vkDestroyPipeline(device_, pipe_, nullptr);
    if (instPipe_) vkDestroyPipeline(device_, instPipe_, nullptr);
    for (auto p : {farPipe_, depthPipe_, fadePipe_}) if (p) vkDestroyPipeline(device_, p, nullptr);
    for (auto& a : arenas_) {
        if (a.mapped) vkUnmapMemory(device_, a.memory);
        if (a.buffer) vkDestroyBuffer(device_, a.buffer, nullptr);
        if (a.memory) vkFreeMemory(device_, a.memory, nullptr);
    }
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (setLayout_) vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
}

std::uint32_t VkLandmarks::memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(physical_, &p);
    for (std::uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

bool VkLandmarks::init(VkRenderPass renderPass, const std::uint32_t* vs, std::size_t vsBytes, const std::uint32_t* fs,
                       std::size_t fsBytes, const std::uint32_t* ivs, std::size_t ivsBytes, std::string& error) {
    VkResult r;
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 1; si.pBindings = &b;
    if ((r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &setLayout_)) != VK_SUCCESS) { error = vkFail("landmark set layout", r); return false; }
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(LandmarkPush)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1; li.pSetLayouts = &setLayout_; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &range;
    if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &layout_)) != VK_SUCCESS) { error = vkFail("landmark pipeline layout", r); return false; }
    struct Modules { VkDevice d; VkShaderModule m[3]{}; ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(d, x, nullptr); } } modules{device_};
    const std::uint32_t* code[2] = {vs, fs}; const std::size_t sizes[2] = {vsBytes, fsBytes};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i])) != VK_SUCCESS) { error = vkFail("landmark shader", r); return false; }
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = modules.m[i]; stages[i].pName = "main";
    }
    VkVertexInputBindingDescription binding{0, sizeof(landmark::Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R8G8B8A8_SNORM, 12},
                                                  {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16}, {3, 0, VK_FORMAT_R32G32_SFLOAT, 20}};
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &binding;
    vin.vertexAttributeDescriptionCount = 4; vin.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    dss.depthTestEnable = VK_TRUE; dss.depthWriteEnable = VK_TRUE; dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;   // as the solid pass
    VkPipelineColorBlendAttachmentState opaque{};
    opaque.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &opaque;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
    pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &dss; pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds; pi.layout = layout_; pi.renderPass = renderPass; pi.subpass = 0;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &pipe_)) != VK_SUCCESS) { error = vkFail("landmark pipeline", r); return false; }
    // drawFlat: the same state without colour (depth always, then depth tested), and with the colour mixed in at the blend constant.
    {
        VkPipelineColorBlendAttachmentState none{}, mix = opaque;
        mix.blendEnable = VK_TRUE; mix.colorBlendOp = mix.alphaBlendOp = VK_BLEND_OP_ADD;
        mix.srcColorBlendFactor = VK_BLEND_FACTOR_CONSTANT_ALPHA; mix.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
        mix.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; mix.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        VkPipelineColorBlendStateCreateInfo noColour = cb, mixed = cb; noColour.pAttachments = &none; mixed.pAttachments = &mix;
        VkPipelineDepthStencilStateCreateInfo always = dss; always.depthCompareOp = VK_COMPARE_OP_ALWAYS;
        const VkDynamicState dyn3[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
        VkPipelineDynamicStateCreateInfo ds3 = ds; ds3.dynamicStateCount = 3; ds3.pDynamicStates = dyn3;
        VkGraphicsPipelineCreateInfo flat[3] = {pi, pi, pi};
        flat[0].pColorBlendState = flat[1].pColorBlendState = &noColour; flat[0].pDepthStencilState = &always;
        flat[2].pColorBlendState = &mixed; flat[2].pDynamicState = &ds3;
        VkPipeline made[3]{};
        r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 3, flat, nullptr, made);
        farPipe_ = made[0]; depthPipe_ = made[1]; fadePipe_ = made[2];
        if (r != VK_SUCCESS) { error = vkFail("flat landmark pipelines", r); return false; }
    }
    // Instanced trees (step 5): same state, landmark_inst.vert, binding 1 = 80-byte instances (MVP columns + light).
    {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = ivsBytes; mi.pCode = ivs;
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[2])) != VK_SUCCESS) { error = vkFail("tree shader", r); return false; }
        VkPipelineShaderStageCreateInfo instStages[2] = {stages[0], stages[1]};
        instStages[0].module = modules.m[2];
        const VkVertexInputBindingDescription instBindings[2] = {binding, {1, 80, VK_VERTEX_INPUT_RATE_INSTANCE}};
        const VkVertexInputAttributeDescription instAttrs[9] = {attrs[0], attrs[1], attrs[2], attrs[3],
            {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0}, {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
            {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32}, {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48},
            {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64}};
        VkPipelineVertexInputStateCreateInfo ivin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        ivin.vertexBindingDescriptionCount = 2; ivin.pVertexBindingDescriptions = instBindings;
        ivin.vertexAttributeDescriptionCount = 9; ivin.pVertexAttributeDescriptions = instAttrs;
        VkGraphicsPipelineCreateInfo ipi = pi; ipi.pStages = instStages; ipi.pVertexInputState = &ivin;
        if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &ipi, nullptr, &instPipe_)) != VK_SUCCESS) { error = vkFail("tree pipeline", r); return false; }
        for (auto& a : arenas_) {
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = VkDeviceSize(kMaxInstances) * 80;
            bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if ((r = vkCreateBuffer(device_, &bi, nullptr, &a.buffer)) != VK_SUCCESS) { error = vkFail("tree instance buffer", r); return false; }
            VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, a.buffer, &req);
            const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (type == UINT32_MAX) { error = "trees: no host-visible memory"; return false; }
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
            if ((r = vkAllocateMemory(device_, &ai, nullptr, &a.memory)) != VK_SUCCESS ||
                (r = vkBindBufferMemory(device_, a.buffer, a.memory, 0)) != VK_SUCCESS ||
                (r = vkMapMemory(device_, a.memory, 0, VK_WHOLE_SIZE, 0, &a.mapped)) != VK_SUCCESS) { error = vkFail("tree instance memory", r); return false; }
        }
    }
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR; sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sc.maxLod = 0.f;
    if ((r = vkCreateSampler(device_, &sc, nullptr, &sampler_)) != VK_SUCCESS) { error = vkFail("landmark sampler", r); return false; }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxModels};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; pci.maxSets = kMaxModels; pci.poolSizeCount = 1; pci.pPoolSizes = &size;
    if ((r = vkCreateDescriptorPool(device_, &pci, nullptr, &pool_)) != VK_SUCCESS) { error = vkFail("landmark descriptor pool", r); return false; }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cp.queueFamilyIndex = queueFamily_;
    if ((r = vkCreateCommandPool(device_, &cp, nullptr, &uploadPool_)) != VK_SUCCESS) { error = vkFail("landmark command pool", r); return false; }
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if ((r = vkCreateFence(device_, &fi, nullptr, &uploadFence_)) != VK_SUCCESS) { error = vkFail("landmark fence", r); return false; }
    const std::uint8_t white[4] = {255, 255, 255, 255};
    if (!makeImage(VK_FORMAT_R8G8B8A8_UNORM, 1, 1, white, 4, white_, error)) return false;
    diag::log("vk landmarks ready astc=%d maxModels=%u", astc_ ? 1 : 0, kMaxModels);
    return true;
}

bool VkLandmarks::makeImage(VkFormat format, std::uint32_t w, std::uint32_t h, const std::uint8_t* data, std::size_t bytes, Image& out,
                            std::string& error) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = format; ii.extent = {w, h, 1}; ii.mipLevels = 1; ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT; ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(device_, &ii, nullptr, &out.image);
    if (r != VK_SUCCESS) { error = vkFail("landmark image", r); return false; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, out.image, &req);
    auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &out.memory)) != VK_SUCCESS) { error = vkFail("landmark image memory", r); return false; }
    if ((r = vkBindImageMemory(device_, out.image, out.memory, 0)) != VK_SUCCESS) { error = vkFail("landmark image bind", r); return false; }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if ((r = vkCreateImageView(device_, &vi, nullptr, &out.view)) != VK_SUCCESS) { error = vkFail("landmark image view", r); return false; }
    VkBuffer stage = VK_NULL_HANDLE; VkDeviceMemory stageMemory = VK_NULL_HANDLE;
    const auto drop = [&] { if (stage) vkDestroyBuffer(device_, stage, nullptr); if (stageMemory) vkFreeMemory(device_, stageMemory, nullptr); };
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if ((r = vkCreateBuffer(device_, &bi, nullptr, &stage)) != VK_SUCCESS) { drop(); error = vkFail("landmark staging", r); return false; }
    vkGetBufferMemoryRequirements(device_, stage, &req);
    const auto hostType = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo sa{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; sa.allocationSize = req.size; sa.memoryTypeIndex = hostType;
    void* mapped = nullptr;
    if (hostType == UINT32_MAX || vkAllocateMemory(device_, &sa, nullptr, &stageMemory) != VK_SUCCESS ||
        vkBindBufferMemory(device_, stage, stageMemory, 0) != VK_SUCCESS ||
        vkMapMemory(device_, stageMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) { drop(); error = "landmark staging memory"; return false; }
    std::memcpy(mapped, data, bytes);
    vkUnmapMemory(device_, stageMemory);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = uploadPool_; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &ca, &cmd) != VK_SUCCESS) { drop(); error = "landmark command buffer"; return false; }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = out.image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, stage, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    r = vkQueueSubmit(queue_, 1, &submit, uploadFence_);
    if (r == VK_SUCCESS) r = vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, 2'000'000'000ull);
    if (r != VK_SUCCESS) vkDeviceWaitIdle(device_);
    vkResetFences(device_, 1, &uploadFence_);
    vkFreeCommandBuffers(device_, uploadPool_, 1, &cmd);
    drop();
    if (r != VK_SUCCESS) { error = vkFail("landmark image upload", r); return false; }
    return true;
}

void VkLandmarks::releaseImage(Image& im) {
    if (im.view) vkDestroyImageView(device_, im.view, nullptr);
    if (im.image) vkDestroyImage(device_, im.image, nullptr);
    if (im.memory) vkFreeMemory(device_, im.memory, nullptr);
    im = {};
}

void VkLandmarks::release(Entry& e) {
    if (e.set) vkFreeDescriptorSets(device_, pool_, 1, &e.set);
    releaseImage(e.atlas);
    if (e.buffer) vkDestroyBuffer(device_, e.buffer, nullptr);
    if (e.memory) vkFreeMemory(device_, e.memory, nullptr);
    e.set = VK_NULL_HANDLE; e.buffer = VK_NULL_HANDLE; e.memory = VK_NULL_HANDLE;
}

bool VkLandmarks::upload(const Key& key, const landmark::Model& m, std::uint64_t frame, std::string& error) {
    if (models_.count(key)) return true;
    if (models_.size() >= kMaxModels) evict(kMaxModels - 1, SIZE_MAX, frame);
    if (models_.size() >= kMaxModels) { error = "landmarks: all descriptor sets in use"; return false; }
    if (m.vertices.empty()) { error = "landmarks: empty model"; return false; }
    Entry e;
    const auto fail = [&](const std::string& why) { error = why; release(e); return false; };
    const VkDeviceSize vbytes = m.vertices.size() * sizeof(landmark::Vertex);
    const bool wide = m.vertices.size() > 65535;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = vbytes + m.indices.size() * (wide ? 4 : 2); bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateBuffer(device_, &bi, nullptr, &e.buffer);
    if (r != VK_SUCCESS) return fail(vkFail("landmark buffer", r));
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, e.buffer, &req);
    const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type == UINT32_MAX) return fail("landmarks: no host-visible memory");
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &e.memory)) != VK_SUCCESS) return fail(vkFail("landmark buffer memory", r));
    if ((r = vkBindBufferMemory(device_, e.buffer, e.memory, 0)) != VK_SUCCESS) return fail(vkFail("landmark buffer bind", r));
    void* mapped = nullptr;
    if ((r = vkMapMemory(device_, e.memory, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS) return fail(vkFail("landmark map", r));
    std::memcpy(mapped, m.vertices.data(), vbytes);
    auto* triangles = static_cast<std::uint8_t*>(mapped) + vbytes;
    if (wide) std::memcpy(triangles, m.indices.data(), m.indices.size() * 4);
    else std::copy(m.indices.begin(), m.indices.end(), reinterpret_cast<std::uint16_t*>(triangles));
    vkUnmapMemory(device_, e.memory);
    e.indices = std::uint32_t(m.indices.size()); e.indexAt = vbytes; e.indexType = wide ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
    std::copy(m.lo, m.lo + 3, e.box); std::copy(m.hi, m.hi + 3, e.box + 3);
    // ASTC 8x8 atlas (16-byte .astc header, then blocks) when the device samples it; else the shared white image.
    if (astc_ && m.atlas.size() > 16 && m.atlasW > 0 && m.atlasH > 0) {
        if (!makeImage(VK_FORMAT_ASTC_8x8_UNORM_BLOCK, std::uint32_t(m.atlasW), std::uint32_t(m.atlasH), m.atlas.data() + 16,
                       m.atlas.size() - 16, e.atlas, error)) { release(e); return false; }
        e.textured = true;
    }
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsa.descriptorPool = pool_; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &setLayout_;
    if ((r = vkAllocateDescriptorSets(device_, &dsa, &e.set)) != VK_SUCCESS) return fail(vkFail("landmark descriptor set", r));
    VkDescriptorImageInfo info{sampler_, e.textured ? e.atlas.view : white_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = e.set; w.dstBinding = 0; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &info;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    e.bytes = m.gpuBytes(); e.lastFrame = frame;
    bytes_ += e.bytes;
    models_.emplace(key, std::move(e));
    return true;
}

void VkLandmarks::draw(VkCommandBuffer cmd, const Key& key, const float mvp[16], const float light[4], const float rotation[4],
                       std::uint64_t frame) {
    const auto it = models_.find(key);
    if (it == models_.end()) return;
    Entry& e = it->second;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &e.set, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &e.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, e.buffer, e.indexAt, e.indexType);
    LandmarkPush p{};
    std::copy(mvp, mvp + 16, p.mvp); std::copy(light, light + 4, p.light); std::copy(rotation, rotation + 4, p.rotation);
    p.misc[0] = e.textured ? 1.f : 0.f;
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDrawIndexed(cmd, e.indices, 1, 0, 0, 0); corners_ += e.indices;
    e.lastFrame = frame;
    if (e.shown == 0) e.shown = nowS();
}

bool VkLandmarks::drawFlat(VkCommandBuffer cmd, const Key& key, const float mvp[16], const float light[4], const float rotation[4], float opacity,
                           VkViewport viewport, std::uint64_t frame) {
    const auto it = models_.find(key);
    if (it == models_.end()) return false;
    Entry& e = it->second;
    e.lastFrame = frame;
    if (!(opacity > 0)) return false;
    const double now = nowS();
    if (e.shown == 0) e.shown = now;
    const float in = std::clamp(float((now - e.shown) / kFadeInS), 0.f, 1.f), alpha = std::min(opacity, 1.f) * in;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &e.set, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &e.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, e.buffer, e.indexAt, e.indexType);
    LandmarkPush p{};
    std::copy(mvp, mvp + 16, p.mvp); std::copy(light, light + 4, p.light); std::copy(rotation, rotation + 4, p.rotation);
    p.misc[0] = e.textured ? 1.f : 0.f;
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    VkViewport far = viewport; far.minDepth = far.maxDepth = 1;
    const auto pass = [&](VkPipeline pipe, const VkViewport& v) {
        vkCmdSetViewport(cmd, 0, 1, &v); vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdDrawIndexed(cmd, e.indices, 1, 0, 0, 0); corners_ += e.indices; };
    pass(farPipe_, far);   // forget the ground's heights here
    if (alpha < 1) { const float k[4] = {0, 0, 0, alpha}; pass(depthPipe_, viewport); vkCmdSetBlendConstants(cmd, k); pass(fadePipe_, viewport); }   // each pixel mixed once
    else pass(pipe_, viewport);
    pass(farPipe_, far);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    return in < 1;
}

void VkLandmarks::beginFrame(unsigned slot) {
    slot_ = slot % 2;
    arenas_[slot_].used = 0;
    corners_ = 0;
}

std::uint32_t VkLandmarks::drawInstanced(VkCommandBuffer cmd, const Key& key, const float* instances, std::uint32_t count,
                                         const float rotation[4], std::uint64_t frame) {
    const auto it = models_.find(key);
    Arena& a = arenas_[slot_];
    if (it == models_.end() || !count || !a.mapped || a.used >= kMaxInstances) return 0;
    const std::uint32_t n = std::min(count, kMaxInstances - a.used);
    std::memcpy(static_cast<std::uint8_t*>(a.mapped) + std::size_t(a.used) * 80, instances, std::size_t(n) * 80);
    Entry& e = it->second;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, instPipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &e.set, 0, nullptr);
    const VkBuffer buffers[2] = {e.buffer, a.buffer};
    const VkDeviceSize offsets[2] = {0, VkDeviceSize(a.used) * 80};
    vkCmdBindVertexBuffers(cmd, 0, 2, buffers, offsets);
    vkCmdBindIndexBuffer(cmd, e.buffer, e.indexAt, e.indexType);
    LandmarkPush p{};
    std::copy(rotation, rotation + 4, p.rotation);
    p.misc[0] = e.textured ? 1.f : 0.f;
    vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDrawIndexed(cmd, e.indices, n, 0, 0, 0); corners_ += std::size_t(e.indices) * n;
    a.used += n;
    e.lastFrame = frame;
    return n;
}

void VkLandmarks::evict(std::size_t keep, std::size_t budget, std::uint64_t frame) {
    while (models_.size() > keep || bytes_ > budget) {
        auto oldest = models_.end();
        for (auto it = models_.begin(); it != models_.end(); ++it)
            if (it->second.lastFrame + 2 <= frame && (oldest == models_.end() || it->second.lastFrame < oldest->second.lastFrame)) oldest = it;
        if (oldest == models_.end()) break;
        bytes_ -= oldest->second.bytes;
        retired_.push_back(std::move(oldest->second));
        models_.erase(oldest);
    }
}

void VkLandmarks::trim() {
    for (auto& [k, e] : models_) { bytes_ -= e.bytes; retired_.push_back(std::move(e)); }
    models_.clear();
}

void VkLandmarks::destroyRetired(std::uint64_t frame, bool all) {
    std::size_t kept = 0;
    for (auto& e : retired_) {
        if (all || e.lastFrame + 2 <= frame) release(e);
        else retired_[kept++] = std::move(e);
    }
    retired_.resize(kept);
}
}  // namespace iosmaps::core
