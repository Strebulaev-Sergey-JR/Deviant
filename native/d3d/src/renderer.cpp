#include "renderer.h"

#include "device.h"
#include "log.h"
#include "meter.h"
#include "store.h"

#include <algorithm>
#include <cmath>

namespace gd {
namespace {

// Direct3D numbers its first viewport as Vulkan does, but turned over.
VkViewport flipped(const D3D11_VIEWPORT& v) {
    return {v.TopLeftX, v.TopLeftY + v.Height, std::max(v.Width, 1.f), -v.Height, std::clamp(v.MinDepth, 0.f, 1.f), std::clamp(v.MaxDepth, 0.f, 1.f)};
}

VkPrimitiveTopology topologyOf(D3D11_PRIMITIVE_TOPOLOGY t) {
    // Only Direct3D 9 has fans, under a number that is free here.
    if (int(t) == 6) return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    switch (t) {
    case D3D11_PRIMITIVE_TOPOLOGY_POINTLIST: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case D3D11_PRIMITIVE_TOPOLOGY_LINELIST: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
    case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
    case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
    case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
    default: return t >= D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}
uint8_t topologyClass(VkPrimitiveTopology t) {
    switch (t) {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: return 0;
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY: case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY: return 1;
    case VK_PRIMITIVE_TOPOLOGY_PATCH_LIST: return 3;
    default: return 2;
    }
}
bool strip(VkPrimitiveTopology t) {
    return t == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || t == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
           t == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY || t == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
}

// Milliseconds: drawn again within the one, for as long as the other.
constexpr ULONGLONG STEADY_GAP = 250, STEADY = 500;

constexpr VkPipelineStageFlags2 DRAWING = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, COMPUTING = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                COPYING = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;

}  // namespace

Renderer::Renderer(Gpu& gpu, Pipelines& pipelines, QueryPools& queries) : gpu(gpu), pipelines_(pipelines), queryPools_(queries) {
    if (gpu.createBuffer(ZEROS, ALL_BUFFER_USES, Use::Upload, zeros_, zerosMemory_)) memset(zerosMemory_.mapped, 0, ZEROS);
    VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    // What Direct3D uses where a game sets none.
    sampler.minFilter = sampler.magFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    gpu.vk.CreateSampler(gpu.device, &sampler, nullptr, &plainSampler_);
}

Renderer::~Renderer() {
    endPass();
    reset();
    clears_.clear();
    active_.clear();
    work_.clear();
    workFrom_.reset();
    timed_.clear();
    passColors_ = {};
    passDepth_ = nullptr;
    auto& vk = gpu.vk;
    if (commands_) vk.EndCommandBuffer(commands_);
    for (auto& p : pools_) vk.DestroyCommandPool(gpu.device, p.pool, nullptr);
    for (auto& p : setPools_) vk.DestroyDescriptorPool(gpu.device, p.pool, nullptr);
    if (setPool_) vk.DestroyDescriptorPool(gpu.device, setPool_, nullptr);
    for (auto& [key, m] : missing_) {
        vk.DestroyImageView(gpu.device, m.view, nullptr);
        vk.DestroyImage(gpu.device, m.image, nullptr);
        gpu.release(m.memory);
    }
    for (auto& [key, v] : missingTexels_) vk.DestroyBufferView(gpu.device, v, nullptr);
    vk.DestroySampler(gpu.device, plainSampler_, nullptr);
    vk.DestroyBuffer(gpu.device, zeros_, nullptr);
    gpu.release(zerosMemory_);
}

// ================ Recording ================

VkCommandBuffer Renderer::commands() {
    if (commands_) return commands_;
    commands_ = gpu.begin(pools_);
    // The chip may be so far behind that its answers would pile up.
    if (meter::wanted() && work_.size() < 32) workFrom_ = queryPools_.take(QueryPools::Timestamp);
    if (workFrom_) gpu.vk.CmdWriteTimestamp2(commands_, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, workFrom_->pool, workFrom_->index);
    // Nothing set in another command buffer counts in this one.
    dirty_ = ALL;
    look_ = true;
    bound_ = VK_NULL_HANDLE;
    boundLayout_ = VK_NULL_HANDLE;
    computeBound_ = false;
    pushed_.fill(~0u);
    for (auto& s : stages_) s.dirty = true;
    return commands_;
}

void Renderer::flush() {
    if (commands_ || !clears_.empty() || gpu.hasEarly()) submit();
}

void Renderer::submit(VkSemaphore wait, VkSemaphore signal) {
    submitting_ = true;
    endPass();
    flushClears();
    if (gpu.store) gpu.store->step(*this);
    auto& vk = gpu.vk;
    VkCommandBuffer early = gpu.takeEarly();
    if (commands_) {
        // The processor reads what was copied for it once the submission is over.
        VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.memoryBarrierCount = 1;
        info.pMemoryBarriers = &b;
        vk.CmdPipelineBarrier2(commands_, &info);
        if (auto to = workFrom_ ? queryPools_.take(QueryPools::Timestamp) : nullptr) {
            vk.CmdWriteTimestamp2(commands_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, to->pool, to->index);
            work_.push_back({gpu.recording, std::move(workFrom_), std::move(to)});
        }
        workFrom_.reset();
        vk.EndCommandBuffer(commands_);
    }
    VkCommandBufferSubmitInfo buffers[2] = {};
    uint32_t count = 0;
    for (VkCommandBuffer c : {early, commands_}) {
        if (!c) continue;
        buffers[count] = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        buffers[count++].commandBuffer = c;
    }
    uint64_t number = gpu.recording;
    VkSemaphoreSubmitInfo waits = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, wait, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT};
    VkSemaphoreSubmitInfo signals[2] = {
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, gpu.timeline, number, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, nullptr, signal, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
    };
    VkSubmitInfo2 info = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    info.waitSemaphoreInfoCount = wait ? 1 : 0;
    info.pWaitSemaphoreInfos = &waits;
    info.commandBufferInfoCount = count;
    info.pCommandBufferInfos = buffers;
    info.signalSemaphoreInfoCount = signal ? 2 : 1;
    info.pSignalSemaphoreInfos = signals;
    VkResult result;
    {
        Guard guard(gpu.queueLock);
        result = vk.QueueSubmit2(gpu.queue, 1, &info, VK_NULL_HANDLE);
    }
    if (result != VK_SUCCESS && !gpu.lost.exchange(true)) log("the graphics chip took no more work: %d", result);
    if (setPool_) setPools_.push_back({setPool_, number});
    setPool_ = VK_NULL_HANDLE;
    commands_ = VK_NULL_HANDLE;
    passes_ = 0;
    gpu.recording = number + 1;
    gpu.collect();
    meter::count(meter::Submissions);
    measureWork();
    submitting_ = false;
}

bool Renderer::timeOf(const QueryPools::Shared& slot, uint64_t& ticks) const {
    return slot && !gpu.lost &&
           gpu.vk.GetQueryPoolResults(gpu.device, slot->pool, slot->index, 1, sizeof ticks, &ticks, sizeof ticks, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
}

void Renderer::measureWork() {
    const uint64_t completed = gpu.completed();
    while (!work_.empty() && work_.front().submission <= completed) {
        uint64_t from = 0, to = 0;
        if (timeOf(work_.front().from, from) && timeOf(work_.front().to, to)) {
            // An older Adreno begins to count anew whenever it was switched off for want of work, so an
            // end before the last one is no mistake but another count.
            if (to < workEnd_) workEnd_ = 0;
            // One may begin before the chip is through with the last. What began in the count before
            // this one cannot be told.
            if (from <= to) meter::parts[meter::Drawn] += uint64_t(double(to - std::max(from, workEnd_)) * double(gpu.caps.properties.limits.timestampPeriod));
            workEnd_ = to;
        }
        work_.pop_front();
    }
    if (!timing_ && !timed_.empty() && timedIn_ <= completed) tellPasses();
}

QueryPools::Shared Renderer::stamp() {
    auto slot = queryPools_.take(QueryPools::Timestamp);
    if (slot) gpu.vk.CmdWriteTimestamp2(commands(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, slot->pool, slot->index);
    return slot;
}

void Renderer::frameEnds() {
    if (timing_) {
        timing_ = false;
        timedIn_ = gpu.recording - 1;
    } else if (meter::wanted() && timedPeriod_ != meter::period && timed_.empty()) {
        timedPeriod_ = meter::period;
        timing_ = true;
    }
}

// As "outside:time,size:colours:depth:draws:time,...", times in microseconds.
void Renderer::tellPasses() {
    const double scale = double(gpu.caps.properties.limits.timestampPeriod) / 1000;
    std::string text;
    uint64_t first = 0, last = 0, inside = 0;
    bool known = true;
    for (auto& p : timed_) {
        uint64_t from = 0, to = 0;
        known &= timeOf(p.from, from) && timeOf(p.to, to) && last <= from && from <= to;
        if (!known) break;
        if (!first) first = from;
        last = to;
        inside += to - from;
        text += "," + p.what + (p.depthUsed ? "!" : "") + ":" + std::to_string(p.draws) + ":" + std::to_string(uint64_t(double(to - from) * scale));
    }
    if (known) meter::sampled("outside:" + std::to_string(uint64_t(double(last - first - inside) * scale)) + text);
    timed_.clear();
}

void Renderer::use(Resource& r, bool write) {
    r.lastUse = gpu.recording;
    if (write) r.writtenIn = stretch_, r.version++;
    else r.readIn = stretch_;
}

void Renderer::need(Resource& r, Want want) {
    Image* i = r.image();
    if (!i) return;
    bool other = false;
    if (i->keep && gpu.store) {
        i->keep->wanted = true;
        other = (want == Want::Exact ? r.altered : r.absent) && gpu.store->bring(*i, want);
    }
    if (i->narrow() && i->handle && !i->instead) {
        remake(*i);
        other = true;
    }
    if (!other) return;
    // Its views are others now.
    for (auto& s : stages_) s.dirty = true;
    look_ = true;
}

void Renderer::remake(Image& i) {
    const uint8_t ways = i.waysAsked;
    VkImage handle = VK_NULL_HANDLE;
    Memory memory;
    if (FAILED(i.make(i.format.vk, i.gone, handle, memory))) return;
    VkCommandBuffer c = prepare({&i}, {});
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = handle;
    b.subresourceRange = {i.format.aspects, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.imageMemoryBarrierCount = 1;
    d.pImageMemoryBarriers = &b;
    gpu.vk.CmdPipelineBarrier2(c, &d);
    std::vector<VkImageCopy> copies;
    for (uint32_t m = i.dropped + i.gone; m < i.desc.mips; m++) {
        VkImageCopy copy = {};
        copy.srcSubresource = copy.dstSubresource = {i.format.aspects, m - i.dropped - i.gone, 0, i.desc.layers};
        copy.extent = i.extent(m);
        copies.push_back(copy);
    }
    gpu.vk.CmdCopyImage(c, i.handle, VK_IMAGE_LAYOUT_GENERAL, handle, VK_IMAGE_LAYOUT_GENERAL, uint32_t(copies.size()), copies.data());
    // Whoever uses it next waits for this, and what the store has begun to do with the old one is void.
    i.writtenIn = stretch_;
    i.version++;
    i.become(handle, memory, VK_FORMAT_UNDEFINED, i.gone, ways);
}

void Renderer::needSampled(Resource& r, const StageState& s, const Binding& b, Stage stage) {
    Image* i = r.image();
    if (!i) return;
    if (!i->keep) return need(r, Want::All);
    // Single texels are read of what is numbers rather than a picture.
    bool exact = b.exact;
    for (uint32_t k = 0; k < 16; k++)
        exact |= b.samplers >> k & 1 && s.samplers[k] && !(s.samplers[k]->desc.Filter & 0x14);  // nearest, however far
    if (exact && i->format.block == 1) {
        i->keep->plainOnly = true;
        return need(r, Want::Exact);
    }
    need(r, r.absent && !exact && !b.measured && stage != Stage::Compute && fleeting() ? Want::Something : Want::All);
}

bool Renderer::fleeting() const {
    ULONGLONG now = GetTickCount64();
    bool any = false, all = true;
    auto look = [&](const Resource& r) {
        any = true;
        all &= now - r.drawnAt <= STEADY_GAP && now - r.drawnSince >= STEADY;
    };
    for (auto& c : colors_)
        if (c) look(*c->View::resource);
    if (depth_ && !depth_->readOnly) look(*depth_->View::resource);
    for (auto& u : uavs_[0])
        if (u) all = false;
    return any && all;
}

bool Renderer::conflicts(const Resource& r, bool write) const {
    // What another device did to it is only known to lie in front of this submission.
    if (r.shares && r.lastUse < gpu.recording) return true;
    return r.writtenIn == stretch_ || (write && r.readIn == stretch_);
}

void Renderer::barrier() {
    endPass();
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = doneStages_ && !gpu.shares ? doneStages_ : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo info = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &b;
    gpu.vk.CmdPipelineBarrier2(commands(), &info);
    doneStages_ = 0;
    stretch_++;
    look_ = true;
}

VkCommandBuffer Renderer::prepareTransfer(std::initializer_list<Resource*> reads, std::initializer_list<Resource*> writes) {
    // This may send what there is so far, upon which the store looks around.
    endPass();
    bool there = true;
    for (auto r : reads) need(*r, Want::Exact), there &= !r->altered;
    for (auto r : writes) need(*r, Want::Exact), there &= !r->altered;
    return there ? prepare(reads, writes) : VK_NULL_HANDLE;
}

VkCommandBuffer Renderer::prepare(std::initializer_list<Resource*> reads, std::initializer_list<Resource*> writes) {
    endPass();
    bool wait = false;
    for (auto r : reads) {
        if (r->clearWaits) flushClears(r);
        wait |= conflicts(*r, false);
    }
    for (auto r : writes) {
        if (r->clearWaits) flushClears(r);
        wait |= conflicts(*r, true);
    }
    if (wait) barrier();
    for (auto r : reads) use(*r, false);
    for (auto r : writes) use(*r, true);
    doneStages_ |= COPYING;
    look_ = true;
    return commands();
}

// ================ Binding ================

void Renderer::reset() {
    endStreams();
    for (auto& s : stages_) {
        s.code = nullptr;
        for (auto& c : s.constants) c = {};
        for (auto& v : s.views) v = nullptr;
        for (auto& p : s.samplers) p = nullptr;
        s.dirty = true;
    }
    for (auto& set : uavs_)
        for (auto& u : set) u = nullptr;
    for (auto& c : colors_) c = nullptr;
    depth_ = nullptr;
    blend_ = nullptr;
    factor_ = {1, 1, 1, 1};
    sampleMask_ = ~0u;
    depthState_ = nullptr;
    stencilReference_ = 0;
    raster_ = nullptr;
    viewportCount_ = scissorCount_ = 0;
    layout_ = nullptr;
    for (auto& v : vertexBuffers_) v = {};
    indexBuffer_ = nullptr;
    topology_ = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    for (auto& s : streams_) s = {};
    dirty_ = ALL;
    look_ = true;
}

void Renderer::setShader(Stage stage, ShaderCode* code) {
    auto& s = stages_[int(stage)];
    if (s.code == code) return;
    s.code = code;
    s.dirty = true;
    look_ = true;
    if (stage != Stage::Compute) dirty_ |= PIPELINE;
    if (streaming_) endStreams();
}
void Renderer::setConstants(Stage stage, uint32_t slot, Constants c) {
    auto& s = stages_[int(stage)];
    if (s.constants[slot] == c) return;
    if (c.buffer) c.buffer->stages |= 1u << int(stage);
    s.constants[slot] = std::move(c);
    s.dirty = true;
    look_ = true;
}
void Renderer::setView(Stage stage, uint32_t slot, Srv* view) {
    auto& s = stages_[int(stage)];
    if (s.views[slot] == view) return;
    if (view && view->View::resource->buffer()) view->View::resource->buffer()->stages |= 1u << int(stage);
    s.views[slot] = view;
    s.dirty = true;
    look_ = true;
}
void Renderer::setSampler(Stage stage, uint32_t slot, SamplerState* sampler) {
    auto& known = stages_[int(stage)].samplers[slot];
    if (known == sampler) return;
    known = sampler;
    look_ |= sampler && !(sampler->desc.Filter & 0x14);
    stages_[int(stage)].dirty = true;
}
void Renderer::setUav(bool compute, uint32_t slot, Uav* view, uint32_t count) {
    if (view && view->counter && count != ~0u) {
        Staging s = gpu.stage(4, 4);
        if (s.buffer) {
            memcpy(s.mapped, &count, 4);
            updateBuffer(*view->counter, 0, 4, s);
        }
    }
    auto& known = uavs_[compute][slot];
    if (known == view) return;
    known = view;
    if (compute) stages_[int(Stage::Compute)].dirty = true;
    else
        for (uint32_t i = 0; i < GRAPHICS; i++) stages_[i].dirty = true;
    look_ = true;
}
void Renderer::setTargets(const std::array<Ref<Rtv>, 8>& colors, Ref<Dsv> depth) {
    colors_ = colors;
    depth_ = std::move(depth);
    // Whether depth may be written depends on the view as well.
    dirty_ |= TARGETS | PIPELINE | DEPTH;
}
void Renderer::setBlend(BlendState* state, const std::array<float, 4>& factor, uint32_t mask) {
    if (!(blend_ == state) || mask != sampleMask_) dirty_ |= PIPELINE;
    blend_ = state;
    sampleMask_ = mask;
    factor_ = factor;
    dirty_ |= FACTOR;
}
void Renderer::setDepth(DepthState* state, uint32_t reference) {
    depthState_ = state;
    stencilReference_ = reference;
    dirty_ |= DEPTH;
}
void Renderer::setRaster(RasterState* state) {
    raster_ = state;
    // Whether scissors count is a part of this state.
    dirty_ |= RASTER | PIPELINE | VIEWPORTS;
}
void Renderer::setViewports(uint32_t count, const std::array<D3D11_VIEWPORT, 16>& viewports) {
    viewportCount_ = count;
    viewports_ = viewports;
    dirty_ |= VIEWPORTS;
}
void Renderer::setScissors(uint32_t count, const std::array<D3D11_RECT, 16>& rects) {
    scissorCount_ = count;
    scissors_ = rects;
    dirty_ |= VIEWPORTS;
}
void Renderer::setLayout(InputLayout* layout) {
    layout_ = layout;
    dirty_ |= PIPELINE;
    look_ = true;
}
void Renderer::setVertexBuffer(uint32_t slot, VertexBuffer buffer) {
    if (vertexBuffers_[slot] == buffer) return;
    if (buffer.buffer) buffer.buffer->stages |= 1u << 30;
    vertexBuffers_[slot] = std::move(buffer);
    dirty_ |= VERTICES;
    look_ = true;
}
void Renderer::setIndexBuffer(Ref<Buffer> buffer, VkIndexType type, uint32_t offset) {
    if (buffer) buffer->stages |= 1u << 31;
    look_ |= !(indexBuffer_ == buffer.get());
    indexBuffer_ = std::move(buffer);
    indexType_ = type;
    indexOffset_ = offset;
    dirty_ |= INDICES;
}
void Renderer::setTopology(D3D11_PRIMITIVE_TOPOLOGY topology) {
    topology_ = topology;
    dirty_ |= TOPOLOGY | PIPELINE;
}
void Renderer::setStreamTarget(uint32_t slot, Ref<Buffer> buffer, uint32_t offset) {
    endStreams();
    auto& s = streams_[slot];
    s.buffer = std::move(buffer);
    s.fresh = offset != ~0u;
    s.offset = s.fresh ? offset : 0;
    if (s.buffer && !s.buffer->counter) {
        D3D11_BUFFER_DESC count = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_STREAM_OUTPUT, 0, 0, 0};
        s.buffer->counter = new Buffer(s.buffer->device(), gpu, count);
        s.buffer->counter->create(nullptr);
    }
    look_ = true;
}

void Renderer::rename(Buffer& buffer, const Slice& slice) {
    buffer.rename(slice);
    for (uint32_t i = 0; i < STAGES; i++)
        if (buffer.stages >> i & 1) stages_[i].dirty = true;
    if (buffer.stages >> 30 & 1) dirty_ |= VERTICES;
    if (buffer.stages >> 31 & 1) dirty_ |= INDICES;
}

// ================ Passes ================

bool Renderer::attached(const View& view) const {
    if (!inPass_) return false;
    if (passDepth_.get() == &view) return true;
    for (auto& c : passColors_)
        if (c.get() == &view) return true;
    return false;
}

void Renderer::needTargets() {
    for (auto& c : colors_)
        if (c) need(*c->View::resource, Want::Exact);
    if (depth_) need(*depth_->View::resource, Want::Exact);
}

void Renderer::beginPass() {
    ULONGLONG now = GetTickCount64();
    VkRenderingAttachmentInfo colors[8], depth, stencil;
    VkRenderingInfo info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    VkExtent2D size = {~0u, ~0u};
    uint32_t layers = ~0u;
    passSamples_ = 1;
    pass_++;
    auto attach = [&](VkRenderingAttachmentInfo& a, View* view, VkImageAspectFlags aspect) {
        a = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        if (!view) return;
        a.imageView = view->view;
        layers = std::min(layers, view->layers);
        passSamples_ = view->resource->image()->desc.samples;
        for (auto& c : clears_) {
            if (!(c.view == view) || !(c.aspects & aspect)) continue;
            a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            a.clearValue = c.value;
            c.aspects &= ~aspect;
        }
        view->resource->passOf = pass_;
        if (now - view->resource->drawnAt > STEADY_GAP) view->resource->drawnSince = now;
        view->resource->drawnAt = now;
    };
    uint32_t count = 0;
    for (uint32_t i = 0; i < 8; i++) {
        attach(colors[i], colors_[i].get(), VK_IMAGE_ASPECT_COLOR_BIT);
        if (!colors_[i]) continue;
        count = i + 1;
        size = {std::min(size.width, colors_[i]->size.width), std::min(size.height, colors_[i]->size.height)};
        use(*colors_[i]->View::resource, true);
    }
    if (depth_) {
        attach(depth, depth_.get(), VK_IMAGE_ASPECT_DEPTH_BIT);
        attach(stencil, depth_.get(), VK_IMAGE_ASPECT_STENCIL_BIT);
        size = {std::min(size.width, depth_->size.width), std::min(size.height, depth_->size.height)};
        info.pDepthAttachment = &depth;
        if (depth_->View::format.aspects & VK_IMAGE_ASPECT_STENCIL_BIT) info.pStencilAttachment = &stencil;
        use(*depth_->View::resource, !depth_->readOnly);
    }
    if (size.width == ~0u) {
        auto& l = gpu.caps.properties.limits;
        size = {std::min(16384u, l.maxFramebufferWidth), std::min(16384u, l.maxFramebufferHeight)};
        layers = 1;
        if (raster_ && raster_->desc.ForcedSampleCount > 1) passSamples_ = raster_->desc.ForcedSampleCount;
    }
    std::erase_if(clears_, [](auto& c) {
        if (c.aspects) return false;
        c.view->resource->clearWaits = false;
        return true;
    });
    // Another clear of a different part of the same resource may still be there.
    for (auto& c : clears_) c.view->resource->clearWaits = true;
    info.renderArea.extent = size;
    info.layerCount = layers;
    info.colorAttachmentCount = count;
    info.pColorAttachments = colors;
    if (timing_) {
        PassTime t;
        t.what = std::to_string(size.width) + "x" + std::to_string(size.height) + (passSamples_ > 1 ? "x" + std::to_string(passSamples_) : "") + ":";
        const auto how = [](const VkRenderingAttachmentInfo& a) { return a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ? "-cleared" : "-loaded"; };
        for (uint32_t i = 0; i < count; i++)
            if (colors_[i]) t.what += (t.what.back() == ':' ? "" : "+") + nameOf(colors_[i]->View::format.vk) + how(colors[i]);
        t.what += ":" + (depth_ ? nameOf(depth_->View::format.vk) + how(depth) : std::string("none"));
        t.from = stamp();
        timed_.push_back(std::move(t));
    }
    gpu.vk.CmdBeginRendering(commands(), &info);
    inPass_ = true;
    passColors_ = colors_;
    passDepth_ = depth_;
    doneStages_ |= DRAWING;
    dirty_ &= ~TARGETS;
    startQueries();
}

void Renderer::endPass() {
    if (!inPass_) return;
    endStreams();
    stopQueries();
    gpu.vk.CmdEndRendering(commands_);
    if (timing_ && !timed_.empty()) timed_.back().to = stamp();
    inPass_ = false;
    look_ = true;
    meter::count(meter::Passes);
    // A chip with nothing to do may as well begin with what there is of the frame.
    if (++passes_ >= 3 && !submitting_ && clears_.empty() && gpu.completed() + 1 >= gpu.recording) submit();
}

VkClearColorValue Renderer::clearValue(const Format& format, const std::array<float, 4>& color) {
    VkClearColorValue out;
    for (int i = 0; i < 4; i++) {
        if (format.numbers == Format::Unsigned) out.uint32[i] = uint32_t(std::max(0.f, color[i]));
        else if (format.numbers == Format::Signed) out.int32[i] = int32_t(color[i]);
        else out.float32[i] = color[i];
    }
    // The only channel of such a texture is its opacity.
    if (format.swizzle.a == VK_COMPONENT_SWIZZLE_R) out.float32[0] = color[3];
    return out;
}

void Renderer::clearAlone(const PendingClear& c) {
    View& view = *c.view;
    need(*view.resource, Want::Exact);
    if (!view.view) return;
    if (conflicts(*view.resource, true)) barrier();
    VkRenderingAttachmentInfo a = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}, b;
    a.imageView = view.view;
    a.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.clearValue = c.value;
    b = a;
    VkImageAspectFlags all = view.format.aspects;
    auto how = [&](VkImageAspectFlags aspect) { return c.aspects & aspect ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; };
    VkRenderingInfo info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    Image& image = *view.resource->image();
    VkExtent3D size = image.extent(view.mip);
    info.renderArea.extent = {size.width, size.height};
    info.layerCount = view.layers;
    if (all & VK_IMAGE_ASPECT_COLOR_BIT) {
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &a;
    } else {
        a.loadOp = how(VK_IMAGE_ASPECT_DEPTH_BIT);
        b.loadOp = how(VK_IMAGE_ASPECT_STENCIL_BIT);
        info.pDepthAttachment = &a;
        if (all & VK_IMAGE_ASPECT_STENCIL_BIT) info.pStencilAttachment = &b;
    }
    use(*view.resource, true);
    doneStages_ |= DRAWING;
    look_ = true;
    gpu.vk.CmdBeginRendering(commands(), &info);
    gpu.vk.CmdEndRendering(commands_);
}

void Renderer::flushClears(const Resource* only) {
    if (clears_.empty()) return;
    endPass();
    std::vector<PendingClear> now;
    for (auto& c : clears_)
        if (!only || c.view->resource == only) now.push_back(c);
    std::erase_if(clears_, [&](auto& c) { return !only || c.view->resource == only; });
    for (auto& c : now) c.view->resource->clearWaits = false;
    for (auto& c : now) clearAlone(c);
}

void Renderer::clearColor(Rtv& view, const std::array<float, 4>& color, const std::vector<VkRect2D>* rects) {
    VkClearValue value;
    value.color = clearValue(view.View::format, color);
    if (rects || attached(view)) {
        if (!attached(view)) {
            // A part of something not being drawn into: a pass of its own for it.
            endPass();
            if (view.View::resource->clearWaits) flushClears(view.View::resource.get());
            auto colors = colors_;
            auto depth = depth_;
            setTargets({Ref<Rtv>(&view)}, nullptr);
            needTargets();
            if (conflicts(*view.View::resource, true)) barrier();
            beginPass();
            clearColor(view, color, rects);
            endPass();
            setTargets(colors, depth);
            return;
        }
        VkClearAttachment what = {VK_IMAGE_ASPECT_COLOR_BIT, 0, value};
        while (!(passColors_[what.colorAttachment] == &view)) what.colorAttachment++;
        std::vector<VkClearRect> where;
        if (rects)
            for (auto& r : *rects) where.push_back({r, 0, view.layers});
        else where.push_back({{{0, 0}, view.size}, 0, view.layers});
        if (!where.empty()) gpu.vk.CmdClearAttachments(commands_, 1, &what, uint32_t(where.size()), where.data());
        return;
    }
    std::erase_if(clears_, [&](auto& c) { return c.view == static_cast<View*>(&view); });
    clears_.push_back({&view, VK_IMAGE_ASPECT_COLOR_BIT, value});
    view.View::resource->clearWaits = true;
    look_ = true;
}

void Renderer::clearDepth(Dsv& view, VkImageAspectFlags aspects, float depth, uint8_t stencil, const std::vector<VkRect2D>* rects) {
    aspects &= view.View::format.aspects;
    if (!aspects) return;
    VkClearValue value;
    value.depthStencil = {std::clamp(depth, 0.f, 1.f), stencil};
    if (rects || attached(view)) {
        if (!attached(view)) {
            endPass();
            if (view.View::resource->clearWaits) flushClears(view.View::resource.get());
            auto colors = colors_;
            auto old = depth_;
            setTargets({}, &view);
            needTargets();
            if (conflicts(*view.View::resource, true)) barrier();
            beginPass();
            clearDepth(view, aspects, depth, stencil, rects);
            endPass();
            setTargets(colors, old);
            return;
        }
        VkClearAttachment what = {aspects, 0, value};
        std::vector<VkClearRect> where;
        if (rects)
            for (auto& r : *rects) where.push_back({r, 0, view.layers});
        else where.push_back({{{0, 0}, view.size}, 0, view.layers});
        if (!where.empty()) gpu.vk.CmdClearAttachments(commands_, 1, &what, uint32_t(where.size()), where.data());
        return;
    }
    // Depth and stencil may be cleared one after the other, to be done at once.
    for (auto& c : clears_) {
        if (!(c.view == static_cast<View*>(&view))) continue;
        if (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) c.value.depthStencil.depth = value.depthStencil.depth;
        if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT) c.value.depthStencil.stencil = stencil;
        c.aspects |= aspects;
        return;
    }
    clears_.push_back({&view, aspects, value});
    view.View::resource->clearWaits = true;
    look_ = true;
}

// ================ Drawing ================

bool Renderer::stageConflicts(Stage stage, bool mark) {
    auto& s = stages_[int(stage)];
    if (!s.code) return false;
    bool found = false;
    auto look = [&](Resource& r, bool write) {
        // What a pass writes by itself is in order within it.
        if (inPass_ && r.passOf == pass_) {
            if (mark) use(r, write);
            return;
        }
        if (mark) {
            use(r, write);
            if (write && inPass_) r.passOf = pass_;
        } else {
            found |= conflicts(r, write);
        }
    };
    for (auto& b : s.code->info.bindings) {
        switch (b.kind) {
        case Binding::Kind::Constants:
            if (auto buffer = s.constants[b.slot].buffer.get()) look(*buffer, false);
            break;
        case Binding::Kind::Texture: case Binding::Kind::TypedBuffer: case Binding::Kind::RawBuffer:
            if (auto view = s.views[b.slot].get()) {
                if (!mark && b.kind == Binding::Kind::Texture) needSampled(*view->View::resource, s, b, stage);
                if (!mark && view->View::resource->clearWaits) flushClears(view->View::resource.get());
                look(*view->View::resource, false);
            }
            break;
        case Binding::Kind::RwTexture: case Binding::Kind::RwTypedBuffer: case Binding::Kind::RwRawBuffer: case Binding::Kind::Counter:
            if (auto view = uavs_[stage == Stage::Compute][b.slot].get()) {
                if (!mark) need(*view->View::resource, Want::Exact);
                if (!mark && view->View::resource->clearWaits) flushClears(view->View::resource.get());
                Resource* r = b.kind == Binding::Kind::Counter ? view->counter.get() : view->View::resource.get();
                if (r) look(*r, b.writes);
            }
            break;
        default: break;
        }
    }
    return found;
}

bool Renderer::drawConflicts(bool mark) {
    bool found = false;
    auto look = [&](Buffer* b, bool write) {
        if (!b) return;
        if (mark) use(*b, write);
        else found |= conflicts(*b, write);
    };
    for (uint32_t i = 0; i < GRAPHICS; i++) found |= stageConflicts(Stage(i), mark);
    if (layout_)
        for (auto& e : layout_->elements) look(vertexBuffers_[e.slot].buffer.get(), false);
    look(indexBuffer_.get(), false);
    if (!inPass_) {
        for (auto& c : colors_)
            if (c && !mark) found |= conflicts(*c->View::resource, true);
        if (depth_ && !mark) found |= conflicts(*depth_->View::resource, !depth_->readOnly);
    }
    for (auto& s : streams_) {
        if (!s.buffer || (inPass_ && s.buffer->passOf == pass_)) continue;
        look(s.buffer.get(), true);
        look(s.buffer->counter.get(), true);
        if (mark && inPass_) s.buffer->passOf = s.buffer->counter->passOf = pass_;
    }
    return found;
}

Pipeline* Renderer::choosePipeline() {
    GraphicsKey key;
    memset(&key, 0, sizeof key);
    for (uint32_t i = 0; i < GRAPHICS; i++) key.stages[i] = stages_[i].code.get();
    auto& geometry = key.stages[int(Stage::Geometry)];
    // A vertex shader handed over as a geometry shader only has its output written down as well.
    if (geometry && geometry->info.stage != Stage::Geometry) {
        key.stages[int(geometry->info.stage)] = geometry;
        geometry = nullptr;
    }
    if (!key.stages[int(Stage::Vertex)]) return nullptr;
    if (!key.stages[int(Stage::Hull)] || !key.stages[int(Stage::Domain)]) key.stages[int(Stage::Hull)] = key.stages[int(Stage::Domain)] = nullptr;
    VkPrimitiveTopology topology = topologyOf(topology_);
    key.topology = topologyClass(topology);
    if ((key.topology == 3) != (key.stages[int(Stage::Hull)] != nullptr)) return nullptr;
    if (key.topology == 3) key.patchSize = uint8_t(topology_ - D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + 1);
    key.layout = layout_.get();
    key.blend = blend_.get();
    key.sampleMask = sampleMask_;
    auto& pixel = key.stages[int(Stage::Pixel)];
    if (key.blend && key.blend->dualSource && pixel && pixel->dualSource) pixel = pixel->dualSource.get();
    for (uint32_t i = 0; i < 8; i++) key.colors[i] = colors_[i] ? colors_[i]->View::format.vk : VK_FORMAT_UNDEFINED;
    key.depth = depth_ ? depth_->View::format.vk : VK_FORMAT_UNDEFINED;
    key.samples = uint8_t(passSamples_);
    if (raster_) {
        if (raster_->desc.FillMode == D3D11_FILL_WIREFRAME) key.raster |= GraphicsKey::Wireframe;
        if (!raster_->desc.DepthClipEnable) key.raster |= GraphicsKey::NoDepthClip;
    }
    return pipelines_.graphics(key);
}

void Renderer::setState() {
    auto& vk = gpu.vk;
    VkCommandBuffer c = commands_;
    if (dirty_ & VIEWPORTS) {
        VkViewport viewports[16];
        VkRect2D scissors[16];
        uint32_t count = std::clamp(viewportCount_, 1u, gpu.caps.features.multiViewport ? 16u : 1u);
        bool cut = raster_ && raster_->desc.ScissorEnable;
        for (uint32_t i = 0; i < count; i++) {
            D3D11_VIEWPORT none = {0, 0, 1, 1, 0, 1};
            viewports[i] = flipped(i < viewportCount_ ? viewports_[i] : none);
            D3D11_RECT r = {0, 0, 32767, 32767};
            if (!viewportCount_) r = {};
            else if (cut) r = i < scissorCount_ ? scissors_[i] : D3D11_RECT{};
            r.left = std::max<LONG>(r.left, 0);
            r.top = std::max<LONG>(r.top, 0);
            scissors[i] = {{r.left, r.top}, {uint32_t(std::max<LONG>(0, r.right - r.left)), uint32_t(std::max<LONG>(0, r.bottom - r.top))}};
        }
        vk.CmdSetViewportWithCount(c, count, viewports);
        vk.CmdSetScissorWithCount(c, count, scissors);
    }
    if (dirty_ & RASTER) {
        D3D11_RASTERIZER_DESC2 plain = {};
        plain.CullMode = D3D11_CULL_BACK;
        auto& d = raster_ ? raster_->desc : plain;
        vk.CmdSetCullMode(c, d.CullMode == D3D11_CULL_NONE ? VK_CULL_MODE_NONE : d.CullMode == D3D11_CULL_FRONT ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT);
        vk.CmdSetFrontFace(c, d.FrontCounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
        bool bias = d.DepthBias || d.SlopeScaledDepthBias;
        vk.CmdSetDepthBiasEnable(c, bias);
        vk.CmdSetDepthBias(c, float(d.DepthBias), gpu.caps.features.depthBiasClamp ? d.DepthBiasClamp : 0, d.SlopeScaledDepthBias);
    }
    if (dirty_ & DEPTH) {
        const DepthState* d = depthState_.get();
        bool test = d ? d->desc.DepthEnable : true;
        vk.CmdSetDepthTestEnable(c, test);
        vk.CmdSetDepthWriteEnable(c, test && !(depth_ && depth_->readOnly) && (d ? d->desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL : true));
        vk.CmdSetDepthCompareOp(c, d ? d->compare : VK_COMPARE_OP_LESS);
        bool stencil = d && d->desc.StencilEnable;
        depthActs_ = depth_ && (test || stencil);
        vk.CmdSetStencilTestEnable(c, stencil);
        VkStencilOpState keep = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xFF, 0xFF, 0};
        for (int i = 0; i < 2; i++) {
            auto face = i ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
            auto& s = stencil ? i ? d->back : d->front : keep;
            vk.CmdSetStencilOp(c, face, s.failOp, s.passOp, s.depthFailOp, s.compareOp);
            vk.CmdSetStencilCompareMask(c, face, s.compareMask);
            vk.CmdSetStencilWriteMask(c, face, depth_ && depth_->readOnly ? 0 : s.writeMask);
        }
        vk.CmdSetStencilReference(c, VK_STENCIL_FACE_FRONT_AND_BACK, stencilReference_ & 0xFF);
    }
    if (dirty_ & FACTOR) vk.CmdSetBlendConstants(c, factor_.data());
    if (dirty_ & TOPOLOGY) {
        VkPrimitiveTopology t = topologyOf(topology_);
        vk.CmdSetPrimitiveTopology(c, t);
        vk.CmdSetPrimitiveRestartEnable(c, strip(t));
    }
}

bool Renderer::prepareDraw(bool indexed) {
    if (gpu.lost) return false;
    meter::count(meter::Draws);
    commands();
    if ((dirty_ & TARGETS) && inPass_) {
        bool same = passDepth_ == depth_.get();
        for (size_t i = 0; i < 8; i++) same &= passColors_[i] == colors_[i].get();
        if (same) dirty_ &= ~TARGETS;
        else endPass();
    }
    if (indexed && !indexBuffer_) return false;
    // Looked at only when something could have changed; else every draw would go through all of it.
    if (look_ || !inPass_) {
        if (!clears_.empty()) {
            // A clear of what is about to be drawn into becomes the start of the pass, all others are done now.
            std::vector<const Resource*> others;
            for (auto& c : clears_) {
                bool target = c.view == static_cast<View*>(depth_.get());
                for (auto& t : colors_) target |= c.view == static_cast<View*>(t.get());
                bool same = false;
                if (!target) {
                    for (auto& t : colors_) same |= t && t->View::resource == c.view->resource.get();
                    same |= depth_ && depth_->View::resource == c.view->resource.get();
                }
                if (same) others.push_back(c.view->resource.get());
            }
            for (auto r : others) flushClears(r);
        }
        if (!inPass_) needTargets();
        if (drawConflicts(false)) barrier();
    }
    if (!inPass_) {
        // Often a new pass begins where a frame can be cut for the chip to start on it.
        beginPass();
        dirty_ |= PIPELINE;
        look_ = true;
    }
    if (look_) {
        drawConflicts(true);
        look_ = false;
    }
    if (startCounts_) startQueries();

    auto& vk = gpu.vk;
    if (dirty_ & PIPELINE) {
        pipeline_ = choosePipeline();
        if (!pipeline_) return false;
    } else if (!pipeline_) {
        return false;
    }
    if (VkPipeline handle = pipeline_->handle; handle != bound_ || computeBound_) {
        vk.CmdBindPipeline(commands_, VK_PIPELINE_BIND_POINT_GRAPHICS, handle);
        bound_ = handle;
        computeBound_ = false;
    }
    if (pipeline_->layout != boundLayout_) {
        boundLayout_ = pipeline_->layout;
        for (uint32_t i = 0; i < GRAPHICS; i++) stages_[i].dirty = true;
    }
    setState();
    for (uint32_t i = 0; i < GRAPHICS; i++) {
        auto& s = stages_[i];
        if (!s.dirty) continue;
        s.dirty = false;
        if (s.code) bindDescriptors(Stage(i), pipeline_->layout, i, VK_PIPELINE_BIND_POINT_GRAPHICS, VK_SHADER_STAGE_ALL_GRAPHICS);
    }
    if (dirty_ & (VERTICES | PIPELINE)) {
        VkBuffer buffers[32];
        VkDeviceSize offsets[32], sizes[32], strides[32];
        uint32_t count = 0;
        for (uint32_t i = 0; i < 32; i++) {
            auto& v = vertexBuffers_[i];
            // The last one stands in for whatever the shader reads and nothing provides.
            bool there = v.buffer && v.offset < v.buffer->desc.ByteWidth;
            buffers[i] = there ? v.buffer->slice.buffer : zeros_;
            offsets[i] = there ? v.buffer->slice.offset + v.offset : 0;
            sizes[i] = there ? v.buffer->desc.ByteWidth - v.offset : ZEROS;
            strides[i] = there ? v.stride : 0;
            if (v.buffer) count = i + 1;
        }
        vk.CmdBindVertexBuffers2(commands_, 0, std::max(count, 1u), buffers, offsets, sizes, strides);
        VkDeviceSize none = 0, size = ZEROS;
        if (count < 32) vk.CmdBindVertexBuffers2(commands_, 31, 1, &zeros_, &none, &size, &none);
    }
    if (indexed && (dirty_ & INDICES)) vk.CmdBindIndexBuffer(commands_, indexBuffer_->slice.buffer, indexBuffer_->slice.offset + indexOffset_, indexType_);
    uint32_t keep = indexed ? 0 : dirty_ & INDICES;
    dirty_ = keep;
    if (!streaming_) beginStreams();
    if (timing_ && !timed_.empty()) {
        timed_.back().draws++;
        timed_.back().depthUsed |= depthActs_;
    }
    return true;
}

void Renderer::draw(uint32_t vertices, uint32_t instances, uint32_t firstVertex, uint32_t firstInstance) {
    if (vertices && instances && prepareDraw(false)) gpu.vk.CmdDraw(commands_, vertices, instances, firstVertex, firstInstance);
}
void Renderer::drawIndexed(uint32_t indices, uint32_t instances, uint32_t firstIndex, int32_t base, uint32_t firstInstance) {
    if (indices && instances && prepareDraw(true)) gpu.vk.CmdDrawIndexed(commands_, indices, instances, firstIndex, base, firstInstance);
}
void Renderer::drawIndirect(Buffer& arguments, uint32_t offset, bool indexed) {
    if (conflicts(arguments, false)) barrier();
    if (!prepareDraw(indexed)) return;
    use(arguments, false);
    if (indexed) gpu.vk.CmdDrawIndexedIndirect(commands_, arguments.slice.buffer, arguments.slice.offset + offset, 1, 0);
    else gpu.vk.CmdDrawIndirect(commands_, arguments.slice.buffer, arguments.slice.offset + offset, 1, 0);
}
void Renderer::drawAuto() {
    auto& v = vertexBuffers_[0];
    if (!v.buffer || !v.buffer->counter || !v.stride || !gpu.vk.CmdDrawIndirectByteCountEXT) return;
    Ref<Buffer> counter = v.buffer->counter;
    if (conflicts(*counter, false)) barrier();
    if (!prepareDraw(false)) return;
    use(*counter, false);
    gpu.vk.CmdDrawIndirectByteCountEXT(commands_, 1, 0, counter->slice.buffer, counter->slice.offset, v.offset, v.stride);
}

bool Renderer::prepareDispatch() {
    auto& s = stages_[int(Stage::Compute)];
    if (!s.code || gpu.lost) return false;
    meter::count(meter::Dispatches);
    endPass();
    commands();
    if (stageConflicts(Stage::Compute, false)) barrier();
    stageConflicts(Stage::Compute, true);
    VkPipeline pipeline = pipelines_.compute(*s.code);
    if (!pipeline) return false;
    if (pipeline != bound_ || !computeBound_) {
        gpu.vk.CmdBindPipeline(commands_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        bound_ = pipeline;
        computeBound_ = true;
        s.dirty = true;
    }
    if (s.dirty) bindDescriptors(Stage::Compute, s.code->computeLayout, 0, VK_PIPELINE_BIND_POINT_COMPUTE, VK_SHADER_STAGE_COMPUTE_BIT);
    s.dirty = false;
    doneStages_ |= COMPUTING;
    // Its push constants lie over those for drawing.
    look_ = true;
    return true;
}
void Renderer::dispatch(uint32_t x, uint32_t y, uint32_t z) {
    if (x && y && z && prepareDispatch()) gpu.vk.CmdDispatch(commands_, x, y, z);
}
void Renderer::dispatchIndirect(Buffer& arguments, uint32_t offset) {
    if (conflicts(arguments, false)) barrier();
    if (!prepareDispatch()) return;
    use(arguments, false);
    gpu.vk.CmdDispatchIndirect(commands_, arguments.slice.buffer, arguments.slice.offset + offset);
}

// ================ Descriptors ================

VkDescriptorSet Renderer::allocateSet(VkDescriptorSetLayout layout) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!setPool_) {
            if (!setPools_.empty() && setPools_.front().submission <= gpu.completed()) {
                setPool_ = setPools_.front().pool;
                setPools_.pop_front();
                gpu.vk.ResetDescriptorPool(gpu.device, setPool_, 0);
            } else {
                VkDescriptorPoolSize sizes[] = {
                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096}, {VK_DESCRIPTOR_TYPE_SAMPLER, 2048}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4096},
                    {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 512}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1024},
                    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512}, {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 256},
                };
                VkDescriptorPoolCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                info.maxSets = 1024;
                info.poolSizeCount = std::size(sizes);
                info.pPoolSizes = sizes;
                if (gpu.vk.CreateDescriptorPool(gpu.device, &info, nullptr, &setPool_) != VK_SUCCESS) return VK_NULL_HANDLE;
            }
        }
        VkDescriptorSetAllocateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, setPool_, 1, &layout};
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (gpu.vk.AllocateDescriptorSets(gpu.device, &info, &set) == VK_SUCCESS) return set;
        setPools_.push_back({setPool_, gpu.recording});
        setPool_ = VK_NULL_HANDLE;
    }
    return VK_NULL_HANDLE;
}

