// The part of Vulkan this uses, found at run time in Windows' own loader.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

#include "apart.h"

namespace gd {

#define GD_GLOBAL_FUNCTIONS(X) X(CreateInstance) X(EnumerateInstanceVersion)

#define GD_INSTANCE_FUNCTIONS(X)                                                                                          \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties2) X(GetPhysicalDeviceFeatures2)          \
    X(GetPhysicalDeviceMemoryProperties2) X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceFormatProperties2) \
    X(GetPhysicalDeviceImageFormatProperties2) X(EnumerateDeviceExtensionProperties) X(CreateDevice) X(GetDeviceProcAddr) \
    X(CreateWin32SurfaceKHR) X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR)                                   \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR)

#define GD_DEVICE_FUNCTIONS(X)                                                                                            \
    X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueSubmit2) X(QueueWaitIdle) X(AllocateMemory) X(FreeMemory) \
    X(MapMemory) X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements2) X(BindBufferMemory) X(CreateImage)      \
    X(DestroyImage) X(GetImageMemoryRequirements2) X(BindImageMemory) X(CreateImageView) X(DestroyImageView)              \
    X(CreateBufferView) X(DestroyBufferView) X(CreateSampler) X(DestroySampler) X(CreateShaderModule)                     \
    X(DestroyShaderModule) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout)             \
    X(DestroyPipelineLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(ResetDescriptorPool)                      \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineCache) X(DestroyPipelineCache)                      \
    X(GetPipelineCacheData) X(CreateGraphicsPipelines) X(CreateComputePipelines) X(DestroyPipeline) X(CreateCommandPool)  \
    X(DestroyCommandPool) X(ResetCommandPool) X(TrimCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer)         \
    X(CreateSemaphore) X(DestroySemaphore) X(GetSemaphoreCounterValue) X(WaitSemaphores) X(CreateFence) X(DestroyFence)   \
    X(WaitForFences) X(ResetFences) X(CreateQueryPool) X(DestroyQueryPool) X(ResetQueryPool) X(GetQueryPoolResults)       \
    X(CmdPipelineBarrier2) X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) X(CmdBindDescriptorSets)            \
    X(CmdBindVertexBuffers2) X(CmdBindIndexBuffer) X(CmdPushConstants) X(CmdSetViewportWithCount)                         \
    X(CmdSetScissorWithCount) X(CmdSetCullMode) X(CmdSetFrontFace) X(CmdSetPrimitiveTopology) X(CmdSetDepthTestEnable)    \
    X(CmdSetDepthWriteEnable) X(CmdSetDepthCompareOp) X(CmdSetDepthBiasEnable) X(CmdSetDepthBias)                         \
    X(CmdSetStencilTestEnable) X(CmdSetStencilOp) X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask)                   \
    X(CmdSetStencilReference) X(CmdSetBlendConstants) X(CmdSetPrimitiveRestartEnable) X(CmdSetRasterizerDiscardEnable)    \
    X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) X(CmdDispatch) X(CmdDispatchIndirect)       \
    X(CmdCopyBuffer) X(CmdCopyImage) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage) X(CmdResolveImage)   \
    X(CmdClearAttachments) X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(CmdFillBuffer) X(CmdUpdateBuffer) X(CmdBeginQuery) X(CmdEndQuery)      \
    X(CmdWriteTimestamp2)                                                                                                 \
    X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR)

// Of extensions: null where the driver has not got them.
#define GD_OPTIONAL_FUNCTIONS(X)                                                                                          \
    X(CmdBindTransformFeedbackBuffersEXT) X(CmdBeginTransformFeedbackEXT) X(CmdEndTransformFeedbackEXT)                   \
    X(CmdBeginQueryIndexedEXT) X(CmdEndQueryIndexedEXT) X(CmdDrawIndirectByteCountEXT)                                    \
    X(CmdBeginConditionalRenderingEXT) X(CmdEndConditionalRenderingEXT) X(CmdBindIndexBuffer2KHR) X(WaitForPresentKHR)

struct Vk {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
#define X(name) PFN_vk##name name = nullptr;
    GD_GLOBAL_FUNCTIONS(X)
    GD_INSTANCE_FUNCTIONS(X)
    GD_DEVICE_FUNCTIONS(X)
    GD_OPTIONAL_FUNCTIONS(X)
#undef X

    bool loadGlobal();
    bool loadInstance(VkInstance instance);
    bool loadDevice(VkDevice device);
};

}  // namespace gd
