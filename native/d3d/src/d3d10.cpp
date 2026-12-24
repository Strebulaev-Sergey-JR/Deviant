#include "d3d10.h"

#include "context.h"
#include "device.h"
#include "log.h"

#include <d3d10_1.h>

#include <algorithm>
#include <type_traits>

namespace gd {
namespace {

// ================ From one to the other ================

// The two number the uses of a resource alike but for two of them.
UINT miscTo11(UINT f) {
    return (f & 7) | (f & D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX ? UINT(D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) : 0) |
           (f & D3D10_RESOURCE_MISC_GDI_COMPATIBLE ? UINT(D3D11_RESOURCE_MISC_GDI_COMPATIBLE) : 0);
}
UINT miscTo10(UINT f) {
    return (f & 7) | (f & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX ? UINT(D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX) : 0) |
           (f & D3D11_RESOURCE_MISC_GDI_COMPATIBLE ? UINT(D3D10_RESOURCE_MISC_GDI_COMPATIBLE) : 0);
}

// The same numbers in the same places under another name.
template <class To, class From>
To same(const From& from) {
    static_assert(sizeof(To) == sizeof(From) && std::is_trivially_copyable_v<From>);
    To to;
    memcpy(&to, &from, sizeof to);
    return to;
}
template <class To, class From>
const To* sameAt(const From* from) {
    static_assert(sizeof(To) == sizeof(From));
    return reinterpret_cast<const To*>(from);
}

D3D11_BLEND_DESC1 blendTo11(const D3D10_BLEND_DESC& d) {
    D3D11_BLEND_DESC1 to = {};
    to.AlphaToCoverageEnable = d.AlphaToCoverageEnable;
    to.IndependentBlendEnable = TRUE;
    for (int i = 0; i < 8; i++)
        to.RenderTarget[i] = {d.BlendEnable[i], FALSE, D3D11_BLEND(d.SrcBlend), D3D11_BLEND(d.DestBlend), D3D11_BLEND_OP(d.BlendOp), D3D11_BLEND(d.SrcBlendAlpha),
                              D3D11_BLEND(d.DestBlendAlpha), D3D11_BLEND_OP(d.BlendOpAlpha), D3D11_LOGIC_OP_NOOP, d.RenderTargetWriteMask[i]};
    return to;
}
D3D11_BLEND_DESC1 blendTo11(const D3D10_BLEND_DESC1& d) {
    D3D11_BLEND_DESC1 to = {};
    to.AlphaToCoverageEnable = d.AlphaToCoverageEnable;
    to.IndependentBlendEnable = d.IndependentBlendEnable;
    for (int i = 0; i < 8; i++) {
        auto& t = d.RenderTarget[i];
        to.RenderTarget[i] = {t.BlendEnable, FALSE, D3D11_BLEND(t.SrcBlend), D3D11_BLEND(t.DestBlend), D3D11_BLEND_OP(t.BlendOp), D3D11_BLEND(t.SrcBlendAlpha),
                              D3D11_BLEND(t.DestBlendAlpha), D3D11_BLEND_OP(t.BlendOpAlpha), D3D11_LOGIC_OP_NOOP, t.RenderTargetWriteMask};
    }
    return to;
}

// Turns an object of 11 that was just made or got into its face, passing the reference on.
template <class Old, class New>
void pass(New* from, Old** out) {
    if (!out) {
        if (from) from->Release();
        return;
    }
    *out = nullptr;
    if (!from) return;
    from->QueryInterface(__uuidof(Old), reinterpret_cast<void**>(out));
    from->Release();
}

// ================ The faces ================

// What every one of them has. [Interfaces] are all that the face answers to.
template <class Owner, class Interface, class... Interfaces>
class FaceOf : public Interface, public Face {
public:
    FaceOf(Owner* owner, Device* device) : owner(owner), device(device) {}

    HRESULT ask(REFIID iid, void** out) override {
        if (!(iid == __uuidof(Interface) || iid == __uuidof(ID3D10DeviceChild) || (... || (iid == __uuidof(Interfaces))))) return E_NOINTERFACE;
        *out = static_cast<Interface*>(this);
        owner->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return owner->QueryInterface(iid, out); }
    ULONG STDMETHODCALLTYPE AddRef() override { return owner->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return owner->Release(); }
    void STDMETHODCALLTYPE GetDevice(ID3D10Device** out) override { device->QueryInterface(__uuidof(ID3D10Device), reinterpret_cast<void**>(out)); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return owner->GetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return owner->SetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* object) override { return owner->SetPrivateDataInterface(guid, object); }

    Owner* const owner;
    Device* const device;
};

template <class Owner, class Interface>
class ResourceFace : public FaceOf<Owner, Interface, ID3D10Resource> {
public:
    using FaceOf<Owner, Interface, ID3D10Resource>::FaceOf;
    void STDMETHODCALLTYPE GetType(D3D10_RESOURCE_DIMENSION* out) override {
        D3D11_RESOURCE_DIMENSION d;
        this->owner->GetType(&d);
        *out = D3D10_RESOURCE_DIMENSION(d);
    }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT priority) override { this->owner->SetEvictionPriority(priority); }
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return this->owner->GetEvictionPriority(); }

protected:
    HRESULT map(UINT subresource, D3D10_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE& m) {
        return this->device->immediate().Map(this->owner, subresource, D3D11_MAP(type), flags, &m);
    }
    void unmap(UINT subresource) { this->device->immediate().Unmap(this->owner, subresource); }
};

class BufferFace final : public ResourceFace<ID3D11Buffer, ID3D10Buffer> {
public:
    using ResourceFace::ResourceFace;
    HRESULT STDMETHODCALLTYPE Map(D3D10_MAP type, UINT flags, void** out) override {
        D3D11_MAPPED_SUBRESOURCE m = {};
        HRESULT hr = map(0, type, flags, m);
        if (out) *out = m.pData;
        return hr;
    }
    void STDMETHODCALLTYPE Unmap() override { unmap(0); }
    void STDMETHODCALLTYPE GetDesc(D3D10_BUFFER_DESC* out) override {
        D3D11_BUFFER_DESC d;
        owner->GetDesc(&d);
        *out = {d.ByteWidth, D3D10_USAGE(d.Usage), d.BindFlags, d.CPUAccessFlags, miscTo10(d.MiscFlags)};
    }
};

