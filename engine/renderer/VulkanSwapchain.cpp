#include "engine/renderer/VulkanSwapchain.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

namespace g68 {

bool VulkanSwapchain::create(const VulkanContext& ctx, Extent2D desiredExtent, bool preferFifo) {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx.physicalDevice(), ctx.surface(), &caps) != VK_SUCCESS) {
        return false;
    }

    u32 fmtCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(ctx.physicalDevice(), ctx.surface(), &fmtCount, nullptr);
    if (fmtCount == 0) {
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(fmtCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(ctx.physicalDevice(), ctx.surface(), &fmtCount, formats.data());

    VkSurfaceFormatKHR chosenFmt = formats[0];
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_R8G8B8A8_SRGB || f.format == VK_FORMAT_B8G8R8A8_SRGB) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosenFmt = f;
            break;
        }
    }
    if (chosenFmt.format != VK_FORMAT_R8G8B8A8_SRGB && chosenFmt.format != VK_FORMAT_B8G8R8A8_SRGB) {
        for (const auto& f : formats) {
            if ((f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) &&
                f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                chosenFmt = f;
                break;
            }
        }
    }

    m_format = chosenFmt.format;
    m_isSrgb = (m_format == VK_FORMAT_R8G8B8A8_SRGB || m_format == VK_FORMAT_B8G8R8A8_SRGB);

    u32 pmCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(ctx.physicalDevice(), ctx.surface(), &pmCount, nullptr);
    std::vector<VkPresentModeKHR> presentModes(pmCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(ctx.physicalDevice(), ctx.surface(), &pmCount, presentModes.data());

    VkPresentModeKHR chosenPM = VK_PRESENT_MODE_FIFO_KHR;
    if (!preferFifo) {
        for (VkPresentModeKHR pm : presentModes) {
            if (pm == VK_PRESENT_MODE_MAILBOX_KHR) {
                chosenPM = pm;
                break;
            }
        }
    }
    m_presentMode = chosenPM;

    // Handle Android preTransform rotation to avoid SurfaceFlinger compositor overhead
    m_preTransform = caps.currentTransform;
    const bool rotated90or270 =
        (m_preTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) ||
        (m_preTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR);

    if (caps.currentExtent.width != UINT32_MAX) {
        m_physicalExtent = caps.currentExtent;
    } else {
        m_physicalExtent.width = std::clamp(desiredExtent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        m_physicalExtent.height = std::clamp(desiredExtent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    const bool desiredLandscape = (desiredExtent.width == 0 || desiredExtent.height == 0)
        ? true
        : (desiredExtent.width >= desiredExtent.height);
    const bool physLandscape = m_physicalExtent.width >= m_physicalExtent.height;

    if (rotated90or270 && (physLandscape != desiredLandscape)) {
        m_logicalExtent = {m_physicalExtent.height, m_physicalExtent.width};
    } else {
        m_logicalExtent = m_physicalExtent;
    }

    f32 angleDeg = 0.0f;
    if (m_preTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) {
        angleDeg = 90.0f;
    } else if (m_preTransform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR) {
        angleDeg = 180.0f;
    } else if (m_preTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) {
        angleDeg = 270.0f;
    }
    m_preRotationMatrix = (angleDeg != 0.0f)
        ? glm::rotate(glm::mat4(1.0f), glm::radians(angleDeg), glm::vec3(0.0f, 0.0f, 1.0f))
        : glm::mat4(1.0f);

    u32 reqImages = std::max(caps.minImageCount + 1u, 3u);
    if (caps.maxImageCount > 0 && reqImages > caps.maxImageCount) {
        reqImages = caps.maxImageCount;
    }

    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)) {
        compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }

    VkSwapchainCreateInfoKHR scInfo{};
    scInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    scInfo.surface = ctx.surface();
    scInfo.minImageCount = reqImages;
    scInfo.imageFormat = chosenFmt.format;
    scInfo.imageColorSpace = chosenFmt.colorSpace;
    scInfo.imageExtent = m_physicalExtent;
    scInfo.imageArrayLayers = 1;
    scInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    scInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    scInfo.preTransform = m_preTransform;
    scInfo.compositeAlpha = compositeAlpha;
    scInfo.presentMode = chosenPM;
    scInfo.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(ctx.device(), &scInfo, nullptr, &m_swapchain) != VK_SUCCESS) {
        return false;
    }

    u32 imgCount = 0;
    vkGetSwapchainImagesKHR(ctx.device(), m_swapchain, &imgCount, nullptr);
    m_images.resize(imgCount);
    vkGetSwapchainImagesKHR(ctx.device(), m_swapchain, &imgCount, m_images.data());

    m_imageViews.resize(imgCount);
    for (u32 i = 0; i < imgCount; ++i) {
        VkImageViewCreateInfo ivInfo{};
        ivInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivInfo.image = m_images[i];
        ivInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivInfo.format = m_format;
        ivInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivInfo.subresourceRange.levelCount = 1;
        ivInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(ctx.device(), &ivInfo, nullptr, &m_imageViews[i]) != VK_SUCCESS) {
            return false;
        }
    }

    return true;
}

void VulkanSwapchain::destroy(const VulkanContext& ctx) {
    for (VkImageView iv : m_imageViews) {
        if (iv != VK_NULL_HANDLE) {
            vkDestroyImageView(ctx.device(), iv, nullptr);
        }
    }
    m_imageViews.clear();
    m_images.clear();
    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(ctx.device(), m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
}

} // namespace g68
