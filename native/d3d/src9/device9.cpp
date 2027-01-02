#include "device9.h"

#include "../src/chip.h"
#include "../src/log.h"

#include <algorithm>

namespace gd {
namespace {

// The object behind an interface of the game's.
Surface9* own(IDirect3DSurface9* p) { return static_cast<Surface9*>(p); }

D3D11_BOX boxFor11(const D3DBOX& b) { return {b.Left, b.Top, b.Front, b.Right, b.Bottom, b.Back}; }

UINT fullChain(UINT width, UINT height, UINT depth) {
    UINT most = std::max({width, height, depth}), count = 1;
    while (most >>= 1) count++;
    return count;
}

}  // namespace

// How many samples a surface gets for what the game asked.
UINT samplesOf(D3DMULTISAMPLE_TYPE type, DWORD quality) {
    if (type == D3DMULTISAMPLE_NONE) return 1;
    if (type == D3DMULTISAMPLE_NONMASKABLE) return quality ? 4 : 2;
    return type <= 2 ? 2 : 4;
}

// ================ The device itself ================

Device9::Device9(Direct3D9* parent, Device* engine, const D3DDEVICE_CREATION_PARAMETERS& made, bool extended)
    : parent_(parent), engine_(engine), made_(made), extended_(extended) {
    if (made.BehaviorFlags & D3DCREATE_MULTITHREADED) engine_->lock.on = true;
    software_ = made.BehaviorFlags & D3DCREATE_SOFTWARE_VERTEXPROCESSING;
    for (UINT i = 0; i < 256; i++) gamma_.red[i] = gamma_.green[i] = gamma_.blue[i] = WORD(i * 257);
}

Device9::~Device9() {
    context().ClearState();
    if (cursor_) DestroyCursor(cursor_);
    // The chip may still draw with some of it; the engine sees to that.
    context().Flush();
}

HRESULT Device9::create(D3DPRESENT_PARAMETERS* parameters) {
    chain_ = new SwapChain9(this);
    HRESULT hr = chain_->create(*parameters);
    if (FAILED(hr)) return hr;
    *parameters = chain_->parameters();
    fixedVertices_ = new Program9(*engine_.get(), Diary::FixedVertices, {});
    fixedPixels_ = new Program9(*engine_.get(), Diary::FixedPixels, {});
    fixedVertices_->begin();
    fixedPixels_->begin();
    hr = makeDepth(*parameters);
    resetState();
    return hr;
}

HRESULT Device9::makeDepth(const D3DPRESENT_PARAMETERS& p) {
    ownDepth_ = nullptr;
    if (!p.EnableAutoDepthStencil) return D3D_OK;
    IDirect3DSurface9* made = nullptr;
    HRESULT hr = CreateDepthStencilSurface(p.BackBufferWidth, p.BackBufferHeight, p.AutoDepthStencilFormat, p.MultiSampleType, p.MultiSampleQuality,
                                           (p.Flags & D3DPRESENTFLAG_DISCARD_DEPTHSTENCIL) != 0, &made, nullptr);
    if (FAILED(hr)) return hr;
    // It is the device's own, and must not keep the device alive.
    ownDepth_ = own(made);
    made->Release();
    return D3D_OK;
}

void Device9::resetState() {
    recording_ = nullptr;
    recordingHeld_ = nullptr;
    passing_.clear();
    covers_ = false;
    for (auto& t : targets_) t.set(nullptr);
    targets_[0].set(chain_->picture());
    depth_.set(ownDepth_.get());
    chain_->picture()->storage->drawnInto(0);
    state_.defaults(ownDepth_.get() != nullptr, chain_->picture()->width(), chain_->picture()->height());
    dirty_ = ALL;
    samplersDirty_ = texturesDirty_ = ALL_SAMPLERS;
    streamsDirty_ = ALL_STREAMS;
}

HRESULT Device9::QueryInterface(REFIID iid, void** out) {
    if (extended_) return answer<IDirect3DDevice9Ex, IDirect3DDevice9>(this, iid, out);
    if (out && iid == __uuidof(IDirect3DDevice9Ex)) {
        *out = nullptr;
        return E_NOINTERFACE;
    }
    return answer<IDirect3DDevice9>(this, iid, out);
}

// A game never has to begin anew: nothing is lost when it is put aside.
HRESULT Device9::TestCooperativeLevel() { return D3D_OK; }
HRESULT Device9::CheckDeviceState(HWND) { return D3D_OK; }

UINT Device9::GetAvailableTextureMem() {
    uint64_t all = std::min<uint64_t>(videoMemory(), 0xFFF00000u), taken = Gpu::taken;
    // Whole megabytes, and always enough to go on with.
    return UINT(std::max<uint64_t>(all > taken ? all - taken : 0, 64ull << 20) >> 20 << 20);
}
HRESULT Device9::EvictManagedResources() { return D3D_OK; }
HRESULT Device9::GetDirect3D(IDirect3D9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = referenced(parent_.get());
    return D3D_OK;
}
HRESULT Device9::GetDeviceCaps(D3DCAPS9* out) {
    if (!out) return D3DERR_INVALIDCALL;
    fillCaps(out);
    return D3D_OK;
}
HRESULT Device9::GetDisplayMode(UINT chain, D3DDISPLAYMODE* out) { return chain ? D3DERR_INVALIDCALL : chain_->GetDisplayMode(out); }
HRESULT Device9::GetDisplayModeEx(UINT chain, D3DDISPLAYMODEEX* out, D3DDISPLAYROTATION* rotation) {
    return chain ? D3DERR_INVALIDCALL : chain_->GetDisplayModeEx(out, rotation);
}
HRESULT Device9::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = made_;
    return D3D_OK;
}

// ---- The mouse ----

HRESULT Device9::SetCursorProperties(UINT x, UINT y, IDirect3DSurface9* bitmap) {
    if (!bitmap) return D3DERR_INVALIDCALL;
    Surface9* s = own(bitmap);
    if (s->storage->desc.format != D3DFMT_A8R8G8B8) return D3DERR_INVALIDCALL;
    UINT w = s->width(), h = s->height();
    D3DLOCKED_RECT locked;
    if (FAILED(s->LockRect(&locked, nullptr, D3DLOCK_READONLY))) return D3DERR_INVALIDCALL;
    std::vector<uint8_t> none((w + 15) / 16 * 2 * h, 0xFF);
    ICONINFO info = {FALSE, x, y, CreateBitmap(int(w), int(h), 1, 1, none.data()), CreateBitmap(int(w), int(h), 1, 32, locked.pBits)};
    s->UnlockRect();
    HCURSOR made = CreateIconIndirect(&info);
    DeleteObject(info.hbmMask);
    DeleteObject(info.hbmColor);
    if (!made) return D3DERR_INVALIDCALL;
    if (cursorShown_) SetCursor(made);
    if (cursor_) DestroyCursor(cursor_);
    cursor_ = made;
    return D3D_OK;
}
void Device9::SetCursorPosition(int x, int y, DWORD) {
    POINT now;
    if (!GetCursorPos(&now) || now.x != x || now.y != y) SetCursorPos(x, y);
}
WINBOOL Device9::ShowCursor(WINBOOL show) {
    if (!cursor_) return FALSE;
    SetCursor(show ? cursor_ : nullptr);
    return std::exchange(cursorShown_, show != FALSE);
}

// ---- Swap chains ----

