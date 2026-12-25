// Times what games draw most, on the runtime's driver for the graphics chip or on the phone's own.
//
//   libgamedeck_passes.so [-d DRIVER] [WIDTH HEIGHT]
//
// DRIVER is a driver as Android has them, a file with the symbol HMI; without it the phone's own one
// answers. It asks for nothing but Vulkan 1.0, so that every driver has it. The first line it prints
// is the chip and its driver, then there is one for each kind of pass: its name, the milliseconds the
// chip took for one and the milliseconds the processor took to say it. The names are
//
//   sprites   forty batches of ten blended sprites each, over a cleared picture
//   layers    six blended layers over the whole picture, one draw for each
//   effect    the whole picture through one shader
//   copy      a copy of the whole picture without a shader
//   blur      a blur at half the size, over and across
//   frame     all of these one after the other, as a game would have them
//   changes   a thousand tiny draws, each with another pipeline than the one before
//
// The driver for small Adreno chips learns from the first ones how it draws each fastest, so a part of
// them is left out at the beginning, which also has the chip reach its full clock.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <time.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

const uint32_t full_vert[] = {
#include "full.vert.inc"
};
const uint32_t sprites_vert[] = {
#include "sprites.vert.inc"
};
const uint32_t sprite_frag[] = {
#include "sprite.frag.inc"
};
const uint32_t effect_frag[] = {
#include "effect.frag.inc"
};
const uint32_t blur_frag[] = {
#include "blur.frag.inc"
};

#define FUNCTIONS(DO) \
    DO(vkEnumeratePhysicalDevices) DO(vkGetPhysicalDeviceProperties) DO(vkGetPhysicalDeviceQueueFamilyProperties) \
    DO(vkGetPhysicalDeviceMemoryProperties) DO(vkCreateDevice) DO(vkGetDeviceQueue) DO(vkCreateImage) DO(vkCreateImageView) \
    DO(vkGetImageMemoryRequirements) DO(vkGetBufferMemoryRequirements) DO(vkAllocateMemory) DO(vkBindImageMemory) \
    DO(vkBindBufferMemory) DO(vkMapMemory) DO(vkCreateBuffer) DO(vkCreateSampler) DO(vkCreateRenderPass) \
    DO(vkCreateFramebuffer) DO(vkCreateShaderModule) DO(vkCreateDescriptorSetLayout) DO(vkCreatePipelineLayout) \
    DO(vkCreateGraphicsPipelines) DO(vkCreateDescriptorPool) DO(vkAllocateDescriptorSets) DO(vkUpdateDescriptorSets) \
    DO(vkCreateCommandPool) DO(vkAllocateCommandBuffers) DO(vkBeginCommandBuffer) DO(vkEndCommandBuffer) DO(vkCreateQueryPool) \
    DO(vkCmdResetQueryPool) DO(vkCmdWriteTimestamp) DO(vkGetQueryPoolResults) DO(vkCmdBeginRenderPass) DO(vkCmdEndRenderPass) \
    DO(vkCmdBindPipeline) DO(vkCmdBindDescriptorSets) DO(vkCmdPushConstants) DO(vkCmdSetViewport) DO(vkCmdSetScissor) \
    DO(vkCmdDraw) DO(vkCmdPipelineBarrier) DO(vkCmdCopyImage) DO(vkCmdCopyBufferToImage) DO(vkQueueSubmit) \
    DO(vkQueueWaitIdle) DO(vkDeviceWaitIdle)

#define MEMBER(name) PFN_##name name;
FUNCTIONS(MEMBER)
#undef MEMBER

#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
    printf("failed: %d at line %d\n", r, __LINE__); exit(1); } } while (0)

constexpr VkFormat FORMAT = VK_FORMAT_R8G8B8A8_UNORM;
constexpr uint32_t FRAMES = 60, LEARNING = 24, AT_ONCE = 4;

// How Android opens a driver, by the layout of its hardware/hardware.h and hardware/hwvulkan.h.
struct Module {
    uint32_t tag;
    uint16_t version, hal_version;
    const char *id, *name, *author;
    struct { int (*open)(const Module *, const char *, struct Opened **); } *methods;
};

struct Opened {
    uint32_t tag, version;
    Module *module;
    uint64_t reserved[12];
    int (*close)(Opened *);
    PFN_vkEnumerateInstanceExtensionProperties extensions;
    PFN_vkCreateInstance create;
    PFN_vkGetInstanceProcAddr find;
};

