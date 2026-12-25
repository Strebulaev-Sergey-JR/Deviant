// Direct3D 11 as a game sees it whose engine is on the other side.
#include "front.h"

#include "../../src/com.h"
#include "../../src/device.h"

namespace gd::split {
namespace {

using C = ID3D11DeviceContext4;

template <auto M, class... A>
void wait(Front* self, A... a) {
    later<Family::Context11, M>(self, a...);
}

template <class T>
Data several(const T* from, UINT count) {
    return {from, uint32_t(count * sizeof(T))};
}
// More than there are places for would only be passed over.
constexpr UINT MOST = 128;

// ================ Drawing ================

template <auto M, class T>
void STDMETHODCALLTYPE setObjects(Front* self, UINT start, UINT count, T* const* objects) {
    if (count <= MOST) wait<M>(self, start, count, several(objects, count));
}
template <auto M, class T>
void STDMETHODCALLTYPE setShader(Front* self, T* shader, ID3D11ClassInstance* const*, UINT) {
    wait<M>(self, shader, 0u, 0u);
}
template <auto M>
void STDMETHODCALLTYPE setConstants(Front* self, UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* first, const UINT* sizes) {
    if (count <= MOST) wait<M>(self, start, count, several(buffers, count), several(first, count), several(sizes, count));
}
void STDMETHODCALLTYPE setVertices(Front* self, UINT start, UINT count, ID3D11Buffer* const* buffers, const UINT* strides, const UINT* offsets) {
    if (count <= MOST) wait<&C::IASetVertexBuffers>(self, start, count, several(buffers, count), several(strides, count), several(offsets, count));
}
void STDMETHODCALLTYPE setStreams(Front* self, UINT count, ID3D11Buffer* const* buffers, const UINT* offsets) {
    if (count <= MOST) wait<&C::SOSetTargets>(self, count, several(buffers, count), several(offsets, count));
}
void STDMETHODCALLTYPE setTargets(Front* self, UINT count, ID3D11RenderTargetView* const* colors, ID3D11DepthStencilView* depth) {
    if (count <= MOST) wait<&C::OMSetRenderTargets>(self, count, several(colors, count), depth);
}
void STDMETHODCALLTYPE setTargetsAndMore(Front* self, UINT count, ID3D11RenderTargetView* const* colors, ID3D11DepthStencilView* depth, UINT start, UINT more,
                                         ID3D11UnorderedAccessView* const* views, const UINT* counts) {
    // Either number may be the one that says to leave what there is.
    const UINT some = count <= MOST ? count : 0, others = more <= MOST ? more : 0;
    wait<&C::OMSetRenderTargetsAndUnorderedAccessViews>(self, count, several(colors, some), depth, start, more, several(views, others), several(counts, others));
}
void STDMETHODCALLTYPE setWritten(Front* self, UINT start, UINT count, ID3D11UnorderedAccessView* const* views, const UINT* counts) {
    if (count <= MOST) wait<&C::CSSetUnorderedAccessViews>(self, start, count, several(views, count), several(counts, count));
}
void STDMETHODCALLTYPE setBlend(Front* self, ID3D11BlendState* state, const FLOAT factor[4], UINT mask) {
    wait<&C::OMSetBlendState>(self, state, several(factor, 4), mask);
}
void STDMETHODCALLTYPE setViewports(Front* self, UINT count, const D3D11_VIEWPORT* v) {
    if (count <= MOST) wait<&C::RSSetViewports>(self, count, several(v, count));
}
void STDMETHODCALLTYPE setScissors(Front* self, UINT count, const D3D11_RECT* r) {
    if (count <= MOST) wait<&C::RSSetScissorRects>(self, count, several(r, count));
}
void STDMETHODCALLTYPE clearTarget(Front* self, ID3D11RenderTargetView* view, const FLOAT color[4]) {
    wait<&C::ClearRenderTargetView>(self, view, several(color, 4));
}
void STDMETHODCALLTYPE clearNumbers(Front* self, ID3D11UnorderedAccessView* view, const UINT values[4]) {
    wait<&C::ClearUnorderedAccessViewUint>(self, view, several(values, 4));
}
void STDMETHODCALLTYPE clearFloats(Front* self, ID3D11UnorderedAccessView* view, const FLOAT values[4]) {
    wait<&C::ClearUnorderedAccessViewFloat>(self, view, several(values, 4));
}
void STDMETHODCALLTYPE clearParts(Front* self, ID3D11View* view, const FLOAT color[4], const D3D11_RECT* rects, UINT count) {
    if (count <= MOST) wait<&C::ClearView>(self, view, several(color, 4), several(rects, count), count);
}
void STDMETHODCALLTYPE copyRegion(Front* self, ID3D11Resource* to, UINT part, UINT x, UINT y, UINT z, ID3D11Resource* from, UINT which, const D3D11_BOX* box) {
    wait<&C::CopySubresourceRegion>(self, to, part, x, y, z, from, which, several(box, 1));
}
void STDMETHODCALLTYPE copyRegion1(Front* self, ID3D11Resource* to, UINT part, UINT x, UINT y, UINT z, ID3D11Resource* from, UINT which, const D3D11_BOX* box,
                                   UINT flags) {
    wait<&C::CopySubresourceRegion1>(self, to, part, x, y, z, from, which, several(box, 1), flags);
}

// ================ What is written ================

// What is written anew for every object is mostly a few numbers for a shader. They are written into a place
// beside the line, and go with it as if the game had given them all at once.
constexpr UINT SMALL = 4 << 10;

Front* bufferOf(ID3D11Resource* resource) {
    Front* front = reinterpret_cast<Front*>(resource);
    return front && front->family == uint32_t(Family::Buffer11) ? front : nullptr;
}

HRESULT STDMETHODCALLTYPE map(Front* self, ID3D11Resource* resource, UINT part, D3D11_MAP how, UINT flags, D3D11_MAPPED_SUBRESOURCE* out) {
    Front* b = bufferOf(resource);
    if (!b || !b->dynamic || part || !out) return HRESULT(now<Family::Context11, &C::Map>(self, resource, part, how, flags, out));
    if (how == D3D11_MAP_WRITE_DISCARD && b->size <= SMALL) {
        if (!b->copy) b->copy = addressOf(malloc(b->size));
        if (b->copy) {
            b->place = b->copy;
            *out = {at<void>(b->copy), b->size, b->size};
            return S_OK;
        }
    }
    // As long as nothing is discarded it stays where it is.
    if (how == D3D11_MAP_WRITE_NO_OVERWRITE && b->place && b->place != b->copy) {
        *out = {at<void>(b->place), b->size, b->size};
        return S_OK;
    }
    const HRESULT hr = HRESULT(now<Family::Context11, &C::Map>(self, resource, part, how, flags, out));
    b->place = SUCCEEDED(hr) ? addressOf(out->pData) : 0;
    return hr;
}
void STDMETHODCALLTYPE unmap(Front* self, ID3D11Resource* resource, UINT part) {
    Front* b = bufferOf(resource);
    if (b && b->place && b->place == b->copy) {
        b->place = 0;
        wait<&C::UpdateSubresource>(self, resource, 0u, 0u, Data{at<void>(b->copy), b->size}, 0u, 0u);
    } else {
        wait<&C::Unmap>(self, resource, part);
    }
}

template <auto M, class... More>
void update(Front* self, ID3D11Resource* resource, UINT part, const D3D11_BOX* box, const void* data, UINT row, UINT slice, More... more) {
    Front* b = bufferOf(resource);
    if (b) b->place = 0;
    const UINT bytes = !b || part || (box && box->left >= box->right) ? ~0u : box ? box->right - box->left : b->size;
    if (!data || bytes > MOST_BYTES) now<Family::Context11, M>(self, resource, part, box, data, row, slice, more...);
    else wait<M>(self, resource, part, several(box, 1), Data{data, bytes}, row, slice, more...);
}
void STDMETHODCALLTYPE updateAll(Front* self, ID3D11Resource* resource, UINT part, const D3D11_BOX* box, const void* data, UINT row, UINT slice) {
    update<&C::UpdateSubresource>(self, resource, part, box, data, row, slice);
}
void STDMETHODCALLTYPE updateSome(Front* self, ID3D11Resource* resource, UINT part, const D3D11_BOX* box, const void* data, UINT row, UINT slice, UINT flags) {
    update<&C::UpdateSubresource1>(self, resource, part, box, data, row, slice, flags);
}

// ================ Names for stretches of commands ================
// Nobody reads them, and they say so to any game that asks.

INT STDMETHODCALLTYPE beginEvent(Front*, LPCWSTR) { return -1; }
INT STDMETHODCALLTYPE endEvent(Front*) { return -1; }
void STDMETHODCALLTYPE setMarker(Front*, LPCWSTR) {}
void STDMETHODCALLTYPE setMarkerInt(Front*, LPCWSTR, INT) {}
void STDMETHODCALLTYPE endEventInt(Front*) {}
WINBOOL STDMETHODCALLTYPE notRead(Front*) { return FALSE; }

// ================ Several threads ================

void STDMETHODCALLTYPE enter(Front* self) {
    Line& line = *at<Line>(self->line);
    if (line.guarded) Turn::take(line);
    now<Family::Multithread11, &ID3D11Multithread::Enter>(self);
}
void STDMETHODCALLTYPE leave(Front* self) {
    now<Family::Multithread11, &ID3D11Multithread::Leave>(self);
    Turn::leave(*at<Line>(self->line));
}
WINBOOL STDMETHODCALLTYPE setProtected(Front* self, WINBOOL on) {
    if (on) at<Line>(self->line)->guarded = TRUE;
    return WINBOOL(now<Family::Multithread11, &ID3D11Multithread::SetMultithreadProtected>(self, on));
}

// ================ DXGI ================
// The library with this name stays in the game: adapters and factories are its own.

IDXGIAdapter* adapterOf(Front* self) { return at<IDXGIAdapter>(at<Line>(self->line)->adapter); }

HRESULT STDMETHODCALLTYPE getAdapter(Front* self, IDXGIAdapter** out) {
    if (!out) return DXGI_ERROR_INVALID_CALL;
    *out = referenced(adapterOf(self));
    return S_OK;
}
HRESULT STDMETHODCALLTYPE parentOfDevice(Front* self, REFIID iid, void** out) { return adapterOf(self)->QueryInterface(iid, out); }
HRESULT STDMETHODCALLTYPE createSurfaces(Front* self, const DXGI_SURFACE_DESC* desc, UINT count, DXGI_USAGE usage, const DXGI_SHARED_RESOURCE*, IDXGISurface** out) {
    if (!out) return DXGI_ERROR_INVALID_CALL;
    for (UINT i = 0; i < count; i++) {
        const HRESULT hr = HRESULT(now<Family::DxgiDevice11, &IDXGIDevice::CreateSurface>(self, desc, 1u, usage, 0u, &out[i]));
        if (FAILED(hr)) {
            while (i--) out[i]->Release();
            return hr;
        }
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE residency(Front*, IUnknown* const*, DXGI_RESIDENCY* out, UINT count) {
    std::fill_n(out, count, DXGI_RESIDENCY_FULLY_RESIDENT);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE offer(Front*, UINT, IDXGIResource* const*, DXGI_OFFER_RESOURCE_PRIORITY) { return S_OK; }
HRESULT STDMETHODCALLTYPE offer1(Front*, UINT, IDXGIResource* const*, DXGI_OFFER_RESOURCE_PRIORITY, UINT) { return S_OK; }
HRESULT STDMETHODCALLTYPE reclaim(Front*, UINT count, IDXGIResource* const*, WINBOOL* discarded) {
    if (discarded) std::fill_n(discarded, count, FALSE);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE reclaim1(Front*, UINT count, IDXGIResource* const*, DXGI_RECLAIM_RESOURCE_RESULTS* results) {
    if (results) std::fill_n(results, count, DXGI_RECLAIM_RESOURCE_RESULT_OK);
    return S_OK;
}

// The factory a swap chain was made with is kept under this name.
constexpr const GUID& FACTORY = IID_SwapChainMaker;

HRESULT STDMETHODCALLTYPE makeSwapChain(Front* self, IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput*, IDXGISwapChain1** out) {
    const HRESULT hr = HRESULT(now<Family::Maker11, &ISwapChainMaker::MakeSwapChain>(self, 0u, window, desc, fullscreen, 0u, out));
    if (SUCCEEDED(hr)) keep(reinterpret_cast<Front*>(*out), FACTORY, factory);
    return hr;
}
HRESULT STDMETHODCALLTYPE parentOfChain(Front* self, REFIID iid, void** out) {
    Com<IUnknown> factory;
    *factory.put() = kept(self, FACTORY);
    return factory ? factory->QueryInterface(iid, out) : E_NOINTERFACE;
}
HRESULT STDMETHODCALLTYPE outputOf(Front* self, IDXGIOutput** out) { return adapterOf(self)->EnumOutputs(0, out); }
HRESULT STDMETHODCALLTYPE setFullscreen(Front* self, WINBOOL on, IDXGIOutput*) {
    return HRESULT(now<Family::SwapChain11, &IDXGISwapChain::SetFullscreenState>(self, on, 0u));
}
HRESULT STDMETHODCALLTYPE getFullscreen(Front* self, WINBOOL* on, IDXGIOutput** target) {
    WINBOOL filling = FALSE;
    const HRESULT hr = HRESULT(now<Family::SwapChain11, &IDXGISwapChain::GetFullscreenState>(self, &filling, 0u));
    if (on) *on = filling;
    if (target) {
        *target = nullptr;
        if (filling) outputOf(self, target);
    }
    return hr;
}

// ================ What is kept with an object ================

// T is what the methods are of, which the headers name once for all its kinds.
template <Family F, class T>
struct Private {
    static HRESULT STDMETHODCALLTYPE setObject(Front* self, REFGUID name, const IUnknown* object) {
        now<F, &T::SetPrivateData>(self, &name, 0u, 0u);
        keep(self, name, const_cast<IUnknown*>(object));
        return S_OK;
    }
    static HRESULT STDMETHODCALLTYPE set(Front* self, REFGUID name, UINT size, const void* data) {
        keep(self, name, nullptr);
        return HRESULT(now<F, &T::SetPrivateData>(self, &name, size, data));
    }
    static HRESULT STDMETHODCALLTYPE get(Front* self, REFGUID name, UINT* size, void* data) {
        Com<IUnknown> object;
        *object.put() = kept(self, name);
        if (!object) return HRESULT(now<F, &T::GetPrivateData>(self, &name, size, data));
        if (!size) return E_INVALIDARG;
        const UINT room = std::exchange(*size, UINT(sizeof(IUnknown*)));
        if (!data) return S_OK;
        if (room < sizeof(IUnknown*)) return DXGI_ERROR_MORE_DATA;
        *static_cast<IUnknown**>(data) = object.take();
        return S_OK;
    }
    static void put(Table& t) {
        t.put<F, &T::SetPrivateData>(&set);
        t.put<F, &T::SetPrivateDataInterface>(&setObject);
        t.put<F, &T::GetPrivateData>(&get);
    }
};

// ================ The tables ================

Table tables[FAMILIES + 1];

Table& table(Family f) { return tables[uint32_t(f)]; }

void unread(Table& t) {
    constexpr Family F = Family::Context11;
    t.put<F, &C::IsAnnotationEnabled>(&notRead);
    t.put<F, &C::SetMarkerInt>(&setMarkerInt);
    t.put<F, &C::BeginEventInt>(&setMarkerInt);
    t.put<F, &C::EndEvent>(&endEventInt);
    Private<F, ID3D11DeviceChild>::put(t);
}

void fillContext(Table& t) {
    constexpr Family F = Family::Context11;
#define X(S, Kind)                                                                              \
    t.put<F, &C::S##SetConstantBuffers>(&setObjects<&C::S##SetConstantBuffers, ID3D11Buffer>); \
    t.put<F, &C::S##SetConstantBuffers1>(&setConstants<&C::S##SetConstantBuffers1>);           \
    t.put<F, &C::S##SetShaderResources>(&setObjects<&C::S##SetShaderResources, ID3D11ShaderResourceView>); \
    t.put<F, &C::S##SetSamplers>(&setObjects<&C::S##SetSamplers, ID3D11SamplerState>);         \
    t.put<F, &C::S##SetShader>(&setShader<&C::S##SetShader, ID3D11##Kind##Shader>);
    X(VS, Vertex)
    X(PS, Pixel)
    X(GS, Geometry)
    X(HS, Hull)
    X(DS, Domain)
    X(CS, Compute)
#undef X
    t.wait<F, &C::DrawIndexed, &C::Draw, &C::DrawIndexedInstanced, &C::DrawInstanced, &C::DrawAuto, &C::DrawIndexedInstancedIndirect, &C::DrawInstancedIndirect,
           &C::Dispatch, &C::DispatchIndirect, &C::IASetInputLayout, &C::IASetIndexBuffer, &C::IASetPrimitiveTopology, &C::Begin, &C::End, &C::SetPredication,
           &C::OMSetDepthStencilState, &C::RSSetState, &C::CopyResource, &C::CopyStructureCount, &C::ClearDepthStencilView, &C::GenerateMips, &C::SetResourceMinLOD,
           &C::ResolveSubresource, &C::ClearState, &C::DiscardResource, &C::DiscardView, &C::ExecuteCommandList>();
    t.put<F, &C::IASetVertexBuffers>(&setVertices);
    t.put<F, &C::SOSetTargets>(&setStreams);
    t.put<F, &C::OMSetRenderTargets>(&setTargets);
    t.put<F, &C::OMSetRenderTargetsAndUnorderedAccessViews>(&setTargetsAndMore);
    t.put<F, &C::CSSetUnorderedAccessViews>(&setWritten);
    t.put<F, &C::OMSetBlendState>(&setBlend);
    t.put<F, &C::RSSetViewports>(&setViewports);
    t.put<F, &C::RSSetScissorRects>(&setScissors);
    t.put<F, &C::ClearRenderTargetView>(&clearTarget);
    t.put<F, &C::ClearUnorderedAccessViewUint>(&clearNumbers);
    t.put<F, &C::ClearUnorderedAccessViewFloat>(&clearFloats);
    t.put<F, &C::ClearView>(&clearParts);
    t.put<F, &C::CopySubresourceRegion>(&copyRegion);
    t.put<F, &C::CopySubresourceRegion1>(&copyRegion1);
    t.put<F, &C::Map>(&map);
    t.put<F, &C::Unmap>(&unmap);
    t.put<F, &C::UpdateSubresource>(&updateAll);
    t.put<F, &C::UpdateSubresource1>(&updateSome);
}

template <Family... F>
void keepObjects() {
    (Private<F, ID3D11DeviceChild>::put(table(F)), ...);
}
template <Family... F>
void keepObjectsOfDxgi() {
    (Private<F, IDXGIObject>::put(table(F)), ...);
}

}  // namespace

void fillTables(uint32_t (&out)[FAMILIES + 1]) {
#define X(name, methods, waits) table(Family::name).fill<Family::name>();
    GD_FAMILIES_11(X)
#undef X
    // One that records has a context of its own in the engine, and all of its commands go there at once.
    tables[RECORDS].fill<Family::Context11>();
    fillContext(table(Family::Context11));
    unread(table(Family::Context11));
    unread(tables[RECORDS]);

    keepObjects<Family::Buffer11, Family::Line11, Family::Flat11, Family::Deep11, Family::Srv11, Family::Uav11, Family::Rtv11, Family::Dsv11, Family::Blend11,
                Family::Depth11, Family::Raster11, Family::Sampler11, Family::Child11, Family::Query11, Family::List11, Family::Linkage11>();
    keepObjectsOfDxgi<Family::DxgiDevice11, Family::DxgiResource11, Family::DxgiSurface11, Family::KeyedMutex11, Family::SwapChain11>();
    Private<Family::Device11, ID3D11Device>::put(table(Family::Device11));

    {
        constexpr Family F = Family::Annotation11;
        Table& t = table(F);
        t.put<F, &ID3DUserDefinedAnnotation::BeginEvent>(&beginEvent);
        t.put<F, &ID3DUserDefinedAnnotation::EndEvent>(&endEvent);
        t.put<F, &ID3DUserDefinedAnnotation::SetMarker>(&setMarker);
        t.put<F, &ID3DUserDefinedAnnotation::GetStatus>(&notRead);
    }
    {
        constexpr Family F = Family::Multithread11;
        Table& t = table(F);
        t.put<F, &ID3D11Multithread::Enter>(&enter);
        t.put<F, &ID3D11Multithread::Leave>(&leave);
        t.put<F, &ID3D11Multithread::SetMultithreadProtected>(&setProtected);
    }
    {
        constexpr Family F = Family::DxgiDevice11;
        Table& t = table(F);
        t.put<F, &IDXGIDevice::GetAdapter>(&getAdapter);
        t.put<F, &IDXGIObject::GetParent>(&parentOfDevice);
        t.put<F, &IDXGIDevice::CreateSurface>(&createSurfaces);
        t.put<F, &IDXGIDevice::QueryResourceResidency>(&residency);
        t.put<F, &IDXGIDevice2::OfferResources>(&offer);
        t.put<F, &IDXGIDevice2::ReclaimResources>(&reclaim);
        t.put<F, &IDXGIDevice4::OfferResources1>(&offer1);
        t.put<F, &IDXGIDevice4::ReclaimResources1>(&reclaim1);
    }
    table(Family::Maker11).put<Family::Maker11, &ISwapChainMaker::MakeSwapChain>(&makeSwapChain);
    {
        constexpr Family F = Family::SwapChain11;
        Table& t = table(F);
        t.put<F, &IDXGIObject::GetParent>(&parentOfChain);
        t.put<F, &IDXGISwapChain::GetContainingOutput>(&outputOf);
        t.put<F, &IDXGISwapChain::SetFullscreenState>(&setFullscreen);
        t.put<F, &IDXGISwapChain::GetFullscreenState>(&getFullscreen);
    }
#define X(name, methods, waits) out[uint32_t(Family::name)] = table(Family::name);
    GD_FAMILIES_11(X)
#undef X
    out[RECORDS] = tables[RECORDS];
}

HRESULT createDevice11(IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, ID3D11Device** out) {
    Com<IDXGIAdapter> chosen = adapter;
    if (!chosen) chosen = firstAdapter();
    if (!chosen) return DXGI_ERROR_UNSUPPORTED;
    const uint32_t words[] = {flags, addressOf(levels), count, addressOf(out)};
    const HRESULT hr = HRESULT(cross(CREATE_11, words));
    // For as long as anything of the device is left, which only the engine knows.
    if (SUCCEEDED(hr) && out && *out) at<Line>(reinterpret_cast<Front*>(*out)->line)->adapter = addressOf(chosen.take());
    return hr;
}

}  // namespace gd::split
