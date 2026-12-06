#include "engine/renderer/ForwardRenderer.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace g68 {

namespace {

struct MaterialUniform {
    glm::vec4 baseColorFactor;
    glm::vec4 mrEmissive;     // x = metallic, y = roughness, z = emissiveStrength, w = alphaCutoff
    glm::vec4 emissiveFactor; // rgb = emissiveColor, w = occlusionStrength
    glm::vec4 detailParams;   // x = surfaceClass, y = detailStrength, z = edgeWear, w = grainScale
};

struct FrustumPlane {
    glm::vec4 eq;
};

void extractFrustumPlanes(const glm::mat4& vp, FrustumPlane out[6]) noexcept {
    const glm::vec4 r0(vp[0][0], vp[1][0], vp[2][0], vp[3][0]);
    const glm::vec4 r1(vp[0][1], vp[1][1], vp[2][1], vp[3][1]);
    const glm::vec4 r2(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
    const glm::vec4 r3(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);

    out[0].eq = r3 + r0;
    out[1].eq = r3 - r0;
    out[2].eq = r3 + r1;
    out[3].eq = r3 - r1;
    out[4].eq = r2;
    out[5].eq = r3 - r2;

    for (int i = 0; i < 6; ++i) {
        const f32 len = glm::length(glm::vec3(out[i].eq));
        if (len > 1e-6f) {
            out[i].eq /= len;
        }
    }
}

bool aabbInFrustum(const AABB& box, const FrustumPlane planes[6]) noexcept {
    for (int i = 0; i < 6; ++i) {
        const glm::vec3 n(planes[i].eq);
        const glm::vec3 pVertex(
            n.x >= 0.0f ? box.max[0] : box.min[0],
            n.y >= 0.0f ? box.max[1] : box.min[1],
            n.z >= 0.0f ? box.max[2] : box.min[2]
        );
        if (glm::dot(n, pVertex) + planes[i].eq.w < 0.0f) {
            return false;
        }
    }
    return true;
}

VkFormat toVkFormat(TextureFormat fmt) noexcept {
    switch (fmt) {
        case TextureFormat::R8G8B8A8_SRGB:  return VK_FORMAT_R8G8B8A8_SRGB;
        case TextureFormat::R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
        case TextureFormat::ASTC_4x4_SRGB:  return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
        case TextureFormat::ASTC_4x4_UNORM: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
        case TextureFormat::ASTC_6x6_SRGB:  return VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
        case TextureFormat::ASTC_6x6_UNORM: return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
        case TextureFormat::R8_UNORM:       return VK_FORMAT_R8_UNORM;
        default:                            return VK_FORMAT_R8G8B8A8_UNORM;
    }
}

VkFormat findSupportedFormat(VkPhysicalDevice gpu, const std::vector<VkFormat>& candidates,
                             VkImageTiling tiling, VkFormatFeatureFlags features) {
    for (VkFormat fmt : candidates) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(gpu, fmt, &props);
        if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features) {
            return fmt;
        }
        if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features) {
            return fmt;
        }
    }
    return candidates.back();
}

const char* presentModeName(VkPresentModeKHR pm) noexcept {
    switch (pm) {
        case VK_PRESENT_MODE_IMMEDIATE_KHR:    return "IMMEDIATE";
        case VK_PRESENT_MODE_MAILBOX_KHR:      return "MAILBOX";
        case VK_PRESENT_MODE_FIFO_KHR:         return "FIFO";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
        default:                               return "OTHER";
    }
}

} // namespace

bool ForwardRenderer::initDevice(const PlatformServices& platform, bool preferDiscreteGpu) {
    m_platform = &platform;
    return m_ctx.init(platform, preferDiscreteGpu);
}

bool ForwardRenderer::initScene(const PlatformServices& platform,
                                bool preferFifo,
                                const LoadedSceneData& sceneData,
                                const TelemetryHud& hud) {
    m_platform = &platform;
    m_preferFifo = preferFifo;
    m_submeshes = sceneData.submeshes;
    m_worldInstances = sceneData.instances;
    m_viewmodelParts = sceneData.viewmodelParts;
    m_loadedMapName = sceneData.loadedMapName;
    m_loadedWeaponName = sceneData.loadedWeaponName;
    m_shellSubmeshIndex = sceneData.shellSubmeshIndex;
    m_shellMaterialIndex = sceneData.shellMaterialIndex;
    m_hasShellMesh = sceneData.hasShellMesh;

    // Sort world instances once at startup by (materialIndex, submeshIndex) to maximize GPU instancing merges
    std::sort(m_worldInstances.begin(), m_worldInstances.end(),
              [](const SceneInstance& a, const SceneInstance& b) {
                  if (a.materialIndex != b.materialIndex) {
                      return a.materialIndex < b.materialIndex;
                  }
                  return a.submeshIndex < b.submeshIndex;
              });

    m_drawBatches.init(kMaxVisibleInstances);
    m_viewmodelBatches.init(kMaxVisibleInstances);
    m_shadowBatches.init(kMaxVisibleInstances);

    m_depthFormat = findSupportedFormat(
        m_ctx.physicalDevice(),
        {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM},
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);

    m_shadowFormat = findSupportedFormat(
        m_ctx.physicalDevice(),
        {VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT},
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);

    m_offscreenFormat = findSupportedFormat(
        m_ctx.physicalDevice(),
        {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM},
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    m_offscreenIsSrgb = (m_offscreenFormat == VK_FORMAT_R8G8B8A8_SRGB);

    if (!m_pipelineCache.load(m_ctx.device(), platform, "pipeline_cache.bin")) {
        return false;
    }

    if (!m_swapchain.create(m_ctx, platform.getWindowExtent(), m_preferFifo)) {
        return false;
    }
    platform.logInfo("Swapchain", "Created: phys=%ux%u logi=%ux%u images=%u mode=%s preTransform=0x%x sRGB=%d offscreenSrgb=%d",
                     m_swapchain.physicalExtent().width, m_swapchain.physicalExtent().height,
                     m_swapchain.logicalExtent().width, m_swapchain.logicalExtent().height,
                     m_swapchain.imageCount(), presentModeName(m_swapchain.presentMode()),
                     static_cast<u32>(m_swapchain.preTransform()), m_swapchain.isSrgb() ? 1 : 0,
                     m_offscreenIsSrgb ? 1 : 0);

    const u32 matCount = std::max<u32>(1u, static_cast<u32>(sceneData.materials.size()));
    if (!createDescriptorLayoutsAndPool(matCount)) {
        return false;
    }
    if (!m_frames.init(m_ctx, m_globalSetLayout, m_descPool)) {
        return false;
    }
    if (!createSamplers()) {
        return false;
    }
    if (!uploadStaticGeometry(sceneData)) {
        return false;
    }
    if (!uploadTexturesAndMaterials(sceneData, hud)) {
        return false;
    }
    if (!createRenderPasses()) {
        return false;
    }
    if (!createShadowTarget()) {
        return false;
    }
    if (!createSizeDependentTargets()) {
        return false;
    }
    if (!createPipelines(platform)) {
        return false;
    }
    updateGlobalDescriptorSets();
    return true;
}

void ForwardRenderer::shutdown(const PlatformServices& platform) {
    if (m_ctx.device() == VK_NULL_HANDLE) {
        return;
    }
    vkDeviceWaitIdle(m_ctx.device());

    m_pipelineCache.save(m_ctx.device(), platform, "pipeline_cache.bin");
    m_pipelineCache.destroy(m_ctx.device());

    auto destroyPipe = [&](VkPipeline& p) {
        if (p != VK_NULL_HANDLE) {
            vkDestroyPipeline(m_ctx.device(), p, nullptr);
            p = VK_NULL_HANDLE;
        }
    };
    destroyPipe(m_shadowPipeline);
    destroyPipe(m_pbrOffscreenPipeline);
    destroyPipe(m_skyOffscreenPipeline);
    destroyPipe(m_tracerOffscreenPipeline);
    destroyPipe(m_particleOffscreenPipeline);
    destroyPipe(m_resolvePipeline);
    destroyPipe(m_hudResolvePipeline);

    auto destroyPipeLayout = [&](VkPipelineLayout& pl) {
        if (pl != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(m_ctx.device(), pl, nullptr);
            pl = VK_NULL_HANDLE;
        }
    };
    destroyPipeLayout(m_shadowPipeLayout);
    destroyPipeLayout(m_pbrPipeLayout);
    destroyPipeLayout(m_tracerPipeLayout);
    destroyPipeLayout(m_resolvePipeLayout);
    destroyPipeLayout(m_hudPipeLayout);

    destroySizeDependentTargets();
    destroyShadowTarget();

    auto destroyRP = [&](VkRenderPass& rp) {
        if (rp != VK_NULL_HANDLE) {
            vkDestroyRenderPass(m_ctx.device(), rp, nullptr);
            rp = VK_NULL_HANDLE;
        }
    };
    destroyRP(m_shadowRenderPass);
    destroyRP(m_offscreenRenderPass);
    destroyRP(m_resolveRenderPass);

    for (auto& m : m_materials) {
        if (m.uboBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_ctx.allocator(), m.uboBuffer, m.uboAlloc);
        }
    }
    m_materials.clear();

    auto destroyTex = [&](GpuTexture& t) {
        if (t.view != VK_NULL_HANDLE) {
            vkDestroyImageView(m_ctx.device(), t.view, nullptr);
            t.view = VK_NULL_HANDLE;
        }
        if (t.image != VK_NULL_HANDLE) {
            vmaDestroyImage(m_ctx.allocator(), t.image, t.alloc);
            t.image = VK_NULL_HANDLE;
        }
    };
    destroyTex(m_envCubemap);
    destroyTex(m_fontTexture);
    for (auto& t : m_textures) {
        destroyTex(t);
    }
    m_textures.clear();

    if (m_indexBuffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_ctx.allocator(), m_indexBuffer, m_indexAlloc);
        m_indexBuffer = VK_NULL_HANDLE;
    }
    if (m_vertexBuffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_ctx.allocator(), m_vertexBuffer, m_vertexAlloc);
        m_vertexBuffer = VK_NULL_HANDLE;
    }

    auto destroySamp = [&](VkSampler& s) {
        if (s != VK_NULL_HANDLE) {
            vkDestroySampler(m_ctx.device(), s, nullptr);
            s = VK_NULL_HANDLE;
        }
    };
    destroySamp(m_colorSampler);
    destroySamp(m_shadowSampler);
    destroySamp(m_linearClampSampler);
    destroySamp(m_cubeSampler);

    m_frames.destroy(m_ctx);

    if (m_descPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(m_ctx.device(), m_descPool, nullptr);
        m_descPool = VK_NULL_HANDLE;
    }
    auto destroyDSL = [&](VkDescriptorSetLayout& dsl) {
        if (dsl != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(m_ctx.device(), dsl, nullptr);
            dsl = VK_NULL_HANDLE;
        }
    };
    destroyDSL(m_globalSetLayout);
    destroyDSL(m_materialSetLayout);
    destroyDSL(m_singleTexSetLayout);

    m_swapchain.destroy(m_ctx);
    m_ctx.shutdown();
}

