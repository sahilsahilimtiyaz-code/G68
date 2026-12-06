#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/PlatformServices.hpp"
#include <volk.h>
#include <vk_mem_alloc.h>
#include <string>

namespace g68 {

class VulkanContext {
public:
    bool init(const PlatformServices& platform, bool preferDiscrete);
    void shutdown();

    VkInstance instance() const noexcept { return m_instance; }
    VkSurfaceKHR surface() const noexcept { return m_surface; }
    VkPhysicalDevice physicalDevice() const noexcept { return m_physicalDevice; }
    VkDevice device() const noexcept { return m_device; }
    VkQueue graphicsQueue() const noexcept { return m_graphicsQueue; }
    u32 graphicsQueueFamily() const noexcept { return m_graphicsQueueFamily; }
    VmaAllocator allocator() const noexcept { return m_allocator; }

    const VkPhysicalDeviceProperties& deviceProperties() const noexcept { return m_deviceProps; }
    const VkPhysicalDeviceFeatures& deviceFeatures() const noexcept { return m_deviceFeatures; }
    const char* deviceName() const noexcept { return m_deviceProps.deviceName; }
    bool supportsLazilyAllocated() const noexcept { return m_supportsLazilyAllocated; }
    bool supportsAstcLdr() const noexcept { return m_supportsAstcLdr; }
    bool validationEnabled() const noexcept { return m_validationEnabled; }

    u32 findMemoryType(u32 typeFilter, VkMemoryPropertyFlags properties) const noexcept;

private:
    const PlatformServices* m_platform = nullptr;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    u32 m_graphicsQueueFamily = 0;
    VmaAllocator m_allocator = VK_NULL_HANDLE;

    VkPhysicalDeviceProperties m_deviceProps{};
    VkPhysicalDeviceFeatures m_deviceFeatures{};
    VkPhysicalDeviceMemoryProperties m_memProps{};
    bool m_supportsLazilyAllocated = false;
    bool m_supportsAstcLdr = false;
    bool m_validationEnabled = false;
};

} // namespace g68
