// A Vulkan layer that provides BC1-BC7 on a driver without textureCompressionBC: BC images are
// created in an uncompressed format, and what is copied into them is decoded by compute shaders.
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bcn {

#define INSTANCE_FUNCS(F) \
    F(DestroyInstance) \
    F(CreateDevice) \
    F(EnumerateDeviceExtensionProperties) \
    F(GetPhysicalDeviceFeatures) \
    F(GetPhysicalDeviceFeatures2) \
    F(GetPhysicalDeviceFormatProperties) \
    F(GetPhysicalDeviceFormatProperties2) \
    F(GetPhysicalDeviceImageFormatProperties) \
    F(GetPhysicalDeviceImageFormatProperties2) \
    F(GetPhysicalDeviceSparseImageFormatProperties) \
    F(GetPhysicalDeviceSparseImageFormatProperties2) \
    F(GetPhysicalDeviceQueueFamilyProperties) \
    F(GetPhysicalDeviceQueueFamilyProperties2) \
    F(GetPhysicalDeviceMemoryProperties)

#define DEVICE_FUNCS(F) \
    F(DestroyDevice) \
    F(AllocateCommandBuffers) \
    F(AllocateDescriptorSets) \
    F(AllocateMemory) \
    F(BeginCommandBuffer) \
    F(BindBufferMemory) \
    F(CmdBindDescriptorSets) \
    F(CmdBindDescriptorSets2) \
    F(CmdBindPipeline) \
    F(CmdCopyBufferToImage) \
    F(CmdCopyBufferToImage2) \
    F(CmdCopyImage) \
    F(CmdCopyImage2) \
    F(CmdCopyImageToBuffer) \
    F(CmdCopyImageToBuffer2) \
    F(CmdDispatch) \
    F(CmdExecuteCommands) \
    F(CmdFillBuffer) \
    F(CmdPipelineBarrier) \
    F(CmdPushConstants) \
    F(CmdPushConstants2) \
    F(CmdPushDescriptorSet) \
    F(CmdPushDescriptorSet2) \
    F(CmdPushDescriptorSetWithTemplate) \
    F(CmdPushDescriptorSetWithTemplate2) \
    F(CreateBuffer) \
    F(CreateCommandPool) \
    F(CreateComputePipelines) \
    F(CreateDescriptorPool) \
    F(CreateDescriptorSetLayout) \
    F(CreateDescriptorUpdateTemplate) \
    F(CreateImage) \
    F(CreateImageView) \
    F(CreatePipelineLayout) \
    F(CreateShaderModule) \
    F(DestroyBuffer) \
    F(DestroyCommandPool) \
    F(DestroyDescriptorPool) \
    F(DestroyDescriptorSetLayout) \
    F(DestroyDescriptorUpdateTemplate) \
    F(DestroyImage) \
    F(DestroyPipeline) \
    F(DestroyPipelineLayout) \
    F(DestroyShaderModule) \
    F(EndCommandBuffer) \
    F(FreeCommandBuffers) \
    F(FreeMemory) \
    F(GetBufferMemoryRequirements) \
    F(GetDeviceBufferMemoryRequirements) \
    F(GetDeviceImageMemoryRequirements) \
    F(GetDeviceImageSparseMemoryRequirements) \
    F(GetDeviceImageSubresourceLayout) \
    F(ResetCommandBuffer) \
    F(ResetCommandPool) \
    F(ResetDescriptorPool) \
    F(UpdateDescriptorSets)

#define DECLARE(name) PFN_vk##name name = nullptr;

constexpr uint32_t kFormats = VK_FORMAT_BC7_SRGB_BLOCK - VK_FORMAT_BC1_RGB_UNORM_BLOCK + 1;

inline bool isBC(VkFormat f) { return f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK; }

// The format that stands in for a BC format; anything else is itself.
inline VkFormat storageFormat(VkFormat f) {
    switch (f) {
    case VK_FORMAT_BC4_UNORM_BLOCK: return VK_FORMAT_R8_UNORM;
    case VK_FORMAT_BC4_SNORM_BLOCK: return VK_FORMAT_R8_SNORM;
    case VK_FORMAT_BC5_UNORM_BLOCK: return VK_FORMAT_R8G8_UNORM;
    case VK_FORMAT_BC5_SNORM_BLOCK: return VK_FORMAT_R8G8_SNORM;
    case VK_FORMAT_BC6H_UFLOAT_BLOCK:
    case VK_FORMAT_BC6H_SFLOAT_BLOCK: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
    case VK_FORMAT_BC2_SRGB_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK:
    case VK_FORMAT_BC7_SRGB_BLOCK: return VK_FORMAT_R8G8B8A8_SRGB;
    default: return isBC(f) ? VK_FORMAT_R8G8B8A8_UNORM : f;
    }
}

inline uint32_t blockBytes(VkFormat f) {
    return f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK ? 8 : 16;
}

inline uint32_t texelBytes(VkFormat f) {
    switch (storageFormat(f)) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R8_SNORM: return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8_SNORM: return 2;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
    default: return 4;
    }
}