void ForwardRenderer::updateMaterialDescriptors() {
    const VkImageView whiteView = m_textures.size() > 0 ? m_textures[0].view : VK_NULL_HANDLE;
    const VkImageView flatNormView = m_textures.size() > 1 ? m_textures[1].view : whiteView;
    const VkImageView blackView = m_textures.size() > 2 ? m_textures[2].view : whiteView;

    for (size_t i = 0; i < m_materials.size() && i < m_materialDescs.size(); ++i) {
        const MaterialDesc& md = m_materialDescs[i];
        auto texView = [&](i32 idx, VkImageView fallback) -> VkImageView {
            return (idx >= 0 && static_cast<size_t>(idx) < m_textures.size())
                ? m_textures[static_cast<size_t>(idx)].view
                : fallback;
        };

        VkDescriptorImageInfo imgInfos[6] = {
            {m_colorSampler, texView(md.albedoTexIndex, whiteView), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_colorSampler, texView(md.normalTexIndex, flatNormView), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_colorSampler, texView(md.mrTexIndex, whiteView), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_colorSampler, texView(md.occlusionTexIndex, whiteView), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_colorSampler, texView(md.emissiveTexIndex, blackView), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {m_linearClampSampler, texView(md.lightmapTexIndex, whiteView), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        };

        VkWriteDescriptorSet writes[6]{};
        for (u32 b = 0; b < 6; ++b) {
            writes[b] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_materials[i].set, b + 1, 0, 1,
                         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &imgInfos[b], nullptr, nullptr};
        }
        vkUpdateDescriptorSets(m_ctx.device(), 6, writes, 0, nullptr);
    }
}

void ForwardRenderer::setQualityTier(QualityTier tier) {
    if (m_quality.tier == tier) {
        return;
    }
    m_quality = GraphicsQualityProfile::fromTier(tier);
    vkDeviceWaitIdle(m_ctx.device());

    destroyShadowTarget();
    createShadowTarget();

    destroySizeDependentTargets();
    createSizeDependentTargets();

    if (m_colorSampler != VK_NULL_HANDLE) {
        vkDestroySampler(m_ctx.device(), m_colorSampler, nullptr);
        m_colorSampler = VK_NULL_HANDLE;
    }
    createSamplers();
    updateMaterialDescriptors();
    updateGlobalDescriptorSets();

    if (m_platform) {
        m_platform->logInfo("Renderer", "Switched Quality Profile -> %s (scale=%.0f%%, shadow=%u, aniso=%.0fx)",
                            m_quality.name, m_quality.resolutionScale * 100.0f,
                            m_quality.shadowMapResolution, m_quality.maxAnisotropy);
    }
}

void ForwardRenderer::onWindowResized(Extent2D /*newExtent*/) {
    m_framebufferResized = true;
}

bool ForwardRenderer::createDescriptorLayoutsAndPool(u32 materialCount) {
    // Set 0: FrameUBO (0), InstanceSSBO (1), shadowMap (2), prefiltered envCubemap (3)
    VkDescriptorSetLayoutBinding globalBindings[4]{};
    globalBindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    globalBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
    globalBindings[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    globalBindings[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};

    VkDescriptorSetLayoutCreateInfo gInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    gInfo.bindingCount = 4;
    gInfo.pBindings = globalBindings;
    if (vkCreateDescriptorSetLayout(m_ctx.device(), &gInfo, nullptr, &m_globalSetLayout) != VK_SUCCESS) {
        return false;
    }

    // Set 1: MaterialUBO (0), albedo (1), normal (2), mr (3), occlusion (4), emissive (5), lightmap (6)
    VkDescriptorSetLayoutBinding matBindings[7]{};
    matBindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    for (u32 b = 1; b <= 6; ++b) {
        matBindings[b] = {b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    }

    VkDescriptorSetLayoutCreateInfo mInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    mInfo.bindingCount = 7;
    mInfo.pBindings = matBindings;
    if (vkCreateDescriptorSetLayout(m_ctx.device(), &mInfo, nullptr, &m_materialSetLayout) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding texBinding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo tInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    tInfo.bindingCount = 1;
    tInfo.pBindings = &texBinding;
    if (vkCreateDescriptorSetLayout(m_ctx.device(), &tInfo, nullptr, &m_singleTexSetLayout) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorPoolSize poolSizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFramesInFlight + materialCount + 8},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kFramesInFlight + 4},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFramesInFlight * 2 + materialCount * 6 + 16},
    };
    VkDescriptorPoolCreateInfo pInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pInfo.maxSets = kFramesInFlight + materialCount + 8;
    pInfo.poolSizeCount = 3;
    pInfo.pPoolSizes = poolSizes;
    if (vkCreateDescriptorPool(m_ctx.device(), &pInfo, nullptr, &m_descPool) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = m_descPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &m_singleTexSetLayout;
    if (vkAllocateDescriptorSets(m_ctx.device(), &allocInfo, &m_resolveSet) != VK_SUCCESS ||
        vkAllocateDescriptorSets(m_ctx.device(), &allocInfo, &m_hudFontSet) != VK_SUCCESS) {
        return false;
    }

    return true;
}

bool ForwardRenderer::createSamplers() {
    VkSamplerCreateInfo cInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    cInfo.magFilter = VK_FILTER_LINEAR;
    cInfo.minFilter = VK_FILTER_LINEAR;
    cInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    cInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    cInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    cInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    cInfo.maxLod = 12.0f;
    if (m_ctx.deviceFeatures().samplerAnisotropy == VK_TRUE && m_quality.maxAnisotropy > 1.0f) {
        cInfo.anisotropyEnable = VK_TRUE;
        cInfo.maxAnisotropy = std::min(m_quality.maxAnisotropy, m_ctx.deviceProperties().limits.maxSamplerAnisotropy);
    }
    if (vkCreateSampler(m_ctx.device(), &cInfo, nullptr, &m_colorSampler) != VK_SUCCESS) {
        return false;
    }

    if (m_shadowSampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo sInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sInfo.magFilter = VK_FILTER_LINEAR;
        sInfo.minFilter = VK_FILTER_LINEAR;
        sInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        sInfo.compareEnable = VK_TRUE;
        sInfo.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        if (vkCreateSampler(m_ctx.device(), &sInfo, nullptr, &m_shadowSampler) != VK_SUCCESS) {
            return false;
        }
    }

    if (m_linearClampSampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo lInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        lInfo.magFilter = VK_FILTER_LINEAR;
        lInfo.minFilter = VK_FILTER_LINEAR;
        lInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        lInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        lInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        lInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        lInfo.maxLod = 12.0f;
        if (vkCreateSampler(m_ctx.device(), &lInfo, nullptr, &m_linearClampSampler) != VK_SUCCESS) {
            return false;
        }
    }

    if (m_cubeSampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo cbInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        cbInfo.magFilter = VK_FILTER_LINEAR;
        cbInfo.minFilter = VK_FILTER_LINEAR;
        cbInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        cbInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        cbInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        cbInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        cbInfo.minLod = 0.0f;
        cbInfo.maxLod = 4.0f;
        if (vkCreateSampler(m_ctx.device(), &cbInfo, nullptr, &m_cubeSampler) != VK_SUCCESS) {
            return false;
        }
    }

    return true;
}

void ForwardRenderer::transitionImageLayout(VkCommandBuffer cmd, VkImage img, VkImageLayout oldLayout,
                                            VkImageLayout newLayout, VkImageAspectFlags aspect,
                                            u32 mipLevels, u32 layerCount) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = img;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.levelCount = mipLevels;
    barrier.subresourceRange.layerCount = layerCount;

    VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    }

    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

bool ForwardRenderer::uploadStaticGeometry(const LoadedSceneData& sceneData) {
    const VkDeviceSize vbSize = sceneData.vertices.size() * sizeof(Vertex);
    const VkDeviceSize ibSize = sceneData.indices.size() * sizeof(u32);

    auto createGpuBuffer = [&](VkDeviceSize size, const void* srcData, VkBufferUsageFlags usage,
                               VkBuffer& outBuf, VmaAllocation& outAlloc) -> bool {
        VkBuffer stagingBuf = VK_NULL_HANDLE;
        VmaAllocation stagingAlloc = VK_NULL_HANDLE;
        VkBufferCreateInfo sbInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        sbInfo.size = size;
        sbInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo saInfo{};
        saInfo.usage = VMA_MEMORY_USAGE_AUTO;
        saInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo sRes{};
        if (vmaCreateBuffer(m_ctx.allocator(), &sbInfo, &saInfo, &stagingBuf, &stagingAlloc, &sRes) != VK_SUCCESS) {
            return false;
        }
        std::memcpy(sRes.pMappedData, srcData, size);

        VkBufferCreateInfo gbInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        gbInfo.size = size;
        gbInfo.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo gaInfo{};
        gaInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateBuffer(m_ctx.allocator(), &gbInfo, &gaInfo, &outBuf, &outAlloc, nullptr) != VK_SUCCESS) {
            vmaDestroyBuffer(m_ctx.allocator(), stagingBuf, stagingAlloc);
            return false;
        }

        VkCommandBuffer cmd = m_frames.slot(0).cmd;
        vkResetCommandPool(m_ctx.device(), m_frames.slot(0).cmdPool, 0);
        VkCommandBufferBeginInfo bInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bInfo);
        VkBufferCopy copy{0, 0, size};
        vkCmdCopyBuffer(cmd, stagingBuf, outBuf, 1, &copy);
        vkEndCommandBuffer(cmd);

        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub.commandBufferCount = 1;
        sub.pCommandBuffers = &cmd;
        vkQueueSubmit(m_ctx.graphicsQueue(), 1, &sub, VK_NULL_HANDLE);
        vkQueueWaitIdle(m_ctx.graphicsQueue());

        vmaDestroyBuffer(m_ctx.allocator(), stagingBuf, stagingAlloc);
        return true;
    };

    return createGpuBuffer(vbSize, sceneData.vertices.data(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, m_vertexBuffer, m_vertexAlloc) &&
           createGpuBuffer(ibSize, sceneData.indices.data(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, m_indexBuffer, m_indexAlloc);
}

bool ForwardRenderer::uploadTexturesAndMaterials(const LoadedSceneData& sceneData, const TelemetryHud& hud) {
    ImageData fontImg;
    fontImg.width = TelemetryHud::kAtlasWidth;
    fontImg.height = TelemetryHud::kAtlasHeight;
    fontImg.format = TextureFormat::R8_UNORM;
    fontImg.pixels = hud.buildFontAtlasPixels();
    fontImg.mips = {{fontImg.width, fontImg.height, 0, static_cast<u32>(fontImg.pixels.size())}};

    // Generate startup GGX-prefiltered HDR environment cubemap (6 faces x 5 mips RGBA16F)
    const CubemapData envCube = TextureLoader::makePrefilteredEnvCubemap(64);
    const size_t envCubeBytes = envCube.halfPixels.size() * sizeof(u16);

    // Pre-allocate one reusable staging buffer sized to the largest texture upload
    size_t maxBytes = std::max(fontImg.pixels.size(), envCubeBytes);
    for (const ImageData& img : sceneData.textures) {
        maxBytes = std::max(maxBytes, img.pixels.size());
    }
    maxBytes = std::max<size_t>(maxBytes, 64);

    VkBuffer stagingBuf = VK_NULL_HANDLE;
    VmaAllocation stagingAlloc = VK_NULL_HANDLE;
    VkBufferCreateInfo sbInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    sbInfo.size = maxBytes;
    sbInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo saInfo{};
    saInfo.usage = VMA_MEMORY_USAGE_AUTO;
    saInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo sRes{};
    if (vmaCreateBuffer(m_ctx.allocator(), &sbInfo, &saInfo, &stagingBuf, &stagingAlloc, &sRes) != VK_SUCCESS) {
        return false;
    }

    auto uploadImage = [&](const ImageData& imgData, GpuTexture& outTex) -> bool {
        const VkFormat vkFmt = toVkFormat(imgData.format);
        const u32 mipLevels = std::max<u32>(1u, static_cast<u32>(imgData.mips.size()));

        VkImageCreateInfo imgInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imgInfo.imageType = VK_IMAGE_TYPE_2D;
        imgInfo.format = vkFmt;
        imgInfo.extent = {imgData.width, imgData.height, 1};
        imgInfo.mipLevels = mipLevels;
        imgInfo.arrayLayers = 1;
        imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VmaAllocationCreateInfo allocInfo{};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(m_ctx.allocator(), &imgInfo, &allocInfo, &outTex.image, &outTex.alloc, nullptr) != VK_SUCCESS) {
            return false;
        }

        std::memcpy(sRes.pMappedData, imgData.pixels.data(), imgData.pixels.size());

        std::vector<VkBufferImageCopy> regions(mipLevels);
        for (u32 m = 0; m < mipLevels; ++m) {
            regions[m].bufferOffset = imgData.mips[m].offset;
            regions[m].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
            regions[m].imageExtent = {imgData.mips[m].width, imgData.mips[m].height, 1};
        }

        VkCommandBuffer cmd = m_frames.slot(0).cmd;
        vkResetCommandPool(m_ctx.device(), m_frames.slot(0).cmdPool, 0);
        VkCommandBufferBeginInfo bInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bInfo);
        transitionImageLayout(cmd, outTex.image, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels, 1);
        vkCmdCopyBufferToImage(cmd, stagingBuf, outTex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               mipLevels, regions.data());
        transitionImageLayout(cmd, outTex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels, 1);
        vkEndCommandBuffer(cmd);

        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub.commandBufferCount = 1;
        sub.pCommandBuffers = &cmd;
        vkQueueSubmit(m_ctx.graphicsQueue(), 1, &sub, VK_NULL_HANDLE);
        vkQueueWaitIdle(m_ctx.graphicsQueue());

        VkImageViewCreateInfo ivInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivInfo.image = outTex.image;
        ivInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivInfo.format = vkFmt;
        ivInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
        return vkCreateImageView(m_ctx.device(), &ivInfo, nullptr, &outTex.view) == VK_SUCCESS;
    };

    auto uploadCubemap = [&](const CubemapData& cube, GpuTexture& outTex) -> bool {
        const u32 mipLevels = std::max<u32>(1u, static_cast<u32>(cube.mips.size()));
        const VkFormat cubeFmt = VK_FORMAT_R16G16B16A16_SFLOAT;

        VkImageCreateInfo imgInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imgInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        imgInfo.imageType = VK_IMAGE_TYPE_2D;
        imgInfo.format = cubeFmt;
        imgInfo.extent = {cube.baseSize, cube.baseSize, 1};
        imgInfo.mipLevels = mipLevels;
        imgInfo.arrayLayers = 6;
        imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imgInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VmaAllocationCreateInfo allocInfo{};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(m_ctx.allocator(), &imgInfo, &allocInfo, &outTex.image, &outTex.alloc, nullptr) != VK_SUCCESS) {
            return false;
        }

        std::memcpy(sRes.pMappedData, cube.halfPixels.data(), cube.halfPixels.size() * sizeof(u16));

        std::vector<VkBufferImageCopy> regions;
        regions.reserve(static_cast<size_t>(mipLevels) * 6u);
        for (u32 m = 0; m < mipLevels; ++m) {
            const u32 dim = cube.mips[m].size;
            const u32 faceBytes = cube.mips[m].faceByteStride;
            for (u32 face = 0; face < 6; ++face) {
                VkBufferImageCopy r{};
                r.bufferOffset = static_cast<VkDeviceSize>(cube.mips[m].byteOffset) +
                                 static_cast<VkDeviceSize>(face) * faceBytes;
                r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, face, 1};
                r.imageExtent = {dim, dim, 1};
                regions.push_back(r);
            }
        }

        VkCommandBuffer cmd = m_frames.slot(0).cmd;
        vkResetCommandPool(m_ctx.device(), m_frames.slot(0).cmdPool, 0);
        VkCommandBufferBeginInfo bInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bInfo);
        transitionImageLayout(cmd, outTex.image, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels, 6);
        vkCmdCopyBufferToImage(cmd, stagingBuf, outTex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<u32>(regions.size()), regions.data());
        transitionImageLayout(cmd, outTex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels, 6);
        vkEndCommandBuffer(cmd);

        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub.commandBufferCount = 1;
        sub.pCommandBuffers = &cmd;
        vkQueueSubmit(m_ctx.graphicsQueue(), 1, &sub, VK_NULL_HANDLE);
        vkQueueWaitIdle(m_ctx.graphicsQueue());

        VkImageViewCreateInfo ivInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivInfo.image = outTex.image;
        ivInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
        ivInfo.format = cubeFmt;
        ivInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 6};
        return vkCreateImageView(m_ctx.device(), &ivInfo, nullptr, &outTex.view) == VK_SUCCESS;
    };

    m_textures.resize(sceneData.textures.size());
    bool ok = true;
    for (size_t i = 0; i < sceneData.textures.size(); ++i) {
        if (!uploadImage(sceneData.textures[i], m_textures[i])) {
            ok = false;
            break;
        }
    }
    if (ok && !uploadImage(fontImg, m_fontTexture)) {
        ok = false;
    }
    if (ok && !uploadCubemap(envCube, m_envCubemap)) {
        ok = false;
    }
    vmaDestroyBuffer(m_ctx.allocator(), stagingBuf, stagingAlloc);
    if (!ok) {
        return false;
    }

    m_materialDescs = sceneData.materials;
    m_materials.resize(sceneData.materials.size());
    for (size_t i = 0; i < sceneData.materials.size(); ++i) {
        const MaterialDesc& md = sceneData.materials[i];
        GpuMaterial& gm = m_materials[i];

        VkBufferCreateInfo bInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bInfo.size = sizeof(MaterialUniform);
        bInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        VmaAllocationCreateInfo aInfo{};
        aInfo.usage = VMA_MEMORY_USAGE_AUTO;
        aInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo res{};
        if (vmaCreateBuffer(m_ctx.allocator(), &bInfo, &aInfo, &gm.uboBuffer, &gm.uboAlloc, &res) != VK_SUCCESS) {
            return false;
        }

        MaterialUniform mu;
        mu.baseColorFactor = md.baseColorFactor;
        mu.mrEmissive = {md.metallicFactor, md.roughnessFactor, md.emissiveStrength, md.alphaCutoff};
        mu.emissiveFactor = glm::vec4(md.emissiveFactor, md.occlusionStrength);
        mu.detailParams = {static_cast<f32>(md.surfaceClass), md.detailStrength, md.edgeWear, md.grainScale};
        std::memcpy(res.pMappedData, &mu, sizeof(mu));

        VkDescriptorSetAllocateInfo dsInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsInfo.descriptorPool = m_descPool;
        dsInfo.descriptorSetCount = 1;
        dsInfo.pSetLayouts = &m_materialSetLayout;
        if (vkAllocateDescriptorSets(m_ctx.device(), &dsInfo, &gm.set) != VK_SUCCESS) {
            return false;
        }

        VkDescriptorBufferInfo bufInfo{gm.uboBuffer, 0, sizeof(MaterialUniform)};
        VkWriteDescriptorSet uboWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, gm.set, 0, 0, 1,
                                      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bufInfo, nullptr};
        vkUpdateDescriptorSets(m_ctx.device(), 1, &uboWrite, 0, nullptr);
    }

    updateMaterialDescriptors();

    VkDescriptorImageInfo fontImgInfo{m_linearClampSampler, m_fontTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet fontWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_hudFontSet, 0, 0, 1,
                                   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &fontImgInfo, nullptr, nullptr};
    vkUpdateDescriptorSets(m_ctx.device(), 1, &fontWrite, 0, nullptr);

    return true;
}

