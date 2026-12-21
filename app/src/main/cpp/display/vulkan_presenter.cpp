// Vulkan presenter: persistent double-buffered command buffers + staging, blit to swapchain, damage-aware uploads.

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR 1

#include "../utils/vine_log.h"
#include "presenter.h"
#include "vulkan_probe.h"

#include <cstring>
#include <dlfcn.h>
#include <vector>
#include <vulkan/vulkan.h>

namespace vine::display {

namespace {

// Allow up to 200 ms for a fence before giving up on a frame; 25 consecutive timeouts = fallback
constexpr uint64_t kFenceTimeoutNs    = 200ull * 1000 * 1000;
constexpr uint64_t kAcquireTimeoutNs  = 100ull * 1000 * 1000;
constexpr int      kMaxFenceTimeouts  = 25;
// Check surface extent every 15 frames (~250 ms at 60 fps) instead of 45
constexpr int      kExtentCheckInterval = 15;
constexpr uint32_t kUndefinedExtent   = 0xFFFFFFFFu;

// Number of in-flight frames (double-buffered: CPU fills N+1 while GPU works on N)
constexpr uint32_t kInflight = 2;

#define VINE_VK_INSTANCE_FUNCS(X)          \
    X(DestroyInstance)                     \
    X(EnumeratePhysicalDevices)            \
    X(GetPhysicalDeviceProperties)         \
    X(GetPhysicalDeviceQueueFamilyProperties) \
    X(GetPhysicalDeviceMemoryProperties)   \
    X(GetPhysicalDeviceFormatProperties)   \
    X(EnumerateDeviceExtensionProperties)  \
    X(CreateDevice)                        \
    X(GetDeviceProcAddr)                   \
    X(DestroySurfaceKHR)                   \
    X(GetPhysicalDeviceSurfaceSupportKHR)  \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(GetPhysicalDeviceSurfaceFormatsKHR)  \
    X(GetPhysicalDeviceSurfacePresentModesKHR) \
    X(CreateAndroidSurfaceKHR)

#define VINE_VK_DEVICE_FUNCS(X) \
    X(DestroyDevice)            \
    X(GetDeviceQueue)           \
    X(DeviceWaitIdle)           \
    X(CreateCommandPool)        \
    X(DestroyCommandPool)       \
    X(AllocateCommandBuffers)   \
    X(ResetCommandBuffer)       \
    X(BeginCommandBuffer)       \
    X(EndCommandBuffer)         \
    X(CmdPipelineBarrier)       \
    X(CmdCopyBufferToImage)     \
    X(CmdBlitImage)             \
    X(CreateFence)              \
    X(DestroyFence)             \
    X(WaitForFences)            \
    X(ResetFences)              \
    X(CreateSemaphore)          \
    X(DestroySemaphore)         \
    X(QueueSubmit)              \
    X(QueueWaitIdle)            \
    X(CreateSwapchainKHR)       \
    X(DestroySwapchainKHR)      \
    X(GetSwapchainImagesKHR)    \
    X(AcquireNextImageKHR)      \
    X(QueuePresentKHR)          \
    X(CreateImage)              \
    X(DestroyImage)             \
    X(GetImageMemoryRequirements) \
    X(BindImageMemory)          \
    X(CreateBuffer)             \
    X(DestroyBuffer)            \
    X(GetBufferMemoryRequirements) \
    X(BindBufferMemory)         \
    X(AllocateMemory)           \
    X(FreeMemory)               \
    X(MapMemory)                \
    X(UnmapMemory)

class VkApi {
public:
    ~VkApi() { close(); }

    bool open(std::string* error) {
        if (lib_) return true;
        lib_ = dlopen("libvulkan.so", RTLD_LAZY | RTLD_LOCAL);
        if (!lib_) {
            if (error) *error = "libvulkan.so is not available";
            return false;
        }
        GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib_, "vkGetInstanceProcAddr"));
        if (!GetInstanceProcAddr) {
            if (error) *error = "vkGetInstanceProcAddr is missing";
            close();
            return false;
        }
        CreateInstance = reinterpret_cast<PFN_vkCreateInstance>(GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
        EnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            GetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
        if (!CreateInstance || !EnumerateInstanceExtensionProperties) {
            if (error) *error = "the Vulkan loader has no global entry points";
            close();
            return false;
        }
        return true;
    }

    // The library stays loaded on purpose: closing libvulkan.so crashes some drivers.
    void close() { lib_ = nullptr; }

