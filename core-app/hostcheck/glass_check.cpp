// glass_check — draws the frosted glass pass (app/src/main/cpp/glass_gpu.cpp) over a real map picture with whatever Vulkan this machine has
// (llvmpipe is enough) and saves the result, so the blur can be looked at without a phone.
// Checks: no pixel outside the pieces changes, the inside gets smoother, a rotated screen gives the same picture turned, no pieces = no change.
// Usage: glass_check <picture.rgba> <width> <height> <out.rgba>   (raw RGBA; make and view them with ffmpeg -f rawvideo -pix_fmt rgba -s WxH)
#include "glass_gpu.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
using namespace iosmaps::core;
namespace {
const std::uint32_t kVertex[] =
#include "glass.vert.inc"
;
const std::uint32_t kFragment[] =
#include "glass.frag.inc"
;
void ok(VkResult r) { if (r != VK_SUCCESS) throw std::runtime_error("Vulkan result " + std::to_string(r)); }
using Pixels = std::vector<std::uint8_t>;

struct Gpu {
    VkInstance instance{}; VkPhysicalDevice physical{}; VkDevice device{}; VkQueue queue{}; VkCommandPool pool{};
    Gpu() {
        ok(volkInitialize());
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ii.pApplicationInfo = &app;
        const char* layer = "VK_LAYER_KHRONOS_validation"; if (std::getenv("GLASS_VALIDATE")) { ii.enabledLayerCount = 1; ii.ppEnabledLayerNames = &layer; }
        ok(vkCreateInstance(&ii, nullptr, &instance)); volkLoadInstanceOnly(instance);
        std::uint32_t n = 1; const VkResult r = vkEnumeratePhysicalDevices(instance, &n, &physical); if (r != VK_INCOMPLETE) ok(r);
        float one = 1; VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; q.queueCount = 1; q.pQueuePriorities = &one;
        const char* swap = VK_KHR_SWAPCHAIN_EXTENSION_NAME;   // for the present layout only
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &q; di.enabledExtensionCount = 1; di.ppEnabledExtensionNames = &swap;
        ok(vkCreateDevice(physical, &di, nullptr, &device)); volkLoadDevice(device); vkGetDeviceQueue(device, 0, 0, &queue);
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; ok(vkCreateCommandPool(device, &pi, nullptr, &pool));
        VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(physical, &p); std::printf("GPU: %s\n", p.deviceName);
    }
    std::uint32_t memory(std::uint32_t bits, VkMemoryPropertyFlags want) const {
        VkPhysicalDeviceMemoryProperties p; vkGetPhysicalDeviceMemoryProperties(physical, &p);
        for (std::uint32_t i = 0; i < p.memoryTypeCount; ++i) if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & want) == want) return i;
        throw std::runtime_error("no memory type");
    }
};

