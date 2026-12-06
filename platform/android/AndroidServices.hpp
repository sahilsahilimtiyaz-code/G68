#pragma once

#include "engine/core/PlatformServices.hpp"
#include <android/asset_manager.h>
#include <android/native_window.h>
#include <string>

namespace g68 {

class AndroidServices final : public PlatformServices {
public:
    AndroidServices(AAssetManager* assets, std::string internalDataPath);

    void setWindow(ANativeWindow* window) noexcept { m_window = window; }
    ANativeWindow* window() const noexcept { return m_window; }

    bool readBinaryAsset(const std::string& relativePath, std::vector<u8>& outBytes) const override;
    bool readCacheFile(const std::string& filename, std::vector<u8>& outBytes) const override;
    bool writeCacheFile(const std::string& filename, const u8* data, size_t size) const override;

    std::vector<const char*> getRequiredVulkanExtensions() const override;
    bool createVulkanSurface(VkInstance_T* instance, VkSurfaceKHR_T** outSurface) const override;

    Extent2D getWindowExtent() const override;
    void logInfo(const char* tag, const char* fmt, ...) const override;
    void logError(const char* tag, const char* fmt, ...) const override;

private:
    AAssetManager* m_assets = nullptr;
    std::string m_internalDataPath;
    ANativeWindow* m_window = nullptr;
};

} // namespace g68