class Texture1DFace final : public ResourceFace<ID3D11Texture1D, ID3D10Texture1D> {
public:
    using ResourceFace::ResourceFace;
    HRESULT STDMETHODCALLTYPE Map(UINT subresource, D3D10_MAP type, UINT flags, void** out) override {
        D3D11_MAPPED_SUBRESOURCE m = {};
        HRESULT hr = map(subresource, type, flags, m);
        if (out) *out = m.pData;
        return hr;
    }
    void STDMETHODCALLTYPE Unmap(UINT subresource) override { unmap(subresource); }
    void STDMETHODCALLTYPE GetDesc(D3D10_TEXTURE1D_DESC* out) override {
        D3D11_TEXTURE1D_DESC d;
        owner->GetDesc(&d);
        *out = same<D3D10_TEXTURE1D_DESC>(d);
        out->MiscFlags = miscTo10(d.MiscFlags);
    }
};

class Texture2DFace final : public ResourceFace<ID3D11Texture2D1, ID3D10Texture2D> {
public:
    using ResourceFace::ResourceFace;
    HRESULT STDMETHODCALLTYPE Map(UINT subresource, D3D10_MAP type, UINT flags, D3D10_MAPPED_TEXTURE2D* out) override {
        D3D11_MAPPED_SUBRESOURCE m = {};
        HRESULT hr = map(subresource, type, flags, m);
        if (out) *out = {m.pData, m.RowPitch};
        return hr;
    }
    void STDMETHODCALLTYPE Unmap(UINT subresource) override { unmap(subresource); }
    void STDMETHODCALLTYPE GetDesc(D3D10_TEXTURE2D_DESC* out) override {
        D3D11_TEXTURE2D_DESC d;
        owner->GetDesc(&d);
        *out = same<D3D10_TEXTURE2D_DESC>(d);
        out->MiscFlags = miscTo10(d.MiscFlags);
    }
};

class Texture3DFace final : public ResourceFace<ID3D11Texture3D1, ID3D10Texture3D> {
public:
    using ResourceFace::ResourceFace;
    HRESULT STDMETHODCALLTYPE Map(UINT subresource, D3D10_MAP type, UINT flags, D3D10_MAPPED_TEXTURE3D* out) override {
        D3D11_MAPPED_SUBRESOURCE m = {};
        HRESULT hr = map(subresource, type, flags, m);
        if (out) *out = {m.pData, m.RowPitch, m.DepthPitch};
        return hr;
    }
    void STDMETHODCALLTYPE Unmap(UINT subresource) override { unmap(subresource); }
    void STDMETHODCALLTYPE GetDesc(D3D10_TEXTURE3D_DESC* out) override {
        D3D11_TEXTURE3D_DESC d;
        owner->GetDesc(&d);
        *out = same<D3D10_TEXTURE3D_DESC>(d);
        out->MiscFlags = miscTo10(d.MiscFlags);
    }
};

template <class Owner, class Interface, class... Interfaces>
class ViewFace : public FaceOf<Owner, Interface, ID3D10View, Interfaces...> {
public:
    using FaceOf<Owner, Interface, ID3D10View, Interfaces...>::FaceOf;
    void STDMETHODCALLTYPE GetResource(ID3D10Resource** out) override {
        ID3D11Resource* r = nullptr;
        this->owner->GetResource(&r);
        pass(r, out);
    }
};

class SrvFace final : public ViewFace<ID3D11ShaderResourceView1, ID3D10ShaderResourceView1, ID3D10ShaderResourceView> {
public:
    using ViewFace::ViewFace;
    void STDMETHODCALLTYPE GetDesc(D3D10_SHADER_RESOURCE_VIEW_DESC* out) override {
        D3D11_SHADER_RESOURCE_VIEW_DESC d;
        owner->GetDesc(&d);
        memcpy(out, &d, sizeof *out);
        // The first version knows no lists of cubes.
        if (d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY) out->ViewDimension = D3D10_SRV_DIMENSION_TEXTURECUBE;
    }
    void STDMETHODCALLTYPE GetDesc1(D3D10_SHADER_RESOURCE_VIEW_DESC1* out) override {
        D3D11_SHADER_RESOURCE_VIEW_DESC d;
        owner->GetDesc(&d);
        memcpy(out, &d, sizeof *out);
    }
};

class RtvFace final : public ViewFace<ID3D11RenderTargetView1, ID3D10RenderTargetView> {
public:
    using ViewFace::ViewFace;
    void STDMETHODCALLTYPE GetDesc(D3D10_RENDER_TARGET_VIEW_DESC* out) override {
        D3D11_RENDER_TARGET_VIEW_DESC d;
        owner->GetDesc(&d);
        *out = same<D3D10_RENDER_TARGET_VIEW_DESC>(d);
    }
};

class DsvFace final : public ViewFace<ID3D11DepthStencilView, ID3D10DepthStencilView> {
public:
    using ViewFace::ViewFace;
    void STDMETHODCALLTYPE GetDesc(D3D10_DEPTH_STENCIL_VIEW_DESC* out) override {
        D3D11_DEPTH_STENCIL_VIEW_DESC d;
        owner->GetDesc(&d);
        out->Format = d.Format;
        out->ViewDimension = D3D10_DSV_DIMENSION(d.ViewDimension);
        static_assert(sizeof out->Texture2DArray == sizeof d.Texture2DArray);
        memcpy(&out->Texture2DArray, &d.Texture2DArray, sizeof d.Texture2DArray);
    }
};

