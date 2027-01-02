#include "context.h"
#include "fence.h"

#include "log.h"
#include "meter.h"

#include <algorithm>

namespace gd {
namespace {

// Memory the processor sees is waited for before it is read or written over.
bool plainMemory(Resource& r) { return r.buffer() ? r.buffer()->desc.Usage == D3D11_USAGE_STAGING : r.image()->plain; }

Buffer* own(ID3D11Buffer* p) { return static_cast<Buffer*>(p); }
Srv* own(ID3D11ShaderResourceView* p) { return static_cast<Srv*>(static_cast<ID3D11ShaderResourceView1*>(p)); }
Uav* own(ID3D11UnorderedAccessView* p) { return static_cast<Uav*>(static_cast<ID3D11UnorderedAccessView1*>(p)); }
Rtv* own(ID3D11RenderTargetView* p) { return static_cast<Rtv*>(static_cast<ID3D11RenderTargetView1*>(p)); }
Dsv* own(ID3D11DepthStencilView* p) { return static_cast<Dsv*>(p); }
SamplerState* own(ID3D11SamplerState* p) { return static_cast<SamplerState*>(p); }
BlendState* own(ID3D11BlendState* p) { return static_cast<BlendState*>(static_cast<ID3D11BlendState1*>(p)); }
RasterState* own(ID3D11RasterizerState* p) { return static_cast<RasterState*>(static_cast<ID3D11RasterizerState2*>(p)); }
DepthState* own(ID3D11DepthStencilState* p) { return static_cast<DepthState*>(p); }
InputLayout* own(ID3D11InputLayout* p) { return static_cast<InputLayout*>(p); }
Query* own(ID3D11Asynchronous* p) { return static_cast<Query*>(static_cast<ID3D11Query1*>(p)); }

// Memory that is not kept in step by itself has to be told when it changes hands.
void hand(Gpu& gpu, bool toProcessor, const Memory& m, VkDeviceSize offset, VkDeviceSize size) {
    VkDeviceSize atom = gpu.caps.properties.limits.nonCoherentAtomSize;
    VkDeviceSize start = offset / atom * atom;
    VkMappedMemoryRange range = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, m.memory, start, alignUp(offset + size - start, atom)};
    if (toProcessor) gpu.vk.InvalidateMappedMemoryRanges(gpu.device, 1, &range);
    else gpu.vk.FlushMappedMemoryRanges(gpu.device, 1, &range);
}
void hand(Resource& r, bool toProcessor, uint32_t subresource) {
    if (Buffer* b = r.buffer()) {
        if (b->coherent) return;
        Memory m;
        m.memory = b->front.memory;
        hand(r.gpu, toProcessor, m, b->front.offset, b->desc.ByteWidth);
    } else if (Image* i = r.image(); !i->memory.coherent) {
        hand(r.gpu, toProcessor, i->memory, i->memory.offset + i->layouts[subresource].offset, i->layouts[subresource].size);
    }
}

}  // namespace

Context::Context(Device* device, bool deferred, UINT flags) : Child(device), device_(*device), gpu_(device->gpu()), deferred_(deferred), flags_(flags) {
    chunk_ = std::make_unique<CommandChunk>();
}

HRESULT Context::QueryInterface(REFIID iid, void** out) {
    if (!out) return E_POINTER;
    if (iid == __uuidof(ID3DUserDefinedAnnotation)) {
        *out = static_cast<ID3DUserDefinedAnnotation*>(&annotation_);
        AddRef();
        return S_OK;
    }
    if (iid == __uuidof(ID3D11Multithread)) return device_.QueryInterface(iid, out);
    return answer<ID3D11DeviceContext4, ID3D11DeviceContext3, ID3D11DeviceContext2, ID3D11DeviceContext1, ID3D11DeviceContext, ID3D11DeviceChild>(this, iid, out);
}

// ================ Passing commands on ================

void Context::nextChunk() {
    if (deferred_) {
        recorded_.push_back(std::move(chunk_));
        chunk_ = std::make_unique<CommandChunk>();
    } else {
        device_.queue().send(std::move(chunk_));
        chunk_ = device_.queue().fresh();
    }
}

uint64_t Context::send() {
    if (chunk_->used()) nextChunk();
    return device_.queue().lastSent();
}

// A game that loads may hand over hundreds of megabytes without a picture in between: then what was handed
// over is submitted here, in the same order as it would go out later.
void Context::makeRoom(VkDeviceSize more) {
    if (deferred_) return;
    const bool due = gpu_.due(more), full = gpu_.full(more);
    if (!due && !(full && gpu_.awaitable())) return;
    if (due) gpu_.asked();
    // What came before is carried out and let go of first, so that the submission frees all of it.
    send();
    emit([due, more](Renderer& to) { to.makeRoom(due, more); });
    const uint64_t ticket = send();
    if (!full) return;
    const meter::Span span(meter::Asked);
    device_.queue().wait(ticket);
}

void Context::touch(Resource& r) {
    if (!plainMemory(r)) return;
    if (deferred_) read_.push_back(&r);
    else r.lastCommand = device_.queue().lastSent() + 1;
}

bool Context::settle(Resource& r, bool wait) {
    auto& queue = device_.queue();
    if (r.lastCommand > queue.lastSent()) send();
    if (!queue.finished(r.lastCommand)) {
        if (!wait) return false;
        const meter::Span span(meter::Asked);
        queue.wait(r.lastCommand);
    }
    if (r.lastUse <= gpu_.completed()) return true;
    if (r.lastUse >= gpu_.recording) {
        emit([](Renderer& to) { to.flush(meter::Questions); });
        uint64_t ticket = send();
        if (!wait) return false;
        const meter::Span span(meter::Asked);
        queue.wait(ticket);
    }
    if (!wait) return false;
    const meter::Span span(meter::Asked);
    return gpu_.wait(r.lastUse);
}

// Without memory for another place the old one is written again, once the chip is done with all it was given.
Slice Context::place(Buffer& buffer) {
    Slice s = buffer.fresh();
    if (s.mapped) return s;
    GD_LOG_SOME("no memory for new contents of a buffer: waiting for the chip");
    emit([](Renderer& to) { to.flush(meter::Questions); });
    device_.queue().wait(send());
    gpu_.wait(gpu_.recording - 1);
    s = buffer.fresh();
    return s.mapped ? s : buffer.front;
}

// What a list brings for a buffer, as it is carried out.
template <class Bytes>
static void renameTo(Renderer& to, Buffer& buffer, const Bytes& bytes) {
    Slice s = buffer.fresh();
    if (!s.mapped) {
        GD_LOG_SOME("no memory for new contents of a buffer: waiting for the chip");
        to.flush(meter::Questions);
        to.gpu.wait(to.gpu.recording - 1);
        s = buffer.slice;
    }
    memcpy(s.mapped, bytes.data(), bytes.size());
    to.rename(buffer, s, true);
}

// ================ Shaders and what they read ================

void Context::setConstants(Stage stage, UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* first, const UINT* size) {
    auto entered = enter();
    if (start >= 14) return;
    count = std::min(count, 14 - start);
    auto& s = now_.stages[int(stage)];
    for (UINT i = 0; i < count; i++) {
        Constants c;
        if (buffers && buffers[i]) {
            c.buffer = own(buffers[i]);
            if (first && size) {
                c.first = first[i];
                c.count = size[i];
            }
        }
        auto& known = s.constants[start + i];
        if (known == c) continue;
        known = c;
        emit([stage, slot = start + i, c = std::move(c)](Renderer& r) { r.setConstants(stage, slot, c); });
    }
}

