#include "gpu.h"
#include "store.h"

#include "format.h"
#include "log.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <string>

namespace gd {

std::shared_ptr<Gpu> Gpu::create() {
    static Mutex lock;
    static std::weak_ptr<Connection>& known = *new std::weak_ptr<Connection>;
    std::shared_ptr<Connection> connection;
    {
        Guard guard(lock);
        connection = known.lock();
        if (!connection) {
            connection = std::make_shared<Connection>();
            if (!connection->open()) return nullptr;
            known = connection;
        }
    }
    auto gpu = std::make_shared<Gpu>(std::move(connection));
    VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphore = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    if (gpu->vk.CreateSemaphore(gpu->device, &semaphore, nullptr, &gpu->timeline) != VK_SUCCESS) return nullptr;
    gpu->loadPipelines();
    return gpu;
}

Gpu::Gpu(std::shared_ptr<Connection> connection)
    : connection_(std::move(connection)), vk(connection_->vk), caps(connection_->caps), instance(connection_->instance), physical(connection_->physical),
      device(connection_->device), queue(connection_->queue), queueLock(connection_->queueLock) {}

Gpu::~Gpu() {
    store.reset();
    finish();
    for (auto& b : staging_) vk.DestroyBuffer(device, b->buffer, nullptr);
    for (auto& p : earlyPools_) vk.DestroyCommandPool(device, p.pool, nullptr);
    for (auto& c : chunks_) {
        taken -= c->size;
        vk.FreeMemory(device, c->memory, nullptr);
    }
    if (pipelineCache) vk.DestroyPipelineCache(device, pipelineCache, nullptr);
    if (timeline) vk.DestroySemaphore(device, timeline, nullptr);
}

Connection::~Connection() {
    if (device) vk.DestroyDevice(device, nullptr);
    if (instance) vk.DestroyInstance(instance, nullptr);
}

bool Connection::open() {
    if (!vk.loadGlobal()) {
        log("no Vulkan here");
        return false;
    }
    return createInstance() && createDevice();
}

bool Connection::createInstance() {
    uint32_t version = 0;
    vk.EnumerateInstanceVersion(&version);
    if (version < VK_API_VERSION_1_3) {
        log("Vulkan 1.3 is needed, the loader has %u.%u", VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version));
        return false;
    }
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pEngineName = "Deviant";
    app.engineVersion = 1;
    app.apiVersion = VK_API_VERSION_1_3;
    const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = 2;
    info.ppEnabledExtensionNames = extensions;
    VkResult result = vk.CreateInstance(&info, nullptr, &instance);
    if (result != VK_SUCCESS) {
        log("no Vulkan instance: %d", result);
        return false;
    }
    return vk.loadInstance(instance);
}

