#include "device.h"

#include "context.h"
#include "log.h"
#include "ready.h"
#include "store.h"

#include <algorithm>
#include <type_traits>

namespace gd {
namespace {

// The same as Windows' ID3D11Multithread, by its older name.
constexpr GUID IID_Multithread10 = {0x9b7e4e00, 0x342c, 0x4106, {0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0}};

uint32_t fullChain(uint32_t width, uint32_t height, uint32_t depth) {
    uint32_t most = std::max({width, height, depth}), count = 1;
    while (most >>= 1) count++;
    return count;
}

// Hands an object to the game: S_FALSE when it only wanted to know whether it could be had.
template <class T, class Interface>
HRESULT give(Ref<T>& made, Interface** out) {
    if (!out) return S_FALSE;
    *out = referenced<Interface>(made.get());
    return S_OK;
}

}  // namespace

// ================ The device ================

Device::Device(std::shared_ptr<Gpu> gpu, IDXGIAdapter* adapter, D3D_FEATURE_LEVEL level, UINT flags)
    : gpu_(std::move(gpu)), adapter_(adapter), level_(level), flags_(flags) {
    auto& caps = gpu_->caps;
    options_.pointSize = !caps.maintenance5;
    options_.readAnyFormat = caps.features.shaderStorageImageReadWithoutFormat;
    options_.preserveNan = caps.properties12.shaderSignedZeroInfNanPreserveFloat32;
    options_.flushDenorms = caps.properties12.shaderDenormFlushToZeroFloat32;
    options_.storageAlignment = uint32_t(caps.properties.limits.minStorageBufferOffsetAlignment);
    queries_ = std::make_unique<QueryPools>(*gpu_);
    pipelines_ = std::make_unique<Pipelines>(*gpu_, *this);
    renderer_ = std::make_unique<Renderer>(*gpu_, *pipelines_, *queries_);
    gpu_->store = Store::open(*gpu_);
    queue_ = std::make_unique<CommandQueue>(*renderer_);
    immediate_ = new Context(this, false, 0);
}

Device::~Device() {
    immediate_ = nullptr;
    queue_.reset();
    {
        Guard guard(gpu_->queueLock);
        gpu_->vk.DeviceWaitIdle(gpu_->device);
    }
    gpu_->store.reset();
    renderer_.reset();
    // Shaders may still be on their way, and they need all of this.
    pipelines_->end();
    pipelines_.reset();
    gpu_->finish();
    queries_.reset();
}

HRESULT Device::QueryInterface(REFIID iid, void** out) {
    if (!out) return E_POINTER;
    if (iid == IID_SwapChainMaker) {
        *out = static_cast<ISwapChainMaker*>(this);
        AddRef();
        return S_OK;
    }
    if (iid == __uuidof(ID3D11Multithread) || iid == IID_Multithread10) {
        *out = static_cast<ID3D11Multithread*>(this);
        AddRef();
        return S_OK;
    }
    return answer<ID3D11Device5, ID3D11Device4, ID3D11Device3, ID3D11Device2, ID3D11Device1, ID3D11Device, IDXGIDevice4, IDXGIDevice3, IDXGIDevice2,
                  IDXGIDevice1, IDXGIDevice, IDXGIObject>(this, iid, out);
}

// ================ Resources ================

HRESULT Device::CreateBuffer(const D3D11_BUFFER_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Buffer** out) {
    if (out) *out = nullptr;
    if (!desc || !desc->ByteWidth) return E_INVALIDARG;
    if (desc->Usage == D3D11_USAGE_IMMUTABLE && !data) return E_INVALIDARG;
    if (desc->Usage == D3D11_USAGE_DYNAMIC && (desc->CPUAccessFlags & D3D11_CPU_ACCESS_READ)) return E_INVALIDARG;
    if (desc->MiscFlags & (D3D11_RESOURCE_MISC_TILED | D3D11_RESOURCE_MISC_TILE_POOL)) return E_INVALIDARG;
    if (!out) return S_FALSE;
    D3D11_BUFFER_DESC d = *desc;
    if (!(d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)) d.StructureByteStride = 0;
    Ref<Buffer> buffer = new Buffer(this, *gpu_, d);
    if (!buffer->create(data)) return E_OUTOFMEMORY;
    return give(buffer, out);
}

HRESULT Device::createImage(const ImageDesc& given, const D3D11_SUBRESOURCE_DATA* data, bool shown, Ref<Image>& out) {
    ImageDesc d = given;
    uint32_t chain = fullChain(d.width, d.height, d.depth);
    if (!d.width || !d.height || !d.depth || !d.layers || !d.samples) return E_INVALIDARG;
    if (!d.mips) d.mips = d.samples > 1 || formatOf(d.format, false).planar ? 1 : chain;
    if (d.mips > chain || (d.samples > 1 && d.mips > 1)) return E_INVALIDARG;
    if (d.usage == D3D11_USAGE_IMMUTABLE && !data) return E_INVALIDARG;
    if (d.misc & D3D11_RESOURCE_MISC_TILED) return E_INVALIDARG;
    if ((d.misc & D3D11_RESOURCE_MISC_TEXTURECUBE) && d.layers % 6) return E_INVALIDARG;
    if (!formatOf(d.format, false) && !formatOf(d.format, true)) {
        GD_LOG_SOME("a texture of format %d", d.format);
        return E_INVALIDARG;
    }
    if (formatOf(d.format, false).planar) return createPicture(d, data, out);
    // Only of these can another device be told.
    if (d.dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D) d.misc &= ~UINT(D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX);
    Ref<Image> image;
    switch (d.dimension) {
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: image = new Texture1D(this, *gpu_, d); break;
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: image = new Texture3D(this, *gpu_, d); break;
    default: image = new Texture2D(this, *gpu_, d); break;
    }
    image->dxgiOwner = shown;
    HRESULT hr = image->create(data);
    if (SUCCEEDED(hr)) out = image;
    return hr;
}

// The picture of a video as decoders give it: how bright each texel is, and for every four of them a colour.
HRESULT Device::createPicture(const ImageDesc& d, const D3D11_SUBRESOURCE_DATA* data, Ref<Image>& out) {
    if (d.dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D || d.width % 2 || d.height % 2 || d.samples > 1 || d.mips > 1 ||
        (d.bind & D3D11_BIND_DEPTH_STENCIL))
        return E_INVALIDARG;
    ImageDesc half = d;
    half.width /= 2;
    half.height /= 2;
    half.format = coloursOf(d.format);
    Ref<Image> whole = new Texture2D(this, *gpu_, d), colours = new Texture2D(this, *gpu_, half);
    HRESULT hr = whole->create(data);
    if (FAILED(hr)) return hr;
    std::vector<D3D11_SUBRESOURCE_DATA> behind;
    if (data) {
        behind.assign(data, data + d.layers);
        for (auto& b : behind)
            if (b.pSysMem) b.pSysMem = static_cast<const uint8_t*>(b.pSysMem) + size_t(b.SysMemPitch) * d.height;
    }
    if (whole->plain) {
        colours->adoptColours(*whole);
        for (size_t i = 0; i < behind.size(); i++)
            Image::fill(colours->memory.mapped + colours->layouts[i].offset, colours->layouts[i], colours->format, colours->extent(0), behind[i].pSysMem,
                        behind[i].SysMemPitch, 0);
    } else if (FAILED(hr = colours->create(data ? behind.data() : nullptr))) {
        return hr;
    }
    if (whole->shared) whole->shared->chroma = colours->shared;
    whole->chroma = colours;
    out = whole;
    return S_OK;
}

HRESULT Device::openShared(uint32_t number, REFIID iid, void** out) {
    if (!out) return S_FALSE;
    *out = nullptr;
    auto shared = number ? SharedImage::find(number) : nullptr;
    if (!shared) {
        GD_LOG_SOME("a texture shared by another program");
        return E_INVALIDARG;
    }
    Ref<Image> image = new Texture2D(this, *gpu_, shared->desc);
    if (shared->chroma) {
        image->chroma = new Texture2D(this, *gpu_, shared->chroma->desc);
        image->chroma->adopt(shared->chroma);
    }
    image->adopt(std::move(shared));
    return static_cast<Texture2D*>(image.get())->QueryInterface(iid, out);
}
HRESULT Device::OpenSharedResource(HANDLE handle, REFIID iid, void** out) { return openShared(uint32_t(reinterpret_cast<uintptr_t>(handle)), iid, out); }
HRESULT Device::OpenSharedResource1(HANDLE handle, REFIID iid, void** out) { return openShared(sharedNumber(handle), iid, out); }
HRESULT Device::OpenSharedResourceByName(LPCWSTR name, DWORD, REFIID iid, void** out) {
    HANDLE handle = name ? OpenFileMappingW(FILE_MAP_READ, FALSE, name) : nullptr;
    if (!handle) return E_INVALIDARG;
    HRESULT hr = openShared(sharedNumber(handle), iid, out);
    CloseHandle(handle);
    return hr;
}

HRESULT Device::CreateTexture1D(const D3D11_TEXTURE1D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture1D** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    Ref<Image> image;
    HRESULT hr = createImage({D3D11_RESOURCE_DIMENSION_TEXTURE1D, desc->Width, 1, 1, desc->MipLevels, desc->ArraySize, desc->Format, 1, desc->Usage,
                              desc->BindFlags, desc->CPUAccessFlags, desc->MiscFlags}, data, false, image);
    if (FAILED(hr) || !out) return FAILED(hr) ? hr : S_FALSE;
    *out = referenced<ID3D11Texture1D>(static_cast<Texture1D*>(image.get()));
    return S_OK;
}

HRESULT Device::CreateTexture2D(const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture2D** out) {
    if (!desc) return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC1 d = {};
    memcpy(&d, desc, sizeof *desc);
    ID3D11Texture2D1* made = nullptr;
    HRESULT hr = CreateTexture2D1(&d, data, out ? &made : nullptr);
    if (out) *out = made;
    return hr;
}
HRESULT Device::CreateTexture2D1(const D3D11_TEXTURE2D_DESC1* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture2D1** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    Ref<Image> image;
    HRESULT hr = createImage({D3D11_RESOURCE_DIMENSION_TEXTURE2D, desc->Width, desc->Height, 1, desc->MipLevels, desc->ArraySize, desc->Format,
                              desc->SampleDesc.Count, desc->Usage, desc->BindFlags, desc->CPUAccessFlags, desc->MiscFlags}, data, false, image);
    if (FAILED(hr) || !out) return FAILED(hr) ? hr : S_FALSE;
    *out = referenced<ID3D11Texture2D1>(static_cast<Texture2D*>(image.get()));
    return S_OK;
}

HRESULT Device::CreateTexture3D(const D3D11_TEXTURE3D_DESC* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture3D** out) {
    if (!desc) return E_INVALIDARG;
    D3D11_TEXTURE3D_DESC1 d = {};
    memcpy(&d, desc, sizeof *desc);
    ID3D11Texture3D1* made = nullptr;
    HRESULT hr = CreateTexture3D1(&d, data, out ? &made : nullptr);
    if (out) *out = made;
    return hr;
}
HRESULT Device::CreateTexture3D1(const D3D11_TEXTURE3D_DESC1* desc, const D3D11_SUBRESOURCE_DATA* data, ID3D11Texture3D1** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    Ref<Image> image;
    HRESULT hr = createImage({D3D11_RESOURCE_DIMENSION_TEXTURE3D, desc->Width, desc->Height, desc->Depth, desc->MipLevels, 1, desc->Format, 1, desc->Usage,
                              desc->BindFlags, desc->CPUAccessFlags, desc->MiscFlags}, data, false, image);
    if (FAILED(hr) || !out) return FAILED(hr) ? hr : S_FALSE;
    *out = referenced<ID3D11Texture3D1>(static_cast<Texture3D*>(image.get()));
    return S_OK;
}

// ================ Views ================

namespace {

// The newer descriptions only have a plane at the end, which the format of a view tells as well.
template <class Newer, class Older>
Newer widened(const Older* desc) {
    static_assert(sizeof(Newer) >= sizeof(Older));
    Newer d = {};
    if (desc) memcpy(&d, desc, sizeof *desc);
    return d;
}

template <class T, class Desc, class Interface>
HRESULT makeView(Device* device, ID3D11Resource* resource, const Desc* desc, Interface** out) {
    if (out) *out = nullptr;
    Resource* r = resourceOf(resource);
    if (!r) return E_INVALIDARG;
    Ref<T> view = new T(device, r);
    HRESULT hr = view->create(desc);
    if (FAILED(hr)) return hr;
    return give(view, out);
}

}  // namespace

HRESULT Device::CreateShaderResourceView(ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out) {
    auto d = widened<D3D11_SHADER_RESOURCE_VIEW_DESC1>(desc);
    return makeView<Srv>(this, resource, desc ? &d : nullptr, out);
}
HRESULT Device::CreateShaderResourceView1(ID3D11Resource* resource, const D3D11_SHADER_RESOURCE_VIEW_DESC1* desc, ID3D11ShaderResourceView1** out) {
    return makeView<Srv>(this, resource, desc, out);
}
HRESULT Device::CreateUnorderedAccessView(ID3D11Resource* resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC* desc, ID3D11UnorderedAccessView** out) {
    auto d = widened<D3D11_UNORDERED_ACCESS_VIEW_DESC1>(desc);
    return makeView<Uav>(this, resource, desc ? &d : nullptr, out);
}
HRESULT Device::CreateUnorderedAccessView1(ID3D11Resource* resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC1* desc, ID3D11UnorderedAccessView1** out) {
    return makeView<Uav>(this, resource, desc, out);
}
HRESULT Device::CreateRenderTargetView(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC* desc, ID3D11RenderTargetView** out) {
    auto d = widened<D3D11_RENDER_TARGET_VIEW_DESC1>(desc);
    return makeView<Rtv>(this, resource, desc ? &d : nullptr, out);
}
HRESULT Device::CreateRenderTargetView1(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC1* desc, ID3D11RenderTargetView1** out) {
    return makeView<Rtv>(this, resource, desc, out);
}
HRESULT Device::CreateDepthStencilView(ID3D11Resource* resource, const D3D11_DEPTH_STENCIL_VIEW_DESC* desc, ID3D11DepthStencilView** out) {
    return makeView<Dsv>(this, resource, desc, out);
}

// ================ States ================

template <class T, class Make>
Ref<T> Device::same(std::map<std::string, Ref<T>>& known, const void* key, size_t size, Make make) {
    Guard guard(stateLock_);
    auto& found = known[std::string(static_cast<const char*>(key), size)];
    if (!found) found = make();
    return found;
}

HRESULT Device::CreateBlendState(const D3D11_BLEND_DESC* desc, ID3D11BlendState** out) {
    if (!desc) return E_INVALIDARG;
    D3D11_BLEND_DESC1 d = {};
    d.AlphaToCoverageEnable = desc->AlphaToCoverageEnable;
    d.IndependentBlendEnable = desc->IndependentBlendEnable;
    for (int i = 0; i < 8; i++) {
        auto& f = desc->RenderTarget[i];
        d.RenderTarget[i] = {f.BlendEnable, FALSE, f.SrcBlend, f.DestBlend, f.BlendOp, f.SrcBlendAlpha, f.DestBlendAlpha, f.BlendOpAlpha,
                             D3D11_LOGIC_OP_NOOP, f.RenderTargetWriteMask};
    }
    ID3D11BlendState1* made = nullptr;
    HRESULT hr = CreateBlendState1(&d, out ? &made : nullptr);
    if (out) *out = made;
    return hr;
}
HRESULT Device::CreateBlendState1(const D3D11_BLEND_DESC1* desc, ID3D11BlendState1** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    // Written out value by value: what lies between them in the game's memory is anything at all.
    D3D11_BLEND_DESC1 d;
    memset(&d, 0, sizeof d);
    d.AlphaToCoverageEnable = desc->AlphaToCoverageEnable != 0;
    d.IndependentBlendEnable = desc->IndependentBlendEnable != 0;
    for (int i = 0; i < 8; i++) {
        auto& f = desc->RenderTarget[d.IndependentBlendEnable ? i : 0];
        auto& t = d.RenderTarget[i];
        t.BlendEnable = f.BlendEnable != 0;
        t.SrcBlend = f.BlendEnable ? f.SrcBlend : D3D11_BLEND_ONE;
        t.DestBlend = f.BlendEnable ? f.DestBlend : D3D11_BLEND_ZERO;
        t.BlendOp = f.BlendEnable ? f.BlendOp : D3D11_BLEND_OP_ADD;
        t.SrcBlendAlpha = f.BlendEnable ? f.SrcBlendAlpha : D3D11_BLEND_ONE;
        t.DestBlendAlpha = f.BlendEnable ? f.DestBlendAlpha : D3D11_BLEND_ZERO;
        t.BlendOpAlpha = f.BlendEnable ? f.BlendOpAlpha : D3D11_BLEND_OP_ADD;
        t.LogicOp = D3D11_LOGIC_OP_NOOP;
        t.RenderTargetWriteMask = f.RenderTargetWriteMask;
    }
    Ref<BlendState> made = blendState(d);
    return give(made, out);
}
BlendState* Device::blendState(const D3D11_BLEND_DESC1& desc) {
    return same(blends_, &desc, sizeof desc, [&] { return new BlendState(this, desc); }).get();
}
InputLayout* Device::inputLayout(std::vector<VertexElement> elements) {
    std::string key = wordsOf(elements);
    return same(layouts_, key.data(), key.size(), [&] { return new InputLayout(this, std::move(elements)); }).get();
}

HRESULT Device::CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC* desc, ID3D11DepthStencilState** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    D3D11_DEPTH_STENCIL_DESC d;
    memset(&d, 0, sizeof d);
    d.DepthEnable = desc->DepthEnable != 0;
    d.DepthWriteMask = desc->DepthWriteMask;
    d.DepthFunc = desc->DepthFunc;
    d.StencilEnable = desc->StencilEnable != 0;
    d.StencilReadMask = desc->StencilReadMask;
    d.StencilWriteMask = desc->StencilWriteMask;
    d.FrontFace = desc->FrontFace;
    d.BackFace = desc->BackFace;
    auto made = same(depths_, &d, sizeof d, [&] { return new DepthState(this, d); });
    return give(made, out);
}

