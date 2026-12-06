#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/PlatformServices.hpp"
#include <volk.h>
#include <string>

namespace g68 {

class PipelineCache {
public:
    bool load(VkDevice device, const PlatformServices& platform, const std::string& filename);
    void save(VkDevice device, const PlatformServices& platform, const std::string& filename) const;
    void destroy(VkDevice device);

    VkPipelineCache handle() const noexcept { return m_cache; }

private:
    VkPipelineCache m_cache = VK_NULL_HANDLE;
};

} // namespace g68