bool ForwardRenderer::createRenderPasses() {
    // 1. Directional Shadow Depth Pass
    {
        VkAttachmentDescription depthAtt{};
        depthAtt.format = m_shadowFormat;
        depthAtt.samples = VK_SAMPLE_COUNT_1_BIT;
        depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depthAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depthAtt.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

        VkAttachmentReference depthRef{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency deps[2]{};
        deps[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT};
        deps[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT};

        VkRenderPassCreateInfo rpInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpInfo.attachmentCount = 1;
        rpInfo.pAttachments = &depthAtt;
        rpInfo.subpassCount = 1;
        rpInfo.pSubpasses = &subpass;
        rpInfo.dependencyCount = 2;
        rpInfo.pDependencies = deps;
        if (vkCreateRenderPass(m_ctx.device(), &rpInfo, nullptr, &m_shadowRenderPass) != VK_SUCCESS) {
            return false;
        }
    }

    // 2. TBDR Offscreen 3D Scene Pass (Transient lazily-allocated depth with CLEAR + DONT_CARE)
    {
        VkAttachmentDescription atts[2]{};
        atts[0].format = m_offscreenFormat;
        atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        atts[1].format = m_depthFormat;
        atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency deps[2]{};
        deps[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                   VK_ACCESS_SHADER_READ_BIT,
                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   VK_DEPENDENCY_BY_REGION_BIT};
        deps[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT};

        VkRenderPassCreateInfo rpInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpInfo.attachmentCount = 2;
        rpInfo.pAttachments = atts;
        rpInfo.subpassCount = 1;
        rpInfo.pSubpasses = &subpass;
        rpInfo.dependencyCount = 2;
        rpInfo.pDependencies = deps;
        if (vkCreateRenderPass(m_ctx.device(), &rpInfo, nullptr, &m_offscreenRenderPass) != VK_SUCCESS) {
            return false;
        }
    }

    // 3. TBDR Consolidated Swapchain Pass (Subpass 0: Upscale/Resolve/ShootBlur + preTransform, Subpass 1: HUD + preTransform)
    {
        VkAttachmentDescription colorAtt{};
        colorAtt.format = m_swapchain.format();
        colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
        colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        colorAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        colorAtt.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpasses[2]{};
        subpasses[0].pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpasses[0].colorAttachmentCount = 1;
        subpasses[0].pColorAttachments = &colorRef;

        subpasses[1].pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpasses[1].colorAttachmentCount = 1;
        subpasses[1].pColorAttachments = &colorRef;

        VkSubpassDependency deps[2]{};
        deps[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
        deps[1] = {0, 1, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_DEPENDENCY_BY_REGION_BIT};

        VkRenderPassCreateInfo rpInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpInfo.attachmentCount = 1;
        rpInfo.pAttachments = &colorAtt;
        rpInfo.subpassCount = 2;
        rpInfo.pSubpasses = subpasses;
        rpInfo.dependencyCount = 2;
        rpInfo.pDependencies = deps;
        if (vkCreateRenderPass(m_ctx.device(), &rpInfo, nullptr, &m_resolveRenderPass) != VK_SUCCESS) {
            return false;
        }
    }

    return true;
}

bool ForwardRenderer::createShadowTarget() {
    const u32 res = m_quality.shadowMapResolution;
    VkImageCreateInfo imgInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imgInfo.imageType = VK_IMAGE_TYPE_2D;
    imgInfo.format = m_shadowFormat;
    imgInfo.extent = {res, res, 1};
    imgInfo.mipLevels = 1;
    imgInfo.arrayLayers = 1;
    imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

    VmaAllocationCreateInfo aInfo{};
    aInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(m_ctx.allocator(), &imgInfo, &aInfo, &m_shadowTarget.image, &m_shadowTarget.alloc, nullptr) != VK_SUCCESS) {
        return false;
    }

    VkImageViewCreateInfo ivInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivInfo.image = m_shadowTarget.image;
    ivInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivInfo.format = m_shadowFormat;
    ivInfo.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(m_ctx.device(), &ivInfo, nullptr, &m_shadowTarget.view) != VK_SUCCESS) {
        return false;
    }

    VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbInfo.renderPass = m_shadowRenderPass;
    fbInfo.attachmentCount = 1;
    fbInfo.pAttachments = &m_shadowTarget.view;
    fbInfo.width = res;
    fbInfo.height = res;
    fbInfo.layers = 1;
    return vkCreateFramebuffer(m_ctx.device(), &fbInfo, nullptr, &m_shadowFB) == VK_SUCCESS;
}

