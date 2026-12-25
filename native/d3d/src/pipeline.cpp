#include "pipeline.h"

#include "log.h"
#include "meter.h"

#include <algorithm>
#include <type_traits>

namespace gd {

// ================ Threads ================

Workers::Workers() {
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    DWORD count = std::clamp<DWORD>(system.dwNumberOfProcessors / 3, 1, 3);
    for (DWORD i = 0; i < count; i++) {
        HANDLE t = CreateThread(nullptr, 1 << 20, thread, this, 0, nullptr);
        if (!t) continue;
        SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
        threads_.push_back(t);
    }
}

Workers::~Workers() {
    {
        Guard guard(lock_);
        ending_ = true;
    }
    WakeAllConditionVariable(&more_);
    for (HANDLE t : threads_) {
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
}

void Workers::add(std::function<void()> work, bool urgent) {
    if (threads_.empty()) return work();
    {
        Guard guard(lock_);
        if (urgent) work_.push_front(std::move(work));
        else work_.push_back(std::move(work));
    }
    WakeConditionVariable(&more_);
}

DWORD WINAPI Workers::thread(void* self) {
    static_cast<Workers*>(self)->loop();
    return 0;
}

void Workers::loop() {
    lock_.lock();
    while (true) {
        while (work_.empty() && !ending_) SleepConditionVariableSRW(&more_, lock_.native(), INFINITE, 0);
        if (ending_) break;
        auto work = std::move(work_.front());
        work_.pop_front();
        lock_.unlock();
        work();
        work = nullptr;
        lock_.lock();
    }
    lock_.unlock();
}

// ================ Pieces of a pipeline ================

namespace {

constexpr VkShaderStageFlagBits STAGE_BITS[] = {
    VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_GEOMETRY_BIT,
    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_COMPUTE_BIT,
};

// What changes from one draw to the next without a pipeline of its own.
constexpr VkDynamicState DYNAMIC[] = {
    VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE,
    VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
    VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
    VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
    VK_DYNAMIC_STATE_STENCIL_OP, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
    VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
};

// What can be told apart in a target of this format.
Colours coloursOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_UNDEFINED:
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM:
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SNORM: case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_B5G6R5_UNORM_PACK16: case VK_FORMAT_A1R5G5B5_UNORM_PACK16:
    case VK_FORMAT_B5G5R5A1_UNORM_PACK16: case VK_FORMAT_R5G5B5A1_UNORM_PACK16: case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16: case VK_FORMAT_A4R4G4B4_UNORM_PACK16: return Colours::Picture;
    case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_SRGB: case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_R16G16B16A16_SFLOAT: return Colours::Light;
    default: return Colours::Exact;
    }
}

}  // namespace

