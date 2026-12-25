// ground_gpu.cpp — see ground_gpu.hpp (globe ground tiles on the GPU). Claude 2026-12-17.
#include "ground_gpu.hpp"
#include "diag.hpp"
#include "globe.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace iosmaps::core {
namespace {
// Same 96-byte layout as vk_renderer.cpp Push (map_globe.vert / ground.vert): transform, rotation, color, line, stripe, view.
struct GroundPush { float transform[4], rotation[4], color[4], line[4], stripe[4], view[4]; };
static_assert(sizeof(GroundPush) == 96, "ground push block = map push block");
std::string vkFail(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")"; }
VkDeviceSize align16(VkDeviceSize v) { return (v + 15) & ~VkDeviceSize(15); }
}  // namespace

VkGround::VkGround(VkDevice device, VkPhysicalDevice physical, VkQueue queue, std::uint32_t queueFamily)
    : device_(device), physical_(physical), queue_(queue), queueFamily_(queueFamily) {}

VkGround::~VkGround() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& [key, t] : tiles_) release(t);
    for (auto& t : retired_) release(t);
    if (uploadFence_) vkDestroyFence(device_, uploadFence_, nullptr);
    if (uploadPool_) vkDestroyCommandPool(device_, uploadPool_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (sky_.view) vkDestroyImageView(device_, sky_.view, nullptr);
    if (sky_.image) vkDestroyImage(device_, sky_.image, nullptr);
    if (sky_.memory) vkFreeMemory(device_, sky_.memory, nullptr);
    if (nearest_) vkDestroySampler(device_, nearest_, nullptr);
    if (linear_) vkDestroySampler(device_, linear_, nullptr);
    if (pipe_) vkDestroyPipeline(device_, pipe_, nullptr);
    if (ecefPipe_) vkDestroyPipeline(device_, ecefPipe_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (texLayout_) vkDestroyDescriptorSetLayout(device_, texLayout_, nullptr);
}

std::uint32_t VkGround::memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(physical_, &p);
    for (std::uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

bool VkGround::init(VkRenderPass renderPass, VkDescriptorSetLayout records, const std::uint32_t* vs, std::size_t vsBytes,
                    const std::uint32_t* fs, std::size_t fsBytes, const std::uint32_t* vsEcef, std::size_t vsEcefBytes,
                    const std::uint8_t* skyGrey, std::size_t skyGreyBytes, std::string& error) {
    VkResult r;
    {
        VkDescriptorSetLayoutBinding b[5];
        for (std::uint32_t i = 0; i < 5; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[4].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;   // item 5b L2: sky20Grey ambient is sampled per vertex (ground.vert)
        VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 5; si.pBindings = b;
        if ((r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &texLayout_)) != VK_SUCCESS) { error = vkFail("ground set layout", r); return false; }
    }
    {
        const VkDescriptorSetLayout sets[2] = {records, texLayout_};
        VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GroundPush)};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 2; li.pSetLayouts = sets; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &range;
        if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &layout_)) != VK_SUCCESS) { error = vkFail("ground pipeline layout", r); return false; }
    }
    struct Modules { VkDevice d; VkShaderModule m[3]{}; ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(d, x, nullptr); } } modules{device_};
    const std::uint32_t* code[3] = {vs, fs, vsEcef}; const std::size_t sizes[3] = {vsBytes, fsBytes, vsEcefBytes};
    for (int i = 0; i < 3; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i])) != VK_SUCCESS) { error = vkFail("ground shader", r); return false; }
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = modules.m[i]; stages[i].pName = "main";
    }
    // GroundVertex: SNORM x, y then half-float depth + pad (R16G16_SFLOAT is a mandatory vertex-buffer format).
    VkVertexInputBindingDescription binding{0, sizeof(ground::GroundVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    // + half2 packed terrain normal at 8 (item 5b L2).
    VkVertexInputAttributeDescription attrs[3] = {{0, 0, VK_FORMAT_R16G16_SNORM, 0}, {1, 0, VK_FORMAT_R16G16_SFLOAT, 4},
                                                  {3, 0, VK_FORMAT_R16G16_SFLOAT, 8}};
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &binding;
    vin.vertexAttributeDescriptionCount = 3; vin.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};   // no tests
    VkPipelineColorBlendAttachmentState opaque{};
    opaque.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &opaque;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
    pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &dss; pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds; pi.layout = layout_; pi.renderPass = renderPass; pi.subpass = 0;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &pipe_)) != VK_SUCCESS) { error = vkFail("ground pipeline", r); return false; }
    // Style-79 caps (item 5c): PoleVertex = SNORM16 x4 box position, UNORM16 x2 raster coordinate, half depth + pad
    // (16-bit component formats are mandatory vertex-buffer formats); same layout, fragment stage and states.
    VkVertexInputBindingDescription poleBinding{0, sizeof(ground::PoleVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription poleAttrs[3] = {{0, 0, VK_FORMAT_R16G16B16A16_SNORM, 0}, {1, 0, VK_FORMAT_R16G16_UNORM, 8},
                                                       {2, 0, VK_FORMAT_R16G16_SFLOAT, 12}};
    VkPipelineVertexInputStateCreateInfo poleIn{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    poleIn.vertexBindingDescriptionCount = 1; poleIn.pVertexBindingDescriptions = &poleBinding;
    poleIn.vertexAttributeDescriptionCount = 3; poleIn.pVertexAttributeDescriptions = poleAttrs;
    stages[0].module = modules.m[2];
    pi.pVertexInputState = &poleIn;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &ecefPipe_)) != VK_SUCCESS) { error = vkFail("ground cap pipeline", r); return false; }
    for (int linear = 0; linear < 2; ++linear) {
        VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        s.magFilter = s.minFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        s.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        s.maxLod = 0.f;
        if ((r = vkCreateSampler(device_, &s, nullptr, linear ? &linear_ : &nearest_)) != VK_SUCCESS) { error = vkFail("ground sampler", r); return false; }
    }
    {
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * kMaxTiles};
        VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; pci.maxSets = kMaxTiles; pci.poolSizeCount = 1; pci.pPoolSizes = &size;
        if ((r = vkCreateDescriptorPool(device_, &pci, nullptr, &pool_)) != VK_SUCCESS) { error = vkFail("ground descriptor pool", r); return false; }
    }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cp.queueFamilyIndex = queueFamily_;
    if ((r = vkCreateCommandPool(device_, &cp, nullptr, &uploadPool_)) != VK_SUCCESS) { error = vkFail("ground command pool", r); return false; }
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if ((r = vkCreateFence(device_, &fi, nullptr, &uploadFence_)) != VK_SUCCESS) { error = vkFail("ground fence", r); return false; }
    if (!uploadSky(skyGrey, skyGreyBytes, error)) return false;
    diag::log("vk ground ready maxTiles=%u", kMaxTiles);
    return true;
}

