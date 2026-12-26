// The layer itself: chaining, what the application is told it can do, and the resources it makes.
//
// Environment: BCN_FORCE_EMULATION=1 emulates on a driver that has BC too (for tests).
#include "layer.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>
#ifdef __ANDROID__
#include <dlfcn.h>
#endif

namespace bcn {
namespace {

constexpr const char* kLayerName = "VK_LAYER_GAMEDECK_bcn";

// The loader's chaining structures (vk_layer.h); Wine's Android driver passes the same ones.
struct InstanceLink {
    InstanceLink* next;
    PFN_vkGetInstanceProcAddr gipa;
    void* physicalDeviceGipa;
};
struct DeviceLink {
    DeviceLink* next;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkGetDeviceProcAddr gdpa;
};
template <class Link>
struct ChainInfo {
    VkStructureType sType;
    const void* pNext;
    uint32_t function;  // 0: link info
    Link* link;
};

Map<void*, Instance*, 16> instances;
Map<void*, Device*, 16> devices;

// Dispatchable handles of one instance or device begin with the same pointer.
void* key(const void* dispatchable) { return *static_cast<void* const*>(dispatchable); }

Instance* findInstance(const void* dispatchable) {
    Instance** found = instances.find(key(dispatchable));
    return found ? *found : nullptr;
}

bool forced() {
    const char* value = std::getenv("BCN_FORCE_EMULATION");
    return value && !std::strcmp(value, "1");
}

Gpu look(Instance* i, VkPhysicalDevice gpu) {
    if (Gpu* known = i->gpus.find(gpu)) return *known;
    VkPhysicalDeviceFeatures features;
    i->GetPhysicalDeviceFeatures(gpu, &features);
    Gpu found;
    found.emulate = !features.textureCompressionBC || forced();
    found.chip = {features.textureCompressionETC2 != 0, features.textureCompressionASTC_LDR != 0};
    i->gpus.add(gpu, [&](Gpu& g) { g = found; });
    return found;
}

template <class T>
T* findStruct(const void* chain, VkStructureType type) {
    for (auto* s = static_cast<const VkBaseInStructure*>(chain); s; s = s->pNext)
        if (s->sType == type) return reinterpret_cast<T*>(const_cast<VkBaseInStructure*>(s));
    return nullptr;
}

template <class Link>
ChainInfo<Link>* findLink(const void* chain, VkStructureType type) {
    for (auto* s = static_cast<const VkBaseInStructure*>(chain); s; s = s->pNext) {
        auto* info = reinterpret_cast<ChainInfo<Link>*>(const_cast<VkBaseInStructure*>(s));
        if (s->sType == type && info->function == 0) return info;
    }
    return nullptr;
}

// A format list in the chain with its BC formats replaced, for the length of one call.
class FormatList {
public:
    FormatList(const void* chain, Chip chip)
        : list(findStruct<VkImageFormatListCreateInfo>(chain, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)) {
        if (!list) return;
        original = list->pViewFormats;
        for (uint32_t i = 0; i < list->viewFormatCount; i++) formats.push_back(storageFormat(original[i], chip));
        list->pViewFormats = formats.data();
    }
    ~FormatList() {
        if (list) list->pViewFormats = original;
    }

private:
    VkImageFormatListCreateInfo* list;
    const VkFormat* original = nullptr;
    std::vector<VkFormat> formats;
};

// Instance

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator,
                                              VkInstance* instance) {
    auto* chain = findLink<InstanceLink>(info->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!chain || !chain->link) return VK_ERROR_INITIALIZATION_FAILED;
    auto data = std::make_unique<Instance>();
    data->gipa = chain->link->gipa;
    VkInstanceCreateInfo next = *info;
    chain->link = chain->link->next;

#ifdef __ANDROID__
    // Wine chains a layer without a loader and, to make up for that, overwrites the first word of
    // every handle, which Android's own libvulkan keeps its dispatch table in. Without a HAL driver
    // that libvulkan is what comes next, so go to it directly and leave the handles alone.
    const char* wine = std::getenv("WINE_ANDROID_VULKAN_LAYER");
    const char* hal = std::getenv("WINE_ANDROID_VULKAN_HAL");
    if (wine && *wine && !(hal && *hal)) {
        void* system = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        auto gipa = system ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(system, "vkGetInstanceProcAddr")) : nullptr;
        if (!gipa) return VK_ERROR_INITIALIZATION_FAILED;
        data->gipa = gipa;
        data->systemLoader = true;
        if (next.pNext == chain) next.pNext = chain->pNext;
    }
#endif

