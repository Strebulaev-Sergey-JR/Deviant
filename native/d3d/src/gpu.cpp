#include "gpu.h"
#include "store.h"

#include "format.h"
#include "log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace gd {

namespace {

// The longest that room is waited for at once.
constexpr uint64_t ROOM_WAIT = 1'000'000'000ull;
constexpr ULONGLONG SPARES_IDLE_MS = 2000;

}  // namespace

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
    if (gpu->vk.CreateSemaphore(gpu->device, &semaphore, nullptr, &gpu->earlyTimeline) != VK_SUCCESS) return nullptr;
    gpu->measureWide();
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
    closeMemory();
    for (auto& [what, layout] : setLayouts_) vk.DestroyDescriptorSetLayout(device, layout, nullptr);
    if (pipelineCache) vk.DestroyPipelineCache(device, pipelineCache, nullptr);
    if (timeline) vk.DestroySemaphore(device, timeline, nullptr);
    if (earlyTimeline) vk.DestroySemaphore(device, earlyTimeline, nullptr);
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
    VkPhysicalDevicePresentIdFeaturesKHR numbered = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
    VkPhysicalDevicePresentWaitFeaturesKHR awaited = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
    if (has(VK_KHR_PRESENT_ID_EXTENSION_NAME) && want(VK_KHR_PRESENT_WAIT_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
        add(numbered);
        add(awaited);
    }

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
    caps.tellsWhenSeen = numbered.presentId && awaited.presentWait;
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
    caps.tellsWhenSeen &= vk.WaitForPresentKHR != nullptr;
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

    log("Direct3D on %s, driver %s %s%s%s", caps.properties.deviceName, caps.properties12.driverName, caps.properties12.driverInfo,
        caps.pipelineLibrary ? ", shaders ready ahead" : "", caps.tellsWhenSeen ? ", tells when pictures are seen" : "");
    return true;
}

// ================ Progress ================

// From now on all counts as done, and is freed: the chip may still be at what it took before, so that is
// waited for first.
void Gpu::refused(VkResult result) {
    if (result != VK_ERROR_DEVICE_LOST) {
        Guard guard(queueLock);
        vk.DeviceWaitIdle(device);
    }
    gone("it took no more work,", result);
}

// Said once, in words the app looks for, with the program that it is about.
void Gpu::gone(const char* how, int result) {
    if (lost.exchange(true)) return;
    char path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, path, sizeof path - 1);
    const char* const name = strrchr(path, '\\');
    log("the graphics chip is lost to %s: %s %d", name ? name + 1 : path, how, result);
}