bool Connection::createDevice() {
    uint32_t count = 0;
    vk.EnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vk.EnumeratePhysicalDevices(instance, &count, devices.data());
    if (devices.empty()) {
        log("no graphics chip");
        return false;
    }
    // The first that is not a program pretending to be one.
    physical = devices[0];
    for (auto d : devices) {
        VkPhysicalDeviceProperties2 p = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        vk.GetPhysicalDeviceProperties2(d, &p);
        if (p.properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
            physical = d;
            break;
        }
    }

    vk.EnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> known(count);
    vk.EnumerateDeviceExtensionProperties(physical, nullptr, &count, known.data());
    std::vector<const char*> extensions;
    auto has = [&](const char* name) {
        return std::any_of(known.begin(), known.end(), [&](auto& e) { return !strcmp(e.extensionName, name); });
    };
    auto want = [&](const char* name) {
        if (!has(name)) return false;
        extensions.push_back(name);
        return true;
    };

    // ---- What the chip can do ----
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f11};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &f12};
    VkPhysicalDeviceFeatures2 all = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13};
    auto add = [&](auto& feature) {
        feature.pNext = all.pNext;
        all.pNext = &feature;
    };
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT library = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
    VkPhysicalDeviceCustomBorderColorFeaturesEXT border = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceDepthClipEnableFeaturesEXT clip = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
    VkPhysicalDeviceRobustness2FeaturesEXT robust = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT divisor = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT};
    VkPhysicalDeviceMaintenance5FeaturesKHR five = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
    VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT unused = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT};
    if (has(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) && want(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
        add(library);
    }
    if (want(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME)) add(feedback);
    if (want(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME)) add(border);
    if (want(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME)) add(clip);
    if (want(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME)) add(robust);
    if (want(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME)) add(divisor);
    if (want(VK_KHR_MAINTENANCE_5_EXTENSION_NAME)) add(five);
    if (want(VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME)) add(unused);
    caps.stencilExport = want(VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME);
    caps.conservative = want(VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME);
    want(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if (!want(VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        log("the driver cannot show pictures");
        return false;
    }
    caps.mutableScreen = want(VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME);

    VkPhysicalDeviceProperties2 properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &caps.properties12};
    caps.properties12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT libraryProperties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
    if (has(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME)) caps.properties12.pNext = &libraryProperties;
    vk.GetPhysicalDeviceProperties2(physical, &properties);
    caps.properties = properties.properties;
    caps.properties12.pNext = nullptr;
    if (caps.properties.apiVersion < VK_API_VERSION_1_3) {
        log("%s has Vulkan %u.%u, 1.3 is needed", caps.properties.deviceName, VK_API_VERSION_MAJOR(caps.properties.apiVersion),
            VK_API_VERSION_MINOR(caps.properties.apiVersion));
        return false;
    }
    vk.GetPhysicalDeviceFeatures2(physical, &all);
    if (!f13.dynamicRendering || !f13.synchronization2 || !f12.timelineSemaphore || !f13.shaderDemoteToHelperInvocation) {
        log("%s lacks what drawing needs", caps.properties.deviceName);
        return false;
    }
    caps.features = all.features;
    caps.pipelineLibrary = library.graphicsPipelineLibrary && libraryProperties.graphicsPipelineLibraryFastLinking;
    caps.transformFeedback = feedback.transformFeedback;
    caps.customBorder = border.customBorderColors && border.customBorderColorWithoutFormat;
    caps.depthClip = clip.depthClipEnable;
    caps.robustness2 = robust.robustBufferAccess2 && robust.robustImageAccess2;
    caps.attributeDivisor = divisor.vertexAttributeInstanceRateDivisor;
    caps.maintenance5 = five.maintenance5;
    caps.unusedAttachments = unused.dynamicRenderingUnusedAttachments;
    caps.drawParameters = f11.shaderDrawParameters;
    caps.layerFromVertex = f12.shaderOutputLayer;
    caps.samplerMinMax = f12.samplerFilterMinmax;
    caps.mirrorClamp = f12.samplerMirrorClampToEdge;
    caps.pipelineCacheControl = f13.pipelineCreationCacheControl;

    // Everything there is gets turned on but what costs speed and nobody asks for.
    all.features.sparseBinding = all.features.sparseResidencyBuffer = all.features.sparseResidencyImage2D = false;
    all.features.sparseResidencyImage3D = all.features.sparseResidencyAliased = false;
    all.features.sparseResidency2Samples = all.features.sparseResidency4Samples = all.features.sparseResidency8Samples = all.features.sparseResidency16Samples = false;
    f12.bufferDeviceAddressCaptureReplay = f12.bufferDeviceAddressMultiDevice = false;
    f11.protectedMemory = false;
    f11.multiview = f11.multiviewGeometryShader = f11.multiviewTessellationShader = false;

    vk.GetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vk.GetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    uint32_t family = 0;
    constexpr VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    while (family < count && (families[family].queueFlags & needed) != needed) family++;
    // Everything goes to the first queue that can do it all: phones have one.
    if (family != 0) {
        log("the first queue cannot draw");
        return false;
    }
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queues.queueCount = 1;
    queues.pQueuePriorities = &priority;
    VkDeviceCreateInfo info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &all};
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queues;
    info.enabledExtensionCount = uint32_t(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    VkResult result = vk.CreateDevice(physical, &info, nullptr, &device);
    if (result != VK_SUCCESS) {
        log("no Vulkan device: %d", result);
        return false;
    }
    if (!vk.loadDevice(device)) return false;
    vk.GetDeviceQueue(device, 0, 0, &queue);

    VkPhysicalDeviceMemoryProperties2 memory = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    vk.GetPhysicalDeviceMemoryProperties2(physical, &memory);
    caps.memory = memory.memoryProperties;

    VkFormatProperties2 d24 = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
    vk.GetPhysicalDeviceFormatProperties2(physical, VK_FORMAT_D24_UNORM_S8_UINT, &d24);
    // Where blocks are made up by the app's own layer they cannot be copied out again.
    VkFormatProperties2 blocks = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
    vk.GetPhysicalDeviceFormatProperties2(physical, VK_FORMAT_BC3_UNORM_BLOCK, &blocks);
    caps.readsBlocks = !(blocks.formatProperties.bufferFeatures & VK_FORMAT_FEATURE_DISJOINT_BIT);
    useDepth32ForDepth24(!(d24.formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT));

    log("Direct3D on %s, driver %s %s%s", caps.properties.deviceName, caps.properties12.driverName, caps.properties12.driverInfo,
        caps.pipelineLibrary ? ", shaders ready ahead" : "");
    return true;
}

// ================ Memory ================

int Gpu::memoryType(uint32_t allowed, Use use) const {
    constexpr VkMemoryPropertyFlags LOCAL = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, SEEN = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                    COHERENT = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, CACHED = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    static const VkMemoryPropertyFlags wishes[3][3] = {
        {LOCAL, 0, 0},
        {LOCAL | SEEN | COHERENT, SEEN | COHERENT, SEEN},
        {SEEN | COHERENT | CACHED, SEEN | CACHED, SEEN | COHERENT},
    };
    for (auto wish : wishes[int(use)]) {
        int best = -1;
        for (uint32_t i = 0; i < caps.memory.memoryTypeCount; i++) {
            auto flags = caps.memory.memoryTypes[i].propertyFlags;
            if (!(allowed >> i & 1) || (flags & wish) != wish || (flags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) ||
                (flags & VK_MEMORY_PROPERTY_PROTECTED_BIT))
                continue;
            // Writing goes faster past the cache than through it.
            if (best < 0 || (use == Use::Upload && (caps.memory.memoryTypes[best].propertyFlags & CACHED) && !(flags & CACHED))) best = int(i);
        }
        if (best >= 0) return best;
    }
    return -1;
}

// Taken in ever larger pieces, so that no more than about an eighth lies unused, in small games too.
VkDeviceSize Gpu::pieceOf(uint32_t type, Use use) const {
    VkDeviceSize have = 0;
    for (auto& c : chunks_) if (c->type == type && c->use == use) have += c->size;
    const VkDeviceSize least = 4 << 20, most = 16 << 20;
    return std::clamp(std::bit_floor(have / 8), least, most);
}

bool Gpu::allocate(const VkMemoryRequirements& needs, Use use, bool alone, VkImage image, Memory& out) {
    int type = memoryType(needs.memoryTypeBits, use);
    if (type < 0) return false;
    bool coherent = caps.memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // What is flushed or read back must not share its last bytes with a neighbour.
    VkDeviceSize alignment = std::max<VkDeviceSize>(needs.alignment, coherent ? 16 : caps.properties.limits.nonCoherentAtomSize);
    VkDeviceSize size = alignUp(needs.size, alignment);

    Guard guard(memoryLock_);
    const VkDeviceSize whole = pieceOf(uint32_t(type), use);
    const bool asked = alone;
    alone |= size > whole / 2;
    auto take = [&](Chunk& c, std::map<VkDeviceSize, VkDeviceSize>::iterator at) {
        VkDeviceSize start = alignUp(at->first, alignment), from = at->first, length = at->second;
        c.free.erase(at);
        if (start > from) c.free[from] = start - from;
        if (from + length > start + size) c.free[start + size] = from + length - start - size;
        c.used += size;
        out = {c.memory, start, size, c.mapped ? c.mapped + start : nullptr, &c, coherent};
    };
    if (!asked) {
        // The tightest place there is: large ones stay whole for what is large.
        Chunk* tightest = nullptr;
        std::map<VkDeviceSize, VkDeviceSize>::iterator place;
        for (auto& c : chunks_) {
            if (c->type != uint32_t(type) || c->use != use || c->alone || c->leaving) continue;
            for (auto at = c->free.begin(); at != c->free.end(); ++at) {
                if (alignUp(at->first, alignment) + size > at->first + at->second) continue;
                if (tightest && at->second >= place->second) continue;
                tightest = c.get();
                place = at;
            }
        }
        if (tightest) {
            take(*tightest, place);
            return true;
        }
    }
    auto chunk = std::make_unique<Chunk>();
    chunk->type = uint32_t(type);
    chunk->use = use;
    chunk->alone = alone;
    VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = image;
    if (alone && image) info.pNext = &dedicated;
    info.memoryTypeIndex = uint32_t(type);
    VkResult result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // When memory runs short a smaller piece may still be had.
    for (VkDeviceSize ask = alone ? size : whole; ask >= size && result != VK_SUCCESS; ask /= 2) {
        info.allocationSize = chunk->size = ask;
        result = vk.AllocateMemory(device, &info, nullptr, &chunk->memory);
    }
    if (result != VK_SUCCESS) {
        GD_LOG_SOME("no memory for %llu bytes: %d", static_cast<unsigned long long>(size), result);
        return false;
    }
    if (use != Use::Image) {
        void* mapped = nullptr;
        if (vk.MapMemory(device, chunk->memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vk.FreeMemory(device, chunk->memory, nullptr);
            return false;
        }
        chunk->mapped = static_cast<uint8_t*>(mapped);
    }
    chunk->free[0] = chunk->size;
    taken += chunk->size;
    chunks_.push_back(std::move(chunk));
    take(*chunks_.back(), chunks_.back()->free.begin());
    return true;
}

void Gpu::release(const Memory& memory) {
    if (!memory.chunk) return;
    if (memory.target) targets -= memory.size;
    Guard guard(memoryLock_);
    Chunk& c = *memory.chunk;
    c.used -= memory.size;
    auto [at, fresh] = c.free.emplace(memory.offset, memory.size);
    auto next = std::next(at);
    if (next != c.free.end() && at->first + at->second == next->first) {
        at->second += next->second;
        c.free.erase(next);
    }
    if (at != c.free.begin()) {
        auto before = std::prev(at);
        if (before->first + before->second == at->first) {
            before->second += at->second;
            c.free.erase(at);
        }
    }
    if (c.used) return;
    // One empty chunk of a kind is kept for a moment: a game that frees a level loads the next.
    c.emptySince = GetTickCount64();
    bool spare = false;
    for (auto& other : chunks_) spare |= other.get() != &c && !other->used && other->type == c.type && other->use == c.use;
    if (!spare && !c.alone) return;
    taken -= c.size;
    vk.FreeMemory(device, c.memory, nullptr);
    std::erase_if(chunks_, [&](auto& other) { return other.get() == &c; });
}

Gpu::Account Gpu::account() {
    Account a;
    a.targets = targets;
    {
        Guard guard(stagingLock_);
        for (auto& b : staging_) a.staging += b->memory.size;
    }
    Guard guard(memoryLock_);
    for (auto& c : chunks_) {
        (c->use == Use::Image ? a.images : a.buffers) += c->used;
        a.loose += c->size - c->used;
    }
    a.images -= std::min(a.images, a.targets);
    a.buffers -= std::min(a.buffers, a.staging);
    return a;
}

Chunk* Gpu::sparsest(const std::map<Chunk*, VkDeviceSize>& ours) {
    Guard guard(memoryLock_);
    Chunk* found = nullptr;
    for (auto& c : chunks_) {
        c->leaving = false;
        auto known = ours.find(c.get());
        if (c->alone || !c->used || c->used * 5 > c->size * 2 || known == ours.end() || known->second != c->used) continue;
        if (!found || c->used * found->size < found->used * c->size) found = c.get();
    }
    if (!found) return nullptr;
    // Only if the others have room for it.
    VkDeviceSize room = 0;
    for (auto& c : chunks_)
        if (c.get() != found && !c->alone && c->type == found->type && c->use == found->use) room += c->size - c->used;
    if (room < found->used * 2) return nullptr;
    found->leaving = true;
    return found;
}

bool Gpu::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Use use, VkBuffer& buffer, Memory& memory) {
    VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    if (vk.CreateBuffer(device, &info, nullptr, &buffer) != VK_SUCCESS) return false;
    VkBufferMemoryRequirementsInfo2 which = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, nullptr, buffer};
    VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vk.GetBufferMemoryRequirements2(device, &which, &needs);
    if (allocate(needs.memoryRequirements, use, false, VK_NULL_HANDLE, memory) &&
        vk.BindBufferMemory(device, buffer, memory.memory, memory.offset) == VK_SUCCESS)
        return true;
    vk.DestroyBuffer(device, buffer, nullptr);
    release(memory);
    buffer = VK_NULL_HANDLE;
    memory = {};
    return false;
}