HRESULT Device9::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* parameters, IDirect3DSwapChain9** out) {
    if (!parameters || !out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (!parameters->Windowed) return D3DERR_INVALIDCALL;
    auto entered = enter();
    Ref<SwapChain9> made = new SwapChain9(this);
    HRESULT hr = made->create(*parameters);
    if (FAILED(hr)) return hr;
    *parameters = made->parameters();
    *out = referenced<IDirect3DSwapChain9>(made.get());
    return D3D_OK;
}
HRESULT Device9::GetSwapChain(UINT index, IDirect3DSwapChain9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (index) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DSwapChain9>(chain_.get());
    return D3D_OK;
}
UINT Device9::GetNumberOfSwapChains() { return 1; }
HRESULT Device9::Reset(D3DPRESENT_PARAMETERS* parameters) {
    if (!parameters) return D3DERR_INVALIDCALL;
    auto entered = enter();
    for (auto& t : targets_) t.set(nullptr);
    depth_.set(nullptr);
    HRESULT hr = chain_->reset(*parameters);
    if (SUCCEEDED(hr)) {
        *parameters = chain_->parameters();
        hr = makeDepth(*parameters);
    }
    resetState();
    return hr;
}
HRESULT Device9::ResetEx(D3DPRESENT_PARAMETERS* parameters, D3DDISPLAYMODEEX*) { return Reset(parameters); }
HRESULT Device9::Present(const RECT* from, const RECT* to, HWND window, const RGNDATA* region) { return chain_->Present(from, to, window, region, 0); }
HRESULT Device9::PresentEx(const RECT* from, const RECT* to, HWND window, const RGNDATA* region, DWORD flags) { return chain_->Present(from, to, window, region, flags); }
HRESULT Device9::GetBackBuffer(UINT chain, UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9** out) {
    if (out) *out = nullptr;
    return chain ? D3DERR_INVALIDCALL : chain_->GetBackBuffer(index, type, out);
}
HRESULT Device9::GetFrontBufferData(UINT chain, IDirect3DSurface9* to) { return chain ? D3DERR_INVALIDCALL : chain_->GetFrontBufferData(to); }
HRESULT Device9::GetRasterStatus(UINT chain, D3DRASTER_STATUS* out) { return chain ? D3DERR_INVALIDCALL : chain_->GetRasterStatus(out); }
HRESULT Device9::SetDialogBoxMode(WINBOOL) { return D3D_OK; }
void Device9::SetGammaRamp(UINT, DWORD, const D3DGAMMARAMP* ramp) {
    if (ramp) gamma_ = *ramp;
}
void Device9::GetGammaRamp(UINT, D3DGAMMARAMP* out) {
    if (out) *out = gamma_;
}
HRESULT Device9::WaitForVBlank(UINT) {
    UINT rate = screenMode().RefreshRate;
    Sleep(1000 / (rate ? rate : 60));
    return D3D_OK;
}
HRESULT Device9::GetGPUThreadPriority(INT* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = priority_;
    return D3D_OK;
}
HRESULT Device9::SetGPUThreadPriority(INT priority) {
    priority_ = priority;
    return D3D_OK;
}
HRESULT Device9::CheckResourceResidency(IDirect3DResource9**, UINT32) { return D3D_OK; }
HRESULT Device9::SetMaximumFrameLatency(UINT latency) { return FAILED(engine_->SetMaximumFrameLatency(latency)) ? D3DERR_INVALIDCALL : D3D_OK; }
HRESULT Device9::GetMaximumFrameLatency(UINT* out) { return out ? engine_->GetMaximumFrameLatency(out) : D3DERR_INVALIDCALL; }

// ================ Textures, surfaces and buffers ================

template <class T, class Interface>
HRESULT Device9::makeTexture(StorageDesc d, DWORD usage, D3DPOOL pool, D3DFORMAT format, Interface** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (!d.width || !d.height || !d.depth) return D3DERR_INVALIDCALL;
    if (pool == D3DPOOL_MANAGED && (extended_ || (usage & (D3DUSAGE_DYNAMIC | D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)))) return D3DERR_INVALIDCALL;
    auto entered = enter();
    const Format9& f = format9(format);
    UINT chain = fullChain(d.width, d.height, d.volume ? d.depth : 1);
    bool makes = (usage & D3DUSAGE_AUTOGENMIPMAP) && pool != D3DPOOL_SYSTEMMEM && pool != D3DPOOL_SCRATCH;
    if (d.levels > chain) return D3DERR_INVALIDCALL;
    if (makes && d.levels > 1) return D3DERR_INVALIDCALL;
    // Blocks cannot be drawn smaller, and neither can depth.
    if (makes) d.levels = f.block == 1 && f.depth == DXGI_FORMAT_UNKNOWN ? chain : 1;
    if (!d.levels) d.levels = chain;
    d.format = format;
    d.usage = usage;
    d.pool = pool;
    d.lockable = pool != D3DPOOL_DEFAULT || (usage & D3DUSAGE_DYNAMIC) || format == D3DFMT_D16_LOCKABLE || format == D3DFMT_D32F_LOCKABLE;
    Ref<Storage9> storage = new Storage9(*this, d);
    HRESULT hr = storage->create();
    if (FAILED(hr)) {
        GD_LOG_SOME("no texture of format %#x, %ux%ux%u, usage %#lx, pool %d", UINT(format), d.width, d.height, d.depth, usage, pool);
        return hr;
    }
    storage->ownMips = makes && d.levels > 1;
    Ref<T> made = new T(this, storage);
    *out = referenced<Interface>(made.get());
    return D3D_OK;
}

HRESULT Device9::CreateTexture(UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared) {
    // Devices of Ex share textures, and take the game's own memory for one of the system's.
    if (shared && !extended_ && *shared) return D3DERR_NOTAVAILABLE;
    if (shared && *shared && pool != D3DPOOL_SYSTEMMEM && pool != D3DPOOL_DEFAULT) return D3DERR_NOTAVAILABLE;
    StorageDesc d = {};
    d.width = width;
    d.height = height;
    d.levels = levels;
    if (extended_ && pool == D3DPOOL_DEFAULT && levels == 1) d.shared = shared;
    else if (shared && *shared && pool != D3DPOOL_SYSTEMMEM) return D3DERR_NOTAVAILABLE;
    HRESULT hr = makeTexture<Flat9>(d, usage, pool, format, out);
    if (SUCCEEDED(hr) && shared && *shared && pool == D3DPOOL_SYSTEMMEM) {
        // The game's own memory is where it begins.
        D3DLOCKED_RECT locked;
        auto& s = *texelsOf(*out)->storage;
        if (SUCCEEDED((*out)->LockRect(0, &locked, nullptr, 0))) {
            memcpy(locked.pBits, *shared, s.size(0));
            (*out)->UnlockRect(0);
        }
        GD_LOG_SOME("a texture in the game's own memory is a copy of it");
    }
    return hr;
}
HRESULT Device9::CreateVolumeTexture(UINT width, UINT height, UINT depth, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DVolumeTexture9** out,
                                     HANDLE* shared) {
    if (shared && *shared) return D3DERR_NOTAVAILABLE;
    if (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) return D3DERR_INVALIDCALL;
    StorageDesc d = {};
    d.width = width;
    d.height = height;
    d.depth = depth;
    d.levels = levels;
    d.volume = true;
    return makeTexture<Deep9>(d, usage & ~DWORD(D3DUSAGE_AUTOGENMIPMAP), pool, format, out);
}
HRESULT Device9::CreateCubeTexture(UINT edge, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DCubeTexture9** out, HANDLE* shared) {
    if (shared && *shared) return D3DERR_NOTAVAILABLE;
    StorageDesc d = {};
    d.width = d.height = edge;
    d.levels = levels;
    d.layers = 6;
    return makeTexture<Cube9>(d, usage, pool, format, out);
}

HRESULT Device9::CreateVertexBuffer(UINT size, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** out, HANDLE*) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (!size || pool == D3DPOOL_SCRATCH || (pool == D3DPOOL_MANAGED && extended_)) return D3DERR_INVALIDCALL;
    auto entered = enter();
    Ref<Vertices9> made = new Vertices9(this, size, usage, fvf, pool);
    HRESULT hr = made->create();
    if (SUCCEEDED(hr)) *out = referenced<IDirect3DVertexBuffer9>(made.get());
    return hr;
}
HRESULT Device9::CreateIndexBuffer(UINT size, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer9** out, HANDLE*) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (!size || (format != D3DFMT_INDEX16 && format != D3DFMT_INDEX32) || pool == D3DPOOL_SCRATCH || (pool == D3DPOOL_MANAGED && extended_)) return D3DERR_INVALIDCALL;
    auto entered = enter();
    Ref<Indices9> made = new Indices9(this, size, usage, format, pool);
    HRESULT hr = made->create();
    if (SUCCEEDED(hr)) *out = referenced<IDirect3DIndexBuffer9>(made.get());
    return hr;
}