// The structures of a pipeline, filled in from a key. They point at one another and stay where they are.
struct Pipelines::Parts {
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    std::vector<VkVertexInputAttributeDescription> attributes;
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputBindingDivisorDescriptionEXT> divisors;
    VkPipelineVertexInputDivisorStateCreateInfoEXT divisor = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT};
    VkPipelineVertexInputStateCreateInfo vertices = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    VkPipelineTessellationStateCreateInfo tessellation = {VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
    VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationDepthClipStateCreateInfoEXT clip = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT};
    VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    VkSampleMask mask = ~0u;
    VkPipelineMultisampleStateCreateInfo samples = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState targets[8] = {};
    VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkGraphicsPipelineLibraryCreateInfoEXT library = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT};
    VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    Gpu& gpu;
    bool failed = false;

    explicit Parts(Gpu& gpu) : gpu(gpu) {
        dynamic.dynamicStateCount = std::size(DYNAMIC);
        dynamic.pDynamicStates = DYNAMIC;
        info.pDynamicState = &dynamic;
        info.pNext = &rendering;
    }
    Parts(const Parts&) = delete;
    // The driver has read them by the time the pipeline is made.
    ~Parts() {
        for (auto& s : stages) gpu.vk.DestroyShaderModule(gpu.device, s.module, nullptr);
    }

    void stage(Stage which, const std::vector<uint32_t>& words) {
        VkShaderModuleCreateInfo code = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        code.codeSize = words.size() * 4;
        code.pCode = words.data();
        VkPipelineShaderStageCreateInfo s = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        s.stage = STAGE_BITS[int(which)];
        s.pName = "main";
        failed |= gpu.vk.CreateShaderModule(gpu.device, &code, nullptr, &s.module) != VK_SUCCESS;
        stages.push_back(s);
        info.stageCount = uint32_t(stages.size());
        info.pStages = stages.data();
    }

    // Every shader of a pipeline, cut down to what the others and the targets can use.
    void setStages(const GraphicsKey& key) {
        ShaderCode* pixel = key.stages[int(Stage::Pixel)];
        Wanted wanted;
        for (int i = 0; i < 8; i++) {
            bool written = !key.blend || key.blend->targets[i].colorWriteMask;
            wanted.colours[i] = written ? coloursOf(key.colors[i]) : Colours::Picture;
        }
        uint32_t reads = 0;
        std::vector<uint32_t> last;
        if (pixel) last = fitted(pixel->words(&reads), wanted);
        // The one before it is the last of these.
        ShaderCode* before = nullptr;
        for (Stage s : {Stage::Vertex, Stage::Domain, Stage::Geometry})
            if (ShaderCode* code = key.stages[int(s)]) before = code;
        for (Stage s : {Stage::Vertex, Stage::Hull, Stage::Domain, Stage::Geometry}) {
            ShaderCode* code = key.stages[int(s)];
            if (!code) continue;
            wanted.outputs = code == before ? reads : ~0u;
            stage(s, fitted(code->words(), wanted));
        }
        if (pixel) stage(Stage::Pixel, last);
    }

    void setVertices(const GraphicsKey& key, bool divisorSupported) {
        ShaderCode* vertex = key.stages[int(Stage::Vertex)];
        uint32_t wanted = 0;
        std::array<const SignatureElement*, 32> elements = {};
        for (auto& e : vertex->info.inputs) {
            if (e.reg >= 32 || e.systemValue == 6 || e.systemValue == 8) continue;
            wanted |= 1u << e.reg;
            elements[e.reg] = &e;
        }
        uint32_t slots = 0;
        if (key.layout) {
            for (auto& e : key.layout->elements) {
                if (e.reg >= 32 || !(wanted >> e.reg & 1)) continue;
                wanted &= ~(1u << e.reg);
                attributes.push_back({e.reg, e.slot, e.format, e.offset});
                if (slots >> e.slot & 1) continue;
                slots |= 1u << e.slot;
                bindings.push_back({e.slot, 0, e.instanced ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
                if (e.instanced && e.divisor != 1 && divisorSupported) divisors.push_back({e.slot, e.divisor});
            }
        }
        // What the shader reads and nobody gives comes from a buffer of zeros.
        uint32_t spare = 31;
        while (slots >> spare & 1) spare--;
        for (uint32_t r = 0; r < 32; r++) {
            if (!(wanted >> r & 1)) continue;
            uint32_t type = elements[r]->componentType;
            attributes.push_back({r, spare, type == 1 ? VK_FORMAT_R32G32B32A32_UINT : type == 2 ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_SFLOAT, 0});
        }
        if (wanted) bindings.push_back({spare, 0, VK_VERTEX_INPUT_RATE_INSTANCE});
        vertices.vertexBindingDescriptionCount = uint32_t(bindings.size());
        vertices.pVertexBindingDescriptions = bindings.data();
        vertices.vertexAttributeDescriptionCount = uint32_t(attributes.size());
        vertices.pVertexAttributeDescriptions = attributes.data();
        if (!divisors.empty()) {
            divisor.vertexBindingDivisorCount = uint32_t(divisors.size());
            divisor.pVertexBindingDivisors = divisors.data();
            vertices.pNext = &divisor;
        }
        static const VkPrimitiveTopology topologies[] = {VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
                                                         VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST};
        assembly.topology = topologies[key.topology];
        info.pVertexInputState = &vertices;
        info.pInputAssemblyState = &assembly;
    }

    void setRaster(uint8_t bits, uint8_t patchSize, const Caps& caps) {
        raster.polygonMode = (bits & GraphicsKey::Wireframe) && caps.features.fillModeNonSolid ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
        raster.lineWidth = 1;
        raster.depthClampEnable = (bits & GraphicsKey::NoDepthClip) && caps.features.depthClamp;
        if (caps.depthClip) {
            clip.depthClipEnable = !(bits & GraphicsKey::NoDepthClip);
            raster.pNext = &clip;
        }
        info.pRasterizationState = &raster;
        info.pViewportState = &viewport;
        if (patchSize) {
            tessellation.patchControlPoints = patchSize;
            info.pTessellationState = &tessellation;
        }
    }

    void setDepth() { info.pDepthStencilState = &depth; }

    void setOutput(const GraphicsKey& key) {
        mask = key.sampleMask;
        samples.rasterizationSamples = VkSampleCountFlagBits(key.samples);
        samples.pSampleMask = &mask;
        samples.alphaToCoverageEnable = key.blend && key.blend->desc.AlphaToCoverageEnable;
        ShaderCode* pixel = key.stages[int(Stage::Pixel)];
        samples.sampleShadingEnable = pixel && pixel->info.perSample && key.samples > 1;
        samples.minSampleShading = 1;
        info.pMultisampleState = &samples;
        uint32_t count = 0;
        for (uint32_t i = 0; i < 8; i++) {
            if (key.colors[i] == VK_FORMAT_UNDEFINED) continue;
            count = i + 1;
            if (key.blend) targets[i] = key.blend->targets[i];
            else targets[i].colorWriteMask = 15;
            // What a shader leaves out stays as it was.
            if (!pixel || !(pixel->info.outputMask >> i & 1)) targets[i].colorWriteMask = 0;
        }
        blend.attachmentCount = count;
        blend.pAttachments = targets;
        info.pColorBlendState = &blend;
        rendering.colorAttachmentCount = count;
        rendering.pColorAttachmentFormats = key.colors;
        rendering.depthAttachmentFormat = key.depth;
        bool stencil = key.depth == VK_FORMAT_D24_UNORM_S8_UINT || key.depth == VK_FORMAT_D32_SFLOAT_S8_UINT;
        rendering.stencilAttachmentFormat = stencil ? key.depth : VK_FORMAT_UNDEFINED;
    }

    void asLibrary(VkGraphicsPipelineLibraryFlagsEXT part) {
        library.flags = part;
        library.pNext = &rendering;
        info.pNext = &library;
        info.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR | VK_PIPELINE_CREATE_RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT;
    }

    VkPipeline create() {
        VkPipeline out = VK_NULL_HANDLE;
        if (failed) return out;
        VkResult result = gpu.vk.CreateGraphicsPipelines(gpu.device, gpu.pipelineCache, 1, &info, nullptr, &out);
        if (result != VK_SUCCESS) {
            GD_LOG_SOME("the driver refused a pipeline: %d", result);
            return VK_NULL_HANDLE;
        }
        gpu.newPipelines++;
        meter::count(meter::Pipelines);
        return out;
    }
};

// ================ Pipelines ================

Pipelines::Pipelines(Gpu& gpu) : gpu_(gpu) {
    VkDescriptorSetLayoutCreateInfo set = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    gpu_.vk.CreateDescriptorSetLayout(gpu_.device, &set, nullptr, &empty_);
    if (gpu_.caps.pipelineLibrary) {
        Parts parts(gpu_);
        parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT);
        parts.setDepth();
        ShaderCode* none[5] = {};
        parts.info.layout = layout(none, true);
        noPixels_ = parts.create();
    }
}

