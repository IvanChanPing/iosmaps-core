// vk_renderer.cpp — see vk_renderer.hpp.
#include "vk_renderer.hpp"
#include "fade_pass.hpp"
#include "diag.hpp"
#include "night.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern "C" bool name_layout_due(double* since, bool changed, bool atOnce, double now);   // core-app/navcam/src/name_timer.rs
extern "C" int tree_level(const float* mvp, const float* lo, const float* hi, const float* scale, float widthPx, float heightPx);   // navcam/src/model_view.rs
extern "C" bool model_in_view(const float* mvp, const float* lo, const float* hi);
extern "C" std::uint64_t view_cells(int level, const float* record, const float* lift, float low, float high);   // navcam/src/view_cells.rs
namespace iosmaps::core {
namespace {
const std::uint32_t kVertexShader[] =
#include "map.vert.inc"
;
const std::uint32_t kFragmentShader[] =
#include "map.frag.inc"
;
const std::uint32_t kSolidVertexShader[] =
#include "solid.vert.inc"
;
const std::uint32_t kSolidFragmentShader[] =
#include "solid.frag.inc"
;
const std::uint32_t kGlobeVertexShader[] =
#include "map_globe.vert.inc"
;
const std::uint32_t kShadeVertexShader[] =
#include "shade_map.vert.inc"
;
const std::uint32_t kShadeGlobeVertexShader[] =
#include "shade_map_globe.vert.inc"
;
const std::uint32_t kShadeFragmentShader[] =
#include "shade_map.frag.inc"
;
const std::uint32_t kSolidGlobeVertexShader[] =
#include "solid_globe.vert.inc"
;
const std::uint32_t kGlobeBaseVertexShader[] =
#include "globe_base.vert.inc"
;
const std::uint32_t kGlobeBaseFragmentShader[] =
#include "globe_base.frag.inc"
;
const std::uint32_t kSkyAtmoVertexShader[] =
#include "sky_atmo.vert.inc"
;
const std::uint32_t kSkyAtmoFragmentShader[] =
#include "sky_atmo.frag.inc"
;
const std::uint32_t kSkyStarsVertexShader[] =
#include "sky_stars.vert.inc"
;
const std::uint32_t kSkyStarsFragmentShader[] =
#include "sky_stars.frag.inc"
;
const std::uint32_t kGroundVertexShader[] =
#include "ground.vert.inc"
;
const std::uint32_t kGroundFragmentShader[] =
#include "ground.frag.inc"
;
const std::uint32_t kSatVertexShader[] =
#include "sat.vert.inc"
;
const std::uint32_t kSatFragmentShader[] =
#include "sat.frag.inc"
;
// App pins / route lines (marks_gpu.hpp), drawn after the labels.
const std::uint32_t kGlassVertexShader[] =
#include "glass.vert.inc"
;
const std::uint32_t kGlassFragmentShader[] =
#include "glass.frag.inc"
;
const std::uint32_t kMarksVertexShader[] =
#include "marks.vert.inc"
;
const std::uint32_t kMarksFragmentShader[] =
#include "marks.frag.inc"
;
// Item 5b L2 globe hill shading, Standard day globe (Codex tmp/codex-l2-elev-summary.md, VectorKit 24B156): VKMapView terrain
// mode defaults to 0, so DaVinciTransitionManager's e = 0 and elevated = 0 persist (0x1b68d8834, 0x1b66b161c); f starts at 1
// (0x1b66c8eb8); FC9 = elevated ? mesh+0x93 : 1 = 1 (0x1b7511d6c), so ground normals are used unscaled (w bypassed) and the
// e-transition mix is off. OURS: the default radial lift Z * T * W is not drawn (W = context+0x14 unmeasured; Everest would rise
// ~0.14 % of the Earth radius at globe zoom).
constexpr float kGroundElevationE = 0.f, kGroundElevationF = 1.f;
constexpr bool kGroundPreserveHeight = true;
const std::uint32_t kLandmarkVertexShader[] =
#include "landmark.vert.inc"
;
const std::uint32_t kFlyoverMeshVertexShader[] =
#include "flyover_mesh.vert.inc"
;
const std::uint32_t kFlyoverMeshFragmentShader[] =
#include "flyover_mesh.frag.inc"
;
const std::uint32_t kFlyoverSplatVertexShader[] =
#include "flyover_splat.vert.inc"
;
const std::uint32_t kFlyoverSplatFragmentShader[] =
#include "flyover_splat.frag.inc"
;
const std::uint32_t kLandmarkFragmentShader[] =
#include "landmark.frag.inc"
;
const std::uint32_t kLandmarkInstVertexShader[] =   // instanced trees (terrain-on step 5)
#include "landmark_inst.vert.inc"
;
const std::uint32_t kGroundEcefVertexShader[] =
#include "ground_ecef.vert.inc"
;
// VectorKit 24B156 sky20Grey cube faces (CMakeLists.txt embeds data/sky20grey.rgba), ground ambient light (item 5b).
const unsigned char kSkyGrey[] = {
#include "sky20grey.rgba.inc"
};
// VectorKit 24B156 sky/stars.bin (CMakeLists.txt embeds core-app/.../cpp/data/sky_stars.bin).
const unsigned char kSkyStars[] = {
#include "sky_stars.bin.inc"
};
// Sky push blocks (S2): sky_atmo.* = mvp (turned), radii (outer, horizonDistance, night, colorMidPoint), horizon, mid, light;
// sky_stars.vert = mvp, rotation, params (fadein, point size). One 128-byte range serves both.
struct SkyAtmoPush { float mvp[16], radii[4], horizon[4], mid[4], light[4]; };
struct SkyStarsPush { float mvp[16], rotation[4], params[4]; };
static_assert(sizeof(SkyAtmoPush) == 128 && sizeof(SkyStarsPush) == 96, "sky push blocks within 128 bytes");
// globe_base push block (shaders/globe_base.vert): exactly Vulkan's guaranteed 128-byte push-constant minimum.
struct GlobeBasePush { float unproject[16], eye[4], rotation[4], land[4], cap[4]; };
static_assert(sizeof(GlobeBasePush) == 128, "globe_base push block must fit maxPushConstantsSize minimum");
static_assert(sizeof(globe::TileRecord) == 384, "map_globe.vert std430 TileRecord stride");
// Purpose: share one96-byte orthographic view ABI across flat and solid pipelines, below Vulkan's128-byte floor.
// Invocation: demanded frame only. Contract: view={cosPitch,sinPitch,heightPixelScale,inverseDepthRange}.
// Verification: Actions shader compile, fixed vertex formats and actual 2D/3D capture phases.
// Terrain-on in the 3D-button view (2026-12-21): + lift (map_globe.vert: clip offset per unit of street-ground height =
// globe::upClip * heightMetres * G) + extra (x = 1: map_globe writes real perspective depth for globeGroundDepthPipe_;
// y = G for solid_globe.vert). Flat shaders declare only the first six vec4s. 128 bytes = Vulkan's guaranteed floor.
struct Push { float transform[4], rotation[4], color[4], line[4], stripe[4],view[4], lift[4], extra[4]; };
static_assert(sizeof(Push) == 128, "push block layout within guaranteed 128 bytes");

std::string vkError(const char* what, VkResult r) { return std::string(what) + " failed (VkResult " + std::to_string(r) + ")"; }

template <class T, class F> VkResult list(std::vector<T>& out, F query) {
    std::uint32_t n = 0;
    VkResult r = query(&n, nullptr);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
    out.resize(n);
    r = query(&n, out.data());
    out.resize(n);
    return r == VK_INCOMPLETE ? VK_SUCCESS : r;
}
bool swapsAxes(VkSurfaceTransformFlagBitsKHR t) {
    return t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR || t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ||
           t == VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR || t == VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR;
}
// Clip-space pre-rotation, same maths as the old app's orient_flat_push (mirror first, then 90 -> (y,-x), 180 -> (-x,-y),
// 270 -> (-y,x)). Returned as the 2x2 matrix (r0, r1, r2, r3): x' = r0 x + r1 y, y' = r2 x + r3 y.
bool rotationFor(VkSurfaceTransformFlagBitsKHR t, float r[4]) {
    float m = 1;
    switch (t) {
        case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR: case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR:
        case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_180_BIT_KHR: case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR:
            m = -1; break;
        default: break;
    }
    switch (t) {
        case VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR: case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR:
            r[0] = m; r[1] = 0; r[2] = 0; r[3] = 1; return true;
        case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR:
            r[0] = 0; r[1] = 1; r[2] = -m; r[3] = 0; return true;
        case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_180_BIT_KHR:
            r[0] = -m; r[1] = 0; r[2] = 0; r[3] = -1; return true;
        case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: case VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR:
            r[0] = 0; r[1] = -1; r[2] = m; r[3] = 0; return true;
        default: return false;
    }
}
void colorOf(std::uint32_t argb, float out[4]) {
    out[0] = ((argb >> 16) & 255) / 255.f; out[1] = ((argb >> 8) & 255) / 255.f;
    out[2] = (argb & 255) / 255.f; out[3] = ((argb >> 24) & 255) / 255.f;
}
}  // namespace

struct VkRenderer::Live { GpuTile* tile;const DrawItem* item;VkRect2D scissor;const std::vector<DrawBatch>* batches;const DrawCullingGrid* visibility;float step,part;
    std::shared_ptr<const PreparedBatches> prepared;int styleKey,fadeStyleKey;double styleAt;bool held; };   // step, part: scene.hpp lookAt
VkRenderer::VkRenderer(ANativeWindow*window,FadeTotals& fades):window_(window),fades_(fades){}

// Purpose: retire the render session. Invocation: render-owner destruction.
// Contract: wait idle, then tiles, pipelines and passes before the device.
// Verification: host lifecycle review; Android recovery uses this owner.
VkRenderer::~VkRenderer() {
    if (device_) {
        vkDeviceWaitIdle(device_);
        labels_.reset(); // atlas/buffers die only after this renderer's submitted frames finish
        ground_.reset(); // before globeSetLayout_ (its pipeline layout references it) and the device
        landmarks_.reset();
        satellite_.reset();   // before globeSetLayout_ (its pipeline layout references it)
        marks_.reset();
        glass_.reset();
        flyover_.reset();
        destroySwapchain();
        for (auto& [id, t] : tiles_) retire(t.buffer, t.memory, 0);
        tiles_.clear();
        destroyRetired(true);   // after vkDeviceWaitIdle: nothing is in flight
        for (VkPipeline p : {stencilPipe_, coverPipe_, linePipe_, groundDepthPipe_, lineMaskPipe_,solidPipe_,solidGlobePipe_,solidGlobeDepthPipe_,fadeSurfacePipe_,fadeGroundPipe_,groundDepthOnlyPipe_,globeFadeSurfacePipe_,
                             globeStencilPipe_, globeCoverPipe_, globeLinePipe_, globeLineMaskPipe_, globeGroundDepthPipe_, globeGroundDepthOnlyPipe_, globeBasePipe_,
                             skyAtmoPipe_, skyStarsPipe_}) if (p) vkDestroyPipeline(device_, p, nullptr);
        for (const auto& [plain, shaded] : shadePipes_) if (shaded) vkDestroyPipeline(device_, shaded, nullptr);
        if (shadeLayout_) vkDestroyPipelineLayout(device_, shadeLayout_, nullptr);
        if (shadeSetLayout_) vkDestroyDescriptorSetLayout(device_, shadeSetLayout_, nullptr);
        if (skyLayout_) vkDestroyPipelineLayout(device_, skyLayout_, nullptr);
        if (skyBuffer_) vkDestroyBuffer(device_, skyBuffer_, nullptr);
        if (skyMemory_) vkFreeMemory(device_, skyMemory_, nullptr);
        if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
        if (globeBaseLayout_) vkDestroyPipelineLayout(device_, globeBaseLayout_, nullptr);
        if (globeLayout_) vkDestroyPipelineLayout(device_, globeLayout_, nullptr);
        if (globeSetLayout_) vkDestroyDescriptorSetLayout(device_, globeSetLayout_, nullptr);
        if (globePool_) vkDestroyDescriptorPool(device_, globePool_, nullptr);   // frees the sets
        if (globeGridBuffer_) vkDestroyBuffer(device_, globeGridBuffer_, nullptr);
        if (globeGridMemory_) vkFreeMemory(device_, globeGridMemory_, nullptr);
        for (auto& g : globeFrames_) {
            if (g.buffer) vkDestroyBuffer(device_, g.buffer, nullptr);
            if (g.memory) vkFreeMemory(device_, g.memory, nullptr);   // unmapped implicitly
        }
        if (renderPass_) vkDestroyRenderPass(device_, renderPass_, nullptr);
        if (glassMapPass_) vkDestroyRenderPass(device_, glassMapPass_, nullptr);
        for (auto& f : frames_) {
            if (f.fence) vkDestroyFence(device_, f.fence, nullptr);
            if (f.acquired) vkDestroySemaphore(device_, f.acquired, nullptr);
            if (f.pool) vkDestroyCommandPool(device_, f.pool, nullptr);
        }
        if (timestamps_) vkDestroyQueryPool(device_, timestamps_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

std::uint32_t VkRenderer::memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical_, &props);
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

bool VkRenderer::init(std::string& error) {
    static bool loaded = false;
    if (!loaded) {
        const VkResult r = volkInitialize();
        if (r != VK_SUCCESS) { error = vkError("volkInitialize", r); return false; }
        loaded = true;
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "iOS Maps Core"; app.apiVersion = VK_API_VERSION_1_1;
    const char* instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ii.pApplicationInfo = &app; ii.enabledExtensionCount = 2; ii.ppEnabledExtensionNames = instanceExtensions;
    VkResult r = vkCreateInstance(&ii, nullptr, &instance_);
    if (r != VK_SUCCESS) { error = vkError("vkCreateInstance", r); return false; }
    volkLoadInstanceOnly(instance_);
    VkAndroidSurfaceCreateInfoKHR si{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    si.window = window_;
    r = vkCreateAndroidSurfaceKHR(instance_, &si, nullptr, &surface_);
    if (r != VK_SUCCESS) { error = vkError("vkCreateAndroidSurfaceKHR", r); return false; }

    // Device: graphics + present queue and the swapchain extension. Hardware GPUs first; a CPU device (the CI emulator's
    // software Vulkan) only when nothing else exists.
    std::vector<VkPhysicalDevice> devices;
    r = list(devices, [&](std::uint32_t* n, VkPhysicalDevice* p) { return vkEnumeratePhysicalDevices(instance_, n, p); });
    if (r != VK_SUCCESS) { error = vkError("vkEnumeratePhysicalDevices", r); return false; }
    VkPhysicalDeviceProperties chosen{};
    for (int pass = 0; pass < 2 && !physical_; ++pass) {
        for (VkPhysicalDevice d : devices) {
            VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p);
            if ((p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) != (pass == 1) || p.apiVersion < VK_API_VERSION_1_1) continue;
            std::vector<VkExtensionProperties> ext;
            if (list(ext, [&](std::uint32_t* n, VkExtensionProperties* e) { return vkEnumerateDeviceExtensionProperties(d, nullptr, n, e); }) != VK_SUCCESS) continue;
            if (std::none_of(ext.begin(), ext.end(), [](const auto& e) { return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0; })) continue;
            std::uint32_t families = 0; vkGetPhysicalDeviceQueueFamilyProperties(d, &families, nullptr);
            std::vector<VkQueueFamilyProperties> props(families); vkGetPhysicalDeviceQueueFamilyProperties(d, &families, props.data());
            for (std::uint32_t i = 0; i < families; ++i) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
                if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && props[i].queueCount && present) {
                    physical_ = d; queueFamily_ = i; chosen = p; break;
                }
            }
            if (physical_) break;
        }
    }
    if (!physical_) { error = "no Vulkan 1.1 device with graphics + present"; return false; }
    for (VkFormat f : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT}) {
        VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(physical_, f, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) { stencilFormat_ = f; break; }
    }
    if (stencilFormat_ == VK_FORMAT_UNDEFINED) { error = "no stencil attachment format"; return false; }
    const float priority = 1.f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = queueFamily_; qi.queueCount = 1; qi.pQueuePriorities = &priority;
    std::vector<const char*> deviceExtensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    {
        std::vector<VkExtensionProperties> ext;
        displayTiming_ = list(ext, [&](std::uint32_t* n, VkExtensionProperties* e) { return vkEnumerateDeviceExtensionProperties(physical_, nullptr, n, e); }) == VK_SUCCESS &&
            std::any_of(ext.begin(), ext.end(), [](const auto& e) { return std::strcmp(e.extensionName, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME) == 0; });
        if (displayTiming_) deviceExtensions.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    }
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.enabledExtensionCount = static_cast<std::uint32_t>(deviceExtensions.size()); di.ppEnabledExtensionNames = deviceExtensions.data();
    // Stars (S2) are points of contentScale pixels (iOS GlobeStars pointsize); Vulkan allows sizes other than 1.0 only with
    // the largePoints feature, so it is enabled when the device has it (else the stars draw 1 pixel wide).
    VkPhysicalDeviceFeatures supported{}, enabled{};
    vkGetPhysicalDeviceFeatures(physical_, &supported);
    enabled.largePoints = supported.largePoints;
    largePoints_ = supported.largePoints == VK_TRUE;
    // Item 13: Apple landmark textures are ASTC 8x8 files; sampled only when the device supports it (else untextured colour).
    {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(physical_, VK_FORMAT_ASTC_8x8_UNORM_BLOCK, &fp);
        astc_ = supported.textureCompressionASTC_LDR == VK_TRUE && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
        enabled.textureCompressionASTC_LDR = astc_ ? VK_TRUE : VK_FALSE;
    }
    di.pEnabledFeatures = &enabled;
    r = vkCreateDevice(physical_, &di, nullptr, &device_);
    if (r != VK_SUCCESS) { error = vkError("vkCreateDevice", r); return false; }
    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    {   // GPU frame timing: only when the queue family has timestamp bits and the device reports a tick period.
        std::uint32_t families = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families); vkGetPhysicalDeviceQueueFamilyProperties(physical_, &families, props.data());
        const std::uint32_t bits = queueFamily_ < families ? props[queueFamily_].timestampValidBits : 0;
        if (bits && chosen.limits.timestampPeriod > 0) {
            VkQueryPoolCreateInfo qp{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qp.queryType = VK_QUERY_TYPE_TIMESTAMP; qp.queryCount = 4;   // begin/end for each of the two frame slots
            if (vkCreateQueryPool(device_, &qp, nullptr, &timestamps_) == VK_SUCCESS) {
                timestampMsPerTick_ = chosen.limits.timestampPeriod / 1e6;
                timestampMask_ = bits >= 64 ? ~0ull : ((1ull << bits) - 1);
            } else timestamps_ = VK_NULL_HANDLE;
        }
        diag::log("vk gpu timing %s bits=%u periodNs=%.3f", timestamps_ ? "on" : "off", bits, chosen.limits.timestampPeriod);
    }
    for (auto& f : frames_) {
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = queueFamily_;
        if ((r = vkCreateCommandPool(device_, &pi, nullptr, &f.pool)) != VK_SUCCESS) { error = vkError("vkCreateCommandPool", r); return false; }
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
        if ((r = vkAllocateCommandBuffers(device_, &ai, &f.cmd)) != VK_SUCCESS) { error = vkError("vkAllocateCommandBuffers", r); return false; }
        VkSemaphoreCreateInfo s{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if ((r = vkCreateSemaphore(device_, &s, nullptr, &f.acquired)) != VK_SUCCESS) { error = vkError("vkCreateSemaphore", r); return false; }
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if ((r = vkCreateFence(device_, &fi, nullptr, &f.fence)) != VK_SUCCESS) { error = vkError("vkCreateFence", r); return false; }
    }
    if (!createSwapchain(error) || !createPipelines(error) || !createGlobeResources(error)) return false;
    labels_=std::make_unique<VkLabels>(physical_,device_,renderPass_);
    if(!labels_->init(error))return false;
    landmarks_ = std::make_unique<VkLandmarks>(device_, physical_, queue_, queueFamily_, astc_);
    if (!landmarks_->init(renderPass_, kLandmarkVertexShader, sizeof kLandmarkVertexShader, kLandmarkFragmentShader,
                          sizeof kLandmarkFragmentShader, kLandmarkInstVertexShader, sizeof kLandmarkInstVertexShader, error)) return false;
    satellite_ = std::make_unique<VkSatellite>(device_, physical_, queue_, queueFamily_);
    if (!satellite_->init(renderPass_, globeSetLayout_, kSatVertexShader, sizeof kSatVertexShader, kSatFragmentShader,
                          sizeof kSatFragmentShader, error)) return false;
    marks_ = std::make_unique<VkMarks>(device_, physical_);
    if (!marks_->init(renderPass_, kMarksVertexShader, sizeof kMarksVertexShader, kMarksFragmentShader, sizeof kMarksFragmentShader,
                      error)) return false;
    flyover_ = std::make_unique<VkFlyover>(device_, physical_, queue_, queueFamily_);
    if (!flyover_->init(renderPass_, kFlyoverMeshVertexShader, sizeof kFlyoverMeshVertexShader, kFlyoverMeshFragmentShader,
                        sizeof kFlyoverMeshFragmentShader, kFlyoverSplatVertexShader, sizeof kFlyoverSplatVertexShader,
                        kFlyoverSplatFragmentShader, sizeof kFlyoverSplatFragmentShader, error)) return false;
    ground_ = std::make_unique<VkGround>(device_, physical_, queue_, queueFamily_);
    if (!ground_->init(renderPass_, globeSetLayout_, kGroundVertexShader, sizeof kGroundVertexShader, kGroundFragmentShader,
                       sizeof kGroundFragmentShader, kGroundEcefVertexShader, sizeof kGroundEcefVertexShader,
                       kSkyGrey, sizeof kSkyGrey, error)) return false;
    description_ = std::string(chosen.deviceName) + " type=" + std::to_string(chosen.deviceType) + " api=" +
        std::to_string(VK_API_VERSION_MAJOR(chosen.apiVersion)) + "." + std::to_string(VK_API_VERSION_MINOR(chosen.apiVersion)) +
        " stencil=" + std::to_string(stencilFormat_);
    diag::log("vk device %s", description_.c_str());
    return true;
}

bool VkRenderer::createSwapchain(std::string& error) {
    VkSurfaceCapabilitiesKHR caps;
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps);
    if (r != VK_SUCCESS) { error = vkError("surface capabilities", r); return false; }
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = std::clamp<std::uint32_t>(ANativeWindow_getWidth(window_), caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp<std::uint32_t>(ANativeWindow_getHeight(window_), caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!extent.width || !extent.height) { error = "zero surface extent"; return false; }
    transform_ = caps.currentTransform;
    float rot[4];
    if (!rotationFor(transform_, rot) || !(caps.supportedTransforms & transform_)) { error = "unsupported surface transform " + std::to_string(transform_); return false; }
    logical_ = extent;   // capabilities report the window (logical) size; the images use natural orientation
    if (swapsAxes(transform_)) std::swap(extent.width, extent.height);
    extent_ = extent;
    if (colorFormat_ == VK_FORMAT_UNDEFINED) {
        std::vector<VkSurfaceFormatKHR> formats;
        r = list(formats, [&](std::uint32_t* n, VkSurfaceFormatKHR* f) { return vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, n, f); });
        if (r != VK_SUCCESS) { error = vkError("surface formats", r); return false; }
        for (const auto& f : formats) {
            if (f.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
            if (f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) { colorFormat_ = f.format; colorSpace_ = f.colorSpace; break; }
        }
        if (colorFormat_ == VK_FORMAT_UNDEFINED) { error = "no UNORM surface format"; return false; }
    }
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (auto a : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                   VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
        if (caps.supportedCompositeAlpha & a) { alpha = a; break; }
    // Not one more: Android's own number already has the spare ones (libvulkan swapchain.cpp: what the screen holds + 2), and each further one can wait
    // in the queue and show the finger one refresh later.
    std::uint32_t count = caps.minImageCount;
    if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_; ci.minImageCount = count; ci.imageFormat = colorFormat_; ci.imageColorSpace = colorSpace_;
    ci.imageExtent = extent_; ci.imageArrayLayers = 1; ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);   // copied for the frosted glass
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.preTransform = transform_; ci.compositeAlpha = alpha;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR; ci.clipped = VK_TRUE;
    if ((r = vkCreateSwapchainKHR(device_, &ci, nullptr, &swapchain_)) != VK_SUCCESS) { error = vkError("vkCreateSwapchainKHR", r); return false; }
    r = list(images_, [&](std::uint32_t* n, VkImage* i) { return vkGetSwapchainImagesKHR(device_, swapchain_, n, i); });
    if (r != VK_SUCCESS || images_.empty()) { error = vkError("swapchain images", r); return false; }
    diag::log("swapchain images=%zu least=%u display timing=%d", images_.size(), caps.minImageCount, displayTiming_ ? 1 : 0);

    // Stencil attachment (one per extent; frames are serialised by the render pass dependency below).
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = stencilFormat_; ii.extent = {extent_.width, extent_.height, 1};
    ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    // Memory list item 7 (2026-12-14): the stencil lives only inside the one map render pass (loadOp CLEAR, storeOp
    // DONT_CARE, the only vkCmdBeginRenderPass), so it is a TRANSIENT attachment and, where the GPU offers
    // LAZILY_ALLOCATED memory (tile-based GPUs), it needs no physical backing (Vulkan render_passes sample; Android
    // Vulkan design notes). Falls back to plain device-local memory. The choice is logged once per swapchain.
    ii.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if ((r = vkCreateImage(device_, &ii, nullptr, &stencilImage_)) != VK_SUCCESS) { error = vkError("stencil image", r); return false; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(device_, stencilImage_, &req);
    std::uint32_t type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
    const bool lazy = type != UINT32_MAX;
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
    diag::log("stencil memory lazy=%d type=%u bytes=%llu extent=%ux%u", lazy ? 1 : 0, type,
              static_cast<unsigned long long>(req.size), extent_.width, extent_.height);
    VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mi.allocationSize = req.size; mi.memoryTypeIndex = type;
    if (type == UINT32_MAX) { error = "no memory type for the stencil image"; return false; }
    if ((r = vkAllocateMemory(device_, &mi, nullptr, &stencilMemory_)) != VK_SUCCESS) { error = vkError("stencil memory", r); return false; }
    if ((r = vkBindImageMemory(device_, stencilImage_, stencilMemory_, 0)) != VK_SUCCESS) { error = vkError("bind stencil memory", r); return false; }
    VkImageViewCreateInfo sv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    sv.image = stencilImage_; sv.viewType = VK_IMAGE_VIEW_TYPE_2D; sv.format = stencilFormat_;
    sv.subresourceRange = {static_cast<VkImageAspectFlags>(stencilFormat_ == VK_FORMAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT
                                                               : (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)), 0, 1, 0, 1};
    if ((r = vkCreateImageView(device_, &sv, nullptr, &stencilView_)) != VK_SUCCESS) { error = vkError("stencil view", r); return false; }

    if (!renderPass_) {
        // Purpose: one map pass: swapchain colour cleared once, shared depth/stencil. Invocation: initial surface.
        // Verification: existing surface-recovery tests and Actions tour.
        if(!makeMapPass(device_,colorFormat_,stencilFormat_,renderPass_,error))return false;
        // The same pass for frames with frosted glass (glass_gpu.hpp): it leaves the picture ready to be copied instead of presented.
        if(!makeMapPass(device_,colorFormat_,stencilFormat_,glassMapPass_,error,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL))return false;
    }
    views_.resize(images_.size()); framebuffers_.resize(images_.size()); rendered_.resize(images_.size());
    for (std::size_t i = 0; i < images_.size(); ++i) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = images_[i]; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = colorFormat_;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if ((r = vkCreateImageView(device_, &vi, nullptr, &views_[i])) != VK_SUCCESS) { error = vkError("image view", r); return false; }
        VkImageView attachments[2] = {views_[i], stencilView_};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = renderPass_; fi.attachmentCount = 2; fi.pAttachments = attachments;
        fi.width = extent_.width; fi.height = extent_.height; fi.layers = 1;
        if ((r = vkCreateFramebuffer(device_, &fi, nullptr, &framebuffers_[i])) != VK_SUCCESS) { error = vkError("framebuffer", r); return false; }
        VkSemaphoreCreateInfo s{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if ((r = vkCreateSemaphore(device_, &s, nullptr, &rendered_[i])) != VK_SUCCESS) { error = vkError("present semaphore", r); return false; }
    }
    prepareGlass((caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0);
    diag::log("vk swapchain %ux%u logical %ux%u transform=%d images=%zu format=%d", extent_.width, extent_.height,
              logical_.width, logical_.height, static_cast<int>(transform_), images_.size(), static_cast<int>(colorFormat_));
    return true;
}

// Frosted glass is an extra: if this GPU cannot do it, the map runs on without it and the log says why, once.
void VkRenderer::prepareGlass(bool canCopy) {
    if (glassFailed_) return;
    std::string why = canCopy ? "" : "the screen image cannot be copied";
    if (why.empty() && !glass_) {
        glass_ = std::make_unique<VkGlass>(device_, physical_);
        glass_->init(colorFormat_, kGlassVertexShader, sizeof kGlassVertexShader, kGlassFragmentShader, sizeof kGlassFragmentShader, why);
    }
    if (why.empty()) glass_->resize(views_, extent_, why);
    if (why.empty()) return;
    glassFailed_ = true; glass_.reset();
    diag::log("glass off: %s (buttons and cards are only tinted)", why.c_str());
}

// Purpose: release only surface-size resources while retaining source geometry. Invocation: idle detach/resize.
// Contract: framebuffers die before the stencil view they reference; pipelines survive a new extent.
// Verification: existing surface-recovery route.
void VkRenderer::destroySwapchain() {
    if (glass_) glass_->release();
    for (auto s : rendered_) if (s) vkDestroySemaphore(device_, s, nullptr);
    for (auto f : framebuffers_) if (f) vkDestroyFramebuffer(device_, f, nullptr);
    for (auto v : views_) if (v) vkDestroyImageView(device_, v, nullptr);
    rendered_.clear(); framebuffers_.clear(); views_.clear(); images_.clear();
    if (stencilView_) vkDestroyImageView(device_, stencilView_, nullptr);
    if (stencilImage_) vkDestroyImage(device_, stencilImage_, nullptr);
    if (stencilMemory_) vkFreeMemory(device_, stencilMemory_, nullptr);
    stencilView_ = VK_NULL_HANDLE; stencilImage_ = VK_NULL_HANDLE; stencilMemory_ = VK_NULL_HANDLE;
    if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

bool VkRenderer::recreateSwapchain(std::string& error) {
    if (const VkResult idle = vkDeviceWaitIdle(device_); idle != VK_SUCCESS) { error = vkError("vkDeviceWaitIdle", idle); return false; }
    destroySwapchain();
    return createSwapchain(error);
}

bool VkRenderer::detachSurface(std::string& error) {
    if (const auto idle=vkDeviceWaitIdle(device_);idle!=VK_SUCCESS){error=vkError("detach surface idle",idle);return false;}
    destroySwapchain();
    if(surface_)vkDestroySurfaceKHR(instance_,surface_,nullptr);
    surface_=VK_NULL_HANDLE;window_=nullptr;
    diag::log("vk surface detached retained tiles=%zu",tiles_.size());
    return true;
}
bool VkRenderer::attachSurface(ANativeWindow* window,std::string& error) {
    if(surface_&&!detachSurface(error))return false;
    window_=window;
    VkAndroidSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};info.window=window;
    auto result=vkCreateAndroidSurfaceKHR(instance_,&info,nullptr,&surface_);
    if(result!=VK_SUCCESS){error=vkError("attach surface",result);return false;}
    VkBool32 present=VK_FALSE;result=vkGetPhysicalDeviceSurfaceSupportKHR(physical_,queueFamily_,surface_,&present);
    if(result!=VK_SUCCESS||!present){error="retained queue cannot present to new surface";return false;}
    std::vector<VkSurfaceFormatKHR> formats;
    result=list(formats,[&](std::uint32_t* n,VkSurfaceFormatKHR* f){return vkGetPhysicalDeviceSurfaceFormatsKHR(physical_,surface_,n,f);});
    if(result!=VK_SUCCESS||std::none_of(formats.begin(),formats.end(),[&](const auto& f){return f.format==colorFormat_&&f.colorSpace==colorSpace_;})){
        error="retained format unavailable on new surface";return false;}
    if(!createSwapchain(error))return false;
    newTileSincePresent_=!tiles_.empty();retainedPresentation_=!tiles_.empty();lastPresentLog_={};
    diag::log("vk surface attached retained tiles=%zu",tiles_.size());return true;
}

// Purpose: create the map pipelines (stencil, cover, line, line mask, solid) from the shared shaders.
// Invocation: init. Contract: shared Push ABI, one colour attachment; failures stay render-owned.
// Verification: Actions shader compilation and tour.
// onlyShade: just the shaded copies of the area pipelines (shadePipes_), the first time the hiking map is on.
bool VkRenderer::createPipelines(std::string& error, bool onlyShade) {
    // Shader modules are local: destroyed on every exit path (the destructor does not own them).
    struct Modules {
        VkDevice device; VkShaderModule m[15]{};
        ~Modules() { for (auto x : m) if (x) vkDestroyShaderModule(device, x, nullptr); }
    } modules{device_};
    const std::uint32_t* code[15] = {kVertexShader, kFragmentShader,kSolidVertexShader,kSolidFragmentShader,kGlobeVertexShader,
                                    kGlobeBaseVertexShader, kGlobeBaseFragmentShader, kSkyAtmoVertexShader, kSkyAtmoFragmentShader,
                                    kSkyStarsVertexShader, kSkyStarsFragmentShader, kSolidGlobeVertexShader,
                                    kShadeVertexShader, kShadeGlobeVertexShader, kShadeFragmentShader};
    const std::size_t sizes[15] = {sizeof kVertexShader, sizeof kFragmentShader,sizeof kSolidVertexShader,sizeof kSolidFragmentShader,
                                  sizeof kGlobeVertexShader, sizeof kGlobeBaseVertexShader, sizeof kGlobeBaseFragmentShader,
                                  sizeof kSkyAtmoVertexShader, sizeof kSkyAtmoFragmentShader, sizeof kSkyStarsVertexShader,
                                  sizeof kSkyStarsFragmentShader, sizeof kSolidGlobeVertexShader,
                                  sizeof kShadeVertexShader, sizeof kShadeGlobeVertexShader, sizeof kShadeFragmentShader};
    for (int i = 0; i < 15; ++i) {
        if ((i >= 12) != onlyShade) continue;
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = sizes[i]; mi.pCode = code[i];
        const VkResult r = vkCreateShaderModule(device_, &mi, nullptr, &modules.m[i]);
        if (r != VK_SUCCESS) { error = vkError("vkCreateShaderModule", r); return false; }
    }
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; li.pushConstantRangeCount = 1; li.pPushConstantRanges = &range;
    VkResult r = layout_?VK_SUCCESS:vkCreatePipelineLayout(device_, &li, nullptr, &layout_);
    if (r != VK_SUCCESS) { error = vkError("vkCreatePipelineLayout", r); return false; }
    // Globe layout: the same push block plus set 0 binding 0 = read-only storage buffer of tile records (vertex stage).
    if (!globeSetLayout_) {
        VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 1; si.pBindings = &b;
        r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &globeSetLayout_);
        if (r != VK_SUCCESS) { error = vkError("vkCreateDescriptorSetLayout(globe)", r); return false; }
    }
    if (!globeLayout_) {
        VkPipelineLayoutCreateInfo gi = li; gi.setLayoutCount = 1; gi.pSetLayouts = &globeSetLayout_;
        r = vkCreatePipelineLayout(device_, &gi, nullptr, &globeLayout_);
        if (r != VK_SUCCESS) { error = vkError("vkCreatePipelineLayout(globe)", r); return false; }
    }
    VkPipelineLayout pipeLayout = layout_;   // make() below uses this; switched to globeLayout_ for the globe pipelines

    VkPipelineShaderStageCreateInfo stages[2]{};
    for (int i = 0; i < 2; ++i) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = modules.m[i]; stages[i].pName = "main";
    }
    // MeshVertex (mesh.hpp): 8 bytes = position + direction, each two 16-bit signed normalized integers. R16G16_SNORM must
    // support VERTEX_BUFFER on every Vulkan device (spec "Mandatory Format Support: 16-bit Components").
    // Binding 1 = street-ground height pair (TileMesh::heights, R16G16_SNORM, 4 bytes per vertex); tiles without heights bind
    // their own vertex data there and push view.z = 0, so the lift is exactly zero (map.vert).
    VkVertexInputBindingDescription bindings[2] = {{0, sizeof(MeshVertex), VK_VERTEX_INPUT_RATE_VERTEX},
                                                   {1, 4, VK_VERTEX_INPUT_RATE_VERTEX}};
    VkVertexInputBindingDescription& binding = bindings[0];
    VkVertexInputAttributeDescription attrs[3] = {{0, 0, VK_FORMAT_R16G16_SNORM, 0}, {1, 0, VK_FORMAT_R16G16_SNORM, 4},
                                                  {2, 1, VK_FORMAT_R16G16_SNORM, 0}};
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 2; vin.pVertexBindingDescriptions = bindings;
    vin.vertexAttributeDescriptionCount = 3; vin.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;

    // Purpose: winding areas, stencil cover, opaque lines, and translucent-line union masks.
    // Invocation: init -> createPipelines; draw selects the batch's pipeline. Contract: mask mode 3 replaces with 1 on
    // both faces (no colour); mode 1 consumes coverage once and resets it. LineCover reuses mode 1 with line extrusion.
    // Visual: translucent stroke bends no longer darken from segment overlap. Verification: Vulkan execution in CI.
    auto make = [&](int mode, VkPipeline* out) {
        VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        if(mode==4||mode==7){dss.depthTestEnable=VK_TRUE;dss.depthWriteEnable=VK_TRUE;dss.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;}
        // Mode 6 = mode 2 (opaque line/fill) + depth test LessEqual + write: the raised street ground (terrain-on step 4).
        // iOS draws its opaque style-58/79 ground depth-tested LessEqual with depth writes (0x1b7516668, Codex seam note).
        // Mode 8 = the depth of mode 6 without colour, mode 9 = mode 5 on top of it: a fading street ground shows its upper bridges only, once.
        if(mode==9){dss.depthTestEnable=VK_TRUE;dss.depthWriteEnable=VK_FALSE;dss.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;}
        if(mode==6||mode==8){dss.depthTestEnable=VK_TRUE;dss.depthWriteEnable=VK_TRUE;dss.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;}
        VkStencilOpState s{}; s.compareMask = 0xff; s.writeMask = 0xff; s.reference = 0;
        s.failOp = VK_STENCIL_OP_KEEP; s.depthFailOp = VK_STENCIL_OP_KEEP;
        if (mode == 0) {
            dss.stencilTestEnable = VK_TRUE;
            s.compareOp = VK_COMPARE_OP_ALWAYS;
            dss.front = s; dss.front.passOp = VK_STENCIL_OP_INCREMENT_AND_WRAP;
            dss.back = s; dss.back.passOp = VK_STENCIL_OP_DECREMENT_AND_WRAP;
        } else if (mode == 1) {
            dss.stencilTestEnable = VK_TRUE;
            s.compareOp = VK_COMPARE_OP_NOT_EQUAL; s.passOp = VK_STENCIL_OP_ZERO;
            dss.front = dss.back = s;
        } else if (mode == 3) {
            dss.stencilTestEnable = VK_TRUE;
            s.compareOp = VK_COMPARE_OP_ALWAYS; s.passOp = VK_STENCIL_OP_REPLACE; s.reference = 1;
            dss.front = dss.back = s;
        }
        VkPipelineColorBlendAttachmentState blend{};
        if(mode==5||mode==9)claimFadeSample(dss);
        blend.colorWriteMask = mode == 0 || mode == 3 || mode == 7 || mode == 8 ? 0 :   // 7 = buildings, depth only
             (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT);
        // Apple's style colours carry alpha (state borders #b3009e at 70 %, casing 35 %): standard "over" blending.
        // Without it Vulkan writes the colour unmodified (run 48599350941: opaque magenta border). UNORM swapchain = blend in
        // encoded sRGB values. Shader output is straight RGBA; alpha itself uses ONE, preserving opaque destination alpha.
        if (mode == 1 || mode == 2 || mode == 4 || mode == 5 || mode == 6 || mode == 9) {
            blend.blendEnable = VK_TRUE;
            blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.colorBlendOp = VK_BLEND_OP_ADD;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &blend;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
        pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &dss; pi.pColorBlendState = &cb;
        pi.pDynamicState = &ds; pi.layout = pipeLayout; pi.renderPass = renderPass_; pi.subpass = 0;
        return vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, out);
    };
    if (onlyShade) {
        // Same states, the SHADE shaders, and the picture as set 1 beside the globe's records (the flat shader does not use those).
        if (!shadeSetLayout_) {
            VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // as in VkSatellite, whose sets are bound here
            VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount = 1; si.pBindings = &b;
            r = vkCreateDescriptorSetLayout(device_, &si, nullptr, &shadeSetLayout_);
        }
        if (r == VK_SUCCESS && !shadeLayout_) {
            const VkDescriptorSetLayout sets[2] = {globeSetLayout_, shadeSetLayout_};
            VkPipelineLayoutCreateInfo gi = li; gi.setLayoutCount = 2; gi.pSetLayouts = sets;
            r = vkCreatePipelineLayout(device_, &gi, nullptr, &shadeLayout_);
        }
        pipeLayout = shadeLayout_; stages[1].module = modules.m[14];
        const auto shaded = [&](int mode, VkPipeline plain) { VkPipeline p = VK_NULL_HANDLE; if (r == VK_SUCCESS && !shadePipes_.count(plain) && (r = make(mode, &p)) == VK_SUCCESS) shadePipes_[plain] = p; };
        stages[0].module = modules.m[12];
        shaded(1, coverPipe_); shaded(2, linePipe_); shaded(6, groundDepthPipe_); shaded(5, fadeSurfacePipe_); shaded(9, fadeGroundPipe_);
        stages[0].module = modules.m[13];
        shaded(1, globeCoverPipe_); shaded(2, globeLinePipe_); shaded(5, globeFadeSurfacePipe_); shaded(6, globeGroundDepthPipe_);
        if (r != VK_SUCCESS) error = vkError("shaded ground pipelines", r);
        return r == VK_SUCCESS;
    }
    r = make(0, &stencilPipe_);
    if (r == VK_SUCCESS) r = make(1, &coverPipe_);
    if (r == VK_SUCCESS) r = make(2, &linePipe_);
    if (r == VK_SUCCESS) r = make(6, &groundDepthPipe_);
    if (r == VK_SUCCESS) r = make(3, &lineMaskPipe_);
    if (r == VK_SUCCESS) r = make(5, &fadeSurfacePipe_);
    if (r == VK_SUCCESS) r = make(8, &groundDepthOnlyPipe_);
    if (r == VK_SUCCESS) r = make(9, &fadeGroundPipe_);
    // Globe variants: identical stencil/blend states, map_globe.vert + map.frag, globe layout (storage buffer of records).
    stages[0].module = modules.m[4]; pipeLayout = globeLayout_;
    if (r == VK_SUCCESS) r = make(0, &globeStencilPipe_);
    if (r == VK_SUCCESS) r = make(1, &globeCoverPipe_);
    if (r == VK_SUCCESS) r = make(2, &globeLinePipe_);
    if (r == VK_SUCCESS) r = make(3, &globeLineMaskPipe_);
    if (r == VK_SUCCESS) r = make(5, &globeFadeSurfacePipe_);
    // Terrain-on step 4 in the 3D-button view: raised street ground written to depth (LessEqual + write) with real
    // perspective z (map_globe.vert extra.x), so solid_globe buildings behind decks are hidden.
    if (r == VK_SUCCESS) r = make(6, &globeGroundDepthPipe_);
    if (r == VK_SUCCESS) r = make(8, &globeGroundDepthOnlyPipe_);
    stages[0].module = modules.m[0]; pipeLayout = layout_;
    // Purpose: globe ground (F2, globe_base.vert/.frag): background colour where the view ray hits WGS84, black space
    // elsewhere. Invocation: drawTiles, globe mode, first draw of the pass. Contract: no vertex input, no stencil or depth,
    // opaque colour write, own 128-byte push layout. Verification: Actions shader compile + phone/emulator globe frames.
    if (r == VK_SUCCESS) {
        VkPushConstantRange baseRange{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GlobeBasePush)};
        VkPipelineLayoutCreateInfo bl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; bl.pushConstantRangeCount = 1; bl.pPushConstantRanges = &baseRange;
        r = vkCreatePipelineLayout(device_, &bl, nullptr, &globeBaseLayout_);
    }
    if (r == VK_SUCCESS) {
        VkPipelineShaderStageCreateInfo baseStages[2] = {stages[0], stages[1]};
        baseStages[0].module = modules.m[5]; baseStages[1].module = modules.m[6];
        VkPipelineVertexInputStateCreateInfo noInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineDepthStencilStateCreateInfo noTests{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState opaque{};
        opaque.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo baseBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; baseBlend.attachmentCount = 1; baseBlend.pAttachments = &opaque;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2; pi.pStages = baseStages; pi.pVertexInputState = &noInput; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
        pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &noTests; pi.pColorBlendState = &baseBlend;
        pi.pDynamicState = &ds; pi.layout = globeBaseLayout_; pi.renderPass = renderPass_; pi.subpass = 0;
        r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, &globeBasePipe_);
    }
    // Purpose: the globe sky (S2): atmosphere ring (triangles, opaque, iOS blend state "off") and stars (points, source-
    // alpha "over", iOS blend state on). Invocation: drawTiles, globe frames, before the globe ground, which paints the
    // whole Earth disk over the ring's inner part and the stars behind the Earth. Contract: vec4 vertices (stride 16), no
    // depth or stencil, push-only layout of 128 bytes. Verification: Actions shader compile + globe screenshots.
    if (r == VK_SUCCESS) {
        VkPushConstantRange skyRange{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SkyAtmoPush)};
        VkPipelineLayoutCreateInfo sl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; sl.pushConstantRangeCount = 1; sl.pPushConstantRanges = &skyRange;
        r = vkCreatePipelineLayout(device_, &sl, nullptr, &skyLayout_);
    }
    for (int sky = 0; sky < 2 && r == VK_SUCCESS; ++sky) {
        VkPipelineShaderStageCreateInfo skyStages[2] = {stages[0], stages[1]};
        skyStages[0].module = modules.m[sky ? 9 : 7]; skyStages[1].module = modules.m[sky ? 10 : 8];
        VkVertexInputBindingDescription skyBinding{0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription skyAttr{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
        VkPipelineVertexInputStateCreateInfo skyIn{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        skyIn.vertexBindingDescriptionCount = 1; skyIn.pVertexBindingDescriptions = &skyBinding;
        skyIn.vertexAttributeDescriptionCount = 1; skyIn.pVertexAttributeDescriptions = &skyAttr;
        VkPipelineInputAssemblyStateCreateInfo skyIa{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        skyIa.topology = sky ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineDepthStencilStateCreateInfo noTests{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (sky) {
            blend.blendEnable = VK_TRUE;
            blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.colorBlendOp = VK_BLEND_OP_ADD;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo skyBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; skyBlend.attachmentCount = 1; skyBlend.pAttachments = &blend;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2; pi.pStages = skyStages; pi.pVertexInputState = &skyIn; pi.pInputAssemblyState = &skyIa; pi.pViewportState = &vp;
        pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &noTests; pi.pColorBlendState = &skyBlend;
        pi.pDynamicState = &ds; pi.layout = skyLayout_; pi.renderPass = renderPass_; pi.subpass = 0;
        r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pi, nullptr, sky ? &skyStarsPipe_ : &skyAtmoPipe_);
    }
    // Same attachment/layout ownership; only the immutable solid vertex domain and depth policy differ.
    binding.stride=sizeof(SolidVertex);vin.vertexBindingDescriptionCount=1;   // solid: one 16-byte stream, no height binding
    // SolidVertex: x,y | z,base | nx,ny | r,g,b,a | bottom,pad (mesh.hpp).
    VkVertexInputAttributeDescription solidAttrs[]={{0,0,VK_FORMAT_R16G16_SNORM,0},{1,0,VK_FORMAT_R16G16_SNORM,4},
        {2,0,VK_FORMAT_R8G8_SNORM,8},{3,0,VK_FORMAT_R8G8B8A8_UNORM,10},{4,0,VK_FORMAT_R8G8_SNORM,14}};
    vin.vertexAttributeDescriptionCount=5;vin.pVertexAttributeDescriptions=solidAttrs;
    stages[0].module=modules.m[2];stages[1].module=modules.m[3];
    if(r==VK_SUCCESS)r=make(4,&solidPipe_);
    // Items 11-13: the same depth-tested solid state with solid_globe.vert and the globe record layout.
    stages[0].module=modules.m[11];pipeLayout=globeLayout_;
    // Pipeline 7 writes the depth of see-through buildings first, so that only the nearest wall or roof is blended over the roads.
    if(r==VK_SUCCESS)r=make(4,&solidGlobePipe_);
    if(r==VK_SUCCESS)r=make(7,&solidGlobeDepthPipe_);
    stages[0].module=modules.m[2];pipeLayout=layout_;
    if (r != VK_SUCCESS) { error = vkError("vkCreateGraphicsPipelines", r); return false; }
    return true;
}

// 4x4 inverse of a column-major double matrix (Gauss-Jordan, partial pivot). Used once per frame for the globe horizon.
static bool invert4(const double* m, double* inv) {
    double a[4][8];
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) { a[r][c] = m[c * 4 + r]; a[r][c + 4] = r == c ? 1 : 0; }
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r) if (std::abs(a[r][c]) > std::abs(a[p][c])) p = r;
        if (!(std::abs(a[p][c]) > 1e-300)) return false;
        if (p != c) for (int k = 0; k < 8; ++k) std::swap(a[p][k], a[c][k]);
        const double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r) if (r != c && a[r][c] != 0) { const double f = a[r][c]; for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) inv[c * 4 + r] = a[r][c + 4];
    return true;
}

// OURS: the nearest thing drawn in the raised satellite view, as a part of the distance to the middle of the screen.
constexpr double kReliefNear = 0.05;

// Purpose: the horizon plane in the 16-byte header of the globe record buffer (map_globe.vert "horizon").
// OURS: iOS's own way of hiding the far side is not traced. Contract: exact WGS84 tangent test, a point P is in front of
// the horizon iff (Px*Ex + Py*Ey)/a^2 + Pz*Ez/b^2 >= 1 (the same test as globe::project); pulled back to clip space
// through inverse(viewProj), so dot(plane, clip) = test - 1 on every vertex, linear in clip space. Scaled by half of
// w/(test-1) at the screen-centre ground point so clip.w - dot(plane, clip) stays in [0, w] on the visible cap.
// Failure (singular matrix, camera inside the ellipsoid) leaves zeros: nothing is hidden, z = w.
// Verification: CI shader compile; emulator screenshot of the zoomed-out globe shows no far-side map through the globe.
static void globeHorizon(const globe::View& v, float out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0.f;
    constexpr double a = 6378137.0, e2 = 0.0066943799901413165;
    const double plane[4] = {v.eye[0] / (a * a), v.eye[1] / (a * a), v.eye[2] / (a * a * (1 - e2)), -1.0};
    double inv[16];
    if (!invert4(v.viewProj, inv)) return;
    const double* t = v.target; const double* m = v.viewProj;
    const double h0 = plane[0] * t[0] + plane[1] * t[1] + plane[2] * t[2] + plane[3];
    const double w0 = m[3] * t[0] + m[7] * t[1] + m[11] * t[2] + m[15];
    if (!(h0 > 0) || !(w0 > 0) || !std::isfinite(w0 / h0)) return;
    double s = 0.5 * w0 / h0;
    // Items 11/12: under a tilt the bottom of the screen is nearer (smaller w) and higher above the tangent test, so the
    // centre scale would push it below z = 0 (near clip). Use the smallest ratio of the bottom-edge ground points too.
    for (const float fx : {0.f, 0.5f, 1.f}) {
        double p[3];
        if (!globe::groundRay(v, fx * v.widthPx, v.heightPx, p)) continue;
        const double hp = plane[0] * p[0] + plane[1] * p[1] + plane[2] * p[2] + plane[3];
        const double wp = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        if (hp > 0 && wp > 0 && std::isfinite(wp / hp)) s = std::min(s, 0.5 * wp / hp);
    }
    for (int j = 0; j < 4; ++j) {
        double sum = 0;
        for (int i = 0; i < 4; ++i) sum += plane[i] * inv[j * 4 + i];
        out[j] = static_cast<float>(s * sum);
    }
}

// Purpose: globe_base push data (F2). Contract: unproject = diag(1/a, 1/a, 1/b) * inverse(viewProj) (column-major, so
// row r of the inverse is scaled), eye in the same scaled space, eye.w = tan(Mercator edge) * b/a, i.e. the geodetic
// test |lat| > 85.0511 deg on the unit sphere. Computed in double, stored as float. False if viewProj is singular.
constexpr double kGlobeCapStartDeg = 80.0;
static bool globeBase(const globe::View& v, float unproject[16], float eye[4]) {
    constexpr double pi = 3.14159265358979323846, a = 6378137.0, e2 = 0.0066943799901413165;
    const double ba = std::sqrt(1 - e2), scale[3] = {1 / a, 1 / a, 1 / (a * ba)};
    double inv[16];
    if (!invert4(v.viewProj, inv)) return false;
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) unproject[c * 4 + r] = static_cast<float>(r < 3 ? scale[r] * inv[c * 4 + r] : inv[c * 4 + r]);
    for (int i = 0; i < 3; ++i) eye[i] = static_cast<float>(v.eye[i] * scale[i]);
    // OURS: the cap starts at 80 deg, below where the bent top tile row can end, so no ring of land colour shows between
    // the cap and the tiles (phone build 3, GLOBE_SPEC H5). Tiles draw over the cap wherever they reach.
    eye[3] = static_cast<float>(std::tan(kGlobeCapStartDeg * pi / 180) * ba);
    return true;
}

// Purpose: on-screen pixels per tile unit of a globe tile, to turn road widths and dash lengths in points into tile units.
// OURS: measured with an east and a north step (1/64 tile) at the tile point NEAREST THE SCREEN CENTRE (camera centre
// clamped into the tile, x wrapped), which is on the visible side whenever any of the tile is. Owner 2026-12-17 "Dashes
// look wrong": measuring at the tile centre (66 N/S for a z1 tile, often at or behind the limb, then the flat fallback)
// made the same latitude line switch between thick dashes and specks. maxPx = less foreshortened step (line widths, as
// before); eastPx = east step (dash period along tile x). Tile centre is tried next, then the flat scale (fallback).
// iOS's RibbonStyle width source is not traced yet; iOS dash lengths are points (PID 300), like Cesium's screen-space
// dashes (PolylineDashMaterial.glsl fract(pos.x / dashLength)).
static void globeTileScale(const globe::View& v, const TileKey& key, double centreX, double centreY, float fallback,
                           float& maxPx, float& eastPx) {
    constexpr double pi = 3.14159265358979323846, step = 1.0 / 64;
    const double n = std::exp2(key.z);
    const auto lat = [](double y) { return std::atan(std::sinh(pi * (1 - 2 * y))); };   // world y (0 north .. 1 south)
    const auto measure = [&](double x, double y) {
        float x0, y0, x1, y1, x2, y2; bool v0, v1, v2;
        globe::project(v, lat(y), 2 * pi * x - pi, 0, x0, y0, v0);
        globe::project(v, lat(y), 2 * pi * (x + step / n) - pi, 0, x1, y1, v1);
        globe::project(v, lat(y - step / n), 2 * pi * x - pi, 0, x2, y2, v2);
        if (!(v0 && v1 && v2)) return false;
        const float east = std::hypot(x1 - x0, y1 - y0) * 64.f, north = std::hypot(x2 - x0, y2 - y0) * 64.f;
        if (!(east > 0 && std::isfinite(east) && north > 0 && std::isfinite(north))) return false;
        maxPx = std::max(east, north); eastPx = east;
        return true;
    };
    const double midX = (key.x + 0.5) / n;
    double dx = centreX - midX; dx -= std::round(dx);
    const double px = midX + std::clamp(dx, -0.5 / n, 0.5 / n);
    const double py = std::clamp(centreY, (key.y + step) / n, (key.y + 1.0) / n);
    if (measure(px, py) || measure(midX, (key.y + 0.5) / n)) return;
    maxPx = eastPx = fallback;
}

// Purpose: per-frame tile records for the globe (map_globe.vert reads records[pc.view.x]).
// Invocation: init, once per device. Contract: one host-visible coherent storage buffer per frame in flight (written only
// after that frame's fence), persistently mapped, kGlobeRecords x 384 B; one descriptor set each. Verification: Actions run.
bool VkRenderer::createGlobeResources(std::string& error) {
    const VkDeviceSize bytes = kGlobeHeaderBytes + kGlobeRecords * sizeof(globe::TileRecord);
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pi.maxSets = 2; pi.poolSizeCount = 1; pi.pPoolSizes = &size;
    VkResult r = vkCreateDescriptorPool(device_, &pi, nullptr, &globePool_);
    if (r != VK_SUCCESS) { error = vkError("vkCreateDescriptorPool(globe)", r); return false; }
    for (auto& g : globeFrames_) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if ((r = vkCreateBuffer(device_, &bi, nullptr, &g.buffer)) != VK_SUCCESS) { error = vkError("vkCreateBuffer(globe)", r); return false; }
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, g.buffer, &req);
        const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) { error = "no host-visible coherent memory for globe records"; return false; }
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
        if ((r = vkAllocateMemory(device_, &ai, nullptr, &g.memory)) != VK_SUCCESS) { error = vkError("vkAllocateMemory(globe)", r); return false; }
        if ((r = vkBindBufferMemory(device_, g.buffer, g.memory, 0)) != VK_SUCCESS) { error = vkError("vkBindBufferMemory(globe)", r); return false; }
        if ((r = vkMapMemory(device_, g.memory, 0, VK_WHOLE_SIZE, 0, &g.mapped)) != VK_SUCCESS) { error = vkError("vkMapMemory(globe)", r); return false; }
        VkDescriptorSetAllocateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        si.descriptorPool = globePool_; si.descriptorSetCount = 1; si.pSetLayouts = &globeSetLayout_;
        if ((r = vkAllocateDescriptorSets(device_, &si, &g.set)) != VK_SUCCESS) { error = vkError("vkAllocateDescriptorSets(globe)", r); return false; }
        VkDescriptorBufferInfo info{g.buffer, 0, bytes};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = g.set; w.dstBinding = 0; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &info;
        vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    }
    // Purpose: the globe ground grid (F2b). iOS draws its styled background under globe tiles as splined per-tile grid
    // meshes (VectorKit 24B156 GridRenderLayer::_layoutGlobe 0x1b6c4928c, GridRenderResources 0x1b6989b78), so the
    // background bends exactly like the tile's areas; the analytic WGS84 base alone leaves the coarse z1 patches up to
    // 14 px outside the true limb uncovered (globe_check, GLOBE_SPEC 23:50). OURS: 64 x 64 cells (chord sag < 1 px at the
    // zoom-out stop). Contract: unit tile as SNORM -1..1 (transform 0.5, 0.5, 0.5, 0.5), zero normals, written once.
    {
        constexpr std::uint32_t n = kGlobeGrid, side = n + 1;
        std::vector<MeshVertex> vertices; vertices.reserve(side * side);
        for (std::uint32_t j = 0; j < side; ++j) for (std::uint32_t i = 0; i < side; ++i) {
            const auto snorm = [](std::uint32_t k) { return static_cast<std::int16_t>(std::lround((2.0 * k / n - 1.0) * 32767.0)); };
            vertices.push_back({snorm(i), snorm(j), 0, 0});
        }
        std::vector<std::uint16_t> indices; indices.reserve(kGlobeGridIndices);
        for (std::uint32_t j = 0; j < n; ++j) for (std::uint32_t i = 0; i < n; ++i) {
            const auto k = static_cast<std::uint16_t>(j * side + i), t = static_cast<std::uint16_t>(k + side);
            indices.insert(indices.end(), {k, static_cast<std::uint16_t>(k + 1), static_cast<std::uint16_t>(t + 1), k,
                                           static_cast<std::uint16_t>(t + 1), t});
        }
        static_assert(sizeof(MeshVertex) == 8, "kGlobeGridIndexOffset assumes 8-byte vertices");
        const VkDeviceSize gridBytes = kGlobeGridIndexOffset + indices.size() * sizeof(std::uint16_t);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = gridBytes;
        bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if ((r = vkCreateBuffer(device_, &bi, nullptr, &globeGridBuffer_)) != VK_SUCCESS) { error = vkError("vkCreateBuffer(globe grid)", r); return false; }
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, globeGridBuffer_, &req);
        const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) { error = "no host-visible coherent memory for the globe grid"; return false; }
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
        if ((r = vkAllocateMemory(device_, &ai, nullptr, &globeGridMemory_)) != VK_SUCCESS) { error = vkError("vkAllocateMemory(globe grid)", r); return false; }
        if ((r = vkBindBufferMemory(device_, globeGridBuffer_, globeGridMemory_, 0)) != VK_SUCCESS) { error = vkError("vkBindBufferMemory(globe grid)", r); return false; }
        void* mapped = nullptr;
        if ((r = vkMapMemory(device_, globeGridMemory_, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS) { error = vkError("vkMapMemory(globe grid)", r); return false; }
        std::memcpy(mapped, vertices.data(), vertices.size() * sizeof(MeshVertex));
        std::memcpy(static_cast<unsigned char*>(mapped) + kGlobeGridIndexOffset, indices.data(), indices.size() * sizeof(std::uint16_t));
        vkUnmapMemory(device_, globeGridMemory_);
    }
    // Purpose: sky geometry (S2), written once: iOS buildAtmosphereModel (200 rim vertices (cos, sin, 0) + centre, triangles
    // (200, i, i + 1), last (200, 199, 0)) and loadStarsModel (globe::starVertices). Contract: layout as vk_renderer.hpp.
    {
        std::vector<float> data;
        data.reserve(kSkyRimVertices * 4);
        for (std::uint32_t i = 0; i < 200; ++i) {
            const double t = i * 2 * 3.14159265358979323846 / 200;
            data.insert(data.end(), {static_cast<float>(std::cos(t)), static_cast<float>(std::sin(t)), 0.f, 0.f});
        }
        data.insert(data.end(), {0.f, 0.f, 0.f, 0.f});
        std::vector<std::uint16_t> indices;
        for (std::uint16_t i = 0; i < 199; ++i) indices.insert(indices.end(), {200, i, static_cast<std::uint16_t>(i + 1)});
        indices.insert(indices.end(), {200, 199, 0});
        const std::vector<float> stars = globe::starVertices(kSkyStars, sizeof kSkyStars);
        skyStarCount_ = static_cast<std::uint32_t>(stars.size() / 4);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = kSkyStarOffset + stars.size() * sizeof(float);
        bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if ((r = vkCreateBuffer(device_, &bi, nullptr, &skyBuffer_)) != VK_SUCCESS) { error = vkError("vkCreateBuffer(sky)", r); return false; }
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, skyBuffer_, &req);
        const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) { error = "no host-visible coherent memory for the sky"; return false; }
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = type;
        if ((r = vkAllocateMemory(device_, &ai, nullptr, &skyMemory_)) != VK_SUCCESS) { error = vkError("vkAllocateMemory(sky)", r); return false; }
        if ((r = vkBindBufferMemory(device_, skyBuffer_, skyMemory_, 0)) != VK_SUCCESS) { error = vkError("vkBindBufferMemory(sky)", r); return false; }
        void* mapped = nullptr;
        if ((r = vkMapMemory(device_, skyMemory_, 0, VK_WHOLE_SIZE, 0, &mapped)) != VK_SUCCESS) { error = vkError("vkMapMemory(sky)", r); return false; }
        auto* base = static_cast<unsigned char*>(mapped);
        std::memcpy(base, data.data(), data.size() * sizeof(float));
        std::memcpy(base + kSkyIndexOffset, indices.data(), indices.size() * sizeof(std::uint16_t));
        if (!stars.empty()) std::memcpy(base + kSkyStarOffset, stars.data(), stars.size() * sizeof(float));
        vkUnmapMemory(device_, skyMemory_);
    }
    diag::log("vk globe resources records=%zu bytesPerFrame=%llu grid=%u skyStars=%u largePoints=%d", kGlobeRecords,
              static_cast<unsigned long long>(bytes), kGlobeGrid, skyStarCount_, largePoints_ ? 1 : 0);
    return true;
}

