// marks_gpu.cpp — see marks_gpu.hpp. Claude 2026-12-19. Pipeline/descriptor/sampler/upload patterns as sat_gpu.cpp.
#include "marks_gpu.hpp"
#include "diag.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace iosmaps::core {
namespace {
struct MarksPush { float rotation[4], screen[4]; globe::GroundDepth ground; std::uint32_t hidden; };
static_assert(sizeof(MarksPush) == 100 && offsetof(MarksPush, hidden) == 96, "marks push block");
std::string vkFail(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(static_cast<int>(r)) + ")"; }
// ARGB (Android colour int) -> premultiplied RGBA bytes in memory order (VK_FORMAT_R8G8B8A8_UNORM attribute).
std::uint32_t premultiplied(std::uint32_t argb) {
    const std::uint32_t a = argb >> 24, r = (argb >> 16) & 0xFF, g = (argb >> 8) & 0xFF, b = argb & 0xFF;
    return ((r * a + 127) / 255) | (((g * a + 127) / 255) << 8) | (((b * a + 127) / 255) << 16) | (a << 24);
}
}  // namespace

VkMarks::VkMarks(VkDevice device, VkPhysicalDevice physical) : device_(device), physical_(physical) {}

VkMarks::~VkMarks() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& s : slots_) { freeHost(s.vb, s.vm, s.vmap); freeHost(s.stage, s.sm, s.smap); }
    if (sheetView_) vkDestroyImageView(device_, sheetView_, nullptr);
    if (sheet_) vkDestroyImage(device_, sheet_, nullptr);
    if (sheetMemory_) vkFreeMemory(device_, sheetMemory_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    if (pipe_) vkDestroyPipeline(device_, pipe_, nullptr);
    if (visible_) vkDestroyPipeline(device_, visible_, nullptr);
    for (auto p : {covered_, once_, visibleOnce_}) if (p) vkDestroyPipeline(device_, p, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (setLayout_) vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
}

std::uint32_t VkMarks::memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties p;
    vkGetPhysicalDeviceMemoryProperties(physical_, &p);
    for (std::uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

bool VkMarks::hostBuffer(VkDeviceSize bytes, VkBufferUsageFlags usage, VkBuffer& buffer, VkDeviceMemory& memory, void*& mapped,
                         std::string& error) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult r = vkCreateBuffer(device_, &bi, nullptr, &buffer);
    if (r != VK_SUCCESS) { error = vkFail("marks buffer", r); return false; }
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, buffer, &req);
    const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(device_, &ai, nullptr, &memory) != VK_SUCCESS ||
        vkBindBufferMemory(device_, buffer, memory, 0) != VK_SUCCESS || vkMapMemory(device_, memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        freeHost(buffer, memory, mapped);
        error = "marks buffer memory";
        return false;
    }
    return true;
}

void VkMarks::freeHost(VkBuffer& buffer, VkDeviceMemory& memory, void*& mapped) {
    if (mapped && memory) vkUnmapMemory(device_, memory);
    if (buffer) vkDestroyBuffer(device_, buffer, nullptr);
    if (memory) vkFreeMemory(device_, memory, nullptr);
    buffer = VK_NULL_HANDLE; memory = VK_NULL_HANDLE; mapped = nullptr;
}

