#pragma once

#include "engine/core/Types.hpp"
#include <string>
#include <vector>

struct VkInstance_T;
struct VkSurfaceKHR_T;

namespace g68 {

class PlatformServices {
public:
    virtual ~PlatformServices() = default;

    // Read a binary file from assets (Android AAssetManager or desktop filesystem)
    virtual bool readBinaryAsset(const std::string& relativePath, std::vector<u8>& outBytes) const = 0;

    // Read/write persistent cache file (VkPipelineCache)
    virtual bool readCacheFile(const std::string& filename, std::vector<u8>& outBytes) const = 0;
    virtual bool writeCacheFile(const std::string& filename, const u8* data, size_t size) const = 0;

    // Vulkan surface creation and required instance extensions
    virtual std::vector<const char*> getRequiredVulkanExtensions() const = 0;
    virtual bool createVulkanSurface(VkInstance_T* instance, VkSurfaceKHR_T** outSurface) const = 0;

    virtual Extent2D getWindowExtent() const = 0;
    virtual void logInfo(const char* tag, const char* fmt, ...) const = 0;
    virtual void logError(const char* tag, const char* fmt, ...) const = 0;
};

} // namespace g68
