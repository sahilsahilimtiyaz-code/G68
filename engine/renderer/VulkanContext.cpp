#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1

#include "engine/renderer/VulkanContext.hpp"
#include <algorithm>
#include <cstring>
#include <vector>

namespace g68 {

namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT /*types*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void* userData) {
    const auto* platform = static_cast<const PlatformServices*>(userData);
    if (!platform || !data || !data->pMessage) {
        return VK_FALSE;
    }
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        platform->logError("VulkanValidation", "%s", data->pMessage);
    } else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        platform->logInfo("VulkanValidation", "[WARN] %s", data->pMessage);
    }
    return VK_FALSE;
}

bool hasExtension(const std::vector<VkExtensionProperties>& exts, const char* name) {
    for (const auto& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

bool VulkanContext::init(const PlatformServices& platform, bool preferDiscrete) {
    m_platform = &platform;

    if (volkInitialize() != VK_SUCCESS) {
        platform.logError("VulkanContext", "volkInitialize failed (Vulkan loader missing)");
        return false;
    }

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "G68 Mobile FPS Engine";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.pEngineName = "G68";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    std::vector<const char*> extensions = platform.getRequiredVulkanExtensions();
    std::vector<const char*> layers;

#if G68_ENABLE_VALIDATION
    u32 layerCount = 0;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
    std::vector<VkLayerProperties> availLayers(layerCount);
    vkEnumerateInstanceLayerProperties(&layerCount, availLayers.data());

    bool hasValidationLayer = false;
    for (const auto& lp : availLayers) {
        if (std::strcmp(lp.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
            hasValidationLayer = true;
            break;
        }
    }

    u32 extCount = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> availExts(extCount);
    vkEnumerateInstanceExtensionProperties(nullptr, &extCount, availExts.data());

    if (hasValidationLayer && hasExtension(availExts, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        layers.push_back("VK_LAYER_KHRONOS_validation");
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        m_validationEnabled = true;
    }
#endif

    VkInstanceCreateInfo instInfo{};
    instInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instInfo.pApplicationInfo = &appInfo;
    instInfo.enabledExtensionCount = static_cast<u32>(extensions.size());
    instInfo.ppEnabledExtensionNames = extensions.data();
    instInfo.enabledLayerCount = static_cast<u32>(layers.size());
    instInfo.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

    VkDebugUtilsMessengerCreateInfoEXT debugInfo{};
    if (m_validationEnabled) {
        debugInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debugInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debugInfo.pfnUserCallback = debugCallback;
        debugInfo.pUserData = const_cast<PlatformServices*>(&platform);
        instInfo.pNext = &debugInfo;
    }

    if (vkCreateInstance(&instInfo, nullptr, &m_instance) != VK_SUCCESS) {
        platform.logError("VulkanContext", "vkCreateInstance failed");
        return false;
    }
    volkLoadInstance(m_instance);

    if (m_validationEnabled && vkCreateDebugUtilsMessengerEXT) {
        vkCreateDebugUtilsMessengerEXT(m_instance, &debugInfo, nullptr, &m_debugMessenger);
    }

    if (!platform.createVulkanSurface(m_instance, &m_surface) || m_surface == VK_NULL_HANDLE) {
        platform.logError("VulkanContext", "Failed to create VkSurfaceKHR");
        return false;
    }

    // Enumerate & score physical devices
    u32 gpuCount = 0;
    vkEnumeratePhysicalDevices(m_instance, &gpuCount, nullptr);
    if (gpuCount == 0) {
        platform.logError("VulkanContext", "No Vulkan physical devices found");
        return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpuCount);
    vkEnumeratePhysicalDevices(m_instance, &gpuCount, gpus.data());

    i64 bestScore = -1;
    u32 bestQueueFamily = 0;
    VkPhysicalDevice bestGpu = VK_NULL_HANDLE;

    for (VkPhysicalDevice gpu : gpus) {
        u32 devExtCount = 0;
        vkEnumerateDeviceExtensionProperties(gpu, nullptr, &devExtCount, nullptr);
        std::vector<VkExtensionProperties> devExts(devExtCount);
        vkEnumerateDeviceExtensionProperties(gpu, nullptr, &devExtCount, devExts.data());
        if (!hasExtension(devExts, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            continue;
        }

        u32 qfCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qfCount, nullptr);
        std::vector<VkQueueFamilyProperties> qfs(qfCount);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qfCount, qfs.data());

        i32 chosenQF = -1;
        for (u32 i = 0; i < qfCount; ++i) {
            VkBool32 presentSupport = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, m_surface, &presentSupport);
            if ((qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && presentSupport == VK_TRUE) {
                chosenQF = static_cast<i32>(i);
                break;
            }
        }
        if (chosenQF < 0) {
            continue;
        }

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);

        i64 score = 100;
        if (preferDiscrete && props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score += 10000;
        } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score += 5000;
        } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) {
            score += 500;
        }
        score += static_cast<i64>(props.limits.maxImageDimension2D / 1024);

        if (score > bestScore) {
            bestScore = score;
            bestGpu = gpu;
            bestQueueFamily = static_cast<u32>(chosenQF);
        }
    }

    if (bestGpu == VK_NULL_HANDLE) {
        platform.logError("VulkanContext", "No suitable Vulkan GPU with graphics+present+swapchain");
        return false;
    }

    m_physicalDevice = bestGpu;
    m_graphicsQueueFamily = bestQueueFamily;
    vkGetPhysicalDeviceProperties(m_physicalDevice, &m_deviceProps);
    vkGetPhysicalDeviceFeatures(m_physicalDevice, &m_deviceFeatures);
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &m_memProps);

    for (u32 i = 0; i < m_memProps.memoryTypeCount; ++i) {
        if (m_memProps.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) {
            m_supportsLazilyAllocated = true;
            break;
        }
    }

    const f32 queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = m_graphicsQueueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    VkPhysicalDeviceFeatures enabledFeatures{};
    if (m_deviceFeatures.samplerAnisotropy == VK_TRUE) {
        enabledFeatures.samplerAnisotropy = VK_TRUE;
    }
    if (m_deviceFeatures.textureCompressionASTC_LDR == VK_TRUE) {
        enabledFeatures.textureCompressionASTC_LDR = VK_TRUE;
        m_supportsAstcLdr = true;
    }

    const char* deviceExts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo devInfo{};
    devInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    devInfo.queueCreateInfoCount = 1;
    devInfo.pQueueCreateInfos = &queueInfo;
    devInfo.enabledExtensionCount = 1;
    devInfo.ppEnabledExtensionNames = deviceExts;
    devInfo.pEnabledFeatures = &enabledFeatures;

    if (vkCreateDevice(m_physicalDevice, &devInfo, nullptr, &m_device) != VK_SUCCESS) {
        platform.logError("VulkanContext", "vkCreateDevice failed");
        return false;
    }
    volkLoadDevice(m_device);
    vkGetDeviceQueue(m_device, m_graphicsQueueFamily, 0, &m_graphicsQueue);

    VmaVulkanFunctions vmaFuncs{};
    vmaFuncs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    vmaFuncs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo allocInfo{};
    allocInfo.vulkanApiVersion = VK_API_VERSION_1_1;
    allocInfo.physicalDevice = m_physicalDevice;
    allocInfo.device = m_device;
    allocInfo.instance = m_instance;
    allocInfo.pVulkanFunctions = &vmaFuncs;

    if (vmaCreateAllocator(&allocInfo, &m_allocator) != VK_SUCCESS) {
        platform.logError("VulkanContext", "vmaCreateAllocator failed");
        return false;
    }

    platform.logInfo("VulkanContext", "Initialized GPU: %s (lazyMem=%d, astc=%d, validation=%d)",
                     m_deviceProps.deviceName, m_supportsLazilyAllocated ? 1 : 0,
                     m_supportsAstcLdr ? 1 : 0, m_validationEnabled ? 1 : 0);
    return true;
}

void VulkanContext::shutdown() {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }
    if (m_allocator != VK_NULL_HANDLE) {
        vmaDestroyAllocator(m_allocator);
        m_allocator = VK_NULL_HANDLE;
    }
    if (m_device != VK_NULL_HANDLE) {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }
    if (m_surface != VK_NULL_HANDLE && m_instance != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
    if (m_debugMessenger != VK_NULL_HANDLE && m_instance != VK_NULL_HANDLE && vkDestroyDebugUtilsMessengerEXT) {
        vkDestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
        m_debugMessenger = VK_NULL_HANDLE;
    }
    if (m_instance != VK_NULL_HANDLE) {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }
}

u32 VulkanContext::findMemoryType(u32 typeFilter, VkMemoryPropertyFlags properties) const noexcept {
    for (u32 i = 0; i < m_memProps.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) &&
            (m_memProps.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return UINT32_MAX;
}

} // namespace g68
