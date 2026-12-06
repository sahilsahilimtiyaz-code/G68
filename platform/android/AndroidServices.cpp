#include "platform/android/AndroidServices.hpp"

#include <volk.h>
#include <android/log.h>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace g68 {

AndroidServices::AndroidServices(AAssetManager* assets, std::string internalDataPath)
    : m_assets(assets), m_internalDataPath(std::move(internalDataPath)) {}

bool AndroidServices::readBinaryAsset(const std::string& relativePath, std::vector<u8>& outBytes) const {
    if (!m_assets) {
        return false;
    }
    AAsset* asset = AAssetManager_open(m_assets, relativePath.c_str(), AASSET_MODE_BUFFER);
    if (!asset) {
        return false;
    }
    const off_t length = AAsset_getLength(asset);
    if (length <= 0) {
        AAsset_close(asset);
        return false;
    }
    outBytes.resize(static_cast<size_t>(length));
    const int readBytes = AAsset_read(asset, outBytes.data(), static_cast<size_t>(length));
    AAsset_close(asset);
    return readBytes == length;
}

bool AndroidServices::readCacheFile(const std::string& filename, std::vector<u8>& outBytes) const {
    if (m_internalDataPath.empty()) {
        return false;
    }
    const std::filesystem::path fullPath = std::filesystem::path(m_internalDataPath) / filename;
    std::ifstream file(fullPath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }
    const std::streamsize size = file.tellg();
    if (size <= 0) {
        return false;
    }
    file.seekg(0, std::ios::beg);
    outBytes.resize(static_cast<size_t>(size));
    return static_cast<bool>(file.read(reinterpret_cast<char*>(outBytes.data()), size));
}

bool AndroidServices::writeCacheFile(const std::string& filename, const u8* data, size_t size) const {
    if (m_internalDataPath.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_internalDataPath, ec);
    const std::filesystem::path fullPath = std::filesystem::path(m_internalDataPath) / filename;
    std::ofstream file(fullPath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return file.good();
}

std::vector<const char*> AndroidServices::getRequiredVulkanExtensions() const {
    return {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };
}

bool AndroidServices::createVulkanSurface(VkInstance_T* instance, VkSurfaceKHR_T** outSurface) const {
    if (!m_window || !vkCreateAndroidSurfaceKHR) {
        return false;
    }
    VkAndroidSurfaceCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    info.window = m_window;
    return vkCreateAndroidSurfaceKHR(instance, &info, nullptr, outSurface) == VK_SUCCESS;
}

Extent2D AndroidServices::getWindowExtent() const {
    if (!m_window) {
        return {1280, 720};
    }
    const int32_t w = ANativeWindow_getWidth(m_window);
    const int32_t h = ANativeWindow_getHeight(m_window);
    return {static_cast<u32>(w > 0 ? w : 1), static_cast<u32>(h > 0 ? h : 1)};
}

void AndroidServices::logInfo(const char* tag, const char* fmt, ...) const {
    va_list args;
    va_start(args, fmt);
    __android_log_vprint(ANDROID_LOG_INFO, tag, fmt, args);
    va_end(args);
}

void AndroidServices::logError(const char* tag, const char* fmt, ...) const {
    va_list args;
    va_start(args, fmt);
    __android_log_vprint(ANDROID_LOG_ERROR, tag, fmt, args);
    va_end(args);
}

} // namespace g68