HRESULT Device9::makeSurface(const StorageDesc& d, IDirect3DSurface9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    auto entered = enter();
    Ref<Storage9> storage = new Storage9(*this, d);
    HRESULT hr = storage->create();
    if (FAILED(hr)) {
        GD_LOG_SOME("no surface of format %#x, %ux%u, usage %#lx, pool %d", UINT(d.format), d.width, d.height, d.usage, d.pool);
        return hr;
    }
    Ref<Surface9> made = new Surface9(this, storage, 0, nullptr, nullptr);
    *out = referenced<IDirect3DSurface9>(made.get());
    return D3D_OK;
}
HRESULT Device9::CreateRenderTarget(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample, DWORD quality, WINBOOL lockable, IDirect3DSurface9** out,
                                    HANDLE* shared) {
    if (!format9(format).target) return D3DERR_INVALIDCALL;
    if (shared && !extended_ && *shared) return D3DERR_NOTAVAILABLE;
    StorageDesc d = {};
    if (extended_) d.shared = shared;
    d.width = width;
    d.height = height;
    d.format = format;
    d.usage = D3DUSAGE_RENDERTARGET;
    d.samples = samplesOf(multisample, quality);
    d.multisample = multisample;
    d.quality = quality;
    d.texture = false;
    d.lockable = lockable && d.samples == 1;
    return makeSurface(d, out);
}
HRESULT Device9::CreateDepthStencilSurface(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample, DWORD quality, WINBOOL discard,
                                           IDirect3DSurface9** out, HANDLE*) {
    if (format9(format).depth == DXGI_FORMAT_UNKNOWN) return D3DERR_INVALIDCALL;
    StorageDesc d = {};
    d.width = width;
    d.height = height;
    d.format = format;
    d.usage = D3DUSAGE_DEPTHSTENCIL;
    d.samples = samplesOf(multisample, quality);
    d.multisample = multisample;
    d.quality = quality;
    d.texture = false;
    d.lockable = d.samples == 1 && (format == D3DFMT_D16_LOCKABLE || format == D3DFMT_D32F_LOCKABLE);
    d.discards = discard && !d.lockable;
    return makeSurface(d, out);
}
HRESULT Device9::CreateOffscreenPlainSurface(UINT width, UINT height, D3DFORMAT format, D3DPOOL pool, IDirect3DSurface9** out, HANDLE*) {
    if (pool == D3DPOOL_MANAGED) return D3DERR_INVALIDCALL;
    StorageDesc d = {};
    d.width = width;
    d.height = height;
    d.format = format;
    d.pool = pool;
    d.texture = false;
    return makeSurface(d, out);
}
HRESULT Device9::CreateRenderTargetEx(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample, DWORD quality, WINBOOL lockable, IDirect3DSurface9** out,
                                      HANDLE* shared, DWORD) {
    return CreateRenderTarget(width, height, format, multisample, quality, lockable, out, shared);
}
HRESULT Device9::CreateOffscreenPlainSurfaceEx(UINT width, UINT height, D3DFORMAT format, D3DPOOL pool, IDirect3DSurface9** out, HANDLE* shared, DWORD) {
    return CreateOffscreenPlainSurface(width, height, format, pool, out, shared);
}
HRESULT Device9::CreateDepthStencilSurfaceEx(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample, DWORD quality, WINBOOL discard,
                                             IDirect3DSurface9** out, HANDLE* shared, DWORD) {
    return CreateDepthStencilSurface(width, height, format, multisample, quality, discard, out, shared);
}

// ---- Copies ----

HRESULT Device9::UpdateSurface(IDirect3DSurface9* source, const RECT* rect, IDirect3DSurface9* target, const POINT* point) {
    if (!source || !target) return D3DERR_INVALIDCALL;
    Surface9 &from = *own(source), &to = *own(target);
    if (from.storage->desc.pool != D3DPOOL_SYSTEMMEM || to.storage->desc.pool != D3DPOOL_DEFAULT || to.storage->desc.samples > 1 || to.storage->isDepth()) return D3DERR_INVALIDCALL;
    auto entered = enter();
    D3DBOX box;
    if (!from.boxOf(rect, box) || (point && (point->x < 0 || point->y < 0))) return D3DERR_INVALIDCALL;
    return to.storage->copyFrom(*from.storage, from.sub, box, to.sub, point ? UINT(point->x) : 0, point ? UINT(point->y) : 0, 0);
}
HRESULT Device9::UpdateTexture(IDirect3DBaseTexture9* source, IDirect3DBaseTexture9* target) {
    Texels *from = texelsOf(source), *to = texelsOf(target);
    if (!from || !to || from->kind != to->kind) return D3DERR_INVALIDCALL;
    auto entered = enter();
    return to->storage->update(*from->storage);
}
HRESULT Device9::GetRenderTargetData(IDirect3DSurface9* source, IDirect3DSurface9* target) {
    if (!source || !target) return D3DERR_INVALIDCALL;
    Surface9 &from = *own(source), &to = *own(target);
    if (to.storage->desc.pool != D3DPOOL_SYSTEMMEM || from.storage->desc.pool != D3DPOOL_DEFAULT) return D3DERR_INVALIDCALL;
    auto entered = enter();
    return from.storage->read(from.sub, *to.storage, to.sub);
}

Ref<Image> Device9::resolved(Storage9& from) {
    ImageDesc d = from.image->desc;
    d.samples = 1;
    d.format = from.format.image;
    if (!resolved_ || resolved_->desc.width != d.width || resolved_->desc.height != d.height || resolved_->desc.format != d.format) {
        d.bind = D3D11_BIND_SHADER_RESOURCE;
        resolved_ = nullptr;
        if (FAILED(engine_->createImage(d, nullptr, false, resolved_))) return nullptr;
    }
    context().ResolveSubresource(interfaceOf(resolved_.get()), 0, from.resource(), 0, from.format.plain);
    return resolved_;
}

HRESULT Device9::copy(Surface9& from, const RECT* fromRect, Surface9& to, const RECT* toRect, bool smooth) {
    Storage9 &a = *from.storage, &b = *to.storage;
    D3DBOX source, target;
    if (!from.boxOf(fromRect, source) || !to.boxOf(toRect, target)) return D3DERR_INVALIDCALL;
    if (!a.image || !b.image) return a.desc.format == FORMAT_NULL || b.desc.format == FORMAT_NULL ? D3D_OK : D3DERR_INVALIDCALL;
    a.ready();
    b.ready();
    bool same = a.image->format.vk == b.image->format.vk;
    bool sized = source.Right - source.Left == target.Right - target.Left && source.Bottom - source.Top == target.Bottom - target.Top;
    if (a.isDepth() != b.isDepth()) return D3DERR_INVALIDCALL;
    bool all = !memcmp(&source, &(const D3DBOX&)from.whole(), sizeof source) && !memcmp(&target, &(const D3DBOX&)to.whole(), sizeof target);
    Ref<Image> image = a.image;
    UINT fromSub = from.sub;
    if (a.image->desc.samples > 1) {
        if (a.isDepth()) {
            if (b.image->desc.samples != a.image->desc.samples || !all || !sized || !same) {
                GD_LOG_SOME("depth of several samples is copied into another size");
                return D3D_OK;
            }
        } else if (b.image->desc.samples != a.image->desc.samples) {
            if (same && sized && all) {
                context().ResolveSubresource(b.resource(), to.sub, a.resource(), from.sub, a.format.plain);
                b.drawnInto(to.sub);
                return D3D_OK;
            }
            image = resolved(a);
            if (!image) return D3DERR_INVALIDCALL;
            fromSub = 0;
        }
    }
    if (same && sized) {
        D3D11_BOX box = boxFor11(source);
        context().CopySubresourceRegion(b.resource(), to.sub, target.Left, target.Top, 0, interfaceOf(image.get()), fromSub, a.isDepth() ? nullptr : &box);
    } else {
        if (b.image->desc.samples > 1 || image->format.block > 1 || b.image->format.block > 1) {
            GD_LOG_SOME("a surface of format %#x is not stretched into one of format %#x", UINT(a.desc.format), UINT(b.desc.format));
            return D3DERR_INVALIDCALL;
        }
        UINT fromMips = image->desc.mips, toMips = b.image->desc.mips;
        context().emit([=, target9 = b.image, of = image, toSub = to.sub](Renderer& r) {
            VkOffset3D where[2] = {{int32_t(target.Left), int32_t(target.Top), 0}, {int32_t(target.Right), int32_t(target.Bottom), 1}};
            VkOffset3D what[2] = {{int32_t(source.Left), int32_t(source.Top), 0}, {int32_t(source.Right), int32_t(source.Bottom), 1}};
            r.blit(*target9, toSub % toMips, toSub / toMips, where, *of, fromSub % fromMips, fromSub / fromMips, what, smooth);
        });
    }
    b.drawnInto(to.sub);
    return D3D_OK;
}