    bool load_instance(VkInstance instance, std::string* error) {
        const char* missing = nullptr;
#define VINE_LOAD(name) \
    name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(instance, "vk" #name)); \
    if (!name && !missing) missing = "vk" #name;
        VINE_VK_INSTANCE_FUNCS(VINE_LOAD)
#undef VINE_LOAD
        if (missing && error) *error = std::string("missing ") + missing;
        return missing == nullptr;
    }

    bool load_device(VkDevice device, std::string* error) {
        const char* missing = nullptr;
#define VINE_LOAD(name) \
    name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name)); \
    if (!name && !missing) missing = "vk" #name;
        VINE_VK_DEVICE_FUNCS(VINE_LOAD)
#undef VINE_LOAD
        if (missing && error) *error = std::string("missing ") + missing;
        return missing == nullptr;
    }

    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance CreateInstance = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;

#define VINE_DECLARE(name) PFN_vk##name name = nullptr;
    VINE_VK_INSTANCE_FUNCS(VINE_DECLARE)
    VINE_VK_DEVICE_FUNCS(VINE_DECLARE)
#undef VINE_DECLARE

private:
    void* lib_ = nullptr;
};

static std::string result_text(const char* what, VkResult result) {
    return std::string(what) + " failed (" + std::to_string(static_cast<int>(result)) + ")";
}

static bool is_lost_result(VkResult r) {
    return r == VK_ERROR_DEVICE_LOST || r == VK_ERROR_SURFACE_LOST_KHR || r == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
}

static bool has_instance_extension(const VkApi& api, const char* name) {
    uint32_t count = 0;
    if (api.EnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS || count == 0) return false;
    std::vector<VkExtensionProperties> props(count);
    if (api.EnumerateInstanceExtensionProperties(nullptr, &count, props.data()) != VK_SUCCESS) return false;
    for (const auto& p : props)
        if (strcmp(p.extensionName, name) == 0) return true;
    return false;
}

static bool has_device_extension(const VkApi& api, VkPhysicalDevice device, const char* name) {
    uint32_t count = 0;
    if (api.EnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS || count == 0) return false;
    std::vector<VkExtensionProperties> props(count);
    if (api.EnumerateDeviceExtensionProperties(device, nullptr, &count, props.data()) != VK_SUCCESS) return false;
    for (const auto& p : props)
        if (strcmp(p.extensionName, name) == 0) return true;
    return false;
}

static bool create_instance(VkApi& api, VkInstance* out, std::string* error) {
    if (!has_instance_extension(api, VK_KHR_SURFACE_EXTENSION_NAME) ||
        !has_instance_extension(api, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
        if (error) *error = "the surface extensions are missing";
        return false;
    }
    const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "VineOS";
    app.pEngineName = "VineOS display";
    app.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = 2;
    info.ppEnabledExtensionNames = extensions;
    const VkResult r = api.CreateInstance(&info, nullptr, out);
    if (r != VK_SUCCESS) {
        if (error) *error = result_text("vkCreateInstance", r);
        return false;
    }
    return api.load_instance(*out, error);
}

static int find_queue_family(const VkApi& api, VkPhysicalDevice device, VkSurfaceKHR surface) {
    uint32_t count = 0;
    api.GetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    api.GetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    for (uint32_t i = 0; i < count; ++i) {
        if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
        if (surface != VK_NULL_HANDLE) {
            VkBool32 can_present = VK_FALSE;
            if (api.GetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &can_present) != VK_SUCCESS || !can_present) continue;
        }
        return static_cast<int>(i);
    }
    return -1;
}

// ── per-frame resources for double-buffering ──────────────────────────────────
struct FrameSlot {
    VkCommandBuffer cmd  = VK_NULL_HANDLE;
    VkFence         fence = VK_NULL_HANDLE;
    VkSemaphore     image_available = VK_NULL_HANDLE;
    bool            fence_pending = false; // true after QueueSubmit, before WaitForFences
    // Per-slot staging buffer: a second frame must never overwrite staging while
    // the GPU copy submitted from the other slot is still reading it.
    VkBuffer        staging = VK_NULL_HANDLE;
    VkDeviceMemory  staging_memory = VK_NULL_HANDLE;
    void*           staging_ptr = nullptr;
};

class VulkanPresenter final : public Presenter {
public:
    ~VulkanPresenter() override { detach(); }

    PresenterKind kind() const override { return PresenterKind::Vulkan; }