Pipelines::~Pipelines() {
    workers_.reset();
    auto& vk = gpu_.vk;
    for (auto& [key, p] : graphics_) {
        VkPipeline handle = p->handle;
        if (handle) vk.DestroyPipeline(gpu_.device, handle, nullptr);
        if (p->linked && p->linked != handle) vk.DestroyPipeline(gpu_.device, p->linked, nullptr);
    }
    for (auto& [key, p] : inputs_) vk.DestroyPipeline(gpu_.device, p, nullptr);
    for (auto& [key, p] : outputs_) vk.DestroyPipeline(gpu_.device, p, nullptr);
    if (noPixels_) vk.DestroyPipeline(gpu_.device, noPixels_, nullptr);
    for (auto& [key, l] : layouts_) vk.DestroyPipelineLayout(gpu_.device, l, nullptr);
    vk.DestroyDescriptorSetLayout(gpu_.device, empty_, nullptr);
}

VkPipelineLayout Pipelines::layout(ShaderCode* const stages[5], bool independent) {
    std::array<uint64_t, 6> key = {};
    VkDescriptorSetLayout sets[5] = {};
    uint32_t count = 0;
    for (uint32_t i = 0; i < 5; i++) {
        sets[i] = stages[i] ? stages[i]->layout : independent ? VK_NULL_HANDLE : empty_;
        if (stages[i]) count = i + 1;
        key[i] = uint64_t(stages[i] ? stages[i]->layout : VK_NULL_HANDLE);
    }
    key[5] = independent;
    Guard guard(layoutLock_);
    auto& known = layouts_[key];
    if (known) return known;
    VkPipelineLayoutCreateInfo info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (independent) info.flags = VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT;
    info.setLayoutCount = count;
    info.pSetLayouts = sets;
    // The same for all, so that they go together.
    VkPushConstantRange push = {VK_SHADER_STAGE_ALL_GRAPHICS, 0, 5 * PUSH_BYTES_PER_STAGE};
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &push;
    gpu_.vk.CreatePipelineLayout(gpu_.device, &info, nullptr, &known);
    return known;
}