void Context::getConstants(Stage stage, UINT start, UINT count, ID3D11Buffer** buffers, UINT* first, UINT* size) {
    for (UINT i = 0; i < count; i++) {
        Constants none;
        auto& c = start + i < 14 ? now_.stages[int(stage)].constants[start + i] : none;
        if (buffers) buffers[i] = referenced<ID3D11Buffer>(c.buffer.get());
        if (first) first[i] = c.first;
        if (size) size[i] = c.count;
    }
}

bool Context::writtenNow(const View& read) const {
    if (!(read.resource->bind & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS))) return false;
    for (auto& c : now_.colors)
        if (c && c->overlaps(read)) return true;
    if (now_.depth && !now_.depth->readOnly && now_.depth->overlaps(read)) return true;
    if (read.resource->bind & D3D11_BIND_UNORDERED_ACCESS)
        for (int set = 0; set < 2; set++)
            for (uint64_t left = now_.uavsSet[set]; left; left &= left - 1)
                if (now_.uavs[set][__builtin_ctzll(left)]->overlaps(read)) return true;
    return false;
}

void Context::unbindReads(const View& written) {
    if (!(written.resource->bind & D3D11_BIND_SHADER_RESOURCE)) return;
    for (uint32_t stage = 0; stage < STAGES; stage++) {
        auto& s = now_.stages[stage];
        for (uint32_t slot = 0; slot < s.viewsEnd; slot++) {
            if (!s.views[slot] || !s.views[slot]->overlaps(written)) continue;
            s.views[slot] = nullptr;
            emit([stage, slot](Renderer& r) { r.setView(Stage(stage), slot, nullptr); });
        }
    }
}

void Context::setViews(Stage stage, UINT start, UINT count, ID3D11ShaderResourceView* const* views) {
    auto entered = enter();
    if (start >= 128) return;
    count = std::min(count, 128 - start);
    auto& s = now_.stages[int(stage)];
    for (UINT i = 0; i < count; i++) {
        Srv* view = views && views[i] ? own(views[i]) : nullptr;
        uint32_t slot = start + i;
        if (s.views[slot] == view) continue;
        if (view && writtenNow(*view)) {
            view = nullptr;
            if (!s.views[slot]) continue;
        }
        s.views[slot] = view;
        if (view) s.viewsEnd = std::max(s.viewsEnd, slot + 1);
        emit([stage, slot, view = Ref<Srv>(view)](Renderer& r) { r.setView(stage, slot, view.get()); });
    }
}

void Context::setSamplers(Stage stage, UINT start, UINT count, ID3D11SamplerState* const* samplers) {
    auto entered = enter();
    if (start >= 16) return;
    count = std::min(count, 16 - start);
    auto& s = now_.stages[int(stage)];
    for (UINT i = 0; i < count; i++) {
        SamplerState* sampler = samplers && samplers[i] ? own(samplers[i]) : nullptr;
        if (s.samplers[start + i] == sampler) continue;
        s.samplers[start + i] = sampler;
        emit([stage, slot = start + i, sampler = Ref<SamplerState>(sampler)](Renderer& r) { r.setSampler(stage, slot, sampler.get()); });
    }
}

void Context::setShader(Stage stage, Counted* held, ID3D11DeviceChild* shader, ShaderCode* code) {
    auto entered = enter();
    auto& s = now_.stages[int(stage)];
    if (s.shader == shader) return;
    s.shaderHeld = held;
    s.shader = shader;
    emit([stage, code = Ref<ShaderCode>(code)](Renderer& r) { r.setShader(stage, code.get()); });
}

namespace {

template <class Interface>
void getShader(ID3D11DeviceChild* shader, Interface** out, UINT* instances) {
    if (out) *out = referenced(static_cast<Interface*>(shader));
    if (instances) *instances = 0;
}

template <class Known, class Interface>
void getAll(const Known* known, uint32_t most, UINT start, UINT count, Interface** out) {
    if (!out) return;
    for (UINT i = 0; i < count; i++) out[i] = start + i < most ? referenced<Interface>(known[start + i].get()) : nullptr;
}

}  // namespace

#define GD_STAGE(X, Kind)                                                                                                                            \
    void Context::X##SetConstantBuffers(UINT start, UINT count, ID3D11Buffer* const* buffers) { setConstants(Stage::Kind, start, count, buffers, nullptr, nullptr); } \
    void Context::X##SetConstantBuffers1(UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* first, const UINT* size) {                \
        setConstants(Stage::Kind, start, count, buffers, first, size);                                                                               \
    }                                                                                                                                                \
    void Context::X##GetConstantBuffers(UINT start, UINT count, ID3D11Buffer** buffers) { getConstants(Stage::Kind, start, count, buffers, nullptr, nullptr); } \
    void Context::X##GetConstantBuffers1(UINT start, UINT count, ID3D11Buffer** buffers, UINT* first, UINT* size) {                                  \
        getConstants(Stage::Kind, start, count, buffers, first, size);                                                                               \
    }                                                                                                                                                \
    void Context::X##SetShaderResources(UINT start, UINT count, ID3D11ShaderResourceView* const* views) { setViews(Stage::Kind, start, count, views); } \
    void Context::X##GetShaderResources(UINT start, UINT count, ID3D11ShaderResourceView** views) {                                                  \
        getAll(now_.stages[int(Stage::Kind)].views, 128, start, count, views);                                                                       \
    }                                                                                                                                                \
    void Context::X##SetSamplers(UINT start, UINT count, ID3D11SamplerState* const* samplers) { setSamplers(Stage::Kind, start, count, samplers); }  \
    void Context::X##GetSamplers(UINT start, UINT count, ID3D11SamplerState** samplers) {                                                            \
        getAll(now_.stages[int(Stage::Kind)].samplers, 16, start, count, samplers);                                                                  \
    }                                                                                                                                                \
    void Context::X##SetShader(ID3D11##Kind##Shader* shader, ID3D11ClassInstance* const*, UINT) {                                                    \
        auto s = static_cast<Shader<ID3D11##Kind##Shader>*>(shader);                                                                                 \
        setShader(Stage::Kind, s, shader, s ? s->code.get() : nullptr);                                                                              \
    }                                                                                                                                                \
    void Context::X##GetShader(ID3D11##Kind##Shader** shader, ID3D11ClassInstance**, UINT* instances) {                                              \
        getShader(now_.stages[int(Stage::Kind)].shader, shader, instances);                                                                          \
    }
GD_STAGE(VS, Vertex)
GD_STAGE(PS, Pixel)
GD_STAGE(GS, Geometry)
GD_STAGE(HS, Hull)
GD_STAGE(DS, Domain)
GD_STAGE(CS, Compute)
#undef GD_STAGE

// ================ Vertices ================

void Context::IASetInputLayout(ID3D11InputLayout* given) {
    auto entered = enter();
    InputLayout* layout = given ? own(given) : nullptr;
    if (now_.layout == layout) return;
    now_.layout = layout;
    emit([layout = Ref<InputLayout>(layout)](Renderer& r) { r.setLayout(layout.get()); });
}