    bool attach(ANativeWindow* window, std::string* error) override {
        detach();
        const bool ok = build_device(window, error);
        if (!ok) detach();
        return ok;
    }

    void detach() override {
        if (device_ && api_.DeviceWaitIdle) api_.DeviceWaitIdle(device_);
        destroy_texture();
        destroy_swapchain();
        if (device_) {
            for (auto& slot : slots_) {
                if (slot.fence)           api_.DestroyFence(device_, slot.fence, nullptr);
                if (slot.image_available) api_.DestroySemaphore(device_, slot.image_available, nullptr);
            }
            if (pool_) api_.DestroyCommandPool(device_, pool_, nullptr);
            api_.DestroyDevice(device_, nullptr);
        }
        if (instance_) {
            if (surface_) api_.DestroySurfaceKHR(instance_, surface_, nullptr);
            api_.DestroyInstance(instance_, nullptr);
        }
        for (auto& slot : slots_) slot = FrameSlot{};
        pool_    = VK_NULL_HANDLE;
        device_  = VK_NULL_HANDLE;
        surface_ = VK_NULL_HANDLE;
        instance_ = VK_NULL_HANDLE;
        physical_ = VK_NULL_HANDLE;
        queue_   = VK_NULL_HANDLE;
        if (window_) ANativeWindow_release(window_);
        window_ = nullptr;
        frame_index_ = 0;
        api_.close();
    }

    Result present(VineFbReader& reader, const FrameInfo& hdr, FrameInfo* got) override {
        if (!device_) return Result::Failed;
        if (hdr.width == 0 || hdr.height == 0) return Result::NoFrame;
        if (hdr.width > max_dimension_ || hdr.height > max_dimension_) {
            VINE_LOGW("display: guest frame %ux%u exceeds GPU limit %u", hdr.width, hdr.height, max_dimension_);
            return Result::Failed;
        }

        // ── select which in-flight slot to use ───────────────────────────────
        const uint32_t slot_idx = frame_index_ % kInflight;
        FrameSlot& slot = slots_[slot_idx];

        // Only wait on the fence if that slot is actually in flight
        if (slot.fence_pending) {
            VkResult r = api_.WaitForFences(device_, 1, &slot.fence, VK_TRUE, kFenceTimeoutNs);
            if (r == VK_TIMEOUT) return ++fence_timeouts_ >= kMaxFenceTimeouts ? Result::Lost : Result::NoFrame;
            fence_timeouts_ = 0;
            if (is_lost_result(r)) return Result::Lost;
            if (r != VK_SUCCESS) {
                VINE_LOGW("display: %s", result_text("vkWaitForFences", r).c_str());
                return Result::Failed;
            }
            slot.fence_pending = false;
        } else {
            fence_timeouts_ = 0;
        }

        // ── swapchain management ──────────────────────────────────────────────
        if (!swapchain_stale_ && swapchain_ != VK_NULL_HANDLE && ++frames_since_check_ >= kExtentCheckInterval) check_extent();
        if (swapchain_stale_) destroy_swapchain();
        if (swapchain_ == VK_NULL_HANDLE) {
            const SwapchainState state = create_swapchain({hdr.width, hdr.height});
            if (state == SwapchainState::Hidden) return Result::NoFrame;
            if (state == SwapchainState::Lost)   return Result::Lost;
            if (state == SwapchainState::Error)  return Result::Failed;
        }
        if (hdr.width != tex_width_ || hdr.height != tex_height_) {
            if (!create_texture(hdr.width, hdr.height)) return Result::Failed;
        }

        // ── copy frame into the persistently-mapped staging buffer ────────────
        // Use damage rect if available to minimise the CPU-side copy
        DamageRect dmg{};
        const bool have_damage = (last_presented_seq_ != 0) &&
                                 damage_since(reader.base_ptr(), last_presented_seq_, hdr.frame_seq, &dmg);

        FrameInfo frame;
        bool copied = false;
        if (have_damage && !dmg.empty()) {
            const uint32_t dmg_w = dmg.x1 - dmg.x0;
            copied = reader.copy_rect(static_cast<uint8_t*>(slot.staging_ptr),
                                      static_cast<size_t>(dmg_w) * 4,
                                      dmg.x0, dmg.y0, dmg.x1, dmg.y1, &frame);
        } else {
            copied = reader.copy_frame(static_cast<uint8_t*>(slot.staging_ptr),
                                       static_cast<size_t>(tex_width_) * 4, tex_height_, &frame);
            dmg = DamageRect{0, 0, tex_width_, tex_height_};  // full frame
        }
        if (!copied) return Result::NoFrame;
        if (frame.width != tex_width_ || frame.height != tex_height_) return Result::NoFrame;

        // ── acquire swapchain image ───────────────────────────────────────────
        uint32_t image_index = 0;
        VkResult r = api_.AcquireNextImageKHR(device_, swapchain_, kAcquireTimeoutNs,
                                              slot.image_available, VK_NULL_HANDLE, &image_index);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) { swapchain_stale_ = true; return Result::NoFrame; }
        if (is_lost_result(r)) return Result::Lost;
        if (r == VK_TIMEOUT || r == VK_NOT_READY) return Result::NoFrame;
        if (r == VK_SUBOPTIMAL_KHR) { frames_since_check_ = kExtentCheckInterval; }
        else if (r != VK_SUCCESS) {
            VINE_LOGW("display: %s", result_text("vkAcquireNextImageKHR", r).c_str());
            return Result::Failed;
        }
        if (image_index >= images_.size()) return Result::Failed;