struct Batch {
    float color[4];
    float texel[2];
    float seed, size;
};

struct Picture {
    VkImage image;
    VkImageView view;
    VkFramebuffer framebuffer;
    VkDescriptorSet set;
    uint32_t width, height;
};

VkPhysicalDevice physical;
VkDevice device;
VkQueue queue;
VkRenderPass clearing, covering;
VkPipelineLayout layout;
VkDescriptorSetLayout set_layout;
VkDescriptorPool descriptors;
VkSampler sampler;
VkPipeline sprites, layers, effect, blur, other_sprites;
Picture scene, copied, half, half_too, shown, textures[4];

double milliseconds()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

uint32_t memory_type(uint32_t allowed, VkMemoryPropertyFlags wanted)
{
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; i++)
        if (allowed >> i & 1 && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    printf("failed: no memory of kind %x\n", wanted);
    exit(1);
}

VkDeviceMemory memory_for(const VkMemoryRequirements &needs, VkMemoryPropertyFlags wanted)
{
    VkMemoryAllocateInfo info = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    info.allocationSize = needs.size;
    info.memoryTypeIndex = memory_type(needs.memoryTypeBits, wanted);
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(device, &info, nullptr, &memory));
    return memory;
}

Picture make_picture(uint32_t width, uint32_t height, bool drawn)
{
    Picture p = {};
    p.width = width;
    p.height = height;
    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = FORMAT;
    info.extent = { width, height, 1 };
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (drawn) info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    CHECK(vkCreateImage(device, &info, nullptr, &p.image));
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(device, p.image, &needs);
    CHECK(vkBindImageMemory(device, p.image, memory_for(needs, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));

    VkImageViewCreateInfo view = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    view.image = p.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = FORMAT;
    view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    CHECK(vkCreateImageView(device, &view, nullptr, &p.view));

    if (drawn) {
        VkFramebufferCreateInfo framebuffer = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        framebuffer.renderPass = clearing;
        framebuffer.attachmentCount = 1;
        framebuffer.pAttachments = &p.view;
        framebuffer.width = width;
        framebuffer.height = height;
        framebuffer.layers = 1;
        CHECK(vkCreateFramebuffer(device, &framebuffer, nullptr, &p.framebuffer));
    }

    VkDescriptorSetAllocateInfo allocate = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    allocate.descriptorPool = descriptors;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &set_layout;
    CHECK(vkAllocateDescriptorSets(device, &allocate, &p.set));
    VkDescriptorImageInfo image = { sampler, p.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    write.dstSet = p.set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    return p;
}

VkRenderPass make_render_pass(VkAttachmentLoadOp load)
{
    VkAttachmentDescription attachment = {};
    attachment.format = FORMAT;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = load;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference reference = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription subpass = {};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    const VkPipelineStageFlags drawing = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkPipelineStageFlags use = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubpassDependency dependencies[] = {
        { VK_SUBPASS_EXTERNAL, 0, use | drawing, drawing, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, 0 },
        { 0, VK_SUBPASS_EXTERNAL, drawing, use, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0 },
    };
    VkRenderPassCreateInfo info = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    info.attachmentCount = 1;
    info.pAttachments = &attachment;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(device, &info, nullptr, &pass));
    return pass;
}

VkShaderModule make_shader(const uint32_t *code, size_t size)
{
    VkShaderModuleCreateInfo info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    info.codeSize = size;
    info.pCode = code;
    VkShaderModule shader;
    CHECK(vkCreateShaderModule(device, &info, nullptr, &shader));
    return shader;
}

VkPipeline make_pipeline(VkShaderModule vertex, VkShaderModule fragment, bool blended, VkBlendFactor from = VK_BLEND_FACTOR_ONE)
{
    VkPipelineShaderStageCreateInfo stages[2] = {};
    for (int i = 0; i < 2; i++) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = i ? fragment : vertex;
        stages[i].pName = "main";
    }
    VkPipelineVertexInputStateCreateInfo input = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo assembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attachment = {};
    attachment.blendEnable = blended;
    attachment.srcColorBlendFactor = attachment.srcAlphaBlendFactor = from;
    attachment.dstColorBlendFactor = attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    const VkDynamicState states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    info.renderPass = clearing;
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
    return pipeline;
}

