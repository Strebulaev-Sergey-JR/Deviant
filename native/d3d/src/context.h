// What a game draws with. Its calls are checked against what is already set and passed on as
// commands: at once to the thread that records, or into a list to be carried out later.
#pragma once
#include "device.h"

namespace gd {

struct Bindings {
    struct PerStage {
        Ref<Counted> shaderHeld;
        ID3D11DeviceChild* shader = nullptr;
        Constants constants[14];
        Ref<Srv> views[128];
        Ref<SamplerState> samplers[16];
        uint32_t viewsEnd = 0;  // after the last slot that was ever used
    } stages[STAGES];
    std::array<Ref<Rtv>, 8> colors;
    Ref<Dsv> depth;
    Ref<Uav> uavs[2][64];       // of drawing and of computing
    uint64_t uavsSet[2] = {};
    Ref<BlendState> blend;
    std::array<float, 4> factor = {1, 1, 1, 1};
    uint32_t sampleMask = ~0u;
    Ref<DepthState> depthState;
    uint32_t stencilReference = 0;
    Ref<RasterState> raster;
    uint32_t viewportCount = 0, scissorCount = 0;
    std::array<D3D11_VIEWPORT, 16> viewports = {};
    std::array<D3D11_RECT, 16> scissors = {};
    Ref<InputLayout> layout;
    VertexBuffer vertexBuffers[32];
    Ref<Buffer> indexBuffer;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_UNKNOWN;
    uint32_t indexOffset = 0;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    Ref<Buffer> streams[4];
    Ref<Query> predicate;
    WINBOOL predicateValue = FALSE;
};

class ContextState final : public Child<ID3DDeviceContextState> {
public:
    explicit ContextState(Device* device) : Child(device) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3DDeviceContextState, ID3D11DeviceChild>(this, iid, out); }

    Bindings bindings;
};

class CommandList final : public Child<ID3D11CommandList> {
public:
    explicit CommandList(Device* device) : Child(device) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11CommandList, ID3D11DeviceChild>(this, iid, out); }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return 0; }

    std::vector<std::unique_ptr<CommandChunk>> chunks;
    std::vector<Ref<Resource>> read;     // what the processor may read afterwards
    std::vector<Ref<Query>> queries;     // that end in it
};

class Context;

// Names for stretches of commands, which nobody reads here.
class Annotation final : public ID3DUserDefinedAnnotation {
public:
    explicit Annotation(ID3D11DeviceContext* owner) : owner_(owner) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return owner_->QueryInterface(iid, out); }
    ULONG STDMETHODCALLTYPE AddRef() override { return owner_->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return owner_->Release(); }
    INT STDMETHODCALLTYPE BeginEvent(LPCWSTR) override { return -1; }
    INT STDMETHODCALLTYPE EndEvent() override { return -1; }
    void STDMETHODCALLTYPE SetMarker(LPCWSTR) override {}
    WINBOOL STDMETHODCALLTYPE GetStatus() override { return FALSE; }

private:
    ID3D11DeviceContext* owner_;
};