// Buffers of replaced / evicted tiles wait here until the frame that last drew them has finished: frame N's fence is
// waited before frame N+2 is recorded (two frames in flight), so a buffer last drawn in frame N is free once
// frameNumber_ >= N + 2. No vkDeviceWaitIdle per tile (the old app's per-upload stall).
void VkRenderer::retire(VkBuffer buffer, VkDeviceMemory memory, std::uint64_t lastFrame) {
    if (buffer || memory) retired_.push_back({buffer, memory, lastFrame});
}

void VkRenderer::destroyRetired(bool all) {
    std::size_t kept = 0;
    for (auto& r : retired_) {
        if (all || r.lastFrame + 2 <= frameNumber_) {
            if (r.buffer) vkDestroyBuffer(device_, r.buffer, nullptr);
            if (r.memory) vkFreeMemory(device_, r.memory, nullptr);
        } else {
            retired_[kept++] = r;
        }
    }
    retired_.resize(kept);
}

bool VkRenderer::hasStyle(const TileId& id, int styleZoom) const {
    const auto it = tiles_.find(id);
    return it != tiles_.end() && it->second.styled.count(styleZoom) != 0;
}

std::shared_ptr<const MeshStyle> VkRenderer::styleOf(const TileId& id) const {
    const auto it = tiles_.find(id);
    return it == tiles_.end() ? nullptr : it->second.style;
}