HRESULT Device::CreateRasterizerState(const D3D11_RASTERIZER_DESC* desc, ID3D11RasterizerState** out) {
    if (!desc) return E_INVALIDARG;
    auto d = widened<D3D11_RASTERIZER_DESC2>(desc);
    ID3D11RasterizerState2* made = nullptr;
    HRESULT hr = CreateRasterizerState2(&d, out ? &made : nullptr);
    if (out) *out = made;
    return hr;
}
HRESULT Device::CreateRasterizerState1(const D3D11_RASTERIZER_DESC1* desc, ID3D11RasterizerState1** out) {
    if (!desc) return E_INVALIDARG;
    auto d = widened<D3D11_RASTERIZER_DESC2>(desc);
    ID3D11RasterizerState2* made = nullptr;
    HRESULT hr = CreateRasterizerState2(&d, out ? &made : nullptr);
    if (out) *out = made;
    return hr;
}
HRESULT Device::CreateRasterizerState2(const D3D11_RASTERIZER_DESC2* desc, ID3D11RasterizerState2** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    auto made = same(rasters_, desc, sizeof *desc, [&] { return new RasterState(this, *desc); });
    return give(made, out);
}

HRESULT Device::CreateSamplerState(const D3D11_SAMPLER_DESC* desc, ID3D11SamplerState** out) {
    if (out) *out = nullptr;
    if (!desc) return E_INVALIDARG;
    auto made = same(samplers_, desc, sizeof *desc, [&] {
        auto s = new SamplerState(this, *gpu_, *desc);
        if (!s->create()) GD_LOG_SOME("a sampler could not be made");
        return s;
    });
    return made->handle ? give(made, out) : E_OUTOFMEMORY;
}

