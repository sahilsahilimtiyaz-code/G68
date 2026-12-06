#pragma once

#include "engine/core/PlatformServices.hpp"
#include <volk.h>
#include <GLFW/glfw3.h>
#include <string>

namespace g68 {

class DesktopServices final : public PlatformServices {
public:
    explicit DesktopServices(GLFWwindow* window, std::string assetRoot);

    bool readBinaryAsset(const std::string& relativePath, std::vector<u8>& outBytes) const override;
    bool readCacheFile(const std::string& filename, std::vector<u8>& outBytes) const override;
    bool writeCacheFile(const std::string& filename, const u8* data, size_t size) const override;

    std::vector<const char*> getRequiredVulkanExtensions() const override;
    bool createVulkanSurface(VkInstance_T* instance, VkSurfaceKHR_T** outSurface) const override;

    Extent2D getWindowExtent() const override;
    void logInfo(const char* tag, const char* fmt, ...) const override;
    void logError(const char* tag, const char* fmt, ...) const override;

private:
    GLFWwindow* m_window = nullptr;
    std::string m_assetRoot;
    std::string m_cacheDir = "./cache";
};

} // namespace g68