HRESULT Device9::StretchRect(IDirect3DSurface9* source, const RECT* fromRect, IDirect3DSurface9* target, const RECT* toRect, D3DTEXTUREFILTERTYPE filter) {
    if (!source || !target || source == target) return D3DERR_INVALIDCALL;
    Surface9 &from = *own(source), &to = *own(target);
    if (from.storage->desc.pool != D3DPOOL_DEFAULT || to.storage->desc.pool != D3DPOOL_DEFAULT) return D3DERR_INVALIDCALL;
    auto entered = enter();
    return copy(from, fromRect, to, toRect, filter == D3DTEXF_LINEAR);
}

HRESULT Device9::ColorFill(IDirect3DSurface9* surface, const RECT* rect, D3DCOLOR color) {
    if (!surface) return D3DERR_INVALIDCALL;
    Surface9& s = *own(surface);
    if (s.storage->desc.pool != D3DPOOL_DEFAULT) return D3DERR_INVALIDCALL;
    auto entered = enter();
    D3DBOX box;
    if (!s.boxOf(rect, box)) return D3DERR_INVALIDCALL;
    s.storage->ready();
    Rtv* view = s.storage->target(s.sub, false);
    if (!view) {
        GD_LOG_SOME("a surface of format %#x is not filled with a colour", UINT(s.storage->desc.format));
        return s.storage->desc.format == FORMAT_NULL ? D3D_OK : D3DERR_INVALIDCALL;
    }
    std::array<float, 4> c = {float(color >> 16 & 255) / 255, float(color >> 8 & 255) / 255, float(color & 255) / 255, float(color >> 24) / 255};
    std::vector<VkRect2D> rects = {{{int32_t(box.Left), int32_t(box.Top)}, {box.Right - box.Left, box.Bottom - box.Top}}};
    context().emit([view = Ref<Rtv>(view), c, rects, whole = !rect](Renderer& r) { r.clearColor(*view, c, whole ? nullptr : &rects); });
    s.storage->drawnInto(s.sub);
    return D3D_OK;
}

HRESULT Device9::ComposeRects(IDirect3DSurface9*, IDirect3DSurface9*, IDirect3DVertexBuffer9*, UINT, IDirect3DVertexBuffer9*, D3DCOMPOSERECTSOP, INT, INT) {
    GD_LOG_SOME("ComposeRects");
    return D3DERR_INVALIDCALL;
}
HRESULT Device9::SetConvolutionMonoKernel(UINT, UINT, float*, float*) { return D3D_OK; }

// ================ What is drawn into ================

HRESULT Device9::SetRenderTarget(DWORD index, IDirect3DSurface9* given) {
    if (index >= 4 || (!index && !given)) return D3DERR_INVALIDCALL;
    auto entered = enter();
    Surface9* s = given ? own(given) : nullptr;
    if (s && !(s->storage->desc.usage & D3DUSAGE_RENDERTARGET)) return D3DERR_INVALIDCALL;
    auto& t = targets_[index];
    if (!(t.surface == s)) {
        // Whatever is still to be drawn counts for the one that goes as well.
        if (t.surface) t.surface->storage->drawnInto(t.surface->sub);
        if (s) s->storage->drawnInto(s->sub);
        t.set(s);
        dirty_ |= TARGETS;
    }
    if (index) return D3D_OK;
    D3DVIEWPORT9 all = {0, 0, s->width(), s->height(), 0, 1};
    state_.viewport = all;
    state_.scissor = {0, 0, LONG(all.Width), LONG(all.Height)};
    dirty_ |= VIEWPORT | SCISSOR | (transformed_ ? VERTEX_EXTRA : 0);
    return D3D_OK;
}
HRESULT Device9::GetRenderTarget(DWORD index, IDirect3DSurface9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (index >= 4) return D3DERR_INVALIDCALL;
    if (!targets_[index].surface) return D3DERR_NOTFOUND;
    *out = referenced<IDirect3DSurface9>(targets_[index].surface.get());
    return D3D_OK;
}
HRESULT Device9::SetDepthStencilSurface(IDirect3DSurface9* given) {
    auto entered = enter();
    Surface9* s = given ? own(given) : nullptr;
    if (s && !s->storage->isDepth()) return D3DERR_INVALIDCALL;
    if (depth_.surface == s) return D3D_OK;
    if (depth_.surface && depth_.surface->storage->desc.discards) {
        // The game may yet come back to it, whatever it has said.
        auto& mine = depth_.surface->storage;
        if (std::find(passing_.begin(), passing_.end(), mine.get()) == passing_.end()) passing_.push_back(mine);
    }
    if (s) s->storage->drawnInto(s->sub);
    depth_.set(s);
    dirty_ |= TARGETS;
    return D3D_OK;
}
void Device9::letGo() {
    if (depth_.surface && depth_.surface->storage->desc.discards) passing_.push_back(depth_.surface->storage);
    for (auto& s : passing_) context().DiscardResource(s->resource());
    passing_.clear();
}
HRESULT Device9::GetDepthStencilSurface(IDirect3DSurface9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (!depth_.surface) return D3DERR_NOTFOUND;
    *out = referenced<IDirect3DSurface9>(depth_.surface.get());
    return D3D_OK;
}
HRESULT Device9::BeginScene() { return D3D_OK; }
HRESULT Device9::EndScene() { return D3D_OK; }