bool VkRenderer::setStyle(const TileId& id, const MeshStyle* owner, int styleZoom, std::vector<DrawBatch> batches) {
    const auto it = tiles_.find(id);
    if (it == tiles_.end() || it->second.style.get() != owner) return false;
    auto& styled = it->second.styled;
    // Purpose: replace style and its4x4 building index as one generation, also on worker restyles.
    // Invocation: render-thread upload completion; contract: nearest-zoom fallback and pruning keep them paired.
    // Verification: content_check production selector/replacement parity and both upload entry points.
    styled[styleZoom] = sharePreparedBatches(std::move(batches), id.layer == 3, styled);
    const std::size_t keep = styled.begin()->first / kLookKeys == styled.rbegin()->first / kLookKeys ? 4 : 6;   // 6 while two looks are in use
    while (styled.size() > keep) {   // keep the style zooms nearest this one
        auto far = styled.begin();
        // By zoom, not by key: the look still on screen (lookFrom_) went first, so a piece showed the colours of another zoom for a moment.
        const auto cost = [&](int key) { return std::abs(key % kLookKeys - styleZoom % kLookKeys) + (key / kLookKeys == styleZoom / kLookKeys || key / kLookKeys == lookFrom_ ? 0 : kLookKeys); };
        for (auto s = styled.begin(); s != styled.end(); ++s) if (cost(s->first) > cost(far->first)) far = s;
        styled.erase(far);
    }
    return true;
}

bool VkRenderer::uploadTile(const TileId& id, std::shared_ptr<TileMesh> mesh, int styleZoom, std::vector<DrawBatch> batches,
                            const char* source, std::string& error) {
    const auto uploadStart = std::chrono::steady_clock::now();
    if (id.layer >= kMeshLayers) { error = "invalid tile layer"; return false; }
    GpuTile t;
    t.vertexCount = mesh->vertices.size();
    t.indexCount = mesh->indices.size();
    t.style = mesh->style;
    t.chunks = mesh->chunks;
    if (mesh->blocks.boxes.size() == (mesh->indices.size() + PieceBlocks::kIndices - 1) / PieceBlocks::kIndices) t.blocks = std::move(mesh->blocks);
    t.solidChunks=mesh->solid.chunks;t.solidIndexCount=mesh->solid.indices.size();t.heightScale=mesh->solid.heightScale;
    t.landmarks=mesh->landmarks;
    std::memcpy(t.quant, mesh->quant, sizeof t.quant);
    // The same prepared owner is used after a disk reload; visibility never changes stored geometry.
    t.styled[styleZoom] = sharePreparedBatches(std::move(batches), id.layer == 3, t.styled);
    t.indexType = mesh->smallIndices() ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    const VkDeviceSize vertexBytes = mesh->vertices.size() * sizeof(MeshVertex);   // multiple of 8: indices stay aligned
    const VkDeviceSize heightBytes = mesh->heights.size() * 2;                     // 4 per vertex, keeps 2-byte index alignment
    t.heightOffset = vertexBytes; t.heightMetres = mesh->heights.empty() ? 0.f : mesh->heightMetres;
    t.indexOffset = vertexBytes + heightBytes;
    t.solidVertexOffset=mesh->solidOffset();
    t.solidIndexOffset=t.solidVertexOffset+mesh->solid.vertices.size()*sizeof(SolidVertex);
    const VkDeviceSize bytes = mesh->gpuBytes();
    std::size_t batchCount = 0;
    for (const auto& [z, b] : t.styled) batchCount += b->batches.size();
    if (bytes > 0) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = bytes; bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = vkCreateBuffer(device_, &bi, nullptr, &t.buffer);
        if (r != VK_SUCCESS) { error = vkError("vertex buffer", r); return false; }
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device_, t.buffer, &req);
        const auto type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) { vkDestroyBuffer(device_, t.buffer, nullptr); error = "no host-visible coherent memory"; return false; }
        VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mi.allocationSize = req.size; mi.memoryTypeIndex = type;
        if ((r = vkAllocateMemory(device_, &mi, nullptr, &t.memory)) != VK_SUCCESS) {
            vkDestroyBuffer(device_, t.buffer, nullptr); error = vkError("vertex memory", r); return false;
        }
        void* mapped = nullptr;
        if ((r = vkBindBufferMemory(device_, t.buffer, t.memory, 0)) != VK_SUCCESS ||
            (r = vkMapMemory(device_, t.memory, 0, bytes, 0, &mapped)) != VK_SUCCESS) {
            vkDestroyBuffer(device_, t.buffer, nullptr); vkFreeMemory(device_, t.memory, nullptr);
            error = vkError("bind/map vertex memory", r); return false;
        }
        auto* out = static_cast<std::uint8_t*>(mapped);
        std::memcpy(out, mesh->vertices.data(), vertexBytes);
        if (heightBytes) std::memcpy(out + t.heightOffset, mesh->heights.data(), heightBytes);
        if (t.indexType == VK_INDEX_TYPE_UINT16) {
            auto* idx = reinterpret_cast<std::uint16_t*>(out + t.indexOffset);
            for (std::size_t i = 0; i < mesh->indices.size(); ++i) idx[i] = static_cast<std::uint16_t>(mesh->indices[i]);
        } else {
            std::memcpy(out + t.indexOffset, mesh->indices.data(), mesh->indices.size() * 4);
        }
        if(!mesh->solid.vertices.empty()) {
            std::memcpy(out+t.solidVertexOffset,mesh->solid.vertices.data(),mesh->solid.vertices.size()*sizeof(SolidVertex));
            auto* idx=reinterpret_cast<std::uint16_t*>(out+t.solidIndexOffset);
            for(std::size_t i=0;i<mesh->solid.indices.size();++i)idx[i]=static_cast<std::uint16_t>(mesh->solid.indices[i]);
        }
        vkUnmapMemory(device_, t.memory);
        t.allocBytes = req.size;
    }
    // Charter rule 1: CPU vertices are freed once on the GPU. 0 = this was the last reference (nothing else holds them).
    const std::size_t heldAfter = mesh.use_count() == 1 ? 0 : static_cast<std::size_t>(bytes);
    mesh.reset();
    const auto old = tiles_.find(id);
    const bool replacing = old != tiles_.end();
    if (old != tiles_.end()) {
        layerBytes_[id.layer] -= std::min<std::size_t>(layerBytes_[id.layer], old->second.allocBytes);
        retire(old->second.buffer, old->second.memory, old->second.lastFrame);
        tiles_.erase(old);
    }
    diag::log("vk upload tile %d/%u/%u %s style zoom=%d vertices=%zu indices=%zu bytes=%llu batches=%zu buffers=%d ms=%.2f "
              "cpu vertex bytes held after upload=%zu source=%s replaced=%d index bits=16 revision=%llu", id.key.z, id.key.x, id.key.y, kMeshLayerNames[id.layer],
              styleZoom, t.vertexCount, t.indexCount, static_cast<unsigned long long>(bytes), batchCount, bytes > 0 ? 1 : 0,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - uploadStart).count(), heldAfter, source,
              replacing ? 1 : 0, static_cast<unsigned long long>(id.revision));
    t.lastUsed = clock_.now;
    t.lastFrame = frameNumber_;   // a new upload is not evictable for 2 frames (Sol review: lastFrame 0 made it first in line)
    layerBytes_[id.layer] += t.allocBytes;
    tiles_.emplace(id, std::move(t));
    newTileSincePresent_ = true;
    return true;
}

std::vector<VkRenderer::Evicted> VkRenderer::evict(std::size_t keep, const std::size_t budget[kMeshLayers]) {
    std::vector<Evicted> out;
    // Purpose: drop tiles far from the screen and keep each layer near what the view actually draws (owner memory list
    // item 1, 2026-12-14; OUR policy). Before this the count (715 tile-layers) and the 208 MB budgets never triggered on
    // the phone (0 evictions, GPU only grew). Invocation: post-present trim. Contract: pinned coverage, fading tiles and
    // tiles drawn/uploaded in the last 2 frames are never candidates; a dropped tile frees its GPU buffer and its MeshStyle
    // (labels/text/styled batches); it reloads from the built-tile disk cache. Verification: "memory evict" receipts.
    constexpr double kFarHalfScreens = 3.0;              // centre > 1 screen beyond the view edge
    constexpr std::size_t kLayerFloorBytes = 16u << 20;  // never squeeze a layer below 16 MB
    // OURS: a far tile is dropped after 30 s unused. Phone logs (2026-12-24, 1186 s): with 60 frames 71 % of 13527 uploads were tiles loaded
    // again; 30 s saves 4590 of those 9606 for 11 MB more on average (45 MB at most). In the background trimMemory drops them all, as before.
    constexpr double kFarIdleSeconds = 30;
    const double ppw = camera_.pixelsPerWorld();
    const double halfW = ppw > 0 ? camera_.widthPx / ppw / 2 : 0, halfH = ppw > 0 ? camera_.groundHeight() / ppw / 2 : 0;
    // Zoom staleness is judged against the levels this layer currently needs (its pinned tiles), not the camera's data
    // level: sparse tilesets (e.g. roads stop at their manifest's top level) keep resident levels below the camera's.
    std::set<int> pinnedLevels[kMeshLayers];
    for (const auto& id : pinned_) pinnedLevels[id.layer].insert(id.key.z);
    const auto levelFar = [&](const TileId& id) {
        const auto& levels = pinnedLevels[id.layer];
        if (levels.empty()) return false;
        int nearest = 99;
        for (int z : levels) nearest = std::min(nearest, std::abs(z - id.key.z));
        return nearest > 2;
    };
    // Distance from the view centre to the tile's NEAREST EDGE (0 when the view centre is inside the tile), in half-screens.
    // Item 6 (phone fb2e89f): measuring to the tile CENTRE called coarse tiles "far" while the camera sat inside them
    // (12/947/1647 base at zoom 16.07: centre ~8 half-screens away) -> dropped 60 frames after the gap filled and reloaded
    // from disk on the next gap, 241 of 429 evicted tiles came back (up to 8x). MapLibre/deck.gl judge by tile bounds.
    const auto distance = [&](const TileId& id) {
        const double n = std::ldexp(1.0, id.key.z);
        const auto edge = [](double c, double lo, double hi) { return c < lo ? lo - c : (c > hi ? c - hi : 0.0); };
        const double dx = edge(camera_.cx, id.key.x / n, (id.key.x + 1.0) / n),
                     dy = edge(camera_.cy, id.key.y / n, (id.key.y + 1.0) / n);
        return std::max(halfW > 0 ? dx / halfW : 0., halfH > 0 ? dy / halfH : 0.);
    };
    std::size_t drawn[kMeshLayers] = {}, limit[kMeshLayers] = {};
    for (const auto& [id, t] : tiles_) if (t.lastFrame + 2 > frameNumber_) drawn[id.layer] += t.allocBytes;
    for (std::uint8_t layer = 0; layer < kMeshLayers; ++layer)
        limit[layer] = std::min(budget[layer], std::max(kLayerFloorBytes, 3 * drawn[layer]));
    const auto over = [&](std::uint8_t layer) { return tiles_.size() > keep || layerBytes_[layer] > limit[layer]; };
    struct Candidate { bool far; double distance; TileId id; };
    std::vector<Candidate> order;
    for (const auto& [id, t] : tiles_)
        if (!pinned_.count(id) && !tileFades_.retains(id) && t.lastFrame + 2 <= frameNumber_) {
            const double d = distance(id);
            // Item 19 hysteresis (phone 8d2d437: coarse prefetch tiles uploaded then evicted "far" 19-26 ms later and
            // reloaded, 10/301/385 x9, 1281 far evictions in ~40 s of zooming): far only after kFarIdleSeconds unused;
            // over-budget eviction still takes them sooner (WebRender bug 1676909 / MapLibre out-of-view LRU).
            order.push_back({(d > kFarHalfScreens || levelFar(id)) && t.lastUsed + kFarIdleSeconds <= clock_.now, d, id});
        }
    if (order.empty()) return out;
    std::sort(order.begin(), order.end(), [](const Candidate& a, const Candidate& b) {
        return a.far != b.far ? a.far : a.distance > b.distance;   // far tiles first, then farthest first
    });
    for (const auto& c : order) {
        if (!c.far && !over(c.id.layer)) continue;   // near tile in a layer within count and bytes: keep it
        auto it = tiles_.find(c.id);
        layerBytes_[c.id.layer] -= std::min<std::size_t>(layerBytes_[c.id.layer], it->second.allocBytes);
        out.push_back({c.id, static_cast<std::size_t>(it->second.allocBytes), c.far});
        // One line per dropped tile so a trace can replay residency (coverage_check reconciles these in log order).
        diag::log("vk evict tile %d/%u/%u %s revision=%llu bytes=%llu reason=%s", c.id.key.z, c.id.key.x, c.id.key.y,
                  kMeshLayerNames[c.id.layer], static_cast<unsigned long long>(c.id.revision),
                  static_cast<unsigned long long>(it->second.allocBytes), c.far ? "far" : "budget");
        retire(it->second.buffer, it->second.memory, it->second.lastFrame);
        tiles_.erase(it);
    }
    if (ground_) ground_->evict(kGroundKeep, kGroundBudget, frameNumber_);
    if (landmarks_) landmarks_->evict(24, 96u << 20, frameNumber_);   // OURS: 24 models / 96 MB
    if (satellite_) satellite_->evict(80, frameNumber_);              // OURS: 80 images: photos of 1 MB, height tiles of 0.25 MB
    return out;
}