        const VkResult submitted = record_and_submit(slot, image_index, dmg, have_damage);
        if (submitted != VK_SUCCESS) return is_lost_result(submitted) ? Result::Lost : Result::Failed;

        VkPresentInfoKHR present_info{};
        present_info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present_info.waitSemaphoreCount = 1;
        present_info.pWaitSemaphores = &render_done_[image_index];
        present_info.swapchainCount = 1;
        present_info.pSwapchains = &swapchain_;
        present_info.pImageIndices = &image_index;
        r = api_.QueuePresentKHR(queue_, &present_info);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) { swapchain_stale_ = true; return Result::NoFrame; }
        if (is_lost_result(r)) return Result::Lost;
        if (r == VK_SUBOPTIMAL_KHR) { frames_since_check_ = kExtentCheckInterval; }
        else if (r != VK_SUCCESS) {
            VINE_LOGW("display: %s", result_text("vkQueuePresentKHR", r).c_str());
            return Result::Failed;
        }

        last_presented_seq_ = frame.frame_seq;
        ++frame_index_;
        if (got) *got = frame;
        return Result::Shown;
    }

private:
    enum class SwapchainState { Ready, Hidden, Error, Lost };

    struct Size { uint32_t width; uint32_t height; };

    bool build_device(ANativeWindow* window, std::string* error) {
        if (!api_.open(error)) return false;
        if (!create_instance(api_, &instance_, error)) return false;

        window_ = window;
        ANativeWindow_acquire(window_);
        VkAndroidSurfaceCreateInfoKHR surface_info{};
        surface_info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        surface_info.window = window_;
        VkResult r = api_.CreateAndroidSurfaceKHR(instance_, &surface_info, nullptr, &surface_);
        if (r != VK_SUCCESS) {
            if (error) *error = result_text("vkCreateAndroidSurfaceKHR", r);
            return false;
        }

        if (!pick_gpu(error)) return false;

        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue_info{};
        queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_info.queueFamilyIndex = queue_family_;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        const char* device_extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo device_info{};
        device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        device_info.enabledExtensionCount = 1;
        device_info.ppEnabledExtensionNames = device_extensions;
        r = api_.CreateDevice(physical_, &device_info, nullptr, &device_);
        if (r != VK_SUCCESS) {
            if (error) *error = result_text("vkCreateDevice", r);
            return false;
        }
        if (!api_.load_device(device_, error)) return false;
        api_.GetDeviceQueue(device_, queue_family_, 0, &queue_);

        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool_info.queueFamilyIndex = queue_family_;
        r = api_.CreateCommandPool(device_, &pool_info, nullptr, &pool_);
        if (r != VK_SUCCESS) {
            if (error) *error = result_text("vkCreateCommandPool", r);
            return false;
        }

        // Allocate kInflight command buffers at once
        VkCommandBuffer cmds[kInflight]{};
        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = pool_;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = kInflight;
        r = api_.AllocateCommandBuffers(device_, &alloc, cmds);
        if (r != VK_SUCCESS) {
            if (error) *error = result_text("vkAllocateCommandBuffers", r);
            return false;
        }

        for (uint32_t i = 0; i < kInflight; ++i) {
            slots_[i].cmd = cmds[i];
            VkFenceCreateInfo fence_info{};
            fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT; // pre-signaled so first wait returns immediately
            r = api_.CreateFence(device_, &fence_info, nullptr, &slots_[i].fence);
            if (r != VK_SUCCESS) {
                if (error) *error = result_text("vkCreateFence", r);
                return false;
            }
            VkSemaphoreCreateInfo sem_info{};
            sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            r = api_.CreateSemaphore(device_, &sem_info, nullptr, &slots_[i].image_available);
            if (r != VK_SUCCESS) {
                if (error) *error = result_text("vkCreateSemaphore (image_available)", r);
                return false;
            }
        }

        return pick_surface_format(error);
    }

    bool pick_gpu(std::string* error) {
        uint32_t count = 0;
        api_.EnumeratePhysicalDevices(instance_, &count, nullptr);
        if (count == 0) { if (error) *error = "no Vulkan GPU"; return false; }
        std::vector<VkPhysicalDevice> devices(count);
        api_.EnumeratePhysicalDevices(instance_, &count, devices.data());
        for (VkPhysicalDevice device : devices) {
            if (!has_device_extension(api_, device, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
            const int family = find_queue_family(api_, device, surface_);
            if (family < 0) continue;
            physical_ = device;
            queue_family_ = static_cast<uint32_t>(family);
            VkPhysicalDeviceProperties props;
            api_.GetPhysicalDeviceProperties(device, &props);
            api_.GetPhysicalDeviceMemoryProperties(device, &memory_);
            max_dimension_ = props.limits.maxImageDimension2D > 0 ? props.limits.maxImageDimension2D : 4096;
            VINE_LOGI("display: Vulkan GPU %s, API %s", props.deviceName, vulkan_version_text(props.apiVersion).c_str());
            return true;
        }
        if (error) *error = "no GPU can present to this window";
        return false;
    }

    bool pick_surface_format(std::string* error) {
        VkFormatProperties source_props;
        api_.GetPhysicalDeviceFormatProperties(physical_, kTextureFormat, &source_props);
        const VkFormatFeatureFlags source_needs = VK_FORMAT_FEATURE_BLIT_SRC_BIT;
        if ((source_props.optimalTilingFeatures & source_needs) != source_needs) {
            if (error) *error = "the GPU cannot blit from RGBA8 images";
            return false;
        }
        filter_ = (source_props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
                      ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;

        uint32_t count = 0;
        api_.GetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(count);
        if (count > 0) api_.GetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data());

        const VkFormat preferred[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM};
        for (VkFormat want : preferred) {
            for (const auto& f : formats) {
                if (f.format != want || f.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
                VkFormatProperties props;
                api_.GetPhysicalDeviceFormatProperties(physical_, f.format, &props);
                if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) continue;
                format_ = f.format;
                color_space_ = f.colorSpace;
                return true;
            }
        }
        if (error) *error = "no 8-bit swapchain format that can be blitted to";
        return false;
    }

    // Returns the best available present mode: MAILBOX (lowest latency) → FIFO (guaranteed)
    VkPresentModeKHR choose_present_mode() const {
        uint32_t count = 0;
        if (!api_.GetPhysicalDeviceSurfacePresentModesKHR ||
            api_.GetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &count, nullptr) != VK_SUCCESS || count == 0)
            return VK_PRESENT_MODE_FIFO_KHR;
        std::vector<VkPresentModeKHR> modes(count);
        api_.GetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &count, modes.data());
        for (auto m : modes)
            if (m == VK_PRESENT_MODE_MAILBOX_KHR) return m;
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    SwapchainState create_swapchain(Size guest) {
        VkSurfaceCapabilitiesKHR caps;
        VkResult r = api_.GetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps);
        if (r != VK_SUCCESS) {
            VINE_LOGW("display: %s", result_text("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", r).c_str());
            return is_lost_result(r) ? SwapchainState::Lost : SwapchainState::Error;
        }
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            VINE_LOGW("display: swapchain cannot be a transfer target");
            return SwapchainState::Error;
        }
        const Extent extent = choose_swap_extent(
            {caps.currentExtent.width, caps.currentExtent.height},
            {guest.width, guest.height},
            {caps.minImageExtent.width, caps.minImageExtent.height},
            {caps.maxImageExtent.width, caps.maxImageExtent.height});
        if (extent.width == 0 || extent.height == 0) return SwapchainState::Hidden;

        const VkSurfaceTransformFlagBitsKHR transform =
            (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
        VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if (!(caps.supportedCompositeAlpha & alpha)) {
            alpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
                        ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR : VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        }

        const VkPresentModeKHR present_mode = choose_present_mode();

        VkSwapchainCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        info.surface = surface_;
        info.minImageCount = choose_image_count(caps.minImageCount, caps.maxImageCount);
        info.imageFormat = format_;
        info.imageColorSpace = color_space_;
        info.imageExtent = {extent.width, extent.height};
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = transform;
        info.compositeAlpha = alpha;
        info.presentMode = present_mode;
        info.clipped = VK_TRUE;
        r = api_.CreateSwapchainKHR(device_, &info, nullptr, &swapchain_);
        if (r != VK_SUCCESS) {
            swapchain_ = VK_NULL_HANDLE;
            VINE_LOGW("display: %s", result_text("vkCreateSwapchainKHR", r).c_str());
            return is_lost_result(r) ? SwapchainState::Lost : SwapchainState::Error;
        }
        swap_extent_ = {extent.width, extent.height};
        frames_since_check_ = 0;

        uint32_t image_count = 0;
        api_.GetSwapchainImagesKHR(device_, swapchain_, &image_count, nullptr);
        if (image_count == 0) return SwapchainState::Error;
        images_.assign(image_count, VK_NULL_HANDLE);
        api_.GetSwapchainImagesKHR(device_, swapchain_, &image_count, images_.data());

        VkSemaphoreCreateInfo sem_info{};
        sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        render_done_.assign(image_count, VK_NULL_HANDLE);
        for (auto& sem : render_done_) {
            const VkResult made = api_.CreateSemaphore(device_, &sem_info, nullptr, &sem);
            if (made != VK_SUCCESS) {
                sem = VK_NULL_HANDLE;
                return is_lost_result(made) ? SwapchainState::Lost : SwapchainState::Error;
            }
        }
        VINE_LOGI("display: Vulkan swapchain %ux%u, %u images, mode=%s",
                  extent.width, extent.height, image_count,
                  present_mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "fifo");
        return SwapchainState::Ready;
    }

    void destroy_swapchain() {
        if (!device_) return;
        if (queue_ && api_.QueueWaitIdle) api_.QueueWaitIdle(queue_);
        api_.DeviceWaitIdle(device_);
        if (swapchain_) api_.DestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
        for (auto sem : render_done_) {
            if (sem) api_.DestroySemaphore(device_, sem, nullptr);
        }
        render_done_.clear();
        images_.clear();
        swapchain_stale_ = false;
    }

    void check_extent() {
        frames_since_check_ = 0;
        VkSurfaceCapabilitiesKHR caps;
        if (api_.GetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps) != VK_SUCCESS) return;
        if (caps.currentExtent.width == kUndefinedExtent || caps.currentExtent.height == kUndefinedExtent) return;
        const Size now{caps.currentExtent.width, caps.currentExtent.height};
        if (now.width == swap_extent_.width && now.height == swap_extent_.height) return;
        if (now.width == tried_extent_.width && now.height == tried_extent_.height) return;
        tried_extent_ = now;
        swapchain_stale_ = true;
    }

    int find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags wanted) const {
        for (uint32_t i = 0; i < memory_.memoryTypeCount; ++i) {
            if ((type_bits & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & wanted) == wanted)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool create_texture(uint32_t width, uint32_t height) {
        destroy_texture();
        VkImageCreateInfo image_info{};
        image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image_info.imageType = VK_IMAGE_TYPE_2D;
        image_info.format = kTextureFormat;
        image_info.extent = {width, height, 1};
        image_info.mipLevels = 1;
        image_info.arrayLayers = 1;
        image_info.samples = VK_SAMPLE_COUNT_1_BIT;
        image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkResult r = api_.CreateImage(device_, &image_info, nullptr, &texture_);
        if (r != VK_SUCCESS) {
            texture_ = VK_NULL_HANDLE;
            VINE_LOGW("display: %s for %ux%u", result_text("vkCreateImage", r).c_str(), width, height);
            return false;
        }
        VkMemoryRequirements image_req;
        api_.GetImageMemoryRequirements(device_, texture_, &image_req);
        if (!allocate(image_req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &texture_memory_)) return false;
        if (api_.BindImageMemory(device_, texture_, texture_memory_, 0) != VK_SUCCESS) return false;

        // One staging buffer per in-flight slot.
        for (auto& slot : slots_) {
            VkBufferCreateInfo buffer_info{};
            buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            buffer_info.size = static_cast<VkDeviceSize>(width) * height * 4;
            buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            r = api_.CreateBuffer(device_, &buffer_info, nullptr, &slot.staging);
            if (r != VK_SUCCESS) {
                slot.staging = VK_NULL_HANDLE;
                VINE_LOGW("display: %s", result_text("vkCreateBuffer", r).c_str());
                return false;
            }
            VkMemoryRequirements buffer_req;
            api_.GetBufferMemoryRequirements(device_, slot.staging, &buffer_req);
            const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            if (!allocate(buffer_req, host, &slot.staging_memory)) return false;
            if (api_.BindBufferMemory(device_, slot.staging, slot.staging_memory, 0) != VK_SUCCESS) return false;
            if (api_.MapMemory(device_, slot.staging_memory, 0, VK_WHOLE_SIZE, 0, &slot.staging_ptr) != VK_SUCCESS) {
                slot.staging_ptr = nullptr;
                return false;
            }
        }

        tex_width_  = width;
        tex_height_ = height;
        tex_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
        last_presented_seq_ = 0;
        return true;
    }

    bool allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags wanted, VkDeviceMemory* out) {
        const int type = find_memory_type(req.memoryTypeBits, wanted);
        if (type < 0) {
            VINE_LOGW("display: no Vulkan memory type with flags 0x%x", static_cast<unsigned>(wanted));
            return false;
        }
        VkMemoryAllocateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        info.allocationSize = req.size;
        info.memoryTypeIndex = static_cast<uint32_t>(type);
        const VkResult r = api_.AllocateMemory(device_, &info, nullptr, out);
        if (r != VK_SUCCESS) {
            *out = VK_NULL_HANDLE;
            VINE_LOGW("display: %s", result_text("vkAllocateMemory", r).c_str());
            return false;
        }
        return true;
    }

    void destroy_texture() {
        if (!device_) return;
        // Both slots share this texture; make sure no queued copy still references it.
        if (api_.DeviceWaitIdle) api_.DeviceWaitIdle(device_);
        for (auto& slot : slots_) {
            slot.fence_pending = false;
            if (slot.staging_ptr) api_.UnmapMemory(device_, slot.staging_memory);
            slot.staging_ptr = nullptr;
            if (slot.staging)        api_.DestroyBuffer(device_, slot.staging, nullptr);
            if (slot.staging_memory) api_.FreeMemory(device_, slot.staging_memory, nullptr);
            slot.staging        = VK_NULL_HANDLE;
            slot.staging_memory = VK_NULL_HANDLE;
        }
        if (texture_)        api_.DestroyImage(device_, texture_, nullptr);
        if (texture_memory_) api_.FreeMemory(device_, texture_memory_, nullptr);
        texture_        = VK_NULL_HANDLE;
        texture_memory_ = VK_NULL_HANDLE;
        tex_width_ = tex_height_ = 0;
    }

    void barrier(VkCommandBuffer cmd, VkImage image,
                 VkImageLayout from, VkImageLayout to,
                 VkAccessFlags src_access, VkAccessFlags dst_access,
                 VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = src_access;
        b.dstAccessMask = dst_access;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        api_.CmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    // Record commands into the given slot's command buffer and submit
    VkResult record_and_submit(FrameSlot& slot, uint32_t image_index,
                               const DamageRect& dmg, bool partial) {
        api_.ResetCommandBuffer(slot.cmd, 0);
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkResult r = api_.BeginCommandBuffer(slot.cmd, &begin);
        if (r != VK_SUCCESS) return r;

        const VkPipelineStageFlags transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkAccessFlags read_access = (tex_layout_ != VK_IMAGE_LAYOUT_UNDEFINED) ? VK_ACCESS_TRANSFER_READ_BIT : 0;
        barrier(slot.cmd, texture_, tex_layout_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                read_access, VK_ACCESS_TRANSFER_WRITE_BIT, transfer, transfer);

        // Copy only the damaged region from the staging buffer to the device-local texture
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        if (partial && !dmg.empty()) {
            // The rectangle was copied tightly packed at the start of this slot's staging buffer.
            copy.bufferOffset = 0;
            copy.bufferRowLength = 0;
            copy.bufferImageHeight = 0;
            copy.imageOffset = {static_cast<int32_t>(dmg.x0), static_cast<int32_t>(dmg.y0), 0};
            copy.imageExtent = {dmg.x1 - dmg.x0, dmg.y1 - dmg.y0, 1};
        } else {
            copy.bufferOffset = 0;
            copy.bufferRowLength = 0;
            copy.bufferImageHeight = 0;
            copy.imageOffset = {0, 0, 0};
            copy.imageExtent = {tex_width_, tex_height_, 1};
        }
        api_.CmdCopyBufferToImage(slot.cmd, slot.staging, texture_,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        barrier(slot.cmd, texture_,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, transfer, transfer);

        const VkImage target = images_[image_index];
        barrier(slot.cmd, target,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                0, VK_ACCESS_TRANSFER_WRITE_BIT, transfer, transfer);

        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {static_cast<int32_t>(tex_width_), static_cast<int32_t>(tex_height_), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[1] = {static_cast<int32_t>(swap_extent_.width),
                              static_cast<int32_t>(swap_extent_.height), 1};
        api_.CmdBlitImage(slot.cmd,
                          texture_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          target,   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          1, &blit, filter_);

        barrier(slot.cmd, target,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ACCESS_TRANSFER_WRITE_BIT, 0, transfer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

        r = api_.EndCommandBuffer(slot.cmd);
        if (r != VK_SUCCESS) return r;
        tex_layout_ = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &slot.image_available;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &slot.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &render_done_[image_index];

        api_.ResetFences(device_, 1, &slot.fence);
        r = api_.QueueSubmit(queue_, 1, &submit, slot.fence);
        if (r == VK_SUCCESS) slot.fence_pending = true;
        else VINE_LOGW("display: %s", result_text("vkQueueSubmit", r).c_str());
        return r;
    }

    static constexpr VkFormat kTextureFormat = VK_FORMAT_R8G8B8A8_UNORM;

    VkApi api_;
    ANativeWindow* window_ = nullptr;
    VkInstance instance_  = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_   = VK_NULL_HANDLE;
    uint32_t queue_family_ = 0;
    VkPhysicalDeviceMemoryProperties memory_{};

    VkCommandPool pool_ = VK_NULL_HANDLE;
    FrameSlot slots_[kInflight]{};
    uint64_t  frame_index_ = 0;

    VkFormat         format_      = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR  color_space_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkFilter         filter_      = VK_FILTER_LINEAR;
    VkSwapchainKHR   swapchain_   = VK_NULL_HANDLE;
    bool             swapchain_stale_ = false;
    Size             swap_extent_{0, 0};
    Size             tried_extent_{0, 0};
    int              frames_since_check_ = 0;
    int              fence_timeouts_ = 0;
    uint32_t         max_dimension_ = 4096;
    std::vector<VkImage>     images_;
    std::vector<VkSemaphore> render_done_;

    VkImage       texture_        = VK_NULL_HANDLE;
    VkDeviceMemory texture_memory_ = VK_NULL_HANDLE;
    uint32_t       tex_width_  = 0;
    uint32_t       tex_height_ = 0;
    VkImageLayout  tex_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t       last_presented_seq_ = 0;
};

// Factory lives inside the anonymous namespace so VulkanPresenter is visible.
std::unique_ptr<Presenter> make_vulkan_presenter_impl() {
    return std::make_unique<VulkanPresenter>();
}

}  // anonymous namespace

std::unique_ptr<Presenter> make_vulkan_presenter() { return make_vulkan_presenter_impl(); }

std::string vulkan_version_text(uint32_t packed) {
    return std::to_string(packed >> 22) + "." + std::to_string((packed >> 12) & 0x3ff);
}

VulkanProbe probe_vulkan() {
    VulkanProbe out;
    VkApi api;
    std::string error;
    if (!api.open(&error)) { out.note = error; return out; }
    VkInstance instance = VK_NULL_HANDLE;
    if (!create_instance(api, &instance, &error)) {
        out.note = error;
        if (instance && api.DestroyInstance) api.DestroyInstance(instance, nullptr);
        return out;
    }
    uint32_t count = 0;
    api.EnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    if (count > 0) api.EnumeratePhysicalDevices(instance, &count, devices.data());
    for (VkPhysicalDevice device : devices) {
        if (!has_device_extension(api, device, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        if (find_queue_family(api, device, VK_NULL_HANDLE) < 0) continue;
        VkPhysicalDeviceProperties props;
        api.GetPhysicalDeviceProperties(device, &props);
        out.usable = true;
        out.api_version = props.apiVersion;
        out.device = props.deviceName;
        break;
    }
    if (!out.usable) out.note = "no GPU with a graphics queue and swapchain support";
    api.DestroyInstance(instance, nullptr);
    return out;
}

}  // namespace vine::display