void Renderer::bindDescriptors(Stage stage, VkPipelineLayout layout, uint32_t set, VkPipelineBindPoint point, VkShaderStageFlags push) {
    auto& s = stages_[int(stage)];
    ShaderCode& code = *s.code;
    // A vertex shader in the place of a geometry shader has the set of a vertex shader.
    if (stage != Stage::Compute && code.info.stage != stage) return;
    auto& bindings = code.info.bindings;
    if (bindings.empty()) return;
    VkDescriptorSet target = allocateSet(code.layout);
    if (!target) return;

    union Info {
        VkDescriptorBufferInfo buffer;
        VkDescriptorImageInfo image;
        VkBufferView texels;
    };
    constexpr size_t MOST = 14 + 16 + 128 + 64 * 2;
    Info infos[MOST];
    VkWriteDescriptorSet writes[MOST];
    std::array<uint32_t, 4> starts = {};
    size_t count = 0;
    VkDeviceSize alignment = std::max<VkDeviceSize>(1, gpu.caps.properties.limits.minStorageBufferOffsetAlignment);
    for (auto& b : bindings) {
        if (count >= MOST) break;
        Info& i = infos[count];
        VkWriteDescriptorSet& w = writes[count];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = target;
        w.dstBinding = uint32_t(count++);
        w.descriptorCount = 1;
        w.pBufferInfo = &i.buffer;
        w.pImageInfo = &i.image;
        w.pTexelBufferView = &i.texels;
        // Raw words of a buffer, from a border the chip accepts; the shader is told how far to go on.
        auto words = [&](View* v, const Slice& slice) {
            VkDeviceSize at = slice.offset + v->start, start = at / alignment * alignment;
            i.buffer = {slice.buffer, start, std::min<VkDeviceSize>(at + v->bytes - start, gpu.caps.properties.limits.maxStorageBufferRange)};
            if (b.offsetIndex != 255) starts[b.offsetIndex / 4] |= uint32_t((at - start) / 4) << (b.offsetIndex % 4 * 8);
        };
        switch (b.kind) {
        case Binding::Kind::Constants: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            auto& c = s.constants[b.slot];
            VkDeviceSize start = VkDeviceSize(c.first) * 16;
            if (!c.buffer || start >= c.buffer->desc.ByteWidth) {
                i.buffer = {zeros_, 0, std::min<VkDeviceSize>(b.size, ZEROS)};
                break;
            }
            VkDeviceSize size = std::min<VkDeviceSize>(alignUp<VkDeviceSize>(c.buffer->desc.ByteWidth, 16) - start, VkDeviceSize(c.count) * 16);
            i.buffer = {c.buffer->slice.buffer, c.buffer->slice.offset + start, std::min<VkDeviceSize>({size, b.size, 65536})};
            break;
        }
        case Binding::Kind::Sampler:
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            i.image = {s.samplers[b.slot] ? s.samplers[b.slot]->handle : plainSampler_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            break;
        case Binding::Kind::Texture: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            Srv* v = s.views[b.slot].get();
            i.image = {VK_NULL_HANDLE, v && v->view ? v->view : missingImage(b.dim, b.returnType), VK_IMAGE_LAYOUT_GENERAL};
            break;
        }
        case Binding::Kind::TypedBuffer: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
            Srv* v = s.views[b.slot].get();
            i.texels = v && !v->raw && v->View::resource->buffer() ? v->texels(v->View::resource->buffer()->slice) : VK_NULL_HANDLE;
            if (!i.texels) i.texels = missingTexels(b.returnType);
            break;
        }
        case Binding::Kind::RawBuffer: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            Srv* v = s.views[b.slot].get();
            if (v && v->View::resource->buffer()) words(v, v->View::resource->buffer()->slice);
            else i.buffer = {zeros_, 0, 256};
            break;
        }
        case Binding::Kind::RwTexture: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            Uav* v = uavs_[stage == Stage::Compute][b.slot].get();
            i.image = {VK_NULL_HANDLE, v && v->view ? v->view : missingImage(b.dim, b.returnType), VK_IMAGE_LAYOUT_GENERAL};
            break;
        }
        case Binding::Kind::RwTypedBuffer: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
            Uav* v = uavs_[stage == Stage::Compute][b.slot].get();
            i.texels = v && !v->raw && v->View::resource->buffer() ? v->texels(v->View::resource->buffer()->slice) : VK_NULL_HANDLE;
            if (!i.texels) i.texels = missingTexels(b.returnType);
            break;
        }
        case Binding::Kind::RwRawBuffer: case Binding::Kind::Counter: {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            Uav* v = uavs_[stage == Stage::Compute][b.slot].get();
            if (b.kind == Binding::Kind::Counter) {
                if (v && v->counter) i.buffer = {v->counter->slice.buffer, v->counter->slice.offset, 16};
                else i.buffer = {zeros_, ZEROS - 256, 16};
            } else if (v && v->View::resource->buffer()) {
                words(v, v->View::resource->buffer()->slice);
            } else {
                i.buffer = {zeros_, ZEROS - 256, 256};
            }
            break;
        }
        }
    }
    gpu.vk.UpdateDescriptorSets(gpu.device, uint32_t(count), writes, 0, nullptr);
    gpu.vk.CmdBindDescriptorSets(commands_, point, layout, set, 1, &target, 0, nullptr);
    if (alignment > 4) {
        uint32_t* known = &pushed_[size_t(stage) * 4];
        if (memcmp(known, starts.data(), 16)) {
            memcpy(known, starts.data(), 16);
            gpu.vk.CmdPushConstants(commands_, layout, push, stage == Stage::Compute ? 0 : uint32_t(stage) * PUSH_BYTES_PER_STAGE, 16, starts.data());
            // The two kinds of work share these bytes.
            if (stage == Stage::Compute) std::fill_n(pushed_.begin(), GRAPHICS * 4, ~0u);
            else std::fill_n(pushed_.begin() + int(Stage::Compute) * 4, 4, ~0u);
        }
    }
}