// sky20Grey (item 5b): Apple's cube loader draws the untagged PNGs into a kCGColorSpaceLinearSRGB bitmap (Codex conflict
// answer l.8, 10), so each RGB byte goes through ground::linearFromSrgb and is rounded back to 8 bits; alpha stays.
bool VkGround::uploadSky(const std::uint8_t* faces, std::size_t bytes, std::string& error) {
    constexpr std::uint32_t kFace = 8, kFaceBytes = kFace * kFace * 4;
    if (!faces || bytes != 6 * kFaceBytes) { error = "ground: sky20Grey faces missing"; return false; }
    std::vector<std::uint8_t> linear(faces, faces + bytes);
    for (std::size_t i = 0; i < linear.size(); ++i)
        if (i % 4 != 3) linear[i] = std::uint8_t(std::lround(ground::linearFromSrgb(linear[i] / 255.f) * 255.f));
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent = {kFace, kFace, 1}; ii.mipLevels = 1; ii.arrayLayers = 6; ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL; ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(device_, &ii, nullptr, &sky_.image);
    if (r != VK_SUCCESS) { error = vkFail("ground sky image", r); return false; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, sky_.image, &req);
    auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &sky_.memory)) != VK_SUCCESS) { error = vkFail("ground sky memory", r); return false; }
    if ((r = vkBindImageMemory(device_, sky_.image, sky_.memory, 0)) != VK_SUCCESS) { error = vkFail("ground sky bind", r); return false; }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = sky_.image; vi.viewType = VK_IMAGE_VIEW_TYPE_CUBE; vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
    if ((r = vkCreateImageView(device_, &vi, nullptr, &sky_.view)) != VK_SUCCESS) { error = vkFail("ground sky view", r); return false; }
    VkBuffer stage = VK_NULL_HANDLE; VkDeviceMemory stageMemory = VK_NULL_HANDLE;
    const auto drop = [&] { if (stage) vkDestroyBuffer(device_, stage, nullptr); if (stageMemory) vkFreeMemory(device_, stageMemory, nullptr); };
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if ((r = vkCreateBuffer(device_, &bi, nullptr, &stage)) != VK_SUCCESS) { drop(); error = vkFail("ground sky staging", r); return false; }
    vkGetBufferMemoryRequirements(device_, stage, &req);
    const auto hostType = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo si{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; si.allocationSize = req.size; si.memoryTypeIndex = hostType;
    void* mapped = nullptr;
    if (hostType == UINT32_MAX || vkAllocateMemory(device_, &si, nullptr, &stageMemory) != VK_SUCCESS ||
        vkBindBufferMemory(device_, stage, stageMemory, 0) != VK_SUCCESS ||
        vkMapMemory(device_, stageMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) { drop(); error = "ground sky staging memory"; return false; }
    std::memcpy(mapped, linear.data(), bytes);
    vkUnmapMemory(device_, stageMemory);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = uploadPool_; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &ca, &cmd) != VK_SUCCESS) { drop(); error = "ground sky command buffer"; return false; }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = sky_.image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6};
    copy.imageExtent = {kFace, kFace, 1};
    vkCmdCopyBufferToImage(cmd, stage, sky_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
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
    if (r != VK_SUCCESS) { error = vkFail("ground sky upload", r); return false; }
    diag::log("vk ground sky20Grey cube ready (+Z centre linear %u,%u,%u)", linear[4 * kFaceBytes + 27 * 4], linear[4 * kFaceBytes + 27 * 4 + 1],
              linear[4 * kFaceBytes + 27 * 4 + 2]);
    return true;
}