Pixels run(Gpu& g, const Pixels& in, VkExtent2D size, VkExtent2D logical, const float rotation[4], const std::vector<GlassPiece>& pieces, float blurPx, float saturation) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM; ii.extent = {size.width, size.height, 1}; ii.mipLevels = ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImage image; ok(vkCreateImage(g.device, &ii, nullptr, &image));
    VkMemoryRequirements req; vkGetImageMemoryRequirements(g.device, image, &req);
    VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mi.allocationSize = req.size; mi.memoryTypeIndex = g.memory(req.memoryTypeBits, 0);
    VkDeviceMemory im; ok(vkAllocateMemory(g.device, &mi, nullptr, &im)); ok(vkBindImageMemory(g.device, image, im, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view; ok(vkCreateImageView(g.device, &vi, nullptr, &view));
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = in.size(); bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer; ok(vkCreateBuffer(g.device, &bi, nullptr, &buffer)); vkGetBufferMemoryRequirements(g.device, buffer, &req);
    mi.allocationSize = req.size; mi.memoryTypeIndex = g.memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory bm; ok(vkAllocateMemory(g.device, &mi, nullptr, &bm)); ok(vkBindBufferMemory(g.device, buffer, bm, 0));
    void* map; ok(vkMapMemory(g.device, bm, 0, VK_WHOLE_SIZE, 0, &map)); std::memcpy(map, in.data(), in.size());
    Pixels out(in.size());
    {
        VkGlass glass(g.device, g.physical); std::string error;
        if (!glass.init(ii.format, kVertex, sizeof kVertex, kFragment, sizeof kFragment, error) || !glass.resize({view}, size, error)) throw std::runtime_error(error);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = g.pool; ai.commandBufferCount = 1;
        VkCommandBuffer cmd; ok(vkAllocateCommandBuffers(g.device, &ai, &cmd));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; ok(vkBeginCommandBuffer(cmd, &begin));
        const auto layout = [&](VkImageLayout from, VkImageLayout to) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.oldLayout = from; b.newLayout = to; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = image; b.subresourceRange = vi.subresourceRange;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = ii.extent;
        layout(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(cmd, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        layout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        glass.record(cmd, 0, image, pieces, logical, rotation, blurPx, saturation);
        layout(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        ok(vkEndCommandBuffer(cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd; ok(vkQueueSubmit(g.queue, 1, &si, VK_NULL_HANDLE)); ok(vkQueueWaitIdle(g.queue));
        std::memcpy(out.data(), map, out.size());
        vkFreeCommandBuffers(g.device, g.pool, 1, &cmd);
    }
    vkDestroyBuffer(g.device, buffer, nullptr); vkFreeMemory(g.device, bm, nullptr); vkDestroyImageView(g.device, view, nullptr); vkDestroyImage(g.device, image, nullptr); vkFreeMemory(g.device, im, nullptr);
    return out;
}
double rough(const Pixels& p, int w, const GlassPiece& a) {   // mean step between neighbours in the middle of a piece
    double sum = 0; int n = 0;
    for (int y = int(a.y + a.h * .3f); y < int(a.y + a.h * .7f); ++y) for (int x = int(a.x + a.w * .3f); x < int(a.x + a.w * .7f); ++x, ++n)
        sum += std::abs(int(p[std::size_t(y * w + x) * 4 + 1]) - int(p[std::size_t(y * w + x + 1) * 4 + 1]));
    return n ? sum / n : 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 5) throw std::runtime_error("usage: glass_check picture.rgba width height out.rgba");
        std::ifstream in(argv[1], std::ios::binary); Pixels map{std::istreambuf_iterator<char>(in), {}};
        const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
        if (map.size() != std::size_t(w) * h * 4) throw std::runtime_error("picture size");
        Gpu g; int bad = 0;
        const auto check = [&](bool good, const char* what) { std::printf("%s %s\n", good ? "ok  " : "FAIL", what); bad += !good; };
        const float dp = float(w) / 402, still[4] = {1, 0, 0, 1};
        // The trip screen: sign, three round buttons, arrival tray (NavScreen.kt sizes).
        std::vector<GlassPiece> pieces = {{8 * dp, 62 * dp, 386 * dp, 118 * dp, 38 * dp, 1}, {17 * dp, 744 * dp, 368 * dp, 96 * dp, 40 * dp, 1}};
        for (int i = 0; i < 3; ++i) pieces.push_back({326 * dp, (190 + 70 * float(i)) * dp, 60 * dp, 60 * dp, 30 * dp, 1});
        const VkExtent2D size{std::uint32_t(w), std::uint32_t(h)};
        const Pixels out = run(g, map, size, size, still, pieces, 12 * dp, 1);
        std::ofstream(argv[4], std::ios::binary).write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
        std::size_t outside = 0;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            bool in1 = false; for (const auto& p : pieces) in1 |= x >= p.x - 1 && x <= p.x + p.w + 1 && y >= p.y - 1 && y <= p.y + p.h + 1;
            if (!in1 && std::memcmp(&map[std::size_t(y * w + x) * 4], &out[std::size_t(y * w + x) * 4], 4)) ++outside;
        }
        check(outside == 0, "the map outside the pieces is untouched");
        for (const auto& p : pieces) { const double a = rough(map, w, p), b = rough(out, w, p); std::printf("     %.0fx%.0f: roughness %.2f -> %.2f\n", p.w, p.h, a, b); check(a < .3 || b < a / 3, "smoother inside"); }
        check(run(g, map, size, size, still, {}, 12 * dp, 1) == map, "no pieces, no change");
        // The same window on a screen image turned by 90 degrees must give the same picture turned.
        Pixels turned(map.size());
        const auto turn = [&](const Pixels& a, Pixels& b) { for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) std::memcpy(&b[std::size_t(x * h + (h - 1 - y)) * 4], &a[std::size_t(y * w + x) * 4], 4); };
        turn(map, turned);
        const float quarter[4] = {0, -1, 1, 0};   // window right -> image down, window down -> image left
        const Pixels got = run(g, turned, {size.height, size.width}, size, quarter, pieces, 12 * dp, 1);
        Pixels want(map.size()); turn(out, want);
        int worst = 0; for (std::size_t i = 0; i < got.size(); ++i) worst = std::max(worst, std::abs(int(got[i]) - int(want[i])));
        std::printf("     largest difference when turned: %d of 255\n", worst); check(worst <= 24, "turned screen");
        return bad ? 1 : 0;
    } catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s\n", e.what()); return 1; }
}
