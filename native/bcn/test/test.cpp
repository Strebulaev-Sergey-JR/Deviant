// Uploads blocks of every BC format twice, to the driver directly and through the layer, and compares
// what a shader reads. The driver's own BC sampling is the reference. The blocks are random where the
// layer puts texels in their place, and of a picture where that is another compressed format, which
// comes only close to them.
//
// Run with VK_LAYER_PATH pointing at the built layer, and BCN_FORCE_EMULATION=1 to make the layer
// emulate on a driver that has BC.
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "bc.h"

namespace {

const uint32_t kFetch2D[] = {
#include "fetch2d.spv.inc"
};
const uint32_t kFetch3D[] = {
#include "fetch3d.spv.inc"
};

int failures = 0;
int validationErrors = 0;

#define CHECK(call) \
    do { \
        VkResult result_ = (call); \
        if (result_ != VK_SUCCESS) { \
            std::printf("%s:%d: %s = %d\n", __FILE__, __LINE__, #call, result_); \
            std::exit(1); \
        } \
    } while (0)

void expect(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("FAIL %s\n", what.c_str());
    failures++;
}

VKAPI_ATTR VkBool32 VKAPI_CALL onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                         const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (validationErrors++ < 20) std::printf("VALIDATION %s\n", data->pMessage);
    return VK_FALSE;
}

struct Buffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    uint8_t* data;
};

struct Texture {
    VkImage image;
    VkDeviceMemory memory;
};

struct Gpu {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkSampler sampler;
    VkDescriptorSetLayout sampled, pushed;
    VkPipelineLayout layout;
    VkPipeline pipelines[2];
    VkDescriptorUpdateTemplate update;
    VkDescriptorPool descriptors;
    Buffer base;
    PFN_vkCmdPushDescriptorSetKHR push;  // null without VK_KHR_push_descriptor, as the next one
    PFN_vkCmdPushDescriptorSetWithTemplateKHR pushTemplate;
    PFN_vkCmdBindDescriptorSets2KHR bind2;  // null without VK_KHR_maintenance6
    PFN_vkCmdPushConstants2KHR constants2;
    bool etc2, astc;  // the driver has these
    bool late;  // the driver unpacks blocks for drawing and for blits, but forgets to for shaders that only compute

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags wanted) {
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        for (uint32_t i = 0; i < memory.memoryTypeCount; i++)
            if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
        std::exit(1);
    }

    Buffer buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
        Buffer b;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage;
        CHECK(vkCreateBuffer(device, &info, nullptr, &b.buffer));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, b.buffer, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = memoryType(
            req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        CHECK(vkAllocateMemory(device, &alloc, nullptr, &b.memory));
        CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
        CHECK(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&b.data)));
        return b;
    }

    Texture texture(const VkImageCreateInfo& info) {
        Texture t;
        CHECK(vkCreateImage(device, &info, nullptr, &t.image));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, t.image, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = memoryType(req.memoryTypeBits, 0);
        CHECK(vkAllocateMemory(device, &alloc, nullptr, &t.memory));
        CHECK(vkBindImageMemory(device, t.image, t.memory, 0));
        return t;
    }

    void destroy(Buffer& b) {
        vkDestroyBuffer(device, b.buffer, nullptr);
        vkFreeMemory(device, b.memory, nullptr);
    }

    void destroy(Texture& t) {
        vkDestroyImage(device, t.image, nullptr);
        vkFreeMemory(device, t.memory, nullptr);
    }

    void begin() {
        CHECK(vkResetCommandPool(device, pool, 0));
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &info));
    }

    void submit() {
        CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount = 1;
        info.pCommandBuffers = &cmd;
        CHECK(vkQueueSubmit(queue, 1, &info, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
    }

    void barrier() {
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memory.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        memory.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &memory, 0,
                             nullptr, 0, nullptr);
    }

    void transition(VkImage image, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &b);
    }
};