HRESULT Device::CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC* elements, UINT count, const void* code, SIZE_T size, ID3D11InputLayout** out) {
    if (out) *out = nullptr;
    if ((!elements && count) || !code) return E_INVALIDARG;
    Dxbc shader;
    if (!shader.parseInputs(code, size)) return E_INVALIDARG;
    std::vector<VertexElement> found;
    uint32_t ends[32] = {};
    for (UINT i = 0; i < count; i++) {
        auto& e = elements[i];
        Format format = formatOf(e.Format, false);
        if (!format || e.InputSlot >= 32) {
            GD_LOG_SOME("a vertex element of format %d in slot %u", e.Format, e.InputSlot);
            return E_INVALIDARG;
        }
        uint32_t offset = e.AlignedByteOffset;
        if (offset == D3D11_APPEND_ALIGNED_ELEMENT) offset = alignUp<uint32_t>(ends[e.InputSlot], std::min<uint32_t>(4, format.bytes));
        ends[e.InputSlot] = offset + format.bytes;
        for (auto& s : shader.inputs) {
            if (s.index != e.SemanticIndex || _stricmp(s.name.c_str(), e.SemanticName)) continue;
            bool instanced = e.InputSlotClass == D3D11_INPUT_PER_INSTANCE_DATA;
            found.push_back({s.reg, e.InputSlot, offset, format.vk, instanced ? e.InstanceDataStepRate : 0, instanced});
            break;
        }
    }
    Ref<InputLayout> made = inputLayout(std::move(found));
    return give(made, out);
}