class BlendFace final : public FaceOf<ID3D11BlendState1, ID3D10BlendState1, ID3D10BlendState> {
public:
    using FaceOf::FaceOf;
    void STDMETHODCALLTYPE GetDesc(D3D10_BLEND_DESC* out) override {
        D3D11_BLEND_DESC1 d;
        owner->GetDesc1(&d);
        auto& t = d.RenderTarget[0];
        *out = {};
        out->AlphaToCoverageEnable = d.AlphaToCoverageEnable;
        out->SrcBlend = D3D10_BLEND(t.SrcBlend);
        out->DestBlend = D3D10_BLEND(t.DestBlend);
        out->BlendOp = D3D10_BLEND_OP(t.BlendOp);
        out->SrcBlendAlpha = D3D10_BLEND(t.SrcBlendAlpha);
        out->DestBlendAlpha = D3D10_BLEND(t.DestBlendAlpha);
        out->BlendOpAlpha = D3D10_BLEND_OP(t.BlendOpAlpha);
        for (int i = 0; i < 8; i++) {
            out->BlendEnable[i] = d.RenderTarget[i].BlendEnable;
            out->RenderTargetWriteMask[i] = d.RenderTarget[i].RenderTargetWriteMask;
        }
    }
    void STDMETHODCALLTYPE GetDesc1(D3D10_BLEND_DESC1* out) override {
        D3D11_BLEND_DESC1 d;
        owner->GetDesc1(&d);
        *out = {};
        out->AlphaToCoverageEnable = d.AlphaToCoverageEnable;
        out->IndependentBlendEnable = d.IndependentBlendEnable;
        for (int i = 0; i < 8; i++) {
            auto& t = d.RenderTarget[i];
            out->RenderTarget[i] = {t.BlendEnable, D3D10_BLEND(t.SrcBlend), D3D10_BLEND(t.DestBlend), D3D10_BLEND_OP(t.BlendOp), D3D10_BLEND(t.SrcBlendAlpha),
                                    D3D10_BLEND(t.DestBlendAlpha), D3D10_BLEND_OP(t.BlendOpAlpha), t.RenderTargetWriteMask};
        }
    }
};

template <class Owner, class Interface, class Desc11, class Desc10>
class StateFace final : public FaceOf<Owner, Interface> {
public:
    using FaceOf<Owner, Interface>::FaceOf;
    void STDMETHODCALLTYPE GetDesc(Desc10* out) override {
        Desc11 d;
        this->owner->GetDesc(&d);
        *out = same<Desc10>(d);
    }
};
using DepthFace = StateFace<ID3D11DepthStencilState, ID3D10DepthStencilState, D3D11_DEPTH_STENCIL_DESC, D3D10_DEPTH_STENCIL_DESC>;
using RasterFace = StateFace<ID3D11RasterizerState2, ID3D10RasterizerState, D3D11_RASTERIZER_DESC, D3D10_RASTERIZER_DESC>;
using SamplerFace = StateFace<ID3D11SamplerState, ID3D10SamplerState, D3D11_SAMPLER_DESC, D3D10_SAMPLER_DESC>;

template <class Owner, class Interface>
class PlainFace final : public FaceOf<Owner, Interface> {
public:
    using FaceOf<Owner, Interface>::FaceOf;
};
using LayoutFace = PlainFace<ID3D11InputLayout, ID3D10InputLayout>;
using VertexFace = PlainFace<ID3D11VertexShader, ID3D10VertexShader>;
using GeometryFace = PlainFace<ID3D11GeometryShader, ID3D10GeometryShader>;
using PixelFace = PlainFace<ID3D11PixelShader, ID3D10PixelShader>;

class QueryFace final : public FaceOf<ID3D11Query1, ID3D10Predicate, ID3D10Query, ID3D10Asynchronous> {
public:
    using FaceOf::FaceOf;
    void STDMETHODCALLTYPE Begin() override { device->immediate().Begin(owner); }
    void STDMETHODCALLTYPE End() override { device->immediate().End(owner); }
    UINT STDMETHODCALLTYPE GetDataSize() override {
        D3D11_QUERY_DESC d;
        owner->GetDesc(&d);
        // There were no counts of tessellation and computing yet, which come last.
        return d.Query == D3D11_QUERY_PIPELINE_STATISTICS ? sizeof(D3D10_QUERY_DATA_PIPELINE_STATISTICS) : owner->GetDataSize();
    }
    HRESULT STDMETHODCALLTYPE GetData(void* data, UINT size, UINT flags) override {
        union {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS largest;
            BYTE bytes[sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS)];
        } all;
        HRESULT hr = device->immediate().GetData(owner, data ? all.bytes : nullptr, data ? owner->GetDataSize() : 0, flags);
        if (hr == S_OK && data) memcpy(data, all.bytes, std::min(size, GetDataSize()));
        return hr;
    }
    void STDMETHODCALLTYPE GetDesc(D3D10_QUERY_DESC* out) override {
        D3D11_QUERY_DESC d;
        owner->GetDesc(&d);
        *out = same<D3D10_QUERY_DESC>(d);
    }
};

Face* faceOf(ID3D11Buffer* o, Device* d) { return new BufferFace(o, d); }
Face* faceOf(ID3D11Texture1D* o, Device* d) { return new Texture1DFace(o, d); }
Face* faceOf(ID3D11Texture2D1* o, Device* d) { return new Texture2DFace(o, d); }
Face* faceOf(ID3D11Texture3D1* o, Device* d) { return new Texture3DFace(o, d); }
Face* faceOf(ID3D11ShaderResourceView1* o, Device* d) { return new SrvFace(o, d); }
Face* faceOf(ID3D11RenderTargetView1* o, Device* d) { return new RtvFace(o, d); }
Face* faceOf(ID3D11DepthStencilView* o, Device* d) { return new DsvFace(o, d); }
Face* faceOf(ID3D11BlendState1* o, Device* d) { return new BlendFace(o, d); }
Face* faceOf(ID3D11DepthStencilState* o, Device* d) { return new DepthFace(o, d); }
Face* faceOf(ID3D11RasterizerState2* o, Device* d) { return new RasterFace(o, d); }
Face* faceOf(ID3D11SamplerState* o, Device* d) { return new SamplerFace(o, d); }
Face* faceOf(ID3D11InputLayout* o, Device* d) { return new LayoutFace(o, d); }
Face* faceOf(ID3D11VertexShader* o, Device* d) { return new VertexFace(o, d); }
Face* faceOf(ID3D11GeometryShader* o, Device* d) { return new GeometryFace(o, d); }
Face* faceOf(ID3D11PixelShader* o, Device* d) { return new PixelFace(o, d); }
Face* faceOf(ID3D11Query1* o, Device* d) { return new QueryFace(o, d); }