bool VkMarks::init(VkRenderPass renderPass, const std::uint32_t* vs, std::size_t vsBytes, const std::uint32_t* fs, std::size_t fsBytes,
                   std::string& error) {
    VkResult r;
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 1; si.pBindings = &b;
    if ((r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &setLayout_)) != VK_SUCCESS) { error = vkFail("marks set layout", r); return false; }
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(MarksPush)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1; li.pSetLayouts = &setLayout_; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &range;
    if ((r = vkCreatePipelineLayout(device_, &li, nullptr, &layout_)) != VK_SUCCESS) { error = vkFail("marks pipeline layout", r); return false; }
    struct Modules { VkDevice d; VkShaderModule m[2]{}; ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(d, x, nullptr); } } modules{device_};
    const std::uint32_t* code[2] = {vs, fs}; const std::size_t sizes[2] = {vsBytes, fsBytes};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        if ((r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i])) != VK_SUCCESS) { error = vkFail("marks shader", r); return false; }
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = modules.m[i]; stages[i].pName = "main";
    }
    VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[5] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, x)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, u)},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, rgba)},
        {3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, edge)},
        {4, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, depth)}};
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1; vin.pVertexBindingDescriptions = &binding; vin.vertexAttributeDescriptionCount = 5; vin.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};   // no depth/stencil test
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;   // premultiplied alpha: result = src + dst * (1 - src.a)
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE; blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &blend;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
    pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &dss; pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds; pi.layout = layout_; pi.renderPass = renderPass; pi.subpass = 0;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &pipe_)) != VK_SUCCESS) { error = vkFail("marks pipeline", r); return false; }
    // Read the building depth without modifying it. A covered stroke may blend only
    // once per sample even where the cap, join and segment triangles overlap.
    dss.depthTestEnable = VK_TRUE;
    dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &visible_)) != VK_SUCCESS) {
        error = vkFail("visible navigation pipeline", r);
        return false;
    }
    dss.depthCompareOp = VK_COMPARE_OP_GREATER;
    dss.stencilTestEnable = VK_TRUE;
    dss.front.compareOp = VK_COMPARE_OP_EQUAL;
    dss.front.compareMask = dss.front.writeMask = 0x40;
    dss.front.passOp = VK_STENCIL_OP_INVERT;
    dss.back = dss.front;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &covered_)) != VK_SUCCESS) {
        error = vkFail("covered navigation pipeline", r);
        return false;
    }
    dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &visibleOnce_)) != VK_SUCCESS) { error = vkFail("fading navigation pipeline", r); return false; }
    dss.depthTestEnable = VK_FALSE;
    if ((r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &once_)) != VK_SUCCESS) { error = vkFail("fading line pipeline", r); return false; }
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR; sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sc.maxLod = 0.f;
    if ((r = vkCreateSampler(device_, &sc, nullptr, &sampler_)) != VK_SUCCESS) { error = vkFail("marks sampler", r); return false; }
    // The sheet: one RGBA8 image, cleared to transparent on first use (prepare), so the 1 px gaps between images sample as 0.
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM; ii.extent = {std::uint32_t(kSheet), std::uint32_t(kSheet), 1};
    ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT; ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if ((r = vkCreateImage(device_, &ii, nullptr, &sheet_)) != VK_SUCCESS) { error = vkFail("marks sheet", r); return false; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, sheet_, &req);
    auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    if ((r = vkAllocateMemory(device_, &ai, nullptr, &sheetMemory_)) != VK_SUCCESS) { error = vkFail("marks sheet memory", r); return false; }
    if ((r = vkBindImageMemory(device_, sheet_, sheetMemory_, 0)) != VK_SUCCESS) { error = vkFail("marks sheet bind", r); return false; }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = sheet_; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = VK_FORMAT_R8G8B8A8_UNORM; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if ((r = vkCreateImageView(device_, &vi, nullptr, &sheetView_)) != VK_SUCCESS) { error = vkFail("marks sheet view", r); return false; }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pci.maxSets = 1; pci.poolSizeCount = 1; pci.pPoolSizes = &size;
    if ((r = vkCreateDescriptorPool(device_, &pci, nullptr, &pool_)) != VK_SUCCESS) { error = vkFail("marks descriptor pool", r); return false; }
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; dsa.descriptorPool = pool_; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &setLayout_;
    if ((r = vkAllocateDescriptorSets(device_, &dsa, &set_)) != VK_SUCCESS) { error = vkFail("marks descriptor set", r); return false; }
    VkDescriptorImageInfo info{sampler_, sheetView_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = set_; w.dstBinding = 0; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &info;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    diag::log("vk marks ready sheet=%d", kSheet);
    return true;
}