VkRenderer::Trimmed VkRenderer::trimMemory(bool all) {
    Trimmed out;
    if (!device_) return out;
    vkDeviceWaitIdle(device_);   // nothing recorded may still use a buffer, atlas page or descriptor
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        if (!all && pinned_.count(it->first)) { ++it; continue; }
        layerBytes_[it->first.layer] -= std::min<std::size_t>(layerBytes_[it->first.layer], it->second.allocBytes);
        out.tileBytes += it->second.allocBytes; ++out.tiles;
        diag::log("vk evict tile %d/%u/%u %s revision=%llu bytes=%llu reason=trim", it->first.key.z, it->first.key.x,
                  it->first.key.y, kMeshLayerNames[it->first.layer], static_cast<unsigned long long>(it->first.revision),
                  static_cast<unsigned long long>(it->second.allocBytes));
        retire(it->second.buffer, it->second.memory, it->second.lastFrame);
        it = tiles_.erase(it);
    }
    if (all) pinned_.clear();
    for (auto& kept : layerRetained_) kept.clear();   // fade-out copies must not name dropped tiles
    destroyRetired(true);
    if (ground_) { out.tileBytes += ground_->bytes(); out.tiles += ground_->tileCount(); ground_->trim(frameNumber_); ground_->destroyRetired(frameNumber_, true); }
    if (landmarks_) { out.tileBytes += landmarks_->bytes(); landmarks_->trim(); landmarks_->destroyRetired(frameNumber_, true); }
    if (satellite_) { out.tileBytes += satellite_->bytes(); satellite_->trim(); satellite_->destroyRetired(frameNumber_, true); }
    if (flyover_) { out.tileBytes += flyover_->bytes(); flyover_->trim(); flyover_->destroyRetired(frameNumber_, true); }
    if (labels_) { const auto l = labels_->trim(); out.atlasPages = l.pages; out.atlasBytes = l.bytes; out.glyphs = l.glyphs; }
    labelRetry_ = true;   // the next frame lays labels out again from scratch
    return out;
}

// Logical-pixel rectangle -> framebuffer scissor, through the same pre-rotation the vertex shader applies.
bool VkRenderer::physicalScissor(const float rect[4], VkRect2D& out) const {
    float rot[4];
    if (!rotationFor(transform_, rot) || logical_.width == 0 || logical_.height == 0) return false;
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (int i = 0; i < 4; ++i) {
        const float lx = 2.f * rect[i & 1 ? 2 : 0] / logical_.width - 1.f, ly = (2.f * rect[i & 2 ? 3 : 1] / logical_.height - 1.f)*camera_.groundCos();
        const float px = (rot[0] * lx + rot[1] * ly + 1.f) * 0.5f * extent_.width;
        const float py = (rot[2] * lx + rot[3] * ly + 1.f) * 0.5f * extent_.height;
        minX = std::min(minX, px); maxX = std::max(maxX, px); minY = std::min(minY, py); maxY = std::max(maxY, py);
    }
    const float x0 = std::clamp(std::floor(minX), 0.f, static_cast<float>(extent_.width));
    const float y0 = std::clamp(std::floor(minY), 0.f, static_cast<float>(extent_.height));
    const float x1 = std::clamp(std::ceil(maxX), 0.f, static_cast<float>(extent_.width));
    const float y1 = std::clamp(std::ceil(maxY), 0.f, static_cast<float>(extent_.height));
    out.offset = {static_cast<std::int32_t>(x0), static_cast<std::int32_t>(y0)};
    out.extent = {static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)};
    return out.extent.width > 0 && out.extent.height > 0;
}

// Same finest-raster rule as VkLabels::groundMetres (label_gpu.cpp), from lat/lon: Mercator X/Y (y from the north edge),
// tile u/v with v up, bilinear metres. Tiles are listed once per frame, finest first.
void VkRenderer::updateStreetZero(const std::vector<DrawItem>& items) {
    streetZeroMoving_ = false;
    if (!globeOn_ || !(terrainG_ > 0)) { streetZero_ = 0; streetZeroKnown_ = false; return; }
    std::vector<std::pair<TileKey, const ElevationRaster*>> ground;
    for (const auto& item : items) if (item.id.layer == 2) {
        const auto it = tiles_.find(item.id);
        if (it != tiles_.end() && it->second.style && it->second.style->elevation && it->second.style->elevation->valid()) ground.push_back({item.id.key, it->second.style->elevation.get()});
    }
    // Metres at a place of the world: the finest piece there, else (still loading) the nearest one at its nearest edge.
    const auto at = [&](double x, double y, double& metres) {
        double best = 1e9; int fine = -1; bool found = false;
        for (const auto& [key, raster] : ground) {
            const double n = std::ldexp(1.0, key.z), u = x * n - key.x, v = key.y + 1 - y * n, cu = std::clamp(u, 0.0, 1.0), cv = std::clamp(v, 0.0, 1.0);
            const double away = std::hypot(u - cu, v - cv) / n;
            float m = 0;
            if (away > best || (away == best && key.z <= fine) || !raster->metresAt(float(cu), float(cv), m)) continue;
            best = away; fine = key.z; metres = m; found = true;
        }
        return found;
    };
    double target = 0, below = 0;
    if (!at(camera_.cx, camera_.cy, target)) return;
    // A hill close behind the camera must not swallow it (same rule as navcam heights.rs relief_zero).
    const double perWorld = 40075016.686 / std::cosh(3.141592653589793 * (1 - 2 * camera_.cy)), back = globeView_.distanceM * std::sin(camera_.pitch) / perWorld;
    if (!at(camera_.cx - std::sin(camera_.bearing) * back, camera_.cy + std::cos(camera_.bearing) * back, below)) below = target;
    const double goal = std::max(target, below - 0.7 * globeView_.distanceM * std::cos(camera_.pitch) / terrainG_);
    if (!streetZeroKnown_) { streetZero_ = goal; streetZeroKnown_ = true; return; }
    streetZero_ += (goal - streetZero_) * (1 - std::exp(-std::min(double(clock_.dt), 0.1) / 0.15));   // OURS, as the satellite mountains
    if (std::abs(goal - streetZero_) < 0.05) streetZero_ = goal;
    streetZeroMoving_ = streetZero_ != goal;
}

VkRenderer::GroundSampler VkRenderer::groundSampler() const {
    GroundSampler g;
    double x0 = 1, x1 = 0, y0 = 1, y1 = 0;
    for (const auto& [id, t] : tiles_) {
        if (id.layer != 2 || !t.style || !t.style->elevation || !t.style->elevation->valid()) continue;
        g.tiles.push_back({id.key, t.style->elevation.get()});
        const double m = std::ldexp(1.0, id.key.z);
        x0 = std::min(x0, id.key.x / m); x1 = std::max(x1, (id.key.x + 1) / m);
        y0 = std::min(y0, id.key.y / m); y1 = std::max(y1, (id.key.y + 1) / m);
    }
    std::sort(g.tiles.begin(), g.tiles.end(), [](const auto& a, const auto& b) { return a.key.z > b.key.z; });
    if (!g.tiles.empty()) {
        const auto lat = [](double y) { return std::atan(std::sinh(3.141592653589793 * (1 - 2 * y))) * 180 / 3.141592653589793; };
        g.area[0] = lat(y1); g.area[1] = x0 * 360 - 180; g.area[2] = lat(y0); g.area[3] = x1 * 360 - 180;
    }
    return g;
}
float VkRenderer::GroundSampler::at(double lat, double lon) const {
    const double pi = 3.141592653589793, s = std::sin(std::clamp(lat, -85.05, 85.05) * pi / 180);
    const double X = (lon + 180.0) / 360.0, Y = 0.5 - std::log((1 + s) / (1 - s)) / (4 * pi);
    if (relief) { double m = 0; return relief->metres(X, Y, m) ? float((m - relief->zero) * relief->strength) : NAN; }
    for (const auto& t : tiles) {
        const double m = std::ldexp(1.0, t.key.z), lu = X * m - t.key.x, lv = t.key.y + 1 - Y * m;
        if (lu < 0 || lu > 1 || lv < 0 || lv > 1) continue;
        float metres = 0;
        return t.raster->metresAt(float(lu), float(lv), metres) ? metres : NAN;
    }
    return NAN;
}

// Batches between two looks of the same geometry: shared shapes move from their old colour and width to the new ones, shapes only one look has
// fade out or in. Old-only batches go first.
static void mixBatches(const std::vector<DrawBatch>& a, const std::vector<DrawBatch>& b, float t, std::vector<DrawBatch>& out) {
    const auto key = [](const DrawBatch& d) { return std::uint64_t(d.first) << 16 | std::uint64_t(d.pass) << 8 | (d.sideOffset < 0 ? 128u : 0u) | std::uint64_t(d.kind); };
    const auto fade = [](DrawBatch& d, float f) { d.argb = withAlpha(d.argb, f); d.argbPrev = withAlpha(d.argbPrev, f); d.argbNext = withAlpha(d.argbNext, f); };
    std::unordered_map<std::uint64_t, const DrawBatch*> old; old.reserve(a.size());
    for (const auto& d : a) old.emplace(key(d), &d);
    out.clear(); out.reserve(a.size() + b.size());
    std::vector<DrawBatch> fresh; fresh.reserve(b.size());
    for (DrawBatch d : b) {
        const auto it = old.find(key(d));
        if (it == old.end()) fade(d, t);
        else {
            const DrawBatch& o = *it->second;
            d.argb = mixColour(o.argb, d.argb, t); d.argbPrev = mixColour(o.argbPrev, d.argbPrev, t); d.argbNext = mixColour(o.argbNext, d.argbNext, t);
            d.halfWidthPt = o.halfWidthPt * (1 - t) + d.halfWidthPt * t; d.halfWidthNextPt = o.halfWidthNextPt * (1 - t) + d.halfWidthNextPt * t;
            d.sideOffset = o.sideOffset * (1 - t) + d.sideOffset * t; d.sideOffsetNext = o.sideOffsetNext * (1 - t) + d.sideOffsetNext * t;
            old.erase(it);
        }
        fresh.push_back(d);
    }
    for (DrawBatch d : a) if (old.count(key(d))) { fade(d, 1 - t); out.push_back(d); }
    out.insert(out.end(), fresh.begin(), fresh.end());
}