void ForwardRenderer::destroyShadowTarget() {
    if (m_shadowFB != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(m_ctx.device(), m_shadowFB, nullptr);
        m_shadowFB = VK_NULL_HANDLE;
    }
    if (m_shadowTarget.view != VK_NULL_HANDLE) {
        vkDestroyImageView(m_ctx.device(), m_shadowTarget.view, nullptr);
        m_shadowTarget.view = VK_NULL_HANDLE;
    }
    if (m_shadowTarget.image != VK_NULL_HANDLE) {
        vmaDestroyImage(m_ctx.allocator(), m_shadowTarget.image, m_shadowTarget.alloc);
        m_shadowTarget.image = VK_NULL_HANDLE;
    }
}

bool ForwardRenderer::createSizeDependentTargets() {
    const VkExtent2D phys = m_swapchain.physicalExtent();
    const VkExtent2D logi = m_swapchain.logicalExtent();

    m_offscreenExtent.width = std::max(64u, static_cast<u32>(static_cast<f32>(logi.width) * m_quality.resolutionScale));
    m_offscreenExtent.height = std::max(64u, static_cast<u32>(static_cast<f32>(logi.height) * m_quality.resolutionScale));

    VkImageCreateInfo depthInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    depthInfo.imageType = VK_IMAGE_TYPE_2D;
    depthInfo.format = m_depthFormat;
    depthInfo.extent = {m_offscreenExtent.width, m_offscreenExtent.height, 1};
    depthInfo.mipLevels = 1;
    depthInfo.arrayLayers = 1;
    depthInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    depthInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    depthInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;

    VmaAllocationCreateInfo depthAllocInfo{};
    depthAllocInfo.usage = m_ctx.supportsLazilyAllocated()
        ? VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED
        : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(m_ctx.allocator(), &depthInfo, &depthAllocInfo,
                       &m_transientDepth.image, &m_transientDepth.alloc, nullptr) != VK_SUCCESS) {
        depthAllocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(m_ctx.allocator(), &depthInfo, &depthAllocInfo,
                           &m_transientDepth.image, &m_transientDepth.alloc, nullptr) != VK_SUCCESS) {
            return false;
        }
    }

    VkImageViewCreateInfo divInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    divInfo.image = m_transientDepth.image;
    divInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    divInfo.format = m_depthFormat;
    divInfo.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(m_ctx.device(), &divInfo, nullptr, &m_transientDepth.view) != VK_SUCCESS) {
        return false;
    }

    {
        VkImageCreateInfo cInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        cInfo.imageType = VK_IMAGE_TYPE_2D;
        cInfo.format = m_offscreenFormat;
        cInfo.extent = {m_offscreenExtent.width, m_offscreenExtent.height, 1};
        cInfo.mipLevels = 1;
        cInfo.arrayLayers = 1;
        cInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        cInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        cInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

        VmaAllocationCreateInfo caInfo{};
        caInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(m_ctx.allocator(), &cInfo, &caInfo, &m_offscreenColor.image, &m_offscreenColor.alloc, nullptr) != VK_SUCCESS) {
            return false;
        }

        VkImageViewCreateInfo civ{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        civ.image = m_offscreenColor.image;
        civ.viewType = VK_IMAGE_VIEW_TYPE_2D;
        civ.format = m_offscreenFormat;
        civ.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(m_ctx.device(), &civ, nullptr, &m_offscreenColor.view) != VK_SUCCESS) {
            return false;
        }

        VkImageView offAtts[2] = {m_offscreenColor.view, m_transientDepth.view};
        VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbInfo.renderPass = m_offscreenRenderPass;
        fbInfo.attachmentCount = 2;
        fbInfo.pAttachments = offAtts;
        fbInfo.width = m_offscreenExtent.width;
        fbInfo.height = m_offscreenExtent.height;
        fbInfo.layers = 1;
        if (vkCreateFramebuffer(m_ctx.device(), &fbInfo, nullptr, &m_offscreenFB) != VK_SUCCESS) {
            return false;
        }
    }

    const u32 scCount = m_swapchain.imageCount();
    m_resolveFBs.resize(scCount, VK_NULL_HANDLE);
    m_renderFinishedSemaphores.resize(scCount, VK_NULL_HANDLE);
    VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};

    for (u32 i = 0; i < scCount; ++i) {
        VkImageView resAtt = m_swapchain.imageView(i);
        VkFramebufferCreateInfo rfbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        rfbInfo.renderPass = m_resolveRenderPass;
        rfbInfo.attachmentCount = 1;
        rfbInfo.pAttachments = &resAtt;
        rfbInfo.width = phys.width;
        rfbInfo.height = phys.height;
        rfbInfo.layers = 1;
        if (vkCreateFramebuffer(m_ctx.device(), &rfbInfo, nullptr, &m_resolveFBs[i]) != VK_SUCCESS) {
            return false;
        }
        if (vkCreateSemaphore(m_ctx.device(), &semInfo, nullptr, &m_renderFinishedSemaphores[i]) != VK_SUCCESS) {
            return false;
        }
    }

    VkDescriptorImageInfo resImg{m_linearClampSampler, m_offscreenColor.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet resWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_resolveSet, 0, 0, 1,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &resImg, nullptr, nullptr};
    vkUpdateDescriptorSets(m_ctx.device(), 1, &resWrite, 0, nullptr);

    return true;
}