void Context::IASetVertexBuffers(UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* strides, const UINT* offsets) {
    auto entered = enter();
    if (start >= 32) return;
    count = std::min(count, 32 - start);
    for (UINT i = 0; i < count; i++) {
        VertexBuffer v;
        if (buffers && buffers[i]) v = {own(buffers[i]), strides ? strides[i] : 0, offsets ? offsets[i] : 0};
        auto& known = now_.vertexBuffers[start + i];
        if (known == v) continue;
        known = v;
        emit([slot = start + i, v = std::move(v)](Renderer& r) { r.setVertexBuffer(slot, v); });
    }
}

void Context::IASetIndexBuffer(ID3D11Buffer* given, DXGI_FORMAT format, UINT offset) {
    auto entered = enter();
    Buffer* buffer = given ? own(given) : nullptr;
    if (now_.indexBuffer == buffer && now_.indexFormat == format && now_.indexOffset == offset) return;
    now_.indexBuffer = buffer;
    now_.indexFormat = format;
    now_.indexOffset = offset;
    VkIndexType type = format == DXGI_FORMAT_R16_UINT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    emit([buffer = Ref<Buffer>(buffer), type, offset](Renderer& r) { r.setIndexBuffer(buffer, type, offset); });
}

void Context::IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY topology) {
    auto entered = enter();
    if (now_.topology == topology) return;
    now_.topology = topology;
    emit([topology](Renderer& r) { r.setTopology(topology); });
}

void Context::IAGetInputLayout(ID3D11InputLayout** out) { *out = referenced<ID3D11InputLayout>(now_.layout.get()); }
void Context::IAGetVertexBuffers(UINT start, UINT count, ID3D11Buffer** buffers, UINT* strides, UINT* offsets) {
    for (UINT i = 0; i < count; i++) {
        VertexBuffer none;
        auto& v = start + i < 32 ? now_.vertexBuffers[start + i] : none;
        if (buffers) buffers[i] = referenced<ID3D11Buffer>(v.buffer.get());
        if (strides) strides[i] = v.stride;
        if (offsets) offsets[i] = v.offset;
    }
}
void Context::IAGetIndexBuffer(ID3D11Buffer** buffer, DXGI_FORMAT* format, UINT* offset) {
    if (buffer) *buffer = referenced<ID3D11Buffer>(now_.indexBuffer.get());
    if (format) *format = now_.indexFormat;
    if (offset) *offset = now_.indexOffset;
}

void Context::SOSetTargets(UINT count, ID3D11Buffer* const* buffers, const UINT* offsets) {
    auto entered = enter();
    for (UINT i = 0; i < 4; i++) {
        Buffer* buffer = i < count && buffers && buffers[i] ? own(buffers[i]) : nullptr;
        if (!buffer && !now_.streams[i]) continue;
        now_.streams[i] = buffer;
        emit([i, buffer = Ref<Buffer>(buffer), offset = i < count && offsets ? offsets[i] : 0](Renderer& r) { r.setStreamTarget(i, buffer, offset); });
    }
}
void Context::SOGetTargets(UINT count, ID3D11Buffer** buffers) { getAll(now_.streams, 4, 0, count, buffers); }

// ================ Where to and how ================

void Context::setTargets(const std::array<Ref<Rtv>, 8>& colors, Dsv* depth) {
    bool same = now_.depth == depth;
    for (size_t i = 0; i < 8; i++) same &= now_.colors[i] == colors[i].get();
    if (same) return;
    now_.colors = colors;
    now_.depth = depth;
    for (auto& c : colors)
        if (c) unbindReads(*c);
    if (depth && !depth->readOnly) unbindReads(*depth);
    emit([colors, depth = Ref<Dsv>(depth)](Renderer& r) { r.setTargets(colors, depth); });
}

void Context::setUav(bool compute, uint32_t slot, Uav* view, uint32_t count) {
    auto& known = now_.uavs[compute][slot];
    bool counts = view && view->counter && count != ~0u;
    if (known == view && !counts) return;
    known = view;
    if (view) {
        now_.uavsSet[compute] |= uint64_t(1) << slot;
        unbindReads(*view);
    } else {
        now_.uavsSet[compute] &= ~(uint64_t(1) << slot);
    }
    emit([compute, slot, view = Ref<Uav>(view), count](Renderer& r) { r.setUav(compute, slot, view.get(), count); });
}

void Context::OMSetRenderTargets(UINT count, ID3D11RenderTargetView* const* colors, ID3D11DepthStencilView* depth) {
    OMSetRenderTargetsAndUnorderedAccessViews(count, colors, depth, 0, 0, nullptr, nullptr);
}

void Context::OMSetRenderTargetsAndUnorderedAccessViews(UINT count, ID3D11RenderTargetView* const* colors, ID3D11DepthStencilView* depth, UINT start, UINT uavCount,
                                                        ID3D11UnorderedAccessView* const* uavs, const UINT* counts) {
    auto entered = enter();
    if (count != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
        std::array<Ref<Rtv>, 8> views;
        for (UINT i = 0; i < std::min(count, 8u); i++)
            if (colors && colors[i]) views[i] = own(colors[i]);
        setTargets(views, depth ? own(depth) : nullptr);
    }
    if (uavCount == D3D11_KEEP_UNORDERED_ACCESS_VIEWS) return;
    // Those outside of what is named are let go of.
    for (uint64_t left = now_.uavsSet[0]; left; left &= left - 1) {
        uint32_t slot = uint32_t(__builtin_ctzll(left));
        if (slot < start || slot >= start + uavCount) setUav(false, slot, nullptr, ~0u);
    }
    for (UINT i = 0; i < uavCount && start + i < 64; i++) setUav(false, start + i, uavs && uavs[i] ? own(uavs[i]) : nullptr, counts ? counts[i] : ~0u);
}

void Context::CSSetUnorderedAccessViews(UINT start, UINT count, ID3D11UnorderedAccessView* const* uavs, const UINT* counts) {
    auto entered = enter();
    for (UINT i = 0; i < count && start + i < 64; i++) setUav(true, start + i, uavs && uavs[i] ? own(uavs[i]) : nullptr, counts ? counts[i] : ~0u);
}

void Context::OMSetBlendState(ID3D11BlendState* given, const FLOAT factor[4], UINT mask) {
    auto entered = enter();
    BlendState* state = given ? own(given) : nullptr;
    std::array<float, 4> f = {1, 1, 1, 1};
    if (factor) std::copy_n(factor, 4, f.begin());
    if (now_.blend == state && now_.factor == f && now_.sampleMask == mask) return;
    now_.blend = state;
    now_.factor = f;
    now_.sampleMask = mask;
    emit([state = Ref<BlendState>(state), f, mask](Renderer& r) { r.setBlend(state.get(), f, mask); });
}

void Context::OMSetDepthStencilState(ID3D11DepthStencilState* given, UINT reference) {
    auto entered = enter();
    DepthState* state = given ? own(given) : nullptr;
    if (now_.depthState == state && now_.stencilReference == reference) return;
    now_.depthState = state;
    now_.stencilReference = reference;
    emit([state = Ref<DepthState>(state), reference](Renderer& r) { r.setDepth(state.get(), reference); });
}