bool VkGround::makeImage(VkFormat format, int w, int h, Image& out, std::string& error) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = format; ii.extent = {std::uint32_t(w), std::uint32_t(h), 1};
    ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT; ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(device_, &ii, nullptr, &out.image);
    if (r != VK_SUCCESS) { error = vkFail("ground image", r); return false; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, out.image, &req);
    auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &out.memory)) != VK_SUCCESS) { error = vkFail("ground image memory", r); return false; }
    if ((r = vkBindImageMemory(device_, out.image, out.memory, 0)) != VK_SUCCESS) { error = vkFail("ground image bind", r); return false; }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if ((r = vkCreateImageView(device_, &vi, nullptr, &out.view)) != VK_SUCCESS) { error = vkFail("ground image view", r); return false; }
    return true;
}

void VkGround::release(Tile& t) {
    if (t.set) vkFreeDescriptorSets(device_, pool_, 1, &t.set);
    for (auto& im : t.images) {
        if (im.view) vkDestroyImageView(device_, im.view, nullptr);
        if (im.image) vkDestroyImage(device_, im.image, nullptr);
        if (im.memory) vkFreeMemory(device_, im.memory, nullptr);
        im = {};
    }
    if (t.buffer) vkDestroyBuffer(device_, t.buffer, nullptr);
    if (t.memory) vkFreeMemory(device_, t.memory, nullptr);
    t.set = VK_NULL_HANDLE; t.buffer = VK_NULL_HANDLE; t.memory = VK_NULL_HANDLE;
}