bool VkMarks::place(Image& img) {
    if (img.w <= 0 || img.h <= 0 || img.w + kPad > kSheet || img.h + kPad > kSheet) return false;
    if (shelfX_ + img.w + kPad > kSheet) { shelfY_ += shelfH_; shelfX_ = 0; shelfH_ = 0; }
    if (shelfY_ + img.h + kPad > kSheet) return false;
    img.x = shelfX_; img.y = shelfY_; img.placed = true;
    shelfX_ += img.w + kPad;
    shelfH_ = std::max(shelfH_, img.h + kPad);
    return true;
}

void VkMarks::repackAll() {
    shelfX_ = kWhite + kPad; shelfY_ = 0; shelfH_ = kWhite + kPad;
    dirty_.clear();
    std::size_t placed = 0, failed = 0;
    for (auto& [id, img] : images_) {
        img.placed = false;
        if (place(img)) { dirty_.push_back(id); ++placed; } else ++failed;
    }
    sheetReady_ = false;   // cleared again before the copies (old images must not show through the gaps)
    whiteDirty_ = true;
    diag::log("vk marks repack images=%zu placed=%zu notPlaced=%zu", images_.size(), placed, failed);
}

void VkMarks::setImage(int id, int width, int height, std::vector<std::uint8_t> rgba) {
    if (width <= 0 || height <= 0 || rgba.size() != std::size_t(width) * std::size_t(height) * 4) {
        diag::log("vk marks image %d rejected %dx%d bytes=%zu", id, width, height, rgba.size());
        return;
    }
    Image& img = images_[id];
    const bool sameSpot = img.placed && img.w == width && img.h == height;
    img.w = width; img.h = height; img.rgba = std::move(rgba);
    if (!sameSpot) {
        img.placed = false;
        if (!place(img)) repackAll();   // repack includes this image
    }
    if (img.placed) dirty_.push_back(id);
    else diag::log("vk marks image %d %dx%d does not fit the sheet", id, width, height);
}

void VkMarks::releaseImage(int id) { images_.erase(id); }   // its sheet area is reused at the next repack