void ForwardRenderer::destroySizeDependentTargets() {
    for (VkSemaphore sem : m_renderFinishedSemaphores) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(m_ctx.device(), sem, nullptr);
        }
    }
    m_renderFinishedSemaphores.clear();

    for (VkFramebuffer fb : m_resolveFBs) {
        if (fb != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(m_ctx.device(), fb, nullptr);
        }
    }
    m_resolveFBs.clear();

    if (m_offscreenFB != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(m_ctx.device(), m_offscreenFB, nullptr);
        m_offscreenFB = VK_NULL_HANDLE;
    }

    if (m_offscreenColor.view != VK_NULL_HANDLE) {
        vkDestroyImageView(m_ctx.device(), m_offscreenColor.view, nullptr);
        m_offscreenColor.view = VK_NULL_HANDLE;
    }
    if (m_offscreenColor.image != VK_NULL_HANDLE) {
        vmaDestroyImage(m_ctx.allocator(), m_offscreenColor.image, m_offscreenColor.alloc);
        m_offscreenColor.image = VK_NULL_HANDLE;
    }

    if (m_transientDepth.view != VK_NULL_HANDLE) {
        vkDestroyImageView(m_ctx.device(), m_transientDepth.view, nullptr);
        m_transientDepth.view = VK_NULL_HANDLE;
    }
    if (m_transientDepth.image != VK_NULL_HANDLE) {
        vmaDestroyImage(m_ctx.allocator(), m_transientDepth.image, m_transientDepth.alloc);
        m_transientDepth.image = VK_NULL_HANDLE;
    }
}

void ForwardRenderer::recreateSwapchain() {
    m_framebufferResized = false;
    vkDeviceWaitIdle(m_ctx.device());
    destroySizeDependentTargets();
    m_swapchain.destroy(m_ctx);
    m_swapchain.create(m_ctx, m_platform->getWindowExtent(), m_preferFifo);
    createSizeDependentTargets();
    if (m_platform) {
        const VkExtent2D phys = m_swapchain.physicalExtent();
        const VkExtent2D logi = m_swapchain.logicalExtent();
        m_platform->logInfo("Swapchain", "Recreated: phys=%ux%u logi=%ux%u images=%u mode=%s preTransform=0x%x",
                            phys.width, phys.height, logi.width, logi.height,
                            m_swapchain.imageCount(), presentModeName(m_swapchain.presentMode()),
                            static_cast<u32>(m_swapchain.preTransform()));
    }
}

void ForwardRenderer::updateGlobalDescriptorSets() {
    for (u32 i = 0; i < kFramesInFlight; ++i) {
        const FrameSlot& s = m_frames.slot(i);
        VkDescriptorBufferInfo uboInfo{s.frameUboBuffer, 0, sizeof(GPUFrameUBO)};
        VkDescriptorBufferInfo ssboInfo{s.instanceSsboBuffer, 0, sizeof(GPUInstanceData) * kMaxVisibleInstances};
        VkDescriptorImageInfo shadowInfo{m_shadowSampler, m_shadowTarget.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo cubeInfo{m_cubeSampler, m_envCubemap.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

        VkWriteDescriptorSet writes[4]{};
        writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.globalSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &uboInfo, nullptr};
        writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.globalSet, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &ssboInfo, nullptr};
        writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.globalSet, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shadowInfo, nullptr, nullptr};
        writes[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.globalSet, 3, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &cubeInfo, nullptr, nullptr};
        vkUpdateDescriptorSets(m_ctx.device(), 4, writes, 0, nullptr);
    }
}

bool ForwardRenderer::loadShaderModule(const PlatformServices& platform, const char* path, VkShaderModule& outMod) {
    std::vector<u8> code;
    if (!platform.readBinaryAsset(path, code) || code.empty() || (code.size() % 4) != 0) {
        platform.logError("Renderer", "Failed to load SPIR-V shader: %s", path);
        return false;
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size();
    info.pCode = reinterpret_cast<const u32*>(code.data());
    return vkCreateShaderModule(m_ctx.device(), &info, nullptr, &outMod) == VK_SUCCESS;
}

bool ForwardRenderer::createPipelines(const PlatformServices& platform) {
    {
        VkPushConstantRange shadowPC{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &m_globalSetLayout;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &shadowPC;
        if (vkCreatePipelineLayout(m_ctx.device(), &info, nullptr, &m_shadowPipeLayout) != VK_SUCCESS) {
            return false;
        }
    }
    {
        VkDescriptorSetLayout sets[2] = {m_globalSetLayout, m_materialSetLayout};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 2;
        info.pSetLayouts = sets;
        if (vkCreatePipelineLayout(m_ctx.device(), &info, nullptr, &m_pbrPipeLayout) != VK_SUCCESS) {
            return false;
        }
    }
    {
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &m_globalSetLayout;
        if (vkCreatePipelineLayout(m_ctx.device(), &info, nullptr, &m_tracerPipeLayout) != VK_SUCCESS) {
            return false;
        }
    }
    {
        VkPushConstantRange pc{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(glm::mat4) + sizeof(glm::vec4)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &m_singleTexSetLayout;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(m_ctx.device(), &info, nullptr, &m_resolvePipeLayout) != VK_SUCCESS) {
            return false;
        }
    }
    {
        VkPushConstantRange pc{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4) + sizeof(glm::vec4)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &m_singleTexSetLayout;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(m_ctx.device(), &info, nullptr, &m_hudPipeLayout) != VK_SUCCESS) {
            return false;
        }
    }

    VkShaderModule shadowVert = VK_NULL_HANDLE;
    VkShaderModule pbrVert = VK_NULL_HANDLE, pbrFrag = VK_NULL_HANDLE;
    VkShaderModule skyVert = VK_NULL_HANDLE, skyFrag = VK_NULL_HANDLE;
    VkShaderModule tracerVert = VK_NULL_HANDLE, tracerFrag = VK_NULL_HANDLE;
    VkShaderModule partVert = VK_NULL_HANDLE, partFrag = VK_NULL_HANDLE;
    VkShaderModule resVert = VK_NULL_HANDLE, resFrag = VK_NULL_HANDLE;
    VkShaderModule hudVert = VK_NULL_HANDLE, hudFrag = VK_NULL_HANDLE;

    if (!loadShaderModule(platform, "shaders/shadow.vert.spv", shadowVert) ||
        !loadShaderModule(platform, "shaders/pbr_forward.vert.spv", pbrVert) ||
        !loadShaderModule(platform, "shaders/pbr_forward.frag.spv", pbrFrag) ||
        !loadShaderModule(platform, "shaders/skybox.vert.spv", skyVert) ||
        !loadShaderModule(platform, "shaders/skybox.frag.spv", skyFrag) ||
        !loadShaderModule(platform, "shaders/tracer.vert.spv", tracerVert) ||
        !loadShaderModule(platform, "shaders/tracer.frag.spv", tracerFrag) ||
        !loadShaderModule(platform, "shaders/particle.vert.spv", partVert) ||
        !loadShaderModule(platform, "shaders/particle.frag.spv", partFrag) ||
        !loadShaderModule(platform, "shaders/resolve.vert.spv", resVert) ||
        !loadShaderModule(platform, "shaders/resolve.frag.spv", resFrag) ||
        !loadShaderModule(platform, "shaders/hud.vert.spv", hudVert) ||
        !loadShaderModule(platform, "shaders/hud.frag.spv", hudFrag)) {
        return false;
    }

    const VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynInfo{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynInfo.dynamicStateCount = 2;
    dynInfo.pDynamicStates = dynStates;

    VkPipelineViewportStateCreateInfo vpState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vpState.viewportCount = 1;
    vpState.scissorCount = 1;

    VkPipelineMultisampleStateCreateInfo msInfo{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    msInfo.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineInputAssemblyStateCreateInfo iaInfo{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    iaInfo.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    // 1. Shadow pipeline (calibrated bias avoids peter-panning & acne with slope-scaled normal offset)
    {
        VkVertexInputBindingDescription bind{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 1;
        vi.pVertexAttributeDescriptions = &attr;

        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_BACK_BIT;
        rast.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rast.depthBiasEnable = VK_TRUE;
        rast.depthBiasConstantFactor = 0.65f;
        rast.depthBiasSlopeFactor = 1.25f;
        rast.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
        stage.module = shadowVert;
        stage.pName = "main";

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 1;
        gp.pStages = &stage;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pDepthStencilState = &ds;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_shadowPipeLayout;
        gp.renderPass = m_shadowRenderPass;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_shadowPipeline) != VK_SUCCESS) {
            return false;
        }
    }

    // 2. PBR Forward pipeline (5 vertex attributes including uv1)
    {
        VkVertexInputBindingDescription bind{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[5] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(Vertex, pos)},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(Vertex, normal)},
            {2, 0, VK_FORMAT_R32G32_SFLOAT,       offsetof(Vertex, uv0)},
            {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
            {4, 0, VK_FORMAT_R32G32_SFLOAT,       offsetof(Vertex, uv1)},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 5;
        vi.pVertexAttributeDescriptions = attrs;

        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_BACK_BIT;
        rast.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rast.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.colorWriteMask = 0xF;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blendAtt;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, pbrVert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, pbrFrag, "main", nullptr};

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_pbrPipeLayout;
        gp.renderPass = m_offscreenRenderPass;
        gp.subpass = 0;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_pbrOffscreenPipeline) != VK_SUCCESS) {
            return false;
        }
    }

    // 2b. Procedural Tactical Skybox pipeline (early-Z at depth=1.0, no depth write)
    {
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_NONE;
        rast.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.colorWriteMask = 0xF;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blendAtt;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, skyVert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, skyFrag, "main", nullptr};

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_tracerPipeLayout;
        gp.renderPass = m_offscreenRenderPass;
        gp.subpass = 0;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_skyOffscreenPipeline) != VK_SUCCESS) {
            return false;
        }
    }

    // 3. Tracer / Impact Spark / Muzzle Flash pipeline (additive-alpha blended, depth-tested, no depth write)
    {
        VkVertexInputBindingDescription bind{0, sizeof(TracerVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[2] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(TracerVertex, pos)},
            {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(TracerVertex, color)},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 2;
        vi.pVertexAttributeDescriptions = attrs;

        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_NONE;
        rast.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.blendEnable = VK_TRUE;
        blendAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAtt.colorBlendOp = VK_BLEND_OP_ADD;
        blendAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAtt.alphaBlendOp = VK_BLEND_OP_ADD;
        blendAtt.colorWriteMask = 0xF;

        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blendAtt;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, tracerVert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, tracerFrag, "main", nullptr};

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_tracerPipeLayout;
        gp.renderPass = m_offscreenRenderPass;
        gp.subpass = 0;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_tracerOffscreenPipeline) != VK_SUCCESS) {
            return false;
        }
    }

    // 3b. Particle / Gunsmoke / Bullet-Hole Decal pipeline (alpha-blended, depth-tested, no depth write)
    {
        VkVertexInputBindingDescription bind{0, sizeof(ParticleVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[4] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(ParticleVertex, pos)},
            {1, 0, VK_FORMAT_R32G32_SFLOAT,       offsetof(ParticleVertex, uv)},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleVertex, color)},
            {3, 0, VK_FORMAT_R32_SFLOAT,          offsetof(ParticleVertex, mode)},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 4;
        vi.pVertexAttributeDescriptions = attrs;

        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_NONE;
        rast.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.blendEnable = VK_TRUE;
        blendAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAtt.colorBlendOp = VK_BLEND_OP_ADD;
        blendAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAtt.alphaBlendOp = VK_BLEND_OP_ADD;
        blendAtt.colorWriteMask = 0xF;

        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blendAtt;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, partVert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, partFrag, "main", nullptr};

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_tracerPipeLayout;
        gp.renderPass = m_offscreenRenderPass;
        gp.subpass = 0;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_particleOffscreenPipeline) != VK_SUCCESS) {
            return false;
        }
    }

    // 4. Resolve fullscreen triangle pipeline (Subpass 0 of m_resolveRenderPass)
    {
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_NONE;
        rast.lineWidth = 1.0f;

        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.colorWriteMask = 0xF;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blendAtt;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, resVert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, resFrag, "main", nullptr};

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_resolvePipeLayout;
        gp.renderPass = m_resolveRenderPass;
        gp.subpass = 0;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_resolvePipeline) != VK_SUCCESS) {
            return false;
        }
    }

    // 5. HUD pipeline (Subpass 1 of m_resolveRenderPass — stays in on-chip tile memory!)
    {
        VkVertexInputBindingDescription bind{0, sizeof(HudVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[3] = {
            {0, 0, VK_FORMAT_R32G32_SFLOAT,       offsetof(HudVertex, posPx)},
            {1, 0, VK_FORMAT_R32G32_SFLOAT,       offsetof(HudVertex, uv)},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(HudVertex, color)},
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 3;
        vi.pVertexAttributeDescriptions = attrs;

        VkPipelineRasterizationStateCreateInfo rast{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rast.polygonMode = VK_POLYGON_MODE_FILL;
        rast.cullMode = VK_CULL_MODE_NONE;
        rast.lineWidth = 1.0f;

        VkPipelineColorBlendAttachmentState blendAtt{};
        blendAtt.blendEnable = VK_TRUE;
        blendAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAtt.colorBlendOp = VK_BLEND_OP_ADD;
        blendAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAtt.alphaBlendOp = VK_BLEND_OP_ADD;
        blendAtt.colorWriteMask = 0xF;

        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &blendAtt;

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, hudVert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, hudFrag, "main", nullptr};

        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &iaInfo;
        gp.pViewportState = &vpState;
        gp.pRasterizationState = &rast;
        gp.pMultisampleState = &msInfo;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dynInfo;
        gp.layout = m_hudPipeLayout;
        gp.renderPass = m_resolveRenderPass;
        gp.subpass = 1;
        if (vkCreateGraphicsPipelines(m_ctx.device(), m_pipelineCache.handle(), 1, &gp, nullptr, &m_hudResolvePipeline) != VK_SUCCESS) {
            return false;
        }
    }

    vkDestroyShaderModule(m_ctx.device(), shadowVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), pbrVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), pbrFrag, nullptr);
    vkDestroyShaderModule(m_ctx.device(), skyVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), skyFrag, nullptr);
    vkDestroyShaderModule(m_ctx.device(), tracerVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), tracerFrag, nullptr);
    vkDestroyShaderModule(m_ctx.device(), partVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), partFrag, nullptr);
    vkDestroyShaderModule(m_ctx.device(), resVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), resFrag, nullptr);
    vkDestroyShaderModule(m_ctx.device(), hudVert, nullptr);
    vkDestroyShaderModule(m_ctx.device(), hudFrag, nullptr);

    return true;
}

