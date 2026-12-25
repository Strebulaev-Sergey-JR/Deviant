// A Vulkan layer that provides BC1-BC7 on a driver without textureCompressionBC: BC images are created
// in ETC2, EAC and ASTC formats of the same size, or in uncompressed ones where the chip lacks those,
// and what is copied into them is turned into that by compute shaders.
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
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
    F(MapMemory) \
    F(ResetCommandBuffer) \
    F(ResetCommandPool) \
    F(ResetDescriptorPool) \
    F(UnmapMemory) \
    F(UpdateDescriptorSets)

#define DECLARE(name) PFN_vk##name name = nullptr;

constexpr uint32_t kFormats = VK_FORMAT_BC7_SRGB_BLOCK - VK_FORMAT_BC1_RGB_UNORM_BLOCK + 1;

inline bool isBC(VkFormat f) { return f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK; }

// What the chip reads by itself of the formats that can stand in for BC.
struct Chip {
    bool etc2 = false, astc = false;
};

// The format that stands in for a BC format; anything else is itself.
inline VkFormat storageFormat(VkFormat f, Chip chip) {
    switch (f) {
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        return chip.etc2 ? VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        return chip.etc2 ? VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK : VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_BC2_UNORM_BLOCK:
    case VK_FORMAT_BC3_UNORM_BLOCK:
    case VK_FORMAT_BC7_UNORM_BLOCK: return chip.astc ? VK_FORMAT_ASTC_4x4_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_BC2_SRGB_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK:
    case VK_FORMAT_BC7_SRGB_BLOCK: return chip.astc ? VK_FORMAT_ASTC_4x4_SRGB_BLOCK : VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_BC4_UNORM_BLOCK: return chip.etc2 ? VK_FORMAT_EAC_R11_UNORM_BLOCK : VK_FORMAT_R8_UNORM;
    case VK_FORMAT_BC4_SNORM_BLOCK: return chip.etc2 ? VK_FORMAT_EAC_R11_SNORM_BLOCK : VK_FORMAT_R8_SNORM;
    case VK_FORMAT_BC5_UNORM_BLOCK: return chip.etc2 ? VK_FORMAT_EAC_R11G11_UNORM_BLOCK : VK_FORMAT_R8G8_UNORM;
    case VK_FORMAT_BC5_SNORM_BLOCK: return chip.etc2 ? VK_FORMAT_EAC_R11G11_SNORM_BLOCK : VK_FORMAT_R8G8_SNORM;
    // ASTC for such numbers keeps too few of their bits to be seen in a sky
    case VK_FORMAT_BC6H_UFLOAT_BLOCK: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    case VK_FORMAT_BC6H_SFLOAT_BLOCK: return VK_FORMAT_R16G16B16A16_SFLOAT;
    default: return f;
    }
}

inline uint32_t blockBytes(VkFormat f) {
    return f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK ? 8 : 16;
}

// What a block of a BC format takes in the format that stands in for it.
inline uint32_t storedBytes(VkFormat f, Chip chip) {
    switch (storageFormat(f, chip)) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R8_SNORM: return 16;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8_SNORM: return 32;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: return 64;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 128;
    default: return blockBytes(f);
    }
}

// From a handle to what is known of it. A lookup takes no lock and may go on while others add and
// remove: a place stays in its row for good once it is made, and is only given to another handle.
template <class Key, class Value, size_t Rows>
class Map {
public:
    ~Map() {
        for (auto& row : rows_)
            for (Place* p = row.load(); p;) delete std::exchange(p, p->next);
    }

    Value* find(Key key) const {
        for (Place* p = rows_[row(key)].load(std::memory_order_acquire); p; p = p->next)
            if (p->key.load(std::memory_order_acquire) == key) return &p->value;
        return nullptr;
    }

    // [set] gets the value the way the last who had the place left it. What is known already stays.
    template <class Set>
    void add(Key key, Set set) {
        std::lock_guard<std::mutex> guard(lock_);
        if (find(key)) return;
        auto& first = rows_[row(key)];
        Place* p = first.load(std::memory_order_relaxed);
        while (p && p->key.load(std::memory_order_acquire)) p = p->next;
        if (p) {
            set(p->value);
            p->key.store(key, std::memory_order_release);
            return;
        }
        p = new Place;
        set(p->value);
        p->key.store(key, std::memory_order_relaxed);
        p->next = first.load(std::memory_order_relaxed);
        first.store(p, std::memory_order_release);
    }