void VkMarks::addLine(std::vector<Vertex>& out, const MarkFrame::Line& line, const MarkFrame&) const {
    const float e = line.halfWidth + (line.fading ? 0.f : 0.5f), soft = line.fading ? 0.f : e;   // geometry reaches 0.5 px past the stroke for the anti-aliased edge
    std::uint32_t c = premultiplied(line.argb);
    const bool painted = line.colours.size() * 2 == line.xy.size();
    const auto cAt = [&](std::size_t pair) { return painted ? premultiplied(line.colours[pair]) : c; };
    const float wu = (kWhite * 0.5f) / kSheet, wv = (kWhite * 0.5f) / kSheet;   // centre of the white block
    // Raised route (line.depth, one per xy pair): each vertex carries its point's depth; z/w is affine in screen space, so
    // the rasterizer's interpolation along a segment is exact. -1 = the ground-ray depth of marks.frag, as before.
    const bool raised = line.depth.size() * 2 == line.xy.size();
    const auto dAt = [&](std::size_t pair) { const float d = raised ? line.depth[pair] : -1.f; return std::isfinite(d) ? d : -1.f; };
    const auto sAt = [&](std::size_t pair) { return raised && pair < line.slope.size() && std::isfinite(line.slope[pair]) ? line.slope[pair] : 0.f; };
    const auto off = [](float d, float slope, float dy) { return d < 0.f ? d : std::max(0.f, d + slope * dy); };
    const auto vert = [&](float x, float y, float edge, float d) { out.push_back({x, y, wu, wv, c, edge, soft, d}); };
    const int discSegments = std::clamp(int(std::ceil(e * 1.5f)) + 8, 8, 32);
    const auto disc = [&](float x, float y, float d, float s) {
        for (int i = 0; i < discSegments; ++i) {
            const float a0 = 6.2831853f * i / discSegments, a1 = 6.2831853f * (i + 1) / discSegments;
            vert(x, y, 0.f, d);
            vert(x + e * std::cos(a0), y + e * std::sin(a0), e, off(d, s, e * std::sin(a0)));
            vert(x + e * std::cos(a1), y + e * std::sin(a1), e, off(d, s, e * std::sin(a1)));
        }
    };
    const auto& p = line.xy;
    // A line in several colours (slow traffic): the round joins have one colour each and lie under the stretches, or the colours would run into
    // each other in round steps. See-through lines keep what was drawn first in a pixel, so there the stretches come first.
    const bool joinsFirst = painted && !line.fading;
    for (int pass = 0; pass < (painted ? 2 : 1); ++pass)
    for (std::size_t i = 0; i + 1 < p.size(); i += 2) {
        const bool joins = !painted || (pass == 0) == joinsFirst, stretches = !painted || !joins;
        const float ax = p[i], ay = p[i + 1];
        if (std::isnan(ax) || std::isnan(ay)) continue;
        const float da = dAt(i / 2), sa = sAt(i / 2);
        const std::uint32_t ca = cAt(i / 2);
        c = ca;
        if (joins) disc(ax, ay, da, sa);   // round join / round cap
        if (i + 3 >= p.size()) break;
        if (!stretches) continue;
        const float bx = p[i + 2], by = p[i + 3];
        if (std::isnan(bx) || std::isnan(by)) continue;
        const float db = dAt(i / 2 + 1), sb = sAt(i / 2 + 1);
        const float dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-3f) continue;
        const float nx = -dy / len * e, ny = dx / len * e;
        const float a1 = off(da, sa, ny), a2 = off(da, sa, -ny), b1 = off(db, sb, ny), b2 = off(db, sb, -ny);
        const std::uint32_t cb = cAt(i / 2 + 1);
        vert(ax + nx, ay + ny, e, a1); c = cb; vert(bx + nx, by + ny, e, b1); vert(bx - nx, by - ny, -e, b2);
        c = ca; vert(ax + nx, ay + ny, e, a1); c = cb; vert(bx - nx, by - ny, -e, b2); c = ca; vert(ax - nx, ay - ny, -e, a2);
    }
}

void VkMarks::addPin(std::vector<Vertex>& out, const MarkFrame::Pin& pin) const {
    const auto it = images_.find(pin.image);
    if (it == images_.end() || !it->second.placed || std::isnan(pin.x) || std::isnan(pin.y)) return;
    const Image& img = it->second;
    const float a = std::clamp(pin.alpha, 0.f, 1.f);
    if (a <= 0.f) return;
    const std::uint32_t ab = std::uint32_t(std::lround(a * 255));
    const std::uint32_t tint = ab | (ab << 8) | (ab << 16) | (ab << 24);   // premultiplied white * alpha
    const float pw = img.w * pin.scale, ph = img.h * pin.scale, x0 = -pin.anchorU * pw, y0 = -pin.anchorV * ph, x1 = x0 + pw, y1 = y0 + ph;
    const float rad = pin.rotationDeg * 0.017453293f, cs = std::cos(rad), sn = std::sin(rad);   // clockwise on screen (y down)
    const float u0 = float(img.x) / kSheet, v0 = float(img.y) / kSheet, u1 = float(img.x + img.w) / kSheet, v1 = float(img.y + img.h) / kSheet;
    const auto vert = [&](float lx, float ly, float u, float v) {
        const float dy = (lx * sn + ly * cs) * pin.squash;
        const float depth = !(pin.depth >= 0.f) ? -1.f : std::max(0.f, pin.depth + pin.depthSlope * dy);
        out.push_back({pin.x + lx * cs - ly * sn, pin.y + dy, u, v, tint, 0.f, 0.f, depth});
    };
    vert(x0, y0, u0, v0); vert(x1, y0, u1, v0); vert(x1, y1, u1, v1);
    vert(x0, y0, u0, v0); vert(x1, y1, u1, v1); vert(x0, y1, u0, v1);
}