void Context::RSSetState(ID3D11RasterizerState* given) {
    auto entered = enter();
    RasterState* state = given ? own(given) : nullptr;
    if (now_.raster == state) return;
    now_.raster = state;
    emit([state = Ref<RasterState>(state)](Renderer& r) { r.setRaster(state.get()); });
}

void Context::RSSetViewports(UINT count, const D3D11_VIEWPORT* viewports) {
    auto entered = enter();
    if (count > 16 || (count && !viewports)) return;
    if (now_.viewportCount == count && !memcmp(now_.viewports.data(), viewports, count * sizeof *viewports)) return;
    now_.viewportCount = count;
    std::copy_n(viewports, count, now_.viewports.begin());
    emit([count, all = now_.viewports](Renderer& r) { r.setViewports(count, all); });
}

void Context::RSSetScissorRects(UINT count, const D3D11_RECT* rects) {
    auto entered = enter();
    if (count > 16 || (count && !rects)) return;
    if (now_.scissorCount == count && !memcmp(now_.scissors.data(), rects, count * sizeof *rects)) return;
    now_.scissorCount = count;
    std::copy_n(rects, count, now_.scissors.begin());
    emit([count, all = now_.scissors](Renderer& r) { r.setScissors(count, all); });
}

void Context::OMGetRenderTargets(UINT count, ID3D11RenderTargetView** colors, ID3D11DepthStencilView** depth) {
    getAll(now_.colors.data(), 8, 0, count, colors);
    if (depth) *depth = referenced<ID3D11DepthStencilView>(now_.depth.get());
}
void Context::OMGetRenderTargetsAndUnorderedAccessViews(UINT count, ID3D11RenderTargetView** colors, ID3D11DepthStencilView** depth, UINT start, UINT uavCount,
                                                        ID3D11UnorderedAccessView** uavs) {
    OMGetRenderTargets(count, colors, depth);
    getAll(now_.uavs[0], 64, start, uavCount, uavs);
}
void Context::CSGetUnorderedAccessViews(UINT start, UINT count, ID3D11UnorderedAccessView** uavs) { getAll(now_.uavs[1], 64, start, count, uavs); }
void Context::OMGetBlendState(ID3D11BlendState** state, FLOAT factor[4], UINT* mask) {
    if (state) *state = referenced<ID3D11BlendState>(now_.blend.get());
    if (factor) std::copy(now_.factor.begin(), now_.factor.end(), factor);
    if (mask) *mask = now_.sampleMask;
}
void Context::OMGetDepthStencilState(ID3D11DepthStencilState** state, UINT* reference) {
    if (state) *state = referenced<ID3D11DepthStencilState>(now_.depthState.get());
    if (reference) *reference = now_.stencilReference;
}
void Context::RSGetState(ID3D11RasterizerState** state) { *state = referenced<ID3D11RasterizerState>(now_.raster.get()); }
void Context::RSGetViewports(UINT* count, D3D11_VIEWPORT* viewports) {
    if (viewports)
        for (UINT i = 0; i < *count; i++) viewports[i] = i < now_.viewportCount ? now_.viewports[i] : D3D11_VIEWPORT{};
    else *count = now_.viewportCount;
}
void Context::RSGetScissorRects(UINT* count, D3D11_RECT* rects) {
    if (rects)
        for (UINT i = 0; i < *count; i++) rects[i] = i < now_.scissorCount ? now_.scissors[i] : D3D11_RECT{};
    else *count = now_.scissorCount;
}

// ================ Drawing ================

void Context::Draw(UINT vertices, UINT start) { DrawInstanced(vertices, 1, start, 0); }
void Context::DrawIndexed(UINT indices, UINT start, INT base) { DrawIndexedInstanced(indices, 1, start, base, 0); }
void Context::DrawInstanced(UINT vertices, UINT instances, UINT start, UINT firstInstance) {
    auto entered = enter();
    emit([=](Renderer& r) { if (!r.skipped()) r.draw(vertices, instances, start, firstInstance); });
}
void Context::DrawIndexedInstanced(UINT indices, UINT instances, UINT start, INT base, UINT firstInstance) {
    auto entered = enter();
    emit([=](Renderer& r) { if (!r.skipped()) r.drawIndexed(indices, instances, start, base, firstInstance); });
}
void Context::DrawInstancedIndirect(ID3D11Buffer* arguments, UINT offset) {
    if (!arguments) return;
    auto entered = enter();
    emit([b = Ref<Buffer>(own(arguments)), offset](Renderer& r) { if (!r.skipped()) r.drawIndirect(*b, offset, false); });
}
void Context::DrawIndexedInstancedIndirect(ID3D11Buffer* arguments, UINT offset) {
    if (!arguments) return;
    auto entered = enter();
    emit([b = Ref<Buffer>(own(arguments)), offset](Renderer& r) { if (!r.skipped()) r.drawIndirect(*b, offset, true); });
}
void Context::DrawAuto() {
    auto entered = enter();
    emit([](Renderer& r) { if (!r.skipped()) r.drawAuto(); });
}
void Context::Dispatch(UINT x, UINT y, UINT z) {
    auto entered = enter();
    emit([=](Renderer& r) { if (!r.skipped()) r.dispatch(x, y, z); });
}
void Context::DispatchIndirect(ID3D11Buffer* arguments, UINT offset) {
    if (!arguments) return;
    auto entered = enter();
    emit([b = Ref<Buffer>(own(arguments)), offset](Renderer& r) { if (!r.skipped()) r.dispatchIndirect(*b, offset); });
}

// ================ Memory ================

