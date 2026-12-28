#include "pipeline.h"

#include "device.h"
#include "log.h"
#include "meter.h"

#include <algorithm>
#include <type_traits>

namespace gd {

// ================ Threads ================

Workers::Workers(std::function<void()> quiet) : quiet_(std::move(quiet)) {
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

Workers::~Workers() { end(); }

void Workers::end() {
    {
        Guard guard(lock_);
        ending_ = true;
    }
    WakeAllConditionVariable(&more_);
    for (HANDLE t : threads_) {
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    threads_.clear();
}

void Workers::add(std::function<void()> work, Haste haste) {
    {
        Guard guard(lock_);
        if (ending_) return;
        work_[int(haste)].push_back(std::move(work));
    }
    WakeConditionVariable(&more_);
}

DWORD WINAPI Workers::thread(void* self) {
    static_cast<Workers*>(self)->loop();
    return 0;
}

void Workers::loop() {
    bool idle = false;
    lock_.lock();
    while (!ending_) {
        int from = 0;
        while (from < 3 && work_[from].empty()) from++;
        std::function<void()> work;
        if (from < 3) {
            work = std::move(work_[from].front());
            work_[from].pop_front();
            worked_ = true;
        } else if (SleepConditionVariableSRW(&more_, lock_.native(), worked_ ? QUIET_AFTER : INFINITE, 0) || !worked_) {
            continue;
        } else {
            worked_ = false;
            work = quiet_;
            from = int(Haste::Idle);
        }
        lock_.unlock();
        if (bool now = from == int(Haste::Idle); now != idle) {
            idle = now;
            SetThreadPriority(GetCurrentThread(), idle ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_BELOW_NORMAL);
        }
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

// A pipeline as it is written down for the next run. The transparency and what vertices are made of follow.
struct PipelineEntry {
    ShaderKey stages[5];
    uint32_t sampleMask;
    VkFormat colors[8];
    VkFormat depth;
    uint8_t samples, topology, patchSize, raster;
    uint32_t blend;       // whether there is one
    uint32_t elements;    // how many, or none at all
    uint32_t textures;
};
static_assert(std::has_unique_object_representations_v<PipelineEntry>);

}  // namespace

bool holdsColours(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM:
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SNORM: case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_R8_SRGB:
    case VK_FORMAT_R8G8_SRGB: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_B5G6R5_UNORM_PACK16: case VK_FORMAT_A1R5G5B5_UNORM_PACK16:
    case VK_FORMAT_B5G5R5A1_UNORM_PACK16: case VK_FORMAT_R5G5B5A1_UNORM_PACK16: case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16: case VK_FORMAT_A4R4G4B4_UNORM_PACK16:
    // Light, never below nothing: nobody keeps places in these.
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: case VK_FORMAT_BC6H_UFLOAT_BLOCK: case VK_FORMAT_BC6H_SFLOAT_BLOCK:
        return true;
    default:
        return (format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && format <= VK_FORMAT_BC5_SNORM_BLOCK) ||
               (format >= VK_FORMAT_BC7_UNORM_BLOCK && format <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK &&
                format != VK_FORMAT_EAC_R11_UNORM_BLOCK && format != VK_FORMAT_EAC_R11_SNORM_BLOCK &&
                format != VK_FORMAT_EAC_R11G11_UNORM_BLOCK && format != VK_FORMAT_EAC_R11G11_SNORM_BLOCK);
    }
}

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
    VkPipelineCreationFeedback told = {};
    VkPipelineCreationFeedbackCreateInfo tell = {VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};

    explicit Parts(Gpu& gpu) : gpu(gpu) {
        dynamic.dynamicStateCount = std::size(DYNAMIC);
        dynamic.pDynamicStates = DYNAMIC;
        info.pDynamicState = &dynamic;
        info.pNext = &rendering;
        tell.pPipelineCreationFeedback = &told;
        rendering.pNext = &tell;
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
        wanted.textures = key.textures;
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
        info.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    }

    VkPipeline create() {
        VkPipeline out = VK_NULL_HANDLE;
        if (failed) return out;
        VkResult result = gpu.vk.CreateGraphicsPipelines(gpu.device, gpu.pipelineCache, 1, &info, nullptr, &out);
        if (result != VK_SUCCESS) {
            GD_LOG_SOME("the driver refused a pipeline: %d", result);
            return VK_NULL_HANDLE;
        }
        if (!fromCache()) gpu.newPipelines++;
        meter::count(meter::Pipelines);
        return out;
    }
    // Whether the driver had it ready.
    bool fromCache() const {
        constexpr auto hit = VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT | VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT;
        return (told.flags & hit) == hit;
    }
};

// ================ Pipelines ================

Pipelines::Pipelines(Gpu& gpu, Device& device) : gpu_(gpu), device_(device) {
    for (auto& entry : diary->all(Diary::WholePipeline)) {
        PipelineEntry e;
        if (entry.size() < sizeof e) continue;
        memcpy(&e, entry.data(), sizeof e);
        uint32_t missing = 0;
        for (auto& stage : e.stages)
            if (stage) {
                missing++;
                expecting_[stage].push_back(uint32_t(expected_.size()));
            }
        expected_.push_back({std::move(entry), missing});
    }
    workers_ = std::make_unique<Workers>([this] { keep(); });
    VkDescriptorSetLayoutCreateInfo set = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    gpu_.vk.CreateDescriptorSetLayout(gpu_.device, &set, nullptr, &empty_);
    if (gpu_.caps.pipelineLibrary) {
        Parts parts(gpu_);
        parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT);
        parts.setDepth();
        ShaderCode* none[5] = {};
        parts.info.layout = layout(none, true)->handle;
        noPixels_ = parts.create();
    }
}

Pipelines::~Pipelines() {
    workers_.reset();
    keep();
    auto& vk = gpu_.vk;
    for (auto& [key, p] : graphics_)
        if (VkPipeline handle = p->handle) vk.DestroyPipeline(gpu_.device, handle, nullptr);
    for (auto& [key, p] : before_) vk.DestroyPipeline(gpu_.device, p, nullptr);
    for (auto& [key, p] : inputs_) vk.DestroyPipeline(gpu_.device, p, nullptr);
    for (auto& [key, p] : outputs_) vk.DestroyPipeline(gpu_.device, p, nullptr);
    if (noPixels_) vk.DestroyPipeline(gpu_.device, noPixels_, nullptr);
    for (auto& [key, l] : layouts_) vk.DestroyPipelineLayout(gpu_.device, l.handle, nullptr);
    vk.DestroyDescriptorSetLayout(gpu_.device, empty_, nullptr);
}

const PipelineLayout* Pipelines::layout(ShaderCode* const stages[5], bool independent) {
    std::array<uint64_t, 6> key = {};
    VkDescriptorSetLayout sets[5] = {};
    uint32_t count = 0;
    for (uint32_t i = 0; i < 5; i++) {
        // Left open is only what the other half has. What neither has may not be open in both.
        const bool others = independent && (stages[int(Stage::Pixel)] || i == uint32_t(Stage::Pixel));
        sets[i] = stages[i] ? stages[i]->layout : others ? VK_NULL_HANDLE : empty_;
        if (stages[i]) count = i + 1;
        key[i] = uint64_t(stages[i] ? stages[i]->layout : VK_NULL_HANDLE);
    }
    key[5] = independent;
    Guard guard(layoutLock_);
    PipelineLayout& known = layouts_[key];
    if (known.handle) return &known;
    known.independent = independent;
    for (uint32_t i = 0; i < 5; i++) known.sets[i] = stages[i] ? sets[i] : VK_NULL_HANDLE;
    VkPipelineLayoutCreateInfo info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (independent) info.flags = VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT;
    info.setLayoutCount = count;
    info.pSetLayouts = sets;
    // The same for all, so that they go together.
    VkPushConstantRange push = {VK_SHADER_STAGE_ALL_GRAPHICS, 0, SCALES_AT + sizeof(Scales)};
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &push;
    gpu_.vk.CreatePipelineLayout(gpu_.device, &info, nullptr, &known.handle);
    return &known;
}

bool Pipelines::linkable(const GraphicsKey& key) const {
    if (!gpu_.caps.pipelineLibrary) return false;
    ShaderCode* pixel = key.stages[int(Stage::Pixel)];
    // How often such a shader runs depends on what it is drawn into.
    return !pixel || !pixel->info.perSample;
}

Pipeline* Pipelines::graphics(const GraphicsKey& key) {
    Pipeline* p;
    {
        Guard guard(tableLock_);
        auto& found = graphics_[key];
        if (!found) found = std::make_unique<Pipeline>();
        p = found.get();
    }
    if (!p->asked) {
        p->asked = true;
        asked_++;
        if (p->handle) ready_++;
        write(key);
    }
    return p->handle ? p : p->refused ? nullptr : hurry(key, *p);
}

Pipeline* Pipelines::whenReady(const GraphicsKey& key) {
    Pipeline* p;
    {
        Guard guard(tableLock_);
        auto& found = graphics_[key];
        if (!found) found = std::make_unique<Pipeline>();
        p = found.get();
    }
    if (p->handle) return p;
    if (!p->layout) p->layout = layout(key.stages, linkable(key));
    queueWhole(key, *p, Haste::Soon);
    return nullptr;
}

// There is something to draw with this and no pipeline yet.
Pipeline* Pipelines::hurry(const GraphicsKey& key, Pipeline& p) {
    const meter::Span span(meter::Made);
    bool quick = linkable(key);
    if (!p.layout) p.layout = layout(key.stages, quick);
    if (quick) {
        if (VkPipeline linked = link(key, p.layout->handle)) {
            VkPipeline none = VK_NULL_HANDLE;
            // The driver makes better code of both shaders together, and takes its time over it.
            if (p.handle.compare_exchange_strong(none, linked)) queueWhole(key, p, Haste::Soon);
            else gpu_.vk.DestroyPipeline(gpu_.device, linked, nullptr);
            return &p;
        }
    }
    bool mine;
    {
        Guard guard(tableLock_);
        while (p.whole == Progress::Working) SleepConditionVariableSRW(&wholeReady_, tableLock_.native(), INFINITE, 0);
        mine = p.whole != Progress::Done;
        if (mine) p.whole = Progress::Working;
    }
    if (mine) makeWhole(key, p);
    p.refused = !p.handle;
    return p.refused ? nullptr : &p;
}

void Pipelines::queueWhole(const GraphicsKey& key, Pipeline& p, Haste haste) {
    {
        Guard guard(tableLock_);
        // One that waits for a quiet moment may be in a hurry now; whoever comes to it first makes it.
        if (p.whole == Progress::Working || p.whole == Progress::Done) return;
        p.whole = Progress::Queued;
    }
    workers_->add([this, key, &p, haste] {
        {
            Guard guard(tableLock_);
            if (p.whole != Progress::Queued) return;
            p.whole = Progress::Working;
        }
        makeWhole(key, p, haste == Haste::Idle);
    }, haste);
}

void Pipelines::makeWhole(const GraphicsKey& key, Pipeline& p, bool known) {
    bool fromCache = false;
    VkPipeline better = whole(key, p.layout->handle, fromCache);
    if (known && !fromCache) forgotten();
    VkPipeline linked = better ? p.handle.exchange(better) : VK_NULL_HANDLE;
    if (linked) gpu_.later([gpu = &gpu_, linked] { gpu->vk.DestroyPipeline(gpu->device, linked, nullptr); });
    {
        Guard guard(tableLock_);
        p.whole = Progress::Done;
    }
    WakeAllConditionVariable(&wholeReady_);
}

// ================ From one run to the next ================

void Pipelines::keep() {
    gpu_.savePipelines();
    diary->save();
    uint32_t asked = asked_;
    if (told_.exchange(asked) != asked) log("%u pipelines were asked for, %u of them were ready", asked, ready_.load());
}

void Pipelines::write(const GraphicsKey& key) {
    PipelineEntry e = {};
    for (int i = 0; i < 5; i++) {
        if (!key.stages[i]) continue;
        // What the game writes down of vertices is not known by the shader alone.
        if (!key.stages[i]->key) return;
        e.stages[i] = key.stages[i]->key;
    }
    e.sampleMask = key.sampleMask;
    memcpy(e.colors, key.colors, sizeof e.colors);
    e.depth = key.depth;
    e.samples = key.samples;
    e.topology = key.topology;
    e.patchSize = key.patchSize;
    e.raster = key.raster;
    e.blend = key.blend != nullptr;
    e.textures = key.textures;
    e.elements = key.layout ? uint32_t(key.layout->elements.size()) : ~0u;
    std::string entry(reinterpret_cast<const char*>(&e), sizeof e);
    if (key.blend) entry.append(reinterpret_cast<const char*>(&key.blend->desc), sizeof key.blend->desc);
    if (key.layout) entry += wordsOf(key.layout->elements);
    diary->note(Diary::WholePipeline, entry);
}

// Finds the shaders and states of an entry. All of its shaders have been met.
bool Pipelines::readKey(const std::string& entry, GraphicsKey& key) {
    PipelineEntry e;
    memcpy(&e, entry.data(), sizeof e);
    memset(&key, 0, sizeof key);
    for (int i = 0; i < 5; i++)
        if (e.stages[i]) key.stages[i] = met_[e.stages[i]];
    if (!key.stages[int(Stage::Vertex)]) return false;
    for (int i = 0; i < 5; i++)
        if (key.stages[i] && int(key.stages[i]->info.stage) != i) return false;
    key.sampleMask = e.sampleMask;
    memcpy(key.colors, e.colors, sizeof e.colors);
    key.depth = e.depth;
    key.samples = e.samples;
    key.topology = e.topology & 3;
    key.patchSize = e.patchSize;
    key.raster = e.raster & 3;
    key.textures = e.textures;
    size_t at = sizeof e;
    if (e.blend) {
        D3D11_BLEND_DESC1 desc;
        if (entry.size() < at + sizeof desc) return false;
        memcpy(&desc, &entry[at], sizeof desc);
        at += sizeof desc;
        key.blend = device_.blendState(desc);
    }
    if (e.elements != ~0u) {
        std::vector<VertexElement> elements;
        if (!elementsFrom(std::string_view(entry).substr(at), elements) || elements.size() != e.elements) return false;
        key.layout = device_.inputLayout(std::move(elements));
    }
    return true;
}

// Whether earlier runs had pipelines with this shader. Those whose shaders are all there now are begun.
bool Pipelines::expects(ShaderCode& code) {
    if (!code.key) return false;
    std::vector<GraphicsKey> ready;
    bool cold;
    {
        Guard guard(expectedLock_);
        auto at = expecting_.find(code.key);
        if (at == expecting_.end()) return false;
        if (!met_.emplace(code.key, &code).second) return true;
        cold = cold_;
        for (uint32_t n : at->second) {
            GraphicsKey key;
            if (--expected_[n].missing) continue;
            if (readKey(expected_[n].entry, key)) ready.push_back(key);
            expected_[n].entry = {};
        }
    }
    for (auto& key : ready) {
        Pipeline* p;
        {
            Guard guard(tableLock_);
            auto& found = graphics_[key];
            if (found) continue;
            found = std::make_unique<Pipeline>();
            p = found.get();
            p->layout = layout(key.stages, linkable(key));
        }
        queueWhole(key, *p, Haste::Idle);
    }
    if (cold) queueHalf(code);
    return true;
}

// The driver had to make a pipeline of an earlier run anew, so it will all of them, and that takes its
// time. Until then halves will do.
void Pipelines::forgotten() {
    std::vector<ShaderCode*> met;
    {
        Guard guard(expectedLock_);
        if (std::exchange(cold_, true)) return;
        for (auto& [key, code] : met_) met.push_back(code);
    }
    for (auto code : met) queueHalf(*code);
}

// ================ Making them ================

VkPipeline Pipelines::whole(const GraphicsKey& key, VkPipelineLayout l, bool& fromCache) {
    Parts parts(gpu_);
    parts.setStages(key);
    parts.setVertices(key, gpu_.caps.attributeDivisor);
    parts.setRaster(key.raster, key.topology == 3 ? key.patchSize : 0, gpu_.caps);
    parts.setDepth();
    parts.setOutput(key);
    parts.info.layout = l;
    VkPipeline out = parts.create();
    fromCache = parts.fromCache();
    return out;
}

VkPipeline Pipelines::link(const GraphicsKey& key, VkPipelineLayout l) {
    ShaderCode* pixel = key.stages[int(Stage::Pixel)];
    VkPipeline libraries[] = {
        vertexInput(key), beforePixels(key), pixel ? library(*pixel, 0) : noPixels_, output(key),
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
    parts.info.layout = layout(stages, true)->handle;
    VkPipeline made = parts.create();
    Guard guard(code.libraryLock);
    code.libraries[raster] = made;
    code.libraryState[raster] = Progress::Done;
    WakeAllConditionVariable(&code.libraryReady);
}

VkPipeline Pipelines::library(ShaderCode& code, uint8_t raster) {
    if (code.begin(raster)) makeLibrary(code, raster);
    return code.libraries[raster];
}

// Everything in front of the rasterizer.
VkPipeline Pipelines::beforePixels(const GraphicsKey& key) {
    ShaderCode* stages[5];
    std::copy_n(key.stages, 5, stages);
    stages[int(Stage::Pixel)] = nullptr;
    if (!stages[int(Stage::Hull)] && !stages[int(Stage::Geometry)]) return library(*stages[int(Stage::Vertex)], key.raster);
    std::array<uint64_t, 5> known = {key.raster | uint64_t(key.patchSize) << 8};
    for (Stage s : {Stage::Vertex, Stage::Geometry, Stage::Hull, Stage::Domain}) known[s == Stage::Vertex ? 1 : size_t(s)] = uint64_t(uintptr_t(stages[int(s)]));
    auto& p = before_[known];
    if (p) return p;
    Parts parts(gpu_);
    for (Stage s : {Stage::Vertex, Stage::Hull, Stage::Domain, Stage::Geometry})
        if (ShaderCode* code = stages[int(s)]) parts.stage(s, code->words());
    parts.setRaster(key.raster, key.topology == 3 ? key.patchSize : 0, gpu_.caps);
    parts.asLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT);
    parts.info.layout = layout(stages, true)->handle;
    p = parts.create();
    return p;
}

void Pipelines::makeCompute(ShaderCode& code) {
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
    code.libraryState[0] = Progress::Done;
    WakeAllConditionVariable(&code.libraryReady);
}

VkPipeline Pipelines::compute(ShaderCode& code) {
    if (code.begin(0)) makeCompute(code);
    return code.libraries[0];
}

void Pipelines::prepare(ShaderCode& code) {
    // Its half is kept by the driver too, should it be in a pipeline after all that nobody has seen yet.
    if (!expects(code)) queueHalf(code);
}

void Pipelines::queueHalf(ShaderCode& code) {
    bool compute = code.info.stage == Stage::Compute;
    bool half = gpu_.caps.pipelineLibrary && ((code.info.stage == Stage::Vertex && !code.info.streamOutput) || (code.info.stage == Stage::Pixel && !code.info.perSample));
    if (!compute && !half) return;
    {
        Guard guard(code.libraryLock);
        if (code.libraryState[0] != Progress::None) return;
        code.libraryState[0] = Progress::Queued;
    }
    workers_->add([this, &code, compute] {
        {
            Guard guard(code.libraryLock);
            if (code.libraryState[0] != Progress::Queued) return;
            code.libraryState[0] = Progress::Working;
        }
        if (compute) makeCompute(code);
        else makeLibrary(code, 0);
    }, Haste::Soon);
}

}  // namespace gd