// ================ Shaders ================

Ref<ShaderCode> Device::translateShader(const void* code, size_t size, Stage expected, const StreamOutput* streams) {
    ShaderKey key = hashBytes(code, size);
    if (!streams) {
        Guard guard(shaderLock_);
        auto known = shaders_.find(key);
        if (known != shaders_.end()) return known->second && known->second->info.stage == expected ? known->second : nullptr;
    }
    auto keep = [&](Ref<ShaderCode> made) {
        Guard guard(shaderLock_);
        if (streams) {
            if (made) streamShaders_.push_back(made);
            return made;
        }
        // Another thread may have been at the same one.
        return shaders_.emplace(key, made).first->second;
    };
    Dxbc shader;
    if (!shader.parse(code, size)) {
        GD_LOG_SOME("a shader that cannot be read, %zu bytes", size);
        return nullptr;
    }
    if (shader.stage != expected && !streams) return nullptr;
    auto make = [&](const TranslateOptions& options) -> Ref<ShaderCode> {
        std::string error;
        auto translated = translate(shader, options, streams, error);
        if (!translated) {
            GD_LOG_SOME("shader %016llx%016llx: %s", static_cast<unsigned long long>(key.hi), static_cast<unsigned long long>(key.lo), error.c_str());
            return nullptr;
        }
        Ref<ShaderCode> made = new ShaderCode(*gpu_, std::move(*translated));
        if (!made->create()) return nullptr;
        if (!streams) made->key = {key.lo ^ uint64_t(options.dualSource), key.hi};
        return made;
    };
    Ref<ShaderCode> made = make(options_);
    if (made && made->info.dualSourceReady && gpu_->caps.features.dualSrcBlend) {
        TranslateOptions options = options_;
        options.dualSource = true;
        made->dualSource = make(options);
    }
    made = keep(made);
    if (made) pipelines_->prepare(*made);
    if (made && made->dualSource) pipelines_->expects(*made->dualSource);
    return made;
}

Ref<ShaderCode> Device::adopt(Translated translated, ShaderKey key) {
    Ref<ShaderCode> made = new ShaderCode(*gpu_, std::move(translated));
    if (!made->create()) return nullptr;
    made->key = key;
    pipelines_->prepare(*made);
    Guard guard(shaderLock_);
    streamShaders_.push_back(made);
    return made;
}

template <class Interface>
HRESULT Device::createShader(const void* code, size_t size, Stage stage, Interface** out) {
    if (out) *out = nullptr;
    if (!code) return E_INVALIDARG;
    auto made = translateShader(code, size, stage, nullptr);
    if (!made) return E_INVALIDARG;
    Ref<Shader<Interface>> shader = new Shader<Interface>(this, std::move(made));
    return give(shader, out);
}