HRESULT Device9::Clear(DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    if (count && !rects) return D3DERR_INVALIDCALL;
    if (!rects) count = 0;
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && !depth_.surface) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (dirty_ & TARGETS) applyTargets();
    // Only what the viewport and the scissors leave.
    auto& v = state_.viewport;
    RECT open = {LONG(v.X), LONG(v.Y), LONG(v.X + v.Width), LONG(v.Y + v.Height)};
    if (state_.render[D3DRS_SCISSORTESTENABLE]) {
        auto& s = state_.scissor;
        open = {std::max(open.left, s.left), std::max(open.top, s.top), std::min(open.right, s.right), std::min(open.bottom, s.bottom)};
    }
    auto cut = [&](UINT width, UINT height, std::vector<VkRect2D>& out) {
        RECT room = {open.left, open.top, std::min<LONG>(open.right, LONG(width)), std::min<LONG>(open.bottom, LONG(height))};
        auto add = [&](RECT r) {
            r = {std::max(r.left, room.left), std::max(r.top, room.top), std::min(r.right, room.right), std::min(r.bottom, room.bottom)};
            if (r.left < r.right && r.top < r.bottom) out.push_back({{int32_t(r.left), int32_t(r.top)}, {uint32_t(r.right - r.left), uint32_t(r.bottom - r.top)}});
        };
        if (!count) add(room);
        for (DWORD i = 0; i < count; i++) add({rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2});
        // Whether that is all there is, which costs the chip nothing.
        return out.size() == 1 && !out[0].offset.x && !out[0].offset.y && out[0].extent.width == width && out[0].extent.height == height;
    };
    if (flags & D3DCLEAR_TARGET) {
        std::array<float, 4> c = {float(color >> 16 & 255) / 255, float(color >> 8 & 255) / 255, float(color & 255) / 255, float(color >> 24) / 255};
        for (auto& t : targets_) {
            if (!t.surface) continue;
            Rtv* view = t.surface->storage->target(t.surface->sub, state_.render[D3DRS_SRGBWRITEENABLE]);
            if (!view) continue;
            std::vector<VkRect2D> where;
            bool whole = cut(t.surface->width(), t.surface->height(), where);
            if (where.empty()) continue;
            context().emit([view = Ref<Rtv>(view), c, where = std::move(where), whole](Renderer& r) { r.clearColor(*view, c, whole ? nullptr : &where); });
        }
    }
    VkImageAspectFlags aspects = (flags & D3DCLEAR_ZBUFFER ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (flags & D3DCLEAR_STENCIL ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    if (aspects && depth_.surface) {
        Surface9& s = *depth_.surface;
        // Stencil that nobody asked for goes with the depth, so that the chip need not keep it.
        if ((aspects & VK_IMAGE_ASPECT_DEPTH_BIT) && !s.storage->format.stencil) aspects |= VK_IMAGE_ASPECT_STENCIL_BIT;
        std::vector<VkRect2D> where;
        bool whole = cut(s.width(), s.height(), where);
        Dsv* view = s.storage->depthTarget(s.sub, false);
        if (view && !where.empty())
            context().emit([view = Ref<Dsv>(view), aspects, z, stencil, where = std::move(where), whole](Renderer& r) {
                r.clearDepth(*view, aspects, z, uint8_t(stencil), whole ? nullptr : &where);
            });
    }
    return D3D_OK;
}

// ================ State ================

HRESULT Device9::SetTransform(D3DTRANSFORMSTATETYPE type, const D3DMATRIX* matrix) {
    if (!matrix) return D3DERR_INVALIDCALL;
    int i = transformIndex(type);
    if (i < 0) return D3D_OK;
    auto entered = enter();
    if (recording_) {
        recording_->values.transforms[i] = *matrix;
        recording_->mask.transforms.set(size_t(i));
        return D3D_OK;
    }
    setTransform(uint32_t(i), *matrix);
    return D3D_OK;
}
void Device9::setTransform(uint32_t i, const D3DMATRIX& matrix) {
    if (!memcmp(&state_.transforms[i], &matrix, sizeof matrix)) return;
    state_.transforms[i] = matrix;
    dirty_ |= FIXED_NUMBERS;
    if (i == VIEW || i == PROJECTION) dirty_ |= VERTEX_EXTRA;
    // The projection says what fog is measured by.
    if (i == PROJECTION && state_.render[D3DRS_FOGENABLE]) dirty_ |= PROGRAMS;
}
HRESULT Device9::GetTransform(D3DTRANSFORMSTATETYPE type, D3DMATRIX* out) {
    if (!out) return D3DERR_INVALIDCALL;
    int i = transformIndex(type);
    if (i < 0) {
        *out = {};
        for (int k = 0; k < 4; k++) out->m[k][k] = 1;
        return D3D_OK;
    }
    *out = state_.transforms[i];
    return D3D_OK;
}
HRESULT Device9::MultiplyTransform(D3DTRANSFORMSTATETYPE type, const D3DMATRIX* by) {
    if (!by) return D3DERR_INVALIDCALL;
    int i = transformIndex(type);
    if (i < 0) return D3D_OK;
    auto entered = enter();
    const D3DMATRIX old = recording_ && recording_->mask.transforms.has(size_t(i)) ? recording_->values.transforms[i] : state_.transforms[i];
    D3DMATRIX product = {};
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            for (int k = 0; k < 4; k++) product.m[y][x] += by->m[y][k] * old.m[k][x];
    return SetTransform(type, &product);
}

HRESULT Device9::SetViewport(const D3DVIEWPORT9* given) {
    if (!given) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (recording_) {
        recording_->values.viewport = *given;
        recording_->mask.viewport = true;
        return D3D_OK;
    }
    if (!memcmp(&state_.viewport, given, sizeof *given)) return D3D_OK;
    // What points and positions on the screen are counted in changes too.
    dirty_ |= VIEWPORT | FIXED_NUMBERS | VERTEX_EXTRA;
    state_.viewport = *given;
    return D3D_OK;
}
HRESULT Device9::GetViewport(D3DVIEWPORT9* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = state_.viewport;
    return D3D_OK;
}
HRESULT Device9::SetScissorRect(const RECT* given) {
    if (!given) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (recording_) {
        recording_->values.scissor = *given;
        recording_->mask.scissor = true;
        return D3D_OK;
    }
    state_.scissor = *given;
    dirty_ |= SCISSOR;
    return D3D_OK;
}
HRESULT Device9::GetScissorRect(RECT* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = state_.scissor;
    return D3D_OK;
}

HRESULT Device9::SetMaterial(const D3DMATERIAL9* given) {
    if (!given) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (recording_) {
        recording_->values.material = *given;
        recording_->mask.material = true;
        return D3D_OK;
    }
    state_.material = *given;
    dirty_ |= FIXED_NUMBERS;
    return D3D_OK;
}
HRESULT Device9::GetMaterial(D3DMATERIAL9* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = state_.material;
    return D3D_OK;
}

HRESULT Device9::SetLight(DWORD index, const D3DLIGHT9* given) {
    if (!given || given->Type < D3DLIGHT_POINT || given->Type > D3DLIGHT_DIRECTIONAL) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (recording_) {
        recording_->values.lights.at(index).light = *given;
        recording_->mask.lights.push_back(index);
        return D3D_OK;
    }
    Light9& l = state_.lights.at(index);
    if (l.on) dirty_ |= FIXED_NUMBERS | (l.light.Type != given->Type ? PROGRAMS : 0);
    l.light = *given;
    return D3D_OK;
}
HRESULT Device9::GetLight(DWORD index, D3DLIGHT9* out) {
    if (!out) return D3DERR_INVALIDCALL;
    const Light9* known = state_.lights.find(index);
    if (!known) return D3DERR_INVALIDCALL;
    *out = known->light;
    return D3D_OK;
}
HRESULT Device9::LightEnable(DWORD index, WINBOOL on) {
    auto entered = enter();
    if (recording_) {
        recording_->values.lights.at(index).on = on;
        recording_->mask.lightsOn.push_back(index);
        return D3D_OK;
    }
    Light9& l = state_.lights.at(index);
    if (l.on == (on != FALSE)) return D3D_OK;
    l.on = on;
    dirty_ |= FIXED_NUMBERS | PROGRAMS;
    return D3D_OK;
}
HRESULT Device9::GetLightEnable(DWORD index, WINBOOL* out) {
    if (!out) return D3DERR_INVALIDCALL;
    const Light9* known = state_.lights.find(index);
    if (!known) return D3DERR_INVALIDCALL;
    *out = known->on ? 128 : 0;  // the number Windows gives
    return D3D_OK;
}
void Device9::setLights(const Lights9& lights) {
    state_.lights = lights;
    dirty_ |= FIXED_NUMBERS | PROGRAMS;
}

HRESULT Device9::SetClipPlane(DWORD index, const float* plane) {
    if (!plane || index >= 6) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (recording_) {
        memcpy(recording_->values.clip[index], plane, 16);
        recording_->mask.clip.set(index);
        return D3D_OK;
    }
    memcpy(state_.clip[index], plane, 16);
    dirty_ |= VERTEX_EXTRA;
    return D3D_OK;
}
HRESULT Device9::GetClipPlane(DWORD index, float* out) {
    if (!out || index >= 6) return D3DERR_INVALIDCALL;
    memcpy(out, state_.clip[index], 16);
    return D3D_OK;
}

HRESULT Device9::SetRenderState(D3DRENDERSTATETYPE state, DWORD value) {
    if (DWORD(state) >= 256) return D3D_OK;
    auto entered = enter();
    if (recording_) {
        recording_->values.render[state] = value;
        recording_->mask.render.set(state);
        return D3D_OK;
    }
    if (state_.render[state] == value) return D3D_OK;
    state_.render[state] = value;
    renderStateChanged(state);
    return D3D_OK;
}
HRESULT Device9::GetRenderState(D3DRENDERSTATETYPE state, DWORD* out) {
    if (!out || DWORD(state) >= 256) return D3DERR_INVALIDCALL;
    *out = state_.render[state];
    return D3D_OK;
}

HRESULT Device9::CreateStateBlock(D3DSTATEBLOCKTYPE type, IDirect3DStateBlock9** out) {
    if (!out || type < D3DSBT_ALL || type > D3DSBT_VERTEXSTATE) return D3DERR_INVALIDCALL;
    *out = nullptr;
    auto entered = enter();
    if (recording_) return D3DERR_INVALIDCALL;
    Ref<StateBlock9> made = new StateBlock9(this);
    made->mask = Mask9::of(type);
    made->Capture();
    *out = referenced<IDirect3DStateBlock9>(made.get());
    return D3D_OK;
}
HRESULT Device9::BeginStateBlock() {
    auto entered = enter();
    if (recording_) return D3DERR_INVALIDCALL;
    recordingHeld_ = new StateBlock9(this);
    recording_ = recordingHeld_.get();
    return D3D_OK;
}
HRESULT Device9::EndStateBlock(IDirect3DStateBlock9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (!recording_) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DStateBlock9>(recording_);
    recording_ = nullptr;
    recordingHeld_ = nullptr;
    return D3D_OK;
}

HRESULT Device9::SetClipStatus(const D3DCLIPSTATUS9* given) {
    if (!given) return D3DERR_INVALIDCALL;
    clipStatus_ = *given;
    return D3D_OK;
}
HRESULT Device9::GetClipStatus(D3DCLIPSTATUS9* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = clipStatus_;
    return D3D_OK;
}

HRESULT Device9::GetTexture(DWORD stage, IDirect3DBaseTexture9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    int i = samplerIndex(stage);
    if (i >= 0 && state_.textures[i]) *out = referenced(state_.textures[i]->self);
    return D3D_OK;
}
HRESULT Device9::SetTexture(DWORD stage, IDirect3DBaseTexture9* given) {
    int i = samplerIndex(stage);
    if (i < 0) return D3D_OK;
    auto entered = enter();
    Texels* t = texelsOf(given);
    if (t && t->storage->desc.pool == D3DPOOL_SCRATCH) return D3DERR_INVALIDCALL;
    if (recording_) {
        recording_->values.textures[i] = t;
        recording_->mask.textures.set(size_t(i));
        return D3D_OK;
    }
    setTexture(UINT(i), t);
    return D3D_OK;
}
void Device9::setTexture(UINT slot, Texels* texture) {
    auto& known = state_.textures[slot];
    if (known == texture) return;
    auto traits = [](Texels* t) { return t ? (t->storage->format.compares ? 16u : 0u) | (t->storage->isDepth() ? 32u : 0u) | uint32_t(t->kind) : 0u; };
    // Shaders without versions of their own depend on what is there and of which kind.
    uint32_t before = traits(known.get()), after = traits(texture);
    if (before != after) dirty_ |= PROGRAMS;
    // Depth that is read may be bound for the test as well.
    if ((before | after) & 32) dirty_ |= TARGETS;
    known = texture;
    texturesDirty_ |= 1u << slot;
}
void Device9::changed(const Storage9& storage) {
    for (UINT i = 0; i < SAMPLERS; i++)
        if (state_.textures[i] && state_.textures[i]->storage == &storage) texturesDirty_ |= 1u << i;
}
void Device9::changed(const Bytes9& bytes) {
    for (UINT i = 0; i < 16; i++)
        if (state_.streams[i].buffer.get() == &bytes) streamsDirty_ |= 1u << i;
    if (state_.indices.get() == &bytes) dirty_ |= INDICES;
}
void Device9::textureChanged(Texels* texture) {
    for (UINT i = 0; i < SAMPLERS; i++)
        if (state_.textures[i] == texture) texturesDirty_ |= 1u << i;
}
HRESULT Device9::GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD* out) {
    if (!out || stage >= 8 || DWORD(state) >= 33) return D3DERR_INVALIDCALL;
    *out = state_.stage[stage][state];
    return D3D_OK;
}
HRESULT Device9::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD value) {
    if (stage >= 8 || DWORD(state) >= 33) return D3D_OK;
    auto entered = enter();
    if (recording_) {
        recording_->values.stage[stage][state] = value;
        recording_->mask.stage[stage].set(state);
        return D3D_OK;
    }
    if (state_.stage[stage][state] == value) return D3D_OK;
    state_.stage[stage][state] = value;
    switch (state) {
    case D3DTSS_BUMPENVMAT00: case D3DTSS_BUMPENVMAT01: case D3DTSS_BUMPENVMAT10: case D3DTSS_BUMPENVMAT11: case D3DTSS_BUMPENVLSCALE:
    case D3DTSS_BUMPENVLOFFSET: case D3DTSS_CONSTANT: dirty_ |= PIXEL_EXTRA; break;
    default: dirty_ |= PROGRAMS; break;
    }
    return D3D_OK;
}
HRESULT Device9::GetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE state, DWORD* out) {
    int i = samplerIndex(sampler);
    if (!out || i < 0 || DWORD(state) >= 14) return D3DERR_INVALIDCALL;
    *out = state_.sampler[i][state];
    return D3D_OK;
}
HRESULT Device9::SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE state, DWORD value) {
    int i = samplerIndex(sampler);
    if (i < 0 || DWORD(state) >= 14) return D3D_OK;
    auto entered = enter();
    if (recording_) {
        recording_->values.sampler[i][state] = value;
        recording_->mask.sampler[i].set(state);
        return D3D_OK;
    }
    if (state_.sampler[i][state] == value) return D3D_OK;
    state_.sampler[i][state] = value;
    if (state == D3DSAMP_SRGBTEXTURE) texturesDirty_ |= 1u << i;
    else samplersDirty_ |= 1u << i;
    return D3D_OK;
}
HRESULT Device9::ValidateDevice(DWORD* passes) {
    if (passes) *passes = 1;
    return D3D_OK;
}
HRESULT Device9::SetPaletteEntries(UINT index, const PALETTEENTRY* entries) {
    if (!entries) return D3DERR_INVALIDCALL;
    std::copy_n(entries, 256, palettes_[index].begin());
    return D3D_OK;
}
HRESULT Device9::GetPaletteEntries(UINT index, PALETTEENTRY* out) {
    auto at = palettes_.find(index);
    if (!out || at == palettes_.end()) return D3DERR_INVALIDCALL;
    std::copy(at->second.begin(), at->second.end(), out);
    return D3D_OK;
}
HRESULT Device9::SetCurrentTexturePalette(UINT index) {
    palette_ = index;
    return D3D_OK;
}
HRESULT Device9::GetCurrentTexturePalette(UINT* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = palette_;
    return D3D_OK;
}
HRESULT Device9::SetSoftwareVertexProcessing(WINBOOL software) {
    software_ = software;
    return D3D_OK;
}
WINBOOL Device9::GetSoftwareVertexProcessing() { return software_; }
HRESULT Device9::SetNPatchMode(float segments) {
    patches_ = segments;
    return D3D_OK;
}
float Device9::GetNPatchMode() { return patches_; }