VkRenderer::Result VkRenderer::drawTiles(const std::vector<DrawItem>& items, int styleZoom, std::uint32_t background,
                                         std::string& error, double& cpuMs, FrameStats& stats,bool sceneChanged) {
    const auto start = std::chrono::steady_clock::now();
    stats = {};
    auto stageAt = start;
    const auto finishStage = [&](std::size_t index) {
        const auto now = std::chrono::steady_clock::now();
        stats.wallStages[index] = std::chrono::duration<double, std::milli>(now - stageAt).count();
        stageAt = now;
    };
    Frame& f = frames_[frame_];
    // Every call whose failure invalidates the next step is checked; a failure ends the renderer (the core recreates it on
    // the next surface event) instead of submitting a half-recorded or invalid command buffer.
    VkResult r = vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX);
    if (r != VK_SUCCESS) { error = vkError("vkWaitForFences", r); return Result::Failed; }
    finishStage(0);
    if (timestamps_ && timestampWritten_[frame_]) {   // this slot's previous frame finished (fence above): read its GPU time
        std::uint64_t ticks[2]{};
        if (vkGetQueryPoolResults(device_, timestamps_, frame_ * 2, 2, sizeof ticks, ticks, sizeof(std::uint64_t),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            const double ms = static_cast<double>((ticks[1] - ticks[0]) & timestampMask_) * timestampMsPerTick_;
            Picture& p = pictures_[frame_];
            p.gpu = ms;
            const double cpu = p.parts[0] + p.parts[1] + p.parts[2] + p.parts[3];
            const auto range = [](double v) { std::size_t i = 0; while (i < kTimeRanges.size() && v > kTimeRanges[i]) ++i; return i; };
            ++gpuRanges_[range(ms)]; ++cpuRanges_[range(cpu)];
            if (ms > 11.1 || cpu > 8) slowPictures_.push_back(p);
            else {
                ++goodPictures_; goodSum_.gpu += ms; goodSum_.tiles += p.tiles; goodSum_.batches += p.batches; goodSum_.vertices += p.vertices;
                goodSum_.solid += p.solid; goodSum_.models += p.models; goodSum_.letters += p.letters; goodSum_.letterBytes += p.letterBytes; goodSum_.fading += p.fading;
                for (std::size_t i = 0; i < 4; ++i) goodSum_.parts[i] += p.parts[i];
            }
            gpuMsMax_ = std::max(gpuMsMax_, ms); gpuMsSum_ += ms; ++gpuSamples_; lastGpuMs_ = ms;
        }
        timestampWritten_[frame_] = false;
    }
    destroyRetired(false);   // this slot's previous frame (frameNumber_ - 2) is done: its retired buffers can go
    if (ground_) ground_->destroyRetired(frameNumber_, false);
    if (landmarks_) landmarks_->destroyRetired(frameNumber_, false);
    if (satellite_) satellite_->destroyRetired(frameNumber_, false);
    if (flyover_) flyover_->destroyRetired(frameNumber_, false);
    std::uint32_t index = 0;
    r = vkAcquireNextImageKHR(device_, swapchain_, 1000000000ull, f.acquired, VK_NULL_HANDLE, &index);   // 1 s, never forever
    if (r == VK_TIMEOUT || r == VK_NOT_READY) return Result::Retry;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) return Result::Recreate;
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { error = vkError("vkAcquireNextImageKHR", r); return Result::Failed; }
    const bool suboptimal = r == VK_SUBOPTIMAL_KHR;
    finishStage(1);
    // Purpose: split the existing record wall interval without changing its public five-stage contract.
    // Invocation: both ordinary and fade-only drawTiles callers, on the render thread.
    // Contract: four steady-clock boundaries, no GPU wait/allocation/logging per frame; elapsed time
    // includes scheduling and driver waits, so it is not CPU sample attribution or GPU execution time.
    // Verification: interval-order/source parse checks; actual timings require the next phone build.
    std::array<double, 4> recordParts{};
    auto recordPartAt = stageAt;
    const auto finishRecordPart = [&](std::size_t part) {
        const auto now = std::chrono::steady_clock::now();
        recordParts[part] = std::chrono::duration<double, std::milli>(now - recordPartAt).count();
        recordPartAt = now;
    };
    if ((r = vkResetFences(device_, 1, &f.fence)) != VK_SUCCESS) { error = vkError("vkResetFences", r); return Result::Failed; }
    if ((r = vkResetCommandBuffer(f.cmd, 0)) != VK_SUCCESS) { error = vkError("vkResetCommandBuffer", r); return Result::Failed; }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if ((r = vkBeginCommandBuffer(f.cmd, &begin)) != VK_SUCCESS) { error = vkError("vkBeginCommandBuffer", r); return Result::Failed; }
    if (timestamps_) {   // outside any render pass: reset this slot's pair, then the frame-start stamp (covers uploads too)
        vkCmdResetQueryPool(f.cmd, timestamps_, frame_ * 2, 2);
        vkCmdWriteTimestamp(f.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps_, frame_ * 2);
    }
    // Purpose: prepare event-driven display layout/first-use glyph and artwork transfers before map drawing.
    // Invocation: demanded frame after its fence. Contract: source packed paths stay immutable;
    // platform shaping is worker-owned; raster callbacks demand another frame, no UI work/full-screen bitmap.
    // Verification: Actions label draw counters, atlas budget and actual pan/zoom screenshots.
    clock_.tick();
    const bool selectionChanged=sceneChanged&&tileFades_.changed(items);
    if(sceneChanged||tileFades_.holding())tileFades_.select(items,camera_,clock_.now,fades_);
    const auto completedTiles=tileFades_.advance(camera_,clock_.dt);
    paintItems_.clear();paintItems_.reserve(tileFades_.size());
    tileFades_.each([&](const DrawItem& item){paintItems_.push_back(item);});
    // Purpose: OWNER DESIGN 2026-12-14 (not iOS): detail streets (layer 2) and buildings (layer 3) fade in when they start
    // drawing and out when they stop, linear 0.5 s (fade_state.hpp LayerFade). Invocation: every acquired frame.
    // Contract: present = an item of the layer whose GPU tile can draw. While present, its items are kept (capacity reused);
    // while fading out they are drawn again at the current camera (same tileTransform/tileScreenRect as TileFades) in the
    // last paint stage. Their tiles stay resident: drawing updates lastFrame, which evict() protects for 2 frames.
    // Verification: "layer fade" start/done receipts in the auto-uploaded log; Actions tour zooms across both limits.
    for(std::size_t k=0;k<2;++k){
        const std::uint8_t layer=k?3:2;auto& fade=layerFades_[k];auto& kept=layerRetained_[k];
        const auto drawable=[&](const DrawItem& item){if(item.id.layer!=layer||item.opacity<=0)return false;
            const auto t=tiles_.find(item.id);return t!=tiles_.end()&&t->second.buffer&&!t->second.styled.empty();};
        const bool present=std::any_of(paintItems_.begin(),paintItems_.end(),drawable);
        if(const int begun=fade.step(present,clock_.dt,clock_.now))
            diag::log("layer fade start layer=%s direction=%s alpha=%.3f configuredMs=500",kMeshLayerNames[layer],begun>0?"in":"out",fade.alpha);
        if(present){kept.clear();
            for(auto& item:paintItems_)if(item.id.layer==layer){kept.push_back(item);item.opacity*=fade.alpha;item.opacityThin*=fade.alpha;}}
        else if(fade.alpha>0){const auto stage=paintItems_.empty()?std::uint64_t(0):paintItems_.back().paintStage;
            for(auto item:kept){tileTransform(camera_,item.id.key,item.transform);tileScreenRect(camera_,item.region,item.rect);
                item.clip=true;item.paintStage=stage;item.opacity*=fade.alpha;item.opacityThin*=fade.alpha;paintItems_.push_back(item);}}
        if(layerFadeWasActive_[k]&&!fade.active())
            diag::log("layer fade done layer=%s direction=%s elapsedMs=%.1f configuredMs=500",kMeshLayerNames[layer],fade.present?"in":"out",(clock_.now-fade.started)*1000);
        layerFadeWasActive_[k]=fade.active();
    }
    floorFade_=std::min(1.f,floorFade_+float(std::min(clock_.dt,.1))/.3f);
    if(shadeOn_&&!shadeTried_){   // the hiking map for the first time
        shadeTried_=true;std::string why;shadeReady_=createPipelines(why,true);
        diag::log("%svk shaded ground ready=%d pipelines=%zu %s",shadeReady_?"":"ERROR ",shadeReady_?1:0,shadePipes_.size(),why.c_str());}
    shadeFade_.step(shadeOn_&&shadeReady_,clock_.dt,clock_.now,.4f);
    paintFade_.step(markingsVisible_,clock_.dt,clock_.now);outlineFade_.step(buildingLines_,clock_.dt,clock_.now);
    // Satellite mode: the core passes no vector items. TileFades keeps earlier pieces wherever no admitted source covers
    // them, and an empty selection covers nothing, so every pre-switch map tile stayed on screen over the imagery (globe /
    // tilted path: each kept tile's background grid painted in the satellite grey 0x7F7F7F, hiding imagery and near
    // Flyover; emulator run 50212806964 f-SATELLITE_FLYOVER.png). The imagery is opaque, so nothing is kept under it.
    if(satelliteOn_)satellitePlan_.advance(clock_.dt);
    if(satelliteOn_&&items.empty()){tileFades_.clear();for(auto& kept:layerRetained_)kept.clear();paintItems_.clear();}
    // On rotated, tilted and globe views the ground pass spans the view. Running it once
    // per arrival stage erases roads from every earlier stage. Merge only the draw copies
    // so ground runs once below all roads, without changing TileFades presentation history.
    // Check the rotated pinch recording for missing roads as new tile families arrive.
    // The flat map too (2026-12-24): old and new tiles fade in one set of passes, so a road both have never disappears under new ground.
    joinPieces(paintItems_, camera_);   // before the stages go: only pieces of one stage belong together
    for (auto& item : paintItems_) { item.wave = item.paintStage; item.paintStage = 0; }
    const bool cameraChanged=layoutCamera_.cx!=camera_.cx||layoutCamera_.cy!=camera_.cy||layoutCamera_.zoom!=camera_.zoom||
        layoutCamera_.widthPx!=camera_.widthPx||layoutCamera_.heightPx!=camera_.heightPx||layoutCamera_.oblique!=camera_.oblique||
        layoutCamera_.pitch!=camera_.pitch||layoutCamera_.bearing!=camera_.bearing;
    // Terrain-on step 3: point labels rise by G * sin(pitch) like the street ground (terrainG_ of the previous frame; a change,
    // e.g. during the 0.5 s street-detail fade, relays labels out so they follow the ground).
    // 3D-button view (globe-near): labelLift = G itself; label_gpu projects point labels at ground metres * G above WGS84.
    const float labelLift=globeOn_?(globe::splined(globeView_)?0.f:terrainG_):terrainG_*(camera_.oblique?0.7071067811865475f:0.f);
    const bool layoutChanged=sceneChanged||selectionChanged||cameraChanged||labelRetry_||globeOn_!=layoutGlobe_||labelLift!=labelLift_;
    if(layoutChanged){
        std::vector<VkLabels::Elevation> elevation;
        if(labelLift>0)for(const auto& item:items)if(item.id.layer==2){auto it=tiles_.find(item.id);
            if(it!=tiles_.end()&&it->second.style&&it->second.style->elevation)elevation.push_back({item.id.key,it->second.style->elevation});}
        labels_->setElevation(std::move(elevation),labelLift,globeOn_?streetZero_:0);labelLift_=labelLift;
    }
    // Globe slice S4 (owner 2026-12-17 "continent + ocean labels"): labels of the tiles drawn on the globe (base and roads
    // layers) are anchored through the globe view (label_gpu.cpp, Tile::globe), upright on screen like iOS; POI / detail
    // labels stay off the globe because their layers are not drawn there.
    if(layoutChanged){textTiles_.clear();textTiles_.reserve(items.size());
        // Near perspective (tilted/rotated above the globe zooms): detail and POI labels too, never buildings/geolines.
        const bool globeNear=globeOn_&&!globe::splined(globeView_);
        for(const auto& item:items){if(globeOn_&&(globeNear?item.id.layer==3||item.id.layer==5:item.id.layer>=2&&item.id.layer!=6&&item.id.layer!=8))continue;   // 6: street-view roads until the globe's are loaded, 8: station names
            auto it=tiles_.find(item.id);if(it==tiles_.end()||!it->second.style->text)continue;
            const auto& t=it->second;VkLabels::Tile text{t.style.get(),{t.quant[0],t.quant[1],t.quant[2],t.quant[3]},
                {item.transform[0],item.transform[1],item.transform[2],item.transform[3]},
                {0,0,static_cast<float>(logical_.width),static_cast<float>(logical_.height)}};
            text.transform[1]*=camera_.groundCos();text.transform[3]*=camera_.groundCos();
            // The tile key must be set before the globe branch: label_gpu turns tile points into latitude/longitude with
            // source z/x/y. Owner build-12 screenshot 2026-12-17: without it every globe label used tile 0/0/0, which put
            // North Atlantic/Pacific Ocean on Antarctica (74S/79S) and Europe in the southern ocean (57S).
            text.family=item.family;text.source=item.id.key;text.revision=item.id.revision;text.owner=t.style;   // item 7: keeps the style alive for the layout worker
            if(globeOn_){text.globe=&globeView_;textTiles_.push_back(text);continue;}   // full-screen clip, sphere anchors
            if(item.clip){std::copy(item.rect,item.rect+4,text.clip.begin());text.clip[1]=(text.clip[1]-logical_.height/2.f)*camera_.groundCos()+logical_.height/2.f;
                text.clip[3]=(text.clip[3]-logical_.height/2.f)*camera_.groundCos()+logical_.height/2.f;}textTiles_.push_back(text);}}
    for(auto& text:textTiles_)text.opacity=tileFades_.opacity(text.family,text.revision);
    finishRecordPart(0);
    // Names are laid out at most about ten times a second, as on the iPhone; in between they move with the map. At once: new tiles, another
    // screen size, globe on or off, and what is still open on a map that stands still.
    const bool namesAtOnce=selectionChanged||globeOn_!=layoutGlobe_||layoutCamera_.widthPx!=camera_.widthPx||layoutCamera_.heightPx!=camera_.heightPx||
        layoutCamera_.oblique!=camera_.oblique||(labelRetry_&&!cameraChanged);
    const bool layoutNames=name_layout_due(&nameWait_,layoutChanged,namesAtOnce,clock_.now);
    labels_->setGlobe(globeOn_?&globeView_:nullptr);   // globe labels re-project every frame (label_gpu.cpp draw)
    if(!labels_->prepare(f.cmd,frame_,frameNumber_,textTiles_,camera_,clock_,fades_,layoutNames,stats.labels,error))return Result::Failed;
    if(!marks_->prepare(f.cmd,frame_,marksFrame_,error))return Result::Failed;   // pin images + this frame's pin/line triangles
    finishRecordPart(1);
    labelRetry_=stats.labels.retry;layoutCamera_=camera_;layoutGlobe_=globeOn_;
    std::array<std::size_t, 2> buildingWork{};
    VkClearValue clears[2]{};
    float bg[4]; colorOf(background, bg);
    // Globe: space behind the globe is black (iOS sim run 49892838630; sky end colour black, GLOBE_SPEC 20:20).
    // Items 11/12: below the atmosphere height (150 km, globe::sky inside) a tilted camera sees the sky above the horizon;
    // OURS: plain style horizon colour there (iOS's sky band, md::GlobeSkyRenderLayer inside branch, is not drawn yet).
    if (globeOn_) { bg[0] = bg[1] = bg[2] = 0.f; bg[3] = 1.f; if (!globe::sky(globeView_).atmosphere) colorOf(skyHorizonArgb_, bg); }
    // Satellite from far away: the real sun and how much of the night side shows (navcam/src/sun.rs).
    double sun[3]{};
    const float night = satelliteOn_ && globeOn_ ? float(satellite_night_strength(globeAltitude())) : 0.f;
    if (satelliteOn_ && globeOn_) satellite_sun_direction(std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(), sun);
    if ((night > 0) != nightShown_) {
        nightShown_ = night > 0;
        diag::log("satellite night %s altitude=%.0f km sun above %.1f N %.1f E", nightShown_ ? "on" : "off", globeAltitude() / 1000,
                  std::asin(sun[2]) * 57.29577951, std::atan2(sun[1], sun[0]) * 57.29577951);
    }
    std::memcpy(clears[0].color.float32, bg, sizeof bg);
    clears[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    const bool glass = glass_ && glass_->ready() && !glassPieces_.empty();
    rb.renderPass = glass ? glassMapPass_ : renderPass_; rb.framebuffer = framebuffers_[index]; rb.renderArea = {{0, 0}, extent_};
    rb.clearValueCount = 2; rb.pClearValues = clears;
    vkCmdBeginRenderPass(f.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    {
        VkViewport viewport{0, 0, static_cast<float>(extent_.width), static_cast<float>(extent_.height), 0, 1};
        const VkRect2D full{{0, 0}, extent_};
        vkCmdSetViewport(f.cmd, 0, 1, &viewport);
        Push push{};
        const float w = static_cast<float>(logical_.width), h = static_cast<float>(logical_.height);
        rotationFor(transform_, push.rotation);
        push.line[0] = 2.f / w; push.line[1] = 2.f / h;
        push.view[0]=camera_.groundCos();push.view[1]=camera_.oblique?0.7071067811865475f:0.f;
        // iOS terrain-on factor G = e * g * f (Tile::Transform field 9; VectorKit ElevationLogic runBeforeLayout: g =
        // groundElevationScale at the iOS zoom, f = 1 unflattened). e: iOS animates it over 0.5 s; OURS staging = the
        // street-detail layer fade (0.5 s), so ground and buildings rise only where raised street ground draws. Globe: 0.
        // 3D-button view (owner 2026-12-21 "Not fingr tilt but 3d butto"): the round 3D button tilts the camera, which draws
        // through the globe-near perspective path, so terrain-on applies there too — but only while buildings stand
        // (buildings3d_ && tilted, the state solid_globe raises walls to full height in; else raised ground would bury the
        // 1%-squashed buildings). The real globe (splined) stays flat.
        terrainG_ = globeOn_ && (globe::splined(globeView_) || !(buildings3d_ && camera_.tilted())) ? 0.f : layerFades_[0].alpha *
            ground::groundElevationScale(globe::iosZoom(camera_.zoom + camera_.zoomShift, camera_.widthPx, camera_.density));
        updateStreetZero(items);
        labels_->setGroundZero(streetZero_ * terrainG_, globeOn_ && terrainG_ > 0);
        streetLit_ = terrainG_ > 0 && (globeOn_ || camera_.oblique) ? layerFades_[0].alpha : 0.f;
        // Globe ground (F2): the background colour on the ellipsoid before any tile draws, so land without a polygon is
        // not the black space clear (phone build 2). One full-screen triangle; the map draws below re-push their own state.
        // Globe sky (S2): atmosphere ring then stars, before the ground (iOS pushes the atmosphere item, then stars).
        if (globeOn_) {
            const globe::Sky skyNow = globe::sky(globeView_);
            const VkDeviceSize zero = 0, starOffset = kSkyStarOffset;
            if (skyNow.atmosphere) {
                SkyAtmoPush ap{};
                std::copy(skyNow.atmosphereMvp, skyNow.atmosphereMvp + 16, ap.mvp);
                ap.radii[0] = skyNow.outerRadius; ap.radii[1] = skyNow.horizonDistance;
                ap.radii[2] = night; ap.radii[3] = skyNow.colorMidPoint;
                colorOf(skyHorizonArgb_, ap.horizon); colorOf(skyMidArgb_, ap.mid);
                const globe::RingLight ring = globe::ringLight(skyNow, camera_.cx, camera_.cy, globeView_.centreZoomIos, night, satelliteOn_ ? sun : nullptr);
                ap.horizon[3] = ring.x; ap.mid[3] = ring.y; ap.light[0] = ring.base; ap.light[1] = ring.gain;
                for (int col = 0; col < 4; ++col) {   // the surface pre-rotation goes into the matrix, the push block is full
                    const float x = ap.mvp[4*col], y = ap.mvp[4*col+1];
                    ap.mvp[4*col] = push.rotation[0]*x + push.rotation[1]*y; ap.mvp[4*col+1] = push.rotation[2]*x + push.rotation[3]*y;
                }
                vkCmdSetScissor(f.cmd, 0, 1, &full);
                vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skyAtmoPipe_);
                vkCmdPushConstants(f.cmd, skyLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof ap, &ap);
                vkCmdBindVertexBuffers(f.cmd, 0, 1, &skyBuffer_, &zero);
                vkCmdBindIndexBuffer(f.cmd, skyBuffer_, kSkyIndexOffset, VK_INDEX_TYPE_UINT16);
                vkCmdDrawIndexed(f.cmd, kSkyIndices, 1, 0, 0, 0);
            }
            if (skyNow.stars && skyStarCount_) {
                SkyStarsPush sp{};
                std::copy(skyNow.starsMvp, skyNow.starsMvp + 16, sp.mvp);
                std::copy(push.rotation, push.rotation + 4, sp.rotation);
                sp.params[0] = skyNow.starFade; sp.params[1] = largePoints_ ? density_ : 1.f;
                vkCmdSetScissor(f.cmd, 0, 1, &full);
                vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skyStarsPipe_);
                vkCmdPushConstants(f.cmd, skyLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof sp, &sp);
                vkCmdBindVertexBuffers(f.cmd, 0, 1, &skyBuffer_, &starOffset);
                vkCmdDraw(f.cmd, skyStarCount_, 1, 0, 0);
            }
        }
        if (globeOn_) {
            GlobeBasePush base{};
            if (globeBase(globeView_, base.unproject, base.eye)) {
                std::copy(push.rotation, push.rotation + 4, base.rotation);
                colorOf(background, base.land);
                colorOf(globeCapArgb_, base.cap);
                vkCmdSetScissor(f.cmd, 0, 1, &full);
                vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, globeBasePipe_);
                vkCmdPushConstants(f.cmd, globeBaseLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof base, &base);
                vkCmdDraw(f.cmd, 3, 1, 0, 0);
            }
        }
        VkPipeline bound = VK_NULL_HANDLE;
        // Owner request 2026-12-14: fewer per-frame commands (the emulator's gfxstream driver mallocs per vkCmd*;
        // heapprofd r49181857836: pushes 364 MB, scissors 128 MB of tour churn). An identical repeat is skipped: dynamic
        // scissor and push values stay set across binds of these pipelines (all from make(): scissor dynamic, layout_;
        // Vulkan Guide dynamic-state and push-constant lifetime). Tracking is per command buffer, reset every frame.
        VkRect2D scissorSet{};bool haveScissor=false;Push pushed{};bool havePush=false;
        const auto setScissor=[&](const VkRect2D& s){
            if(haveScissor&&s.offset.x==scissorSet.offset.x&&s.offset.y==scissorSet.offset.y&&
               s.extent.width==scissorSet.extent.width&&s.extent.height==scissorSet.extent.height){++stats.commandsSkipped;return;}
            vkCmdSetScissor(f.cmd,0,1,&s);scissorSet=s;haveScissor=true;++stats.scissors;};
        // Resolve each item to its GPU tile once; items whose tile is not on the GPU (or whose clip is empty) are skipped.
        // Each item uses its tile's batches for this style zoom, or the nearest style zoom it has (restyle still on its way):
        // a tile never disappears because its colours for the new zoom are not computed yet.
        auto& live=live_;live.clear();live.reserve(paintItems_.size());
        static thread_local std::vector<globe::TileRecord> records;   // the globe records of `live`, for view_cells; the mapped ones are slow to read
        records.clear();
        const bool geometryFading = tileFades_.active() > 0;
        std::uint32_t frameStyles = 0;   // style zooms base/road tiles drew this frame (per-second consistency line)
        // Target the camera's style on every tile, using the nearest prepared style only
        // while that tile catches up. A cache majority can vote roads out of existence
        // (trace 50397963500 frame 139: zoom 1 won over 2, losing all 104 road batches).
        const int frameZoom = styleZoom;
        // Where the map is between whole style zooms (scene.hpp lookAt). Widths follow the camera itself. Colours, and roads that come or go, follow
        // in time; the camera drags them along when it is faster than that, so they are always between two neighbouring zooms.
        const double exactZoom = std::clamp(double(camera_.zoom) + camera_.zoomShift - 1, 0.0, 23.0);
        {
            const double goal = frameZoom % kLookKeys;
            if (styleAt_ < 0) styleAt_ = goal;
            const double most = std::min(clock_.dt, styleBusy_ ? .1 : 1 / 60.) / kStyleSeconds;
            styleAt_ = std::clamp(styleAt_ + std::clamp(goal - styleAt_, -most, most), std::min(goal, exactZoom - 1), std::max(goal, exactZoom));
            if (std::abs(goal - styleAt_) < 1e-4) styleAt_ = goal;
            styleBusy_ = styleAt_ != goal;
        }
        bool lookMissing = false; std::size_t mixedCount = 0;
        if (lookFrom_ >= 0 && mixed_.size() < paintItems_.size()) mixed_.resize(paintItems_.size());   // before any pointer into it
        if (lookFrom_ < 0 && !mixed_.empty()) std::vector<std::vector<DrawBatch>>().swap(mixed_);
        // Globe (slice S1): each drawn tile gets one record (bending data, globe.cpp tileRecord) in this frame's storage
        // buffer, after a 16-byte header holding the horizon plane (globeHorizon). Record index = index in `live`.
        // OURS: detail streets (layer 2) and buildings (layer 3) stay off the globe; no flat screen-rectangle clip.
        auto* globeBytes = static_cast<unsigned char*>(globeFrames_[frame_].mapped);
        if (globeOn_) { float horizon[4]; globeHorizon(globeView_, horizon); std::memcpy(globeBytes, horizon, sizeof horizon); }
        const bool globeNearDraw = globeOn_ && !globe::splined(globeView_);
        for (const auto& item : paintItems_) {
            // Layer 5 (globe latitude lines) draws only on the globe; the flat map never shows it.
            // Items 11/12 near perspective (not splined): detail streets and POIs draw too; buildings (flat solid
            // pipeline) and the globe latitude lines do not.
            if (globeOn_ ? (globeNearDraw ? item.id.layer == 5 : item.id.layer >= 2 && item.id.layer != 5 && item.id.layer != 6 && item.id.layer != 7 && item.id.layer != 8)
                         : item.id.layer == 5) continue;
            auto it = tiles_.find(item.id);
            if (it == tiles_.end() || !it->second.buffer || it->second.styled.empty()) continue;
            VkRect2D sc = full;
            if (!globeOn_ && item.clip && !physicalScissor(item.rect, sc)) continue;
            if (globeOn_) {
                if (live.size() >= kGlobeRecords) {
                    if (globeOverflowLogged_ < 8) { ++globeOverflowLogged_;
                        diag::log("vk globe records full: %zu tiles, tile z=%d x=%u y=%u skipped", live.size(), item.id.key.z, item.id.key.x, item.id.key.y); }
                    continue;
                }
                globe::TileRecord record = globe::tileRecord(item.id.key, globeView_);
                if (streetZero_ != 0 && terrainG_ > 0 && (it->second.heightMetres > 0 || item.id.layer == 3)) {   // raised streets, roads and buildings
                    double up[4]; globe::upClip(item.id.key, globeView_, up);
                    for (int i = 0; i < 4; ++i) record.mvp[12 + i] -= static_cast<float>(up[i] * streetZero_ * terrainG_);
                }
                std::memcpy(globeBytes + kGlobeHeaderBytes + live.size() * sizeof record, &record, sizeof record);
                records.resize(live.size()); records.push_back(record);
            }
            const auto& styled = it->second.styled;
            const auto nearest = [&](int key) {
                auto pick = styled.find(key);
                if (pick == styled.end()) {
                    // The same look first, then the one on screen before. By key alone a trip's start took the transit colours for a moment (117 is nearer to 216 than 16).
                    const auto cost = [&](int k) { const int look = k / kLookKeys;
                        return std::abs(k % kLookKeys - key % kLookKeys) + (look == key / kLookKeys ? 0 : look == std::max(lookFrom_, 0) ? kLookKeys : 2 * kLookKeys); };
                    pick = styled.begin();
                    for (auto s = styled.begin(); s != styled.end(); ++s) if (cost(s->first) < cost(pick->first)) pick = s;
                }
                return pick;
            };
            auto pick = nearest(frameZoom);
            // Tile replacement already fades the old picture into the new one. Independently changing the old geometry's style during that
            // fade produces a third picture (road edges flash dark). Keep its last presented look; incoming pieces fade to the target look once.
            // Widths still follow the camera. Ordinary style-only changes keep their existing clock. Verify with the real-tile zoom replay.
            const bool outgoing = item.leaving || (item.id.layer == 2 && !layerFades_[0].present) || (item.id.layer == 3 && !layerFades_[1].present);
            const bool held = outgoing && it->second.shownStyle;
            // A reversal can return an already opaque old tile; keep its target look instead of taking the other clock's intermediate colour.
            const bool returning = geometryFading && it->second.shownStyleAt == frameZoom % kLookKeys;
            const bool coordinated = !outgoing && (item.opacity < 1 || returning || (it->second.fadeStyleKey == frameZoom && styleBusy_));
            auto prepared = held ? it->second.shownStyle : pick->second;
            int pickedKey = held ? it->second.shownStyleKey : pick->first;
            const double itemStyleAt = held ? it->second.shownStyleAt : coordinated ? frameZoom % kLookKeys : styleAt_;
            // Navigation changes the street detail only (styleMesh), the transit look the whole map except traffic, train lines and house numbers.
            const bool transitLook = frameZoom / kLookKeys == kLookTransit || lookFrom_ == kLookTransit;
            const bool oneLook = item.id.layer >= 7 || (item.id.layer != 2 && !transitLook);
            const bool hasLook = oneLook || pickedKey / kLookKeys == frameZoom / kLookKeys;
            lookMissing = lookMissing || !hasLook;
            const std::vector<DrawBatch>* batches = &prepared->batches;
            if (lookFrom_ >= 0 && !oneLook) {
                const auto before = nearest(lookFrom_ * kLookKeys + frameZoom % kLookKeys);
                if (before->first / kLookKeys == lookFrom_ && before->second != prepared) {
                    if (lookMix_ <= 0 || !hasLook) { prepared = before->second; pickedKey = before->first; batches = &prepared->batches; }
                    else if (lookMix_ < 1) { auto& m = mixed_[mixedCount++]; mixBatches(before->second->batches, prepared->batches, lookMix_, m); if (item.id.layer != 3 || m.size() == batches->size()) batches = &m; }   // buildings are picked by their number in the list
                }
            }
            it->second.lastFrame = frameNumber_; it->second.lastUsed = clock_.now;
            if (item.id.layer <= 1 && pickedKey >= 0 && pickedKey < 32) frameStyles |= 1u << pickedKey;
            if (item.id.layer == 6 && prepared->batches.empty() && emptyRoadDraws_++ == 0) {
                emptyRoadKey_ = item.id.key; emptyRoadPicked_ = pickedKey; emptyRoadFrame_ = frameZoom;
            }
            const int listZoom = pickedKey % kLookKeys;
            live.push_back({&it->second, &item, sc, batches, &prepared->visibility, float(std::clamp(itemStyleAt - listZoom, -1.0, 1.0)), float(std::clamp(exactZoom - listZoom, 0.0, 1.0)),
                            prepared, pickedKey, coordinated ? frameZoom : -1, itemStyleAt, held});
            ++stats.tiles;
        }
        lookReady_ = !lookMissing;
        ++styleFrames_; if (__builtin_popcount(frameStyles) > 1) ++styleMixedFrames_;
        lastFrameZoom_ = frameZoom;
        // Globe ground (item 5): one record per resident ground tile, after the map records (ground_gpu.hpp).
        groundDraw_.clear();
        landmarkFading_=false;
        landmarkMissing_.clear();   // item 13: rebuilt by this frame's landmark pass
        if (landmarks_) landmarks_->beginFrame(frame_);   // step 5: this frame's tree instance arena
        if (globeOn_ && ground_) for (const auto& k : groundKeys_) {
            if (!ground_->has(k)) continue;
            const std::size_t index = live.size() + groundDraw_.size();
            if (index >= kGlobeRecords) break;
            double boxCentre[3], boxHalf[3];   // style-79 cap tiles carry an ECEF box instead of a Mercator key (item 5c)
            const globe::TileRecord record = ground_->box(k, boxCentre, boxHalf) ? globe::boxRecord(boxCentre, boxHalf, globeView_)
                                                                                 : globe::tileRecord(k, globeView_);
            std::memcpy(globeBytes + kGlobeHeaderBytes + index * sizeof record, &record, sizeof record);
            groundDraw_.push_back({k, static_cast<std::uint32_t>(index)});
        }
        if (globeOn_) vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, globeLayout_, 0, 1, &globeFrames_[frame_].set, 0, nullptr);
        // Satellite mode: opaque imagery tiles (sat_gpu.hpp). The core hands no vector items in this mode, so nothing else
        // of the map draws; on the globe / perspective camera each tile bends with its own record (after map + ground ones).
        if (satelliteOn_ && satellite_) {
            std::vector<VkSatellite::Draw> sd;
            static_assert(SatFades<SatPlan>::kFirstPole == ground::kPoleKeyBase);
            // Mountains: one real depth for the ground and the Flyover models, 1 - near / distance (no far end, so far ranges are not cut off).
            // OURS: Flyover models win over ground up to 4 % of the distance nearer (their streets and the ground are nearly the same surface).
            const bool raisedGround = globeOn_ && satReliefStrength_ > 0;
            const double groundNear = !raisedGround ? 0 : globeView_.distanceM * kReliefNear / (globeNearDraw && !flyDraws_.empty() ? 1.04 : 1);
            satellitePlan_.each([&](const SatPlan& p, float alpha) {
                if (!satellite_->has(p.tex)) return;
                VkSatellite::Draw d{};
                d.alpha = alpha;
                d.tex = p.tex; std::copy(p.crop, p.crop + 4, d.crop);
                if (globeOn_) {
                    const std::size_t index = live.size() + groundDraw_.size() + sd.size();
                    if (index >= kGlobeRecords) return;
                    // Pole photo (style 91): cube cell on the whole ellipsoid (sat.vert face branch), so its record is Earth's own box.
                    const int face = p.geom.z >= ground::kPoleKeyBase ? p.geom.z - ground::kPoleKeyBase : 0;
                    constexpr double kCentre[3] = {0, 0, 0}, kEarth[3] = {6378137.0, 6378137.0, 6356752.314245179};
                    const globe::TileRecord record = face ? globe::boxRecord(kCentre, kEarth, globeView_) : globe::tileRecord(p.geom, globeView_);
                    std::memcpy(globeBytes + kGlobeHeaderBytes + index * sizeof record, &record, sizeof record);
                    d.record = static_cast<std::uint32_t>(index); d.globe = true; d.face = face;
                    if (face) {   // cell -> cube-face coordinate: st = position * xy + zw, 16 cells a side at zoom 4
                        d.transform[0] = d.transform[1] = 1.f / 16.f;
                        d.transform[2] = float(p.geom.x) / 16.f; d.transform[3] = float(p.geom.y) / 16.f;
                    }
                } else if (p.geom.z >= ground::kPoleKeyBase) return;   // never planned flat
                else tileTransform(camera_, p.geom, d.transform);
                for (int z = d.face ? 0 : std::min(p.geom.z, 22); z >= satellite::kHeightMinZoom && !d.raised; --z) {   // the finest height tile there is
                    const int up = p.geom.z - z;
                    const TileKey k{satellite::kHeightKeyBase + z, p.geom.x >> up, p.geom.y >> up};
                    if (!satellite_->has(k)) continue;
                    const double n = std::ldexp(1.0, up);
                    d.heights = k; d.raised = true;
                    d.area[0] = float((p.geom.x - (std::uint64_t(k.x) << up)) / n); d.area[1] = float((p.geom.y - (std::uint64_t(k.y) << up)) / n); d.area[2] = float(1 / n);
                }
                if (d.globe) {
                    d.night = {satellite::kNightKeyBase + p.tex.z, p.tex.x, p.tex.y};
                    d.lights = !d.face && satellite_->has(d.night);
                    if (d.face) for (int i = 0; i < 3; ++i) d.sun[i] = float(sun[i]); else globe::lightInTile(p.geom, sun, d.sun);
                    if (raisedGround && !d.face) {
                        constexpr double kNorth[3] = {0, 0, 1};
                        globe::lightInTile(p.geom, kNorth, d.sun);   // sat.vert needs the ellipsoid's own vertical; the night side is never this near
                        const double n = std::ldexp(1.0, p.geom.z);
                        d.relief[0] = satReliefStrength_; d.relief[1] = float(satReliefZero_); d.relief[2] = float(n / 40075017.0);   // globe.cpp circumference
                        d.relief[3] = float(groundNear * (alpha < 1 ? 1.01 : 1));   // a fading photo lies 1 % in front of the one that replaces it
                        d.area[3] = float(SatRelief::kEdgeSkirt / n * satReliefStrength_);
                    }
                    d.dark = raisedGround ? 0 : night;   // OURS: dark at once, the lights when they arrive, so turning the Earth never flashes a day square on the night side
                }
                sd.push_back(d);
            });
            vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, satellite_->layout(), 0, 1, &globeFrames_[frame_].set, 0, nullptr);
            setScissor(full);
            stats.batches += satellite_->draw(f.cmd, sd, push.rotation, camera_.groundCos(), frameNumber_);
            bound = VK_NULL_HANDLE; havePush = false;
        }
        // Item 13c-S2 Flyover: photo meshes + vegetation splats over the imagery (satellite writes no depth), near
        // perspective camera only. MVP and eye per tile in double from this frame's view (flyover.cpp tileMvp/eyeLocal).
        flyPending_ = 0; flySorts_ = 0;
        if (globeNearDraw && flyover_ && !flyDraws_.empty()) {
            std::vector<VkFlyover::Draw> fd;
            fd.reserve(flyDraws_.size());
            for (const auto& d : flyDraws_) {
                if (!flyover_->has(d.key)) continue;
                VkFlyover::Draw x{};
                x.key = d.key; x.alpha = d.alpha; std::copy(d.clip, d.clip + 4, x.clip);
                const auto frameAxes = flyover::tileFrame(d.lat, d.lon, d.h);
                flyover::tileMvp(globeView_, frameAxes, x.mvp);
                if (satReliefStrength_ > 0)   // the depth of the raised ground (above)
                    for (int c = 0; c < 4; ++c) x.mvp[4 * c + 2] = x.mvp[4 * c + 3] - (c == 3 ? float(globeView_.distanceM * kReliefNear) : 0.f);
                flyover::eyeLocal(globeView_, frameAxes, x.eye);
                fd.push_back(x);
            }
            setScissor(full);
            flyPending_ = flyover_->draw(f.cmd, fd, push.rotation, frame_, frameNumber_, flySorts_);
            stats.batches += fd.size();
            bound = VK_NULL_HANDLE; havePush = false;
        }
        // Turned or tilted map without standing buildings (no 3D button): everything lies flat.
        const bool flatTurned=globeNearDraw&&!(buildings3d_&&camera_.tilted());
        const Live* current = nullptr;
        const Live* boundTile = nullptr;   // whose buffers are bound: a tile with nothing on screen never binds its own (submitBatch)
        struct Cut { std::uint32_t first, count; std::int32_t vertexOffset; };
        static thread_local std::vector<Cut> cuts;   // the stretches of the batch being drawn
        const Live* cellsOf = nullptr; float cellsLift[4] = {}; std::uint64_t cells = ~0ull;   // what the camera sees of the current tile (view_cells.rs)
        double viewReachX, viewReachY; viewReach(camera_, viewReachX, viewReachY);   // for PieceBlocks::view
        float globeTilePx = 1.f;   // globe: pixels per tile unit of the current tile (road widths -> tile units)
        float globeTileEastPx = 1.f;   // globe: pixels per tile-x unit there (dash period along tile x)
        // Terrain-on step 4: depth scale for the raised street ground of the current paint stage (0 = no depth written).
        // The flat map uses it too (owner 2026-12-24, Kew Gardens interchange): iOS tests this ground by height at every camera angle, so an upper
        // bridge covers the road and the pillars under it. There the heights only decide what is on top, nothing moves on the screen.
        float groundDepthW = 0.f;
        float metrePx = 0.f;   // flat map: pixels per metre at the current tile
        float railLiftPx = 0.f, railLift[4] = {};   // the current layer-6 tile's heights for the height test of its railways (submitBatch)
        // The three building materials of a tile at this moment, each as three numbers in a place the shader does not use otherwise (building_look.hpp).
        // They follow the fade between whole zooms (styleAt_) like every other colour. trip: 0..1 towards the look on a trip.
        const auto buildingTones = [&](const GpuTile& tile, float trip, float* first, float* second, float* third) {
            static const BuildingLook plain;
            const BuildingLook& look = tile.style && tile.style->buildings ? *tile.style->buildings : plain;
            float* const out[kBuildingSlots] = {first, second, third};
            for (std::size_t slot = 0; slot < kBuildingSlots; ++slot) packTone(toneAt(look, slot, styleAt_, trip), out[slot]);
        };
        // Shaded ground of the hiking map: the picture for a tile, its own square or the nearest bigger one that is here, and where the tile lies in it.
        VkDescriptorSet shadeSet = VK_NULL_HANDLE, boundShade = VK_NULL_HANDLE;
        float shadeCrop[3] = {};   // the tile's place in the picture in tiles from the west and north edge, tiles per picture
        const auto findShade = [&](const TileId& id) {
            shadeSet = VK_NULL_HANDLE;
            if (!(shadeFade_.alpha > 0) || !satellite_ || !shadeReady_ || (id.layer != 0 && id.layer != 2)) return;
            for (int z = std::min(id.key.z, shadeZoom_); z > std::max(0, id.key.z - 6) && !shadeSet; --z) {
                const int up = id.key.z - z;
                shadeSet = satellite_->picture({satellite::kShadeKeyBase + z, id.key.x >> up, id.key.y >> up}, frameNumber_);
                if (shadeSet) { const std::uint32_t n = 1u << up; shadeCrop[0] = float(id.key.x & (n - 1)); shadeCrop[1] = float(id.key.y & (n - 1)); shadeCrop[2] = float(n); }
            }
        };
        // stripe and extra.yzw of the SHADE shaders (areas have no stripes and no width). q: tile = position * q.xy + q.zw, y up; the picture starts at the north edge.
        const auto pushShade = [&](Push& p, const float* q) {
            p.stripe[0] = q[0] / shadeCrop[2]; p.stripe[1] = -q[1] / shadeCrop[2];
            p.stripe[2] = (shadeCrop[0] + q[2]) / shadeCrop[2]; p.stripe[3] = (shadeCrop[1] + 1 - q[3]) / shadeCrop[2];
            p.extra[1] = shadeDark_; p.extra[2] = shadeBright_; p.extra[3] = shadeStrength_ * shadeFade_.alpha;
        };
        const auto bindShade = [&] {   // before the pipeline is bound; other parts of the frame use set 1 for their own and reset `bound`
            if (bound == VK_NULL_HANDLE) boundShade = VK_NULL_HANDLE;
            if (boundShade != shadeSet) { vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadeLayout_, 1, 1, &shadeSet, 0, nullptr); boundShade = shadeSet; }
        };
        const auto use = [&](const Live& l) {
            if (current == &l) return;
            current = &l;
            findShade(l.item->id);
            push.view[3] = l.item->id.layer == 2 ? groundDepthW : 0.f;   // map.vert depth (solid draws set their own)
            setScissor(l.scissor);
            const float* q = l.tile->quant;
            if (globeOn_) {   // map_globe.vert: tile = q * transform.xy + transform.zw, record = view.x
                std::copy(q, q + 4, push.transform);
                push.view[0] = static_cast<float>(&l - live.data());
                // Map each fallback patch to its own half-open child square. XYZ rows
                // grow south, mesh y grows north. Reset the scale on whole tiles too.
                const auto& region = l.item->region;
                const auto& source = l.item->id.key;
                const int depth = region.z - source.z;
                const auto scale = depth > 0 ? 1u << depth : 0u;
                push.view[1] = scale ? float(region.x - source.x * scale) : 0.f;
                push.view[2] = scale ? float(region.y - source.y * scale) : 0.f;
                push.view[3] = float(scale);
                globeTileScale(globeView_, l.item->id.key, camera_.cx, camera_.cy,
                               static_cast<float>(camera_.pixelsPerWorld() / std::exp2(l.item->id.key.z)), globeTilePx, globeTileEastPx);
                // Terrain-on in the 3D-button view: street ground (layer 2) and style-66 roads (layer 6) rise along this
                // tile's geodetic up, like solid_globe's walls: clip += lift * height.x, lift = upClip * heightMetres * G.
                std::fill(push.lift, push.lift + 4, 0.f);
                const float lift = flatTurned ? (l.item->id.layer == 2 ? 1.f : 0.f) : terrainG_;   // flat: for the height test alone (map_globe.vert)
                const bool rails = flatTurned && l.item->id.layer == 6;
                if (l.tile->heightMetres > 0 && (lift > 0 || rails)) {
                    double up[4]; globe::upClip(l.item->id.key, globeView_, up);
                    for (int i = 0; i < 4; ++i) (rails ? railLift : push.lift)[i] = static_cast<float>(up[i] * l.tile->heightMetres * (rails ? 1.f : lift));
                }
                return;
            }
            // Mesh positions are q in [-1, 1] per axis: tile = q * quant.xy + quant.zw, clip = tile * t.xy + t.zw.
            const float* t = l.item->transform;
            push.transform[0] = t[0] * q[0]; push.transform[1] = t[1] * q[1];
            push.transform[2] = t[0] * q[2] + t[2]; push.transform[3] = t[1] * q[3] + t[3];
            // iOS terrain-on street ground (map.vert): view.z = heightMetres * G * logical pixels per metre at this tile's
            // latitude (the same metre scale as the 3D-building pass below); 0 for tiles without heights.
            push.view[2] = 0.f;
            const float lift = camera_.oblique ? terrainG_ : l.item->id.layer == 2 || l.item->id.layer == 6 ? 1.f : 0.f;   // seen from straight above it only sets the depth
            metrePx = 0.f;
            if (l.tile->heightMetres > 0 && lift > 0) {
                const double n = std::exp2(l.item->id.key.z);
                const double metres = 40075016.686 / n / std::cosh(3.141592653589793 * (1 - 2 * (l.item->id.key.y + 0.5) / n));
                metrePx = static_cast<float>(camera_.pixelsPerWorld() / n / metres);
                push.view[2] = static_cast<float>(l.tile->heightMetres * lift * camera_.pixelsPerWorld() / n / metres);
            }
            railLiftPx = push.view[2];
        };
        // claim: 1 = only where nothing of this run has painted yet (fade_pass.hpp), 2 = depth alone (the street ground's heights before that).
        const auto submitBatch = [&](const DrawBatch& b,DrawBatch::Kind kind,const BatchLook& look,float opacity,int claim) {
            if(b.bounded&&!globeOn_){
                // Reuse stencil-then-bounded-cover: avoid thousands of full-tile cover rasters and offscreen draws.
                // Bounds include one packed-position quantum plus stroke/miter and pixel rounding, in logical pixels.
                const auto* t=current->item->transform;
                const float x0=(b.bounds[0]*t[0]+t[2]+1)*w/2,x1=(b.bounds[2]*t[0]+t[2]+1)*w/2;
                const float y0=(b.bounds[1]*t[1]+t[3]+1)*h/2,y1=(b.bounds[3]*t[1]+t[3]+1)*h/2;
                const float pad=2*look.half*density_+1+std::max(std::abs(push.transform[0])*w,std::abs(push.transform[1])*h)/65534.f;
                float rect[]={std::min(x0,x1)-pad,std::min(y0,y1)-pad,std::max(x0,x1)+pad,std::max(y0,y1)+pad};
                if(current->item->clip){rect[0]=std::max(rect[0],current->item->rect[0]);rect[1]=std::max(rect[1],current->item->rect[1]);
                    rect[2]=std::min(rect[2],current->item->rect[2]);rect[3]=std::min(rect[3],current->item->rect[3]);}
                VkRect2D scissor;if(rect[0]>=rect[2]||rect[1]>=rect[3]||!physicalScissor(rect,scissor))return false;
                setScissor(scissor);
            }
            // Railways of layer 6 (mesh.cpp, pass 4) are tested by height like the street surface; the other lines of that layer are not.
            const bool rail = current->item->id.layer == 6 && b.pass == 4, byHeight = rail || current->item->id.layer == 2;
            if (current->item->id.layer == 6 && !globeOn_) {
                push.view[2] = rail || camera_.oblique ? railLiftPx : 0.f;
                push.view[3] = rail ? groundDepthW : 0.f;
            } else if (current->item->id.layer == 6 && flatTurned) {
                for (int i = 0; i < 4; ++i) push.lift[i] = rail ? railLift[i] : 0.f;
            }
            const auto mode=kind==DrawBatch::Kind::Stencil?0:
                kind==DrawBatch::Kind::Cover||kind==DrawBatch::Kind::LineCover?1:kind==DrawBatch::Kind::LineMask?3:2;
            const VkPipeline direct[]={stencilPipe_,coverPipe_,linePipe_,lineMaskPipe_};
            const VkPipeline globeDirect[]={globeStencilPipe_,globeCoverPipe_,globeLinePipe_,globeLineMaskPipe_};
            // Opaque street-detail fills/lines write the raised ground's depth so buildings behind decks are hidden (step 4).
            // 3D-button view: the same rule through map_globe (globeGroundDepthPipe_, real perspective depth via extra.x).
            const VkPipeline pipe=globeOn_?(claim==2?globeGroundDepthOnlyPipe_:claim?globeFadeSurfacePipe_:mode==2&&globeNearDraw&&(flatTurned||terrainG_>0)&&byHeight?globeGroundDepthPipe_:globeDirect[mode]):
                claim==2?groundDepthOnlyPipe_:claim?(groundDepthW>0&&current->item->id.layer==2?fadeGroundPipe_:fadeSurfacePipe_):mode==2&&groundDepthW>0&&byHeight?groundDepthPipe_:direct[mode];
            push.extra[0] = flatTurned && byHeight ? 2.f : pipe == globeGroundDepthPipe_ || pipe == globeGroundDepthOnlyPipe_ ? 1.f : 0.f;
            if (globeOn_) push.line[0] = byHeight && current->tile->heightMetres > 0 ? b.rise / current->tile->heightMetres : 0.f;
            else push.lift[0] = byHeight ? b.rise * metrePx : 0.f;
            (globeOn_ ? push.line[1] : push.extra[0]) = b.lit && current->item->id.layer == 2 ? streetLit_ : 0.f;   // map_globe.vert / map.vert
            colorOf(look.argb, push.color);push.line[3]=opacity;
            const bool line = kind == DrawBatch::Kind::Line || kind == DrawBatch::Kind::LineMask || kind == DrawBatch::Kind::LineCover;
            // Purpose: reuse the flat shader for metre-width lane paint and source-mapped crosswalk stripes.
            // Invocation: each retained batch. Contract: tile-local width scales with its original tile, including
            // fallback; ordinary road widths stay in points. Affine mapping is converted to the packed position domain.
            // Visual: white/coloured lane markings and 1:1 crosswalk bars. Verification: detail fixture and CI screenshots.
            const float units = b.widthInTileUnits ? std::abs(current->item->transform[0]) * w / 2 : density_;
            push.line[2] = line ? look.half * units : 0.f;
            // Globe: map_globe.vert widens in tile units before bending (ribbon_vertex order). OURS: point widths use
            // this tile's on-screen pixels per tile unit; iOS's RibbonStyle width source is not traced yet.
            if (globeOn_) push.line[2] = line ? (b.widthInTileUnits ? look.half : look.half * density_ / globeTilePx) : 0.f;
            // Transit lines: sideways offset per vertex, stored / kOffsetRange (mesh.cpp pushHeight), in the unit of line.z.
            push.extra[1] = current->item->id.layer == 8 ? kOffsetRange * density_ / (globeOn_ ? globeTilePx : 1.f) : 0.f;
            // Lane lines: dash periods over the stored distance, and the shift of one half of a double line in the unit of line.z.
            push.extra[2] = line ? b.runPeriods : 0.f;
            const bool alongLine = push.extra[2] != 0;
            push.extra[3] = line ? look.side * (!globeOn_ ? units : b.widthInTileUnits ? 1.f : density_ / globeTilePx) : 0.f;
            const float* q = current->tile->quant;
            push.stripe[0] = b.stripe[0] * q[0]; push.stripe[1] = b.stripe[1] * q[1];
            push.stripe[2] = b.stripe[0] * q[2] + b.stripe[1] * q[3] + b.stripe[2];
            if (alongLine) push.stripe[2] = 0;   // lane lines start their first period at the start of the line
            push.stripe[3] = kind == DrawBatch::Kind::LineMask || kind == DrawBatch::Kind::Stencil ? 0 : b.stripe[3];
            // Dashed line (PID 300, scene.hpp dashPeriodPt): one stripe period per dash period in points, measured along
            // tile x with this tile's on-screen pixels per tile unit (globe: globeTilePx; flat: transform). OURS: exact for
            // east-west lines (the globe latitude lines); phase starts at the tile's west edge.
            if (line && b.dashShare > 0) {
                // Railway ties, along the line. Apple steps the repeat in quarter zooms (setupPatternedShader 0x1b74130d4:
                // 2 ^ (-trunc(4 * log2(period)) / 4)), so the ties stay where they are in between.
                const float tilePx = globeOn_ ? globeTilePx : std::abs(current->item->transform[0]) * w / 2;
                push.extra[2] = kAlongTiles * std::exp2(-std::trunc(4 * std::log2(b.dashPeriodPt * density_ / tilePx)) / 4);
                push.stripe[2] = b.dashEnd > 0 ? 1 - b.dashEnd : 0.f;   // the shader paints the end of each period
                if (kind != DrawBatch::Kind::LineMask) push.stripe[3] = b.dashShare;
            } else if (line && b.dashPeriodPt > 0 && kind != DrawBatch::Kind::LineMask) {
                const float tilePx = globeOn_ ? globeTileEastPx : std::abs(current->item->transform[0]) * w / 2;
                const float k = tilePx / (b.dashPeriodPt * density_);
                push.stripe[0] = k * q[0]; push.stripe[1] = 0.f; push.stripe[2] = k * q[2] + 0.5f; push.stripe[3] = 0.5f;   // + 0.5: the painted half comes first
            }
            // Purpose: split a material range across immutable UInt16 domains without changing stencil/pass order.
            // Invocation: every indexed batch; contract: all chunks share one buffer and a per-draw vertex base.
            // Verification: CI reconstructs oversized mesh triangles and exercises this path in the emulator.
            // A piece of the tile (piece_blocks.hpp): only the stretches with something in its square, widened by what the vertex shaders widen
            // lines with, 2 * (line.z + height.y * extra.y + extra.w), pixels in map.vert and tile units in map_globe.vert. Not on a tilted
            // flat map with heights: there a point is drawn above its own place.
            float box[4]; const auto& blocks = current->tile->blocks; const auto* tf = current->item->transform;
            const double widened = 2 * (std::abs(double(push.line[2])) + std::max(0.0, double(push.extra[1])) + std::abs(double(push.extra[3])));
            bool part = !blocks.boxes.empty() && (globeOn_ || !camera_.oblique || push.view[2] == 0);
            if (part) {
                const double padX = globeOn_ ? widened : widened / (std::abs(double(tf[0])) * w / 2), padY = globeOn_ ? widened : widened / (std::abs(double(tf[1])) * h / 2);
                part = PieceBlocks::square(current->item->id.key, current->item->region, current->tile->quant, padX, padY, box);
                // What is off screen stays out too. Not where the ground is raised (a hill stands higher on the screen than its place) or far out on the globe.
                if (!camera_.oblique && terrainG_ == 0 && camera_.zoom >= 12) part = PieceBlocks::view(current->item->id.key, camera_.cx, camera_.cy, viewReachX, viewReachY,
                    camera_.pixelsPerWorld(), current->tile->quant, padX, padY, part, box);
            }
            // Tilted or turned: only what the camera really sees, also where the ground is raised. A street is drawn lift * height from its place, on a
            // map seen from straight above (extra.x = 2) at its place (map_globe.vert).
            bool some = false;
            if (globeOn_ && !blocks.boxes.empty()) {
                const float none[4] = {}, *lift = push.extra[0] > 1.5f ? none : push.lift;
                if (cellsOf != current || !std::equal(lift, lift + 4, cellsLift)) {
                    cellsOf = current; std::copy(lift, lift + 4, cellsLift);
                    cells = view_cells(current->item->id.key.z, reinterpret_cast<const float*>(&records[std::size_t(current - live.data())]), lift, blocks.low, blocks.high);
                }
                some = cells != ~0ull;
            }
            const PieceBlocks::Seen seen(cells, current->tile->quant, widened, widened);   // on the globe `widened` is in tile units
            cuts.clear();
            const auto& chunks = current->tile->chunks;
            auto c = std::lower_bound(chunks.begin(), chunks.end(), b.first,
                [](const MeshChunk& chunk, std::uint32_t first) { return chunk.first + chunk.count <= first; });
            for (; c != chunks.end() && c->first < b.first + b.count; ++c) {
                const auto first = std::max(b.first, c->first);
                const auto end = std::min(b.first + b.count, c->first + c->count);
                const auto keep = [&](std::uint32_t from, std::uint32_t count) { cuts.push_back({from, count, static_cast<std::int32_t>(c->vertexOffset)}); };
                if (some) blocks.each(first, end, part ? box : nullptr, seen, keep); else if (part) blocks.each(first, end, box, keep); else keep(first, end - first);
            }
            if (cuts.empty()) return false;   // nothing of it is on screen: no pipeline, no values, no buffers either
            VkPipeline drawn = pipe;
            if (shadeSet && (b.pass == 0 || b.pass == 6) && (kind == DrawBatch::Kind::Fill || kind == DrawBatch::Kind::Cover) && claim != 2) {
                if (const auto it = shadePipes_.find(pipe); it != shadePipes_.end()) { drawn = it->second; bindShade(); pushShade(push, q); }
            }
            if (drawn != bound) { vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, drawn); bound = drawn; }
            if (boundTile != current) {
                boundTile = current;
                const GpuTile& tile = *current->tile;
                // Binding 1 = the tile's street-ground heights, or its own vertex bytes when it has none (lift pushed as 0).
                const VkBuffer buffers[2] = {tile.buffer, tile.buffer};
                const VkDeviceSize offsets[2] = {0, tile.heightMetres > 0 ? tile.heightOffset : 0};
                vkCmdBindVertexBuffers(f.cmd, 0, 2, buffers, offsets);
                vkCmdBindIndexBuffer(f.cmd, tile.buffer, tile.indexOffset, tile.indexType);
            }
            // The materials borrow push.lift, which `use` fills once per tile: it goes back after this draw. Left in place, the outlines drawn next took
            // the packed colours as heights and flew across a turned map (owner 2026-12-25 "Buildin lins is all fucked up").
            float lift[4]; std::copy(push.lift, push.lift + 4, lift);
            if (b.ownColours) { push.extra[1] = -1.f; buildingTones(*current->tile, 0.f, push.color, push.lift, push.stripe); }   // map.vert / map_globe.vert
            if (havePush && std::memcmp(&push, &pushed, sizeof push) == 0) ++stats.commandsSkipped;
            else { vkCmdPushConstants(f.cmd, globeOn_ ? globeLayout_ : layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
                   pushed = push; havePush = true; ++stats.pushes; }
            if (b.ownColours) std::copy(lift, lift + 4, push.lift);
            std::size_t corners = 0;
            for (const auto& cut : cuts) { vkCmdDrawIndexed(f.cmd, cut.count, 1, cut.first, cut.vertexOffset, 0); corners += cut.count; }
            ++stats.batches; stats.vertices += corners;
            // Purpose: distinguish prepared content from submitted visible colour draws for parity acceptance.
            // Invocation: this frame's clipped detail batches; contract: exclude stencil-only masks, no per-draw logging.
            // Verification: Actions requires surfaces, lanes and crosswalk submissions during the real-touch tour.
            if (current->item->id.layer == 2 && kind != DrawBatch::Kind::LineMask && b.count) {
                if (b.pass == 4) ++stats.detailLanes;
                else if (b.pass == 5) ++stats.detailCrosswalks;
                else ++stats.detailSurfaces;
            }
            return true;
        };
        // Are the street areas told apart by height in this view? groundDepthW is set per stage below.
        const auto streetHeights = [&] { return globeOn_ ? globeNearDraw && (flatTurned || terrainG_ > 0) : groundDepthW > 0; };
        float floorAlpha = 1;   // pass 9: a floor that comes or goes
        // Final per-batch opacity selection: resolved opaque material uses the two-half tile fade; translucent material
        // uses opacityThin. LayerFade was already multiplied into the item; markings, outlines and floor add factors here.
        // The shader multiplies this by intrinsic material alpha and stripe coverage. For a flash trace, record resolved
        // ARGB, both item alphas, final push.line.w and claim/depth path together; planning counters omit these decisions.
        const auto drawBatch = [&](const DrawBatch& b,int claim=0) {
            const BatchLook look = lookAt(b, current->step, current->part);
            const std::uint8_t of = current->item->id.layer;
            const float opacity = (look.argb >> 24 == 255 ? current->item->opacity : current->item->opacityThin) *
                (of == 2 && (b.pass == 4 || b.pass == 5) ? paintFade_.alpha : of == 3 && b.kind == DrawBatch::Kind::Line ? outlineFade_.alpha : 1.f) * floorAlpha;
            if (!shows(look.argb) || !(opacity > 0)) return false;
            // A see-through or fading line is masked, then covered over the same triangles, so its overlaps blend once.
            // Street areas do not need that: their triangles do not overlap, and mask and cover know no heights, so the ground came through again.
            const bool byHeight = b.lit && current->item->id.layer == 2 && streetHeights();
            if (!b.once || claim || byHeight || (look.argb >> 24 == 255 && opacity >= 1)) return submitBatch(b, b.kind, look, opacity, claim);
            return submitBatch(b, DrawBatch::Kind::LineMask, look, opacity, 0) && submitBatch(b, DrawBatch::Kind::LineCover, look, opacity, 0);
        };
        // Purpose: source terrain sits below base land-use fills, exactly as MapFlatLayers orders the flat reference.
        // Contract: independent resource clips; all geometry stays retained. Verification: Actions park/street captures.
        // Purpose: paint retained earlier pieces, then newly admitted sources, each stage in its own pass order.
        // Invocation: acquired frames. Contract: tile_fade.hpp sets the opacities; all pieces share one stage. No offscreen copy or extra pass.
        // Verification: hostcheck/fade_check.cpp.
        for(std::size_t stageBegin=0;stageBegin<live.size();){
            const auto paintStage=live[stageBegin].item->paintStage;
            std::size_t stageEnd=stageBegin;while(stageEnd<live.size()&&live[stageEnd].item->paintStage==paintStage)++stageEnd;
            const auto first=live.begin()+stageBegin,last=live.begin()+stageEnd;
            if(std::none_of(first,last,[](const auto& l){return l.item->opacity>0;})){stageBegin=stageEnd;continue;}
            if(stageBegin){VkClearAttachment depth{};depth.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;depth.clearValue.depthStencil={1,0};
                VkClearRect rectangle{full,0,1};vkCmdClearAttachments(f.cmd,1,&depth,1,&rectangle);}
            current=boundTile=nullptr;bound=VK_NULL_HANDLE;
            // One depth scale per stage, shared by the raised street ground (map.vert) and the buildings (solid.vert) so their
            // view distances compare (step 4). Same range as the building pass always used.
            double stageDepthRange=std::max(w,h)*8.0;
            for(const auto& l:live)if(l.item->paintStage==paintStage&&(l.item->id.layer==3||l.item->id.layer==2)){const double n=std::exp2(l.item->id.key.z);
                const double metres=40075016.686/n/std::cosh(3.141592653589793*(1-2*(l.item->id.key.y+0.5)/n));
                stageDepthRange=std::max(stageDepthRange,(l.item->id.layer==3?l.tile->heightScale:l.tile->heightMetres)*(camera_.pixelsPerWorld()/n/metres)*4);}
            groundDepthW=!globeOn_&&(!camera_.oblique||terrainG_>0)?static_cast<float>(1/stageDepthRange):0.f;
        // Street areas are tested by height, and an old and a new piece of the same street lie a few centimetres apart. In one test the old one
        // hid the new one in big triangles, and left holes there while it faded out (owner 2026-12-25 "St flas": pale splinters in the streets at
        // every zoom step). So each layer of leaving pieces paints its street areas (land 0 and 6, streets 3..5; zoomed out, pass 1 under
        // the line roads, mesh.cpp) with heights of its own, then the pieces that stay.
        constexpr std::uint64_t staying=~std::uint64_t{0};
        const auto layerOf=[&](const Live& l){return l.item->leaving?l.item->wave:staying;};
        auto& sheets=sheets_;sheets.clear();
        for(const auto& l:live)if(l.item->paintStage==paintStage&&l.item->id.layer==2&&l.item->opacity>0){
            const auto sheet=layerOf(l);if(std::find(sheets.begin(),sheets.end(),sheet)==sheets.end())sheets.push_back(sheet);}
        std::sort(sheets.begin(),sheets.end());
        enum class Of{All,Streets,Others};
        const auto drawPass=[&](const std::uint8_t pass,std::size_t from=0,std::size_t count=0,Of of=Of::All,bool heightsOnly=false) {   // the pieces of sheets from..from+count-1; count 0 = all
            auto& run=run_;run.clear();
            for (const auto& l : live) {
            if(l.item->paintStage!=paintStage||(of!=Of::All&&(l.item->id.layer==2)!=(of==Of::Streets)))continue;
                if(count){const auto at=std::size_t(std::lower_bound(sheets.begin(),sheets.end(),layerOf(l))-sheets.begin());
                    if(std::min(at,sheets.size()-1)<from||std::min(at,sheets.size()-1)>=from+count)continue;}
                if(l.item->id.layer==3)continue; // footprint batches belong solely to pass0;3D has its own indexed pass
                // Display-only switch: retain source beds/kerbs, skip lane/crosswalk masks AND colour submissions.
                if (paintFade_.alpha <= 0 && l.item->id.layer == 2 && (pass == 4 || pass == 5)) continue;
                for (const auto& b : *l.batches) if (b.pass == pass && (shows(b.argb) || l.step != 0)) run.push_back({&l, &b});
            }
            if(heightsOnly){for(const auto& [l,b]:run)if(lookAt(*b,l->step,l->part).argb>>24==255){use(*l);drawBatch(*b,2);}return;}   // see-through areas hide nothing
            std::sort(run.begin(),run.end(),[](const auto& a,const auto& b){
                if(a.second->order!=b.second->order)return a.second->order<b.second->order;
                return a.first!=b.first?a.first<b.first:a.second<b.second;});
            // Purpose: avoid applying the same layer fade twice at road joins.
            // Invocation: sorted road surfaces during a detail transition. Contract: draw each
            // contiguous opaque-material run topmost first. Preserve intrinsic translucency and
            // mask/cover order as boundaries. Reset stencil before returning to ordinary paint.
            // Visual: overlapping road beds retain their colour. Verification: Vulkan pixel check.
            const auto fadingSurface=[&](const auto& entry){   // globe: no fade-claim pipeline, plain order
                return !globeOn_ && pass==3 && entry.first->item->opacity<1 && entry.second->kind==DrawBatch::Kind::Line &&
                       (lookAt(*entry.second,entry.first->step,entry.first->part).argb>>24)==255;
            };
            for(auto it=run.begin();it!=run.end();){
                if(!fadingSurface(*it)){use(*it->first);drawBatch(*it->second);++it;continue;}
                auto end=std::find_if_not(it,run.end(),fadingSurface);
                if(groundDepthW>0)for(auto each=it;each!=end;++each){use(*each->first);drawBatch(*each->second,2);}
                for(auto back=end;back!=it;){--back;use(*back->first);drawBatch(*back->second,1);}
                resetFadeSamples(f.cmd,full);
                it=end;
            }
        };
        // The street tiles' passes with heights of their own per sheet. `below` = their passes painted before, put back as height alone: a street
        // that lies under the green stays under it while pieces fade too (owner 2026-12-25 "Sam triangls flas unde gree").
        const bool byDepth=streetHeights();
        bool heightsIn=false;   // one sheet: its heights go in once per stage, nothing clears them
        const auto drawSheets=[&](std::initializer_list<std::uint8_t> below,std::initializer_list<std::uint8_t> passes,Of of){
            const auto fading=[&](std::size_t sheet){return std::any_of(live.begin(),live.end(),[&](const Live& l){return l.item->paintStage==paintStage&&l.item->id.layer==2&&l.item->opacity>0&&l.item->opacity<1&&layerOf(l)==sheets[sheet];});};
            // One sheet can fade too: the whole street layer comes and goes at its zoom limit (owner 2026-12-25, build 171: "Flas stil ther").
            if(sheets.size()<2){
                if(byDepth&&!heightsIn&&!sheets.empty()&&fading(0)){heightsIn=true;for(const std::uint8_t pass:{0,6,1,3})drawPass(pass,0,0,Of::Streets,true);}
                for(const auto pass:passes)drawPass(pass,0,0,of);return;}
            for(std::size_t sheet=0;sheet<sheets.size();++sheet){
                VkClearAttachment depth{};depth.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;depth.clearValue.depthStencil={1,0};
                VkClearRect rectangle{full,0,1};vkCmdClearAttachments(f.cmd,1,&depth,1,&rectangle);
                // A fading piece blends every layer it paints: the ground first, then the street on it, so up to a quarter of the ground colour shone
                // through every street for a moment (owner 2026-12-25 "a lot of flashes on the tiles as I zoom"). Its heights go in first, all of them:
                // then only the uppermost surface passes the height test and is blended, once. Marks (4, 5) lie on top and stay out of it.
                const bool fades=fading(sheet);
                if(byDepth&&fades)for(const std::uint8_t pass:{0,6,1,3})drawPass(pass,sheet,1,Of::Streets,true);
                else if(byDepth)for(const auto pass:below)drawPass(pass,sheet,1,Of::Streets,true);
                for(const auto pass:passes)drawPass(pass,sheet,1,of);}
        };
        drawSheets({},{0},Of::Streets);
        // Pass 0: areas, tile by tile in item order (tiles do not overlap; a fallback ancestor comes first so the tiles it
        // stands in for are not hidden - core puts ancestors before real tiles).
        bool claimed = false; std::uint64_t baseWave = 0;   // tiles of one wave share the once-per-pixel marks: one clear per wave, not per tile
        for (const auto& l : live) {
            if(l.item->paintStage!=paintStage)continue;
            if (l.item->id.layer != 0) continue;
            // Globe ground (F2b): this tile's bent background grid first, in the background colour (globeLinePipe_: no
            // stencil, zero normals = plain fill). Same record/horizon as the tile, so it follows its patch exactly.
            // While it fades, a tile's ground is painted from the top down, each pixel once, so its areas do not shine through each other.
            const bool fadingBase = l.item->opacity < 1;
            if (claimed && l.item->wave != baseWave) { resetFadeSamples(f.cmd, full); claimed = false; }
            baseWave = l.item->wave;
            const auto paintGrid = [&] {
                use(l);   // record index, scissor and tile scale of this tile
                const VkBuffer gridBuffers[2] = {globeGridBuffer_, globeGridBuffer_};
                const VkDeviceSize gridOffsets[2] = {0, 0};   // binding 1 unused by map_globe.vert
                vkCmdBindVertexBuffers(f.cmd, 0, 2, gridBuffers, gridOffsets);
                vkCmdBindIndexBuffer(f.cmd, globeGridBuffer_, kGlobeGridIndexOffset, VK_INDEX_TYPE_UINT16);
                current = boundTile = nullptr;   // the next batch binds its tile's own buffers again
                VkPipeline gridPipe = globeOn_ ? fadingBase ? globeFadeSurfacePipe_ : globeLinePipe_ : fadingBase ? fadeSurfacePipe_ : linePipe_;
                if (shadeSet) { bindShade(); gridPipe = shadePipes_.at(gridPipe); }
                if (gridPipe != bound) { vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gridPipe); bound = gridPipe; }
                Push ground = push;
                ground.transform[0] = ground.transform[1] = ground.transform[2] = ground.transform[3] = 0.5f;
                if (!globeOn_) { const float* t = l.item->transform; ground.transform[0] = t[0] / 2; ground.transform[1] = t[1] / 2; ground.transform[2] = t[0] / 2 + t[2]; ground.transform[3] = t[1] / 2 + t[3]; }
                colorOf(background, ground.color);
                ground.line[1] = 0.f; ground.line[2] = 0.f; ground.line[3] = l.item->opacity;
                ground.stripe[0] = ground.stripe[1] = ground.stripe[2] = ground.stripe[3] = 0.f;
                if (!globeOn_) ground.extra[0] = 0.f;   // no light of the street areas
                if (shadeSet) { constexpr float whole[4] = {0.5f, 0.5f, 0.5f, 0.5f}; pushShade(ground, whole); }
                vkCmdPushConstants(f.cmd, globeOn_ ? globeLayout_ : layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof ground, &ground);
                pushed = ground; havePush = true; ++stats.pushes;
                vkCmdDrawIndexed(f.cmd, kGlobeGridIndices, 1, 0, 0, 0);
            };
            if (fadingBase) {
                if (!(l.item->opacity > 0)) continue;
                for (auto b = l.batches->rbegin(); b != l.batches->rend(); ++b) if (b->pass == 0) { use(l); drawBatch(*b, 1); }
                use(l);
                if (globeOn_ || shadeSet) paintGrid();   // the flat map's ground is the cleared picture, which has no shading
                claimed = true;
                continue;
            }
            use(l);
            if (globeOn_ || shadeSet) paintGrid();
            // Globe (F1): a Cover right after its Stencil covers with the stencil's own triangles (scene.hpp globeAreaCover).
            const auto& batches = *l.batches;
            for (std::size_t i = 0; i < batches.size(); ++i) {
                const auto& b = batches[i];
                if (b.pass != 0) continue;
                use(l);
                if (globeOn_ && b.kind == DrawBatch::Kind::Cover && i && batches[i - 1].kind == DrawBatch::Kind::Stencil &&
                    batches[i - 1].pass == 0) drawBatch(globeAreaCover(batches[i - 1], b));
                else drawBatch(b);
            }
        }
        if (claimed) resetFadeSamples(f.cmd, full);
        // Globe ground (item 5): iOS DaVinci land/ocean colours over the style-1 areas just drawn (Codex ground answer s.1:
        // settled DaVinci ground replaces the style-1 area paint), below every line, road, latitude line and label.
        // The ground pipeline uses its own layout (set 0 compatible), so the map's bound pipeline/push cache is reset after.
        if (globeOn_ && ground_ && !groundDraw_.empty()) {
            setScissor(full);
            double light[3];
            globe::dayLight(camera_.cx, camera_.cy, light);   // item 5b: Daytime Explore sun at the snapped camera centre
            // Item 5b L2 hill shading: normal z weight w = 1 / max(0.01, e (1 + (g - 1) f)) (VectorKit 24B156 ElevationLogic
            // 0x1b655b9e8..badc), g = groundElevationScale at the iOS centre zoom; e, f, FC9 per kGroundElevation* below.
            const float g = ground::groundElevationScale(globeView_.centreZoomIos);
            const float w = 1.f / std::max(0.01f, kGroundElevationE * (1.f + (g - 1.f) * kGroundElevationF));
            ground_->draw(f.cmd, groundDraw_, push.rotation, light, frameNumber_, w, kGroundPreserveHeight);
            bound = VK_NULL_HANDLE; current = boundTile = nullptr; havePush = false;
        }
        // Purpose: detailed land cover replaces coarse land colours without covering streets at high zoom.
        // Invocation: every fade cohort, after base fills and before footprints/casing/road surfaces.
        // Contract: pass6 is a semantic layer, not a numerically later street pass; existing clips and
        // tile alpha remain shared with the source family. No new geometry, upload or frame scheduling.
        // Verification: real-tile --road-cover host gate plus source pass-order check; phone render follows build.
        drawSheets({0},{6},Of::Streets);
        drawPass(10);   // height lines of the hiking map (kind 11): on the ground, under buildings and roads
        drawPass(11);   // the soft edge of trails
        // Purpose: include style-1 lines as well as style-20 roads in the existing casing/fill passes.
        // Footprint stencil fills/outlines sit above land-use and below streets/text; all resources keep their own clips.
        // Invocation: retained style73 layer; in oblique mode keep its2D footprint when solid geometry is absent.
        // Contract: use existing batches until roofs/walls exist, no rebuild/download or global layer barrier.
        // Verification: Actions content counts and immediate2D/3D toggle screenshots.
        // Purpose: query VectorKit's4x4 cell layout before per-building stencil/cover/stroke preparation.
        // Invocation: each flat-building tile in each fade cohort, including3D's flat-content fallback.
        // Contract: retain packed buffers and exact final scissors; ordered selection preserves courtyards,
        // source clips, alpha and every draw sibling. Index lifetime matches the selected style generation.
        // Verification: content_check compares final visible batch identities with the old linear pass;
        // existing auto-uploaded record breakdown reports visited/total work from its correlated frame.
        // Turned or tilted map without standing buildings: the same fills and outlines (owner 2026-12-25 "Buildin lines go awa when not nort").
        // Its view is not the flat transform, so the whole tile is drawn: at most 16 fills + 16 outlines (mesh.cpp buildFootprintMesh).
        for(const auto& l:live)if((!globeOn_||flatTurned)&&l.item->paintStage==paintStage&&l.item->id.layer==3&&(flatTurned||!camera_.oblique||l.tile->solidChunks.empty())) {
            constexpr float all=std::numeric_limits<float>::infinity();
            const auto view=globeOn_?CullRect{-all,-all,all,all}:buildingView(l.item->transform,l.tile->quant,l.item->clip?l.item->rect:nullptr,
                                         w,h,density_,camera_.groundCos(),l.visibility->halfWidth());
            buildingWork[1]+=l.batches->size();
            l.visibility->each(view,buildingSelection_,[&](std::size_t index) {
                const auto& b=(*l.batches)[index];
                if(!buildingIntersects(b,view))return;
                if(outlineFade_.alpha<=0&&b.kind==DrawBatch::Kind::Line)return;
                ++buildingWork[0];
                if(b.pass==0){use(l);if(drawBatch(b)&&b.kind==DrawBatch::Kind::Fill)++stats.footprints;}
            });
        }
        // The specially modelled buildings (style 73, chapter 147) on a flat map: the same models from above (VkLandmarks::drawFlat), under the
        // streets like every flat building (owner 2026-12-25: their blocks were empty land). Their tiles carry no footprint for them.
        if(landmarks_&&(flatTurned||(!globeOn_&&!camera_.oblique))){
            struct Placed{const Live* l;const iosmaps::TreeInstance* t;float opacity;};
            std::vector<Placed> flat;std::map<TileId,float> shown;   // a tile can stand here in several pieces: its model is drawn once
            for(const auto& l:live)if(l.item->paintStage==paintStage&&l.item->id.layer==3&&!l.tile->landmarks.empty()){
                const auto [at,first]=shown.try_emplace(l.item->id,l.item->opacity);
                if(!first){at->second=std::max(at->second,l.item->opacity);continue;}
                for(const auto& t:l.tile->landmarks)flat.push_back({&l,&t,0});}
            for(auto& p:flat)p.opacity=shown[p.l->item->id];
            std::stable_sort(flat.begin(),flat.end(),[](const Placed& a,const Placed& b){return a.t->z<b.t->z;});   // the higher one on top
            if(!flat.empty())setScissor(full);
            for(const auto& p:flat){
                constexpr double pi=3.14159265358979323846,deep=4000;   // metres over the whole depth range, more than any building
                const auto& t=*p.t;const auto& key=p.l->item->id.key;const double n=std::exp2(key.z),tm=40075016.686/n;
                const double wy=(key.y+1.0-double(t.y))/n,lat=std::atan(std::sinh(pi*(1-2*wy))),c=std::cos(t.yaw),s=std::sin(t.yaw);
                float m[16]{};
                if(!globeOn_){
                    // The instance scale is tile units per metre at the equator: here a metre is 1/cos(lat) as long.
                    const float* T=p.l->item->transform;const double x=t.sx/std::cos(lat),y=t.sy/std::cos(lat);
                    m[0]=float(c*x*T[0]);m[1]=float(s*x*T[1]);m[4]=float(-s*y*T[0]);m[5]=float(c*y*T[1]);
                    m[12]=float(t.x*T[0]+T[2]);m[13]=float(t.y*T[1]+T[3]);m[10]=float(-t.sz*tm/deep);m[14]=.5f;m[15]=1;
                    const double reach=std::max(std::hypot(x*T[0],y*T[0]),std::hypot(x*T[1],y*T[1]))*600;   // OURS: no model reaches 600 m from its place
                    if(std::abs(m[12])>1+reach||std::abs(m[13])>1+reach)continue;
                }else{
                    const double lon=2*pi*(key.x+double(t.x))/n-pi;double at[3];globe::ecefFromLatLon(lat,lon,0,at);
                    const double E[3]={-std::sin(lon),std::cos(lon),0},N[3]={-std::sin(lat)*std::cos(lon),-std::sin(lat)*std::sin(lon),std::cos(lat)};
                    double M[4][3]{};const double* vp=globeView_.viewProj;
                    for(int k=0;k<3;++k){M[0][k]=(E[k]*c+N[k]*s)*t.sx*tm;M[1][k]=(-E[k]*s+N[k]*c)*t.sy*tm;M[3][k]=at[k];}
                    double w0=0;
                    for(int col:{0,1,3}){
                        for(int row:{0,1,3}){double v=col==3?vp[12+row]:0;for(int k=0;k<3;++k)v+=vp[4*k+row]*M[col][k];m[4*col+row]=float(v);if(col==3&&row==3)w0=v;}
                        m[4*col+2]=m[4*col+3]*.5f;}
                    if(!(w0>0))continue;
                    m[10]=float(-t.sz*tm/deep*w0);
                }
                const VkLandmarks::Key mk{t.assetKey,t.materialMapKey};
                if(!landmarks_->has(mk)){if(std::find(landmarkMissing_.begin(),landmarkMissing_.end(),mk)==landmarkMissing_.end())landmarkMissing_.push_back(mk);continue;}
                if(const float* box=landmarks_->box(mk);box&&!model_in_view(m,box,box+3))continue;
                const float light[4]={float(c),float(s),0.83f,0.51f};
                if(landmarks_->drawFlat(f.cmd,mk,m,light,push.rotation,p.opacity,viewport,frameNumber_))landmarkFading_=true;
                ++stats.batches;
            }
            if(!flat.empty()){
                bound=VK_NULL_HANDLE;current=boundTile=nullptr;havePush=false;
                // The models bind their picture as set 0; on a turned map that is where every tile's place is read. Without this all streets were
                // gone as soon as a special building was in sight (owner 2026-12-25 "You removed streets", build 178).
                if(globeOn_)vkCmdBindDescriptorSets(f.cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,globeLayout_,0,1,&globeFrames_[frame_].set,0,nullptr);
            }
        }
        // Invocation: every frame's retained batch list. Contract: native PID104 sort spans BOTH sources; each keeps
        // its own resource clip and packed buffer, no extra upload or geometry build. Verification: mixed base CI/tour.
        // 7 = live traffic, over every road pass (kind 7, traffic.cpp); 6 = land cover, drawn above.
        if(sheets.size()<2)for(const std::uint8_t pass:{1,2,3,4,5})drawPass(pass);
        else{drawSheets({0,6},{1},Of::Streets);drawPass(1,0,0,Of::Others);drawPass(2);drawSheets({0,6,1},{3,4,5},Of::All);}
        drawPass(7);drawPass(8);
        // Indoor maps (kind 10, indoor.hpp) over the streets, only the shown floor of each building. While a floor changes, the one shown before is
        // painted first and goes out during the second half, the new one comes in over it during the first, so the plan never gets paler half way.
        for(const bool old:{true,false}){
            if(old&&floorFade_>=1)continue;
            auto& run=run_;run.clear();
            for(const auto& l:live)if(l.item->paintStage==paintStage&&l.item->id.layer==10&&l.tile->style){
                const auto& floors=l.tile->style->floors;
                shownFloors_.assign(floors.size()+1,0);
                for(std::size_t i=0;i<floors.size();++i){const bool now=floors_.shows(floors[i]);shownFloors_[i+1]=old?floorsBefore_.shows(floors[i])&&!now:now;}
                for(const auto& b:*l.batches)if(b.pass==9&&b.floor<shownFloors_.size()&&shownFloors_[b.floor]&&(shows(b.argb)||l.step!=0))run.push_back({&l,&b});}
            std::sort(run.begin(),run.end(),[](const auto& a,const auto& b){
                if(a.second->order!=b.second->order)return a.second->order<b.second->order;
                return a.first!=b.first?a.first<b.first:a.second<b.second;});
            for(const auto& [l,b]:run){
                const auto& f=l->tile->style->floors[b->floor-1];
                floorAlpha=old?std::min(1.f,2-2*floorFade_):floorsBefore_.shows(f)?1.f:std::min(1.f,2*floorFade_);
                use(*l);if(drawBatch(*b))++stats.indoor;}
            floorAlpha=1;
        }
        // Purpose: draw whole border buildings once per retained source, after streets and before billboard names.
        // Invocation:3D frame. Contract: one existing tile buffer, depth-tested roofs/walls, no upload/style/tessellation;
        // source physical heights use this latitude's ground metre scale. Verification: actual presented triangle log/tour.
        // Terrain-on step 5: iOS 3D trees = style-58 chapter-100 instances of generic DVas library models on the street-detail
        // tile (dv3d TreeResult, core.cpp layer 2). Port of the old test app's tree pass (iosmaps-native-test 9984198
        // VulkanMapPlanner.tileTrees): one instanced draw per (model, material map, level of detail) per tile; each tree's
        // level from its own height on the screen, trees outside the picture left out (navcam model_view.rs), light 0.62 ambient + 0.38 sun for the generic trees (0x11080000...), 0.83/0.51 for
        // other library models. mvpOf(tree, n, tileMetres, mvp[16]) supplies the camera (flat 3D button or tilted globe).
        const auto drawTrees=[&](const Live& l,const auto& mvpOf){
            const auto& trees=l.tile->landmarks;
            if(trees.empty()||l.item->id.layer!=2||!landmarks_)return;
            const auto& key=l.item->id.key;const double n=std::exp2(key.z);
            const double tileMetres=40075016.686/n/std::cosh(3.141592653589793*(1-2*(key.y+0.5)/n));
            treeKeys_.clear();
            for(const auto& t:trees){const std::pair<std::uint64_t,std::uint64_t> k{t.assetKey,t.materialMapKey};
                if(std::find(treeKeys_.begin(),treeKeys_.end(),k)==treeKeys_.end())treeKeys_.push_back(k);}
            for(const auto& k:treeKeys_){
                const auto model=[&](int lod){return VkLandmarks::Key{k.first,landmark::lodMap(k.second,lod)};};
                static constexpr float anyTree[6]={-1,-1,0,1,1,1.2f};   // OURS: until one level is loaded; a tree model is 1 high
                const float* box=nullptr;for(int lod=0;lod<3&&!box;++lod)box=landmarks_->box(model(lod));
                if(!box)box=anyTree;
                const bool generic=(k.first>>32)==0x11080000ull;
                for(auto& list:treeInst_)list.clear();
                for(const auto& t:trees)if(t.assetKey==k.first&&t.materialMapKey==k.second){
                    float m[16];mvpOf(t,n,tileMetres,m);
                    const float scale[3]={float(t.sx),float(t.sy),float(t.sz)};
                    const int lod=tree_level(m,box,box+3,scale,float(w*density_),float(h*density_));
                    if(lod<0)continue;
                    auto& list=treeInst_[std::size_t(lod)];
                    list.insert(list.end(),m,m+16);
                    const float light[4]={std::cos(t.yaw),std::sin(t.yaw),generic?0.62f:0.83f,generic?0.38f:0.51f};
                    list.insert(list.end(),light,light+4);
                }
                for(int lod=0;lod<3;++lod){
                    const auto& list=treeInst_[std::size_t(lod)];if(list.empty())continue;
                    int have=lod;
                    if(!landmarks_->has(model(lod))){
                        const auto mk=model(lod);
                        if(std::find(landmarkMissing_.begin(),landmarkMissing_.end(),mk)==landmarkMissing_.end())landmarkMissing_.push_back(mk);
                        have=lod<2&&landmarks_->has(model(lod+1))?lod+1:lod>0&&landmarks_->has(model(lod-1))?lod-1:lod!=1&&landmarks_->has(model(2-lod))?2-lod:-1;   // another level until it is loaded, never a gap
                        if(have<0)continue;
                    }
                    setScissor(full);
                    treesDrawn_+=landmarks_->drawInstanced(f.cmd,model(have),list.data(),static_cast<std::uint32_t>(list.size()/20),push.rotation,frameNumber_);
                    ++stats.batches;
                }
            }
            bound=VK_NULL_HANDLE;havePush=false;   // VkLandmarks bound its own pipeline/layout/push block
        };
        if(camera_.oblique&&!globeOn_) {
            auto& drawn=solidDrawn_;drawn.clear();const double depthRange=stageDepthRange;   // computed at stage start
            const auto pixelsPerMetre=[&](const TileId& id){const double n=std::exp2(id.key.z);
                const double metres=40075016.686/n/std::cosh(3.141592653589793*(1-2*(id.key.y+0.5)/n));
                return camera_.pixelsPerWorld()/n/metres;};
            vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,solidPipe_);setScissor(full);
            for(const auto& l:live)if(l.item->paintStage==paintStage&&l.item->id.layer==3&&l.tile->solidIndexCount&&std::find(drawn.begin(),drawn.end(),l.item->id)==drawn.end()){
                drawn.push_back(l.item->id);use(l);setScissor(full);
                vkCmdBindVertexBuffers(f.cmd,0,1,&l.tile->buffer,&l.tile->solidVertexOffset);
                vkCmdBindIndexBuffer(f.cmd,l.tile->buffer,l.tile->solidIndexOffset,VK_INDEX_TYPE_UINT16);
                push.view[2]=static_cast<float>(l.tile->heightScale*pixelsPerMetre(l.item->id));push.view[3]=static_cast<float>(1/depthRange);
                push.stripe[0]=terrainG_;   // solid.vert G
                buildingTones(*l.tile,0.f,push.color,push.lift,push.stripe+1);push.color[3]=1.f;push.line[3]=l.item->opacity;
                if(havePush&&std::memcmp(&push,&pushed,sizeof push)==0)++stats.commandsSkipped;
                else{vkCmdPushConstants(f.cmd,layout_,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof push,&push);pushed=push;havePush=true;++stats.pushes;}
                for(const auto& c:l.tile->solidChunks){vkCmdDrawIndexed(f.cmd,c.count,1,c.first,static_cast<std::int32_t>(c.vertexOffset),0);++stats.batches;stats.vertices+=c.count;stats.solidTriangles+=c.count/3;}
            }
            // Trees (step 5) under the flat 3D-button camera: solid.vert's projection as one affine model->clip matrix per tree
            // (screen y = ground y * cos - height px * sin, depth = 0.5 + (-ground y * sin - height px * cos) / depth range), so
            // trees, buildings and the raised ground share one depth. Model: x/y turned by yaw and scaled (tile units, y north),
            // z up = sz tile units; base = source z (tile units) raised by G like the street ground.
            const double sinP=0.7071067811865475,cosP=camera_.groundCos(),ly=2.0/h,dw=1.0/depthRange;
            for(const auto& l:live)if(l.item->paintStage==paintStage)drawTrees(l,[&](const iosmaps::TreeInstance& t,double n,double tileMetres,float* m){
                const float* T=l.item->transform;
                const double c=std::cos(t.yaw),s=std::sin(t.yaw),ppm=camera_.pixelsPerWorld()/n/tileMetres;
                // Item 3 (2026-12-21): trees keep the cos(lat) tile-unit scale. The equatorial scale of 4616c06 (right for
                // ch147 landmarks) made ch100 trees 1/cos(lat) too big: same camera 1.3x in NYC (emulator 50802634601 vs
                // 50840381450 TREES), ~1.6-2x iOS at Vondelpark (sim 50827297810 vs emulator VONDEL_3D).
                const double up=t.sz*tileMetres*ppm,base=double(t.z)*(40075016.686/n)*terrainG_*ppm,yg=t.y*T[1]+T[3];
                m[0]=float(c*t.sx*T[0]);m[1]=float(s*t.sx*T[1]*cosP);m[2]=float(-(s*t.sx*T[1])/ly*sinP*dw);m[3]=0.f;
                m[4]=float(-s*t.sy*T[0]);m[5]=float(c*t.sy*T[1]*cosP);m[6]=float(-(c*t.sy*T[1])/ly*sinP*dw);m[7]=0.f;
                m[8]=0.f;m[9]=float(-up*ly*sinP);m[10]=float(-up*cosP*dw);m[11]=0.f;
                m[12]=float(t.x*T[0]+T[2]);m[13]=float(yg*cosP-base*ly*sinP);m[14]=float(0.5+(-yg/ly*sinP-base*cosP)*dw);m[15]=1.f;
            });
        } else if(globeNearDraw&&!flatTurned&&solidGlobePipe_) {
            // Items 11-13: 3D buildings under the TILTED camera. A flat map, turned or not, has the footprint pass above and no
            // landmark models (owner 2026-12-18: "3D buildings stay on even when I turn them off").
            // Owner 2026-12-18 ("u never fixed the 3d buildin always on prob"): a tilt with the 3D switch OFF raised them too;
            // now they stand only while the 3D switch is on (buildings3d_) AND the camera is really tilted.
            // Each building tile already has its record (live index, written above); walls rise along the tile's geodetic up (globe::upClip) by heightScale metres.
            // iOS navigation (submitRenderItems 0x1b7228e6c, layoutMaterialRenderables 0x1b75106a4): depth of all buildings first, then their colour
            // blended (nav colours, alpha 0.8): roads show through a building, other buildings never do.
            const bool seeThrough=navBuildings_>0&&solidGlobeDepthPipe_;
            auto& drawn=solidDrawn_;
            for(int step=seeThrough?0:1;step<2;++step){
            drawn.clear();const VkPipeline pipe=step==0?solidGlobeDepthPipe_:solidGlobePipe_;
            vkCmdBindPipeline(f.cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe);bound=pipe;setScissor(full);
            for(const auto& l:live)if(l.item->paintStage==paintStage&&l.item->id.layer==3&&l.tile->solidIndexCount&&std::find(drawn.begin(),drawn.end(),l.item->id)==drawn.end()){
                drawn.push_back(l.item->id);use(l);setScissor(full);
                vkCmdBindVertexBuffers(f.cmd,0,1,&l.tile->buffer,&l.tile->solidVertexOffset);
                vkCmdBindIndexBuffer(f.cmd,l.tile->buffer,l.tile->solidIndexOffset,VK_INDEX_TYPE_UINT16);
                double up[4];globe::upClip(l.item->id.key,globeView_,up);
                for(int i=0;i<4;++i)push.stripe[i]=static_cast<float>(up[i]*l.tile->heightScale);
                push.extra[1]=terrainG_;   // solid_globe.vert G (terrain-on in the 3D-button view; 0 = flat ground as before)
                push.extra[2]=push.extra[3]=0.f;
                buildingTones(*l.tile,seeThrough?navBuildings_:0.f,push.color,push.lift,push.view+1);push.color[3]=1.f;push.line[3]=l.item->opacity;
                if(havePush&&std::memcmp(&push,&pushed,sizeof push)==0)++stats.commandsSkipped;
                else{vkCmdPushConstants(f.cmd,globeLayout_,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof push,&push);pushed=push;havePush=true;++stats.pushes;}
                for(const auto& c:l.tile->solidChunks){vkCmdDrawIndexed(f.cmd,c.count,1,c.first,static_cast<std::int32_t>(c.vertexOffset),0);++stats.batches;stats.vertices+=c.count;stats.solidTriangles+=c.count/3;}
            }
            }
            push.extra[2]=push.extra[3]=0.f;
            current=boundTile=nullptr;   // the solid buffers replaced the tile's map buffers
            // Item 13: 3D landmark models (style-73 ch147) placed on the WGS84 ground of their building tile, depth-tested
            // with the buildings. One MVP per instance (double): anchor ECEF + east/north turned by yaw + up, scaled by the
            // tile's metres per tile unit (instance scale is tile units per model unit). OURS: ground height 0, LOD 0.
            if(landmarks_&&buildings3d_&&camera_.tilted()){
                constexpr double pi=3.14159265358979323846;
                std::vector<TileId> placed;
                for(const auto& l:live){
                    if(l.item->paintStage!=paintStage||l.item->id.layer!=3||l.tile->landmarks.empty())continue;
                    if(std::find(placed.begin(),placed.end(),l.item->id)!=placed.end())continue;
                    placed.push_back(l.item->id);
                    const auto& key=l.item->id.key;const double n=std::exp2(key.z);
                    for(const auto& t:l.tile->landmarks){
                        const VkLandmarks::Key mk{t.assetKey,t.materialMapKey};
                        if(!landmarks_->has(mk)){
                            if(std::find(landmarkMissing_.begin(),landmarkMissing_.end(),mk)==landmarkMissing_.end())landmarkMissing_.push_back(mk);
                            continue;
                        }
                        const double wx=(key.x+double(t.x))/n,wy=(key.y+1.0-double(t.y))/n;
                        const double lat=std::atan(std::sinh(pi*(1-2*wy))),lon=2*pi*wx-pi;
                        // Item 21 (2026-12-21 tmp/groundbridge-probe/lmz): instance scale is tile units per model METRE at the
                        // equator (CN Tower model 0..552 units = 553 m real; sx=sy=sz=1/1222.99 at z15), so metres per scaled unit
                        // = equatorial tile metres, no cos(lat). With cos the Queensboro model (centred, -52..53 units) floated
                        // 12 m above the water with 80 m towers; iOS sim (run 50818932115) has its feet on the water.
                        const double tm=40075016.686/n;
                        // z unit (2026-12-21 tmp/bldgbase/treeground): metres = z * equatorial tile metres (= ch100 zDiv, no cos(lat));
                        // CN Tower 0.0659 x 1223 = 80.6 m (real base ~79 m). The cos-scaled tile size under-placed every base.
                        // Base on the raised ground (owner 2026-12-21 "Stil height prob": the river bridge sat under the shore):
                        // ch147 z = base height in equatorial tile units, same datum as the ground (CN Tower 80.6 m,
                        // Liberty 0.0041 x 1223 m = 5.0 m, tmp/landmarks/run/lm_probe), raised by G like trees and buildings.
                        double anchor[3];globe::ecefFromLatLon(lat,lon,(double(t.z)*(40075016.686/n)-streetZero_)*terrainG_,anchor);
                        const double E[3]={-std::sin(lon),std::cos(lon),0};
                        const double N[3]={-std::sin(lat)*std::cos(lon),-std::sin(lat)*std::sin(lon),std::cos(lat)};
                        const double U[3]={std::cos(lat)*std::cos(lon),std::cos(lat)*std::sin(lon),std::sin(lat)};
                        const double c=std::cos(t.yaw),s=std::sin(t.yaw);
                        double M[4][3];
                        for(int k=0;k<3;++k){M[0][k]=(E[k]*c+N[k]*s)*t.sx*tm;M[1][k]=(-E[k]*s+N[k]*c)*t.sy*tm;M[2][k]=U[k]*t.sz*tm;M[3][k]=anchor[k];}
                        float mvp[16];const double* vp=globeView_.viewProj;
                        for(int col=0;col<4;++col)for(int row=0;row<4;++row){
                            double v=col==3?vp[12+row]:0.0;
                            for(int k=0;k<3;++k)v+=vp[4*k+row]*M[col][k];
                            mvp[4*col+row]=float(v);}
                        const float light[4]={float(c),float(s),0.83f,0.51f};
                        setScissor(full);
                        if(const float* box=landmarks_->box(mk);box&&!model_in_view(mvp,box,box+3))continue;
                        landmarks_->draw(f.cmd,mk,mvp,light,push.rotation,frameNumber_);
                        ++stats.batches;
                    }
                }
                // Trees (step 5) under the tilted globe camera: the landmark placement above (ECEF anchor at height 0 + ENU
                // axes turned by yaw, metres per tile unit at the tree's latitude), instanced.
                for(const auto& l:live)if(l.item->paintStage==paintStage)drawTrees(l,[&](const iosmaps::TreeInstance& t,double n,double,float* mvp){
                    const auto& key=l.item->id.key;
                    const double wx=(key.x+double(t.x))/n,wy=(key.y+1.0-double(t.y))/n;
                    const double lat=std::atan(std::sinh(pi*(1-2*wy))),lon=2*pi*wx-pi;
                    const double tm=40075016.686*std::cos(lat)/n;   // item 3: trees keep cos(lat) (see flat tree matrix)
                    // Base on the raised street ground: source z (tile units) * metres per tile unit * G, like the flat pass.
                    double anchor[3];globe::ecefFromLatLon(lat,lon,(double(t.z)*(40075016.686/n)-streetZero_)*terrainG_,anchor);
                    const double E[3]={-std::sin(lon),std::cos(lon),0};
                    const double N[3]={-std::sin(lat)*std::cos(lon),-std::sin(lat)*std::sin(lon),std::cos(lat)};
                    const double U[3]={std::cos(lat)*std::cos(lon),std::cos(lat)*std::sin(lon),std::sin(lat)};
                    const double c=std::cos(t.yaw),s=std::sin(t.yaw);
                    double M[4][3];
                    for(int k=0;k<3;++k){M[0][k]=(E[k]*c+N[k]*s)*t.sx*tm;M[1][k]=(-E[k]*s+N[k]*c)*t.sy*tm;M[2][k]=U[k]*t.sz*tm;M[3][k]=anchor[k];}
                    const double* vp=globeView_.viewProj;
                    for(int col=0;col<4;++col)for(int row=0;row<4;++row){
                        double v=col==3?vp[12+row]:0.0;
                        for(int k=0;k<3;++k)v+=vp[4*k+row]*M[col][k];
                        mvp[4*col+row]=float(v);}
                });
                bound=VK_NULL_HANDLE;havePush=false;   // VkLandmarks bound its own pipeline/layout/push block
            }
        }
            stageBegin=stageEnd;
        }
    }
    finishRecordPart(2);
    const VkRect2D textScissor{{0,0},extent_};vkCmdSetScissor(f.cmd,0,1,&textScissor);
    float textRotation[4];rotationFor(transform_,textRotation);labels_->draw(f.cmd,frame_,textRotation,stats.labels);
    stats.batches+=marks_->draw(f.cmd,frame_,textRotation,extent_);   // app pins / route lines above the labels
    vkCmdEndRenderPass(f.cmd);
    if (glass) {
        glass_->record(f.cmd, index, images_[index], glassPieces_, logical_, textRotation, 12 * float(camera_.density), glassSaturation_);
        if (!glassLogged_) { glassLogged_ = true; diag::log("glass on pieces=%zu blur px=%.0f", glassPieces_.size(), 12 * camera_.density); }
    }
    if (timestamps_) vkCmdWriteTimestamp(f.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps_, frame_ * 2 + 1);
    if ((r = vkEndCommandBuffer(f.cmd)) != VK_SUCCESS) { error = vkError("vkEndCommandBuffer", r); return Result::Failed; }
    finishRecordPart(3);
    finishStage(2);
    const VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1; si.pWaitSemaphores = &f.acquired; si.pWaitDstStageMask = &wait;
    si.commandBufferCount = 1; si.pCommandBuffers = &f.cmd; si.signalSemaphoreCount = 1; si.pSignalSemaphores = &rendered_[index];
    if ((r = vkQueueSubmit(queue_, 1, &si, f.fence)) != VK_SUCCESS) { error = vkError("vkQueueSubmit", r); return Result::Failed; }
    timestampWritten_[frame_] = timestamps_ != VK_NULL_HANDLE;
    {
        Picture& p = pictures_[frame_];
        p = {};
        for (std::size_t i = 0; i < 4; ++i) p.parts[i] = recordParts[i];
        if (lastPresentAt_.time_since_epoch().count()) p.gapMs = std::chrono::duration<double, std::milli>(start - lastPresentAt_).count();
        p.tiles = stats.tiles; p.batches = stats.batches; p.vertices = stats.vertices; p.solid = stats.solidTriangles; p.models = landmarks_ ? landmarks_->corners() : 0; p.letters = stats.labels.quads;
        p.letterBytes = stats.labels.uploadedBytes - std::min(letterBytesSeen_, stats.labels.uploadedBytes);
        p.fading = tileFades_.active(); p.zoom = float(camera_.zoom); p.moving = cameraChanged; p.layout = layoutNames; p.scene = sceneChanged;
    }
    letterBytesSeen_ = stats.labels.uploadedBytes;
    finishStage(3);
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &rendered_[index]; pi.swapchainCount = 1; pi.pSwapchains = &swapchain_; pi.pImageIndices = &index;
    const VkPresentTimeGOOGLE sentAs{++presentId_, 0};   // 0: as soon as possible
    VkPresentTimesInfoGOOGLE sentTimes{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE};
    sentTimes.swapchainCount = 1; sentTimes.pTimes = &sentAs;
    if (displayTiming_) {
        pi.pNext = &sentTimes;
        sent_[presentId_ % sent_.size()] = {presentId_, std::chrono::duration_cast<std::chrono::nanoseconds>(start.time_since_epoch()).count(), fingerAt_};
    }
    fingerAt_ = 0;
    r = vkQueuePresentKHR(queue_, &pi);
    finishStage(4);
    frame_ = (frame_ + 1) % 2;
    ++frameNumber_;
    cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR || suboptimal) return Result::Recreate;
    if (r != VK_SUCCESS) { error = vkError("vkQueuePresentKHR", r); return Result::Failed; }
    if (displayTiming_) {   // Android reports a picture some pictures later
        VkPastPresentationTimingGOOGLE past[10];
        std::uint32_t n = 10;
        const VkResult got = vkGetPastPresentationTimingGOOGLE(device_, swapchain_, &n, past);
        if (got == VK_SUCCESS || got == VK_INCOMPLETE) for (std::uint32_t i = 0; i < n; ++i) {
            const Sent& s = sent_[past[i].presentID % sent_.size()];
            if (s.id != past[i].presentID || !past[i].actualPresentTime) continue;
            const auto shown = static_cast<std::int64_t>(past[i].actualPresentTime);
            startToScreen_.push_back((shown - s.started) * 1e-6);
            if (s.finger) fingerToScreen_.push_back((shown - s.finger) * 1e-6);
        }
    }
    // Item 8: per-hitch breakdown. gap = time since the previous successful present; outside = gap - this drawTiles call
    // (core loop work, uploads or waiting for a wake-up); gpuPrev = GPU time of the last frame whose timestamps were read
    // (two frames back). moving = the camera differs from the previous layout camera. Bounded: <= 10 lines per second.
    {const auto presentedAt=std::chrono::steady_clock::now();
        if(lastPresentAt_.time_since_epoch().count()){
            const double gapMs=std::chrono::duration<double,std::milli>(presentedAt-lastPresentAt_).count();
            if(presentedAt-hitchWindow_>=std::chrono::seconds(1)){hitchWindow_=presentedAt;hitchLogs_=0;}
            if(gapMs>50&&hitchLogs_<10){++hitchLogs_;
                diag::log("vk hitch gapMs=%.1f outsideMs=%.1f fence=%.2f acquire=%.2f record=%.2f submit=%.2f present=%.2f setup=%.2f labelPrepare=%.2f map=%.2f labelDraw=%.2f gpuPrevMs=%.2f moving=%d layout=%d scene=%d labelWorkerMs=%.2f",
                    gapMs,gapMs-cpuMs,stats.wallStages[0],stats.wallStages[1],stats.wallStages[2],stats.wallStages[3],stats.wallStages[4],
                    recordParts[0],recordParts[1],recordParts[2],recordParts[3],lastGpuMs_,cameraChanged?1:0,layoutNames?1:0,sceneChanged?1:0,
                    stats.labels.layoutWorkerMs);}}
        lastPresentAt_=presentedAt;}
    // Purpose: automatically deliver a correlated slow-frame breakdown through the existing bounded uploader.
    // Invocation: successful presentation only, including the caller's fade-only early-continue path.
    // Contract: numeric timing data only; no new thread, timer, permission, endpoint or per-frame log.
    // Verification: review both callers and report reset; delivery uses the already observed diag sink.
    ++recordSamples_;
    commandCounts_[0] += stats.pushes; commandCounts_[1] += stats.scissors; commandCounts_[2] += stats.commandsSkipped;
    commandCounts_[3] += stats.labels.descriptorBinds; commandCounts_[4] += stats.labels.pushes; commandCounts_[5] += stats.labels.commandsSkipped;
    if (stats.wallStages[2] >= worstRecordMs_) {
        worstRecordMs_ = stats.wallStages[2];
        worstRecordParts_ = recordParts;
        worstBuildingWork_ = buildingWork;
        worstRecordLayout_ = layoutNames;
    }
    const auto reportAt = std::chrono::steady_clock::now();
    if (reportAt - lastRecordReport_ >= std::chrono::seconds(1)) {
        diag::log("vk record breakdown samples=%zu worstMs=%.2f setupMs=%.2f labelPrepareMs=%.2f mapMs=%.2f labelDrawEndMs=%.2f layout=%d buildingVisited=%zu buildingTotal=%zu",
                  recordSamples_, worstRecordMs_, worstRecordParts_[0], worstRecordParts_[1],
                  worstRecordParts_[2], worstRecordParts_[3], worstRecordLayout_ ? 1 : 0,
                  worstBuildingWork_[0], worstBuildingWork_[1]);
        if (!startToScreen_.empty()) {
            const auto part = [](std::vector<double>& v, double p) { if (v.empty()) return 0.0; std::sort(v.begin(), v.end()); return v[std::size_t(p * double(v.size() - 1))]; };
            diag::log("on screen after ms start p50=%.1f p90=%.1f finger p50=%.1f p90=%.1f pictures=%zu with finger=%zu", part(startToScreen_, 0.5), part(startToScreen_, 0.9),
                      part(fingerToScreen_, 0.5), part(fingerToScreen_, 0.9), startToScreen_.size(), fingerToScreen_.size());
            startToScreen_.clear(); fingerToScreen_.clear();
        }
        // Command totals for this second (issued vs identical repeats skipped), map pass then label pass.
        diag::log("vk commands per second map pushes=%zu scissors=%zu skipped=%zu labels binds=%zu pushes=%zu skipped=%zu",
                  commandCounts_[0], commandCounts_[1], commandCounts_[2], commandCounts_[3], commandCounts_[4], commandCounts_[5]);
        if (gpuSamples_) diag::log("vk gpu frame ms samples=%zu max=%.2f avg=%.2f", gpuSamples_, gpuMsMax_, gpuMsSum_ / gpuSamples_);
        if (gpuSamples_) {
            const auto& g = gpuRanges_; const auto& c = cpuRanges_;
            diag::log("vk pictures by ms (2 4 8 11.1 16.7 22.2 33.3 more) gpu=%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu cpu=%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu",
                      g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
            gpuRanges_.fill(0); cpuRanges_.fill(0);
        }
        if (!slowPictures_.empty()) {
            const double n = double(std::max<std::size_t>(goodPictures_, 1));
            diag::log("vk slow pictures=%zu good=%zu good average gpu=%.2f setup=%.2f label=%.2f map=%.2f draw=%.2f tiles=%.0f batches=%.0f vertices=%.0f solid=%.0f models=%.0f letters=%.0f letterBytes=%.0f fading=%.1f",
                      slowPictures_.size(), goodPictures_, goodSum_.gpu / n, goodSum_.parts[0] / n, goodSum_.parts[1] / n, goodSum_.parts[2] / n, goodSum_.parts[3] / n, goodSum_.tiles / n,
                      goodSum_.batches / n, goodSum_.vertices / n, goodSum_.solid / n, goodSum_.models / n, goodSum_.letters / n, goodSum_.letterBytes / n, goodSum_.fading / n);
            for (const Picture& p : slowPictures_)
                diag::log("vk slow picture gpu=%.2f setup=%.2f label=%.2f map=%.2f draw=%.2f tiles=%zu batches=%zu vertices=%zu solid=%zu models=%zu letters=%zu letterBytes=%zu fading=%zu zoom=%.2f moving=%d layout=%d scene=%d idleBeforeMs=%.1f",
                          p.gpu, p.parts[0], p.parts[1], p.parts[2], p.parts[3], p.tiles, p.batches, p.vertices, p.solid, p.models, p.letters, p.letterBytes, p.fading, p.zoom, p.moving ? 1 : 0, p.layout ? 1 : 0, p.scene ? 1 : 0, p.gapMs);
        }
        slowPictures_.clear(); goodSum_ = {}; goodPictures_ = 0;
        gpuSamples_ = 0; gpuMsMax_ = gpuMsSum_ = 0;
        // Road style consistency for this second: frames that drew base/road tiles with more than one style zoom.
        if (styleFrames_) diag::log("map road styles frames=%zu mixed=%zu frame zoom=%d style zoom=%d",
                                    styleFrames_, styleMixedFrames_, lastFrameZoom_, styleZoom);
        styleFrames_ = styleMixedFrames_ = 0;
        if (emptyRoadDraws_) diag::log("raised roads empty draws=%zu first=%d/%u/%u picked style zoom=%d frame zoom=%d",
                                       emptyRoadDraws_, int(emptyRoadKey_.z), emptyRoadKey_.x, emptyRoadKey_.y, emptyRoadPicked_,
                                       emptyRoadFrame_);
        emptyRoadDraws_ = 0;
        commandCounts_.fill(0);
        recordSamples_ = 0;
        worstRecordMs_ = 0;
        worstRecordParts_.fill(0);
        lastRecordReport_ = reportAt;
    }
    // First-visible label cost receipts are emitted only after the actual successful presentation.
    labels_->presented();tileFades_.presented();
    // Commit style history only after successful presentation, alongside TileFades. Retry/recreate/failed frames never become the old picture.
    for (const auto& l : live_) if (!l.held) {
        l.tile->shownStyle = l.prepared; l.tile->shownStyleKey = l.styleKey;
        l.tile->shownStyleAt = l.styleAt; l.tile->fadeStyleKey = l.fadeStyleKey;
    }
    const auto activeFades=tileFades_.active()+labels_->activeCount();fades_.peak=std::max(fades_.peak,std::uint64_t(activeFades));
    if(completedTiles)diag::log("tile shown count=%zu fadeMs=500",completedTiles);
    const bool countersChanged=fades_.shows!=loggedFades_.shows||fades_.hides!=loggedFades_.hides||fades_.tiles!=loggedFades_.tiles||
        fades_.zoomCuts!=loggedFades_.zoomCuts||fades_.peak!=loggedFades_.peak;
    const bool logFades=(!fading()&&fadeWasActive_)||((countersChanged||selectionChanged)&&clock_.now-fadeLogAt_>=1);   // was on nearly every picture, 27 lines a second
    if(logFades){fadeLogAt_=clock_.now;
        diag::log("fade session shows=%llu hides=%llu tiles=%llu zoomCuts=%llu peak=%llu midLabels=%llu midTiles=%llu active=%zu showMs=400 hideMs=400 tileMs=500",
            (unsigned long long)fades_.shows,(unsigned long long)fades_.hides,(unsigned long long)fades_.tiles,
            (unsigned long long)fades_.zoomCuts,(unsigned long long)fades_.peak,(unsigned long long)fades_.midLabels,(unsigned long long)fades_.midTiles,activeFades);
        loggedFades_=fades_;}
    fadeWasActive_=fading();
    // Purpose: prove same-generation HOME/resume reused the actual presented GPU resources, without an upload.
    // Invocation: once per attached Surface after a successful frame. Contract: deduplicated IDs, existing auto-upload,
    // no per-frame/per-tile logging. Verification: startup cache checks require both exact start-source identities.
    if(retainedPresentation_&&stats.vertices>0){
        std::set<TileId> reported;
        for(const auto& item:items)if(hasTile(item.id)&&reported.insert(item.id).second)
            diag::log("vk retained tile %d/%u/%u %s source=gpu revision=%llu",item.id.key.z,item.id.key.x,item.id.key.y,
                kMeshLayerNames[item.id.layer],static_cast<unsigned long long>(item.id.revision));
        retainedPresentation_=false;
    }
    // CI checks for this line (core-app.yml): newly uploaded tiles reached the screen. At most once per second.
    const auto now = std::chrono::steady_clock::now();
    if (newTileSincePresent_ && stats.vertices > 0 && now - lastPresentLog_ >= std::chrono::seconds(1)) {
        newTileSincePresent_ = false;
        lastPresentLog_ = now;
        justPresentedScene_ = true;
        diag::log("frame presented with scene vertices=%zu batches=%zu tiles=%zu extent=%ux%u", stats.vertices, stats.batches,
                  stats.tiles, extent_.width, extent_.height);
    }
    return Result::Presented;
}
}  // namespace iosmaps::core