void begin_pass(VkCommandBuffer commands, const Picture &to, VkRenderPass pass)
{
    const VkClearValue clear = { { { 0.1f, 0.12f, 0.2f, 1.0f } } };
    VkRenderPassBeginInfo info = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    info.renderPass = pass;
    info.framebuffer = to.framebuffer;
    info.renderArea = { { 0, 0 }, { to.width, to.height } };
    info.clearValueCount = 1;
    info.pClearValues = &clear;
    vkCmdBeginRenderPass(commands, &info, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport = { 0, 0, float(to.width), float(to.height), 0, 1 };
    const VkRect2D scissor = info.renderArea;
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
}

void draw(VkCommandBuffer commands, VkPipeline pipeline, const Picture &from, const Batch &batch, uint32_t vertices)
{
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &from.set, 0, nullptr);
    vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(batch), &batch);
    vkCmdDraw(commands, vertices, 1, 0, 0);
}

void draw_sprites(VkCommandBuffer commands)
{
    begin_pass(commands, scene, clearing);
    for (int i = 0; i < 40; i++)
        draw(commands, sprites, textures[i % 4], { { 1, 1, 1, 0.9f }, {}, float(i), 1 }, 60);
    vkCmdEndRenderPass(commands);
}

void draw_layers(VkCommandBuffer commands)
{
    begin_pass(commands, scene, clearing);
    for (int i = 0; i < 6; i++) draw(commands, layers, textures[i % 4], { { 0.8f, 0.9f, 1, 0.4f }, {}, 0, 1 }, 3);
    vkCmdEndRenderPass(commands);
}

void draw_effect(VkCommandBuffer commands)
{
    begin_pass(commands, shown, covering);
    draw(commands, effect, scene, {}, 3);
    vkCmdEndRenderPass(commands);
}