// ================ Vertices ================

HRESULT Device9::CreateVertexDeclaration(const D3DVERTEXELEMENT9* elements, IDirect3DVertexDeclaration9** out) {
    if (!elements || !out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    std::vector<D3DVERTEXELEMENT9> list;
    for (; elements->Stream != 0xFF; elements++) {
        if (list.size() >= 64 || (elements->Offset & 3) || elements->Type > D3DDECLTYPE_UNUSED) return E_FAIL;
        if (elements->Type != D3DDECLTYPE_UNUSED) list.push_back(*elements);
    }
    Ref<Declaration9> made = new Declaration9(this, std::move(list), 0);
    *out = referenced<IDirect3DVertexDeclaration9>(made.get());
    return D3D_OK;
}
HRESULT Device9::SetVertexDeclaration(IDirect3DVertexDeclaration9* given) {
    auto entered = enter();
    auto d = static_cast<Declaration9*>(given);
    if (recording_) {
        recording_->values.declaration = d;
        recording_->mask.declaration = true;
        return D3D_OK;
    }
    if (state_.declaration == d) return D3D_OK;
    // Without a shader what comes in decides on the one that is made.
    if (!state_.vertexShader || !d || !state_.declaration || d->transformed != state_.declaration->transformed) dirty_ |= PROGRAMS;
    state_.declaration = d;
    dirty_ |= LAYOUT;
    return D3D_OK;
}
HRESULT Device9::GetVertexDeclaration(IDirect3DVertexDeclaration9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DVertexDeclaration9>(state_.declaration.get());
    return D3D_OK;
}
HRESULT Device9::SetFVF(DWORD fvf) {
    if (!fvf) return D3D_OK;
    auto entered = enter();
    auto& known = fvfs_[fvf];
    if (!known) known = new Declaration9(this, elementsOf(fvf), fvf);
    return SetVertexDeclaration(known.get());
}
HRESULT Device9::GetFVF(DWORD* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = state_.declaration ? state_.declaration->fvf : 0;
    return D3D_OK;
}

HRESULT Device9::SetStreamSource(UINT index, IDirect3DVertexBuffer9* given, UINT offset, UINT stride) {
    if (index >= 16) return D3DERR_INVALIDCALL;
    auto entered = enter();
    auto buffer = static_cast<Vertices9*>(given);
    if (recording_) {
        auto& s = recording_->values.streams[index];
        s.buffer = buffer;
        s.offset = offset;
        s.stride = stride;
        recording_->mask.streams.set(index);
        return D3D_OK;
    }
    setStream(index, buffer, offset, stride);
    return D3D_OK;
}
void Device9::setStream(UINT index, Vertices9* buffer, UINT offset, UINT stride) {
    auto& s = state_.streams[index];
    if (s.buffer == buffer && s.offset == offset && s.stride == stride) return;
    s.buffer = buffer;
    // Without a buffer the rest stays as it was.
    if (buffer) {
        s.offset = offset;
        s.stride = stride;
    }
    streamsDirty_ |= 1u << index;
}
HRESULT Device9::GetStreamSource(UINT index, IDirect3DVertexBuffer9** buffer, UINT* offset, UINT* stride) {
    if (index >= 16 || !buffer) return D3DERR_INVALIDCALL;
    auto& s = state_.streams[index];
    *buffer = referenced<IDirect3DVertexBuffer9>(s.buffer.get());
    if (offset) *offset = s.offset;
    if (stride) *stride = s.stride;
    return D3D_OK;
}
HRESULT Device9::SetStreamSourceFreq(UINT index, UINT frequency) {
    if (index >= 16 || !frequency || (!index && (frequency & D3DSTREAMSOURCE_INSTANCEDATA))) return D3DERR_INVALIDCALL;
    auto entered = enter();
    if (recording_) {
        recording_->values.streams[index].frequency = frequency;
        recording_->mask.frequencies.set(index);
        return D3D_OK;
    }
    auto& known = state_.streams[index].frequency;
    if (known == frequency) return D3D_OK;
    if (index || (known ^ frequency) & D3DSTREAMSOURCE_INDEXEDDATA) dirty_ |= LAYOUT;
    known = frequency;
    return D3D_OK;
}
HRESULT Device9::GetStreamSourceFreq(UINT index, UINT* out) {
    if (index >= 16 || !out) return D3DERR_INVALIDCALL;
    *out = state_.streams[index].frequency;
    return D3D_OK;
}
HRESULT Device9::SetIndices(IDirect3DIndexBuffer9* given) {
    auto entered = enter();
    auto buffer = static_cast<Indices9*>(given);
    if (recording_) {
        recording_->values.indices = buffer;
        recording_->mask.indices = true;
        return D3D_OK;
    }
    if (state_.indices == buffer) return D3D_OK;
    state_.indices = buffer;
    dirty_ |= INDICES;
    return D3D_OK;
}
HRESULT Device9::GetIndices(IDirect3DIndexBuffer9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DIndexBuffer9>(state_.indices.get());
    return D3D_OK;
}

// ================ Shaders and their numbers ================

template <class Interface>
HRESULT Device9::makeShader(const DWORD* code, bool pixel, Interface** out) {
    if (!code || !out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    Shader9 info;
    if (!info.parse(code) || info.pixel != pixel) return D3DERR_INVALIDCALL;
    auto entered = enter();
    auto& known = known_[hashBytes(info.tokens.data(), info.tokens.size() * 4)];
    if (!known) {
        known = new Program9(*engine_.get(), Diary::Variant, std::move(info));
        // As it was drawn with the last times, or the way it is most likely to be.
        if (!known->begin()) {
            PixelVariant forPixels;
            forPixels.outputs = uint16_t(known->info.outputs);
            VertexVariant forVertices;
            forVertices.places = known->info.writes;
            if (pixel) known->expect(forPixels);
            else known->expect(forVertices);
        }
    }
    auto made = new Coded9<Interface>(this, known);
    *out = referenced<Interface>(made);
    return D3D_OK;
}
HRESULT Device9::CreateVertexShader(const DWORD* code, IDirect3DVertexShader9** out) { return makeShader(code, false, out); }
HRESULT Device9::CreatePixelShader(const DWORD* code, IDirect3DPixelShader9** out) { return makeShader(code, true, out); }

HRESULT Device9::SetVertexShader(IDirect3DVertexShader9* given) {
    auto entered = enter();
    auto shader = static_cast<VertexShader9*>(given);
    if (recording_) {
        recording_->values.vertexShader = shader;
        recording_->mask.vertexShader = true;
        return D3D_OK;
    }
    if (state_.vertexShader == shader) return D3D_OK;
    state_.vertexShader = shader;
    dirty_ |= PROGRAMS;
    return D3D_OK;
}
HRESULT Device9::GetVertexShader(IDirect3DVertexShader9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DVertexShader9>(state_.vertexShader.get());
    return D3D_OK;
}
HRESULT Device9::SetPixelShader(IDirect3DPixelShader9* given) {
    auto entered = enter();
    auto shader = static_cast<PixelShader9*>(given);
    if (recording_) {
        recording_->values.pixelShader = shader;
        recording_->mask.pixelShader = true;
        return D3D_OK;
    }
    if (state_.pixelShader == shader) return D3D_OK;
    state_.pixelShader = shader;
    dirty_ |= PROGRAMS;
    return D3D_OK;
}
HRESULT Device9::GetPixelShader(IDirect3DPixelShader9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DPixelShader9>(state_.pixelShader.get());
    return D3D_OK;
}

HRESULT Device9::setNumbers(Numbers9& numbers, bool pixel, UINT start, const float* data, UINT count) {
    UINT most = pixel ? 224 : 256;
    // Vertices processed by software have more; what only they have is passed over.
    if (!data || start > (pixel ? most : 8192) || count > (pixel ? most : 8192) - start) return D3DERR_INVALIDCALL;
    if (start >= most) return D3D_OK;
    count = std::min(count, most - start);
    auto entered = enter();
    if (recording_) {
        auto& to = pixel ? recording_->values.pixel : recording_->values.vertex;
        memcpy(to.floats[start], data, count * size_t(16));
        for (UINT i = start; i < start + count; i++) (pixel ? recording_->mask.pixelFloats : recording_->mask.vertexFloats).set(i);
        return D3D_OK;
    }
    // Many games give all of them for each thing they draw, whether they are others or not.
    if (!memcmp(numbers.floats[start], data, count * size_t(16))) return D3D_OK;
    memcpy(numbers.floats[start], data, count * size_t(16));
    // Those the shader does not look at are there for the next one.
    if (start < floatsUp_[pixel]) dirty_ |= pixel ? PIXEL_FLOATS : VERTEX_FLOATS;
    return D3D_OK;
}

namespace {

HRESULT getFloats(const Numbers9& from, UINT most, UINT start, float* out, UINT count) {
    if (!out || start >= most) return D3DERR_INVALIDCALL;
    memcpy(out, from.floats[start], std::min(count, most - start) * size_t(16));
    return D3D_OK;
}

}  // namespace

HRESULT Device9::SetVertexShaderConstantF(UINT start, const float* data, UINT count) { return setNumbers(state_.vertex, false, start, data, count); }
HRESULT Device9::SetPixelShaderConstantF(UINT start, const float* data, UINT count) { return setNumbers(state_.pixel, true, start, data, count); }
HRESULT Device9::GetVertexShaderConstantF(UINT start, float* out, UINT count) { return getFloats(state_.vertex, 256, start, out, count); }
HRESULT Device9::GetPixelShaderConstantF(UINT start, float* out, UINT count) { return getFloats(state_.pixel, 224, start, out, count); }

#define GD_STAGE9(Name, field, EXTRA)                                                                              \
    HRESULT Device9::Set##Name##ShaderConstantI(UINT start, const int* data, UINT count) {                         \
        if (!data || start >= 16) return D3DERR_INVALIDCALL;                                                       \
        count = std::min(count, 16 - start);                                                                       \
        auto entered = enter();                                                                                    \
        auto& to = recording_ ? recording_->values.field : state_.field;                                           \
        memcpy(to.ints[start], data, count * size_t(16));                                                          \
        if (recording_)                                                                                            \
            for (UINT i = start; i < start + count; i++) recording_->mask.field##Ints.set(i);                      \
        else dirty_ |= EXTRA;                                                                                      \
        return D3D_OK;                                                                                             \
    }                                                                                                              \
    HRESULT Device9::Get##Name##ShaderConstantI(UINT start, int* out, UINT count) {                                \
        if (!out || start >= 16) return D3DERR_INVALIDCALL;                                                        \
        memcpy(out, state_.field.ints[start], std::min(count, 16 - start) * size_t(16));                           \
        return D3D_OK;                                                                                             \
    }                                                                                                              \
    HRESULT Device9::Set##Name##ShaderConstantB(UINT start, const WINBOOL* data, UINT count) {                     \
        if (!data || start >= 16) return D3DERR_INVALIDCALL;                                                       \
        count = std::min(count, 16 - start);                                                                       \
        auto entered = enter();                                                                                    \
        auto& bools = (recording_ ? recording_->values.field : state_.field).bools;                                \
        for (UINT i = 0; i < count; i++) {                                                                         \
            uint32_t bit = 1u << (start + i);                                                                      \
            bools = data[i] ? bools | bit : bools & ~bit;                                                          \
            if (recording_) recording_->mask.field##Bools.set(start + i);                                          \
        }                                                                                                          \
        if (!recording_) dirty_ |= EXTRA;                                                                          \
        return D3D_OK;                                                                                             \
    }                                                                                                              \
    HRESULT Device9::Get##Name##ShaderConstantB(UINT start, WINBOOL* out, UINT count) {                            \
        if (!out || start >= 16) return D3DERR_INVALIDCALL;                                                        \
        for (UINT i = 0; i < std::min(count, 16 - start); i++) out[i] = state_.field.bools >> (start + i) & 1;     \
        return D3D_OK;                                                                                             \
    }