bool VkGround::upload(const TileKey& key, const ground::GroundTile& g, std::uint64_t frame, std::string& error) {
    if (tiles_.count(key)) return true;
    if (tiles_.size() >= kMaxTiles) evict(kMaxTiles - 1, SIZE_MAX, frame);
    if (tiles_.size() >= kMaxTiles) { error = "ground: all descriptor sets in use"; return false; }
    if ((g.ecef ? g.poleVertices.empty() : g.vertices.empty()) || g.raster.empty() || g.rasterW <= 0 || g.rasterH <= 0 || g.paletteW <= 0 || g.paletteH <= 0) {
        error = "ground: empty tile"; return false;
    }
    Tile t;
    const auto fail = [&](const std::string& why) { error = why; release(t); return false; };
    // Mesh buffer (host-visible, written once): vertices, then UInt16 indices.
    const VkDeviceSize vbytes = g.ecef ? g.poleVertices.size() * sizeof(ground::PoleVertex) : g.vertices.size() * sizeof(ground::GroundVertex);
    const VkDeviceSize ibytes = g.indices.size() * 2;
    const void* vdata = g.ecef ? static_cast<const void*>(g.poleVertices.data()) : static_cast<const void*>(g.vertices.data());
    {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = vbytes + ibytes;
        bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = vkCreateBuffer(device_, &bi, nullptr, &t.buffer);
        if (r != VK_SUCCESS) return fail(vkFail("ground buffer", r));
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, t.buffer, &req);
        const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) return fail("ground: no host-visible memory");
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
        if ((r = vkAllocateMemory(device_, &ai, nullptr, &t.memory)) != VK_SUCCESS) return fail(vkFail("ground buffer memory", r));
        if ((r = vkBindBufferMemory(device_, t.buffer, t.memory, 0)) != VK_SUCCESS) return fail(vkFail("ground buffer bind", r));
        void* mapped = nullptr;
        if ((r = vkMapMemory(device_, t.memory, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS) return fail(vkFail("ground map", r));
        std::memcpy(mapped, vdata, vbytes);
        std::memcpy(static_cast<unsigned char*>(mapped) + vbytes, g.indices.data(), ibytes);
        vkUnmapMemory(device_, t.memory);
        t.indexOffset = vbytes;
    }
    // Images: 0 index R8, 1 climate RG8 (1 x 1 neutral when off), 2 palette RGBA8, 3 ramp RGBA8 256 x 1.
    const std::uint8_t neutral[2] = {3, 3};
    struct Src { VkFormat format; int w, h; const std::uint8_t* data; std::size_t bytes; };
    const Src src[4] = {
        {VK_FORMAT_R8_UNORM, g.rasterW, g.rasterH, g.raster.data(), g.raster.size()},
        {VK_FORMAT_R8G8_UNORM, g.climate.empty() ? 1 : g.climateW, g.climate.empty() ? 1 : g.climateH,
         g.climate.empty() ? neutral : g.climate.data(), g.climate.empty() ? 2 : g.climate.size()},
        {VK_FORMAT_R8G8B8A8_UNORM, g.paletteW, g.paletteH, g.palette.data(), g.palette.size()},
        {VK_FORMAT_R8G8B8A8_UNORM, 256, 1, g.ramp.data(), g.ramp.size()}};
    VkDeviceSize offsets[4], staged = 0;
    for (int i = 0; i < 4; ++i) {
        const int texel = src[i].format == VK_FORMAT_R8_UNORM ? 1 : src[i].format == VK_FORMAT_R8G8_UNORM ? 2 : 4;
        if (src[i].bytes != std::size_t(src[i].w) * std::size_t(src[i].h) * std::size_t(texel)) return fail("ground: image size mismatch");
        offsets[i] = staged; staged = align16(staged + src[i].bytes);
        if (!makeImage(src[i].format, src[i].w, src[i].h, t.images[i], error)) { release(t); return false; }
    }
    VkBuffer stage = VK_NULL_HANDLE; VkDeviceMemory stageMemory = VK_NULL_HANDLE;
    const auto dropStage = [&] { if (stage) vkDestroyBuffer(device_, stage, nullptr); if (stageMemory) vkFreeMemory(device_, stageMemory, nullptr); };
    {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = staged; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = vkCreateBuffer(device_, &bi, nullptr, &stage);
        if (r != VK_SUCCESS) { dropStage(); return fail(vkFail("ground staging", r)); }
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, stage, &req);
        const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
        if (type == UINT32_MAX || vkAllocateMemory(device_, &ai, nullptr, &stageMemory) != VK_SUCCESS ||
            vkBindBufferMemory(device_, stage, stageMemory, 0) != VK_SUCCESS) { dropStage(); return fail("ground staging memory"); }
        void* mapped = nullptr;
        if (vkMapMemory(device_, stageMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) { dropStage(); return fail("ground staging map"); }
        for (int i = 0; i < 4; ++i) std::memcpy(static_cast<unsigned char*>(mapped) + offsets[i], src[i].data, src[i].bytes);
        vkUnmapMemory(device_, stageMemory);
    }
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = uploadPool_; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &ca, &cmd) != VK_SUCCESS) { dropStage(); return fail("ground command buffer"); }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    for (int i = 0; i < 4; ++i) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = t.images[i].image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy copy{};
        copy.bufferOffset = offsets[i];
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {std::uint32_t(src[i].w), std::uint32_t(src[i].h), 1};
        vkCmdCopyBufferToImage(cmd, stage, t.images[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
    VkResult r = vkQueueSubmit(queue_, 1, &si, uploadFence_);
    if (r == VK_SUCCESS) r = vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, 2'000'000'000ull);
    if (r != VK_SUCCESS) vkDeviceWaitIdle(device_);   // never free a command buffer or staging buffer still in flight
    vkResetFences(device_, 1, &uploadFence_);
    vkFreeCommandBuffers(device_, uploadPool_, 1, &cmd);
    if (r != VK_SUCCESS) { dropStage(); return fail(vkFail("ground upload submit", r)); }
    dropStage();
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsa.descriptorPool = pool_; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &texLayout_;
    if ((r = vkAllocateDescriptorSets(device_, &dsa, &t.set)) != VK_SUCCESS) return fail(vkFail("ground descriptor set", r));
    VkDescriptorImageInfo infos[5];
    VkWriteDescriptorSet writes[5];
    for (int i = 0; i < 5; ++i) {
        infos[i] = {i == 0 ? nearest_ : linear_, i == 4 ? sky_.view : t.images[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = t.set; writes[i].dstBinding = std::uint32_t(i); writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[i].pImageInfo = &infos[i];
    }
    vkUpdateDescriptorSets(device_, 5, writes, 0, nullptr);
    t.draws = g.draws;
    t.ecef = g.ecef; std::copy(g.box, g.box + 6, t.box);
    std::copy(g.quant, g.quant + 4, t.quant);
    t.params[0] = g.climate.empty() ? 0.f : 1.f; t.params[1] = g.rampLo; t.params[2] = g.rampHi; t.params[3] = g.hasRamp ? 1.f : 0.f;
    t.bytes = g.gpuBytes();
    t.lastFrame = frame;
    bytes_ += t.bytes;
    tiles_.emplace(key, std::move(t));
    return true;
}

std::size_t VkGround::draw(VkCommandBuffer cmd, const std::vector<std::pair<TileKey, std::uint32_t>>& tiles, const float rotation[4],
                           const double lightEcef[3], std::uint64_t frame, float normalW, bool preserveHeight) {
    std::size_t drawn = 0;
    VkPipeline bound = VK_NULL_HANDLE;
    for (const auto& [key, record] : tiles) {
        const auto it = tiles_.find(key);
        if (it == tiles_.end()) continue;
        Tile& t = it->second;
        const VkPipeline want = t.ecef ? ecefPipe_ : pipe_;
        if (bound != want) { vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want); bound = want; }
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 1, 1, &t.set, 0, nullptr);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &t.buffer, &zero);
        vkCmdBindIndexBuffer(cmd, t.buffer, t.indexOffset, VK_INDEX_TYPE_UINT16);
        GroundPush p{};
        std::copy(t.quant, t.quant + 4, p.transform);
        std::copy(rotation, rotation + 4, p.rotation);
        std::copy(t.params, t.params + 4, p.color);
        p.line[3] = 1.f;
        p.line[0] = normalW; p.line[1] = preserveHeight ? 1.f : 0.f;   // item 5b L2 (ground.vert terrainNormal)
        p.view[0] = static_cast<float>(record);
        if (t.ecef) for (int k = 0; k < 3; ++k) p.stripe[k] = static_cast<float>(lightEcef[k]);   // box axes = ECEF
        else globe::lightInTile(key, lightEcef, p.stripe);
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        for (const auto& d : t.draws) vkCmdDrawIndexed(cmd, d.indexCount, 1, d.firstIndex, d.vertexOffset, 0);
        t.lastFrame = frame;
        ++drawn;
    }
    return drawn;
}

