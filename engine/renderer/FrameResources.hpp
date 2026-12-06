#pragma once

#include "engine/core/Types.hpp"
#include "engine/renderer/VulkanContext.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include <array>

namespace g68 {

static constexpr u32 kFramesInFlight = 2;
static constexpr u32 kMaxVisibleInstances = 1024;
static constexpr u32 kMaxHudVertices = 8192;
static constexpr u32 kMaxHudIndices = 12288;

struct GPUFrameUBO {
    f32 viewProj[16];
    f32 preTransform[16];
    f32 lightViewProj[16];
    f32 cameraPos[4];
    f32 sunDir[4];
    f32 sunColor[4];
    f32 shCoeffs[4][4];
    f32 shadowParams[4];
    f32 muzzleLightPosRadius[4];
    f32 muzzleLightColorInt[4];
    f32 viewmodelViewProj[16];
    f32 invViewProj[16];
};

struct GPUInstanceData {
    f32 model[16];
    u32 materialAndFlags[4]; // x = materialIndex, y = useLightmap, z = isViewmodel
};

struct FrameSlot {
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    VkSemaphore renderFinished = VK_NULL_HANDLE;
    VkFence inFlight = VK_NULL_HANDLE;

    VkBuffer frameUboBuffer = VK_NULL_HANDLE;
    VmaAllocation frameUboAlloc = VK_NULL_HANDLE;
    void* frameUboMapped = nullptr;

    VkBuffer instanceSsboBuffer = VK_NULL_HANDLE;
    VmaAllocation instanceSsboAlloc = VK_NULL_HANDLE;
    void* instanceSsboMapped = nullptr;

    VkBuffer hudVertexBuffer = VK_NULL_HANDLE;
    VmaAllocation hudVertexAlloc = VK_NULL_HANDLE;
    void* hudVertexMapped = nullptr;

    VkBuffer hudIndexBuffer = VK_NULL_HANDLE;
    VmaAllocation hudIndexAlloc = VK_NULL_HANDLE;
    void* hudIndexMapped = nullptr;

    VkBuffer tracerVertexBuffer = VK_NULL_HANDLE;
    VmaAllocation tracerVertexAlloc = VK_NULL_HANDLE;
    void* tracerVertexMapped = nullptr;

    VkBuffer particleVertexBuffer = VK_NULL_HANDLE;
    VmaAllocation particleVertexAlloc = VK_NULL_HANDLE;
    void* particleVertexMapped = nullptr;

    VkDescriptorSet globalSet = VK_NULL_HANDLE;
};

class FrameResources {
public:
    bool init(const VulkanContext& ctx, VkDescriptorSetLayout globalLayout, VkDescriptorPool pool);
    void destroy(const VulkanContext& ctx);

    FrameSlot& slot(u32 index) noexcept { return m_slots[index]; }
    const FrameSlot& slot(u32 index) const noexcept { return m_slots[index]; }

private:
    bool createMappedBuffer(const VulkanContext& ctx, VkDeviceSize size, VkBufferUsageFlags usage,
                            VkBuffer& outBuf, VmaAllocation& outAlloc, void*& outMapped);

    std::array<FrameSlot, kFramesInFlight> m_slots{};
};

} // namespace g68