GD_STAGE9(Vertex, vertex, VERTEX_EXTRA)
GD_STAGE9(Pixel, pixel, PIXEL_EXTRA)
#undef GD_STAGE9

// ================ Questions ================

HRESULT Device9::CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9** out) {
    if (out) *out = nullptr;
    D3D11_QUERY_DESC d = {};
    bool chip = true;
    switch (type) {
    case D3DQUERYTYPE_EVENT: d.Query = D3D11_QUERY_EVENT; break;
    case D3DQUERYTYPE_OCCLUSION: d.Query = D3D11_QUERY_OCCLUSION; break;
    case D3DQUERYTYPE_TIMESTAMP: d.Query = D3D11_QUERY_TIMESTAMP; break;
    case D3DQUERYTYPE_TIMESTAMPDISJOINT: case D3DQUERYTYPE_TIMESTAMPFREQ: case D3DQUERYTYPE_VCACHE: chip = false; break;
    default: return D3DERR_NOTAVAILABLE;
    }
    if (!out) return D3D_OK;
    auto entered = enter();
    Com<ID3D11Query> query;
    if (chip && FAILED(engine_->CreateQuery(&d, query.put()))) return D3DERR_NOTAVAILABLE;
    *out = referenced<IDirect3DQuery9>(new Query9(this, type, query));
    return D3D_OK;
}