class Context final : public Child<ID3D11DeviceContext4> {
public:
    Context(Device* device, bool deferred, UINT flags);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;

#define GD_STAGE(X, Kind)                                                                                                                    \
    void STDMETHODCALLTYPE X##SetConstantBuffers(UINT start, UINT count, ID3D11Buffer* const* buffers) override;                             \
    void STDMETHODCALLTYPE X##SetConstantBuffers1(UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* first, const UINT* size) override; \
    void STDMETHODCALLTYPE X##GetConstantBuffers(UINT start, UINT count, ID3D11Buffer** buffers) override;                                   \
    void STDMETHODCALLTYPE X##GetConstantBuffers1(UINT start, UINT count, ID3D11Buffer** buffers, UINT* first, UINT* size) override;         \
    void STDMETHODCALLTYPE X##SetShaderResources(UINT start, UINT count, ID3D11ShaderResourceView* const* views) override;                   \
    void STDMETHODCALLTYPE X##GetShaderResources(UINT start, UINT count, ID3D11ShaderResourceView** views) override;                         \
    void STDMETHODCALLTYPE X##SetSamplers(UINT start, UINT count, ID3D11SamplerState* const* samplers) override;                             \
    void STDMETHODCALLTYPE X##GetSamplers(UINT start, UINT count, ID3D11SamplerState** samplers) override;                                   \
    void STDMETHODCALLTYPE X##SetShader(ID3D11##Kind##Shader* shader, ID3D11ClassInstance* const*, UINT) override;                           \
    void STDMETHODCALLTYPE X##GetShader(ID3D11##Kind##Shader** shader, ID3D11ClassInstance**, UINT* instances) override;
    GD_STAGE(VS, Vertex)
    GD_STAGE(PS, Pixel)
    GD_STAGE(GS, Geometry)
    GD_STAGE(HS, Hull)
    GD_STAGE(DS, Domain)
    GD_STAGE(CS, Compute)
#undef GD_STAGE