    auto create = reinterpret_cast<PFN_vkCreateInstance>(data->gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult res = create(&next, allocator, instance);
    if (res) return res;
    data->handle = *instance;
#define LOAD(name) \
    data->name = reinterpret_cast<PFN_vk##name>(data->gipa(*instance, "vk" #name)); \
    if (!data->name) data->name = reinterpret_cast<PFN_vk##name>(data->gipa(*instance, "vk" #name "KHR"));
    INSTANCE_FUNCS(LOAD)
#undef LOAD
    instances.add(key(*instance), [&](Instance*& i) { i = data.release(); });
    return res;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
    if (!instance) return;
    Instance* i = findInstance(instance);
    void* k = key(instance);
    auto destroy = i->DestroyInstance;
    instances.remove(k);
    delete i;
    destroy(instance, allocator);
}

// What the application is told

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures(VkPhysicalDevice gpu, VkPhysicalDeviceFeatures* features) {
    findInstance(gpu)->GetPhysicalDeviceFeatures(gpu, features);
    features->textureCompressionBC = VK_TRUE;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice gpu, VkPhysicalDeviceFeatures2* features) {
    findInstance(gpu)->GetPhysicalDeviceFeatures2(gpu, features);
    features->features.textureCompressionBC = VK_TRUE;
}

// What a sampled texture that is only ever copied into needs.
constexpr VkFormatFeatureFlags kFeatures =
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_MINMAX_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
    VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;

// Says nothing of a buffer, so nobody else takes note of it. The app's own Direct3D knows by it that
// the blocks were turned into something else and cannot be copied out again.
constexpr VkFormatFeatureFlags kDecoded = VK_FORMAT_FEATURE_DISJOINT_BIT;

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFormatProperties(VkPhysicalDevice gpu, VkFormat format,
                                                             VkFormatProperties* properties) {
    Instance* i = findInstance(gpu);
    if (!isBC(format) || !look(i, gpu).emulate) return i->GetPhysicalDeviceFormatProperties(gpu, format, properties);
    i->GetPhysicalDeviceFormatProperties(gpu, storageFormat(format, look(i, gpu).chip), properties);
    properties->linearTilingFeatures = 0;
    properties->optimalTilingFeatures &= kFeatures;
    properties->bufferFeatures = kDecoded;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFormatProperties2(VkPhysicalDevice gpu, VkFormat format,
                                                              VkFormatProperties2* properties) {
    Instance* i = findInstance(gpu);
    if (!isBC(format) || !look(i, gpu).emulate) return i->GetPhysicalDeviceFormatProperties2(gpu, format, properties);
    i->GetPhysicalDeviceFormatProperties2(gpu, storageFormat(format, look(i, gpu).chip), properties);
    VkFormatProperties& p = properties->formatProperties;
    p.linearTilingFeatures = 0;
    p.optimalTilingFeatures &= kFeatures;
    p.bufferFeatures = kDecoded;
    for (auto* s = static_cast<VkBaseOutStructure*>(properties->pNext); s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3) {
            auto* p3 = reinterpret_cast<VkFormatProperties3*>(s);
            p3->linearTilingFeatures = 0;
            p3->optimalTilingFeatures &= kFeatures;
            p3->bufferFeatures = 0;
        } else if (s->sType == VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT) {
            reinterpret_cast<VkDrmFormatModifierPropertiesListEXT*>(s)->drmFormatModifierCount = 0;
        } else if (s->sType == VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_2_EXT) {
            reinterpret_cast<VkDrmFormatModifierPropertiesList2EXT*>(s)->drmFormatModifierCount = 0;
        }
    }
}

bool supported(VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags) {
    constexpr VkImageUsageFlags kUsage =
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    constexpr VkImageCreateFlags kRefused =
        VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_SPARSE_BINDING_BIT |
        VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT | VK_IMAGE_CREATE_SPARSE_ALIASED_BIT;
    return type != VK_IMAGE_TYPE_1D && tiling == VK_IMAGE_TILING_OPTIMAL && !(usage & ~kUsage) && !(flags & kRefused);
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice gpu, VkFormat format,
                                                                      VkImageType type, VkImageTiling tiling,
                                                                      VkImageUsageFlags usage,
                                                                      VkImageCreateFlags flags,
                                                                      VkImageFormatProperties* properties) {
    Instance* i = findInstance(gpu);
    if (!isBC(format) || !look(i, gpu).emulate)
        return i->GetPhysicalDeviceImageFormatProperties(gpu, format, type, tiling, usage, flags, properties);
    if (!supported(type, tiling, usage, flags)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkResult res = i->GetPhysicalDeviceImageFormatProperties(gpu, storageFormat(format, look(i, gpu).chip), type, tiling,
                                                             usage, flags, properties);
    if (!res) properties->sampleCounts = VK_SAMPLE_COUNT_1_BIT;
    return res;
}

VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice gpu, const VkPhysicalDeviceImageFormatInfo2* info, VkImageFormatProperties2* properties) {
    Instance* i = findInstance(gpu);
    if (!isBC(info->format) || !look(i, gpu).emulate)
        return i->GetPhysicalDeviceImageFormatProperties2(gpu, info, properties);
    if (!supported(info->type, info->tiling, info->usage, info->flags)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    const Chip chip = look(i, gpu).chip;
    FormatList list(info->pNext, chip);
    VkPhysicalDeviceImageFormatInfo2 next = *info;
    next.format = storageFormat(info->format, chip);
    VkResult res = i->GetPhysicalDeviceImageFormatProperties2(gpu, &next, properties);
    if (!res) properties->imageFormatProperties.sampleCounts = VK_SAMPLE_COUNT_1_BIT;
    return res;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceSparseImageFormatProperties(
    VkPhysicalDevice gpu, VkFormat format, VkImageType type, VkSampleCountFlagBits samples, VkImageUsageFlags usage,
    VkImageTiling tiling, uint32_t* count, VkSparseImageFormatProperties* properties) {
    Instance* i = findInstance(gpu);
    if (isBC(format) && look(i, gpu).emulate) {
        *count = 0;
        return;
    }
    i->GetPhysicalDeviceSparseImageFormatProperties(gpu, format, type, samples, usage, tiling, count, properties);
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceSparseImageFormatProperties2(
    VkPhysicalDevice gpu, const VkPhysicalDeviceSparseImageFormatInfo2* info, uint32_t* count,
    VkSparseImageFormatProperties2* properties) {
    Instance* i = findInstance(gpu);
    if (isBC(info->format) && look(i, gpu).emulate) {
        *count = 0;
        return;
    }
    i->GetPhysicalDeviceSparseImageFormatProperties2(gpu, info, count, properties);
}

// Decoding needs compute, so a queue that only transfers is not offered as one: DXVK and vkd3d
// would otherwise upload on it.
void hideTransferQueue(VkQueueFamilyProperties& family) {
    if (!(family.queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)))
        family.queueFlags &= ~VK_QUEUE_TRANSFER_BIT;
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice gpu, uint32_t* count,
                                                                  VkQueueFamilyProperties* families) {
    Instance* i = findInstance(gpu);
    i->GetPhysicalDeviceQueueFamilyProperties(gpu, count, families);
    if (!families || !look(i, gpu).emulate) return;
    for (uint32_t n = 0; n < *count; n++) hideTransferQueue(families[n]);
}

VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice gpu, uint32_t* count,
                                                                   VkQueueFamilyProperties2* families) {
    Instance* i = findInstance(gpu);
    i->GetPhysicalDeviceQueueFamilyProperties2(gpu, count, families);
    if (!families || !look(i, gpu).emulate) return;
    for (uint32_t n = 0; n < *count; n++) hideTransferQueue(families[n].queueFamilyProperties);
}

// Extensions that would reach around the layer: other ways to bind state, which it could not put
// back, other ways to copy into images, and predication, which would skip its dispatches.
bool hidden(const char* extension) {
    for (const char* name : {"VK_EXT_descriptor_buffer", "VK_EXT_descriptor_heap", "VK_EXT_shader_object",
                             "VK_EXT_conditional_rendering", "VK_EXT_device_generated_commands",
                             "VK_NV_device_generated_commands", "VK_KHR_device_address_commands",
                             "VK_KHR_copy_memory_indirect", "VK_NV_copy_memory_indirect"})
        if (!std::strcmp(extension, name)) return true;
    return false;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice gpu, const char* layer,
                                                                  uint32_t* count, VkExtensionProperties* out) {
    if (layer && !std::strcmp(layer, kLayerName)) {
        *count = 0;
        return VK_SUCCESS;
    }
    Instance* i = findInstance(gpu);
    if (layer || !look(i, gpu).emulate) return i->EnumerateDeviceExtensionProperties(gpu, layer, count, out);
    uint32_t total = 0;
    VkResult res = i->EnumerateDeviceExtensionProperties(gpu, nullptr, &total, nullptr);
    if (res) return res;
    std::vector<VkExtensionProperties> all(total);
    res = i->EnumerateDeviceExtensionProperties(gpu, nullptr, &total, all.data());
    if (res < 0) return res;
    uint32_t kept = 0;
    for (uint32_t n = 0; n < total; n++) {
        if (hidden(all[n].extensionName)) continue;
        if (out && kept == *count) return VK_INCOMPLETE;
        if (out) out[kept] = all[n];
        kept++;
    }
    *count = kept;
    return VK_SUCCESS;
}

// Device

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info,
                                            const VkAllocationCallbacks* allocator, VkDevice* device) {
    Instance* i = findInstance(gpu);
    auto* chain = findLink<DeviceLink>(info->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!i || !chain || !chain->link) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->link->gipa;
    PFN_vkGetDeviceProcAddr gdpa = chain->link->gdpa;
    chain->link = chain->link->next;
    VkDeviceCreateInfo next = *info;
    if (i->systemLoader) {
        gipa = i->gipa;
        gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(i->handle, "vkGetDeviceProcAddr"));
        if (next.pNext == chain) next.pNext = chain->pNext;
    }
    auto create = reinterpret_cast<PFN_vkCreateDevice>(gipa(i->handle, "vkCreateDevice"));
    if (!create || !gdpa) return VK_ERROR_INITIALIZATION_FAILED;

