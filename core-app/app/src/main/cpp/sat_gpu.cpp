// sat_gpu.cpp — see sat_gpu.hpp. Claude 2026-12-18. Upload/lifetime patterns as ground_gpu.cpp / landmark_gpu.cpp.
#include "sat_gpu.hpp"
#include "diag.hpp"
#include <algorithm>
#include <cstring>

namespace iosmaps::core {
namespace {
struct SatPush { float transform[4], rotation[4], crop[4], view[4], sun[4], relief[4], area[4]; };
static_assert(sizeof(SatPush) == 112, "satellite push block");
std::string vkFail(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")"; }
constexpr int kGrid = 17;   // vertices per side
}  // namespace

VkSatellite::VkSatellite(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily)
    : device_(device), physical_(physical), queue_(queue), queueFamily_(queueFamily) {}

VkSatellite::~VkSatellite() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& [k, t] : tiles_) release(t);
    for (auto& t : retired_) release(t);
    if (mesh_) vkDestroyBuffer(device_, mesh_, nullptr);
    if (meshMemory_) vkFreeMemory(device_, meshMemory_, nullptr);
    if (uploadFence_) vkDestroyFence(device_, uploadFence_, nullptr);
    if (uploadPool_) vkDestroyCommandPool(device_, uploadPool_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    if (heightSampler_) vkDestroySampler(device_, heightSampler_, nullptr);
    if (pipe_) vkDestroyPipeline(device_, pipe_, nullptr);
    if (fadePipe_) vkDestroyPipeline(device_, fadePipe_, nullptr);
    if (reliefPipe_) vkDestroyPipeline(device_, reliefPipe_, nullptr);
    if (reliefFadePipe_) vkDestroyPipeline(device_, reliefFadePipe_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (texLayout_) vkDestroyDescriptorSetLayout(device_, texLayout_, nullptr);
}

std::uint32_t VkSatellite::memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(physical_, &p);
    for (std::uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

bool VkSatellite::init(VkRenderPass renderPass, VkDescriptorSetLayout records, const std::uint32_t* vs, std::size_t vsBytes,
                       const std::uint32_t* fs, std::size_t fsBytes, std::string& error) {
    VkResult r;
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 1; si.pBindings = &b;
    if ((r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &texLayout_)) != VK_SUCCESS) { error = vkFail("sat set layout", r); return false; }
    const VkDescriptorSetLayout sets[4] = {records, texLayout_, texLayout_, texLayout_};   // records, the photo, its city lights, its heights
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SatPush)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 4; li.pSetLayouts = sets; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &range;
    if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &layout_)) != VK_SUCCESS) { error = vkFail("sat pipeline layout", r); return false; }
    struct Modules { VkDevice d; VkShaderModule m[2]{}; ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(d, x, nullptr); } } modules{device_};
    const std::uint32_t* code[2] = {vs, fs}; const std::size_t sizes[2] = {vsBytes, fsBytes};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i])) != VK_SUCCESS) { error = vkFail("sat shader", r); return false; }
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = modules.m[i]; stages[i].pName = "main";
    }
    VkVertexInputBindingDescription binding{0, 12, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attr{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &binding; vin.vertexAttributeDescriptionCount = 1; vin.pVertexAttributeDescriptions = &attr;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState opaque{};
    opaque.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &opaque;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
    pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &dss; pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds; pi.layout = layout_; pi.renderPass = renderPass; pi.subpass = 0;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &pipe_)) != VK_SUCCESS) { error = vkFail("sat pipeline", r); return false; }
    opaque.blendEnable = VK_TRUE;
    opaque.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; opaque.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; opaque.colorBlendOp = VK_BLEND_OP_ADD;
    opaque.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; opaque.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; opaque.alphaBlendOp = VK_BLEND_OP_ADD;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &fadePipe_)) != VK_SUCCESS) { error = vkFail("sat fade pipeline", r); return false; }
    dss.depthTestEnable = VK_TRUE; dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;   // raised ground: a fading photo is tested only
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &reliefFadePipe_)) != VK_SUCCESS) { error = vkFail("sat relief fade pipeline", r); return false; }
    dss.depthWriteEnable = VK_TRUE; opaque.blendEnable = VK_FALSE;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &reliefPipe_)) != VK_SUCCESS) { error = vkFail("sat relief pipeline", r); return false; }
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR; sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sc.maxLod = 0.f;
    if ((r = vkCreateSampler(device_, &sc, nullptr, &sampler_)) != VK_SUCCESS) { error = vkFail("sat sampler", r); return false; }
    sc.magFilter = sc.minFilter = VK_FILTER_NEAREST;   // sat.vert reads single points
    if ((r = vkCreateSampler(device_, &sc, nullptr, &heightSampler_)) != VK_SUCCESS) { error = vkFail("sat height sampler", r); return false; }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxTiles};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; pci.maxSets = kMaxTiles; pci.poolSizeCount = 1; pci.pPoolSizes = &size;
    if ((r = vkCreateDescriptorPool(device_, &pci, nullptr, &pool_)) != VK_SUCCESS) { error = vkFail("sat descriptor pool", r); return false; }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cp.queueFamilyIndex = queueFamily_;
    if ((r = vkCreateCommandPool(device_, &cp, nullptr, &uploadPool_)) != VK_SUCCESS) { error = vkFail("sat command pool", r); return false; }
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if ((r = vkCreateFence(device_, &fi, nullptr, &uploadFence_)) != VK_SUCCESS) { error = vkFail("sat fence", r); return false; }
    // Shared grid: 17 x 17 vertices (x, y in 0..1, y up), 16 x 16 cells, two triangles each.
    std::vector<float> verts; std::vector<std::uint16_t> idx;
    for (int j = 0; j < kGrid; ++j) for (int i = 0; i < kGrid; ++i) { verts.push_back(float(i) / (kGrid - 1)); verts.push_back(float(j) / (kGrid - 1)); verts.push_back(0.f); }
    for (int j = 0; j + 1 < kGrid; ++j) for (int i = 0; i + 1 < kGrid; ++i) {
        const std::uint16_t a = std::uint16_t(j * kGrid + i), b2 = std::uint16_t(a + 1), c = std::uint16_t(a + kGrid), d = std::uint16_t(c + 1);
        idx.insert(idx.end(), {a, b2, d, a, d, c});
    }
    indexCount_ = std::uint32_t(idx.size());
    for (int side = 0; side < 4; ++side) {   // the edge skirt, drawn only for raised ground: every edge point again, hanging down
        const auto edge = [&](int i) { return side == 0 ? i : side == 1 ? (kGrid - 1) * kGrid + i : side == 2 ? i * kGrid : i * kGrid + kGrid - 1; };
        const std::uint16_t first = std::uint16_t(verts.size() / 3);
        for (int i = 0; i < kGrid; ++i) { const int v = 3 * edge(i); verts.insert(verts.end(), {verts[v], verts[v + 1], 1.f}); }
        for (int i = 0; i + 1 < kGrid; ++i) {
            const std::uint16_t a = std::uint16_t(edge(i)), b2 = std::uint16_t(edge(i + 1)), c = std::uint16_t(first + i), d = std::uint16_t(c + 1);
            idx.insert(idx.end(), {a, b2, d, a, d, c});
        }
    }
    skirtCount_ = std::uint32_t(idx.size()) - indexCount_;
    const VkDeviceSize vbytes = verts.size() * 4, ibytes = idx.size() * 2;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = vbytes + ibytes;
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if ((r = vkCreateBuffer(device_, &bi, nullptr, &mesh_)) != VK_SUCCESS) { error = vkFail("sat mesh", r); return false; }
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, mesh_, &req);
    const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    void* mapped = nullptr;
    if (type == UINT32_MAX || vkAllocateMemory(device_, &ai, nullptr, &meshMemory_) != VK_SUCCESS ||
        vkBindBufferMemory(device_, mesh_, meshMemory_, 0) != VK_SUCCESS || vkMapMemory(device_, meshMemory_, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        error = "sat mesh memory"; return false;
    }
    std::memcpy(mapped, verts.data(), vbytes);
    std::memcpy(static_cast<unsigned char*>(mapped) + vbytes, idx.data(), ibytes);
    vkUnmapMemory(device_, meshMemory_);
    indexOffset_ = vbytes;
    diag::log("vk satellite ready maxTiles=%u grid=%d", kMaxTiles, kGrid);
    return true;
}