bool Pipelines::linkable(const GraphicsKey& key) const {
    if (!gpu_.caps.pipelineLibrary) return false;
    if (key.stages[int(Stage::Geometry)] || key.stages[int(Stage::Hull)] || key.stages[int(Stage::Domain)]) return false;
    ShaderCode* pixel = key.stages[int(Stage::Pixel)];
    // How often such a shader runs depends on what it is drawn into.
    return !pixel || !pixel->info.perSample;
}

Pipeline* Pipelines::graphics(const GraphicsKey& key) {
    auto& p = graphics_[key];
    if (p) return p->layout ? p.get() : nullptr;
    p = std::make_unique<Pipeline>();
    bool quick = linkable(key);
    VkPipelineLayout l = layout(key.stages, quick);
    VkPipeline handle = quick ? link(key, l) : VK_NULL_HANDLE;
    if (handle) {
        p->linked = handle;
        p->handle = handle;
        // The driver makes better code of both shaders together, and takes its time over it.
        workers_->add([this, key, l, p = p.get()] {
            if (VkPipeline better = whole(key, l)) p->handle = better;
        }, false);
    } else {
        handle = whole(key, l);
        p->handle = handle;
    }
    if (!handle) return nullptr;
    p->layout = l;
    return p.get();
}

VkPipeline Pipelines::whole(const GraphicsKey& key, VkPipelineLayout l) {
    Parts parts(gpu_);
    parts.setStages(key);
    parts.setVertices(key, gpu_.caps.attributeDivisor);
    parts.setRaster(key.raster, key.topology == 3 ? key.patchSize : 0, gpu_.caps);
    parts.setDepth();
    parts.setOutput(key);
    parts.info.layout = l;
    return parts.create();
}

VkPipeline Pipelines::link(const GraphicsKey& key, VkPipelineLayout l) {
    ShaderCode* pixel = key.stages[int(Stage::Pixel)];
    VkPipeline libraries[] = {
        vertexInput(key), library(*key.stages[int(Stage::Vertex)], key.raster), pixel ? library(*pixel, 0) : noPixels_, output(key),
    };
    for (auto p : libraries)
        if (!p) return VK_NULL_HANDLE;
    VkPipelineLibraryCreateInfoKHR list = {VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR};
    list.libraryCount = std::size(libraries);
    list.pLibraries = libraries;
    VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &list};
    info.layout = l;
    VkPipeline out = VK_NULL_HANDLE;
    VkResult result = gpu_.vk.CreateGraphicsPipelines(gpu_.device, gpu_.pipelineCache, 1, &info, nullptr, &out);
    if (result != VK_SUCCESS) GD_LOG_SOME("a pipeline could not be put together: %d", result);
    return out;
}

VkPipeline Pipelines::vertexInput(const GraphicsKey& key) {
    Parts parts(gpu_);
    parts.setVertices(key, gpu_.caps.attributeDivisor);
    std::vector<uint32_t> known = {key.topology};
    for (auto& a : parts.attributes) known.insert(known.end(), {a.location, a.binding, uint32_t(a.format), a.offset});
    for (auto& b : parts.bindings) known.insert(known.end(), {b.binding, uint32_t(b.inputRate)});
    for (auto& d : parts.divisors) known.insert(known.end(), {d.binding, d.divisor});
    auto& p = inputs_[known];
    if (!p) {
        parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT);
        p = parts.create();
    }
    return p;
}