void createGpu(Gpu& g, bool layered) {
    std::vector<const char*> layers, extensions;
    if (layered) {
        layers.push_back("VK_LAYER_GAMEDECK_bcn");
        uint32_t count = 0;
        vkEnumerateInstanceLayerProperties(&count, nullptr);
        std::vector<VkLayerProperties> all(count);
        vkEnumerateInstanceLayerProperties(&count, all.data());
        for (const auto& l : all)
            if (!std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation")) {
                // below the layer under test, so that it checks what that one does
                layers.push_back("VK_LAYER_KHRONOS_validation");
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }
        std::printf("validation: %s\n", layers.size() > 1 ? "on" : "not installed");
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instance.pApplicationInfo = &app;
    instance.enabledLayerCount = static_cast<uint32_t>(layers.size());
    instance.ppEnabledLayerNames = layers.data();
    instance.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    instance.ppEnabledExtensionNames = extensions.data();
    CHECK(vkCreateInstance(&instance, nullptr, &g.instance));
    if (!extensions.empty()) {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(g.instance, "vkCreateDebugUtilsMessengerEXT"));
        VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        info.pfnUserCallback = onMessage;
        VkDebugUtilsMessengerEXT messenger;
        CHECK(create(g.instance, &info, nullptr, &messenger));
    }
    uint32_t count = 1;
    VkResult res = vkEnumeratePhysicalDevices(g.instance, &count, &g.physical);
    if (res != VK_INCOMPLETE) CHECK(res);

    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &driver;
    vkGetPhysicalDeviceProperties2(g.physical, &properties);
    g.late = driver.driverID == VK_DRIVER_ID_GOOGLE_SWIFTSHADER;

    float priority = 1;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &v13;
    features.features.textureCompressionBC = VK_TRUE;
    VkPhysicalDeviceFeatures has;
    vkGetPhysicalDeviceFeatures(g.physical, &has);
    g.etc2 = has.textureCompressionETC2;
    g.astc = has.textureCompressionASTC_LDR;
    std::vector<const char*> wanted;
    VkPhysicalDeviceMaintenance6FeaturesKHR maintenance6{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR};
    uint32_t available = 0;
    vkEnumerateDeviceExtensionProperties(g.physical, nullptr, &available, nullptr);
    std::vector<VkExtensionProperties> present(available);
    vkEnumerateDeviceExtensionProperties(g.physical, nullptr, &available, present.data());
    bool pushes = false;
    for (const auto& e : present) {
        if (!std::strcmp(e.extensionName, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) {
            wanted.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
            pushes = true;
        }
        if (!std::strcmp(e.extensionName, VK_KHR_MAINTENANCE_6_EXTENSION_NAME)) {
            wanted.push_back(VK_KHR_MAINTENANCE_6_EXTENSION_NAME);
            maintenance6.maintenance6 = VK_TRUE;
            v13.pNext = &maintenance6;
        }
    }
    std::printf("maintenance6: %s, pushed descriptors: %s, ETC2: %s, ASTC: %s\n", maintenance6.maintenance6 ? "yes" : "no",
                pushes ? "yes" : "no", g.etc2 ? "yes" : "no", g.astc ? "yes" : "no");
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device.pNext = &features;
    device.queueCreateInfoCount = 1;
    device.pQueueCreateInfos = &queue;
    device.enabledExtensionCount = static_cast<uint32_t>(wanted.size());
    device.ppEnabledExtensionNames = wanted.data();
    CHECK(vkCreateDevice(g.physical, &device, nullptr, &g.device));
    expect(features.features.textureCompressionBC, "vkCreateDevice leaves the application's structures alone");
    vkGetDeviceQueue(g.device, 0, 0, &g.queue);
    g.push = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(
        vkGetDeviceProcAddr(g.device, "vkCmdPushDescriptorSetKHR"));
    g.pushTemplate = reinterpret_cast<PFN_vkCmdPushDescriptorSetWithTemplateKHR>(
        vkGetDeviceProcAddr(g.device, "vkCmdPushDescriptorSetWithTemplateKHR"));

    g.bind2 = reinterpret_cast<PFN_vkCmdBindDescriptorSets2KHR>(
        vkGetDeviceProcAddr(g.device, "vkCmdBindDescriptorSets2KHR"));
    g.constants2 = reinterpret_cast<PFN_vkCmdPushConstants2KHR>(
        vkGetDeviceProcAddr(g.device, "vkCmdPushConstants2KHR"));

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    CHECK(vkCreateCommandPool(g.device, &pool, nullptr, &g.pool));
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = g.pool;
    alloc.commandBufferCount = 1;
    CHECK(vkAllocateCommandBuffers(g.device, &alloc, &g.cmd));

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    CHECK(vkCreateSampler(g.device, &sampler, nullptr, &g.sampler));

    VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = 2;
    set.pBindings = bindings;
    CHECK(vkCreateDescriptorSetLayout(g.device, &set, nullptr, &g.sampled));
    VkDescriptorSetLayoutBinding result{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    if (pushes) set.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    set.bindingCount = 1;
    set.pBindings = &result;
    CHECK(vkCreateDescriptorSetLayout(g.device, &set, nullptr, &g.pushed));

    VkDescriptorSetLayout sets[] = {g.sampled, g.pushed};
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 20};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 2;
    layout.pSetLayouts = sets;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    CHECK(vkCreatePipelineLayout(g.device, &layout, nullptr, &g.layout));

    for (int i = 0; i < 2; i++) {
        VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module.codeSize = i ? sizeof(kFetch3D) : sizeof(kFetch2D);
        module.pCode = i ? kFetch3D : kFetch2D;
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline.stage.pName = "main";
        pipeline.layout = g.layout;
        CHECK(vkCreateShaderModule(g.device, &module, nullptr, &pipeline.stage.module));
        CHECK(vkCreateComputePipelines(g.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &g.pipelines[i]));
        vkDestroyShaderModule(g.device, pipeline.stage.module, nullptr);
    }

    VkDescriptorUpdateTemplateEntry entry{0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, 0};
    VkDescriptorUpdateTemplateCreateInfo update{VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO};
    update.descriptorUpdateEntryCount = 1;
    update.pDescriptorUpdateEntries = &entry;
    update.templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR;
    update.pipelineBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    update.pipelineLayout = g.layout;
    update.set = 1;
    if (pushes) CHECK(vkCreateDescriptorUpdateTemplate(g.device, &update, nullptr, &g.update));

    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
                                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1},
                                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    descriptors.maxSets = 2;
    descriptors.poolSizeCount = 3;
    descriptors.pPoolSizes = sizes;
    CHECK(vkCreateDescriptorPool(g.device, &descriptors, nullptr, &g.descriptors));

    // at offset 0 the shader would write from the start, at offset 256 after 16 guard texels
    g.base = g.buffer(512, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    std::memset(g.base.data, 0, 512);
    g.base.data[256] = 16;
}

struct Format {
    VkFormat format;
    const char* name;
    uint32_t blockBytes;
    int channels;
    float tolerance;
    bool srgb;
};

// The formats that interpolate leave the rounding to the implementation, and the reference's sampler
// approximates the divisions (and sRGB), so that it can be two steps off the exact value. The numbers
// of BC6H without a sign get nine bits for the largest of a texel's three: half a step of those is
// allowed, as a part of the largest.
#define F(name, bytes, channels, tolerance, srgb) {VK_FORMAT_##name##_BLOCK, #name, bytes, channels, tolerance, srgb}
const Format kFormats[] = {
    F(BC1_RGB_UNORM, 8, 4, 1.01f / 255, false),  F(BC1_RGB_SRGB, 8, 4, 1.6f / 255, true),
    F(BC1_RGBA_UNORM, 8, 4, 1.01f / 255, false), F(BC1_RGBA_SRGB, 8, 4, 1.6f / 255, true),
    F(BC2_UNORM, 16, 4, 1.01f / 255, false),     F(BC2_SRGB, 16, 4, 1.6f / 255, true),
    F(BC3_UNORM, 16, 4, 2.01f / 255, false),     F(BC3_SRGB, 16, 4, 2.01f / 255, true),
    F(BC4_UNORM, 8, 1, 2.01f / 255, false),      F(BC4_SNORM, 8, 1, 2.01f / 127, false),
    F(BC5_UNORM, 16, 2, 2.01f / 255, false),     F(BC5_SNORM, 16, 2, 2.01f / 127, false),
    F(BC6H_UFLOAT, 16, 3, 1.01f / 512, false),   F(BC6H_SFLOAT, 16, 3, 0, false),
    F(BC7_UNORM, 16, 4, 0, false),               F(BC7_SRGB, 16, 4, 0.51f / 255, true),
};

enum Path { Direct, ThroughImage, FromBlocks };
const char* const kPaths[] = {"buffer to image", "image to image", "uncompressed image to image"};

std::vector<uint8_t> blocks(const Format& f, size_t count, uint32_t seed) {
    std::mt19937 random(seed);
    std::vector<uint8_t> data(count * f.blockBytes);
    for (auto& byte : data) byte = static_cast<uint8_t>(random());
    // every mode equally often, the reserved ones included
    for (size_t i = 0; i < count; i++) {
        uint8_t& first = data[i * f.blockBytes];
        if (f.format == VK_FORMAT_BC7_UNORM_BLOCK || f.format == VK_FORMAT_BC7_SRGB_BLOCK) {
            unsigned mode = i % 9;
            first = mode == 8 ? 0 : static_cast<uint8_t>((first & ~((2u << mode) - 1)) | (1u << mode));
        } else if (f.format == VK_FORMAT_BC6H_UFLOAT_BLOCK || f.format == VK_FORMAT_BC6H_SFLOAT_BLOCK) {
            const uint8_t modes[] = {0, 1, 2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15, 19};
            uint8_t mode = modes[i % 15];
            first = static_cast<uint8_t>((first & (mode < 2 ? ~3 : ~31)) | mode);
        }
    }
    return data;
}

// Whether another compressed format stands in for this one.
bool squeezed(const Gpu& g, const Format& f) {
    const bool tried = std::getenv("BCN_FORCE_EMULATION") != nullptr;
    if (f.format <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK || (f.format >= VK_FORMAT_BC4_UNORM_BLOCK && f.format <= VK_FORMAT_BC5_SNORM_BLOCK)) return tried && g.etc2;
    return tried && g.astc && f.format != VK_FORMAT_BC6H_UFLOAT_BLOCK && f.format != VK_FORMAT_BC6H_SFLOAT_BLOCK;
}

std::vector<uint8_t> pictured(const Format& f, size_t count) {
    std::vector<uint8_t> data(count * f.blockBytes);
    for (size_t i = 0; i < count; i++) {
        uint8_t* to = &data[i * f.blockBytes];
        if (i >= 1024) std::memcpy(to, to - 1024 * f.blockBytes, f.blockBytes);
        else test::encodeBlock(f.format, test::tile(i & 1 ? test::Landscape : test::Sprite, uint32_t(i % 61), uint32_t(i / 61)), to);
    }
    return data;
}

struct Shape {
    uint32_t width, height, depth, layers, mips;
};

uint32_t level(uint32_t size, uint32_t mip) { return std::max(size >> mip, 1u); }

VkImageCreateInfo imageInfo(VkFormat format, const Shape& s) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = s.depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {s.width, s.height, s.depth};
    info.mipLevels = s.mips;
    info.arrayLayers = s.layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return info;
}