uint64_t Gpu::completed() {
    uint64_t value = 0;
    if (vk.GetSemaphoreCounterValue(device, timeline, &value) == VK_ERROR_DEVICE_LOST) gone("asked how far it is,", VK_ERROR_DEVICE_LOST);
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
    // Only the driver says that the chip is gone. One that is slow, as on a phone that swaps, may still be at
    // work on what would be freed were it taken for gone.
    VkResult result;
    while ((result = vk.WaitSemaphores(device, &info, 10'000'000'000ull)) != VK_SUCCESS) {
        GD_LOG_SOME("the graphics chip does not answer: %d", result);
        if (result == VK_ERROR_DEVICE_LOST) gone("while it was waited for,", result);
        // What was never submitted may never come.
        if (lost || submission >= recording) return false;
        if (result != VK_TIMEOUT) Sleep(10);
    }
    completed();
    return true;
}

void Gpu::later(std::function<void()> free, VkDeviceSize bytes) {
    Guard guard(garbageLock_);
    garbage_.push_back({recording, bytes, std::move(free)});
    waiting_ += bytes;
    fresh_ += bytes;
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
        for (auto& g : all) {
            g.free();
            waiting_ -= g.bytes;
        }
    }
}

void Gpu::collect() {
    uint64_t done = completed();
    std::vector<std::function<void()>> ready;
    VkDeviceSize bytes = 0;
    {
        Guard guard(garbageLock_);
        while (!garbage_.empty() && garbage_.front().submission <= done) {
            ready.push_back(std::move(garbage_.front().free));
            bytes += garbage_.front().bytes;
            garbage_.pop_front();
        }
    }
    for (auto& free : ready) free();
    waiting_ -= bytes;

    giveBack();

    // Large pieces are not kept, nor are more than a few of the others, and none once nothing was staged
    // for a while.
    reclaim(GetTickCount64() >= stagedAt_ + SPARES_IDLE_MS ? 0 : tight ? 1 : 2);
    // What was stuck counts again once it is gone.
    const VkDeviceSize pending = staged_ + waiting_;
    if (pending < stuck_) stuck_ = pending;
}

void Gpu::reclaim(size_t spares) {
    const uint64_t done = completed(), early = earlyCompleted();
    Guard guard(stagingLock_);
    size_t kept = 0;
    std::erase_if(staging_, [&](auto& b) {
        if (b->held || b->submission > (b->own ? early : done)) return false;
        // The one being filled counts too: all told one more than the spares stays idle.
        if (spares && b->size == STAGING_BLOCK && ++kept <= spares + 1) return false;
        for (auto& f : filling_)
            if (f == b.get()) f = nullptr;
        vk.DestroyBuffer(device, b->buffer, nullptr);
        release(b->memory);
        staged_ -= b->size;
        return true;
    });
    stagingLeft_ = staged_.load();
}

// ================ Room ================

VkDeviceSize Gpu::stagingCap() {
    static const VkDeviceSize cap = [] {
        MEMORYSTATUSEX memory = {sizeof memory};
        // A phone sold with 4 GB tells of less than that, one sold with 6 of more than 5.
        return GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys < 5ull << 30 ? VkDeviceSize(32) << 20 : VkDeviceSize(64) << 20;
    }();
    return cap;
}

// Half of the room is sent off at a time, so that the other half can be filled while the chip is at it.
// What cannot be freed yet is not sent for again and again: only what is new since the last time counts.
bool Gpu::due(VkDeviceSize more) const {
    if (lost) return false;
    const VkDeviceSize pending = beyondStuck(more), fresh = fresh_;
    return (pending > cap_ / 2 && fresh + more >= cap_ / 2) || (pending > cap_ && fresh);
}

bool Gpu::waitFor(VkSemaphore semaphore, uint64_t value) {
    VkSemaphoreWaitInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &semaphore;
    info.pValues = &value;
    const VkResult result = vk.WaitSemaphores(device, &info, ROOM_WAIT);
    if (result == VK_SUCCESS) return true;
    if (result == VK_ERROR_DEVICE_LOST) gone("while memory was waited for,", result);
    gaveUp_++;
    GD_LOG_SOME("the graphics chip did not free memory in time: %d", result);
    return false;
}

void Gpu::sentForRoom() {
    roomSent_.push_back(recording - 1);
    roomPending_ = true;
}

void Gpu::awaitRoom(VkDeviceSize more) {
    while (full(more) && !roomSent_.empty()) {
        if (!waitFor(timeline, roomSent_.front())) break;
        roomSent_.pop_front();
        collect();
    }
    const uint64_t done = completed();
    while (!roomSent_.empty() && roomSent_.front() <= done) roomSent_.pop_front();
    roomPending_ = !roomSent_.empty();
    // What is done with by now, and the spares as well, where one large thing is about to come.
    if (full(more)) {
        collect();
        reclaim(0);
    }
    // What is still there with nothing left to wait for cannot be freed by submitting: it is mapped, or a list
    // holds it. It stops counting, or every call from now on would submit and wait.
    if (full(more) && roomSent_.empty()) stuck_ = staged_ + waiting_;
}

void Gpu::reserve(VkDeviceSize more) {
    Guard guard(uploadLock_);
    auto full = [&] { return !lost && staged_ + reserved_ + more > cap_; };
    if (staged_ + more > cap_ / 2 && freshOwn_ + more >= cap_ / 2) sendEarly();
    const ULONGLONG until = GetTickCount64() + ROOM_WAIT / 1'000'000;
    while (full()) {
        reclaim(0);
        if (!full()) break;
        // The oldest of what has been sent and is let go of.
        VkSemaphore semaphore = VK_NULL_HANDLE;
        uint64_t value = ~0ull;
        {
            Guard inner(stagingLock_);
            for (auto& b : staging_) {
                const uint64_t at = b->submission;
                if (b->held || (b->own ? at > earlySubmitted_ : at >= recording)) continue;
                // Early sends first: those are what frees resources being made.
                const VkSemaphore of = b->own ? earlyTimeline : timeline;
                if (semaphore && (of == semaphore ? at >= value : of == timeline)) continue;
                semaphore = of;
                value = at;
            }
        }
        if (semaphore) {
            if (!waitFor(semaphore, value)) break;
        } else if (!sendEarly()) {
            // What is left is held by the context's work, or by others that make resources just now.
            if (!reserved_) break;
            if (GetTickCount64() >= until) {
                gaveUp_++;
                break;
            }
            Sleep(1);
        }
    }
    reserved_ += more;
}

// ================ Commands ================

VkCommandBuffer Gpu::begin(std::deque<CommandPool>& pools, uint64_t done, uint64_t mark) {
    CommandPool pool;
    if (!pools.empty() && pools.front().submission <= done) {
        pool = pools.front();
        pools.pop_front();
        vk.ResetCommandPool(device, pool.pool, 0);
        // Now and then what one large submission left in it goes back.
        if (!(++pool.uses % 256)) vk.TrimCommandPool(device, pool.pool, 0);
        // Loading makes more of them than are needed afterwards: one goes at a time.
        if (pools.size() > 1 && pools.front().submission <= done) {
            vk.DestroyCommandPool(device, pools.front().pool, nullptr);
            pools.pop_front();
        }
    } else {
        VkCommandPoolCreateInfo info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        VkCommandBufferAllocateInfo buffers = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, VK_NULL_HANDLE, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        bool made = vk.CreateCommandPool(device, &info, nullptr, &pool.pool) == VK_SUCCESS;
        if (made) {
            buffers.commandPool = pool.pool;
            made = vk.AllocateCommandBuffers(device, &buffers, &pool.buffer) == VK_SUCCESS;
            if (!made) vk.DestroyCommandPool(device, pool.pool, nullptr);
        }
        if (!made) {
            // Out of memory: once the chip has done all it was given, the oldest one is free again.
            if (pools.empty()) return VK_NULL_HANDLE;
            {
                Guard guard(queueLock);
                vk.DeviceWaitIdle(device);
            }
            pool = pools.front();
            pools.pop_front();
            vk.ResetCommandPool(device, pool.pool, 0);
        }
    }
    pool.submission = mark;
    pools.push_back(pool);
    VkCommandBufferBeginInfo info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.BeginCommandBuffer(pool.buffer, &info);
    return pool.buffer;
}

VkCommandBuffer Gpu::earlyCommands() {
    if (early_) return early_;
    early_ = begin(earlyPools_, earlyCompleted(), earlySent_ + 1);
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

VkCommandBuffer Gpu::takeEarly(uint64_t& number) {
    Guard guard(earlyLock_);
    VkCommandBuffer taken = early_;
    number = 0;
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
    early_ = VK_NULL_HANDLE;
    number = ++earlySent_;
    freshOwn_ = 0;
    return taken;
}

bool Gpu::sendEarly() {
    Guard order(sendLock_);
    uint64_t number = 0;
    VkCommandBuffer commands = takeEarly(number);
    if (!commands) return false;
    VkCommandBufferSubmitInfo buffer = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    buffer.commandBuffer = commands;
    VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, earlyTimeline, number, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &buffer;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    VkResult result;
    {
        Guard guard(queueLock);
        result = vk.QueueSubmit2(queue, 1, &submit, VK_NULL_HANDLE);
    }
    if (result != VK_SUCCESS) refused(result);
    earlySubmitted_ = number;
    return true;
}

void Gpu::submitted(uint64_t early) {
    if (early) earlySubmitted_ = early;
    fresh_ = 0;
    submittedAt_ = GetTickCount64();
}

uint64_t Gpu::earlyCompleted() {
    uint64_t value = 0;
    if (vk.GetSemaphoreCounterValue(device, earlyTimeline, &value) == VK_ERROR_DEVICE_LOST) gone("asked how far copying is,", VK_ERROR_DEVICE_LOST);
    return lost ? earlySent_.load() : value;
}

Staging Gpu::stage(VkDeviceSize size, VkDeviceSize alignment, bool own) {
    alignment = std::max<VkDeviceSize>(alignment, 16);
    Guard guard(stagingLock_);
    StagingBlock*& filling = filling_[own];
    fresh_ += size;
    stagedAt_ = GetTickCount64();
    if (own) freshOwn_ += size;
    if (filling && size <= STAGING_BLOCK / 2) {
        VkDeviceSize at = alignUp(filling->used, alignment);
        if (at + size <= filling->size) {
            filling->used = at + size;
            return {filling, at};
        }
    }
    StagingBlock* block = nullptr;
    if (size <= STAGING_BLOCK / 2) {
        const uint64_t done = completed(), early = earlyCompleted();
        for (auto& b : staging_)
            if (b.get() != filling_[0] && b.get() != filling_[1] && b->size == STAGING_BLOCK && !b->held && b->submission <= (b->own ? early : done))
                block = b.get();
    }
    if (!block) {
        auto fresh = std::make_unique<StagingBlock>();
        fresh->size = size <= STAGING_BLOCK / 2 ? STAGING_BLOCK : size;
        if (!createBuffer(fresh->size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Use::Upload, fresh->buffer, fresh->memory)) return {};
        block = fresh.get();
        staging_.push_back(std::move(fresh));
        const VkDeviceSize all = staged_ += block->size;
        // Both only grow under this lock, but for the program's when it is asked for anew.
        if (all > stagingMost_) stagingMost_ = all;
        uint64_t most = stagingPeak;
        while (most < all && !stagingPeak.compare_exchange_weak(most, all)) {}
    }
    block->own = own;
    block->counter = own ? &earlySent_ : &recording;
    block->ahead = own;
    block->submission = 0;
    block->used = size;
    if (block->size == STAGING_BLOCK) filling = block;
    return {block, 0};
}

// ================ What shaders are given ================

VkDescriptorSetLayout Gpu::setLayout(VkShaderStageFlags stages, const std::vector<VkDescriptorType>& types) {
    Guard guard(setLayoutsLock_);
    auto& known = setLayouts_[{stages, types}];
    if (known) return known;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (auto type : types) bindings.push_back({uint32_t(bindings.size()), type, 1, stages, nullptr});
    VkDescriptorSetLayoutCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    if (vk.CreateDescriptorSetLayout(device, &info, nullptr, &known) != VK_SUCCESS) known = VK_NULL_HANDLE;
    return known;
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

// For the test: the most staging there has been since it was last asked [anew], and what it is kept below.
extern "C" void WINAPI GameDeckStaging(uint64_t* most, uint64_t* cap, BOOL anew) {
    *most = gd::Gpu::stagingPeak.load();
    *cap = gd::Gpu::stagingCap();
    if (anew) gd::Gpu::stagingPeak = 0;
}