HRESULT Context::Map(ID3D11Resource* resource, UINT subresource, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* out) {
    Resource* r = resourceOf(resource);
    if (!r) return E_INVALIDARG;
    auto entered = enter();
    if (out) *out = {};
    bool wait = !(flags & D3D11_MAP_FLAG_DO_NOT_WAIT);

    if (Buffer* b = r->buffer()) {
        if (subresource) return E_INVALIDARG;
        void* data = nullptr;
        if (deferred_) {
            if (type != D3D11_MAP_WRITE_DISCARD && type != D3D11_MAP_WRITE_NO_OVERWRITE) return E_INVALIDARG;
            auto known = std::find_if(mappings_.begin(), mappings_.end(), [&](auto& m) { return m.resource == r; });
            if (type == D3D11_MAP_WRITE_DISCARD) {
                // The list may be carried out more than once, each time with the same contents.
                auto bytes = std::make_shared<std::vector<uint8_t, GameMemory<uint8_t>>>(b->desc.ByteWidth);
                if (known == mappings_.end()) known = mappings_.insert(mappings_.end(), Mapping{r, 0, {}, {}});
                known->bytes = bytes;
                emit([b = Ref<Buffer>(b), bytes](Renderer& to) { renameTo(to, *b, *bytes); });
            } else if (known == mappings_.end()) {
                return D3D11_ERROR_DEFERRED_CONTEXT_MAP_WITHOUT_INITIAL_DISCARD;
            }
            data = known->bytes->data();
        } else if (type == D3D11_MAP_WRITE_DISCARD) {
            if (b->desc.Usage != D3D11_USAGE_DYNAMIC) return E_INVALIDARG;
            Slice s = place(*b);
            b->front = s;
            emit([b = Ref<Buffer>(b), s](Renderer& to) { to.rename(*b, s); });
            data = s.mapped;
        } else {
            if (type != D3D11_MAP_WRITE_NO_OVERWRITE) {
                if (b->desc.Usage != D3D11_USAGE_STAGING) return E_INVALIDARG;
                if (!settle(*r, wait)) return gpu_.lost ? DXGI_ERROR_DEVICE_REMOVED : DXGI_ERROR_WAS_STILL_DRAWING;
                hand(*r, true, 0);
            }
            data = b->front.mapped;
        }
        if (out) *out = {data, b->desc.ByteWidth, b->desc.ByteWidth};
        return S_OK;
    }

    Image& i = *r->image();
    if (subresource >= i.subresources()) return E_INVALIDARG;
    if (i.plain) {
        if (deferred_ || type == D3D11_MAP_WRITE_DISCARD) return E_INVALIDARG;
        if (type != D3D11_MAP_WRITE_NO_OVERWRITE && !settle(*r, wait)) return gpu_.lost ? DXGI_ERROR_DEVICE_REMOVED : DXGI_ERROR_WAS_STILL_DRAWING;
        hand(*r, true, subresource);
        auto& l = i.layouts[subresource];
        if (out) *out = {i.memory.mapped + l.offset, l.rowPitch, i.chroma ? UINT(l.size) : l.slicePitch};
        return S_OK;
    }
    if (i.desc.usage != D3D11_USAGE_DYNAMIC || (type != D3D11_MAP_WRITE_DISCARD && type != D3D11_MAP_WRITE_NO_OVERWRITE)) return E_INVALIDARG;
    auto known = std::find_if(mappings_.begin(), mappings_.end(), [&](auto& m) { return m.resource == r && m.subresource == subresource; });
    SubresourceLayout l = i.packed(subresource % i.desc.mips);
    if (known == mappings_.end()) {
        makeRoom(l.size);
        Staging staging = gpu_.stage(l.size, Image::alignment(i.format));
        if (!staging.buffer) return E_OUTOFMEMORY;
        known = mappings_.insert(mappings_.end(), Mapping{r, subresource, std::move(staging), {}});
    }
    if (out) *out = {known->staging.mapped, l.rowPitch, i.chroma ? UINT(l.size) : l.slicePitch};
    return S_OK;
}

void Context::Unmap(ID3D11Resource* resource, UINT subresource) {
    Resource* r = resourceOf(resource);
    if (!r) return;
    auto entered = enter();
    if (r->buffer() || r->image()->plain) {
        if (!deferred_) hand(*r, false, subresource);
        return;
    }
    Image& i = *r->image();
    auto known = std::find_if(mappings_.begin(), mappings_.end(), [&](auto& m) { return m.resource == r && m.subresource == subresource; });
    if (known == mappings_.end()) return;
    uint32_t mip = subresource % i.desc.mips;
    SubresourceLayout l = i.packed(mip);
    ImageRegion region = {mip, subresource / i.desc.mips, 1, {}, i.extent(mip)};
    if (i.chroma) {
        Staging behind = known->staging;
        behind.offset += l.slicePitch;
        ImageRegion half = region;
        half.extent = i.chroma->extent(mip);
        emit([image = i.chroma, half, behind, l](Renderer& to) { to.updateImage(*image, half, behind, l.rowPitch, l.rowPitch * half.extent.height); });
    }
    emit([image = Ref<Image>(&i), region, staging = std::move(known->staging), l](Renderer& to) { to.updateImage(*image, region, staging, l.rowPitch, l.slicePitch); });
    mappings_.erase(known);
}

