#pragma once

#include "engine/core/Types.hpp"
#include "engine/core/LinearArena.hpp"
#include "engine/core/PlatformServices.hpp"
#include "engine/assets/GltfLoader.hpp"
#include "engine/gameplay/FpsController.hpp"
#include "engine/gameplay/WeaponViewmodel.hpp"
#include "engine/gameplay/TelemetryHud.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/renderer/QualityProfile.hpp"
#include "engine/renderer/VulkanContext.hpp"
#include "engine/renderer/VulkanSwapchain.hpp"
#include "engine/renderer/PipelineCache.hpp"
#include "engine/renderer/FrameResources.hpp"
#include <glm/glm.hpp>
#include <vector>

namespace g68 {

struct GpuTexture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

struct GpuMaterial {
    VkBuffer uboBuffer = VK_NULL_HANDLE;
    VmaAllocation uboAlloc = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
};

struct BatchCmd {
    u32 firstIndex = 0;
    u32 indexCount = 0;
    i32 vertexOffset = 0;
    u32 materialIndex = 0;
    u32 firstInstance = 0;
    u32 instanceCount = 0;
};

class ForwardRenderer {
public:
    bool initDevice(const PlatformServices& platform, bool preferDiscreteGpu);

    bool initScene(const PlatformServices& platform,
                   bool preferFifo,
                   const LoadedSceneData& sceneData,
                   const TelemetryHud& hud);

    void shutdown(const PlatformServices& platform);

    void setQualityTier(QualityTier tier);
    QualityTier qualityTier() const noexcept { return m_quality.tier; }
    const GraphicsQualityProfile& qualityProfile() const noexcept { return m_quality; }

    void onWindowResized(Extent2D newExtent);

    void renderFrame(const FpsController& fps,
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
                     bool isAndroid);

    Extent2D logicalExtent() const noexcept {
        const VkExtent2D e = m_swapchain.logicalExtent();
        return {e.width, e.height};
    }

    bool supportsAstcLdr() const noexcept { return m_ctx.supportsAstcLdr(); }
    const char* gpuName() const noexcept { return m_ctx.deviceName(); }

private:
    bool createDescriptorLayoutsAndPool(u32 materialCount);
    bool uploadStaticGeometry(const LoadedSceneData& sceneData);
    bool uploadTexturesAndMaterials(const LoadedSceneData& sceneData, const TelemetryHud& hud);
    bool createSamplers();
    bool createRenderPasses();
    bool createPipelines(const PlatformServices& platform);
    bool createSizeDependentTargets();
    void destroySizeDependentTargets();
    void recreateSwapchain();
    bool createShadowTarget();
    void destroyShadowTarget();
    void updateGlobalDescriptorSets();
    void updateMaterialDescriptors();

    bool loadShaderModule(const PlatformServices& platform, const char* path, VkShaderModule& outMod);
    void transitionImageLayout(VkCommandBuffer cmd, VkImage img, VkImageLayout oldLayout,
                               VkImageLayout newLayout, VkImageAspectFlags aspect, u32 mipLevels);

    const PlatformServices* m_platform = nullptr;
    bool m_preferFifo = true;
    GraphicsQualityProfile m_quality = GraphicsQualityProfile::fromTier(QualityTier::Ultra_Flagship_120FPS);

    VulkanContext m_ctx;
    VulkanSwapchain m_swapchain;
    PipelineCache m_pipelineCache;
    FrameResources m_frames;
    u32 m_frameIndex = 0;
    bool m_framebufferResized = false;

    VkBuffer m_vertexBuffer = VK_NULL_HANDLE;
    VmaAllocation m_vertexAlloc = VK_NULL_HANDLE;
    VkBuffer m_indexBuffer = VK_NULL_HANDLE;
    VmaAllocation m_indexAlloc = VK_NULL_HANDLE;

    std::vector<MeshSubmesh> m_submeshes;
    std::vector<SceneInstance> m_worldInstances;
    std::vector<SceneInstance> m_viewmodelParts;
    std::string m_loadedMapName;
    std::string m_loadedWeaponName;
    u32 m_shellSubmeshIndex = 0;
    u32 m_shellMaterialIndex = 0;
    bool m_hasShellMesh = false;

    std::vector<GpuTexture> m_textures;
    GpuTexture m_fontTexture;
    std::vector<MaterialDesc> m_materialDescs;
    std::vector<GpuMaterial> m_materials;

    VkSampler m_colorSampler = VK_NULL_HANDLE;
    VkSampler m_shadowSampler = VK_NULL_HANDLE;
    VkSampler m_linearClampSampler = VK_NULL_HANDLE;

    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_globalSetLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_materialSetLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_singleTexSetLayout = VK_NULL_HANDLE;
    VkDescriptorSet m_resolveSet = VK_NULL_HANDLE;
    VkDescriptorSet m_hudFontSet = VK_NULL_HANDLE;

    VkFormat m_depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
    VkFormat m_shadowFormat = VK_FORMAT_D16_UNORM;
    VkFormat m_offscreenFormat = VK_FORMAT_R8G8B8A8_SRGB;

    VkRenderPass m_shadowRenderPass = VK_NULL_HANDLE;
    VkRenderPass m_directRenderPass = VK_NULL_HANDLE;
    VkRenderPass m_offscreenRenderPass = VK_NULL_HANDLE;
    VkRenderPass m_resolveRenderPass = VK_NULL_HANDLE;

    GpuTexture m_shadowTarget;
    VkFramebuffer m_shadowFB = VK_NULL_HANDLE;

    GpuTexture m_transientDepth;
    GpuTexture m_offscreenColor;
    VkExtent2D m_offscreenExtent{};
    VkFramebuffer m_offscreenFB = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> m_directFBs;
    std::vector<VkFramebuffer> m_resolveFBs;

    VkPipelineLayout m_shadowPipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_pbrPipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_tracerPipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_resolvePipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_hudPipeLayout = VK_NULL_HANDLE;

    VkPipeline m_shadowPipeline = VK_NULL_HANDLE;
    VkPipeline m_pbrDirectPipeline = VK_NULL_HANDLE;
    VkPipeline m_pbrOffscreenPipeline = VK_NULL_HANDLE;
    VkPipeline m_skyDirectPipeline = VK_NULL_HANDLE;
    VkPipeline m_skyOffscreenPipeline = VK_NULL_HANDLE;
    VkPipeline m_tracerDirectPipeline = VK_NULL_HANDLE;
    VkPipeline m_tracerOffscreenPipeline = VK_NULL_HANDLE;
    VkPipeline m_particleDirectPipeline = VK_NULL_HANDLE;
    VkPipeline m_particleOffscreenPipeline = VK_NULL_HANDLE;
    VkPipeline m_resolvePipeline = VK_NULL_HANDLE;
    VkPipeline m_hudDirectPipeline = VK_NULL_HANDLE;
    VkPipeline m_hudResolvePipeline = VK_NULL_HANDLE;

    FixedFrameBuffer<BatchCmd> m_drawBatches;
    FixedFrameBuffer<BatchCmd> m_viewmodelBatches;
    FixedFrameBuffer<BatchCmd> m_shadowBatches;
    u32 m_lastDrawCalls = 0;
    u32 m_lastCulledCount = 0;
};

} // namespace g68