VkImageView Renderer::missingImage(Dim dim, uint8_t returnType) {
    auto& m = missing_[uint32_t(dim) << 8 | returnType];
    if (m.view) return m.view;
    VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    bool one = dim == DIM_1D || dim == DIM_1D_ARRAY, volume = dim == DIM_3D, cube = dim == DIM_CUBE || dim == DIM_CUBE_ARRAY;
    bool samples = dim == DIM_2DMS || dim == DIM_2DMS_ARRAY;
    info.imageType = one ? VK_IMAGE_TYPE_1D : volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = returnType == 3 ? VK_FORMAT_R32_SINT : returnType == 4 ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SFLOAT;
    info.extent = {1, 1, 1};
    info.mipLevels = 1;
    info.arrayLayers = cube ? 6 : 1;
    info.samples = samples ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (samples ? 0 : VK_IMAGE_USAGE_STORAGE_BIT);
    info.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    if (gpu.vk.CreateImage(gpu.device, &info, nullptr, &m.image) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkImageMemoryRequirementsInfo2 which = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, nullptr, m.image};
    VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    gpu.vk.GetImageMemoryRequirements2(gpu.device, &which, &needs);
    if (!gpu.allocate(needs.memoryRequirements, Use::Image, false, VK_NULL_HANDLE, m.memory)) return VK_NULL_HANDLE;
    gpu.vk.BindImageMemory(gpu.device, m.image, m.memory.memory, m.memory.offset);
    gpu.early([&](VkCommandBuffer c) {
        VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = m.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
        VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        d.imageMemoryBarrierCount = 1;
        d.pImageMemoryBarriers = &b;
        gpu.vk.CmdPipelineBarrier2(c, &d);
        VkClearColorValue zero = {};
        gpu.vk.CmdClearColorImage(c, m.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &b.subresourceRange);
    });
    static const VkImageViewType types[] = {
        VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_1D, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_3D,
        VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_VIEW_TYPE_1D_ARRAY, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY,
    };
    VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = m.image;
    view.viewType = types[std::min<uint32_t>(dim, 10)];
    view.format = info.format;
    // Nothing at all is there, not even opacity.
    if (samples) view.components = {VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO};
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
    gpu.vk.CreateImageView(gpu.device, &view, nullptr, &m.view);
    return m.view;
}