// ================ Progress ================

uint64_t Gpu::completed() {
    uint64_t value = 0;
    if (vk.GetSemaphoreCounterValue(device, timeline, &value) == VK_ERROR_DEVICE_LOST) lost = true;
    if (lost) value = recording - 1;
    completed_ = value;
    return value;
}

bool Gpu::wait(uint64_t submission) {
    if (completed_ >= submission || lost) return !lost;
    VkSemaphoreWaitInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &timeline;
    info.pValues = &submission;
    VkResult result = vk.WaitSemaphores(device, &info, 10'000'000'000ull);
    if (result != VK_SUCCESS) {
        log("the graphics chip does not answer: %d", result);
        lost = true;
        return false;
    }
    completed();
    return true;
}

void Gpu::later(std::function<void()> free) {
    Guard guard(garbageLock_);
    garbage_.push_back({recording, std::move(free)});
}

void Gpu::finish() {
    {
        // Other devices of the program may be at work.
        Guard guard(queueLock);
        vk.DeviceWaitIdle(device);
    }
    while (true) {
        std::deque<Garbage> all;
        {
            Guard guard(garbageLock_);
            all.swap(garbage_);
        }
        if (all.empty()) return;
        for (auto& g : all) g.free();
    }
}

void Gpu::collect() {
    uint64_t done = completed();
    std::vector<std::function<void()>> ready;
    {
        Guard guard(garbageLock_);
        while (!garbage_.empty() && garbage_.front().submission <= done) {
            ready.push_back(std::move(garbage_.front().free));
            garbage_.pop_front();
        }
    }
    for (auto& free : ready) free();

    {
        Guard guard(memoryLock_);
        ULONGLONG now = GetTickCount64();
        std::erase_if(chunks_, [&](auto& c) {
            if (c->used || now - c->emptySince < 2000) return false;
            taken -= c->size;
            vk.FreeMemory(device, c->memory, nullptr);
            return true;
        });
    }

    // Large pieces are not kept, nor are more than a few of the others.
    Guard guard(stagingLock_);
    size_t kept = 0;
    std::erase_if(staging_, [&](auto& b) {
        if (b.get() == filling_ || b->held || b->submission > done) return false;
        if (b->size == STAGING_BLOCK && ++kept <= 2) return false;
        vk.DestroyBuffer(device, b->buffer, nullptr);
        release(b->memory);
        return true;
    });
}

VkCommandBuffer Gpu::begin(std::deque<CommandPool>& pools) {
    CommandPool pool;
    if (!pools.empty() && pools.front().submission <= completed()) {
        pool = pools.front();
        pools.pop_front();
        vk.ResetCommandPool(device, pool.pool, 0);
    } else {
        VkCommandPoolCreateInfo info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        if (vk.CreateCommandPool(device, &info, nullptr, &pool.pool) != VK_SUCCESS) return VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo buffers = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (vk.AllocateCommandBuffers(device, &buffers, &pool.buffer) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    pool.submission = recording;
    pools.push_back(pool);
    VkCommandBufferBeginInfo info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.BeginCommandBuffer(pool.buffer, &info);
    return pool.buffer;
}

VkCommandBuffer Gpu::earlyCommands() {
    if (early_) return early_;
    early_ = begin(earlyPools_);
    if (!early_) return early_;
    // What the previous submission wrote has to be there before it is written over.
    VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &barrier;
    vk.CmdPipelineBarrier2(early_, &info);
    return early_;
}

bool Gpu::now(const std::function<void(VkCommandBuffer)>& use) {
    std::deque<CommandPool> pools;
    VkCommandBuffer commands = begin(pools);
    bool done = false;
    if (commands) {
        use(commands);
        VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.memoryBarrierCount = 1;
        info.pMemoryBarriers = &barrier;
        vk.CmdPipelineBarrier2(commands, &info);
        vk.EndCommandBuffer(commands);
        VkCommandBufferSubmitInfo buffer = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        buffer.commandBuffer = commands;
        VkSubmitInfo2 submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &buffer;
        Guard guard(queueLock);
        done = vk.QueueSubmit2(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vk.QueueWaitIdle(queue) == VK_SUCCESS;
    }
    for (auto& p : pools) vk.DestroyCommandPool(device, p.pool, nullptr);
    return done;
}

VkCommandBuffer Gpu::takeEarly() {
    Guard guard(earlyLock_);
    VkCommandBuffer taken = early_;
    if (!taken) return taken;
    VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &barrier;
    vk.CmdPipelineBarrier2(taken, &info);
    vk.EndCommandBuffer(taken);
    // It may have begun before the submission it now goes out with.
    earlyPools_.back().submission = recording;
    early_ = VK_NULL_HANDLE;
    return taken;
}

Staging Gpu::stage(VkDeviceSize size, VkDeviceSize alignment) {
    alignment = std::max<VkDeviceSize>(alignment, 16);
    Guard guard(stagingLock_);
    if (filling_ && size <= STAGING_BLOCK / 2) {
        VkDeviceSize at = alignUp(filling_->used, alignment);
        if (at + size <= filling_->size) {
            filling_->used = at + size;
            return {filling_, at};
        }
    }
    StagingBlock* block = nullptr;
    if (size <= STAGING_BLOCK / 2) {
        uint64_t done = completed();
        for (auto& b : staging_)
            if (b.get() != filling_ && b->size == STAGING_BLOCK && !b->held && b->submission <= done) block = b.get();
    }
    if (!block) {
        auto fresh = std::make_unique<StagingBlock>();
        fresh->size = size <= STAGING_BLOCK / 2 ? STAGING_BLOCK : size;
        fresh->recording = &recording;
        if (!createBuffer(fresh->size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Use::Upload, fresh->buffer, fresh->memory)) return {};
        block = fresh.get();
        staging_.push_back(std::move(fresh));
    }
    block->used = size;
    if (block->size == STAGING_BLOCK) filling_ = block;
    return {block, 0};
}

// ================ Shaders kept from one run to the next ================

std::string keptPath(const char* ending) {
    char folder[MAX_PATH] = "";
    DWORD length = GetEnvironmentVariableA("GAMEDECK_SHADER_CACHE", folder, sizeof folder);
    if (!length || length >= sizeof folder) return {};
    char program[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, program, sizeof program);
    const char* name = strrchr(program, '\\');
    return std::string(folder) + "\\" + (name ? name + 1 : program) + ending;
}

std::vector<char> readWhole(const std::string& path) {
    std::vector<char> data;
    FILE* file = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    if (!file) return data;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    data.resize(size > 0 ? size_t(size) : 0);
    if (fread(data.data(), 1, data.size(), file) != data.size()) data.clear();
    fclose(file);
    return data;
}

bool writeWhole(const std::string& path, const std::vector<char>& data) {
    if (path.empty()) return false;
    std::string aside = path + ".new";
    FILE* file = fopen(aside.c_str(), "wb");
    if (!file) return false;
    bool whole = fwrite(data.data(), 1, data.size(), file) == data.size();
    whole &= !fclose(file);
    return whole && MoveFileExA(aside.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

void Gpu::loadPipelines() {
    auto data = readWhole(keptPath(".gamedeck"));
    // The driver itself looks whether the data is its own.
    VkPipelineCacheCreateInfo info = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = data.size();
    info.pInitialData = data.data();
    if (vk.CreatePipelineCache(device, &info, nullptr, &pipelineCache) != VK_SUCCESS) {
        info.initialDataSize = 0;
        vk.CreatePipelineCache(device, &info, nullptr, &pipelineCache);
    }
    if (pipelineCache) vk.GetPipelineCacheData(device, pipelineCache, &savedSize_, nullptr);
}

void Gpu::savePipelines() {
    if (!newPipelines.exchange(0) || !pipelineCache) return;
    auto path = keptPath(".gamedeck");
    if (path.empty()) return;
    size_t size = 0;
    vk.GetPipelineCacheData(device, pipelineCache, &size, nullptr);
    // All that was made was known already.
    if (size <= savedSize_) return;
    std::vector<char> data(size);
    // Some more may have come in between; those are for the next time.
    VkResult result = vk.GetPipelineCacheData(device, pipelineCache, &size, data.data());
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) return;
    data.resize(size);
    if (writeWhole(path, data)) savedSize_ = size;
}

}  // namespace gd