    void remove(Key key) {
        for (Place* p = rows_[row(key)].load(std::memory_order_acquire); p; p = p->next)
            if (p->key.load(std::memory_order_acquire) == key) return p->key.store(Key{}, std::memory_order_release);
    }

private:
    struct Place {
        std::atomic<Key> key{};
        Value value{};
        Place* next = nullptr;
    };
    static size_t row(Key key) { return uint64_t(key) * 0x9e3779b97f4a7c15u >> 40 & (Rows - 1); }

    std::atomic<Place*> rows_[Rows] = {};
    std::mutex lock_;  // among those who add
};

// A list that keeps the room of what it no longer holds.
template <class T>
class Kept {
public:
    T* begin() { return all_.data(); }
    T* end() { return all_.data() + count_; }
    const T* begin() const { return all_.data(); }
    const T* end() const { return all_.data() + count_; }
    T& add() {
        if (count_ == all_.size()) all_.emplace_back();
        return all_[count_++];
    }
    template <class Test>
    void drop(Test gone) {
        size_t to = 0;
        for (size_t i = 0; i < count_; i++) {
            if (gone(all_[i])) continue;
            if (to != i) std::swap(all_[to], all_[i]);
            to++;
        }
        count_ = to;
    }
    void clear() { count_ = 0; }

private:
    std::vector<T> all_;
    size_t count_ = 0;
};

struct Gpu {
    bool emulate;
    Chip chip;
};

struct Instance {
    VkInstance handle = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    // Set when the next in line is Android's own loader rather than what the chain named.
    bool systemLoader = false;
    INSTANCE_FUNCS(DECLARE)
    Map<VkPhysicalDevice, Gpu, 4> gpus;
};

struct Image {
    VkFormat format;  // the BC format the application asked for
    VkImageType type;
    VkExtent3D extent;
    uint32_t layers;
};

// Memory that uploads go through and the descriptors for it, lent to a command buffer for as long as it
// may be executed.
struct Scratch {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0, used = 0;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    uint32_t sets = 0;
};

// What a command buffer is known to hold.
struct CommandState {
    VkResult error = VK_SUCCESS;
    std::vector<Scratch> scratch;  // the last is the one in use

    // What the application has bound for compute, to put back after the layer's dispatches.
    VkPipeline pipeline = VK_NULL_HANDLE;
    struct Binding {
        VkPipelineLayout layout;
        uint32_t first, count;
        std::vector<VkDescriptorSet> sets;
        std::vector<uint32_t> offsets;
    };
    Kept<Binding> bindings;
    struct Write {
        VkPipelineLayout layout;
        uint32_t set, binding, element, count;
        VkDescriptorType type;
        std::vector<VkDescriptorImageInfo> images;
        std::vector<VkDescriptorBufferInfo> buffers;
        std::vector<VkBufferView> views;
    };
    Kept<Write> pushed;
    struct Constants {
        VkPipelineLayout layout;
        VkShaderStageFlags stages;
        uint32_t offset;
        std::vector<uint8_t> data;
    };
    Kept<Constants> constants;
};

struct Device {
    VkDevice handle = VK_NULL_HANDLE;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    bool emulate = false;
    Chip chip;
    DEVICE_FUNCS(DECLARE)

    VkPhysicalDeviceMemoryProperties memory{};
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;

    // One pipeline for each format, made by [ahead] or by the first who needs it before that has come to it.
    struct Making {
        std::once_flag once;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkResult result = VK_SUCCESS;
    };
    Making pipelines[kFormats];
    std::once_flag tablesOnce;
    Scratch tables;
    std::thread ahead;
    std::atomic<bool> leaving{false};

    Map<VkImage, Image, 4096> images;
    Map<VkCommandBuffer, CommandState, 256> commands;
    Map<VkCommandPool, std::vector<VkCommandBuffer>, 64> pools;
    Map<VkDescriptorUpdateTemplate, std::vector<VkDescriptorUpdateTemplateEntry>, 64> templates;  // for compute

    std::mutex spareLock;
    std::vector<Scratch> spare;
};

Device* findDevice(const void* dispatchable);

// tables.cpp
std::vector<uint32_t> makeTables();

// commands.cpp
VkResult createDecoder(Device* d);
void destroyDecoder(Device* d);
PFN_vkVoidFunction commandHook(const char* name);

}  // namespace bcn