HRESULT Device::CreateVertexShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11VertexShader** out) { return createShader(code, size, Stage::Vertex, out); }
HRESULT Device::CreateGeometryShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11GeometryShader** out) { return createShader(code, size, Stage::Geometry, out); }
HRESULT Device::CreatePixelShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11PixelShader** out) { return createShader(code, size, Stage::Pixel, out); }
HRESULT Device::CreateHullShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11HullShader** out) { return createShader(code, size, Stage::Hull, out); }
HRESULT Device::CreateDomainShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11DomainShader** out) { return createShader(code, size, Stage::Domain, out); }
HRESULT Device::CreateComputeShader(const void* code, SIZE_T size, ID3D11ClassLinkage*, ID3D11ComputeShader** out) { return createShader(code, size, Stage::Compute, out); }

HRESULT Device::CreateGeometryShaderWithStreamOutput(const void* code, SIZE_T size, const D3D11_SO_DECLARATION_ENTRY* entries, UINT count, const UINT* strides,
                                                     UINT strideCount, UINT rasterized, ID3D11ClassLinkage*, ID3D11GeometryShader** out) {
    if (out) *out = nullptr;
    if (!code || (count && !entries)) return E_INVALIDARG;
    if (!gpu_->caps.transformFeedback) return DXGI_ERROR_UNSUPPORTED;
    StreamOutput streams;
    uint32_t ends[4] = {};
    for (UINT i = 0; i < count; i++) {
        auto& e = entries[i];
        if (e.OutputSlot >= 4) return E_INVALIDARG;
        if (e.SemanticName) streams.entries.push_back({e.Stream, e.SemanticName, e.SemanticIndex, e.StartComponent, e.ComponentCount, e.OutputSlot, ends[e.OutputSlot]});
        ends[e.OutputSlot] += e.ComponentCount * 4;
    }
    for (UINT i = 0; i < 4; i++) streams.strides[i] = strides && i < strideCount && strides[i] ? strides[i] : ends[i];
    streams.rasterized = rasterized == D3D11_SO_NO_RASTERIZED_STREAM ? ~0u : rasterized;
    auto made = translateShader(code, size, Stage::Geometry, &streams);
    if (!made) return E_INVALIDARG;
    Ref<Shader<ID3D11GeometryShader>> shader = new Shader<ID3D11GeometryShader>(this, std::move(made));
    return give(shader, out);
}

namespace {

// Shaders with interfaces in them are not translated, so there is nothing to look up here.
class ClassLinkage final : public Child<ID3D11ClassLinkage> {
public:
    explicit ClassLinkage(Device* device) : Child(device) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11ClassLinkage, ID3D11DeviceChild>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE GetClassInstance(LPCSTR, UINT, ID3D11ClassInstance**) override { return E_INVALIDARG; }
    HRESULT STDMETHODCALLTYPE CreateClassInstance(LPCSTR, UINT, UINT, UINT, UINT, ID3D11ClassInstance**) override { return E_INVALIDARG; }
};

}  // namespace

HRESULT Device::CreateClassLinkage(ID3D11ClassLinkage** out) {
    Ref<ClassLinkage> made = new ClassLinkage(this);
    return give(made, out);
}

// ================ Queries and contexts ================

HRESULT Device::CreateQuery(const D3D11_QUERY_DESC* desc, ID3D11Query** out) {
    if (!desc) return E_INVALIDARG;
    D3D11_QUERY_DESC1 d = {desc->Query, desc->MiscFlags, D3D11_CONTEXT_TYPE_ALL};
    ID3D11Query1* made = nullptr;
    HRESULT hr = CreateQuery1(&d, out ? &made : nullptr);
    if (out) *out = made;
    return hr;
}
HRESULT Device::CreateQuery1(const D3D11_QUERY_DESC1* desc, ID3D11Query1** out) {
    if (out) *out = nullptr;
    if (!desc || desc->Query > D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM3) return E_INVALIDARG;
    Ref<Query> made = new Query(this, *gpu_, *queries_, *desc);
    return give(made, out);
}
HRESULT Device::CreatePredicate(const D3D11_QUERY_DESC* desc, ID3D11Predicate** out) {
    if (out) *out = nullptr;
    if (!desc || (desc->Query != D3D11_QUERY_OCCLUSION_PREDICATE && desc->Query < D3D11_QUERY_SO_OVERFLOW_PREDICATE)) return E_INVALIDARG;
    Com<ID3D11Query> made;
    HRESULT hr = CreateQuery(desc, out ? made.put() : nullptr);
    if (hr == S_OK) hr = made->QueryInterface(__uuidof(ID3D11Predicate), reinterpret_cast<void**>(out));
    return hr;
}

void Device::GetImmediateContext(ID3D11DeviceContext** out) { *out = referenced<ID3D11DeviceContext>(immediate_.get()); }
void Device::GetImmediateContext1(ID3D11DeviceContext1** out) { *out = referenced<ID3D11DeviceContext1>(immediate_.get()); }
void Device::GetImmediateContext2(ID3D11DeviceContext2** out) { *out = referenced<ID3D11DeviceContext2>(immediate_.get()); }
void Device::GetImmediateContext3(ID3D11DeviceContext3** out) { *out = referenced<ID3D11DeviceContext3>(immediate_.get()); }

HRESULT Device::CreateDeferredContext3(UINT flags, ID3D11DeviceContext3** out) {
    if (flags) return E_INVALIDARG;
    Ref<Context> made = new Context(this, true, flags);
    return give(made, out);
}
HRESULT Device::CreateDeferredContext(UINT flags, ID3D11DeviceContext** out) {
    if (flags) return E_INVALIDARG;
    Ref<Context> made = new Context(this, true, flags);
    return give(made, out);
}
HRESULT Device::CreateDeferredContext1(UINT flags, ID3D11DeviceContext1** out) {
    if (flags) return E_INVALIDARG;
    Ref<Context> made = new Context(this, true, flags);
    return give(made, out);
}
HRESULT Device::CreateDeferredContext2(UINT flags, ID3D11DeviceContext2** out) {
    if (flags) return E_INVALIDARG;
    Ref<Context> made = new Context(this, true, flags);
    return give(made, out);
}