DWORD Query9::GetDataSize() {
    switch (type_) {
    case D3DQUERYTYPE_TIMESTAMP: case D3DQUERYTYPE_TIMESTAMPFREQ: return sizeof(UINT64);
    case D3DQUERYTYPE_VCACHE: return sizeof(D3DDEVINFO_VCACHE);
    default: return sizeof(DWORD);
    }
}
HRESULT Query9::Issue(DWORD flags) {
    auto entered = device()->enter();
    auto& context = device()->context();
    if (flags & D3DISSUE_BEGIN) {
        if (type_ != D3DQUERYTYPE_OCCLUSION && type_ != D3DQUERYTYPE_TIMESTAMPDISJOINT) return D3DERR_INVALIDCALL;
        if (query_) context.Begin(query_.get());
        stage_ = Begun;
    } else {
        if (query_) {
            if (type_ == D3DQUERYTYPE_OCCLUSION && stage_ != Begun) context.Begin(query_.get());
            context.End(query_.get());
        }
        stage_ = Ended;
    }
    return D3D_OK;
}
HRESULT Query9::GetData(void* data, DWORD size, DWORD flags) {
    if (stage_ == Begun) return D3DERR_INVALIDCALL;
    union {
        DWORD number;
        UINT64 big;
        D3DDEVINFO_VCACHE cache;
    } out = {};
    if (type_ == D3DQUERYTYPE_VCACHE) {
        out.cache = {DWORD('C') | DWORD('A') << 8 | DWORD('C') << 16 | DWORD('H') << 24, 1, 16, 7};
    } else if (type_ == D3DQUERYTYPE_TIMESTAMPFREQ) {
        out.big = UINT64(1e9 / double(device()->engine().gpu().caps.properties.limits.timestampPeriod));
    } else if (type_ == D3DQUERYTYPE_EVENT && stage_ == New) {
        out.number = TRUE;
    } else if (query_ && stage_ == Ended) {
        UINT64 found = 0;
        HRESULT hr = device()->context().GetData(query_.get(), &found, type_ == D3DQUERYTYPE_EVENT ? sizeof(BOOL) : sizeof found, 0);
        if (hr == S_FALSE) return S_FALSE;
        if (FAILED(hr)) return D3DERR_DEVICELOST;
        out.big = found;
    }
    if (data && size) memcpy(data, &out, std::min(size, GetDataSize()));
    return D3D_OK;
}

}  // namespace gd
