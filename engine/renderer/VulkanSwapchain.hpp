#pragma once

#include "engine/core/Types.hpp"
#include "engine/renderer/VulkanContext.hpp"
#include <glm/glm.hpp>
#include <vector>

namespace g68 {

class VulkanSwapchain {
public:
    bool create(const VulkanContext& ctx, Extent2D desiredExtent, bool preferFifo);
    void destroy(const VulkanContext& ctx);

    VkSwapchainKHR handle() const noexcept { return m_swapchain; }
    VkFormat format() const noexcept { return m_format; }
    bool isSrgb() const noexcept { return m_isSrgb; }

    // Physical swapchain buffer dimensions (as required by Vulkan renderArea/viewport)
    VkExtent2D physicalExtent() const noexcept { return m_physicalExtent; }
    // Logical screen dimensions (swapped when preTransform is 90 or 270 deg)
    VkExtent2D logicalExtent() const noexcept { return m_logicalExtent; }

    VkSurfaceTransformFlagBitsKHR preTransform() const noexcept { return m_preTransform; }
    VkPresentModeKHR presentMode() const noexcept { return m_presentMode; }
    const glm::mat4& preRotationMatrix() const noexcept { return m_preRotationMatrix; }

    u32 imageCount() const noexcept { return static_cast<u32>(m_imageViews.size()); }
    VkImageView imageView(u32 i) const noexcept { return m_imageViews[i]; }
    VkImage image(u32 i) const noexcept { return m_images[i]; }

private:
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    bool m_isSrgb = false;
    VkPresentModeKHR m_presentMode = VK_PRESENT_MODE_FIFO_KHR;
    VkExtent2D m_physicalExtent{};
    VkExtent2D m_logicalExtent{};
    VkSurfaceTransformFlagBitsKHR m_preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    glm::mat4 m_preRotationMatrix{1.0f};
    std::vector<VkImage> m_images;
    std::vector<VkImageView> m_imageViews;
};

} // namespace g68