// ---- What the game hands back ----
// All of these are faces made here, so nothing has to be asked.

template <class FaceClass, class Interface>
auto ownerOf(Interface* p) {
    return p ? static_cast<FaceClass*>(p)->owner : nullptr;
}
ID3D11Buffer* own(ID3D10Buffer* p) { return ownerOf<BufferFace>(p); }
ID3D11ShaderResourceView* own(ID3D10ShaderResourceView* p) { return ownerOf<SrvFace>(static_cast<ID3D10ShaderResourceView1*>(p)); }
ID3D11RenderTargetView* own(ID3D10RenderTargetView* p) { return ownerOf<RtvFace>(p); }
ID3D11DepthStencilView* own(ID3D10DepthStencilView* p) { return ownerOf<DsvFace>(p); }
ID3D11BlendState* own(ID3D10BlendState* p) { return ownerOf<BlendFace>(static_cast<ID3D10BlendState1*>(p)); }
ID3D11DepthStencilState* own(ID3D10DepthStencilState* p) { return ownerOf<DepthFace>(p); }
ID3D11RasterizerState* own(ID3D10RasterizerState* p) { return ownerOf<RasterFace>(p); }
ID3D11SamplerState* own(ID3D10SamplerState* p) { return ownerOf<SamplerFace>(p); }
ID3D11InputLayout* own(ID3D10InputLayout* p) { return ownerOf<LayoutFace>(p); }
ID3D11VertexShader* own(ID3D10VertexShader* p) { return ownerOf<VertexFace>(p); }
ID3D11GeometryShader* own(ID3D10GeometryShader* p) { return ownerOf<GeometryFace>(p); }
ID3D11PixelShader* own(ID3D10PixelShader* p) { return ownerOf<PixelFace>(p); }
ID3D11Resource* own(ID3D10Resource* p) {
    if (!p) return nullptr;
    D3D10_RESOURCE_DIMENSION d;
    p->GetType(&d);
    switch (d) {
    case D3D10_RESOURCE_DIMENSION_BUFFER: return static_cast<BufferFace*>(static_cast<ID3D10Buffer*>(p))->owner;
    case D3D10_RESOURCE_DIMENSION_TEXTURE1D: return static_cast<Texture1DFace*>(static_cast<ID3D10Texture1D*>(p))->owner;
    case D3D10_RESOURCE_DIMENSION_TEXTURE2D: return static_cast<Texture2DFace*>(static_cast<ID3D10Texture2D*>(p))->owner;
    default: return static_cast<Texture3DFace*>(static_cast<ID3D10Texture3D*>(p))->owner;
    }
}

// Up to as many as any stage has places for.
template <class New, UINT MOST, class Old>
struct Owners {
    Owners(UINT count, Old* const* from) {
        for (UINT i = 0; i < std::min(count, MOST); i++) all[i] = from ? own(from[i]) : nullptr;
    }
    New* all[MOST];
};

// ================ The device ================

class DeviceFace final : public ID3D10Device1, public Face {
public:
    explicit DeviceFace(Device* device) : d_(*device), c_(device->immediate()) {}

    HRESULT ask(REFIID iid, void** out) override {
        if (iid != __uuidof(ID3D10Device) && iid != __uuidof(ID3D10Device1)) return E_NOINTERFACE;
        *out = static_cast<ID3D10Device1*>(this);
        d_.AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return d_.QueryInterface(iid, out); }
    ULONG STDMETHODCALLTYPE AddRef() override { return d_.AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return d_.Release(); }

// One for each stage that Direct3D 10 has.
#define STAGE(S, Kind)                                                                                                           \
    void STDMETHODCALLTYPE S##SetShader(ID3D10##Kind##Shader* shader) override { c_.S##SetShader(own(shader), nullptr, 0); }     \
    void STDMETHODCALLTYPE S##GetShader(ID3D10##Kind##Shader** out) override {                                                   \
        ID3D11##Kind##Shader* got = nullptr;                                                                                     \
        c_.S##GetShader(&got, nullptr, nullptr);                                                                                 \
        pass(got, out);                                                                                                          \
    }                                                                                                                            \
    void STDMETHODCALLTYPE S##SetConstantBuffers(UINT start, UINT count, ID3D10Buffer* const* from) override {                   \
        c_.S##SetConstantBuffers(start, count, Owners<ID3D11Buffer, 14, ID3D10Buffer>(count, from).all);                         \
    }                                                                                                                            \
    void STDMETHODCALLTYPE S##GetConstantBuffers(UINT start, UINT count, ID3D10Buffer** out) override {                          \
        ID3D11Buffer* got[14] = {};                                                                                              \
        c_.S##GetConstantBuffers(start, std::min(count, 14u), got);                                                              \
        for (UINT i = 0; i < std::min(count, 14u); i++) pass(got[i], &out[i]);                                                   \
    }                                                                                                                            \
    void STDMETHODCALLTYPE S##SetShaderResources(UINT start, UINT count, ID3D10ShaderResourceView* const* from) override {       \
        c_.S##SetShaderResources(start, count, Owners<ID3D11ShaderResourceView, 128, ID3D10ShaderResourceView>(count, from).all); \
    }                                                                                                                            \
    void STDMETHODCALLTYPE S##GetShaderResources(UINT start, UINT count, ID3D10ShaderResourceView** out) override {              \
        ID3D11ShaderResourceView* got[128] = {};                                                                                 \
        c_.S##GetShaderResources(start, std::min(count, 128u), got);                                                             \
        for (UINT i = 0; i < std::min(count, 128u); i++) pass(got[i], &out[i]);                                                  \
    }                                                                                                                            \
    void STDMETHODCALLTYPE S##SetSamplers(UINT start, UINT count, ID3D10SamplerState* const* from) override {                    \
        c_.S##SetSamplers(start, count, Owners<ID3D11SamplerState, 16, ID3D10SamplerState>(count, from).all);                    \
    }                                                                                                                            \
    void STDMETHODCALLTYPE S##GetSamplers(UINT start, UINT count, ID3D10SamplerState** out) override {                           \
        ID3D11SamplerState* got[16] = {};                                                                                        \
        c_.S##GetSamplers(start, std::min(count, 16u), got);                                                                     \
        for (UINT i = 0; i < std::min(count, 16u); i++) pass(got[i], &out[i]);                                                   \
    }
    STAGE(VS, Vertex)
    STAGE(GS, Geometry)
    STAGE(PS, Pixel)