    const Gpu known = look(i, gpu);
    // The driver must not be asked for the feature it lacks, but has to be for those that stand in for it.
    auto instead = [&](VkPhysicalDeviceFeatures& features) {
        features.textureCompressionBC = VK_FALSE;
        if (known.chip.etc2) features.textureCompressionETC2 = VK_TRUE;
        if (known.chip.astc) features.textureCompressionASTC_LDR = VK_TRUE;
    };
    VkPhysicalDeviceFeatures enabled{}, asked;
    VkPhysicalDeviceFeatures2* features2 = nullptr;
    if (known.emulate) {
        features2 = findStruct<VkPhysicalDeviceFeatures2>(next.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        if (features2) {
            asked = features2->features;
            instead(features2->features);
        } else {
            if (next.pEnabledFeatures) enabled = *next.pEnabledFeatures;
            instead(enabled);
            next.pEnabledFeatures = &enabled;
        }
    }
    VkResult res = create(gpu, &next, allocator, device);
    if (features2) features2->features = asked;
    if (res) return res;

    auto data = std::make_unique<Device>();
    Device* d = data.get();
    d->handle = *device;
    d->gdpa = gdpa;
    d->emulate = known.emulate;
    d->chip = known.chip;
#define LOAD(name) \
    d->name = reinterpret_cast<PFN_vk##name>(gdpa(*device, "vk" #name)); \
    if (!d->name) d->name = reinterpret_cast<PFN_vk##name>(gdpa(*device, "vk" #name "KHR"));
    DEVICE_FUNCS(LOAD)
#undef LOAD
    if (known.emulate) {
        i->GetPhysicalDeviceMemoryProperties(gpu, &d->memory);
        res = createDecoder(d);
        if (res) {
            destroyDecoder(d);
            d->DestroyDevice(*device, allocator);
            return res;
        }
    }
    devices.add(key(*device), [&](Device*& at) { at = data.release(); });
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    if (!device) return;
    Device* d = findDevice(device);
    void* k = key(device);
    auto destroy = d->DestroyDevice;
    if (d->emulate) destroyDecoder(d);
    devices.remove(k);
    delete d;
    destroy(device, allocator);
}

// Resources

VkImageCreateInfo stored(const VkImageCreateInfo& info, Chip chip) {
    VkImageCreateInfo next = info;
    next.format = storageFormat(info.format, chip);
    return next;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo* info,
                                           const VkAllocationCallbacks* allocator, VkImage* image) {
    Device* d = findDevice(device);
    if (!d->emulate || !isBC(info->format)) return d->CreateImage(device, info, allocator, image);
    if (!supported(info->imageType, info->tiling, info->usage, info->flags)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    FormatList list(info->pNext, d->chip);
    VkImageCreateInfo next = stored(*info, d->chip);
    VkResult res = d->CreateImage(device, &next, allocator, image);
    if (res) return res;
    d->images.add(*image, [&](Image& i) { i = {info->format, info->imageType, info->extent, info->arrayLayers}; });
    return res;
}

VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* allocator) {
    Device* d = findDevice(device);
    if (d->emulate) d->images.remove(image);
    d->DestroyImage(device, image, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* info,
                                               const VkAllocationCallbacks* allocator, VkImageView* view) {
    Device* d = findDevice(device);
    if (!d->emulate || !d->images.find(info->image)) return d->CreateImageView(device, info, allocator, view);
    // a view of the blocks as numbers cannot be had: there are no blocks
    if (!isBC(info->format)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkImageViewCreateInfo next = *info;
    next.format = storageFormat(info->format, d->chip);
    return d->CreateImageView(device, &next, allocator, view);
}

// The buffers that can be copied from are also read by the decoder.
template <class Call>
void withStorageUsage(const VkBufferCreateInfo* info, Call call) {
    VkBufferCreateInfo next = *info;
    if (next.usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT) next.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    auto* flags2 = findStruct<VkBufferUsageFlags2CreateInfoKHR>(info->pNext,
                                                                VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO_KHR);
    VkBufferUsageFlags2KHR original = 0;
    if (flags2) {
        original = flags2->usage;
        if (original & VK_BUFFER_USAGE_2_TRANSFER_SRC_BIT_KHR) flags2->usage |= VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT_KHR;
    }
    call(&next);
    if (flags2) flags2->usage = original;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice device, const VkBufferCreateInfo* info,
                                            const VkAllocationCallbacks* allocator, VkBuffer* buffer) {
    Device* d = findDevice(device);
    if (!d->emulate) return d->CreateBuffer(device, info, allocator, buffer);
    VkResult res;
    withStorageUsage(info, [&](const VkBufferCreateInfo* next) {
        res = d->CreateBuffer(device, next, allocator, buffer);
    });
    return res;
}

VKAPI_ATTR void VKAPI_CALL GetDeviceBufferMemoryRequirements(VkDevice device,
                                                             const VkDeviceBufferMemoryRequirements* info,
                                                             VkMemoryRequirements2* requirements) {
    Device* d = findDevice(device);
    if (!d->emulate) return d->GetDeviceBufferMemoryRequirements(device, info, requirements);
    withStorageUsage(info->pCreateInfo, [&](const VkBufferCreateInfo* buffer) {
        VkDeviceBufferMemoryRequirements next = *info;
        next.pCreateInfo = buffer;
        d->GetDeviceBufferMemoryRequirements(device, &next, requirements);
    });
}

VKAPI_ATTR void VKAPI_CALL GetDeviceImageMemoryRequirements(VkDevice device,
                                                            const VkDeviceImageMemoryRequirements* info,
                                                            VkMemoryRequirements2* requirements) {
    Device* d = findDevice(device);
    if (!d->emulate || !isBC(info->pCreateInfo->format))
        return d->GetDeviceImageMemoryRequirements(device, info, requirements);
    FormatList list(info->pCreateInfo->pNext, d->chip);
    VkImageCreateInfo image = stored(*info->pCreateInfo, d->chip);
    VkDeviceImageMemoryRequirements next = *info;
    next.pCreateInfo = &image;
    d->GetDeviceImageMemoryRequirements(device, &next, requirements);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceImageSparseMemoryRequirements(VkDevice device,
                                                                  const VkDeviceImageMemoryRequirements* info,
                                                                  uint32_t* count,
                                                                  VkSparseImageMemoryRequirements2* requirements) {
    Device* d = findDevice(device);
    if (d->emulate && isBC(info->pCreateInfo->format)) {
        *count = 0;
        return;
    }
    d->GetDeviceImageSparseMemoryRequirements(device, info, count, requirements);
}

VKAPI_ATTR void VKAPI_CALL GetDeviceImageSubresourceLayout(VkDevice device,
                                                           const VkDeviceImageSubresourceInfoKHR* info,
                                                           VkSubresourceLayout2KHR* layout) {
    Device* d = findDevice(device);
    if (!d->emulate || !isBC(info->pCreateInfo->format)) return d->GetDeviceImageSubresourceLayout(device, info, layout);
    FormatList list(info->pCreateInfo->pNext, d->chip);
    VkImageCreateInfo image = stored(*info->pCreateInfo, d->chip);
    VkDeviceImageSubresourceInfoKHR next = *info;
    next.pCreateInfo = &image;
    d->GetDeviceImageSubresourceLayout(device, &next, layout);
}

// Entry points

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name);

#define HOOK(fn) {"vk" #fn, reinterpret_cast<PFN_vkVoidFunction>(fn)}
#define ALIAS(fn, suffix) {"vk" #fn #suffix, reinterpret_cast<PFN_vkVoidFunction>(fn)}

PFN_vkVoidFunction instanceHook(const char* name) {
    static const std::unordered_map<std::string_view, PFN_vkVoidFunction> hooks = {
        HOOK(DestroyInstance), HOOK(EnumerateDeviceExtensionProperties), HOOK(GetPhysicalDeviceFeatures),
        HOOK(GetPhysicalDeviceFeatures2), ALIAS(GetPhysicalDeviceFeatures2, KHR),
        HOOK(GetPhysicalDeviceFormatProperties), HOOK(GetPhysicalDeviceFormatProperties2),
        ALIAS(GetPhysicalDeviceFormatProperties2, KHR), HOOK(GetPhysicalDeviceImageFormatProperties),
        HOOK(GetPhysicalDeviceImageFormatProperties2), ALIAS(GetPhysicalDeviceImageFormatProperties2, KHR),
        HOOK(GetPhysicalDeviceSparseImageFormatProperties), HOOK(GetPhysicalDeviceSparseImageFormatProperties2),
        ALIAS(GetPhysicalDeviceSparseImageFormatProperties2, KHR), HOOK(GetPhysicalDeviceQueueFamilyProperties),
        HOOK(GetPhysicalDeviceQueueFamilyProperties2), ALIAS(GetPhysicalDeviceQueueFamilyProperties2, KHR),
    };
    auto it = hooks.find(name);
    return it == hooks.end() ? nullptr : it->second;
}

PFN_vkVoidFunction deviceHook(const char* name) {
    static const std::unordered_map<std::string_view, PFN_vkVoidFunction> hooks = {
        HOOK(GetDeviceProcAddr), HOOK(DestroyDevice), HOOK(CreateImage), HOOK(DestroyImage), HOOK(CreateImageView),
        HOOK(CreateBuffer), HOOK(GetDeviceBufferMemoryRequirements), ALIAS(GetDeviceBufferMemoryRequirements, KHR),
        HOOK(GetDeviceImageMemoryRequirements), ALIAS(GetDeviceImageMemoryRequirements, KHR),
        HOOK(GetDeviceImageSparseMemoryRequirements), ALIAS(GetDeviceImageSparseMemoryRequirements, KHR),
        HOOK(GetDeviceImageSubresourceLayout), ALIAS(GetDeviceImageSubresourceLayout, KHR),
    };
    auto it = hooks.find(name);
    return it == hooks.end() ? commandHook(name) : it->second;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name) {
    if (!name) return nullptr;
    // Asked for first, and by Wine with a handle that is not the instance's: neither looks at it.
    if (!std::strcmp(name, "vkCreateInstance")) return reinterpret_cast<PFN_vkVoidFunction>(CreateInstance);
    if (!std::strcmp(name, "vkCreateDevice")) return reinterpret_cast<PFN_vkVoidFunction>(CreateDevice);
    if (!std::strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(GetInstanceProcAddr);
    if (!instance) return nullptr;
    Instance* i = findInstance(instance);
    if (!i) return nullptr;
    PFN_vkVoidFunction next = i->gipa(instance, name);
    // a wrapper is only as available as what it wraps
    if (!next) return nullptr;
    if (PFN_vkVoidFunction hook = instanceHook(name)) return hook;
    if (PFN_vkVoidFunction hook = deviceHook(name)) return hook;
    return next;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name) {
    Device* d = findDevice(device);
    if (!d) return nullptr;
    PFN_vkVoidFunction next = d->gdpa(device, name);
    if (!next) return nullptr;
    // with a driver that has BC, every call goes straight to it
    if (!d->emulate && std::strcmp(name, "vkDestroyDevice") && std::strcmp(name, "vkGetDeviceProcAddr")) return next;
    PFN_vkVoidFunction hook = deviceHook(name);
    return hook ? hook : next;
}

#undef HOOK
#undef ALIAS

}  // namespace

Device* findDevice(const void* dispatchable) {
    Device** found = devices.find(key(dispatchable));
    return found ? *found : nullptr;
}

}  // namespace bcn

extern "C" {

__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    return bcn::GetInstanceProcAddr(instance, name);
}

__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetDeviceProcAddr(VkDevice device, const char* name) {
    return bcn::GetDeviceProcAddr(device, name);
}

}