    // ---- Vertices ----
    void STDMETHODCALLTYPE IASetInputLayout(ID3D11InputLayout* layout) override;
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* strides, const UINT* offsets) override;
    void STDMETHODCALLTYPE IASetIndexBuffer(ID3D11Buffer* buffer, DXGI_FORMAT format, UINT offset) override;
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY topology) override;
    void STDMETHODCALLTYPE IAGetInputLayout(ID3D11InputLayout** out) override;
    void STDMETHODCALLTYPE IAGetVertexBuffers(UINT start, UINT count, ID3D11Buffer** buffers, UINT* strides, UINT* offsets) override;
    void STDMETHODCALLTYPE IAGetIndexBuffer(ID3D11Buffer** buffer, DXGI_FORMAT* format, UINT* offset) override;
    void STDMETHODCALLTYPE IAGetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY* out) override { *out = now_.topology; }
    void STDMETHODCALLTYPE SOSetTargets(UINT count, ID3D11Buffer* const* buffers, const UINT* offsets) override;
    void STDMETHODCALLTYPE SOGetTargets(UINT count, ID3D11Buffer** buffers) override;

    // ---- Where to and how ----
    void STDMETHODCALLTYPE OMSetRenderTargets(UINT count, ID3D11RenderTargetView* const* colors, ID3D11DepthStencilView* depth) override;
    void STDMETHODCALLTYPE OMSetRenderTargetsAndUnorderedAccessViews(UINT count, ID3D11RenderTargetView* const* colors, ID3D11DepthStencilView* depth, UINT start,
                                                                     UINT uavCount, ID3D11UnorderedAccessView* const* uavs, const UINT* counts) override;
    void STDMETHODCALLTYPE CSSetUnorderedAccessViews(UINT start, UINT count, ID3D11UnorderedAccessView* const* uavs, const UINT* counts) override;
    void STDMETHODCALLTYPE OMSetBlendState(ID3D11BlendState* state, const FLOAT factor[4], UINT mask) override;
    void STDMETHODCALLTYPE OMSetDepthStencilState(ID3D11DepthStencilState* state, UINT reference) override;
    void STDMETHODCALLTYPE RSSetState(ID3D11RasterizerState* state) override;
    void STDMETHODCALLTYPE RSSetViewports(UINT count, const D3D11_VIEWPORT* viewports) override;
    void STDMETHODCALLTYPE RSSetScissorRects(UINT count, const D3D11_RECT* rects) override;
    void STDMETHODCALLTYPE OMGetRenderTargets(UINT count, ID3D11RenderTargetView** colors, ID3D11DepthStencilView** depth) override;
    void STDMETHODCALLTYPE OMGetRenderTargetsAndUnorderedAccessViews(UINT count, ID3D11RenderTargetView** colors, ID3D11DepthStencilView** depth, UINT start,
                                                                     UINT uavCount, ID3D11UnorderedAccessView** uavs) override;
    void STDMETHODCALLTYPE CSGetUnorderedAccessViews(UINT start, UINT count, ID3D11UnorderedAccessView** uavs) override;
    void STDMETHODCALLTYPE OMGetBlendState(ID3D11BlendState** state, FLOAT factor[4], UINT* mask) override;
    void STDMETHODCALLTYPE OMGetDepthStencilState(ID3D11DepthStencilState** state, UINT* reference) override;
    void STDMETHODCALLTYPE RSGetState(ID3D11RasterizerState** state) override;
    void STDMETHODCALLTYPE RSGetViewports(UINT* count, D3D11_VIEWPORT* viewports) override;
    void STDMETHODCALLTYPE RSGetScissorRects(UINT* count, D3D11_RECT* rects) override;

    // ---- Drawing ----
    void STDMETHODCALLTYPE Draw(UINT vertices, UINT start) override;
    void STDMETHODCALLTYPE DrawIndexed(UINT indices, UINT start, INT base) override;
    void STDMETHODCALLTYPE DrawInstanced(UINT vertices, UINT instances, UINT start, UINT firstInstance) override;
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT indices, UINT instances, UINT start, INT base, UINT firstInstance) override;
    void STDMETHODCALLTYPE DrawInstancedIndirect(ID3D11Buffer* arguments, UINT offset) override;
    void STDMETHODCALLTYPE DrawIndexedInstancedIndirect(ID3D11Buffer* arguments, UINT offset) override;
    void STDMETHODCALLTYPE DrawAuto() override;
    void STDMETHODCALLTYPE Dispatch(UINT x, UINT y, UINT z) override;
    void STDMETHODCALLTYPE DispatchIndirect(ID3D11Buffer* arguments, UINT offset) override;

    // ---- Memory ----
    HRESULT STDMETHODCALLTYPE Map(ID3D11Resource* resource, UINT subresource, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* out) override;
    void STDMETHODCALLTYPE Unmap(ID3D11Resource* resource, UINT subresource) override;
    void STDMETHODCALLTYPE UpdateSubresource(ID3D11Resource* resource, UINT subresource, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT slicePitch) override {
        UpdateSubresource1(resource, subresource, box, data, rowPitch, slicePitch, 0);
    }
    void STDMETHODCALLTYPE UpdateSubresource1(ID3D11Resource* resource, UINT subresource, const D3D11_BOX* box, const void* data, UINT rowPitch, UINT slicePitch,
                                              UINT flags) override;
    void STDMETHODCALLTYPE CopySubresourceRegion(ID3D11Resource* to, UINT toSubresource, UINT x, UINT y, UINT z, ID3D11Resource* from, UINT fromSubresource,
                                                 const D3D11_BOX* box) override {
        CopySubresourceRegion1(to, toSubresource, x, y, z, from, fromSubresource, box, 0);
    }
    void STDMETHODCALLTYPE CopySubresourceRegion1(ID3D11Resource* to, UINT toSubresource, UINT x, UINT y, UINT z, ID3D11Resource* from, UINT fromSubresource,
                                                  const D3D11_BOX* box, UINT flags) override;
    void STDMETHODCALLTYPE CopyResource(ID3D11Resource* to, ID3D11Resource* from) override;
    void STDMETHODCALLTYPE CopyStructureCount(ID3D11Buffer* to, UINT offset, ID3D11UnorderedAccessView* from) override;
    void STDMETHODCALLTYPE ResolveSubresource(ID3D11Resource* to, UINT toSubresource, ID3D11Resource* from, UINT fromSubresource, DXGI_FORMAT format) override;
    void STDMETHODCALLTYPE GenerateMips(ID3D11ShaderResourceView* view) override;
    void STDMETHODCALLTYPE ClearRenderTargetView(ID3D11RenderTargetView* view, const FLOAT color[4]) override;
    void STDMETHODCALLTYPE ClearDepthStencilView(ID3D11DepthStencilView* view, UINT flags, FLOAT depth, UINT8 stencil) override;
    void STDMETHODCALLTYPE ClearUnorderedAccessViewUint(ID3D11UnorderedAccessView* view, const UINT values[4]) override;
    void STDMETHODCALLTYPE ClearUnorderedAccessViewFloat(ID3D11UnorderedAccessView* view, const FLOAT values[4]) override;
    void STDMETHODCALLTYPE ClearView(ID3D11View* view, const FLOAT color[4], const D3D11_RECT* rects, UINT count) override;
    void STDMETHODCALLTYPE DiscardResource(ID3D11Resource* resource) override;
    void STDMETHODCALLTYPE DiscardView(ID3D11View* view) override { DiscardView1(view, nullptr, 0); }
    void STDMETHODCALLTYPE DiscardView1(ID3D11View* view, const D3D11_RECT* rects, UINT count) override;
    void STDMETHODCALLTYPE SetResourceMinLOD(ID3D11Resource*, FLOAT) override {}
    FLOAT STDMETHODCALLTYPE GetResourceMinLOD(ID3D11Resource*) override { return 0; }

    // ---- Queries, lists and the rest ----
    void STDMETHODCALLTYPE Begin(ID3D11Asynchronous* query) override;
    void STDMETHODCALLTYPE End(ID3D11Asynchronous* query) override;
    HRESULT STDMETHODCALLTYPE GetData(ID3D11Asynchronous* query, void* data, UINT size, UINT flags) override;
    void STDMETHODCALLTYPE SetPredication(ID3D11Predicate* predicate, WINBOOL value) override;
    void STDMETHODCALLTYPE GetPredication(ID3D11Predicate** predicate, WINBOOL* value) override;
    void STDMETHODCALLTYPE ExecuteCommandList(ID3D11CommandList* list, WINBOOL restore) override;
    HRESULT STDMETHODCALLTYPE FinishCommandList(WINBOOL restore, ID3D11CommandList** out) override;
    void STDMETHODCALLTYPE ClearState() override;
    void STDMETHODCALLTYPE Flush() override;
    D3D11_DEVICE_CONTEXT_TYPE STDMETHODCALLTYPE GetType() override { return deferred_ ? D3D11_DEVICE_CONTEXT_DEFERRED : D3D11_DEVICE_CONTEXT_IMMEDIATE; }
    UINT STDMETHODCALLTYPE GetContextFlags() override { return flags_; }
    void STDMETHODCALLTYPE SwapDeviceContextState(ID3DDeviceContextState* state, ID3DDeviceContextState** previous) override;
    HRESULT STDMETHODCALLTYPE UpdateTileMappings(ID3D11Resource*, UINT, const D3D11_TILED_RESOURCE_COORDINATE*, const D3D11_TILE_REGION_SIZE*, ID3D11Buffer*, UINT,
                                                 const UINT*, const UINT*, const UINT*, UINT) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE CopyTileMappings(ID3D11Resource*, const D3D11_TILED_RESOURCE_COORDINATE*, ID3D11Resource*, const D3D11_TILED_RESOURCE_COORDINATE*,
                                               const D3D11_TILE_REGION_SIZE*, UINT) override { return DXGI_ERROR_INVALID_CALL; }
    void STDMETHODCALLTYPE CopyTiles(ID3D11Resource*, const D3D11_TILED_RESOURCE_COORDINATE*, const D3D11_TILE_REGION_SIZE*, ID3D11Buffer*, UINT64, UINT) override {}
    void STDMETHODCALLTYPE UpdateTiles(ID3D11Resource*, const D3D11_TILED_RESOURCE_COORDINATE*, const D3D11_TILE_REGION_SIZE*, const void*, UINT) override {}
    HRESULT STDMETHODCALLTYPE ResizeTilePool(ID3D11Buffer*, UINT64) override { return DXGI_ERROR_INVALID_CALL; }
    void STDMETHODCALLTYPE TiledResourceBarrier(ID3D11DeviceChild*, ID3D11DeviceChild*) override {}
    WINBOOL STDMETHODCALLTYPE IsAnnotationEnabled() override { return FALSE; }
    void STDMETHODCALLTYPE SetMarkerInt(const WCHAR*, int) override {}
    void STDMETHODCALLTYPE BeginEventInt(const WCHAR*, int) override {}
    void STDMETHODCALLTYPE Flush1(D3D11_CONTEXT_TYPE type, HANDLE event) override;
    void STDMETHODCALLTYPE SetHardwareProtectionState(WINBOOL) override {}
    void STDMETHODCALLTYPE GetHardwareProtectionState(WINBOOL* out) override { *out = FALSE; }
    HRESULT STDMETHODCALLTYPE Signal(ID3D11Fence*, UINT64) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Wait(ID3D11Fence*, UINT64) override { return E_NOTIMPL; }
    void STDMETHODCALLTYPE EndEvent() override {}

    // ---- For the swap chain ----
    template <class F>
    void emit(F&& f) {
        if (chunk_->add(std::forward<F>(f))) return;
        nextChunk();
        chunk_->add(std::forward<F>(f));
    }
    // Sends off what there is, and returns the ticket to wait for it by.
    uint64_t send();
    struct Entered {
        explicit Entered(ContextLock& l) : lock(l.on ? &l : nullptr) {
            if (lock) lock->enter();
        }
        ~Entered() {
            if (lock) lock->leave();
        }
        Entered(const Entered&) = delete;
        ContextLock* lock;
    };
    Entered enter() { return Entered(device_.lock); }