HRESULT Device::CreateDeviceContextState(UINT, const D3D_FEATURE_LEVEL* levels, UINT count, UINT, REFIID, D3D_FEATURE_LEVEL* chosen, ID3DDeviceContextState** out) {
    if (out) *out = nullptr;
    if (!levels || !count) return E_INVALIDARG;
    D3D_FEATURE_LEVEL best = {};
    for (UINT i = 0; i < count && !best; i++)
        if (levels[i] <= level_) best = levels[i];
    if (!best) return E_INVALIDARG;
    if (chosen) *chosen = best;
    Ref<ContextState> made = new ContextState(this);
    return give(made, out);
}

// ================ What can be done ================

VkFormatFeatureFlags Device::features(DXGI_FORMAT format, bool depth) {
    Format f = formatOf(format, depth);
    if (!f) return 0;
    VkFormatProperties2 p = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
    gpu_->vk.GetPhysicalDeviceFormatProperties2(gpu_->physical, f.vk, &p);
    return p.formatProperties.optimalTilingFeatures;
}

HRESULT Device::CheckFormatSupport(DXGI_FORMAT format, UINT* out) {
    if (!out) return E_INVALIDARG;
    *out = 0;
    if (format == DXGI_FORMAT_UNKNOWN) {
        *out = D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_CPU_LOCKABLE;
        return S_OK;
    }
    bool deep = depthOnly(format);
    Format f = formatOf(format, deep);
    if (!f) return E_FAIL;
    VkFormatProperties2 p = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
    gpu_->vk.GetPhysicalDeviceFormatProperties2(gpu_->physical, f.vk, &p);
    auto image = p.formatProperties.optimalTilingFeatures, buffer = p.formatProperties.bufferFeatures;
    if (!image && !buffer) return E_FAIL;
    UINT s = 0;
    if (f.planar) {
        // By its planes, each with the format of its own.
        if (!(image & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) return E_FAIL;
        *out = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_CPU_LOCKABLE | D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE |
               D3D11_FORMAT_SUPPORT_SHADER_GATHER | (image & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT ? UINT(D3D11_FORMAT_SUPPORT_RENDER_TARGET) : 0);
        return S_OK;
    }
    if (!deep && f.block == 1 && !f.typeless) {
        if (buffer & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) s |= D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER;
        if (buffer & VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT) s |= D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_SHADER_LOAD;
        if (buffer & VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT) s |= D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW;
        if (format == DXGI_FORMAT_R16_UINT || format == DXGI_FORMAT_R32_UINT) s |= D3D11_FORMAT_SUPPORT_IA_INDEX_BUFFER;
        if (f.bytes >= 4 && f.bytes % 4 == 0 && f.vk >= VK_FORMAT_R32_UINT && f.vk <= VK_FORMAT_R32G32B32A32_SFLOAT) s |= D3D11_FORMAT_SUPPORT_SO_BUFFER;
    }
    if (image & (VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        s |= D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_TEXTURECUBE | D3D11_FORMAT_SUPPORT_MIP | D3D11_FORMAT_SUPPORT_CPU_LOCKABLE |
             D3D11_FORMAT_SUPPORT_CAST_WITHIN_BIT_LAYOUT;
        if (f.block == 1) s |= D3D11_FORMAT_SUPPORT_TEXTURE1D;
        if (!deep) s |= D3D11_FORMAT_SUPPORT_TEXTURE3D;
    }
    // Views of a format with depth are of its readable half.
    bool readable = !(format == DXGI_FORMAT_D16_UNORM || format == DXGI_FORMAT_D32_FLOAT || format == DXGI_FORMAT_D24_UNORM_S8_UINT || format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT);
    if (!f.typeless && readable && (image & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        s |= D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_SHADER_GATHER;
        if (image & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) s |= D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
        if (deep || format == DXGI_FORMAT_R32_FLOAT || format == DXGI_FORMAT_R16_UNORM) s |= D3D11_FORMAT_SUPPORT_SHADER_SAMPLE | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE_COMPARISON | D3D11_FORMAT_SUPPORT_SHADER_GATHER_COMPARISON;
    }
    bool drawn = !deep && !f.typeless && (image & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
    if (drawn) {
        s |= D3D11_FORMAT_SUPPORT_RENDER_TARGET;
        if (image & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) s |= D3D11_FORMAT_SUPPORT_BLENDABLE;
        if (image & VK_FORMAT_FEATURE_BLIT_DST_BIT) s |= D3D11_FORMAT_SUPPORT_MIP_AUTOGEN;
    }
    if (!f.typeless && deep && !readable && (image & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) s |= D3D11_FORMAT_SUPPORT_DEPTH_STENCIL;
    if (!deep && !f.typeless && (image & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) s |= D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW;
    if (s & (D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_DEPTH_STENCIL)) {
        UINT levels = 0;
        CheckMultisampleQualityLevels(format, 4, &levels);
        if (levels) {
            s |= D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET | D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
            if (!deep && f.numbers == Format::Fraction) s |= D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE;
        }
    }
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R16G16B16A16_FLOAT:
        s |= D3D11_FORMAT_SUPPORT_DISPLAY;
        break;
    default: break;
    }
    *out = s;
    return s ? S_OK : E_FAIL;
}

HRESULT Device::CheckMultisampleQualityLevels(DXGI_FORMAT format, UINT samples, UINT* out) {
    if (!out) return E_INVALIDARG;
    *out = 0;
    bool deep = depthOnly(format);
    Format f = formatOf(format, deep);
    if (!f || !samples || samples > 32) return E_FAIL;
    if (samples & (samples - 1)) return S_OK;
    if (samples == 1) {
        *out = 1;
        return S_OK;
    }
    if (f.block != 1) return S_OK;
    VkPhysicalDeviceImageFormatInfo2 ask = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    ask.format = f.vk;
    ask.type = VK_IMAGE_TYPE_2D;
    ask.tiling = VK_IMAGE_TILING_OPTIMAL;
    ask.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | (deep ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VkImageFormatProperties2 can = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    if (gpu_->vk.GetPhysicalDeviceImageFormatProperties2(gpu_->physical, &ask, &can) == VK_SUCCESS && (can.imageFormatProperties.sampleCounts & samples)) *out = 1;
    return S_OK;
}

HRESULT Device::CheckFeatureSupport(D3D11_FEATURE feature, void* data, UINT size) {
    if (!data) return E_INVALIDARG;
    auto& caps = gpu_->caps;
    auto answer = [&](auto value) {
        if (size != sizeof value) return E_INVALIDARG;
        memcpy(data, &value, sizeof value);
        return S_OK;
    };
    switch (feature) {
    case D3D11_FEATURE_THREADING: return answer(D3D11_FEATURE_DATA_THREADING{TRUE, TRUE});
    case D3D11_FEATURE_DOUBLES: return answer(D3D11_FEATURE_DATA_DOUBLES{FALSE});
    case D3D11_FEATURE_FORMAT_SUPPORT: {
        auto d = static_cast<D3D11_FEATURE_DATA_FORMAT_SUPPORT*>(data);
        return size == sizeof *d ? CheckFormatSupport(d->InFormat, &d->OutFormatSupport) : E_INVALIDARG;
    }
    case D3D11_FEATURE_FORMAT_SUPPORT2: {
        auto d = static_cast<D3D11_FEATURE_DATA_FORMAT_SUPPORT2*>(data);
        if (size != sizeof *d) return E_INVALIDARG;
        d->OutFormatSupport2 = 0;
        Format f = formatOf(d->InFormat, false);
        if (!f || f.typeless) return f ? S_OK : E_FAIL;
        auto can = features(d->InFormat, false);
        if (can & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) {
            d->OutFormatSupport2 |= D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE;
            if (caps.features.shaderStorageImageReadWithoutFormat || f.vk == VK_FORMAT_R32_SFLOAT || f.vk == VK_FORMAT_R32_UINT || f.vk == VK_FORMAT_R32_SINT)
                d->OutFormatSupport2 |= D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD;
        }
        if (can & VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT)
            d->OutFormatSupport2 |= D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_ADD | D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_BITWISE_OPS |
                                    D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_COMPARE_STORE_OR_COMPARE_EXCHANGE | D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_EXCHANGE |
                                    D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_SIGNED_MIN_OR_MAX | D3D11_FORMAT_SUPPORT2_UAV_ATOMIC_UNSIGNED_MIN_OR_MAX;
        return S_OK;
    }
    case D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS: return answer(D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS{TRUE});
    case D3D11_FEATURE_D3D11_OPTIONS: {
        D3D11_FEATURE_DATA_D3D11_OPTIONS o = {};
        o.DiscardAPIsSeenByDriver = o.FlagsForUpdateAndCopySeenByDriver = TRUE;
        o.ClearView = o.CopyWithOverlap = TRUE;
        o.ConstantBufferPartialUpdate = o.ConstantBufferOffsetting = TRUE;
        o.MapNoOverwriteOnDynamicConstantBuffer = o.MapNoOverwriteOnDynamicBufferSRV = TRUE;
        o.MultisampleRTVWithForcedSampleCountOne = FALSE;
        return answer(o);
    }
    case D3D11_FEATURE_ARCHITECTURE_INFO: return answer(D3D11_FEATURE_DATA_ARCHITECTURE_INFO{TRUE});
    case D3D11_FEATURE_D3D9_OPTIONS: return answer(D3D11_FEATURE_DATA_D3D9_OPTIONS{TRUE});
    case D3D11_FEATURE_SHADER_MIN_PRECISION_SUPPORT: return answer(D3D11_FEATURE_DATA_SHADER_MIN_PRECISION_SUPPORT{0, 0});
    case D3D11_FEATURE_D3D9_SHADOW_SUPPORT: return answer(D3D11_FEATURE_DATA_D3D9_SHADOW_SUPPORT{TRUE});
    case D3D11_FEATURE_D3D11_OPTIONS1: {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 o = {};
        o.MinMaxFiltering = caps.samplerMinMax;
        o.ClearViewAlsoSupportsDepthOnlyFormats = TRUE;
        return answer(o);
    }
    case D3D11_FEATURE_D3D9_SIMPLE_INSTANCING_SUPPORT: return answer(D3D11_FEATURE_DATA_D3D9_SIMPLE_INSTANCING_SUPPORT{TRUE});
    case D3D11_FEATURE_MARKER_SUPPORT: return answer(D3D11_FEATURE_DATA_MARKER_SUPPORT{FALSE});
    case D3D11_FEATURE_D3D9_OPTIONS1: return answer(D3D11_FEATURE_DATA_D3D9_OPTIONS1{TRUE, TRUE, TRUE, TRUE});
    case D3D11_FEATURE_D3D11_OPTIONS2: {
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 o = {};
        o.PSSpecifiedStencilRefSupported = caps.stencilExport;
        o.TypedUAVLoadAdditionalFormats = caps.features.shaderStorageImageReadWithoutFormat;
        o.UnifiedMemoryArchitecture = TRUE;
        return answer(o);
    }
    case D3D11_FEATURE_D3D11_OPTIONS3: return answer(D3D11_FEATURE_DATA_D3D11_OPTIONS3{caps.layerFromVertex});
    case D3D11_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT: return answer(D3D11_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT{32, 40});
    case D3D11_FEATURE_D3D11_OPTIONS4: return answer(D3D11_FEATURE_DATA_D3D11_OPTIONS4{TRUE});
    case D3D11_FEATURE_SHADER_CACHE: return answer(D3D11_FEATURE_DATA_SHADER_CACHE{D3D11_SHADER_CACHE_SUPPORT_AUTOMATIC_INPROC_CACHE | D3D11_SHADER_CACHE_SUPPORT_AUTOMATIC_DISK_CACHE});
    case D3D11_FEATURE_D3D11_OPTIONS5: return answer(D3D11_FEATURE_DATA_D3D11_OPTIONS5{D3D11_SHARED_RESOURCE_TIER_0});
    default: return E_INVALIDARG;
    }
}

// ================ For DXGI ================

HRESULT Device::GetAdapter(IDXGIAdapter** out) {
    if (!out) return DXGI_ERROR_INVALID_CALL;
    *out = referenced(adapter_.get());
    return S_OK;
}

HRESULT Device::CreateSurface(const DXGI_SURFACE_DESC* desc, UINT count, DXGI_USAGE usage, const DXGI_SHARED_RESOURCE*, IDXGISurface** out) {
    if (!desc || !out) return DXGI_ERROR_INVALID_CALL;
    D3D11_TEXTURE2D_DESC d = {desc->Width, desc->Height, 1, 1, desc->Format, desc->SampleDesc, D3D11_USAGE_DEFAULT, 0, 0, 0};
    if (usage & DXGI_USAGE_RENDER_TARGET_OUTPUT) d.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (usage & DXGI_USAGE_SHADER_INPUT) d.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    for (UINT i = 0; i < count; i++) {
        Com<ID3D11Texture2D> texture;
        HRESULT hr = CreateTexture2D(&d, nullptr, texture.put());
        if (SUCCEEDED(hr)) hr = texture->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(&out[i]));
        if (FAILED(hr)) {
            while (i--) out[i]->Release();
            return hr;
        }
    }
    return S_OK;
}

HRESULT Device::QueryResourceResidency(IUnknown* const*, DXGI_RESIDENCY* out, UINT count) {
    std::fill_n(out, count, DXGI_RESIDENCY_FULLY_RESIDENT);
    return S_OK;
}

HRESULT Device::SetMaximumFrameLatency(UINT latency) {
    if (latency > DXGI_MAX_SWAP_CHAIN_BUFFERS) return DXGI_ERROR_INVALID_CALL;
    latency_ = latency ? latency : 3;
    return S_OK;
}

HRESULT Device::ReclaimResources(UINT count, IDXGIResource* const*, WINBOOL* discarded) {
    if (discarded) std::fill_n(discarded, count, FALSE);
    return S_OK;
}
HRESULT Device::ReclaimResources1(UINT count, IDXGIResource* const*, DXGI_RECLAIM_RESOURCE_RESULTS* results) {
    if (results) std::fill_n(results, count, DXGI_RECLAIM_RESOURCE_RESULT_OK);
    return S_OK;
}

HRESULT Device::EnqueueSetEvent(HANDLE event) {
    immediate_->Flush1(D3D11_CONTEXT_TYPE_ALL, event);
    return S_OK;
}

// ================ Making one ================

HRESULT createDevice(IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, Device** out) {
    static const D3D_FEATURE_LEVEL usual[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
                                              D3D_FEATURE_LEVEL_9_3, D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_1};
    if (!levels || !count) {
        levels = usual;
        count = std::size(usual);
    }
    D3D_FEATURE_LEVEL level = {};
    for (UINT i = 0; i < count && !level; i++)
        if (levels[i] <= D3D_FEATURE_LEVEL_11_1) level = levels[i];
    if (!level) return E_INVALIDARG;

    Com<IDXGIAdapter> chosen = adapter;
    if (!chosen) {
        // By name at run time: a game may bring d3d11.dll in without the other.
        HMODULE dxgi = LoadLibraryA("dxgi.dll");
        auto make = dxgi ? reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
        Com<IDXGIFactory1> factory;
        if (!make || FAILED(make(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.put()))) || FAILED(factory->EnumAdapters(0, chosen.put()))) {
            log("no adapter from dxgi.dll");
            return DXGI_ERROR_UNSUPPORTED;
        }
    }
    if (!out) return S_FALSE;
    auto gpu = Gpu::create();
    if (!gpu) return DXGI_ERROR_UNSUPPORTED;
    auto device = new Device(std::move(gpu), chosen.get(), level, flags);
    device->AddRef();
    *out = device;
    return S_OK;
}

}  // namespace gd

// ================ What d3d11.dll exports ================

using namespace gd;

extern "C" HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
                                                         UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** out,
                                                         D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    if (out) *out = nullptr;
    if (context) *context = nullptr;
    if (swapChain) *swapChain = nullptr;
    if (adapter && type != D3D_DRIVER_TYPE_UNKNOWN) return E_INVALIDARG;
    if (forSteam())
        if (auto make = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(ready("d3d11.dll", "D3D11CreateDeviceAndSwapChain")))
            return make(adapter, type, software, flags, levels, count, sdk, desc, swapChain, out, level, context);
    Device* made = nullptr;
    bool wanted = out || context || swapChain;
    HRESULT hr = createDevice(adapter, flags, levels, count, wanted ? &made : nullptr);
    if (FAILED(hr)) return hr;
    if (!wanted) {
        if (level) *level = levels && count ? std::min(levels[0], D3D_FEATURE_LEVEL_11_1) : D3D_FEATURE_LEVEL_11_0;
        return hr;
    }
    Com<ID3D11Device> device = made;
    made->Release();
    if (swapChain && desc) {
        Com<IDXGIAdapter> from;
        Com<IDXGIFactory> factory;
        made->GetAdapter(from.put());
        hr = from->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(factory.put()));
        DXGI_SWAP_CHAIN_DESC d = *desc;
        if (SUCCEEDED(hr)) hr = factory->CreateSwapChain(device.get(), &d, swapChain);
        if (FAILED(hr)) return hr;
    }
    if (level) *level = made->GetFeatureLevel();
    if (context) made->GetImmediateContext(context);
    if (out) *out = device.take();
    return S_OK;
}

extern "C" HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
                                             UINT count, UINT sdk, ID3D11Device** out, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    return D3D11CreateDeviceAndSwapChain(adapter, type, software, flags, levels, count, sdk, nullptr, nullptr, out, level, context);
}

extern "C" HRESULT WINAPI D3D11CoreCreateDevice(IDXGIFactory*, IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, ID3D11Device** out) {
    return D3D11CreateDeviceAndSwapChain(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, count, D3D11_SDK_VERSION, nullptr, nullptr, out, nullptr, nullptr);
}

// For dxgi.dll, which tells games how much of the memory for pictures is in use.
extern "C" UINT64 WINAPI GameDeckVideoMemory() { return Gpu::taken; }