bool VkMarks::prepare(VkCommandBuffer cmd, std::uint32_t slotIndex, const MarkFrame& frame, std::string& error) {
    Slot& s = slots_[slotIndex % 2];
    // 1. Sheet copies (this slot's staging buffer: its previous frame has finished, the renderer waited on its fence).
    std::vector<int> copies;
    for (int id : dirty_) { const auto it = images_.find(id); if (it != images_.end() && it->second.placed) copies.push_back(id); }
    std::sort(copies.begin(), copies.end()); copies.erase(std::unique(copies.begin(), copies.end()), copies.end());
    dirty_.clear();
    if (copies.size() || whiteDirty_ || !sheetReady_) {
        VkDeviceSize bytes = whiteDirty_ ? kWhite * kWhite * 4 : 0;
        for (int id : copies) bytes += VkDeviceSize(images_[id].w) * images_[id].h * 4;
        if (bytes > s.stageBytes) {
            freeHost(s.stage, s.sm, s.smap);
            const VkDeviceSize grown = std::max<VkDeviceSize>(bytes, 256 * 1024);
            if (!hostBuffer(grown, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, s.stage, s.sm, s.smap, error)) { s.stageBytes = 0; return false; }
            s.stageBytes = grown;
        }
        std::vector<VkBufferImageCopy> regions;
        VkDeviceSize at = 0;
        auto* dst = static_cast<std::uint8_t*>(s.smap);
        if (whiteDirty_) {
            std::memset(dst, 0xFF, kWhite * kWhite * 4);
            VkBufferImageCopy c{}; c.bufferOffset = 0; c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.imageOffset = {0, 0, 0}; c.imageExtent = {std::uint32_t(kWhite), std::uint32_t(kWhite), 1};
            regions.push_back(c); at = kWhite * kWhite * 4;
        }
        for (int id : copies) {
            const Image& img = images_[id];
            std::memcpy(dst + at, img.rgba.data(), img.rgba.size());
            VkBufferImageCopy c{}; c.bufferOffset = at; c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.imageOffset = {img.x, img.y, 0}; c.imageExtent = {std::uint32_t(img.w), std::uint32_t(img.h), 1};
            regions.push_back(c); at += img.rgba.size();
        }
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = sheet_; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        // Earlier frames (same queue) may still sample the sheet: their fragment reads finish before these writes.
        // A repack (sheetReady_ false after use) still waits for those reads; only its old contents are dropped (UNDEFINED).
        b.srcAccessMask = sheetUsed_ ? VK_ACCESS_SHADER_READ_BIT : 0;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = sheetReady_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        vkCmdPipelineBarrier(cmd, sheetUsed_ ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        if (!sheetReady_) {   // first use or repack: transparent everywhere, so gaps and released areas sample as 0
            const VkClearColorValue zero{};
            const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(cmd, sheet_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &all);
            VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        }
        if (!regions.empty())
            vkCmdCopyBufferToImage(cmd, s.stage, sheet_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, std::uint32_t(regions.size()), regions.data());
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        sheetReady_ = true; sheetUsed_ = true; whiteDirty_ = false;
    }
    // 2. This frame's triangles: lines (already in z order), then pins above them.
    s.vertices = 0;
    s.draws.clear();
    s.ground = frame.ground;
    if (!(frame.width > 0 && frame.height > 0) || (frame.lines.empty() && frame.pins.empty() && frame.triangles.empty())) return true;
    std::vector<Vertex> verts;
    // Preserve z order. Reuse the same stroke vertices for both depth tests and
    // keep the ordinary billboard path batched as before. See NavCheckTest FOLLOW.
    const auto queue = [&](VkPipeline pipe, std::uint32_t first, std::uint32_t tint = 0) {
        const auto count = std::uint32_t(verts.size()) - first;
        if (!count) return;
        if (pipe == pipe_ && !s.draws.empty() && s.draws.back().pipe == pipe_)
            s.draws.back().count += count;
        else s.draws.push_back({pipe, first, count, tint});
    };
    for (const auto& c : frame.triangles) verts.push_back({c.x, c.y, (kWhite * 0.5f) / kSheet, (kWhite * 0.5f) / kSheet, c.rgba, c.edge, c.half, -1.f});
    queue(pipe_, 0);
    for (const auto& l : frame.lines) {
        const auto first = std::uint32_t(verts.size());
        addLine(verts, l, frame);
        const bool test = frame.depth && (l.hidden >> 24);
        queue(l.fading ? test ? visibleOnce_ : once_ : test ? visible_ : pipe_, first);
        if (test) queue(covered_, first, premultiplied(l.hidden));
    }
    for (const auto& strip : frame.strips) {
        const auto it = images_.find(strip.image);
        if (it == images_.end() || !it->second.placed) continue;
        const auto first = std::uint32_t(verts.size());
        const Image& img = it->second;
        for (const auto& c : strip.corners)
            verts.push_back({c.x, c.y, (float(img.x) + c.u * float(img.w)) / kSheet, (float(img.y) + c.v * float(img.h)) / kSheet, premultiplied(c.argb), 0.f, 0.f, -1.f});
        queue(pipe_, first);
    }
    for (const auto& pin : frame.pins) {
        const auto first = std::uint32_t(verts.size());
        addPin(verts, pin);
        const auto alt = images_.find(pin.hiddenImage);
        const bool test = frame.depth && pin.hiddenImage && alt != images_.end() && alt->second.placed;
        queue(test ? visible_ : pipe_, first);
        if (test) {
            auto hidden = pin;
            hidden.image = pin.hiddenImage;
            hidden.alpha *= pin.hiddenAlpha;
            const auto start = std::uint32_t(verts.size());
            addPin(verts, hidden);
            queue(covered_, start);
        }
    }
    if (verts.empty()) return true;
    const VkDeviceSize bytes = verts.size() * sizeof(Vertex);
    if (bytes > s.vbBytes) {
        freeHost(s.vb, s.vm, s.vmap);
        const VkDeviceSize grown = std::max<VkDeviceSize>(bytes * 3 / 2, 64 * 1024);
        if (!hostBuffer(grown, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, s.vb, s.vm, s.vmap, error)) { s.vbBytes = 0; return false; }
        s.vbBytes = grown;
    }
    std::memcpy(s.vmap, verts.data(), bytes);
    s.vertices = std::uint32_t(verts.size());
    s.screenW = frame.width; s.screenH = frame.height;
    const std::uint64_t sig = (std::uint64_t(frame.lines.size()) << 32) | frame.pins.size();
    if (sig != logged_) { logged_ = sig; diag::log("vk marks frame lines=%zu pins=%zu vertices=%u", frame.lines.size(), frame.pins.size(), s.vertices); }
    return true;
}

std::size_t VkMarks::draw(VkCommandBuffer cmd, std::uint32_t slotIndex, const float rotation[4], VkExtent2D extent) {
    const Slot& s = slots_[slotIndex % 2];
    if (!s.vertices || !s.vb) return 0;
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D full{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &full);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &s.vb, &zero);
    MarksPush p{};
    std::copy(rotation, rotation + 4, p.rotation);
    p.screen[0] = 2.f / s.screenW; p.screen[1] = 2.f / s.screenH;   // prepare only fills vertices for width/height > 0
    p.ground = s.ground;
    for (const auto& draw : s.draws) {
        // Only navigation draws need a ground hit. Check ordinary pins in the same tilted FOLLOW frame.
        p.screen[2] = draw.pipe == pipe_ || draw.pipe == once_ ? 0.f : 1.f;
        if (draw.pipe == covered_ || draw.pipe == once_ || draw.pipe == visibleOnce_) {
            // Marks are last in this render pass. Reset only stencil, never building depth.
            VkClearAttachment clear{};
            clear.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            const VkClearRect rect{full, 0, 1};
            vkCmdClearAttachments(cmd, 1, &clear, 1, &rect);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.pipe);
        p.hidden = draw.tint;
        vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof p, &p);
        vkCmdDraw(cmd, draw.count, 1, draw.first, 0);
    }
    return s.draws.size();
}

}  // namespace iosmaps::core