#undef STAGE

    void STDMETHODCALLTYPE DrawIndexed(UINT count, UINT first, INT base) override { c_.DrawIndexed(count, first, base); }
    void STDMETHODCALLTYPE Draw(UINT count, UINT first) override { c_.Draw(count, first); }
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT count, UINT instances, UINT first, INT base, UINT firstInstance) override {
        c_.DrawIndexedInstanced(count, instances, first, base, firstInstance);
    }
    void STDMETHODCALLTYPE DrawInstanced(UINT count, UINT instances, UINT first, UINT firstInstance) override { c_.DrawInstanced(count, instances, first, firstInstance); }
    void STDMETHODCALLTYPE DrawAuto() override { c_.DrawAuto(); }

    void STDMETHODCALLTYPE IASetInputLayout(ID3D10InputLayout* layout) override { c_.IASetInputLayout(own(layout)); }
    void STDMETHODCALLTYPE IAGetInputLayout(ID3D10InputLayout** out) override {
        ID3D11InputLayout* got = nullptr;
        c_.IAGetInputLayout(&got);
        pass(got, out);
    }
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT start, UINT count, ID3D10Buffer* const* from, const UINT* strides, const UINT* offsets) override {
        c_.IASetVertexBuffers(start, count, Owners<ID3D11Buffer, 32, ID3D10Buffer>(count, from).all, strides, offsets);
    }
    void STDMETHODCALLTYPE IAGetVertexBuffers(UINT start, UINT count, ID3D10Buffer** out, UINT* strides, UINT* offsets) override {
        ID3D11Buffer* got[32] = {};
        count = std::min(count, 32u);
        c_.IAGetVertexBuffers(start, count, out ? got : nullptr, strides, offsets);
        for (UINT i = 0; out && i < count; i++) pass(got[i], &out[i]);
    }
    void STDMETHODCALLTYPE IASetIndexBuffer(ID3D10Buffer* buffer, DXGI_FORMAT format, UINT offset) override { c_.IASetIndexBuffer(own(buffer), format, offset); }
    void STDMETHODCALLTYPE IAGetIndexBuffer(ID3D10Buffer** out, DXGI_FORMAT* format, UINT* offset) override {
        ID3D11Buffer* got = nullptr;
        c_.IAGetIndexBuffer(out ? &got : nullptr, format, offset);
        if (out) pass(got, out);
    }
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY topology) override { c_.IASetPrimitiveTopology(topology); }
    void STDMETHODCALLTYPE IAGetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY* out) override { c_.IAGetPrimitiveTopology(out); }

    void STDMETHODCALLTYPE SetPredication(ID3D10Predicate* predicate, WINBOOL value) override {
        Com<ID3D11Predicate> p;
        if (predicate) predicate->QueryInterface(__uuidof(ID3D11Predicate), reinterpret_cast<void**>(p.put()));
        c_.SetPredication(p.get(), value);
    }
    void STDMETHODCALLTYPE GetPredication(ID3D10Predicate** out, WINBOOL* value) override {
        ID3D11Predicate* got = nullptr;
        c_.GetPredication(out ? &got : nullptr, value);
        if (out) pass(got, out);
    }

    void STDMETHODCALLTYPE OMSetRenderTargets(UINT count, ID3D10RenderTargetView* const* from, ID3D10DepthStencilView* depth) override {
        c_.OMSetRenderTargets(count, Owners<ID3D11RenderTargetView, 8, ID3D10RenderTargetView>(count, from).all, own(depth));
    }
    void STDMETHODCALLTYPE OMGetRenderTargets(UINT count, ID3D10RenderTargetView** out, ID3D10DepthStencilView** depth) override {
        ID3D11RenderTargetView* got[8] = {};
        ID3D11DepthStencilView* z = nullptr;
        count = std::min(count, 8u);
        c_.OMGetRenderTargets(count, out ? got : nullptr, depth ? &z : nullptr);
        for (UINT i = 0; out && i < count; i++) pass(got[i], &out[i]);
        if (depth) pass(z, depth);
    }
    void STDMETHODCALLTYPE OMSetBlendState(ID3D10BlendState* state, const FLOAT factor[4], UINT mask) override { c_.OMSetBlendState(own(state), factor, mask); }
    void STDMETHODCALLTYPE OMGetBlendState(ID3D10BlendState** out, FLOAT factor[4], UINT* mask) override {
        ID3D11BlendState* got = nullptr;
        c_.OMGetBlendState(out ? &got : nullptr, factor, mask);
        if (out) pass(got, out);
    }
    void STDMETHODCALLTYPE OMSetDepthStencilState(ID3D10DepthStencilState* state, UINT reference) override { c_.OMSetDepthStencilState(own(state), reference); }
    void STDMETHODCALLTYPE OMGetDepthStencilState(ID3D10DepthStencilState** out, UINT* reference) override {
        ID3D11DepthStencilState* got = nullptr;
        c_.OMGetDepthStencilState(out ? &got : nullptr, reference);
        if (out) pass(got, out);
    }
    void STDMETHODCALLTYPE SOSetTargets(UINT count, ID3D10Buffer* const* from, const UINT* offsets) override {
        c_.SOSetTargets(count, Owners<ID3D11Buffer, 4, ID3D10Buffer>(count, from).all, offsets);
    }
    void STDMETHODCALLTYPE SOGetTargets(UINT count, ID3D10Buffer** out, UINT* offsets) override {
        ID3D11Buffer* got[4] = {};
        count = std::min(count, 4u);
        c_.SOGetTargets(count, got);
        for (UINT i = 0; i < count; i++) {
            if (offsets) offsets[i] = 0;
            pass(got[i], out ? &out[i] : nullptr);
        }
    }

    void STDMETHODCALLTYPE RSSetState(ID3D10RasterizerState* state) override { c_.RSSetState(own(state)); }
    void STDMETHODCALLTYPE RSGetState(ID3D10RasterizerState** out) override {
        ID3D11RasterizerState* got = nullptr;
        c_.RSGetState(&got);
        pass(got, out);
    }
    void STDMETHODCALLTYPE RSSetViewports(UINT count, const D3D10_VIEWPORT* from) override {
        D3D11_VIEWPORT all[16];
        count = std::min(count, 16u);
        for (UINT i = 0; i < count; i++)
            all[i] = {float(from[i].TopLeftX), float(from[i].TopLeftY), float(from[i].Width), float(from[i].Height), from[i].MinDepth, from[i].MaxDepth};
        c_.RSSetViewports(count, all);
    }
    void STDMETHODCALLTYPE RSGetViewports(UINT* count, D3D10_VIEWPORT* out) override {
        D3D11_VIEWPORT all[16] = {};
        if (out) *count = std::min(*count, 16u);
        c_.RSGetViewports(count, out ? all : nullptr);
        for (UINT i = 0; out && i < *count; i++)
            out[i] = {INT(all[i].TopLeftX), INT(all[i].TopLeftY), UINT(all[i].Width), UINT(all[i].Height), all[i].MinDepth, all[i].MaxDepth};
    }
    void STDMETHODCALLTYPE RSSetScissorRects(UINT count, const D3D10_RECT* from) override { c_.RSSetScissorRects(count, from); }
    void STDMETHODCALLTYPE RSGetScissorRects(UINT* count, D3D10_RECT* out) override { c_.RSGetScissorRects(count, out); }

    void STDMETHODCALLTYPE CopySubresourceRegion(ID3D10Resource* to, UINT toSubresource, UINT x, UINT y, UINT z, ID3D10Resource* from, UINT fromSubresource,
                                                 const D3D10_BOX* box) override {
        c_.CopySubresourceRegion(own(to), toSubresource, x, y, z, own(from), fromSubresource, sameAt<D3D11_BOX>(box));
    }
    void STDMETHODCALLTYPE CopyResource(ID3D10Resource* to, ID3D10Resource* from) override { c_.CopyResource(own(to), own(from)); }
    void STDMETHODCALLTYPE UpdateSubresource(ID3D10Resource* to, UINT subresource, const D3D10_BOX* box, const void* data, UINT rowPitch, UINT slicePitch) override {
        c_.UpdateSubresource(own(to), subresource, sameAt<D3D11_BOX>(box), data, rowPitch, slicePitch);
    }
    void STDMETHODCALLTYPE ClearRenderTargetView(ID3D10RenderTargetView* view, const FLOAT color[4]) override { c_.ClearRenderTargetView(own(view), color); }
    void STDMETHODCALLTYPE ClearDepthStencilView(ID3D10DepthStencilView* view, UINT flags, FLOAT depth, UINT8 stencil) override {
        c_.ClearDepthStencilView(own(view), flags, depth, stencil);
    }
    void STDMETHODCALLTYPE GenerateMips(ID3D10ShaderResourceView* view) override { c_.GenerateMips(own(view)); }
    void STDMETHODCALLTYPE ResolveSubresource(ID3D10Resource* to, UINT toSubresource, ID3D10Resource* from, UINT fromSubresource, DXGI_FORMAT format) override {
        c_.ResolveSubresource(own(to), toSubresource, own(from), fromSubresource, format);
    }

    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override { return d_.GetDeviceRemovedReason(); }
    HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT flags) override { return d_.SetExceptionMode(flags); }
    UINT STDMETHODCALLTYPE GetExceptionMode() override { return d_.GetExceptionMode(); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return d_.GetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return d_.SetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* object) override { return d_.SetPrivateDataInterface(guid, object); }
    void STDMETHODCALLTYPE ClearState() override { c_.ClearState(); }
    void STDMETHODCALLTYPE Flush() override { c_.Flush(); }

    HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D10_BUFFER_DESC* desc, const D3D10_SUBRESOURCE_DATA* data, ID3D10Buffer** out) override {
        if (!desc) return E_INVALIDARG;
        D3D11_BUFFER_DESC d = {desc->ByteWidth, D3D11_USAGE(desc->Usage), desc->BindFlags, desc->CPUAccessFlags, miscTo11(desc->MiscFlags), 0};
        return made<ID3D11Buffer>(out, [&](ID3D11Buffer** o) { return d_.CreateBuffer(&d, sameAt<D3D11_SUBRESOURCE_DATA>(data), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateTexture1D(const D3D10_TEXTURE1D_DESC* desc, const D3D10_SUBRESOURCE_DATA* data, ID3D10Texture1D** out) override {
        if (!desc) return E_INVALIDARG;
        auto d = same<D3D11_TEXTURE1D_DESC>(*desc);
        d.MiscFlags = miscTo11(d.MiscFlags);
        return made<ID3D11Texture1D>(out, [&](ID3D11Texture1D** o) { return d_.CreateTexture1D(&d, sameAt<D3D11_SUBRESOURCE_DATA>(data), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D10_TEXTURE2D_DESC* desc, const D3D10_SUBRESOURCE_DATA* data, ID3D10Texture2D** out) override {
        if (!desc) return E_INVALIDARG;
        auto d = same<D3D11_TEXTURE2D_DESC>(*desc);
        d.MiscFlags = miscTo11(d.MiscFlags);
        return made<ID3D11Texture2D>(out, [&](ID3D11Texture2D** o) { return d_.CreateTexture2D(&d, sameAt<D3D11_SUBRESOURCE_DATA>(data), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D10_TEXTURE3D_DESC* desc, const D3D10_SUBRESOURCE_DATA* data, ID3D10Texture3D** out) override {
        if (!desc) return E_INVALIDARG;
        auto d = same<D3D11_TEXTURE3D_DESC>(*desc);
        d.MiscFlags = miscTo11(d.MiscFlags);
        return made<ID3D11Texture3D>(out, [&](ID3D11Texture3D** o) { return d_.CreateTexture3D(&d, sameAt<D3D11_SUBRESOURCE_DATA>(data), o); });
    }

    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(ID3D10Resource* resource, const D3D10_SHADER_RESOURCE_VIEW_DESC* desc, ID3D10ShaderResourceView** out) override {
        D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
        if (desc) memcpy(&d, desc, sizeof *desc);
        return made<ID3D11ShaderResourceView>(out, [&](ID3D11ShaderResourceView** o) { return d_.CreateShaderResourceView(own(resource), desc ? &d : nullptr, o); });
    }
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView1(ID3D10Resource* resource, const D3D10_SHADER_RESOURCE_VIEW_DESC1* desc, ID3D10ShaderResourceView1** out) override {
        D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
        if (desc) memcpy(&d, desc, sizeof *desc);
        return made<ID3D11ShaderResourceView>(out, [&](ID3D11ShaderResourceView** o) { return d_.CreateShaderResourceView(own(resource), desc ? &d : nullptr, o); });
    }
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D10Resource* resource, const D3D10_RENDER_TARGET_VIEW_DESC* desc, ID3D10RenderTargetView** out) override {
        return made<ID3D11RenderTargetView>(
            out, [&](ID3D11RenderTargetView** o) { return d_.CreateRenderTargetView(own(resource), sameAt<D3D11_RENDER_TARGET_VIEW_DESC>(desc), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D10Resource* resource, const D3D10_DEPTH_STENCIL_VIEW_DESC* desc, ID3D10DepthStencilView** out) override {
        D3D11_DEPTH_STENCIL_VIEW_DESC d = {};
        if (desc) {
            d.Format = desc->Format;
            d.ViewDimension = D3D11_DSV_DIMENSION(desc->ViewDimension);
            memcpy(&d.Texture2DArray, &desc->Texture2DArray, sizeof d.Texture2DArray);
        }
        return made<ID3D11DepthStencilView>(out, [&](ID3D11DepthStencilView** o) { return d_.CreateDepthStencilView(own(resource), desc ? &d : nullptr, o); });
    }

    HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D10_INPUT_ELEMENT_DESC* elements, UINT count, const void* code, SIZE_T size, ID3D10InputLayout** out) override {
        return made<ID3D11InputLayout>(
            out, [&](ID3D11InputLayout** o) { return d_.CreateInputLayout(sameAt<D3D11_INPUT_ELEMENT_DESC>(elements), count, code, size, o); });
    }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const void* code, SIZE_T size, ID3D10VertexShader** out) override {
        return made<ID3D11VertexShader>(out, [&](ID3D11VertexShader** o) { return d_.CreateVertexShader(code, size, nullptr, o); });
    }
    HRESULT STDMETHODCALLTYPE CreateGeometryShader(const void* code, SIZE_T size, ID3D10GeometryShader** out) override {
        return made<ID3D11GeometryShader>(out, [&](ID3D11GeometryShader** o) { return d_.CreateGeometryShader(code, size, nullptr, o); });
    }
    HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(const void* code, SIZE_T size, const D3D10_SO_DECLARATION_ENTRY* entries, UINT count, UINT stride,
                                                                   ID3D10GeometryShader** out) override {
        std::vector<D3D11_SO_DECLARATION_ENTRY> all;
        for (UINT i = 0; entries && i < count; i++)
            all.push_back({0, entries[i].SemanticName, entries[i].SemanticIndex, entries[i].StartComponent, entries[i].ComponentCount, entries[i].OutputSlot});
        return made<ID3D11GeometryShader>(out, [&](ID3D11GeometryShader** o) {
            return d_.CreateGeometryShaderWithStreamOutput(code, size, all.data(), UINT(all.size()), stride ? &stride : nullptr, stride ? 1 : 0, 0, nullptr, o);
        });
    }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const void* code, SIZE_T size, ID3D10PixelShader** out) override {
        return made<ID3D11PixelShader>(out, [&](ID3D11PixelShader** o) { return d_.CreatePixelShader(code, size, nullptr, o); });
    }

    HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D10_BLEND_DESC* desc, ID3D10BlendState** out) override { return blend(desc, out); }
    HRESULT STDMETHODCALLTYPE CreateBlendState1(const D3D10_BLEND_DESC1* desc, ID3D10BlendState1** out) override { return blend(desc, out); }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D10_DEPTH_STENCIL_DESC* desc, ID3D10DepthStencilState** out) override {
        return made<ID3D11DepthStencilState>(out, [&](ID3D11DepthStencilState** o) { return d_.CreateDepthStencilState(sameAt<D3D11_DEPTH_STENCIL_DESC>(desc), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D10_RASTERIZER_DESC* desc, ID3D10RasterizerState** out) override {
        return made<ID3D11RasterizerState>(out, [&](ID3D11RasterizerState** o) { return d_.CreateRasterizerState(sameAt<D3D11_RASTERIZER_DESC>(desc), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D10_SAMPLER_DESC* desc, ID3D10SamplerState** out) override {
        return made<ID3D11SamplerState>(out, [&](ID3D11SamplerState** o) { return d_.CreateSamplerState(sameAt<D3D11_SAMPLER_DESC>(desc), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D10_QUERY_DESC* desc, ID3D10Query** out) override {
        return made<ID3D11Query>(out, [&](ID3D11Query** o) { return d_.CreateQuery(sameAt<D3D11_QUERY_DESC>(desc), o); });
    }
    HRESULT STDMETHODCALLTYPE CreatePredicate(const D3D10_QUERY_DESC* desc, ID3D10Predicate** out) override {
        return made<ID3D11Predicate>(out, [&](ID3D11Predicate** o) { return d_.CreatePredicate(sameAt<D3D11_QUERY_DESC>(desc), o); });
    }
    HRESULT STDMETHODCALLTYPE CreateCounter(const D3D10_COUNTER_DESC*, ID3D10Counter**) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT format, UINT* out) override { return d_.CheckFormatSupport(format, out); }
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT format, UINT samples, UINT* out) override {
        return d_.CheckMultisampleQualityLevels(format, samples, out);
    }
    void STDMETHODCALLTYPE CheckCounterInfo(D3D10_COUNTER_INFO* out) override { *out = {}; }
    HRESULT STDMETHODCALLTYPE CheckCounter(const D3D10_COUNTER_DESC*, D3D10_COUNTER_TYPE*, UINT*, char*, UINT*, char*, UINT*, char*, UINT*) override {
        return DXGI_ERROR_UNSUPPORTED;
    }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return d_.GetCreationFlags(); }
    HRESULT STDMETHODCALLTYPE OpenSharedResource(HANDLE handle, REFIID iid, void** out) override { return d_.OpenSharedResource(handle, iid, out); }
    void STDMETHODCALLTYPE SetTextFilterSize(UINT width, UINT height) override {
        textWidth_ = width;
        textHeight_ = height;
    }
    void STDMETHODCALLTYPE GetTextFilterSize(UINT* width, UINT* height) override {
        if (width) *width = textWidth_;
        if (height) *height = textHeight_;
    }
    D3D10_FEATURE_LEVEL1 STDMETHODCALLTYPE GetFeatureLevel() override { return D3D10_FEATURE_LEVEL1(d_.GetFeatureLevel()); }

private:
    template <class New, class Old, class Make>
    HRESULT made(Old** out, Make make) {
        New* object = nullptr;
        if (out) *out = nullptr;
        HRESULT hr = make(out ? &object : nullptr);
        if (SUCCEEDED(hr) && out) pass(object, out);
        return hr;
    }
    template <class Desc, class Old>
    HRESULT blend(const Desc* desc, Old** out) {
        if (!desc) return E_INVALIDARG;
        auto d = blendTo11(*desc);
        return made<ID3D11BlendState1>(out, [&](ID3D11BlendState1** o) { return d_.CreateBlendState1(&d, o); });
    }

    Device& d_;
    Context& c_;
    UINT textWidth_ = 0, textHeight_ = 0;
};

}  // namespace

Face* makeDeviceFace(Device* device) { return new DeviceFace(device); }

template <class Interface>
HRESULT askFace(Interface* owner, Device* device, std::atomic<Face*>& slot, REFIID iid, void** out) {
    if constexpr (requires { faceOf(owner, device); }) {
        if (!device->hasFaces()) return E_NOINTERFACE;
        Face* face = slot;
        if (!face) {
            Face* made = faceOf(owner, device);
            if (slot.compare_exchange_strong(face, made)) face = made;
            else delete made;
        }
        return face->ask(iid, out);
    }
    return E_NOINTERFACE;
}

#define FACES(Interface) template HRESULT askFace<Interface>(Interface*, Device*, std::atomic<Face*>&, REFIID, void**);
FACES(ID3D11Buffer)
FACES(ID3D11Texture1D)
FACES(ID3D11Texture2D1)
FACES(ID3D11Texture3D1)
FACES(ID3D11ShaderResourceView1)
FACES(ID3D11UnorderedAccessView1)
FACES(ID3D11RenderTargetView1)
FACES(ID3D11DepthStencilView)
FACES(ID3D11BlendState1)
FACES(ID3D11DepthStencilState)
FACES(ID3D11RasterizerState2)
FACES(ID3D11SamplerState)
FACES(ID3D11InputLayout)
FACES(ID3D11VertexShader)
FACES(ID3D11HullShader)
FACES(ID3D11DomainShader)
FACES(ID3D11GeometryShader)
FACES(ID3D11PixelShader)
FACES(ID3D11ComputeShader)
FACES(ID3D11Query1)
FACES(ID3D11ClassLinkage)
FACES(ID3D11CommandList)
FACES(ID3DDeviceContextState)
FACES(ID3D11DeviceContext4)
#undef FACES

}  // namespace gd

// Called by d3d10core.dll, with which Windows' d3d10.dll and d3d10_1.dll make their devices.
extern "C" HRESULT WINAPI GameDeckCreateDevice10(IDXGIAdapter* adapter, UINT flags, D3D_FEATURE_LEVEL level, ID3D10Device** out) {
    using namespace gd;
    if (out) *out = nullptr;
    Device* device = nullptr;
    HRESULT hr = createDevice(adapter, flags, &level, 1, out ? &device : nullptr);
    if (FAILED(hr) || !out) return hr;
    // Unlike the context of 11, a device of 10 may be used by several threads unless told otherwise.
    device->lock.on = !(flags & D3D10_CREATE_DEVICE_SINGLETHREADED);
    device->addFaces();
    hr = device->QueryInterface(__uuidof(ID3D10Device), reinterpret_cast<void**>(out));
    device->Release();
    return hr;
}