VkBufferView Renderer::missingTexels(uint8_t returnType) {
    auto& v = missingTexels_[returnType];
    if (v) return v;
    VkBufferViewCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
    info.buffer = zeros_;
    info.format = returnType == 3 ? VK_FORMAT_R32_SINT : returnType == 4 ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SFLOAT;
    info.range = 256;
    gpu.vk.CreateBufferView(gpu.device, &info, nullptr, &v);
    return v;
}

// ================ Stream output ================

void Renderer::beginStreams() {
    ShaderCode* last = nullptr;
    for (Stage s : {Stage::Vertex, Stage::Domain, Stage::Geometry})
        if (auto c = stages_[int(s)].code.get()) last = c;
    if (!last || !last->info.streamOutput || !gpu.vk.CmdBeginTransformFeedbackEXT) return;
    VkBuffer counters[4] = {};
    VkDeviceSize counterOffsets[4] = {};
    uint32_t count = 0;
    for (uint32_t i = 0; i < 4; i++) {
        auto& s = streams_[i];
        VkBuffer buffer = s.buffer ? s.buffer->slice.buffer : zeros_;
        VkDeviceSize offset = s.buffer ? s.buffer->slice.offset + s.offset : 0;
        VkDeviceSize size = s.buffer ? s.buffer->desc.ByteWidth - std::min(s.offset, s.buffer->desc.ByteWidth) : 256;
        if (!s.buffer) continue;
        count = i + 1;
        gpu.vk.CmdBindTransformFeedbackBuffersEXT(commands_, i, 1, &buffer, &offset, &size);
        if (!s.fresh) {
            counters[i] = s.buffer->counter->slice.buffer;
            counterOffsets[i] = s.buffer->counter->slice.offset;
        }
    }
    if (!count) return;
    gpu.vk.CmdBeginTransformFeedbackEXT(commands_, 0, count, counters, counterOffsets);
    streaming_ = true;
}