bool VkGround::box(const TileKey& key, double centre[3], double half[3]) const {
    const auto it = tiles_.find(key);
    if (it == tiles_.end() || !it->second.ecef) return false;
    for (int k = 0; k < 3; ++k) { centre[k] = it->second.box[k]; half[k] = it->second.box[3 + k]; }
    return true;
}

void VkGround::evict(std::size_t keep, std::size_t budget, std::uint64_t frame) {
    while (tiles_.size() > keep || bytes_ > budget) {
        auto oldest = tiles_.end();
        for (auto it = tiles_.begin(); it != tiles_.end(); ++it)
            if (it->second.lastFrame + 2 <= frame && (oldest == tiles_.end() || it->second.lastFrame < oldest->second.lastFrame)) oldest = it;
        if (oldest == tiles_.end()) break;
        diag::log("vk ground evict %d/%u/%u bytes=%zu", oldest->first.z, oldest->first.x, oldest->first.y, oldest->second.bytes);
        bytes_ -= oldest->second.bytes;
        retired_.push_back(std::move(oldest->second));
        tiles_.erase(oldest);
    }
}

void VkGround::trim(std::uint64_t) {
    for (auto& [key, t] : tiles_) { bytes_ -= t.bytes; retired_.push_back(std::move(t)); }
    tiles_.clear();
}

void VkGround::destroyRetired(std::uint64_t frame, bool all) {
    std::size_t kept = 0;
    for (auto& t : retired_) {
        if (all || t.lastFrame + 2 <= frame) release(t);
        else retired_[kept++] = std::move(t);
    }
    retired_.resize(kept);
}
}  // namespace iosmaps::core
