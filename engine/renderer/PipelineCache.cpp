#include "engine/renderer/PipelineCache.hpp"
#include <vector>

namespace g68 {

bool PipelineCache::load(VkDevice device, const PlatformServices& platform, const std::string& filename) {
    std::vector<u8> bytes;
    const bool loaded = platform.readCacheFile(filename, bytes);

    VkPipelineCacheCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    if (loaded && !bytes.empty()) {
        info.initialDataSize = bytes.size();
        info.pInitialData = bytes.data();
    }

    if (vkCreatePipelineCache(device, &info, nullptr, &m_cache) != VK_SUCCESS) {
        // Retry empty cache if driver rejected stale binary
        info.initialDataSize = 0;
        info.pInitialData = nullptr;
        if (vkCreatePipelineCache(device, &info, nullptr, &m_cache) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

void PipelineCache::save(VkDevice device, const PlatformServices& platform, const std::string& filename) const {
    if (m_cache == VK_NULL_HANDLE) {
        return;
    }
    size_t size = 0;
    if (vkGetPipelineCacheData(device, m_cache, &size, nullptr) != VK_SUCCESS || size == 0) {
        return;
    }
    std::vector<u8> data(size);
    if (vkGetPipelineCacheData(device, m_cache, &size, data.data()) == VK_SUCCESS) {
        platform.writeCacheFile(filename, data.data(), size);
    }
}

void PipelineCache::destroy(VkDevice device) {
    if (m_cache != VK_NULL_HANDLE) {
        vkDestroyPipelineCache(device, m_cache, nullptr);
        m_cache = VK_NULL_HANDLE;
    }
}

} // namespace g68