private:
    void nextChunk();
    void setConstants(Stage stage, UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* first, const UINT* size);
    void getConstants(Stage stage, UINT start, UINT count, ID3D11Buffer** buffers, UINT* first, UINT* size);
    void setViews(Stage stage, UINT start, UINT count, ID3D11ShaderResourceView* const* views);
    void setSamplers(Stage stage, UINT start, UINT count, ID3D11SamplerState* const* samplers);
    void setShader(Stage stage, Counted* held, ID3D11DeviceChild* shader, ShaderCode* code);
    void setUav(bool compute, uint32_t slot, Uav* view, uint32_t count);
    void setTargets(const std::array<Ref<Rtv>, 8>& colors, Dsv* depth);
    // What is written may not be read at the same time: lets go of the views that would.
    void unbindReads(const View& written);
    bool writtenNow(const View& read) const;
    void emitAll();
    // Before [more] bytes are staged: has what waits for a submission sent off when there is much of it.
    void makeRoom(VkDeviceSize more);
    // Notes that the processor may want to wait for what the chip does to this.
    void touch(Resource& r);
    // Whether the chip is done with it; waits for that if asked to.
    bool settle(Resource& r, bool wait);
    // A place for new contents of [buffer], also when there is no memory left. Not of a list.
    Slice place(Buffer& buffer);
    void replay(CommandList& list);
    void copyRegion(Resource& to, UINT toSubresource, UINT x, UINT y, UINT z, Resource& from, UINT fromSubresource, const D3D11_BOX* box);
    void replaceBuffer(Buffer& buffer, const void* data);
    void updateRegion(Image& image, uint32_t subresource, const ImageRegion& region, const void* data, UINT rowPitch, UINT slicePitch);

    Device& device_;
    Gpu& gpu_;
    const bool deferred_;
    const UINT flags_;
    Bindings now_;
    Ref<ContextState> state_;  // whose bindings these are, once a game has put one in place
    Annotation annotation_{this};
    std::unique_ptr<CommandChunk> chunk_;
    std::vector<std::unique_ptr<CommandChunk>> recorded_;
    std::vector<Ref<Resource>> read_;
    std::vector<Ref<Query>> queries_;

    // What is being written now.
    struct Mapping {
        Resource* resource;
        uint32_t subresource;
        Staging staging;
        std::shared_ptr<std::vector<uint8_t, GameMemory<uint8_t>>> bytes;  // of a buffer, in a deferred context
    };
    std::vector<Mapping> mappings_;
};

}  // namespace gd