struct Instance {
    VkInstance handle = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    // Set when the next in line is Android's own loader rather than what the chain named.
    bool systemLoader = false;
    INSTANCE_FUNCS(DECLARE)
};

struct Image {
    VkFormat format;  // the BC format the application asked for
    VkImageType type;
    VkExtent3D extent;
    uint32_t layers;
};

struct CommandState;

struct Device {
    VkDevice handle = VK_NULL_HANDLE;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    bool emulate = false;
    DEVICE_FUNCS(DECLARE)

    VkPhysicalDeviceMemoryProperties memory{};
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipelines[kFormats] = {};

    std::mutex lock;  // guards the maps
    std::unordered_map<VkImage, Image> images;
    std::unordered_map<VkCommandBuffer, std::unique_ptr<CommandState>> commands;
    std::unordered_map<VkDescriptorUpdateTemplate, std::pair<uint32_t, std::vector<VkDescriptorUpdateTemplateEntry>>> templates;

    bool findImage(VkImage image, Image* out) {
        std::lock_guard<std::mutex> guard(lock);
        auto it = images.find(image);
        if (it == images.end()) return false;
        *out = it->second;
        return true;
    }
};

Device* findDevice(const void* dispatchable);

// commands.cpp
struct CommandState {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkResult error = VK_SUCCESS;

    // Memory for decoded texels, kept until the command buffer is recorded anew.
    struct Chunk {
        VkBuffer buffer;
        VkDeviceMemory memory;
        VkDeviceSize size;
    };
    std::vector<Chunk> chunks;
    size_t chunk = 0;
    VkDeviceSize used = 0;
    std::vector<VkDescriptorPool> descriptorPools;
    uint32_t sets = 0;

    // What the application has bound, to put back after the layer's dispatches.
    VkPipeline pipeline = VK_NULL_HANDLE;
    struct Binding {
        VkPipelineLayout layout;
        uint32_t first, count;
        std::vector<VkDescriptorSet> sets;
        std::vector<uint32_t> offsets;
    };
    std::vector<Binding> bindings;
    struct Write {
        uint32_t binding, element, count;
        VkDescriptorType type;
        std::vector<VkDescriptorImageInfo> images;
        std::vector<VkDescriptorBufferInfo> buffers;
        std::vector<VkBufferView> views;
    };
    struct Pushed {
        VkPipelineLayout layout;
        std::vector<Write> writes;
    };
    std::map<uint32_t, Pushed> pushed;  // by set number
    struct Constants {
        VkPipelineLayout layout;
        VkShaderStageFlags stages;
        uint32_t offset;
        std::vector<uint8_t> data;
    };
    std::vector<Constants> constants;
};

VkResult createDecoder(Device* d);
void destroyDecoder(Device* d);
void releaseCommands(Device* d, CommandState* s);
PFN_vkVoidFunction commandHook(const char* name);

}  // namespace bcn