void VkSatellite::release(Tile& t) {
    if (t.set) vkFreeDescriptorSets(device_, pool_, 1, &t.set);
    if (t.view) vkDestroyImageView(device_, t.view, nullptr);
    if (t.image) vkDestroyImage(device_, t.image, nullptr);
    if (t.memory) vkFreeMemory(device_, t.memory, nullptr);
    t = {};
}

bool VkSatellite::upload(const TileKey& key, int width, int height, const std::uint8_t* rgba, std::uint64_t frame, std::string& error, bool metres, bool packed) {
    if (tiles_.count(key)) return true;
    if (tiles_.size() >= kMaxTiles) evict(kMaxTiles - 1, frame);
    if (tiles_.size() >= kMaxTiles) { error = "satellite: all descriptor sets in use"; return false; }
    if (width <= 0 || height <= 0 || !rgba) { error = "satellite: empty image"; return false; }
    Tile t;
    const auto fail = [&](const std::string& why) { error = why; release(t); return false; };
    const VkFormat format = metres ? VK_FORMAT_R32_SFLOAT : packed ? VK_FORMAT_ASTC_8x8_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;   // the first and last 4 bytes a point
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = format; ii.extent = {std::uint32_t(width), std::uint32_t(height), 1};
    ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT; ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateImage(device_, &ii, nullptr, &t.image);
    if (r != VK_SUCCESS) return fail(vkFail("sat image", r));
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, t.image, &req);
    auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &t.memory)) != VK_SUCCESS) return fail(vkFail("sat image memory", r));
    if ((r = vkBindImageMemory(device_, t.image, t.memory, 0)) != VK_SUCCESS) return fail(vkFail("sat image bind", r));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if ((r = vkCreateImageView(device_, &vi, nullptr, &t.view)) != VK_SUCCESS) return fail(vkFail("sat image view", r));
    const VkDeviceSize bytes = packed ? VkDeviceSize((width + 7) / 8) * VkDeviceSize((height + 7) / 8) * 16 : VkDeviceSize(width) * VkDeviceSize(height) * 4;
    VkBuffer stage = VK_NULL_HANDLE; VkDeviceMemory stageMemory = VK_NULL_HANDLE;
    const auto drop = [&] { if (stage) vkDestroyBuffer(device_, stage, nullptr); if (stageMemory) vkFreeMemory(device_, stageMemory, nullptr); };
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if ((r = vkCreateBuffer(device_, &bi, nullptr, &stage)) != VK_SUCCESS) { drop(); return fail(vkFail("sat staging", r)); }
    vkGetBufferMemoryRequirements(device_, stage, &req);
    const auto hostType = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo sa{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; sa.allocationSize = req.size; sa.memoryTypeIndex = hostType;
    void* mapped = nullptr;
    if (hostType == UINT32_MAX || vkAllocateMemory(device_, &sa, nullptr, &stageMemory) != VK_SUCCESS ||
        vkBindBufferMemory(device_, stage, stageMemory, 0) != VK_SUCCESS || vkMapMemory(device_, stageMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        drop(); return fail("sat staging memory");
    }
    std::memcpy(mapped, rgba, bytes);
    vkUnmapMemory(device_, stageMemory);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool = uploadPool_; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &ca, &cmd) != VK_SUCCESS) { drop(); return fail("sat command buffer"); }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = t.image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = {std::uint32_t(width), std::uint32_t(height), 1};
    vkCmdCopyBufferToImage(cmd, stage, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    r = vkQueueSubmit(queue_, 1, &submit, uploadFence_);
    if (r == VK_SUCCESS) r = vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, 2'000'000'000ull);
    if (r != VK_SUCCESS) vkDeviceWaitIdle(device_);
    vkResetFences(device_, 1, &uploadFence_);
    vkFreeCommandBuffers(device_, uploadPool_, 1, &cmd);
    drop();
    if (r != VK_SUCCESS) return fail(vkFail("sat upload", r));
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; dsa.descriptorPool = pool_; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &texLayout_;
    if ((r = vkAllocateDescriptorSets(device_, &dsa, &t.set)) != VK_SUCCESS) return fail(vkFail("sat descriptor set", r));
    VkDescriptorImageInfo info{metres ? heightSampler_ : sampler_, t.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = t.set; w.dstBinding = 0; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &info;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    t.bytes = std::size_t(bytes); t.lastFrame = frame;
    bytes_ += t.bytes;
    tiles_.emplace(key, std::move(t));
    return true;
}

std::size_t VkSatellite::draw(VkCommandBuffer cmd, const std::vector<Draw>& draws, const float rotation[4], float obliqueCos, std::uint64_t frame) {
    std::size_t drawn = 0;
    VkPipeline bound = VK_NULL_HANDLE;
    for (const auto& d : draws) {
        const auto it = tiles_.find(d.tex);
        if (it == tiles_.end()) continue;
        const bool relief = d.relief[3] > 0;
        const VkPipeline pipe = relief ? (d.alpha < 1 ? reliefFadePipe_ : reliefPipe_) : d.alpha < 1 ? fadePipe_ : pipe_;
        if (bound != pipe) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &mesh_, &zero);
            vkCmdBindIndexBuffer(cmd, mesh_, indexOffset_, VK_INDEX_TYPE_UINT16);
            bound = pipe;
        }
        const auto night = d.lights ? tiles_.find(d.night) : tiles_.end();
        const bool lights = night != tiles_.end();
        if (lights) night->second.lastFrame = frame;
        const auto ground = d.raised ? tiles_.find(d.heights) : tiles_.end();
        const bool raised = ground != tiles_.end();
        if (raised) ground->second.lastFrame = frame;   // also while the ground is flat, so that it is there when the map is tilted
        const VkDescriptorSet photos[3] = {it->second.set, lights ? night->second.set : it->second.set, raised ? ground->second.set : it->second.set};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 1, 3, photos, 0, nullptr);
        SatPush p{};
        std::copy(d.transform, d.transform + 4, p.transform);
        std::copy(rotation, rotation + 4, p.rotation);
        std::copy(d.crop, d.crop + 4, p.crop);
        p.view[0] = float(d.record); p.view[1] = d.face ? float(d.face) : d.globe ? 1.f : 0.f; p.view[2] = d.globe ? (lights ? 1.f : 0.f) : obliqueCos; p.view[3] = d.alpha;
        std::copy(d.sun, d.sun + 3, p.sun);
        p.sun[3] = d.dark;
        std::copy(d.relief, d.relief + 4, p.relief);
        std::copy(d.area, d.area + 4, p.area);
        if (!raised) p.relief[0] = 0;
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        vkCmdDrawIndexed(cmd, relief && d.alpha >= 1 ? indexCount_ + skirtCount_ : indexCount_, 1, 0, 0, 0);
        it->second.lastFrame = frame;
        ++drawn;
    }
    return drawn;
}

void VkSatellite::evict(std::size_t keep, std::uint64_t frame) {
    while (tiles_.size() > keep) {
        auto oldest = tiles_.end();
        for (auto it = tiles_.begin(); it != tiles_.end(); ++it)
            if (it->second.lastFrame + 2 <= frame && (oldest == tiles_.end() || it->second.lastFrame < oldest->second.lastFrame)) oldest = it;
        if (oldest == tiles_.end()) break;
        bytes_ -= oldest->second.bytes;
        retired_.push_back(oldest->second);
        tiles_.erase(oldest);
    }
}

void VkSatellite::trim() { for (auto& [k, t] : tiles_) { bytes_ -= t.bytes; retired_.push_back(t); } tiles_.clear(); }

void VkSatellite::destroyRetired(std::uint64_t frame, bool all) {
    std::size_t kept = 0;
    for (auto& t : retired_) { if (all || t.lastFrame + 2 <= frame) release(t); else retired_[kept++] = t; }
    retired_.resize(kept);
}
}  // namespace iosmaps::core
