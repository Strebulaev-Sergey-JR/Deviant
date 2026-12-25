// The device: makes every other object, and is what DXGI knows of it all.
#pragma once
#include "pipeline.h"
#include "query.h"
#include "renderer.h"
#include "stream.h"
#include "swapmaker.h"

#include <string>

namespace gd {

class Context;

// What Enter and Leave lock, once a game has asked for it.
class ContextLock {
public:
    ContextLock() { InitializeCriticalSection(&section_); }
    ~ContextLock() { DeleteCriticalSection(&section_); }
    void enter() { EnterCriticalSection(&section_); }
    void leave() { LeaveCriticalSection(&section_); }
    std::atomic<bool> on = false;

private:
    CRITICAL_SECTION section_;
};

class Device final : public ID3D11Device5, public IDXGIDevice4, public ID3D11Multithread, public ISwapChainMaker {
public:
    Device(std::shared_ptr<Gpu> gpu, IDXGIAdapter* adapter, D3D_FEATURE_LEVEL level, UINT flags);
    ~Device();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    // ---- ID3D11Device ----
    HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D11_BUFFER_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Buffer** out) override;
    HRESULT STDMETHODCALLTYPE CreateTexture1D(const D3D11_TEXTURE1D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture1D** out) override;
    HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture2D** out) override;
    HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D11_TEXTURE3D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture3D** out) override;
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out) override;
    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(ID3D11Resource* resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC* desc, ID3D11UnorderedAccessView** out) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC* desc, ID3D11RenderTargetView** out) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D11Resource* resource, const D3D11_DEPTH_STENCIL_VIEW_DESC* desc, ID3D11DepthStencilView** out) override;
    HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC* elements, UINT count, const void* code, SIZE_T size, ID3D11InputLayout** out) override;
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11VertexShader** out) override;
    HRESULT STDMETHODCALLTYPE CreateGeometryShader(const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11GeometryShader** out) override;
    HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(const void* code, SIZE_T size, const D3D11_SO_DECLARATION_ENTRY* entries, UINT count,
                                                                   const UINT* strides, UINT strideCount, UINT rasterized, ID3D11ClassLinkage* linkage,
                                                                   ID3D11GeometryShader** out) override;
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11PixelShader** out) override;
    HRESULT STDMETHODCALLTYPE CreateHullShader(const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11HullShader** out) override;
    HRESULT STDMETHODCALLTYPE CreateDomainShader(const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11DomainShader** out) override;
    HRESULT STDMETHODCALLTYPE CreateComputeShader(const void* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11ComputeShader** out) override;
    HRESULT STDMETHODCALLTYPE CreateClassLinkage(ID3D11ClassLinkage** out) override;
    HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D11_BLEND_DESC* desc, ID3D11BlendState** out) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC* desc, ID3D11DepthStencilState** out) override;
    HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D11_RASTERIZER_DESC* desc, ID3D11RasterizerState** out) override;
    HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D11_SAMPLER_DESC* desc, ID3D11SamplerState** out) override;
    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC* desc, ID3D11Query** out) override;
    HRESULT STDMETHODCALLTYPE CreatePredicate(const D3D11_QUERY_DESC* desc, ID3D11Predicate** out) override;
    HRESULT STDMETHODCALLTYPE CreateCounter(const D3D11_COUNTER_DESC*, ID3D11Counter**) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE CreateDeferredContext(UINT flags, ID3D11DeviceContext** out) override;
    HRESULT STDMETHODCALLTYPE OpenSharedResource(HANDLE handle, REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT format, UINT* out) override;
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT format, UINT samples, UINT* out) override;
    void STDMETHODCALLTYPE CheckCounterInfo(D3D11_COUNTER_INFO* out) override { *out = {}; }
    HRESULT STDMETHODCALLTYPE CheckCounter(const D3D11_COUNTER_DESC*, D3D11_COUNTER_TYPE*, UINT*, LPSTR, UINT*, LPSTR, UINT*, LPSTR, UINT*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(D3D11_FEATURE feature, void* data, UINT size) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return private_.get(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return private_.set(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* object) override { return private_.set(guid, object); }
    D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override { return level_; }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return flags_; }
    HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override { return gpu_->lost ? DXGI_ERROR_DEVICE_HUNG : S_OK; }
    void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext** out) override;
    HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT) override { return S_OK; }
    UINT STDMETHODCALLTYPE GetExceptionMode() override { return 0; }
    // ---- 1 to 5 ----
    void STDMETHODCALLTYPE GetImmediateContext1(ID3D11DeviceContext1** out) override;
    HRESULT STDMETHODCALLTYPE CreateDeferredContext1(UINT flags, ID3D11DeviceContext1** out) override;
    HRESULT STDMETHODCALLTYPE CreateBlendState1(const D3D11_BLEND_DESC1* desc, ID3D11BlendState1** out) override;
    HRESULT STDMETHODCALLTYPE CreateRasterizerState1(const D3D11_RASTERIZER_DESC1* desc, ID3D11RasterizerState1** out) override;
    HRESULT STDMETHODCALLTYPE CreateDeviceContextState(UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, UINT sdk, REFIID emulated,
                                                       D3D_FEATURE_LEVEL* chosen, ID3DDeviceContextState** out) override;
    HRESULT STDMETHODCALLTYPE OpenSharedResource1(HANDLE handle, REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE OpenSharedResourceByName(LPCWSTR name, DWORD access, REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetImmediateContext2(ID3D11DeviceContext2** out) override;
    HRESULT STDMETHODCALLTYPE CreateDeferredContext2(UINT flags, ID3D11DeviceContext2** out) override;
    void STDMETHODCALLTYPE GetResourceTiling(ID3D11Resource*, UINT*, D3D11_PACKED_MIP_DESC*, D3D11_TILE_SHAPE*, UINT*, UINT, D3D11_SUBRESOURCE_TILING*) override {}
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels1(DXGI_FORMAT format, UINT samples, UINT, UINT* out) override { return CheckMultisampleQualityLevels(format, samples, out); }
    HRESULT STDMETHODCALLTYPE CreateTexture2D1(const D3D11_TEXTURE2D_DESC1* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture2D1** out) override;
    HRESULT STDMETHODCALLTYPE CreateTexture3D1(const D3D11_TEXTURE3D_DESC1* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture3D1** out) override;
    HRESULT STDMETHODCALLTYPE CreateRasterizerState2(const D3D11_RASTERIZER_DESC2* desc, ID3D11RasterizerState2** out) override;
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView1(ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC1* desc, ID3D11ShaderResourceView1** out) override;
    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView1(ID3D11Resource* resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC1* desc, ID3D11UnorderedAccessView1** out) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView1(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC1* desc, ID3D11RenderTargetView1** out) override;
    HRESULT STDMETHODCALLTYPE CreateQuery1(const D3D11_QUERY_DESC1* desc, ID3D11Query1** out) override;
    void STDMETHODCALLTYPE GetImmediateContext3(ID3D11DeviceContext3** out) override;
    HRESULT STDMETHODCALLTYPE CreateDeferredContext3(UINT flags, ID3D11DeviceContext3** out) override;
    void STDMETHODCALLTYPE WriteToSubresource(ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT) override {}
    void STDMETHODCALLTYPE ReadFromSubresource(void*, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*) override {}
    HRESULT STDMETHODCALLTYPE RegisterDeviceRemovedEvent(HANDLE, DWORD* cookie) override {
        if (cookie) *cookie = 1;
        return S_OK;
    }
    void STDMETHODCALLTYPE UnregisterDeviceRemoved(DWORD) override {}
    HRESULT STDMETHODCALLTYPE OpenSharedFence(HANDLE, REFIID, void**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CreateFence(UINT64, D3D11_FENCE_FLAG, REFIID, void**) override { return E_NOTIMPL; }

    // ---- IDXGIDevice ----
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override { return adapter_->QueryInterface(iid, out); }
    HRESULT STDMETHODCALLTYPE GetAdapter(IDXGIAdapter** out) override;
    HRESULT STDMETHODCALLTYPE CreateSurface(const DXGI_SURFACE_DESC* desc, UINT count, DXGI_USAGE usage, const DXGI_SHARED_RESOURCE* shared, IDXGISurface** out) override;
    HRESULT STDMETHODCALLTYPE QueryResourceResidency(IUnknown* const* resources, DXGI_RESIDENCY* out, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetGPUThreadPriority(INT priority) override {
        priority_ = priority;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetGPUThreadPriority(INT* out) override {
        *out = priority_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override;
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* out) override {
        *out = latency_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OfferResources(UINT, IDXGIResource* const*, DXGI_OFFER_RESOURCE_PRIORITY) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ReclaimResources(UINT count, IDXGIResource* const*, WINBOOL* discarded) override;
    HRESULT STDMETHODCALLTYPE EnqueueSetEvent(HANDLE event) override;
    void STDMETHODCALLTYPE Trim() override {}
    HRESULT STDMETHODCALLTYPE OfferResources1(UINT, IDXGIResource* const*, DXGI_OFFER_RESOURCE_PRIORITY, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ReclaimResources1(UINT count, IDXGIResource* const*, DXGI_RECLAIM_RESOURCE_RESULTS* results) override;

    // ---- ID3D11Multithread ----
    void STDMETHODCALLTYPE Enter() override { lock.enter(); }
    void STDMETHODCALLTYPE Leave() override { lock.leave(); }
    WINBOOL STDMETHODCALLTYPE SetMultithreadProtected(WINBOOL on) override { return lock.on.exchange(on); }
    WINBOOL STDMETHODCALLTYPE GetMultithreadProtected() override { return lock.on; }

    // ---- ISwapChainMaker ----
    HRESULT STDMETHODCALLTYPE MakeSwapChain(IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** out) override;

    Gpu& gpu() { return *gpu_; }
    CommandQueue& queue() { return *queue_; }
    Context& immediate() { return *immediate_; }
    HRESULT createImage(const ImageDesc& desc, const D3D11_SUBRESOURCE_DATA* data, bool shown, Ref<Image>& out);

    // Whether it was made as a device of Direct3D 10.
    bool hasFaces() const { return face_ != nullptr; }
    void addFaces() { face_.reset(makeDeviceFace(this)); }
    HRESULT face(REFIID iid, void** out) { return face_ ? face_->ask(iid, out) : E_NOINTERFACE; }

    // A shader that Direct3D 9 made by itself. [key] is the same whenever the shader is.
    Ref<ShaderCode> adopt(Translated translated, ShaderKey key);
    Pipelines& pipelines() { return *pipelines_; }

    // The one of its kind. They stay for as long as the device does.
    BlendState* blendState(const D3D11_BLEND_DESC1& desc);
    InputLayout* inputLayout(std::vector<VertexElement> elements);

    ContextLock lock;

private:
    HRESULT createPicture(const ImageDesc& desc, const D3D11_SUBRESOURCE_DATA* data, Ref<Image>& out);
    HRESULT openShared(uint32_t number, REFIID iid, void** out);
    Ref<ShaderCode> translateShader(const void* code, size_t size, Stage expected, const StreamOutput* streams);
    template <class Interface>
    HRESULT createShader(const void* code, size_t size, Stage stage, Interface** out);
    template <class T, class Make>
    Ref<T> same(std::map<std::string, Ref<T>>& known, const void* key, size_t size, Make make);
    VkFormatFeatureFlags features(DXGI_FORMAT format, bool depth);

    std::atomic<ULONG> refs_ = 0;
    std::unique_ptr<Face> face_;
    std::shared_ptr<Gpu> gpu_;
    Com<IDXGIAdapter> adapter_;
    D3D_FEATURE_LEVEL level_;
    UINT flags_;
    PrivateData private_;
    INT priority_ = 0;
    UINT latency_ = 3;

    // Made alike they are the same object, as with Windows' own; pipelines tell them apart by address.
    Mutex stateLock_;
    std::map<std::string, Ref<BlendState>> blends_;
    std::map<std::string, Ref<DepthState>> depths_;
    std::map<std::string, Ref<RasterState>> rasters_;
    std::map<std::string, Ref<SamplerState>> samplers_;
    std::map<std::string, Ref<InputLayout>> layouts_;
    struct KeyHash {
        size_t operator()(const ShaderKey& k) const { return size_t(k.lo); }
    };
    Mutex shaderLock_;
    std::unordered_map<ShaderKey, Ref<ShaderCode>, KeyHash> shaders_;
    std::vector<Ref<ShaderCode>> streamShaders_;
    TranslateOptions options_;

    std::unique_ptr<QueryPools> queries_;
    std::unique_ptr<Pipelines> pipelines_;
    std::unique_ptr<Renderer> renderer_;
    std::unique_ptr<CommandQueue> queue_;
    Ref<Context> immediate_;
};

// ---- What every child says of its device ----
template <class Interface, class Base>
void STDMETHODCALLTYPE Child<Interface, Base>::GetDevice(ID3D11Device** out) {
    *out = referenced<ID3D11Device>(device_);
}
template <class Interface, class Base>
void Child<Interface, Base>::deviceAddRef() {
    device_->AddRef();
}
template <class Interface, class Base>
void Child<Interface, Base>::deviceRelease(Device* device) {
    device->Release();
}

// What dxgi.dll names first.
Com<IDXGIAdapter> firstAdapter();
// Makes a device; the adapter may be null.
HRESULT createDevice(IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, Device** out);

}  // namespace gd