// Uploads and samples one texture; returns every texel of every subresource.
std::vector<float> run(Gpu& g, const Format& f, const Shape& s, Path path, bool secondWay, bool picture) {
    // the source data, padded rows and slices included
    struct Level {
        VkDeviceSize offset;
        uint32_t rowLength, height;
    };
    std::vector<Level> levels;
    VkDeviceSize size = 0;
    for (uint32_t m = 0; m < s.mips; m++) {
        uint32_t rowLength = (level(s.width, m) + 3) / 4 * 4 + 8, height = (level(s.height, m) + 3) / 4 * 4 + 4;
        if (path == FromBlocks) {
            rowLength = level(s.width, m);
            height = level(s.height, m);
        }
        size += 64;
        levels.push_back({size, rowLength, height});
        size += VkDeviceSize(rowLength / 4) * (height / 4) * f.blockBytes * s.layers * level(s.depth, m);
    }
    Buffer source = g.buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    std::vector<uint8_t> data = picture ? pictured(f, size / f.blockBytes) : blocks(f, size / f.blockBytes, f.format * 7 + s.width);
    std::memcpy(source.data, data.data(), data.size());

    VkImageCreateInfo info = imageInfo(f.format, s);
    VkImageFormatListCreateInfo list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    list.viewFormatCount = 1;
    list.pViewFormats = &f.format;
    if (path == ThroughImage) {
        info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        info.pNext = &list;
    }
    Texture texture = g.texture(info), middle{};
    expect(list.pViewFormats == &f.format, "vkCreateImage leaves the format list alone");
    if (path == ThroughImage) middle = g.texture(imageInfo(f.format, s));
    if (path == FromBlocks) {
        VkImageCreateInfo plain = imageInfo(
            f.blockBytes == 8 ? VK_FORMAT_R32G32_UINT : VK_FORMAT_R32G32B32A32_UINT,
            {s.width / 4, s.height / 4, s.depth, s.layers, 1});
        plain.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        middle = g.texture(plain);
    }

    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = texture.image;
    viewInfo.viewType = s.depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    viewInfo.format = f.format;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, s.mips, 0, s.layers};
    VkImageView view;
    CHECK(vkCreateImageView(g.device, &viewInfo, nullptr, &view));

    // a large image is read only in part, to fit the result into one storage buffer
    uint32_t step = s.width > 1024 ? 3 : 1;
    auto columns = [&](uint32_t m) { return (level(s.width, m) + step - 1) / step; };
    size_t texels = 0;
    for (uint32_t m = 0; m < s.mips; m++)
        texels += size_t(columns(m)) * level(s.height, m) * s.layers * level(s.depth, m);
    VkDeviceSize resultSize = (texels + 16) * 16;
    Buffer result = g.buffer(resultSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    std::memset(result.data, 0, resultSize);

    CHECK(vkResetDescriptorPool(g.device, g.descriptors, 0));
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = g.descriptors;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &g.sampled;
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(g.device, &alloc, &set));
    VkDescriptorImageInfo sampled{g.sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo base{g.base.buffer, 0, 4};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                      {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    writes[0].dstSet = writes[1].dstSet = set;
    writes[0].descriptorCount = writes[1].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &sampled;
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    writes[1].pBufferInfo = &base;
    vkUpdateDescriptorSets(g.device, 2, writes, 0, nullptr);

    g.begin();
    // the state the upload has to leave as it found it
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.pipelines[s.depth > 1]);
    uint32_t dynamic = 256;
    if (secondWay && g.bind2) {
        VkBindDescriptorSetsInfoKHR bind{VK_STRUCTURE_TYPE_BIND_DESCRIPTOR_SETS_INFO_KHR};
        bind.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bind.layout = g.layout;
        bind.descriptorSetCount = 1;
        bind.pDescriptorSets = &set;
        bind.dynamicOffsetCount = 1;
        bind.pDynamicOffsets = &dynamic;
        g.bind2(g.cmd, &bind);
    } else {
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 0, 1, &set, 1, &dynamic);
    }
    VkDescriptorBufferInfo out{result.buffer, 0, resultSize};
    if (!g.push) {
        VkDescriptorSet other;
        alloc.pSetLayouts = &g.pushed;
        CHECK(vkAllocateDescriptorSets(g.device, &alloc, &other));
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = other;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &out;
        vkUpdateDescriptorSets(g.device, 1, &write, 0, nullptr);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 1, 1, &other, 0, nullptr);
    } else if (secondWay) {
        g.pushTemplate(g.cmd, g.update, g.layout, 1, &out);
    } else {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &out;
        g.push(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.layout, 1, 1, &write);
    }
    uint32_t where[5] = {columns(0), 0, 0, 0, step};
    if (secondWay && g.constants2) {
        VkPushConstantsInfoKHR constants{VK_STRUCTURE_TYPE_PUSH_CONSTANTS_INFO_KHR};
        constants.layout = g.layout;
        constants.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        constants.size = sizeof(where);
        constants.pValues = where;
        g.constants2(g.cmd, &constants);
    } else {
        vkCmdPushConstants(g.cmd, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(where), where);
    }

    VkImage uploadTo = path == Direct ? texture.image : middle.image;
    g.transition(uploadTo, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    if (path != Direct)
        g.transition(texture.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    std::vector<VkBufferImageCopy> regions;
    for (uint32_t m = 0; m < s.mips; m++) {
        VkBufferImageCopy r{};
        r.bufferOffset = levels[m].offset;
        r.bufferRowLength = levels[m].rowLength;
        r.bufferImageHeight = levels[m].height;
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, s.layers};
        r.imageExtent = {level(s.width, m), level(s.height, m), level(s.depth, m)};
        if (path == FromBlocks) {
            r.bufferRowLength = r.bufferImageHeight = 0;
            r.imageExtent = {s.width / 4, s.height / 4, s.depth};
        }
        regions.push_back(r);
    }
    // and then a part of the first level again, up to its edges, with other blocks
    if (path == Direct && s.width > 16 && s.height > 16) {
        VkBufferImageCopy r = regions[0];
        r.bufferOffset += f.blockBytes * 3;
        r.imageOffset = {8, 4, 0};
        r.imageExtent = {s.width - 8, s.height - 4, s.depth};
        regions.push_back(r);
    }
    for (const auto& r : regions) {
        if (secondWay) {
            VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
            region.bufferOffset = r.bufferOffset;
            region.bufferRowLength = r.bufferRowLength;
            region.bufferImageHeight = r.bufferImageHeight;
            region.imageSubresource = r.imageSubresource;
            region.imageOffset = r.imageOffset;
            region.imageExtent = r.imageExtent;
            VkCopyBufferToImageInfo2 copy{VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2};
            copy.srcBuffer = source.buffer;
            copy.dstImage = uploadTo;
            copy.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            copy.regionCount = 1;
            copy.pRegions = &region;
            vkCmdCopyBufferToImage2(g.cmd, &copy);
        } else {
            vkCmdCopyBufferToImage(g.cmd, source.buffer, uploadTo, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        }
        g.barrier();
    }

    if (path != Direct) {
        g.transition(middle.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        std::vector<VkImageCopy> copies;
        for (uint32_t m = 0; m < s.mips; m++) {
            VkImageCopy c{};
            c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, s.layers};
            c.extent = {level(s.width, m), level(s.height, m), level(s.depth, m)};
            if (path == FromBlocks) c.extent = {s.width / 4, s.height / 4, s.depth};
            copies.push_back(c);
        }
        vkCmdCopyImage(g.cmd, middle.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texture.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<uint32_t>(copies.size()), copies.data());
    }
    Texture blitted{};
    VkImageLayout now = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (g.late) {
        VkImageCreateInfo one = imageInfo(VK_FORMAT_R16G16B16A16_SFLOAT, {1, 1, 1, s.layers, 1});
        blitted = g.texture(one);
        g.transition(blitted.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        g.transition(texture.image, now, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        now = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        for (uint32_t m = 0; m < s.mips; m++) {
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, s.layers};
            blit.srcOffsets[1] = {int32_t(level(s.width, m)), int32_t(level(s.height, m)), int32_t(level(s.depth, m))};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, s.layers};
            blit.dstOffsets[1] = {1, 1, 1};
            vkCmdBlitImage(g.cmd, texture.image, now, blitted.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
            g.barrier();
        }
    }
    g.transition(texture.image, now, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // the first dispatch uses the state bound above, untouched
    uint32_t start = 0;
    bool first = true;
    for (uint32_t m = 0; m < s.mips; m++) {
        uint32_t slices = s.depth > 1 ? level(s.depth, m) : s.layers;
        for (uint32_t z = 0; z < slices; z++) {
            uint32_t next[5] = {columns(m), z, m, start, step};
            if (!first) vkCmdPushConstants(g.cmd, g.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(next), next);
            first = false;
            vkCmdDispatch(g.cmd, columns(m), level(s.height, m), 1);
            start += columns(m) * level(s.height, m);
        }
    }
    g.barrier();
    g.submit();

    const float* values = reinterpret_cast<const float*>(result.data);
    for (int i = 0; i < 16 * 4; i++)
        if (values[i] != 0) {
            expect(false, std::string(f.name) + ": the dynamic offset was lost");
            break;
        }
    std::vector<float> out_(values + 16 * 4, values + (texels + 16) * 4);

    vkDestroyImageView(g.device, view, nullptr);
    g.destroy(texture);
    if (path != Direct) g.destroy(middle);
    if (g.late) g.destroy(blitted);
    g.destroy(source);
    g.destroy(result);
    return out_;
}

float srgbEncode(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }

void compare(Gpu& direct, Gpu& layered, const Format& f, const Shape& s, Path path, bool secondWay) {
    const bool close = squeezed(direct, f);
    std::vector<float> a = run(direct, f, s, path, secondWay, close);
    std::vector<float> b = run(layered, f, s, path, secondWay, close);
    float worst = 0;
    double squares = 0;
    size_t wrong = 0, at = 0;
    for (size_t i = 0; i < a.size(); i++) {
        float x = a[i], y = b[i];
        if (f.srgb && i % 4 != 3) {
            x = srgbEncode(x);
            y = srgbEncode(y);
        }
        float error = std::fabs(x - y);
        squares += double(error) * error;
        if (f.format == VK_FORMAT_BC6H_UFLOAT_BLOCK && i % 4 != 3) error /= std::max({a[i - i % 4], a[i - i % 4 + 1], a[i - i % 4 + 2], 1e-9f});
        if (f.tolerance == 0 && std::memcmp(&a[i], &b[i], 4) == 0) error = 0;
        if (!(error <= f.tolerance)) {
            if (!wrong) at = i;
            wrong++;
        }
        worst = std::max(worst, error);
    }
    std::string name = std::string(f.name) + " " + std::to_string(s.width) + "x" + std::to_string(s.height) + "x" +
                       std::to_string(s.depth) + ", " + kPaths[path];
    if (close) {
        // A block in the wrong place would be off by far more.
        const double range = f.format == VK_FORMAT_BC4_SNORM_BLOCK || f.format == VK_FORMAT_BC5_SNORM_BLOCK ? 4 : 1;
        const double is = squares > 0 ? 10 * std::log10(range * double(a.size()) / squares) : 99;
        std::printf("%-70s %.1f dB\n", name.c_str(), is);
        expect(is > 33, name + ": too far off");
        return;
    }
    std::printf("%-70s max error %g\n", name.c_str(), worst);
    if (wrong)
        expect(false, name + ": " + std::to_string(wrong) + " values differ, first at texel " +
                          std::to_string(at / 4) + " channel " + std::to_string(at % 4) + ": " +
                          std::to_string(a[at]) + " expected, " + std::to_string(b[at]));
}

// Copying a BC image back to a buffer: the blocks on a driver that has BC, zeros when emulated.
void readBack(Gpu& g, const Format& f, bool emulated) {
    Shape s{16, 16, 1, 1, 1};
    Texture texture = g.texture(imageInfo(f.format, s));
    size_t row = 4 * f.blockBytes, stride = 6 * f.blockBytes, size = stride * 4;
    Buffer source = g.buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    Buffer target = g.buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::vector<uint8_t> data = blocks(f, size / f.blockBytes, 1);
    std::memcpy(source.data, data.data(), size);
    std::memset(target.data, 0xab, size);
    VkBufferImageCopy r{};
    r.bufferRowLength = 24;
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {16, 16, 1};
    g.begin();
    g.transition(texture.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(g.cmd, source.buffer, texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    g.transition(texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vkCmdCopyImageToBuffer(g.cmd, texture.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.buffer, 1, &r);
    g.barrier();
    g.submit();
    bool ok = true;
    for (size_t i = 0; i < size; i++) {
        uint8_t wanted = i % stride >= row ? 0xab : emulated ? 0 : data[i];
        // the last row's gap is not part of the copy either
        ok &= target.data[i] == wanted;
    }
    expect(ok, std::string(f.name) + ": image to buffer");
    g.destroy(texture);
    g.destroy(source);
    g.destroy(target);
}

void queries(Gpu& g, const Format& f) {
    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(g.physical, &features);
    expect(features.textureCompressionBC, "textureCompressionBC");
    VkFormatProperties3 properties3{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
    VkFormatProperties2 properties{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
    properties.pNext = &properties3;
    vkGetPhysicalDeviceFormatProperties2(g.physical, f.format, &properties);
    VkFormatFeatureFlags wanted = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                  VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                  VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    expect((properties.formatProperties.optimalTilingFeatures & wanted) == wanted &&
               (properties3.optimalTilingFeatures & wanted) == wanted,
           std::string(f.name) + ": format features");
    // Only where they are decoded, which these drivers have to be told to have done.
    bool marked = properties.formatProperties.bufferFeatures & VK_FORMAT_FEATURE_DISJOINT_BIT;
    expect(marked == (std::getenv("BCN_FORCE_EMULATION") != nullptr), std::string(f.name) + ": the mark of what was decoded");
    VkPhysicalDeviceImageFormatInfo2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    info.format = f.format;
    info.type = VK_IMAGE_TYPE_2D;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageFormatProperties2 image{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    expect(vkGetPhysicalDeviceImageFormatProperties2(g.physical, &info, &image) == VK_SUCCESS,
           std::string(f.name) + ": image format properties");

    // a cube array view, and the memory asked for before the image exists
    VkImageCreateInfo cube = imageInfo(f.format, {32, 32, 1, 12, 6});
    cube.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    VkDeviceImageMemoryRequirements ask{VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS};
    ask.pCreateInfo = &cube;
    VkMemoryRequirements2 req{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(g.device, &ask, &req);
    Texture texture = g.texture(cube);
    VkMemoryRequirements actual;
    vkGetImageMemoryRequirements(g.device, texture.image, &actual);
    expect(req.memoryRequirements.size == actual.size, std::string(f.name) + ": memory requirements");
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = texture.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    view.format = f.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 6, 0, 6};
    VkImageView created;
    CHECK(vkCreateImageView(g.device, &view, nullptr, &created));
    vkDestroyImageView(g.device, created, nullptr);
    g.destroy(texture);
}

}  // namespace

int main() {
    const char* force = std::getenv("BCN_FORCE_EMULATION");
    bool emulated = force && !std::strcmp(force, "1");
    std::printf("layer: %s\n", emulated ? "emulating" : "passing through");
    Gpu direct, layered;
    createGpu(direct, false);
    createGpu(layered, true);

    int i = 0;
    for (const Format& f : kFormats) {
        queries(layered, f);
        bool secondWay = i++ & 1;
        compare(direct, layered, f, {252, 244, 1, 3, 3}, Direct, secondWay);
        compare(direct, layered, f, {13, 7, 1, 1, 4}, Direct, !secondWay);
        compare(direct, layered, f, {124, 92, 1, 2, 2}, ThroughImage, secondWay);
        compare(direct, layered, f, {128, 96, 1, 2, 1}, FromBlocks, secondWay);
        VkImageFormatProperties volume;
        if (vkGetPhysicalDeviceImageFormatProperties(direct.physical, f.format, VK_IMAGE_TYPE_3D,
                                                     VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT, 0,
                                                     &volume) == VK_SUCCESS)
            compare(direct, layered, f, {36, 28, 5, 1, 2}, Direct, secondWay);
        readBack(layered, f, emulated);
    }
    // more decoded texels than one dispatch takes
    compare(direct, layered, kFormats[12], {3000, 3000, 1, 2, 1}, Direct, false);

    std::printf("%d failures, %d validation errors\n", failures, validationErrors);
    return failures || validationErrors ? 1 : 0;
}
