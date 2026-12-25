#pragma once
// marks_gpu — app pins and route lines drawn by the map renderer itself (owner 2026-12-18/19: REA screens' pins and route
// lines move from a Kotlin Canvas layer over the map into Core's own Vulkan pass, same frame as the map, no extra layer).
//
// What it draws: screen-space triangles after the labels, inside the map render pass. Lines = round-capped, round-joined
// strokes (a quad per segment + a disc at every point) with a 1 px anti-aliased edge, lowest z first. Pins = their bitmap at
// the anchor, rotated clockwise about it, with alpha, above all lines, lowest z first (the same order and look the Canvas
// layer had). OURS: overlapping round joins of a see-through line add up (the REA lines are opaque); Google's map kit
// draws without that.
// Images: one RGBA8 2048 x 2048 sheet (premultiplied, as Android bitmaps are), shelf-packed, a 4 x 4 white block at (0, 0)
// for lines. Changed images are copied into the sheet from the frame's command buffer before the render pass. When the
// sheet is full every live image is packed again from its kept CPU copy. Positions come in map-surface pixels (core.cpp
// projects them with the frame's camera), turned into clip space here and pre-rotated like the labels.
// Threading: render thread only. Buffers are per frame slot (2), reused once that slot's fence has signalled.
// Logging: "vk marks ..." lines in the core log (auto-uploaded). Status: CI-emulator build only; phone UNVERIFIED.
#include <volk.h>
#include "globe.hpp"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace iosmaps::core {

// One frame of marks, in map-surface pixels (y down), already sorted by z (lines, then pins).
struct MarkFrame {
    // depth: one Vulkan depth per xy pair for a route raised onto the raised roads (globe::projectLineDegrees with heights,
    // owner 2026-12-21 item 22); empty = the ground-ray depth of the depth pass (eye.w), as before.
    // slope: depth change per pixel down the screen at each pair (globe::groundDepthSlope), so a wide stroke lies flat on the ground.
    struct Line { std::vector<float> xy, depth, slope; float halfWidth = 0; std::uint32_t argb = 0, hidden = 0;
                  std::vector<std::uint32_t> colours;   // ARGB per xy pair, or empty for argb all along (slow traffic, route_drape.hpp)
                  bool fading = false; };   // see-through as a whole: every pixel once, without the soft edge
    struct Pin {
        float x = 0, y = 0;
        int image = 0;
        float anchorU = 0.5f, anchorV = 1.f, alpha = 1.f, rotationDeg = 0;
        int hiddenImage = 0;
        float hiddenAlpha = 1, squash = 1;
        float scale = 1;    // size around the anchor
        float depth = -1;   // Vulkan depth of an anchor raised onto the raised ground; < 0 = ground-ray depth
        float depthSlope = 0;   // image lying on the ground: depth change per pixel down the screen; 0 = upright
    };
    // Ready triangles in map-surface pixels, drawn under the lines and pins without a depth test (the location dot, puck.hpp).
    // rgba premultiplied, R in the low byte; edge / half: as marks.vert, half 0 = no soft edge.
    struct Corner { float x, y; std::uint32_t rgba; float edge, half; };
    std::vector<Corner> triangles;
    // Pieces of a picture along a line, over the lines and under the pins, without a depth test (the arrows of a trip): triangles, u and v 0..1 in the picture.
    struct StripCorner { float x, y, u, v; std::uint32_t argb; };
    struct Strip { int image = 0; std::vector<StripCorner> corners; };
    std::vector<Strip> strips;
    globe::GroundDepth ground{}; // Shared by visible and covered draws for this camera only.
    bool depth = false;
    float width = 0, height = 0;
    std::vector<Line> lines;
    std::vector<Pin> pins;
};

class VkMarks {
public:
    VkMarks(VkDevice device, VkPhysicalDevice physical);
    ~VkMarks();
    VkMarks(const VkMarks&) = delete;
    VkMarks& operator=(const VkMarks&) = delete;
    bool init(VkRenderPass renderPass, const std::uint32_t* vs, std::size_t vsBytes, const std::uint32_t* fs, std::size_t fsBytes,
              std::string& error);
    // Image `id` (premultiplied RGBA8, tightly packed) for pins; replaces an older image with the same id.
    void setImage(int id, int width, int height, std::vector<std::uint8_t> rgba);
    void releaseImage(int id);
    // Before the render pass, with the frame's command buffer: sheet copies, then this slot's vertices.
    bool prepare(VkCommandBuffer cmd, std::uint32_t slot, const MarkFrame& frame, std::string& error);
    // Inside the render pass, after the labels. rotation = the surface pre-rotation (vk_renderer rotationFor).
    std::size_t draw(VkCommandBuffer cmd, std::uint32_t slot, const float rotation[4], VkExtent2D extent);

private:
    struct Image { int w = 0, h = 0, x = -1, y = -1; std::vector<std::uint8_t> rgba; bool placed = false; };
    struct Vertex { float x, y, u, v; std::uint32_t rgba; float edge, half, depth; };   // depth < 0 = ground-ray depth
    struct Draw { VkPipeline pipe; std::uint32_t first, count, tint; };
    struct Slot {
                  std::vector<Draw> draws;
                  globe::GroundDepth ground{};
                  VkBuffer vb = VK_NULL_HANDLE; VkDeviceMemory vm = VK_NULL_HANDLE; VkDeviceSize vbBytes = 0; void* vmap = nullptr;
                  VkBuffer stage = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE; VkDeviceSize stageBytes = 0; void* smap = nullptr;
                  std::uint32_t vertices = 0; float screenW = 0, screenH = 0; };
    std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const;
    bool hostBuffer(VkDeviceSize bytes, VkBufferUsageFlags usage, VkBuffer& buffer, VkDeviceMemory& memory, void*& mapped,
                    std::string& error);
    void freeHost(VkBuffer& buffer, VkDeviceMemory& memory, void*& mapped);
    bool place(Image& img);      // shelf packing; false = sheet full
    void repackAll();            // every live image placed again from the top
    void addLine(std::vector<Vertex>& out, const MarkFrame::Line& line, const MarkFrame& frame) const;
    void addPin(std::vector<Vertex>& out, const MarkFrame::Pin& pin) const;

    static constexpr int kSheet = 2048, kWhite = 4, kPad = 1;
    VkDevice device_; VkPhysicalDevice physical_;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipe_ = VK_NULL_HANDLE;
    VkPipeline visible_ = VK_NULL_HANDLE, covered_ = VK_NULL_HANDLE;
    VkPipeline once_ = VK_NULL_HANDLE, visibleOnce_ = VK_NULL_HANDLE;   // fading lines: pipe_ and visible_, each pixel once
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkImage sheet_ = VK_NULL_HANDLE; VkDeviceMemory sheetMemory_ = VK_NULL_HANDLE; VkImageView sheetView_ = VK_NULL_HANDLE;
    bool sheetReady_ = false;          // contents valid (false at start and after a repack: cleared before the copies)
    bool sheetUsed_ = false;           // has been sampled by an earlier frame (later writes wait for those reads)
    std::map<int, Image> images_;
    std::vector<int> dirty_;           // image ids whose pixels must be copied this frame
    bool whiteDirty_ = true;
    int shelfX_ = kWhite + kPad, shelfY_ = 0, shelfH_ = kWhite + kPad;
    Slot slots_[2];
    std::uint64_t logged_ = 0;
};

}  // namespace iosmaps::core
