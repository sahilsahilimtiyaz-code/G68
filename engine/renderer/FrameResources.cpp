#include "engine/renderer/FrameResources.hpp"
#include "engine/gameplay/TelemetryHud.hpp"

namespace g68 {

bool FrameResources::createMappedBuffer(const VulkanContext& ctx, VkDeviceSize size, VkBufferUsageFlags usage,
                                        VkBuffer& outBuf, VmaAllocation& outAlloc, void*& outMapped) {
    VkBufferCreateInfo bInfo{};
    bInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bInfo.size = size;
    bInfo.usage = usage;
    bInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo aInfo{};
    aInfo.usage = VMA_MEMORY_USAGE_AUTO;
    aInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

    VmaAllocationInfo resInfo{};
    if (vmaCreateBuffer(ctx.allocator(), &bInfo, &aInfo, &outBuf, &outAlloc, &resInfo) != VK_SUCCESS) {
        return false;
    }
    outMapped = resInfo.pMappedData;
    return outMapped != nullptr;
}

bool FrameResources::init(const VulkanContext& ctx, VkDescriptorSetLayout globalLayout, VkDescriptorPool pool) {
    for (u32 i = 0; i < kFramesInFlight; ++i) {
        FrameSlot& s = m_slots[i];

        VkCommandPoolCreateInfo cpInfo{};
        cpInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpInfo.queueFamilyIndex = ctx.graphicsQueueFamily();
        if (vkCreateCommandPool(ctx.device(), &cpInfo, nullptr, &s.cmdPool) != VK_SUCCESS) {
            return false;
        }

        VkCommandBufferAllocateInfo cbInfo{};
        cbInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbInfo.commandPool = s.cmdPool;
        cbInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbInfo.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(ctx.device(), &cbInfo, &s.cmd) != VK_SUCCESS) {
            return false;
        }

        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(ctx.device(), &semInfo, nullptr, &s.imageAvailable) != VK_SUCCESS ||
            vkCreateSemaphore(ctx.device(), &semInfo, nullptr, &s.renderFinished) != VK_SUCCESS) {
            return false;
        }

        VkFenceCreateInfo fInfo{};
        fInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(ctx.device(), &fInfo, nullptr, &s.inFlight) != VK_SUCCESS) {
            return false;
        }

        if (!createMappedBuffer(ctx, sizeof(GPUFrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                s.frameUboBuffer, s.frameUboAlloc, s.frameUboMapped)) {
            return false;
        }
        if (!createMappedBuffer(ctx, sizeof(GPUInstanceData) * kMaxVisibleInstances,
                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                s.instanceSsboBuffer, s.instanceSsboAlloc, s.instanceSsboMapped)) {
            return false;
        }
        if (!createMappedBuffer(ctx, sizeof(HudVertex) * kMaxHudVertices,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                s.hudVertexBuffer, s.hudVertexAlloc, s.hudVertexMapped)) {
            return false;
        }
        if (!createMappedBuffer(ctx, sizeof(u16) * kMaxHudIndices,
                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                s.hudIndexBuffer, s.hudIndexAlloc, s.hudIndexMapped)) {
            return false;
        }
        if (!createMappedBuffer(ctx, sizeof(TracerVertex) * PhysicsWorld::kMaxTracerVertices,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                s.tracerVertexBuffer, s.tracerVertexAlloc, s.tracerVertexMapped)) {
            return false;
        }
        if (!createMappedBuffer(ctx, sizeof(ParticleVertex) * PhysicsWorld::kMaxParticleVertices,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                s.particleVertexBuffer, s.particleVertexAlloc, s.particleVertexMapped)) {
            return false;
        }

        VkDescriptorSetAllocateInfo dsInfo{};
        dsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsInfo.descriptorPool = pool;
        dsInfo.descriptorSetCount = 1;
        dsInfo.pSetLayouts = &globalLayout;
        if (vkAllocateDescriptorSets(ctx.device(), &dsInfo, &s.globalSet) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

void FrameResources::destroy(const VulkanContext& ctx) {
    for (FrameSlot& s : m_slots) {
        if (s.particleVertexBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(ctx.allocator(), s.particleVertexBuffer, s.particleVertexAlloc);
        }
        if (s.tracerVertexBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(ctx.allocator(), s.tracerVertexBuffer, s.tracerVertexAlloc);
        }
        if (s.hudIndexBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(ctx.allocator(), s.hudIndexBuffer, s.hudIndexAlloc);
        }
        if (s.hudVertexBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(ctx.allocator(), s.hudVertexBuffer, s.hudVertexAlloc);
        }
        if (s.instanceSsboBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(ctx.allocator(), s.instanceSsboBuffer, s.instanceSsboAlloc);
        }
        if (s.frameUboBuffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(ctx.allocator(), s.frameUboBuffer, s.frameUboAlloc);
        }
        if (s.inFlight != VK_NULL_HANDLE) {
            vkDestroyFence(ctx.device(), s.inFlight, nullptr);
        }
        if (s.renderFinished != VK_NULL_HANDLE) {
            vkDestroySemaphore(ctx.device(), s.renderFinished, nullptr);
        }
        if (s.imageAvailable != VK_NULL_HANDLE) {
            vkDestroySemaphore(ctx.device(), s.imageAvailable, nullptr);
        }
        if (s.cmdPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(ctx.device(), s.cmdPool, nullptr);
        }
        s = FrameSlot{};
    }
}

} // namespace g68
