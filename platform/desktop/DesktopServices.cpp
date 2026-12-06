#include "platform/desktop/DesktopServices.hpp"
#include <volk.h>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace g68 {

DesktopServices::DesktopServices(GLFWwindow* window, std::string assetRoot)
    : m_window(window), m_assetRoot(std::move(assetRoot)) {}

bool DesktopServices::readBinaryAsset(const std::string& relativePath, std::vector<u8>& outBytes) const {
    const std::filesystem::path fullPath = std::filesystem::path(m_assetRoot) / relativePath;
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

bool DesktopServices::readCacheFile(const std::string& filename, std::vector<u8>& outBytes) const {
    const std::filesystem::path fullPath = std::filesystem::path(m_cacheDir) / filename;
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

bool DesktopServices::writeCacheFile(const std::string& filename, const u8* data, size_t size) const {
    std::error_code ec;
    std::filesystem::create_directories(m_cacheDir, ec);
    const std::filesystem::path fullPath = std::filesystem::path(m_cacheDir) / filename;
    std::ofstream file(fullPath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return file.good();
}

std::vector<const char*> DesktopServices::getRequiredVulkanExtensions() const {
    uint32_t count = 0;
    const char** exts = glfwGetRequiredInstanceExtensions(&count);
    std::vector<const char*> result;
    if (exts && count > 0) {
        result.assign(exts, exts + count);
    }
    return result;
}

bool DesktopServices::createVulkanSurface(VkInstance_T* instance, VkSurfaceKHR_T** outSurface) const {
    if (!m_window) {
        return false;
    }
    return glfwCreateWindowSurface(instance, m_window, nullptr, outSurface) == VK_SUCCESS;
}

Extent2D DesktopServices::getWindowExtent() const {
    int w = 1280, h = 720;
    if (m_window) {
        glfwGetFramebufferSize(m_window, &w, &h);
    }
    return {static_cast<u32>(w > 0 ? w : 1), static_cast<u32>(h > 0 ? h : 1)};
}

void DesktopServices::logInfo(const char* tag, const char* fmt, ...) const {
    std::printf("[INFO][%s] ", tag);
    va_list args;
    va_start(args, fmt);
    std::vprintf(fmt, args);
    va_end(args);
    std::printf("\n");
}

void DesktopServices::logError(const char* tag, const char* fmt, ...) const {
    std::fprintf(stderr, "[ERROR][%s] ", tag);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
    std::fprintf(stderr, "\n");
}

} // namespace g68
