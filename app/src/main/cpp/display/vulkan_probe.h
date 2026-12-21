#pragma once

#include <cstdint>
#include <string>

namespace vine::display {

/** What a quick Vulkan check found on this device. */
struct VulkanProbe {
    bool usable = false;       // the loader works and a GPU can present to an Android window
    uint32_t api_version = 0;  // packed VK_MAKE_VERSION of the chosen GPU
    std::string device;        // marketing name of the GPU
    std::string note;          // why it is not usable, or empty
};

/** Loads libvulkan.so and looks for a GPU with a graphics queue and VK_KHR_swapchain, cheap and safe from any thread. */
VulkanProbe probe_vulkan();

/** "1.3" style text for a packed Vulkan version. */
std::string vulkan_version_text(uint32_t packed);

}  // namespace vine::display