void Context::replaceBuffer(Buffer& buffer, const void* data) {
    uint32_t size = buffer.desc.ByteWidth;
    if (deferred_) {
        auto bytes = std::make_shared<std::vector<uint8_t>>(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        emit([b = Ref<Buffer>(&buffer), bytes](Renderer& r) { renameTo(r, *b, *bytes); });
        return;
    }
    Slice s = place(buffer);
    memcpy(s.mapped, data, size);
    buffer.front = s;
    buffer.tell(0, size);
    emit([b = Ref<Buffer>(&buffer), s](Renderer& r) { r.rename(*b, s); });
}

void Context::UpdateSubresource1(ID3D11Resource* resource, UINT subresource, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT slicePitch, UINT) {
    Resource* r = resourceOf(resource);
    if (!r || !data) return;
    if (box && (box->left >= box->right || box->top >= box->bottom || box->front >= box->back)) return;
    auto entered = enter();
    if (Buffer* b = r->buffer()) {
        if (subresource) return;
        uint32_t start = box ? box->left : 0, end = box ? std::min(box->right, b->desc.ByteWidth) : b->desc.ByteWidth;
        if (start >= end) return;
        if (!start && end == b->desc.ByteWidth && b->renames() && !now_.predicate) return replaceBuffer(*b, data);
        makeRoom(end - start);
        Staging s = gpu_.stage(end - start, 16);
        if (!s.buffer) return;
        memcpy(s.mapped, data, end - start);
        emit([b = Ref<Buffer>(b), start, size = end - start, s = std::move(s)](Renderer& to) { if (!to.skipped()) to.updateBuffer(*b, start, size, s); });
        touch(*r);
        return;
    }
    Image& i = *r->image();
    if (subresource >= i.subresources() || i.desc.samples > 1) return;
    uint32_t mip = subresource % i.desc.mips, layer = subresource / i.desc.mips;
    if (mip < i.dropped) return;
    VkExtent3D whole = i.extent(mip);
    ImageRegion region = {mip, layer, 1, {}, whole};
    if (box) {
        if (box->left >= whole.width || box->top >= whole.height || box->front >= whole.depth) return;
        region.offset = {int32_t(box->left), int32_t(box->top), int32_t(box->front)};
        region.extent = {std::min(box->right, whole.width) - box->left, std::min(box->bottom, whole.height) - box->top, std::min(box->back, whole.depth) - box->front};
    }
    if (i.plain) {
        if (deferred_) {
            GD_LOG_SOME("an update of a staging texture in a deferred context");
            return;
        }
        settle(*r, true);
    }
    updateRegion(i, subresource, region, data, rowPitch, slicePitch);
    if (i.chroma) {
        ImageRegion half = region;
        half.offset = {region.offset.x / 2, region.offset.y / 2, 0};
        half.extent = {region.extent.width / 2, region.extent.height / 2, 1};
        auto behind = static_cast<const uint8_t*>(data) + size_t(rowPitch) * region.extent.height;
        if (half.extent.width && half.extent.height) updateRegion(*i.chroma, subresource, half, behind, rowPitch, 0);
    }
    if (i.plain) hand(*r, false, subresource);
}

void Context::updateRegion(Image& i, uint32_t subresource, const ImageRegion& region, const void* data, UINT rowPitch, UINT slicePitch) {
    auto& f = i.format;
    uint32_t columns = (region.extent.width + f.block - 1) / f.block, rows = (region.extent.height + f.block - 1) / f.block;
    if (i.plain) {
        SubresourceLayout l = i.layouts[subresource];
        uint8_t* at = i.memory.mapped + l.offset + size_t(region.offset.z) * l.slicePitch + size_t(region.offset.y / f.block) * l.rowPitch +
                      size_t(region.offset.x / f.block) * f.bytes;
        Image::fill(at, l, f, region.extent, data, rowPitch, slicePitch);
        return;
    }
    uint32_t row = alignUp(columns, f.bytes % 3 ? std::max(1u, 16u / f.bytes) : 4u) * f.bytes;
    SubresourceLayout l = {0, row, row * rows, VkDeviceSize(row) * rows * region.extent.depth};
    makeRoom(l.size);
    Staging s = gpu_.stage(l.size, Image::alignment(f));
    if (!s.buffer) return;
    Image::fill(s.mapped, l, f, region.extent, data, rowPitch, slicePitch);
    // All of a mip: with that its store need not have the chip write down what it is made of.
    const VkExtent3D whole = i.extent(region.mip);
    std::shared_ptr<const Handed> all;
    if (gpu_.store && !deferred_ && !now_.predicate && region.extent.width == whole.width && region.extent.height == whole.height) all = gpu_.store->take(i, region.mip, region.layer, data, rowPitch);
    emit([image = Ref<Image>(&i), region, s = std::move(s), l, all = std::move(all)](Renderer& to) { if (!to.skipped()) to.updateImage(*image, region, s, l.rowPitch, l.slicePitch, all); });
}

void Context::copyRegion(Resource& to, UINT toSubresource, UINT x, UINT y, UINT z, Resource& from, UINT fromSubresource, const D3D11_BOX* box) {
    if (box && (box->left >= box->right || box->top >= box->bottom || box->front >= box->back)) return;
    // Nothing is staged here, but what was released waits for a submission too.
    makeRoom(0);
    if (to.buffer() || from.buffer()) {
        Buffer *a = to.buffer(), *b = from.buffer();
        if (!a || !b) return;
        uint32_t start = box ? box->left : 0, end = box ? std::min(box->right, b->desc.ByteWidth) : b->desc.ByteWidth;
        if (start >= end || x >= a->desc.ByteWidth) return;
        uint32_t size = std::min(end - start, a->desc.ByteWidth - x);
        emit([a = Ref<Buffer>(a), x, b = Ref<Buffer>(b), start, size](Renderer& r) { if (!r.skipped()) r.copyBuffer(*a, x, *b, start, size); });
    } else {
        Image &a = *to.image(), &b = *from.image();
        if (toSubresource >= a.subresources() || fromSubresource >= b.subresources()) return;
        uint32_t toMip = toSubresource % a.desc.mips, fromMip = fromSubresource % b.desc.mips;
        VkExtent3D all = b.extent(fromMip), room = a.extent(toMip), size = all;
        VkOffset3D start = {};
        if (box) {
            if (box->left >= all.width || box->top >= all.height || box->front >= all.depth) return;
            start = {int32_t(box->left), int32_t(box->top), int32_t(box->front)};
            size = {std::min(box->right, all.width) - box->left, std::min(box->bottom, all.height) - box->top, std::min(box->back, all.depth) - box->front};
        }
        if (x >= room.width || y >= room.height || z >= room.depth) return;
        // Direct3D copies only between pictures whose pieces are as large and have as many samples.
        if (a.format.bytes != b.format.bytes || a.desc.samples != b.desc.samples) return;
        // Counted in blocks where one side has them and the other has not.
        uint32_t more = b.format.block, less = a.format.block;
        size.width = std::min(size.width, (room.width - x + less - 1) / less * more);
        size.height = std::min(size.height, (room.height - y + less - 1) / less * more);
        size.depth = std::min(size.depth, room.depth - z);
        if (more == less) {
            size.width = std::min(size.width, room.width - x);
            size.height = std::min(size.height, room.height - y);
        }
        uint32_t toLayer = toSubresource / a.desc.mips, fromLayer = fromSubresource / b.desc.mips;
        VkOffset3D at = {int32_t(x), int32_t(y), int32_t(z)};
        emit([target = Ref<Image>(&a), source = Ref<Image>(&b), toMip, toLayer, at, fromMip, fromLayer, start, size](Renderer& r) {
            if (r.skipped()) return;
            // The brightness goes last: by it one can tell when both are done.
            if (target->chroma && source->chroma)
                r.copyImage(*target->chroma, toMip, toLayer, {at.x / 2, at.y / 2, 0}, *source->chroma, fromMip, fromLayer, {start.x / 2, start.y / 2, 0},
                            {std::max(1u, size.width / 2), std::max(1u, size.height / 2), 1});
            r.copyImage(*target, toMip, toLayer, at, *source, fromMip, fromLayer, start, size);
        });
    }
    touch(to);
    touch(from);
}

void Context::CopySubresourceRegion1(ID3D11Resource* to, UINT toSubresource, UINT x, UINT y, UINT z, ID3D11Resource* from, UINT fromSubresource, const D3D11_BOX* box, UINT) {
    Resource *a = resourceOf(to), *b = resourceOf(from);
    if (!a || !b) return;
    auto entered = enter();
    copyRegion(*a, toSubresource, x, y, z, *b, fromSubresource, box);
}

void Context::CopyResource(ID3D11Resource* to, ID3D11Resource* from) {
    Resource *a = resourceOf(to), *b = resourceOf(from);
    if (!a || !b || a == b) return;
    auto entered = enter();
    if (a->buffer()) return copyRegion(*a, 0, 0, 0, 0, *b, 0, nullptr);
    if (!b->image()) return;
    for (uint32_t i = 0; i < std::min(a->image()->subresources(), b->image()->subresources()); i++) copyRegion(*a, i, 0, 0, 0, *b, i, nullptr);
}

void Context::CopyStructureCount(ID3D11Buffer* to, UINT offset, ID3D11UnorderedAccessView* from) {
    if (!to || !from) return;
    auto entered = enter();
    emit([to = Ref<Buffer>(own(to)), offset, from = Ref<Uav>(own(from))](Renderer& r) { if (!r.skipped()) r.copyCount(*to, offset, *from); });
    touch(*own(to));
}

void Context::ResolveSubresource(ID3D11Resource* to, UINT toSubresource, ID3D11Resource* from, UINT fromSubresource, DXGI_FORMAT format) {
    Resource *a = resourceOf(to), *b = resourceOf(from);
    if (!a || !b || !a->image() || !b->image()) return;
    auto entered = enter();
    if (b->image()->desc.samples == 1) return copyRegion(*a, toSubresource, 0, 0, 0, *b, fromSubresource, nullptr);
    uint32_t toMips = a->image()->desc.mips, fromMips = b->image()->desc.mips;
    emit([=, a = Ref<Image>(a->image()), b = Ref<Image>(b->image()), vk = formatOf(format, false).vk](Renderer& r) {
        if (r.skipped()) return;
        r.resolve(*a, toSubresource % toMips, toSubresource / toMips, *b, fromSubresource % fromMips, fromSubresource / fromMips, vk);
    });
}

void Context::GenerateMips(ID3D11ShaderResourceView* view) {
    if (!view) return;
    auto entered = enter();
    emit([view = Ref<Srv>(own(view))](Renderer& r) { if (!r.skipped()) r.generateMips(*view); });
}

void Context::ClearRenderTargetView(ID3D11RenderTargetView* view, const FLOAT color[4]) {
    if (!view) return;
    auto entered = enter();
    emit([view = Ref<Rtv>(own(view)), c = std::array<float, 4>{color[0], color[1], color[2], color[3]}](Renderer& r) { if (!r.skipped()) r.clearColor(*view, c, nullptr); });
}

void Context::ClearDepthStencilView(ID3D11DepthStencilView* view, UINT flags, FLOAT depth, UINT8 stencil) {
    if (!view) return;
    auto entered = enter();
    VkImageAspectFlags aspects = (flags & D3D11_CLEAR_DEPTH ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (flags & D3D11_CLEAR_STENCIL ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    emit([view = Ref<Dsv>(own(view)), aspects, depth, stencil](Renderer& r) { if (!r.skipped()) r.clearDepth(*view, aspects, depth, stencil, nullptr); });
}

void Context::ClearUnorderedAccessViewUint(ID3D11UnorderedAccessView* view, const UINT values[4]) {
    if (!view) return;
    auto entered = enter();
    emit([view = Ref<Uav>(own(view)), v = std::array<uint32_t, 4>{values[0], values[1], values[2], values[3]}](Renderer& r) { if (!r.skipped()) r.clearUav(*view, v, false); });
}
void Context::ClearUnorderedAccessViewFloat(ID3D11UnorderedAccessView* view, const FLOAT values[4]) {
    if (!view) return;
    auto entered = enter();
    std::array<uint32_t, 4> bits;
    memcpy(bits.data(), values, 16);
    emit([view = Ref<Uav>(own(view)), bits](Renderer& r) { if (!r.skipped()) r.clearUav(*view, bits, true); });
}

void Context::ClearView(ID3D11View* view, const FLOAT color[4], const D3D11_RECT* rects, UINT count) {
    if (!view) return;
    auto cut = [&](VkExtent2D size) {
        std::vector<VkRect2D> out;
        for (UINT i = 0; i < count; i++) {
            LONG l = std::clamp<LONG>(rects[i].left, 0, LONG(size.width)), t = std::clamp<LONG>(rects[i].top, 0, LONG(size.height));
            LONG r = std::clamp<LONG>(rects[i].right, 0, LONG(size.width)), b = std::clamp<LONG>(rects[i].bottom, 0, LONG(size.height));
            if (r > l && b > t) out.push_back({{l, t}, {uint32_t(r - l), uint32_t(b - t)}});
        }
        return out;
    };
    std::array<float, 4> c = {color[0], color[1], color[2], color[3]};
    Com<ID3D11RenderTargetView> target;
    Com<ID3D11DepthStencilView> depth;
    Com<ID3D11UnorderedAccessView> uav;
    if (SUCCEEDED(view->QueryInterface(__uuidof(ID3D11RenderTargetView), reinterpret_cast<void**>(target.put())))) {
        if (!rects || !count) return ClearRenderTargetView(target.get(), color);
        auto entered = enter();
        Rtv* v = own(target.get());
        emit([v = Ref<Rtv>(v), c, rects = cut(v->size)](Renderer& r) { if (!r.skipped()) r.clearColor(*v, c, &rects); });
    } else if (SUCCEEDED(view->QueryInterface(__uuidof(ID3D11DepthStencilView), reinterpret_cast<void**>(depth.put())))) {
        if (!rects || !count) return ClearDepthStencilView(depth.get(), D3D11_CLEAR_DEPTH, color[0], 0);
        auto entered = enter();
        Dsv* v = own(depth.get());
        emit([v = Ref<Dsv>(v), c, rects = cut(v->size)](Renderer& r) { if (!r.skipped()) r.clearDepth(*v, VK_IMAGE_ASPECT_DEPTH_BIT, c[0], 0, &rects); });
    } else if (SUCCEEDED(view->QueryInterface(__uuidof(ID3D11UnorderedAccessView), reinterpret_cast<void**>(uav.put())))) {
        ClearUnorderedAccessViewFloat(uav.get(), color);
    }
}

void Context::DiscardResource(ID3D11Resource* given) {
    if (!given) return;
    Resource* r = resourceOf(given);
    if (!r->image() || r->image()->plain) return;
    auto entered = enter();
    emit([r = Ref<Resource>(r)](Renderer& to) { to.discard(*r, nullptr); });
}

void Context::DiscardView1(ID3D11View* view, const D3D11_RECT*, UINT count) {
    // Of a part of it nothing is gained.
    if (!view || count) return;
    Com<ID3D11RenderTargetView> target;
    Com<ID3D11DepthStencilView> depth;
    Ref<View> v;
    if (SUCCEEDED(view->QueryInterface(__uuidof(ID3D11RenderTargetView), reinterpret_cast<void**>(target.put())))) v = own(target.get());
    else if (SUCCEEDED(view->QueryInterface(__uuidof(ID3D11DepthStencilView), reinterpret_cast<void**>(depth.put())))) v = own(depth.get());
    if (!v || !v->resource->image()) return;
    auto entered = enter();
    emit([v = std::move(v)](Renderer& to) { to.discard(*v->resource, v.get()); });
}

// ================ Queries ================

void Context::Begin(ID3D11Asynchronous* given) {
    if (!given) return;
    Query* query = own(given);
    if (!query->spans()) return;
    auto entered = enter();
    emit([query = Ref<Query>(query)](Renderer& r) { r.beginQuery(*query); });
}

void Context::End(ID3D11Asynchronous* given) {
    if (!given) return;
    auto entered = enter();
    Query* query = own(given);
    if (deferred_) queries_.push_back(query);
    else query->ask();
    emit([query = Ref<Query>(query)](Renderer& r) { r.endQuery(*query); });
}

HRESULT Context::GetData(ID3D11Asynchronous* given, void* data, UINT size, UINT flags) {
    if (!given || deferred_) return DXGI_ERROR_INVALID_CALL;
    Query& query = *own(given);
    if (!query.asked || (data && !size)) return DXGI_ERROR_INVALID_CALL;
    HRESULT hr = query.read(size ? data : nullptr, size);
    if (hr != S_FALSE) return hr;
    auto entered = enter();
    // Who does not want the frame cut in two for it comes back later, but a few wait for the answer all the same.
    if (query.flushed != query.asked && (!(flags & D3D11_ASYNC_GETDATA_DONOTFLUSH) || ++query.patience >= 100)) {
        query.flushed = query.asked;
        // What went to the chip with an earlier frame comes no sooner for this one being cut in two. Only
        // the recording thread knows.
        emit([query = Ref<Query>(&query)](Renderer& r) {
            if (query->submission >= r.gpu.recording) r.flush(meter::Questions);
        });
        send();
    } else {
        // Games ask over and over; what they wait for needs this core as well.
        SwitchToThread();
    }
    return S_FALSE;
}

void Context::SetPredication(ID3D11Predicate* predicate, WINBOOL value) {
    auto entered = enter();
    now_.predicate = predicate ? own(static_cast<ID3D11Asynchronous*>(predicate)) : nullptr;
    now_.predicateValue = value;
    emit([query = now_.predicate, value = value != FALSE](Renderer& r) { r.setPredicate(query.get(), value); });
}
void Context::GetPredication(ID3D11Predicate** predicate, WINBOOL* value) {
    if (predicate) {
        *predicate = nullptr;
        if (now_.predicate) now_.predicate->QueryInterface(__uuidof(ID3D11Predicate), reinterpret_cast<void**>(predicate));
    }
    if (value) *value = now_.predicateValue;
}

// ================ Lists and the rest ================

void Context::emitAll() {
    if (now_.predicate) emit([query = now_.predicate, value = now_.predicateValue != FALSE](Renderer& r) { r.setPredicate(query.get(), value); });
    for (uint32_t i = 0; i < STAGES; i++) {
        auto& s = now_.stages[i];
        Stage stage = Stage(i);
        if (s.shader) {
            ShaderCode* code = nullptr;
            switch (stage) {
            case Stage::Vertex: code = static_cast<Shader<ID3D11VertexShader>*>(s.shaderHeld.get())->code.get(); break;
            case Stage::Pixel: code = static_cast<Shader<ID3D11PixelShader>*>(s.shaderHeld.get())->code.get(); break;
            case Stage::Geometry: code = static_cast<Shader<ID3D11GeometryShader>*>(s.shaderHeld.get())->code.get(); break;
            case Stage::Hull: code = static_cast<Shader<ID3D11HullShader>*>(s.shaderHeld.get())->code.get(); break;
            case Stage::Domain: code = static_cast<Shader<ID3D11DomainShader>*>(s.shaderHeld.get())->code.get(); break;
            case Stage::Compute: code = static_cast<Shader<ID3D11ComputeShader>*>(s.shaderHeld.get())->code.get(); break;
            }
            emit([stage, code = Ref<ShaderCode>(code)](Renderer& r) { r.setShader(stage, code.get()); });
        }
        for (uint32_t slot = 0; slot < 14; slot++)
            if (s.constants[slot].buffer) emit([stage, slot, c = s.constants[slot]](Renderer& r) { r.setConstants(stage, slot, c); });
        for (uint32_t slot = 0; slot < s.viewsEnd; slot++)
            if (s.views[slot]) emit([stage, slot, v = s.views[slot]](Renderer& r) { r.setView(stage, slot, v.get()); });
        for (uint32_t slot = 0; slot < 16; slot++)
            if (s.samplers[slot]) emit([stage, slot, v = s.samplers[slot]](Renderer& r) { r.setSampler(stage, slot, v.get()); });
    }
    for (int set = 0; set < 2; set++)
        for (uint64_t left = now_.uavsSet[set]; left; left &= left - 1) {
            uint32_t slot = uint32_t(__builtin_ctzll(left));
            emit([set, slot, v = now_.uavs[set][slot]](Renderer& r) { r.setUav(set, slot, v.get(), ~0u); });
        }
    emit([colors = now_.colors, depth = now_.depth](Renderer& r) { r.setTargets(colors, depth); });
    emit([state = now_.blend, f = now_.factor, mask = now_.sampleMask](Renderer& r) { r.setBlend(state.get(), f, mask); });
    emit([state = now_.depthState, reference = now_.stencilReference](Renderer& r) { r.setDepth(state.get(), reference); });
    emit([state = now_.raster](Renderer& r) { r.setRaster(state.get()); });
    emit([count = now_.viewportCount, all = now_.viewports](Renderer& r) { r.setViewports(count, all); });
    emit([count = now_.scissorCount, all = now_.scissors](Renderer& r) { r.setScissors(count, all); });
    emit([layout = now_.layout](Renderer& r) { r.setLayout(layout.get()); });
    for (uint32_t slot = 0; slot < 32; slot++)
        if (now_.vertexBuffers[slot].buffer) emit([slot, v = now_.vertexBuffers[slot]](Renderer& r) { r.setVertexBuffer(slot, v); });
    VkIndexType type = now_.indexFormat == DXGI_FORMAT_R16_UINT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    emit([buffer = now_.indexBuffer, type, offset = now_.indexOffset](Renderer& r) { r.setIndexBuffer(buffer, type, offset); });
    emit([topology = now_.topology](Renderer& r) { r.setTopology(topology); });
    for (uint32_t i = 0; i < 4; i++)
        if (now_.streams[i]) emit([i, buffer = now_.streams[i]](Renderer& r) { r.setStreamTarget(i, buffer, ~0u); });
}

void Context::ClearState() {
    auto entered = enter();
    now_ = {};
    emit([](Renderer& r) { r.reset(); });
}

void Context::ExecuteCommandList(ID3D11CommandList* given, WINBOOL restore) {
    if (!given) return;
    auto entered = enter();
    auto list = static_cast<CommandList*>(given);
    emit([list = Ref<CommandList>(list)](Renderer& r) {
        r.reset();
        for (auto& chunk : list->chunks) chunk->run(r);
        r.reset();
    });
    for (auto& r : list->read) touch(*r);
    for (auto& q : list->queries) {
        if (deferred_) queries_.push_back(q);
        else q->ask();
    }
    if (restore) emitAll();
    else now_ = {};
}

HRESULT Context::FinishCommandList(WINBOOL restore, ID3D11CommandList** out) {
    if (out) *out = nullptr;
    if (!deferred_) return DXGI_ERROR_INVALID_CALL;
    auto entered = enter();
    if (chunk_->used()) nextChunk();
    Ref<CommandList> list = new CommandList(&device_);
    list->chunks = std::move(recorded_);
    list->read = std::move(read_);
    list->queries = std::move(queries_);
    recorded_.clear();
    read_.clear();
    queries_.clear();
    mappings_.clear();
    if (restore) emitAll();
    else now_ = {};
    if (out) *out = referenced<ID3D11CommandList>(list.get());
    return S_OK;
}

void Context::Flush() {
    if (deferred_) return;
    auto entered = enter();
    emit([](Renderer& r) { r.flush(meter::Wished); });
    uint64_t ticket = send();
    // Other devices may look at once at what was drawn for them.
    if (gpu_.shares) device_.queue().wait(ticket);
}

void Context::Flush1(D3D11_CONTEXT_TYPE, HANDLE event) {
    if (deferred_) return;
    auto entered = enter();
    emit([event](Renderer& r) {
        r.flush();
        if (!event) return;
        r.gpu.wait(r.gpu.recording - 1);
        SetEvent(event);
    });
    send();
}

HRESULT Context::Signal(ID3D11Fence* fence, UINT64 value) {
    if (!fence || deferred_) return DXGI_ERROR_INVALID_CALL;
    auto entered = enter();
    emit([state = static_cast<Fence*>(fence)->state, value](Renderer& r) {
        r.flush();
        signalFence(state, value, r.gpu.recording - 1);
    });
    send();
    return S_OK;
}

// There is one queue, which runs what is handed to it in order: what was signalled before is done before
// what comes after. What came before is sent, so that a signal of another device is ahead of it.
HRESULT Context::Wait(ID3D11Fence* fence, UINT64) {
    if (!fence || deferred_) return DXGI_ERROR_INVALID_CALL;
    Flush();
    return S_OK;
}

void Context::SwapDeviceContextState(ID3DDeviceContextState* given, ID3DDeviceContextState** previous) {
    if (previous) *previous = nullptr;
    if (!given || deferred_) return;
    auto entered = enter();
    if (!state_) state_ = new ContextState(&device_);
    state_->bindings = std::move(now_);
    if (previous) *previous = referenced<ID3DDeviceContextState>(state_.get());
    state_ = static_cast<ContextState*>(given);
    now_ = state_->bindings;
    emit([](Renderer& r) { r.reset(); });
    emitAll();
}

}  // namespace gd