void Renderer::endStreams() {
    if (!streaming_) return;
    VkBuffer counters[4] = {};
    VkDeviceSize offsets[4] = {};
    uint32_t count = 0;
    for (uint32_t i = 0; i < 4; i++) {
        auto& s = streams_[i];
        if (!s.buffer) continue;
        count = i + 1;
        counters[i] = s.buffer->counter->slice.buffer;
        offsets[i] = s.buffer->counter->slice.offset;
        s.fresh = false;
    }
    gpu.vk.CmdEndTransformFeedbackEXT(commands_, 0, count, counters, offsets);
    streaming_ = false;
}

// ================ Queries ================

// A query begins and ends in the middle of a pass: to begin a new pass for each would make a phone
// carry the whole picture to memory and back.
void Renderer::startQueries() {
    startCounts_ = false;
    for (auto& q : active_) {
        auto kind = q->kind();
        uint32_t stream = q->stream();
        if (std::any_of(counts_.begin(), counts_.end(), [&](auto& c) { return c.kind == kind && c.stream == stream; })) continue;
        if (kind == QueryPools::Stream && !gpu.vk.CmdBeginQueryIndexedEXT) continue;
        auto slot = queryPools_.take(kind);
        if (!slot) continue;
        if (kind == QueryPools::Stream) {
            gpu.vk.CmdBeginQueryIndexedEXT(commands_, slot->pool, slot->index, 0, stream);
        } else {
            bool precise = gpu.caps.features.occlusionQueryPrecise &&
                           std::any_of(active_.begin(), active_.end(), [&](auto& a) { return a->kind() == kind && a->precise(); });
            gpu.vk.CmdBeginQuery(commands_, slot->pool, slot->index, precise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
        }
        counts_.push_back({kind, stream, std::move(slot)});
    }
}

void Renderer::stopCount(size_t index) {
    Count c = std::move(counts_[index]);
    counts_.erase(counts_.begin() + ptrdiff_t(index));
    if (c.kind == QueryPools::Stream) gpu.vk.CmdEndQueryIndexedEXT(commands_, c.slot->pool, c.slot->index, c.stream);
    else gpu.vk.CmdEndQuery(commands_, c.slot->pool, c.slot->index);
    for (auto& q : active_) {
        if (q->kind() != c.kind || q->stream() != c.stream) continue;
        Guard guard(q->lock);
        q->slots.push_back(c.slot);
        q->submission = gpu.recording;
    }
    startCounts_ = true;
}

void Renderer::stopQueries() {
    while (!counts_.empty()) stopCount(counts_.size() - 1);
    startCounts_ = !active_.empty();
}

void Renderer::beginQuery(Query& query) {
    if (!query.spans()) return;
    for (size_t i = 0; i < counts_.size(); i++) {
        if (counts_[i].kind != query.kind() || counts_[i].stream != query.stream()) continue;
        stopCount(i);
        break;
    }
    {
        Guard guard(query.lock);
        query.slots.clear();
    }
    active_.push_back(&query);
    startCounts_ = true;
}

void Renderer::endQuery(Query& query) {
    if (query.spans()) {
        for (size_t i = 0; i < active_.size(); i++) {
            if (!(active_[i] == &query)) continue;
            for (size_t c = 0; c < counts_.size(); c++) {
                if (counts_[c].kind != query.kind() || counts_[c].stream != query.stream()) continue;
                stopCount(c);
                break;
            }
            active_.erase(active_.begin() + ptrdiff_t(i));
            startCounts_ = !active_.empty();
            break;
        }
    } else if (query.desc.Query == D3D11_QUERY_TIMESTAMP) {
        auto slot = queryPools_.take(QueryPools::Timestamp);
        if (slot) gpu.vk.CmdWriteTimestamp2(commands(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, slot->pool, slot->index);
        Guard guard(query.lock);
        query.slots.clear();
        if (slot) query.slots.push_back(std::move(slot));
    }
    {
        Guard guard(query.lock);
        // With nothing recorded since the last submission there is nothing to wait for but that one.
        query.submission = commands_ ? gpu.recording.load() : gpu.recording - 1;
    }
    query.done++;
}

// ================ Copies ================

void Renderer::betweenCopies(VkCommandBuffer c) {
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    b.srcAccessMask = b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount = 1;
    d.pMemoryBarriers = &b;
    gpu.vk.CmdPipelineBarrier2(c, &d);
}

void Renderer::updateBuffer(Buffer& buffer, uint32_t offset, uint32_t size, const Staging& from) {
    VkBufferCopy region = {from.offset, buffer.slice.offset + offset, size};
    // Not touched by this submission: it can be done before all of it, without leaving a pass.
    if (buffer.lastUse < gpu.recording && buffer.desc.Usage != D3D11_USAGE_STAGING) {
        gpu.early([&](VkCommandBuffer c) {
            if (buffer.earlyUse == gpu.recording) betweenCopies(c);
            gpu.vk.CmdCopyBuffer(c, from.buffer, buffer.slice.buffer, 1, &region);
        });
        buffer.earlyUse = gpu.recording;
        return;
    }
    VkCommandBuffer c = prepareTransfer({}, {&buffer});
    if (!c) return;
    gpu.vk.CmdCopyBuffer(c, from.buffer, buffer.slice.buffer, 1, &region);
}

void Renderer::updateImage(Image& image, const ImageRegion& to, const Staging& from, uint32_t rowPitch, uint32_t slicePitch) {
    need(image, Want::Exact);
    if (image.altered) return;
    VkBufferImageCopy copy = {};
    copy.bufferOffset = from.offset;
    copy.bufferRowLength = rowPitch / image.format.bytes * image.format.block;
    copy.bufferImageHeight = slicePitch / rowPitch * image.format.block;
    copy.imageSubresource = {image.copyAspects(), to.mip - image.dropped, to.layer, to.layers};
    copy.imageOffset = to.offset;
    copy.imageExtent = to.extent;
    if (image.lastUse < gpu.recording && !image.clearWaits) {
        gpu.early([&](VkCommandBuffer c) {
            // It may have been made, and filled, among the very same commands.
            betweenCopies(c);
            gpu.vk.CmdCopyBufferToImage(c, from.buffer, image.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
        });
        image.earlyUse = gpu.recording;
        image.version++;
        return;
    }
    VkCommandBuffer c = prepareTransfer({}, {&image});
    if (!c) return;
    gpu.vk.CmdCopyBufferToImage(c, from.buffer, image.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
}

void Renderer::copyBuffer(Buffer& to, uint32_t toOffset, Buffer& from, uint32_t fromOffset, uint32_t size) {
    if (!size) return;
    VkCommandBuffer c = prepareTransfer({&from}, {&to});
    if (!c) return;
    VkBufferCopy region = {from.slice.offset + fromOffset, to.slice.offset + toOffset, size};
    gpu.vk.CmdCopyBuffer(c, from.slice.buffer, to.slice.buffer, 1, &region);
}

void Renderer::copyImage(Image& to, uint32_t toMip, uint32_t toLayer, VkOffset3D at, Image& from, uint32_t fromMip, uint32_t fromLayer, VkOffset3D start,
                         VkExtent3D size) {
    if (toMip < to.dropped || fromMip < from.dropped) return;
    toMip -= to.dropped;
    fromMip -= from.dropped;
    VkCommandBuffer c = prepareTransfer({&from}, {&to});
    if (!c) return;
    auto& vk = gpu.vk;
    // A place in plain memory, as copies between it and images want it.
    auto plain = [](Image& i, uint32_t mip, uint32_t layer, VkOffset3D o) {
        auto& l = i.layouts[layer * i.desc.mips + mip];
        VkBufferImageCopy r = {};
        r.bufferOffset = l.offset + VkDeviceSize(o.z) * l.slicePitch + VkDeviceSize(o.y / i.format.block) * l.rowPitch + VkDeviceSize(o.x / i.format.block) * i.format.bytes;
        r.bufferRowLength = l.rowPitch / i.format.bytes * i.format.block;
        r.bufferImageHeight = l.slicePitch / l.rowPitch * i.format.block;
        return r;
    };
    if (from.plain && to.plain) {
        auto a = plain(from, fromMip, fromLayer, start), b = plain(to, toMip, toLayer, at);
        auto &la = from.layouts[fromLayer * from.desc.mips + fromMip], &lb = to.layouts[toLayer * to.desc.mips + toMip];
        uint32_t rows = (size.height + from.format.block - 1) / from.format.block, bytes = (size.width + from.format.block - 1) / from.format.block * from.format.bytes;
        std::vector<VkBufferCopy> regions;
        for (uint32_t z = 0; z < size.depth; z++)
            for (uint32_t y = 0; y < rows; y++)
                regions.push_back({a.bufferOffset + VkDeviceSize(z) * la.slicePitch + VkDeviceSize(y) * la.rowPitch,
                                   b.bufferOffset + VkDeviceSize(z) * lb.slicePitch + VkDeviceSize(y) * lb.rowPitch, bytes});
        vk.CmdCopyBuffer(c, from.plainBuffer, to.plainBuffer, uint32_t(regions.size()), regions.data());
        return;
    }
    if (from.plain || to.plain) {
        Image& image = from.plain ? to : from;
        VkBufferImageCopy r = from.plain ? plain(from, fromMip, fromLayer, start) : plain(to, toMip, toLayer, at);
        r.imageSubresource = {image.copyAspects(), from.plain ? toMip : fromMip, from.plain ? toLayer : fromLayer, 1};
        r.imageOffset = from.plain ? at : start;
        r.imageExtent = size;
        // A block counts as one texel of what has none.
        if (from.format.block == 4 && to.format.block == 1 && from.plain) r.imageExtent = {(size.width + 3) / 4, (size.height + 3) / 4, size.depth};
        if (from.plain) vk.CmdCopyBufferToImage(c, from.plainBuffer, to.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
        else vk.CmdCopyImageToBuffer(c, from.handle, VK_IMAGE_LAYOUT_GENERAL, to.plainBuffer, 1, &r);
        return;
    }
    if (from.format.aspects != to.format.aspects) {
        // Between depth and a colour of the same size, by way of plain memory.
        VkBuffer buffer;
        Memory memory;
        VkDeviceSize bytes = VkDeviceSize(size.width) * size.height * size.depth * std::max(from.format.bytes, to.format.bytes);
        if (!gpu.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, Use::Upload, buffer, memory)) return;
        VkBufferImageCopy r = {};
        r.imageSubresource = {from.copyAspects(), fromMip, fromLayer, 1};
        r.imageOffset = start;
        r.imageExtent = size;
        vk.CmdCopyImageToBuffer(c, from.handle, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &r);
        barrier();
        use(to, true);
        doneStages_ |= COPYING;
        r.imageSubresource = {to.copyAspects(), toMip, toLayer, 1};
        r.imageOffset = at;
        vk.CmdCopyBufferToImage(c, buffer, to.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
        gpu.later([gpu = &gpu, buffer, memory] {
            gpu->vk.DestroyBuffer(gpu->device, buffer, nullptr);
            gpu->release(memory);
        });
        return;
    }
    VkImageCopy r = {};
    r.srcSubresource = {from.format.aspects, fromMip, fromLayer, 1};
    r.srcOffset = start;
    r.dstSubresource = {to.format.aspects, toMip, toLayer, 1};
    r.dstOffset = at;
    r.extent = size;
    vk.CmdCopyImage(c, from.handle, VK_IMAGE_LAYOUT_GENERAL, to.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
}

void Renderer::copyCount(Buffer& to, uint32_t offset, Uav& from) {
    if (from.counter) copyBuffer(to, offset, *from.counter, 0, 4);
}

void Renderer::resolve(Image& to, uint32_t toMip, uint32_t toLayer, Image& from, uint32_t fromMip, uint32_t fromLayer, VkFormat) {
    VkCommandBuffer c = prepareTransfer({&from}, {&to});
    if (!c) return;
    VkImageResolve r = {};
    r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, fromMip, fromLayer, 1};
    r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, toMip, toLayer, 1};
    r.extent = from.extent(fromMip);
    gpu.vk.CmdResolveImage(c, from.handle, VK_IMAGE_LAYOUT_GENERAL, to.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
}

void Renderer::clearUav(Uav& view, const std::array<uint32_t, 4>& bits, bool fraction) {
    Resource& r = *view.View::resource;
    VkCommandBuffer c = prepareTransfer({}, {&r});
    if (!c) return;
    auto& f = view.View::format;
    if (Buffer* b = r.buffer()) {
        // One texel, as the format packs it.
        uint8_t texel[16] = {};
        uint32_t size = view.raw ? 4 : f.bytes;
        if (view.raw) {
            memcpy(texel, bits.data(), 4);
        } else {
            uint32_t channel = f.vk == VK_FORMAT_R32_UINT || f.vk == VK_FORMAT_R32_SINT || f.vk == VK_FORMAT_R32_SFLOAT || size == 16 || size == 12 ? 4
                               : f.vk >= VK_FORMAT_R16_UNORM && f.vk <= VK_FORMAT_R16G16B16A16_SFLOAT ? 2 : f.vk >= VK_FORMAT_R32_UINT && f.vk <= VK_FORMAT_R32G32B32A32_SFLOAT ? 4 : 1;
            for (uint32_t i = 0; i < size / channel; i++) {
                uint32_t v = bits[i];
                if (fraction && f.numbers == Format::Fraction && channel < 4) {
                    float x;
                    memcpy(&x, &v, 4);
                    if (channel == 2 && f.vk == VK_FORMAT_R16_SFLOAT + (size / 2 - 1) * 7) {
                        // Half precision, rounded toward zero.
                        uint32_t sign = v >> 16 & 0x8000;
                        int32_t exponent = int32_t(v >> 23 & 255) - 112;
                        v = exponent <= 0 ? sign : exponent >= 31 ? sign | 0x7C00 : sign | uint32_t(exponent) << 10 | (v >> 13 & 1023);
                    } else {
                        v = uint32_t(std::lround(std::clamp(x, 0.f, 1.f) * (channel == 2 ? 65535.f : 255.f)));
                    }
                } else if (fraction && f.numbers != Format::Fraction) {
                    float x;
                    memcpy(&x, &v, 4);
                    v = uint32_t(int32_t(x));
                }
                memcpy(texel + i * channel, &v, channel);
            }
        }
        VkDeviceSize start = b->slice.offset + view.start, bytes = view.bytes / 4 * 4;
        bool even = size <= 4 || (!memcmp(texel, texel + 4, 4) && (size < 12 || !memcmp(texel, texel + 8, size - 8)));
        if (even) {
            uint32_t word = 0;
            for (uint32_t i = 0; i < 4; i++) word |= uint32_t(texel[i % size]) << (i * 8);
            if (bytes) gpu.vk.CmdFillBuffer(c, b->slice.buffer, start, bytes, word);
            return;
        }
        Staging s = gpu.stage(view.bytes, 16);
        if (!s.buffer) return;
        for (VkDeviceSize i = 0; i + size <= view.bytes; i += size) memcpy(s.mapped + i, texel, size);
        VkBufferCopy region = {s.offset, start, view.bytes};
        gpu.vk.CmdCopyBuffer(c, s.buffer, b->slice.buffer, 1, &region);
        return;
    }
    Image& image = *r.image();
    VkClearColorValue value;
    memcpy(&value, bits.data(), 16);
    if (fraction && f.numbers != Format::Fraction)
        for (int i = 0; i < 4; i++) {
            float x;
            memcpy(&x, &bits[size_t(i)], 4);
            value.int32[i] = int32_t(x);
        }
    // The clear goes by the format of the image, not that of the view.
    if (!fraction && f.numbers != Format::Fraction && image.format.numbers == Format::Fraction) {
        if (image.format.bytes == 4 && image.format.vk == VK_FORMAT_R32_SFLOAT) {
            // The same bits either way.
        } else {
            for (int i = 0; i < 4; i++) value.float32[i] = float(bits[size_t(i)]) / (image.format.bytes == 4 ? 255.f : 65535.f);
        }
    }
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, view.mip, 1, view.layer, view.layers};
    gpu.vk.CmdClearColorImage(c, image.handle, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
}

void Renderer::blit(Image& to, uint32_t toMip, uint32_t toLayer, const VkOffset3D at[2], Image& from, uint32_t fromMip, uint32_t fromLayer, const VkOffset3D of[2],
                    bool smooth) {
    if (toMip < to.dropped || fromMip < from.dropped) return;
    VkCommandBuffer c = prepareTransfer({&from}, {&to});
    if (!c) return;
    VkImageBlit r = {};
    r.srcSubresource = {from.format.aspects, fromMip - from.dropped, fromLayer, 1};
    r.dstSubresource = {to.format.aspects, toMip - to.dropped, toLayer, 1};
    for (int i = 0; i < 2; i++) {
        r.srcOffsets[i] = of[i];
        r.dstOffsets[i] = at[i];
    }
    gpu.vk.CmdBlitImage(c, from.handle, VK_IMAGE_LAYOUT_GENERAL, to.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &r,
                        smooth && from.format.aspects == VK_IMAGE_ASPECT_COLOR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
}
void Renderer::generateMips(Srv& view) {
    if (!view.View::resource->image()) return;
    Image& image = *view.View::resource->image();
    if (image.format.block != 1 || image.depth) return;
    for (uint32_t i = 1; i < view.mips; i++) {
        VkCommandBuffer c = prepareTransfer({}, {&image});
        if (!c) return;
        auto from = image.extent(view.mip + i - 1), to = image.extent(view.mip + i);
        VkImageBlit r = {};
        r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, view.mip + i - 1, view.layer, view.layers};
        r.srcOffsets[1] = {int32_t(from.width), int32_t(from.height), int32_t(from.depth)};
        r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, view.mip + i, view.layer, view.layers};
        r.dstOffsets[1] = {int32_t(to.width), int32_t(to.height), int32_t(to.depth)};
        bool smooth = image.format.numbers == Format::Fraction;
        gpu.vk.CmdBlitImage(c, image.handle, VK_IMAGE_LAYOUT_GENERAL, image.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &r, smooth ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
}

}  // namespace gd