void ForwardRenderer::renderFrame(const FpsController& fps,
                                  const WeaponViewmodel& viewmodel,
                                  const PhysicsWorld& physics,
                                  TelemetryHud& hud,
                                  const InputState& input,
                                  f32 timeSec,
                                  f32 fpsValue,
                                  f32 frameTimeMs,
                                  f32 fireFlash,
                                  f32 reloadFlash,
                                  f32 qualityFlash,
                                  const char* audioStatus,
                                  bool isAndroid) {
    if (m_framebufferResized) {
        recreateSwapchain();
    }

    FrameSlot& frame = m_frames.slot(m_frameIndex);
    vkWaitForFences(m_ctx.device(), 1, &frame.inFlight, VK_TRUE, UINT64_MAX);

    u32 imageIndex = 0;
    VkResult acq = vkAcquireNextImageKHR(m_ctx.device(), m_swapchain.handle(), UINT64_MAX,
                                         frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain();
        return;
    }

    vkResetFences(m_ctx.device(), 1, &frame.inFlight);

    const VkExtent2D phys = m_swapchain.physicalExtent();
    const VkExtent2D logi = m_swapchain.logicalExtent();

    const f32 aspect = static_cast<f32>(logi.width) / std::max(1.0f, static_cast<f32>(logi.height));
    glm::mat4 proj = glm::perspective(glm::radians(fps.currentFovDegrees()), aspect, 0.08f, 180.0f);
    proj[1][1] *= -1.0f;
    const glm::mat4 view = fps.viewMatrix();
    const glm::mat4 viewProj = proj * view;
    const glm::mat4 vmViewProj = viewmodel.weaponViewProjMatrix(fps, aspect);
    const glm::mat4 invViewProj = glm::inverse(viewProj);

    // Texel-snapped directional shadow camera eliminates shadow edge swimming during movement
    const glm::vec3 sunDir = glm::normalize(glm::vec3(0.45f, 0.80f, 0.38f));
    const glm::vec3 rawFocus = fps.eyePosition() + fps.forwardDir() * 14.0f;
    constexpr f32 kShadowHalfExtent = 24.0f;
    const f32 shadowTexelWorld = (kShadowHalfExtent * 2.0f) / static_cast<f32>(std::max(1u, m_quality.shadowMapResolution));

    const glm::mat4 baseLightView = glm::lookAt(sunDir * 44.0f, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    glm::vec4 focusLS = baseLightView * glm::vec4(rawFocus, 1.0f);
    focusLS.x = std::floor(focusLS.x / shadowTexelWorld) * shadowTexelWorld;
    focusLS.y = std::floor(focusLS.y / shadowTexelWorld) * shadowTexelWorld;
    const glm::vec3 snappedFocus = glm::vec3(glm::inverse(baseLightView) * focusLS);

    const glm::mat4 lightView = glm::lookAt(snappedFocus + sunDir * 44.0f, snappedFocus, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::mat4 lightProj = glm::ortho(-kShadowHalfExtent, kShadowHalfExtent, -kShadowHalfExtent, kShadowHalfExtent, 1.0f, 92.0f);
    lightProj[1][1] *= -1.0f;
    const glm::mat4 lightViewProj = lightProj * lightView;

    FrustumPlane frustum[6];
    extractFrustumPlanes(viewProj, frustum);
    FrustumPlane shadowFrustum[6];
    extractFrustumPlanes(lightViewProj, shadowFrustum);

    m_drawBatches.clear();
    m_viewmodelBatches.clear();
    m_shadowBatches.clear();

    GPUInstanceData* gpuInstances = static_cast<GPUInstanceData*>(frame.instanceSsboMapped);
    u32 gpuInstCount = 0;
    u32 culledCount = 0;

    for (u32 i = 0; i < static_cast<u32>(m_worldInstances.size()); ++i) {
        const SceneInstance& inst = m_worldInstances[i];
        if (!aabbInFrustum(inst.worldBounds, frustum)) {
            ++culledCount;
            continue;
        }
        if (gpuInstCount >= kMaxVisibleInstances) {
            break;
        }

        const u32 slotIdx = gpuInstCount++;
        std::memcpy(gpuInstances[slotIdx].model, &inst.model[0][0], sizeof(f32) * 16);
        gpuInstances[slotIdx].materialAndFlags[0] = inst.materialIndex;
        gpuInstances[slotIdx].materialAndFlags[1] = inst.useLightmap ? 1u : 0u;
        gpuInstances[slotIdx].materialAndFlags[2] = 0;
        gpuInstances[slotIdx].materialAndFlags[3] = 0;

        const MeshSubmesh& sub = m_submeshes[inst.submeshIndex];
        if (!m_drawBatches.empty() &&
            m_drawBatches[m_drawBatches.size() - 1].firstIndex == sub.firstIndex &&
            m_drawBatches[m_drawBatches.size() - 1].vertexOffset == sub.vertexOffset &&
            m_drawBatches[m_drawBatches.size() - 1].materialIndex == inst.materialIndex &&
            m_drawBatches[m_drawBatches.size() - 1].firstInstance + m_drawBatches[m_drawBatches.size() - 1].instanceCount == slotIdx) {
            m_drawBatches[m_drawBatches.size() - 1].instanceCount += 1;
        } else {
            m_drawBatches.push_back({sub.firstIndex, sub.indexCount, sub.vertexOffset, inst.materialIndex, slotIdx, 1});
        }
    }

    // Frustum-culled directional shadow caster batches
    for (u32 i = 0; i < static_cast<u32>(m_worldInstances.size()); ++i) {
        const SceneInstance& inst = m_worldInstances[i];
        if (!inst.castsShadow || gpuInstCount >= kMaxVisibleInstances) {
            continue;
        }
        if (!aabbInFrustum(inst.worldBounds, shadowFrustum)) {
            continue;
        }
        const u32 slotIdx = gpuInstCount++;
        std::memcpy(gpuInstances[slotIdx].model, &inst.model[0][0], sizeof(f32) * 16);
        gpuInstances[slotIdx].materialAndFlags[0] = inst.materialIndex;
        gpuInstances[slotIdx].materialAndFlags[1] = 0;
        gpuInstances[slotIdx].materialAndFlags[2] = 0;
        gpuInstances[slotIdx].materialAndFlags[3] = 0;

        const MeshSubmesh& sub = m_submeshes[inst.submeshIndex];
        if (!m_shadowBatches.empty() &&
            m_shadowBatches[m_shadowBatches.size() - 1].firstIndex == sub.firstIndex &&
            m_shadowBatches[m_shadowBatches.size() - 1].vertexOffset == sub.vertexOffset &&
            m_shadowBatches[m_shadowBatches.size() - 1].firstInstance + m_shadowBatches[m_shadowBatches.size() - 1].instanceCount == slotIdx) {
            m_shadowBatches[m_shadowBatches.size() - 1].instanceCount += 1;
        } else {
            m_shadowBatches.push_back({sub.firstIndex, sub.indexCount, sub.vertexOffset, inst.materialIndex, slotIdx, 1});
        }
    }

    // Instanced 3D ejecting brass shell casings
    if (m_hasShellMesh && physics.shellCount() > 0 && gpuInstCount < kMaxVisibleInstances) {
        const u32 shCnt = physics.shellCount();
        const EjectedShell* shells = physics.shells();
        const MeshSubmesh& sub = m_submeshes[m_shellSubmeshIndex];
        const u32 batchStart = gpuInstCount;
        u32 spawned = 0;
        for (u32 i = 0; i < shCnt && gpuInstCount < kMaxVisibleInstances; ++i) {
            const EjectedShell& sh = shells[i];
            glm::mat4 sm = glm::translate(glm::mat4(1.0f), sh.pos);
            sm = glm::rotate(sm, sh.rotEuler.y, {0.0f, 1.0f, 0.0f});
            sm = glm::rotate(sm, sh.rotEuler.x, {1.0f, 0.0f, 0.0f});
            sm = glm::rotate(sm, sh.rotEuler.z, {0.0f, 0.0f, 1.0f});
            const u32 slotIdx = gpuInstCount++;
            std::memcpy(gpuInstances[slotIdx].model, &sm[0][0], sizeof(f32) * 16);
            gpuInstances[slotIdx].materialAndFlags[0] = m_shellMaterialIndex;
            gpuInstances[slotIdx].materialAndFlags[1] = 0;
            gpuInstances[slotIdx].materialAndFlags[2] = 0;
            gpuInstances[slotIdx].materialAndFlags[3] = 0;
            ++spawned;
        }
        if (spawned > 0) {
            m_drawBatches.push_back({sub.firstIndex, sub.indexCount, sub.vertexOffset, m_shellMaterialIndex, batchStart, spawned});
        }
    }

    // Dedicated 1P weapon viewmodel batches (uses weaponViewProjMatrix & [0.0, 0.08] depth range)
    if (!m_viewmodelParts.empty()) {
        const glm::mat4 weaponRoot = viewmodel.weaponRootMatrix(fps);
        for (const SceneInstance& part : m_viewmodelParts) {
            if (gpuInstCount >= kMaxVisibleInstances) {
                break;
            }
            const MeshSubmesh& sub = m_submeshes[part.submeshIndex];
            const glm::mat4 model = weaponRoot * viewmodel.partLocalTransform(part.partRole) * part.model;
            const u32 slotIdx = gpuInstCount++;
            std::memcpy(gpuInstances[slotIdx].model, &model[0][0], sizeof(f32) * 16);
            gpuInstances[slotIdx].materialAndFlags[0] = part.materialIndex;
            gpuInstances[slotIdx].materialAndFlags[1] = 0;
            gpuInstances[slotIdx].materialAndFlags[2] = 1; // isViewmodel
            gpuInstances[slotIdx].materialAndFlags[3] = 0;
            m_viewmodelBatches.push_back({sub.firstIndex, sub.indexCount, sub.vertexOffset, part.materialIndex, slotIdx, 1});
        }
    }

    GPUFrameUBO ubo{};
    std::memcpy(ubo.viewProj, &viewProj[0][0], sizeof(f32) * 16);
    std::memcpy(ubo.viewmodelViewProj, &vmViewProj[0][0], sizeof(f32) * 16);
    std::memcpy(ubo.invViewProj, &invViewProj[0][0], sizeof(f32) * 16);
    const glm::mat4 pbrPreRot(1.0f);
    std::memcpy(ubo.preTransform, &pbrPreRot[0][0], sizeof(f32) * 16);
    std::memcpy(ubo.lightViewProj, &lightViewProj[0][0], sizeof(f32) * 16);

    const glm::vec3 eye = fps.eyePosition();
    ubo.cameraPos[0] = eye.x; ubo.cameraPos[1] = eye.y; ubo.cameraPos[2] = eye.z; ubo.cameraPos[3] = timeSec;
    ubo.sunDir[0] = sunDir.x; ubo.sunDir[1] = sunDir.y; ubo.sunDir[2] = sunDir.z; ubo.sunDir[3] = 3.25f;

    const f32 flash = viewmodel.muzzleFlashIntensity();
    ubo.sunColor[0] = 1.0f;
    ubo.sunColor[1] = 0.94f;
    ubo.sunColor[2] = 0.86f;
    ubo.sunColor[3] = 0.48f;

    // Sky / warm sunlit concrete ground / atmospheric horizon / distance aerial fog
    ubo.shCoeffs[0][0] = 0.34f; ubo.shCoeffs[0][1] = 0.46f; ubo.shCoeffs[0][2] = 0.66f; ubo.shCoeffs[0][3] = 1.0f;
    ubo.shCoeffs[1][0] = 0.22f; ubo.shCoeffs[1][1] = 0.20f; ubo.shCoeffs[1][2] = 0.17f; ubo.shCoeffs[1][3] = 1.0f;
    ubo.shCoeffs[2][0] = 0.44f; ubo.shCoeffs[2][1] = 0.48f; ubo.shCoeffs[2][2] = 0.54f; ubo.shCoeffs[2][3] = 1.0f;
    ubo.shCoeffs[3][0] = 0.36f; ubo.shCoeffs[3][1] = 0.42f; ubo.shCoeffs[3][2] = 0.50f; ubo.shCoeffs[3][3] = 1.0f;

    // Keep offscreen linear (hardware sRGB-encodes when m_offscreenIsSrgb == true; resolve pass handles swapchain sRGB)
    ubo.shadowParams[0] = 1.0f / static_cast<f32>(m_quality.shadowMapResolution);
    ubo.shadowParams[1] = 0.0012f;
    ubo.shadowParams[2] = 0.018f;
    ubo.shadowParams[3] = 0.0f;

    const glm::vec3 muzzlePos = viewmodel.muzzleWorldPos(fps) + fps.forwardDir() * 0.12f;
    ubo.muzzleLightPosRadius[0] = muzzlePos.x;
    ubo.muzzleLightPosRadius[1] = muzzlePos.y;
    ubo.muzzleLightPosRadius[2] = muzzlePos.z;
    ubo.muzzleLightPosRadius[3] = 7.5f;
    ubo.muzzleLightColorInt[0] = 1.0f;
    ubo.muzzleLightColorInt[1] = 0.70f;
    ubo.muzzleLightColorInt[2] = 0.30f;
    ubo.muzzleLightColorInt[3] = flash * 12.0f;
    std::memcpy(frame.frameUboMapped, &ubo, sizeof(ubo));

    // Copy zero-allocation tracer/spark/flash & smoke/decal vertices
    const u32 tracerVertCount = std::min(physics.effectVertexCount(), static_cast<u32>(PhysicsWorld::kMaxTracerVertices));
    if (tracerVertCount > 0) {
        std::memcpy(frame.tracerVertexMapped, physics.effectVertices(), tracerVertCount * sizeof(TracerVertex));
    }
    const u32 particleVertCount = std::min(physics.particleVertexCount(), static_cast<u32>(PhysicsWorld::kMaxParticleVertices));
    if (particleVertCount > 0) {
        std::memcpy(frame.particleVertexMapped, physics.particleVertices(), particleVertCount * sizeof(ParticleVertex));
    }

    TelemetrySnapshot snap;
    snap.fps = fpsValue;
    snap.frameTimeMs = frameTimeMs;
    snap.drawCalls = m_lastDrawCalls;
    snap.culledObjects = m_lastCulledCount;
    snap.totalObjects = static_cast<u32>(m_worldInstances.size());
    snap.resolutionScale = m_quality.resolutionScale;
    snap.qualityName = m_quality.name;
    snap.gpuName = m_ctx.deviceName();
    snap.physicsBodies = physics.bodyCount();
    snap.lastHitDist = physics.lastHitDistance();
    snap.audioStatus = audioStatus;
    snap.mapName = m_loadedMapName.c_str();
    snap.weaponName = m_loadedWeaponName.c_str();
    snap.magAmmo = viewmodel.magAmmo();
    snap.reserveAmmo = viewmodel.reserveAmmo();
    snap.reloadProgress = viewmodel.reloadProgress();
    snap.reloading = viewmodel.isReloading();
    snap.fireFlash = fireFlash;
    snap.reloadFlash = reloadFlash;
    snap.qualityFlash = qualityFlash;
    snap.adsBlend = viewmodel.adsBlend();
    snap.astcActive = m_ctx.supportsAstcLdr();
    snap.isAndroid = isAndroid;
    hud.buildFrame(snap, input);

    const u32 hudVertCount = std::min(hud.vertexCount(), kMaxHudVertices);
    const u32 hudIdxCount = std::min(hud.indexCount(), kMaxHudIndices);
    if (hudVertCount > 0 && hudIdxCount > 0) {
        std::memcpy(frame.hudVertexMapped, hud.vertices(), hudVertCount * sizeof(HudVertex));
        std::memcpy(frame.hudIndexMapped, hud.indices(), hudIdxCount * sizeof(u16));
    }

    vkResetCommandPool(m_ctx.device(), frame.cmdPool, 0);
    VkCommandBuffer cmd = frame.cmd;
    VkCommandBufferBeginInfo bInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bInfo);

    u32 drawCallsThisFrame = 0;

    // Pass 1: Directional Shadow Map
    {
        VkClearValue clearDepth{};
        clearDepth.depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo rpBegin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpBegin.renderPass = m_shadowRenderPass;
        rpBegin.framebuffer = m_shadowFB;
        rpBegin.renderArea = {{0, 0}, {m_quality.shadowMapResolution, m_quality.shadowMapResolution}};
        rpBegin.clearValueCount = 1;
        rpBegin.pClearValues = &clearDepth;

        vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp{0.0f, 0.0f, static_cast<f32>(m_quality.shadowMapResolution), static_cast<f32>(m_quality.shadowMapResolution), 0.0f, 1.0f};
        VkRect2D sc{{0, 0}, {m_quality.shadowMapResolution, m_quality.shadowMapResolution}};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeLayout, 0, 1, &frame.globalSet, 0, nullptr);
        vkCmdPushConstants(cmd, m_shadowPipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &lightViewProj[0][0]);

        const VkDeviceSize vbOffset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &m_vertexBuffer, &vbOffset);
        vkCmdBindIndexBuffer(cmd, m_indexBuffer, 0, VK_INDEX_TYPE_UINT32);

        for (u32 b = 0; b < static_cast<u32>(m_shadowBatches.size()); ++b) {
            const BatchCmd& bc = m_shadowBatches[b];
            vkCmdDrawIndexed(cmd, bc.indexCount, bc.instanceCount, bc.firstIndex, bc.vertexOffset, bc.firstInstance);
            ++drawCallsThisFrame;
        }
        vkCmdEndRenderPass(cmd);
    }

    auto recordBatches = [&](VkCommandBuffer c, const FixedFrameBuffer<BatchCmd>& batches) {
        if (batches.empty()) {
            return;
        }
        const VkDeviceSize vbOffset = 0;
        vkCmdBindVertexBuffers(c, 0, 1, &m_vertexBuffer, &vbOffset);
        vkCmdBindIndexBuffer(c, m_indexBuffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pbrPipeLayout, 0, 1, &frame.globalSet, 0, nullptr);

        u32 boundMat = UINT32_MAX;
        for (u32 b = 0; b < static_cast<u32>(batches.size()); ++b) {
            const BatchCmd& bc = batches[b];
            if (bc.materialIndex != boundMat && bc.materialIndex < m_materials.size()) {
                boundMat = bc.materialIndex;
                vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pbrPipeLayout, 1, 1, &m_materials[boundMat].set, 0, nullptr);
            }
            vkCmdDrawIndexed(c, bc.indexCount, bc.instanceCount, bc.firstIndex, bc.vertexOffset, bc.firstInstance);
            ++drawCallsThisFrame;
        }
    };

    // Pass 2: Offscreen Scaled 3D Scene (Transient Depth)
    {
        VkClearValue clears[2]{};
        clears[0].color = {{0.18f, 0.24f, 0.34f, 1.0f}};
        clears[1].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rpBegin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpBegin.renderPass = m_offscreenRenderPass;
        rpBegin.framebuffer = m_offscreenFB;
        rpBegin.renderArea = {{0, 0}, m_offscreenExtent};
        rpBegin.clearValueCount = 2;
        rpBegin.pClearValues = clears;

        vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport worldVp{0.0f, 0.0f, static_cast<f32>(m_offscreenExtent.width), static_cast<f32>(m_offscreenExtent.height), 0.10f, 1.0f};
        VkRect2D sc{{0, 0}, m_offscreenExtent};
        vkCmdSetViewport(cmd, 0, 1, &worldVp);
        vkCmdSetScissor(cmd, 0, 1, &sc);

        // 1. Static world geometry + ejecting brass shells in [0.10, 1.0] depth range
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pbrOffscreenPipeline);
        recordBatches(cmd, m_drawBatches);

        // 2. Procedural tactical skybox (early-Z rejects occluded pixels at depth=1.0)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_skyOffscreenPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_tracerPipeLayout, 0, 1, &frame.globalSet, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        ++drawCallsThisFrame;

        // 3. Bullet-hole decals & warm-backlit gunsmoke wisps in [0.10, 1.0] depth range
        if (particleVertCount > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_particleOffscreenPipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_tracerPipeLayout, 0, 1, &frame.globalSet, 0, nullptr);
            const VkDeviceSize vbOffset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &frame.particleVertexBuffer, &vbOffset);
            vkCmdDraw(cmd, particleVertCount, 1, 0, 0);
            ++drawCallsThisFrame;
        }

        // 4. Bullet tracers, sparks & crossed-quad muzzle flash in [0.10, 1.0] depth range
        if (tracerVertCount > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_tracerOffscreenPipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_tracerPipeLayout, 0, 1, &frame.globalSet, 0, nullptr);
            const VkDeviceSize vbOffset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &frame.tracerVertexBuffer, &vbOffset);
            vkCmdDraw(cmd, tracerVertCount, 1, 0, 0);
            ++drawCallsThisFrame;
        }

        // 5. Dedicated 1P weapon viewmodel + holographic optic + gloved hands in [0.0, 0.08] depth range
        if (!m_viewmodelBatches.empty()) {
            VkViewport vmVp{0.0f, 0.0f, static_cast<f32>(m_offscreenExtent.width), static_cast<f32>(m_offscreenExtent.height), 0.0f, 0.08f};
            vkCmdSetViewport(cmd, 0, 1, &vmVp);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pbrOffscreenPipeline);
            recordBatches(cmd, m_viewmodelBatches);
        }

        vkCmdEndRenderPass(cmd);
    }

    // Pass 3: TBDR Consolidated Resolve (Subpass 0) + Crisp Native-Res HUD (Subpass 1) with preTransform
    {
        VkRenderPassBeginInfo rpBegin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpBegin.renderPass = m_resolveRenderPass;
        rpBegin.framebuffer = m_resolveFBs[imageIndex];
        rpBegin.renderArea = {{0, 0}, phys};

        vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp{0.0f, 0.0f, static_cast<f32>(phys.width), static_cast<f32>(phys.height), 0.0f, 1.0f};
        VkRect2D sc{{0, 0}, phys};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolvePipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolvePipeLayout, 0, 1, &m_resolveSet, 0, nullptr);
        struct {
            glm::mat4 preTransform;
            glm::vec4 params;
        } resPc{m_swapchain.preRotationMatrix(), {m_swapchain.isSrgb() ? 0.0f : 1.0f, viewmodel.shootBlurIntensity(), 0.0f, 0.0f}};
        vkCmdPushConstants(cmd, m_resolvePipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(resPc), &resPc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        ++drawCallsThisFrame;

        vkCmdNextSubpass(cmd, VK_SUBPASS_CONTENTS_INLINE);

        if (hudIdxCount > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_hudResolvePipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_hudPipeLayout, 0, 1, &m_hudFontSet, 0, nullptr);
            struct {
                glm::mat4 preTransform;
                glm::vec4 screenSize;
            } hudPc{m_swapchain.preRotationMatrix(), {static_cast<f32>(logi.width), static_cast<f32>(logi.height), 0.0f, 0.0f}};
            vkCmdPushConstants(cmd, m_hudPipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(hudPc), &hudPc);

            const VkDeviceSize vbOffset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &frame.hudVertexBuffer, &vbOffset);
            vkCmdBindIndexBuffer(cmd, frame.hudIndexBuffer, 0, VK_INDEX_TYPE_UINT16);
            vkCmdDrawIndexed(cmd, hudIdxCount, 1, 0, 0, 0);
            ++drawCallsThisFrame;
        }

        vkCmdEndRenderPass(cmd);
    }

    vkEndCommandBuffer(cmd);

    m_lastDrawCalls = drawCallsThisFrame;
    m_lastCulledCount = culledCount;

    const VkSemaphore renderDoneSem = m_renderFinishedSemaphores[imageIndex];
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &frame.imageAvailable;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &renderDoneSem;
    vkQueueSubmit(m_ctx.graphicsQueue(), 1, &submitInfo, frame.inFlight);

    VkSwapchainKHR scHandle = m_swapchain.handle();
    VkPresentInfoKHR presentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &renderDoneSem;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &scHandle;
    presentInfo.pImageIndices = &imageIndex;
    VkResult pres = vkQueuePresentKHR(m_ctx.graphicsQueue(), &presentInfo);

    if (acq == VK_SUBOPTIMAL_KHR || pres == VK_ERROR_OUT_OF_DATE_KHR ||
        pres == VK_SUBOPTIMAL_KHR || m_framebufferResized) {
        recreateSwapchain();
    }

    m_frameIndex = (m_frameIndex + 1) % kFramesInFlight;
}

} // namespace g68