void move(VkCommandBuffer commands, const Picture &p, VkImageLayout from, VkImageLayout to, VkAccessFlags before, VkAccessFlags after)
{
    const VkPipelineStageFlags all = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkImageMemoryBarrier barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    barrier.srcAccessMask = before;
    barrier.dstAccessMask = after;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = p.image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdPipelineBarrier(commands, all, all, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void draw_copy(VkCommandBuffer commands)
{
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    move(commands, scene, read, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    move(commands, copied, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy region = {};
    region.srcSubresource = region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.extent = { scene.width, scene.height, 1 };
    vkCmdCopyImage(commands, scene.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copied.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    move(commands, scene, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read, 0, VK_ACCESS_SHADER_READ_BIT);
    move(commands, copied, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, read, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
}

void draw_blur(VkCommandBuffer commands)
{
    begin_pass(commands, half, covering);
    draw(commands, blur, scene, { {}, { 1.0f / half.width, 0 }, 0, 0 }, 3);
    vkCmdEndRenderPass(commands);
    begin_pass(commands, half_too, covering);
    draw(commands, blur, half, { {}, { 0, 1.0f / half.height }, 0, 0 }, 3);
    vkCmdEndRenderPass(commands);
}

void draw_frame(VkCommandBuffer commands)
{
    draw_sprites(commands);
    draw_copy(commands);
    draw_blur(commands);
    draw_effect(commands);
}

void draw_changes(VkCommandBuffer commands)
{
    begin_pass(commands, scene, clearing);
    for (int i = 0; i < 1000; i++)
        draw(commands, i & 1 ? sprites : other_sprites, textures[i % 4], { { 1, 1, 1, 1 }, {}, float(i), 0.05f }, 6);
    vkCmdEndRenderPass(commands);
}

struct Kind { const char *name; void (*draw)(VkCommandBuffer); };

const Kind kinds[] = {
    { "sprites", draw_sprites }, { "layers", draw_layers }, { "effect", draw_effect }, { "copy", draw_copy },
    { "blur", draw_blur }, { "frame", draw_frame }, { "changes", draw_changes },
};

double middle(std::vector<double> &values)
{
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

PFN_vkGetInstanceProcAddr open_driver(const char *path, PFN_vkCreateInstance *create)
{
    if (!path) {
        void *library = dlopen("libvulkan.so", RTLD_NOW);
        if (!library) library = dlopen("libvulkan.so.1", RTLD_NOW);
        auto find = library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr")) : nullptr;
        if (find) *create = reinterpret_cast<PFN_vkCreateInstance>(find(nullptr, "vkCreateInstance"));
        return find;
    }
    void *library = dlopen(path, RTLD_NOW);
    auto module = library ? static_cast<const Module *>(dlsym(library, "HMI")) : nullptr;
    Opened *opened = nullptr;
    if (!module || module->methods->open(module, "vk0", &opened)) {
        const char *why = dlerror();
        printf("failed: %s\n", why ? why : path);
        return nullptr;
    }
    *create = opened->create;
    return opened->find;
}

} // namespace

int main(int argc, char **argv)
{
    const char *path = nullptr;
    int next = 1;
    if (argc > 2 && !strcmp(argv[1], "-d")) {
        path = argv[2];
        next = 3;
    }
    const uint32_t width = argc > next + 1 ? atoi(argv[next]) : 1280, height = argc > next + 1 ? atoi(argv[next + 1]) : 720;
    if (width < 64 || height < 64 || width > 8192 || height > 8192) {
        printf("failed: a picture of %ux%u\n", width, height);
        return 1;
    }
    setvbuf(stdout, nullptr, _IOLBF, 0);

    PFN_vkCreateInstance create = nullptr;
    const PFN_vkGetInstanceProcAddr find = open_driver(path, &create);
    if (!find || !create) {
        printf("failed: no Vulkan\n");
        return 1;
    }
    VkInstanceCreateInfo instance_info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    VkInstance instance;
    CHECK(create(&instance_info, nullptr, &instance));
#define FIND(name) if (!(name = reinterpret_cast<PFN_##name>(find(instance, #name)))) { printf("failed: no " #name "\n"); return 1; }
    FUNCTIONS(FIND)
#undef FIND

    uint32_t count = 1;
    const VkResult listed = vkEnumeratePhysicalDevices(instance, &count, &physical);
    if ((listed != VK_SUCCESS && listed != VK_INCOMPLETE) || !count) {
        printf("failed: no graphics chip\n");
        return 1;
    }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical, &properties);
    std::vector<VkQueueFamilyProperties> families(16);
    count = families.size();
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    uint32_t family = 0;
    while (family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family++;
    if (family == count || !families[family].timestampValidBits) {
        printf("failed: the driver tells no times\n");
        return 1;
    }
    const uint64_t valid = families[family].timestampValidBits == 64 ? ~0ull : (1ull << families[family].timestampValidBits) - 1;
    printf("%s, Vulkan %u.%u.%u, driver %x, %ux%u\n", properties.deviceName, VK_VERSION_MAJOR(properties.apiVersion),
           VK_VERSION_MINOR(properties.apiVersion), VK_VERSION_PATCH(properties.apiVersion), properties.driverVersion, width, height);

    const float priority = 1;
    VkDeviceQueueCreateInfo queue_info = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    queue_info.queueFamilyIndex = family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    VkDeviceCreateInfo device_info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    CHECK(vkCreateDevice(physical, &device_info, nullptr, &device));
    vkGetDeviceQueue(device, family, 0, &queue);

    VkSamplerCreateInfo sampler_info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    CHECK(vkCreateSampler(device, &sampler_info, nullptr, &sampler));
    const VkDescriptorSetLayoutBinding binding = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
    VkDescriptorSetLayoutCreateInfo set_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    set_info.bindingCount = 1;
    set_info.pBindings = &binding;
    CHECK(vkCreateDescriptorSetLayout(device, &set_info, nullptr, &set_layout));
    const VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Batch) };
    VkPipelineLayoutCreateInfo layout_info = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &set_layout;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &range;
    CHECK(vkCreatePipelineLayout(device, &layout_info, nullptr, &layout));
    const VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16 };
    VkDescriptorPoolCreateInfo descriptors_info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    descriptors_info.maxSets = 16;
    descriptors_info.poolSizeCount = 1;
    descriptors_info.pPoolSizes = &size;
    CHECK(vkCreateDescriptorPool(device, &descriptors_info, nullptr, &descriptors));

    clearing = make_render_pass(VK_ATTACHMENT_LOAD_OP_CLEAR);
    covering = make_render_pass(VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    scene = make_picture(width, height, true);
    copied = make_picture(width, height, true);
    shown = make_picture(width, height, true);
    half = make_picture(width / 2, height / 2, true);
    half_too = make_picture(width / 2, height / 2, true);
    const VkShaderModule whole = make_shader(full_vert, sizeof(full_vert)), many = make_shader(sprites_vert, sizeof(sprites_vert));
    const VkShaderModule sprite = make_shader(sprite_frag, sizeof(sprite_frag));
    sprites = make_pipeline(many, sprite, true);
    other_sprites = make_pipeline(many, sprite, true, VK_BLEND_FACTOR_SRC_ALPHA);
    layers = make_pipeline(whole, sprite, true);
    effect = make_pipeline(whole, make_shader(effect_frag, sizeof(effect_frag)), false);
    blur = make_pipeline(whole, make_shader(blur_frag, sizeof(blur_frag)), false);

    VkCommandPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = family;
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pool_info, nullptr, &pool));
    VkCommandBuffer commands;
    VkCommandBufferAllocateInfo allocate = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    allocate.commandPool = pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    CHECK(vkAllocateCommandBuffers(device, &allocate, &commands));
    VkQueryPoolCreateInfo query_info = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    query_info.queryCount = 2;
    VkQueryPool times;
    CHECK(vkCreateQueryPool(device, &query_info, nullptr, &times));
    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;

    // Round spots with soft edges, as most sprites are: clear at the sides, full in the middle.
    constexpr uint32_t SIDE = 256;
    VkBufferCreateInfo buffer_info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    buffer_info.size = SIDE * SIDE * 4 * 4;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer;
    CHECK(vkCreateBuffer(device, &buffer_info, nullptr, &buffer));
    VkMemoryRequirements needs;
    vkGetBufferMemoryRequirements(device, buffer, &needs);
    const VkDeviceMemory memory = memory_for(needs, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    void *mapped;
    CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    auto pixels = static_cast<uint8_t *>(mapped);
    for (uint32_t i = 0; i < SIDE * SIDE * 4; i++) {
        const int x = int(i % SIDE) - 128, y = int(i / SIDE % SIDE) - 128, which = i / (SIDE * SIDE);
        const int alpha = std::clamp((128 * 128 - x * x - y * y) / 24, 0, 255);
        const uint8_t pixel[4] = { uint8_t(x * (which + 1)), uint8_t(y * 2 + which * 60), uint8_t((x ^ y) + 128), uint8_t(alpha) };
        memcpy(pixels + i * 4, pixel, 4);
    }
    CHECK(vkBeginCommandBuffer(commands, &begin));
    for (uint32_t i = 0; i < 4; i++) {
        textures[i] = make_picture(SIDE, SIDE, false);
        move(commands, textures[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region = {};
        region.bufferOffset = SIDE * SIDE * 4 * i;
        region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.imageExtent = { SIDE, SIDE, 1 };
        vkCmdCopyBufferToImage(commands, buffer, textures[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        move(commands, textures[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
    CHECK(vkEndCommandBuffer(commands));
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    for (const Kind &kind : kinds) {
        std::vector<double> chip, processor;
        for (uint32_t i = 0; i < FRAMES; i++) {
            const double before = milliseconds();
            CHECK(vkBeginCommandBuffer(commands, &begin));
            vkCmdResetQueryPool(commands, times, 0, 2);
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, times, 0);
            // Several at once, so that the time between two does not count, nor the chip fall asleep.
            for (uint32_t k = 0; k < AT_ONCE; k++) kind.draw(commands);
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, times, 1);
            CHECK(vkEndCommandBuffer(commands));
            CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
            const double said = milliseconds() - before;
            CHECK(vkQueueWaitIdle(queue));
            uint64_t ticks[2];
            CHECK(vkGetQueryPoolResults(device, times, 0, 2, sizeof(ticks), ticks, sizeof(ticks[0]),
                                        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            if (i < LEARNING) continue;
            chip.push_back(double((ticks[1] - ticks[0]) & valid) * properties.limits.timestampPeriod / 1e6 / AT_ONCE);
            processor.push_back(said / AT_ONCE);
        }
        printf("%s %.2f ms, said in %.2f ms\n", kind.name, middle(chip), middle(processor));
    }
    vkDeviceWaitIdle(device);
    // Everything goes with the program.
    return 0;
}