VkPipeline Pipelines::output(const GraphicsKey& key) {
    Parts parts(gpu_);
    parts.setOutput(key);
    std::vector<uint32_t> known = {key.sampleMask, key.samples, parts.samples.alphaToCoverageEnable, uint32_t(key.depth), parts.blend.attachmentCount};
    for (uint32_t i = 0; i < parts.blend.attachmentCount; i++) {
        known.push_back(uint32_t(key.colors[i]));
        auto words = reinterpret_cast<const uint32_t*>(&parts.targets[i]);
        known.insert(known.end(), words, words + sizeof parts.targets[i] / 4);
    }
    auto& p = outputs_[known];
    if (!p) {
        parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT);
        p = parts.create();
    }
    return p;
}

void Pipelines::makeLibrary(ShaderCode& code, uint8_t raster) {
    Parts parts(gpu_);
    ShaderCode* stages[5] = {};
    stages[int(code.info.stage)] = &code;
    parts.stage(code.info.stage, code.words());
    if (code.info.stage == Stage::Vertex) {
        parts.setRaster(raster, 0, gpu_.caps);
        parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT);
    } else {
        parts.setDepth();
        parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT);
    }
    parts.info.layout = layout(stages, true);
    VkPipeline made = parts.create();
    Guard guard(code.libraryLock);
    code.libraries[raster] = made;
    code.libraryState[raster] = ShaderCode::Done;
    WakeAllConditionVariable(&code.libraryReady);
}

VkPipeline Pipelines::library(ShaderCode& code, uint8_t raster) {
    code.libraryLock.lock();
    if (code.libraryState[raster] == ShaderCode::None) {
        code.libraryState[raster] = ShaderCode::Queued;
        code.libraryLock.unlock();
        makeLibrary(code, raster);
        code.libraryLock.lock();
    }
    while (code.libraryState[raster] != ShaderCode::Done) SleepConditionVariableSRW(&code.libraryReady, code.libraryLock.native(), INFINITE, 0);
    VkPipeline p = code.libraries[raster];
    code.libraryLock.unlock();
    return p;
}

VkPipeline Pipelines::makeCompute(ShaderCode& code) {
    VkPipelineLayoutCreateInfo set = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    set.setLayoutCount = 1;
    set.pSetLayouts = &code.layout;
    VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, PUSH_BYTES_PER_STAGE};
    set.pushConstantRangeCount = 1;
    set.pPushConstantRanges = &push;
    VkPipelineLayout l = VK_NULL_HANDLE;
    gpu_.vk.CreatePipelineLayout(gpu_.device, &set, nullptr, &l);
    VkComputePipelineCreateInfo info = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    Parts parts(gpu_);
    parts.stage(Stage::Compute, code.words());
    info.stage = parts.stages[0];
    info.layout = l;
    VkPipeline out = VK_NULL_HANDLE;
    VkResult result = parts.failed ? VK_ERROR_OUT_OF_HOST_MEMORY : gpu_.vk.CreateComputePipelines(gpu_.device, gpu_.pipelineCache, 1, &info, nullptr, &out);
    if (result != VK_SUCCESS) GD_LOG_SOME("the driver refused a compute pipeline: %d", result);
    gpu_.newPipelines++;
    meter::count(meter::Pipelines);
    Guard guard(code.libraryLock);
    code.computeLayout = l;
    code.libraries[0] = out;
    code.libraryState[0] = ShaderCode::Done;
    WakeAllConditionVariable(&code.libraryReady);
    return out;
}

VkPipeline Pipelines::compute(ShaderCode& code) {
    code.libraryLock.lock();
    if (code.libraryState[0] == ShaderCode::None) {
        code.libraryState[0] = ShaderCode::Queued;
        code.libraryLock.unlock();
        return makeCompute(code);
    }
    while (code.libraryState[0] != ShaderCode::Done) SleepConditionVariableSRW(&code.libraryReady, code.libraryLock.native(), INFINITE, 0);
    VkPipeline p = code.libraries[0];
    code.libraryLock.unlock();
    return p;
}

void Pipelines::prepare(ShaderCode& code) {
    bool compute = code.info.stage == Stage::Compute;
    bool half = gpu_.caps.pipelineLibrary && ((code.info.stage == Stage::Vertex && !code.info.streamOutput) || (code.info.stage == Stage::Pixel && !code.info.perSample));
    if (!compute && !half) return;
    {
        Guard guard(code.libraryLock);
        if (code.libraryState[0] != ShaderCode::None) return;
        code.libraryState[0] = ShaderCode::Queued;
    }
    // Before better versions of what can already be drawn.
    workers_->add([this, compute, &code] {
        if (compute) makeCompute(code);
        else makeLibrary(code, 0);
    }, true);
}

}  // namespace gd
