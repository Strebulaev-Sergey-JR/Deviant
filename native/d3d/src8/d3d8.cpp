#include "device8.h"

#include "../src/log.h"
#include "../src/ready.h"

#ifdef __i386__
#include "../split/game/front.h"
#endif

#include <algorithm>

// Within here plain names are those of Direct3D 8, and those with two colons before them are of 9.
namespace d8 {
namespace {

IDirect3DBaseTexture8* textureOf(IDirect3DBaseTexture9* t) {
    if (!t) return nullptr;
    switch (t->GetType()) {
    case ::D3DRTYPE_CUBETEXTURE: return faceOf<Cube8>(static_cast<gd::Cube9*>(t));
    case ::D3DRTYPE_VOLUMETEXTURE: return faceOf<Deep8>(static_cast<gd::Deep9*>(t));
    default: return faceOf<Flat8>(static_cast<gd::Flat9*>(t));
    }
}
IDirect3DBaseTexture9* nineOfTexture(IDirect3DBaseTexture8* t) {
    if (!t) return nullptr;
    switch (t->GetType()) {
    case D3DRTYPE_CUBETEXTURE: return static_cast<Cube8*>(t)->nine;
    case D3DRTYPE_VOLUMETEXTURE: return static_cast<Deep8*>(t)->nine;
    default: return static_cast<Flat8*>(t)->nine;
    }
}
gd::Surface9* nineOfSurface(IDirect3DSurface8* s) { return nineOf(static_cast<Surface8*>(s)); }

void describe(const gd::Storage9& of, UINT sub, D3DSURFACE_DESC* out) {
    auto& d = of.desc;
    *out = {D3DFORMAT(d.format), D3DRTYPE_SURFACE, d.usage, D3DPOOL(d.pool), UINT(of.size(sub)), D3DMULTISAMPLE_TYPE(d.multisample), of.width(sub), of.height(sub)};
}
void describe(const gd::Storage9& of, UINT sub, D3DVOLUME_DESC* out) {
    auto& d = of.desc;
    *out = {D3DFORMAT(d.format), D3DRTYPE_VOLUME, d.usage, D3DPOOL(d.pool), UINT(of.size(sub)), of.width(sub), of.height(sub), of.depth(sub)};
}

::D3DPRESENT_PARAMETERS parametersOf(const D3DPRESENT_PARAMETERS& p) {
    ::D3DPRESENT_PARAMETERS n = {};
    n.BackBufferWidth = p.BackBufferWidth;
    n.BackBufferHeight = p.BackBufferHeight;
    n.BackBufferFormat = ::D3DFORMAT(p.BackBufferFormat);
    n.BackBufferCount = p.BackBufferCount;
    n.MultiSampleType = ::D3DMULTISAMPLE_TYPE(p.MultiSampleType);
    n.SwapEffect = p.SwapEffect == D3DSWAPEFFECT_COPY_VSYNC ? ::D3DSWAPEFFECT_COPY : ::D3DSWAPEFFECT(p.SwapEffect);
    n.hDeviceWindow = p.hDeviceWindow;
    n.Windowed = p.Windowed;
    n.EnableAutoDepthStencil = p.EnableAutoDepthStencil;
    n.AutoDepthStencilFormat = ::D3DFORMAT(p.AutoDepthStencilFormat);
    n.Flags = p.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    n.FullScreen_RefreshRateInHz = p.FullScreen_RefreshRateInHz;
    n.PresentationInterval = p.FullScreen_PresentationInterval;
    return n;
}
void answerWith(const ::D3DPRESENT_PARAMETERS& n, D3DPRESENT_PARAMETERS* p) {
    p->BackBufferWidth = n.BackBufferWidth;
    p->BackBufferHeight = n.BackBufferHeight;
    p->BackBufferFormat = D3DFORMAT(n.BackBufferFormat);
    p->BackBufferCount = n.BackBufferCount;
}

// The beginning is the same as in 9.
void fillCaps8(D3DCAPS8* out) {
    static_assert(offsetof(D3DCAPS8, PixelShaderVersion) == offsetof(D3DCAPS9, PixelShaderVersion) && sizeof(D3DCAPS8) == offsetof(D3DCAPS9, DevCaps2));
    D3DCAPS9 all;
    gd::fillCaps(&all);
    memcpy(out, &all, sizeof *out);
    out->Caps2 = D3DCAPS2_CANRENDERWINDOWED | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA;
    out->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD;
    out->PrimitiveMiscCaps &= 0xFFF;
    out->RasterCaps = (out->RasterCaps & 0x00FFFFFF) | D3DPRASTERCAPS_ZBIAS;
    out->SrcBlendCaps &= 0x1FFF;
    out->DestBlendCaps &= 0x1FFF;
    out->LineCaps &= 0x1F;
    out->StencilCaps &= 0xFF;
    out->VertexProcessingCaps &= 0x7F;
    out->VertexShaderVersion = D3DVS_VERSION(1, 1);
    out->MaxVertexShaderConst = 256;
    out->PixelShaderVersion = D3DPS_VERSION(1, 4);
}

// What each register of vertices means.
struct Meaning {
    BYTE usage, index;
};
Meaning meaningOf(UINT reg) {
    switch (reg) {
    case D3DVSDE_POSITION: return {D3DDECLUSAGE_POSITION, 0};
    case D3DVSDE_BLENDWEIGHT: return {D3DDECLUSAGE_BLENDWEIGHT, 0};
    case D3DVSDE_BLENDINDICES: return {D3DDECLUSAGE_BLENDINDICES, 0};
    case D3DVSDE_NORMAL: return {D3DDECLUSAGE_NORMAL, 0};
    case D3DVSDE_PSIZE: return {D3DDECLUSAGE_PSIZE, 0};
    case D3DVSDE_DIFFUSE: return {D3DDECLUSAGE_COLOR, 0};
    case D3DVSDE_SPECULAR: return {D3DDECLUSAGE_COLOR, 1};
    case D3DVSDE_POSITION2: return {D3DDECLUSAGE_POSITION, 1};
    case D3DVSDE_NORMAL2: return {D3DDECLUSAGE_NORMAL, 1};
    default: return {D3DDECLUSAGE_TEXCOORD, BYTE(reg - D3DVSDE_TEXCOORD0)};
    }
}

// Reads a layout token by token; false when it makes no sense.
bool readLayout(const DWORD* tokens, std::vector<D3DVERTEXELEMENT9>& elements, std::vector<Vertex8::Numbers>& numbers, size_t& length) {
    static const BYTE sizes[] = {4, 8, 12, 16, 4, 4, 4, 8};
    WORD stream = 0, offset = 0;
    size_t i = 0;
    for (; i < 4096; i++) {
        DWORD t = tokens[i];
        if (t == 0xFFFFFFFF) {
            length = i + 1;
            return true;
        }
        switch (t >> D3DVSD_TOKENTYPESHIFT) {
        case D3DVSD_TOKEN_STREAM:
            if (t & D3DVSD_STREAMTESSMASK) return false;
            stream = WORD(t & D3DVSD_STREAMNUMBERMASK);
            offset = 0;
            break;
        case D3DVSD_TOKEN_STREAMDATA: {
            if (t & D3DVSD_DATALOADTYPEMASK) {
                offset = WORD(offset + 4 * ((t & D3DVSD_SKIPCOUNTMASK) >> D3DVSD_SKIPCOUNTSHIFT));
                break;
            }
            UINT type = (t & D3DVSD_DATATYPEMASK) >> D3DVSD_DATATYPESHIFT, reg = t & D3DVSD_VERTEXREGMASK;
            if (type >= sizeof sizes || reg > D3DVSDE_NORMAL2) return false;
            Meaning m = meaningOf(reg);
            elements.push_back({stream, offset, BYTE(type), D3DDECLMETHOD_DEFAULT, m.usage, m.index});
            offset = WORD(offset + sizes[type]);
            break;
        }
        case D3DVSD_TOKEN_CONSTMEM: {
            UINT count = (t & D3DVSD_CONSTCOUNTMASK) >> D3DVSD_CONSTCOUNTSHIFT;
            Vertex8::Numbers n = {UINT(t & D3DVSD_CONSTADDRESSMASK), std::vector<float>(count * 4)};
            memcpy(n.values.data(), tokens + i + 1, count * 16);
            numbers.push_back(std::move(n));
            i += count * 4;
            break;
        }
        case D3DVSD_TOKEN_EXT: i += (t & D3DVSD_EXTCOUNTMASK) >> D3DVSD_EXTCOUNTSHIFT; break;
        case D3DVSD_TOKEN_NOP: break;
        default: return false;
        }
    }
    return false;
}

constexpr DWORD END = 0xFFFF, COMMENT = 0xFFFE, DEF = 81, DCL = 31, INPUT = 1;
// The length of a shader, and which registers of vertices it reads.
size_t measure(const DWORD* code, DWORD& inputs) {
    size_t i = 1;
    inputs = 0;
    while (i < 65536) {
        DWORD op = code[i] & 0xFFFF;
        if (op == END) return i + 1;
        if (op == COMMENT) {
            i += 1 + (code[i] >> 16 & 0x7FFF);
            continue;
        }
        i++;
        if (op == DEF) {
            i += 5;
            continue;
        }
        for (; code[i] >> 31; i++)
            if ((code[i] >> 28 & 7) == INPUT && !(code[i] >> 11 & 3)) inputs |= 1u << (code[i] & 31);
    }
    return 0;
}

}  // namespace

// ================ Surfaces and textures ================

HRESULT Surface8::GetContainer(REFIID iid, void** out) { return container_ ? container_->QueryInterface(iid, out) : deviceOf(nine->device())->QueryInterface(iid, out); }
HRESULT Surface8::GetDesc(D3DSURFACE_DESC* out) {
    if (!out) return D3DERR_INVALIDCALL;
    describe(*nine->storage, nine->sub, out);
    return D3D_OK;
}
HRESULT Volume8::GetDesc(D3DVOLUME_DESC* out) {
    if (!out) return D3DERR_INVALIDCALL;
    describe(*nine->storage, nine->sub, out);
    return D3D_OK;
}

HRESULT Flat8::GetLevelDesc(UINT level, D3DSURFACE_DESC* out) {
    if (!out || level >= nine->GetLevelCount()) return D3DERR_INVALIDCALL;
    describe(*nine->storage, level, out);
    return D3D_OK;
}
HRESULT Flat8::GetSurfaceLevel(UINT level, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->GetSurfaceLevel(level, &s);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s), static_cast<IUnknown*>(static_cast<IDirect3DTexture8*>(this)));
    return hr;
}
HRESULT Cube8::GetLevelDesc(UINT level, D3DSURFACE_DESC* out) {
    if (!out || level >= nine->GetLevelCount()) return D3DERR_INVALIDCALL;
    describe(*nine->storage, level, out);
    return D3D_OK;
}
HRESULT Cube8::GetCubeMapSurface(D3DCUBEMAP_FACES side, UINT level, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->GetCubeMapSurface(::D3DCUBEMAP_FACES(side), level, &s);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s), static_cast<IUnknown*>(static_cast<IDirect3DCubeTexture8*>(this)));
    return hr;
}
HRESULT Deep8::GetLevelDesc(UINT level, D3DVOLUME_DESC* out) {
    if (!out || level >= nine->GetLevelCount()) return D3DERR_INVALIDCALL;
    describe(*nine->storage, level, out);
    return D3D_OK;
}
HRESULT Deep8::GetVolumeLevel(UINT level, IDirect3DVolume8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DVolume9* v = nullptr;
    HRESULT hr = nine->GetVolumeLevel(level, &v);
    *out = faceOf<Volume8>(static_cast<gd::Volume9*>(v), static_cast<IUnknown*>(static_cast<IDirect3DVolumeTexture8*>(this)));
    return hr;
}

HRESULT SwapChain8::GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->GetBackBuffer(index, ::D3DBACKBUFFER_TYPE(type), &s);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}

// ================ The device ================

HRESULT Device8::TestCooperativeLevel() { return nine->TestCooperativeLevel(); }
UINT Device8::GetAvailableTextureMem() { return nine->GetAvailableTextureMem(); }
HRESULT Device8::ResourceManagerDiscardBytes(DWORD) { return nine->EvictManagedResources(); }
HRESULT Device8::GetDirect3D(IDirect3D8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3D9* parent = nullptr;
    HRESULT hr = nine->GetDirect3D(&parent);
    *out = faceOf<Direct3D8>(static_cast<gd::Direct3D9*>(parent));
    return hr;
}
HRESULT Device8::GetDeviceCaps(D3DCAPS8* out) {
    if (!out) return D3DERR_INVALIDCALL;
    fillCaps8(out);
    return D3D_OK;
}
HRESULT Device8::GetDisplayMode(D3DDISPLAYMODE* out) { return nine->GetDisplayMode(0, reinterpret_cast<::D3DDISPLAYMODE*>(out)); }
HRESULT Device8::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* out) { return nine->GetCreationParameters(reinterpret_cast<::D3DDEVICE_CREATION_PARAMETERS*>(out)); }
HRESULT Device8::SetCursorProperties(UINT x, UINT y, IDirect3DSurface8* picture) { return nine->SetCursorProperties(x, y, nineOfSurface(picture)); }
void Device8::SetCursorPosition(UINT x, UINT y, DWORD flags) { nine->SetCursorPosition(int(x), int(y), flags); }
WINBOOL Device8::ShowCursor(WINBOOL show) { return nine->ShowCursor(show); }

HRESULT Device8::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* given, IDirect3DSwapChain8** out) {
    if (!given || !out) return D3DERR_INVALIDCALL;
    auto p = parametersOf(*given);
    IDirect3DSwapChain9* chain = nullptr;
    HRESULT hr = nine->CreateAdditionalSwapChain(&p, &chain);
    *out = faceOf<SwapChain8>(static_cast<gd::SwapChain9*>(chain));
    if (SUCCEEDED(hr)) answerWith(p, given);
    return hr;
}
void Device8::forget() {
    recording_.reset();
    vertex_ = pixel_ = 0;
    base_ = 0;
}
HRESULT Device8::Reset(D3DPRESENT_PARAMETERS* given) {
    if (!given) return D3DERR_INVALIDCALL;
    auto p = parametersOf(*given);
    HRESULT hr = nine->Reset(&p);
    forget();
    if (SUCCEEDED(hr)) answerWith(p, given);
    return hr;
}
HRESULT Device8::Present(const RECT* from, const RECT* to, HWND window, const RGNDATA* region) { return nine->Present(from, to, window, region); }
HRESULT Device8::GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->GetBackBuffer(0, index, ::D3DBACKBUFFER_TYPE(type), &s);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}
HRESULT Device8::GetRasterStatus(D3DRASTER_STATUS* out) { return nine->GetRasterStatus(0, reinterpret_cast<::D3DRASTER_STATUS*>(out)); }
void Device8::SetGammaRamp(DWORD flags, const D3DGAMMARAMP* ramp) { nine->SetGammaRamp(0, flags, reinterpret_cast<const ::D3DGAMMARAMP*>(ramp)); }
void Device8::GetGammaRamp(D3DGAMMARAMP* out) { nine->GetGammaRamp(0, reinterpret_cast<::D3DGAMMARAMP*>(out)); }

HRESULT Device8::CreateTexture(UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DTexture8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DTexture9* t = nullptr;
    HRESULT hr = nine->CreateTexture(width, height, levels, usage, ::D3DFORMAT(format), ::D3DPOOL(pool), &t, nullptr);
    *out = faceOf<Flat8>(static_cast<gd::Flat9*>(t));
    return hr;
}
HRESULT Device8::CreateVolumeTexture(UINT width, UINT height, UINT depth, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DVolumeTexture8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DVolumeTexture9* t = nullptr;
    HRESULT hr = nine->CreateVolumeTexture(width, height, depth, levels, usage, ::D3DFORMAT(format), ::D3DPOOL(pool), &t, nullptr);
    *out = faceOf<Deep8>(static_cast<gd::Deep9*>(t));
    return hr;
}
HRESULT Device8::CreateCubeTexture(UINT side, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DCubeTexture8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DCubeTexture9* t = nullptr;
    HRESULT hr = nine->CreateCubeTexture(side, levels, usage, ::D3DFORMAT(format), ::D3DPOOL(pool), &t, nullptr);
    *out = faceOf<Cube8>(static_cast<gd::Cube9*>(t));
    return hr;
}
HRESULT Device8::CreateVertexBuffer(UINT size, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DVertexBuffer9* b = nullptr;
    HRESULT hr = nine->CreateVertexBuffer(size, usage, fvf, ::D3DPOOL(pool), &b, nullptr);
    *out = faceOf<Vertices8>(static_cast<gd::Vertices9*>(b));
    return hr;
}
HRESULT Device8::CreateIndexBuffer(UINT size, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DIndexBuffer9* b = nullptr;
    HRESULT hr = nine->CreateIndexBuffer(size, usage, ::D3DFORMAT(format), ::D3DPOOL(pool), &b, nullptr);
    *out = faceOf<Indices8>(static_cast<gd::Indices9*>(b));
    return hr;
}
HRESULT Device8::CreateRenderTarget(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, WINBOOL lockable, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->CreateRenderTarget(width, height, ::D3DFORMAT(format), ::D3DMULTISAMPLE_TYPE(samples), 0, lockable, &s, nullptr);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}
HRESULT Device8::CreateDepthStencilSurface(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->CreateDepthStencilSurface(width, height, ::D3DFORMAT(format), ::D3DMULTISAMPLE_TYPE(samples), 0, FALSE, &s, nullptr);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}
HRESULT Device8::CreateImageSurface(UINT width, UINT height, D3DFORMAT format, IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->CreateOffscreenPlainSurface(width, height, ::D3DFORMAT(format), ::D3DPOOL_SYSTEMMEM, &s, nullptr);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}

HRESULT Device8::CopyRects(IDirect3DSurface8* source, const RECT* rects, UINT count, IDirect3DSurface8* target, const POINT* points) {
    if (!source || !target || source == target) return D3DERR_INVALIDCALL;
    gd::Surface9 &from = *nineOfSurface(source), &to = *nineOfSurface(target);
    if (from.storage->desc.format != to.storage->desc.format || from.storage->isDepth()) return D3DERR_INVALIDCALL;
    auto entered = nine->enter();
    RECT all = {0, 0, LONG(from.width()), LONG(from.height())};
    if (!rects || !count) rects = &all, count = 1;
    bool onChip = from.storage->desc.pool == ::D3DPOOL_DEFAULT && to.storage->desc.pool == ::D3DPOOL_DEFAULT;
    for (UINT i = 0; i < count; i++) {
        const RECT& r = rects[i];
        POINT at = points ? points[i] : POINT{r.left, r.top};
        if (rects == &all && !points) at = {0, 0};
        ::D3DBOX box;
        if (!from.boxOf(&r, box) || at.x < 0 || at.y < 0) return D3DERR_INVALIDCALL;
        HRESULT hr;
        if (onChip) {
            RECT there = {at.x, at.y, at.x + r.right - r.left, at.y + r.bottom - r.top};
            hr = nine->copy(from, &r, to, &there, false);
        } else if (from.storage->desc.pool == ::D3DPOOL_DEFAULT && EqualRect(&r, &all) && to.width() == from.width() && to.height() == from.height() && to.storage->inMemory() &&
                   SUCCEEDED(from.storage->read(from.sub, *to.storage, to.sub))) {
            hr = D3D_OK;  // the chip does it while the game goes on
        } else {
            hr = to.storage->copyFrom(*from.storage, from.sub, box, to.sub, UINT(at.x), UINT(at.y), 0);
        }
        if (FAILED(hr)) return hr;
    }
    return D3D_OK;
}
HRESULT Device8::UpdateTexture(IDirect3DBaseTexture8* from, IDirect3DBaseTexture8* to) {
    if (!from || !to) return D3DERR_INVALIDCALL;
    return nine->UpdateTexture(nineOfTexture(from), nineOfTexture(to));
}
HRESULT Device8::GetFrontBuffer(IDirect3DSurface8* to) { return nine->GetFrontBufferData(0, nineOfSurface(to)); }

HRESULT Device8::SetRenderTarget(IDirect3DSurface8* target, IDirect3DSurface8* depth) {
    if (target) {
        HRESULT hr = nine->SetRenderTarget(0, nineOfSurface(target));
        if (FAILED(hr)) return hr;
    }
    return nine->SetDepthStencilSurface(nineOfSurface(depth));
}
HRESULT Device8::GetRenderTarget(IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->GetRenderTarget(0, &s);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}
HRESULT Device8::GetDepthStencilSurface(IDirect3DSurface8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = nine->GetDepthStencilSurface(&s);
    *out = faceOf<Surface8>(static_cast<gd::Surface9*>(s));
    return hr;
}

HRESULT Device8::BeginScene() { return nine->BeginScene(); }
HRESULT Device8::EndScene() { return nine->EndScene(); }
HRESULT Device8::Clear(DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    return nine->Clear(count, reinterpret_cast<const ::D3DRECT*>(rects), flags, color, z, stencil);
}
HRESULT Device8::SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m) { return nine->SetTransform(::D3DTRANSFORMSTATETYPE(state), reinterpret_cast<const ::D3DMATRIX*>(m)); }
HRESULT Device8::GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX* m) { return nine->GetTransform(::D3DTRANSFORMSTATETYPE(state), reinterpret_cast<::D3DMATRIX*>(m)); }
HRESULT Device8::MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m) { return nine->MultiplyTransform(::D3DTRANSFORMSTATETYPE(state), reinterpret_cast<const ::D3DMATRIX*>(m)); }
HRESULT Device8::SetViewport(const D3DVIEWPORT8* v) { return nine->SetViewport(reinterpret_cast<const D3DVIEWPORT9*>(v)); }
HRESULT Device8::GetViewport(D3DVIEWPORT8* v) { return nine->GetViewport(reinterpret_cast<D3DVIEWPORT9*>(v)); }
HRESULT Device8::SetMaterial(const D3DMATERIAL8* m) { return nine->SetMaterial(reinterpret_cast<const D3DMATERIAL9*>(m)); }
HRESULT Device8::GetMaterial(D3DMATERIAL8* m) { return nine->GetMaterial(reinterpret_cast<D3DMATERIAL9*>(m)); }
HRESULT Device8::SetLight(DWORD index, const D3DLIGHT8* l) { return nine->SetLight(index, reinterpret_cast<const D3DLIGHT9*>(l)); }
HRESULT Device8::GetLight(DWORD index, D3DLIGHT8* l) { return nine->GetLight(index, reinterpret_cast<D3DLIGHT9*>(l)); }
static_assert(sizeof(D3DVIEWPORT8) == sizeof(D3DVIEWPORT9) && sizeof(D3DMATERIAL8) == sizeof(D3DMATERIAL9) && sizeof(D3DLIGHT8) == sizeof(D3DLIGHT9));
HRESULT Device8::LightEnable(DWORD index, WINBOOL on) { return nine->LightEnable(index, on); }
HRESULT Device8::GetLightEnable(DWORD index, WINBOOL* on) { return nine->GetLightEnable(index, on); }
HRESULT Device8::SetClipPlane(DWORD index, const float* plane) { return nine->SetClipPlane(index, plane); }
HRESULT Device8::GetClipPlane(DWORD index, float* plane) { return nine->GetClipPlane(index, plane); }

HRESULT Device8::SetRenderState(D3DRENDERSTATETYPE state, DWORD value) {
    // Those 9 does not know are kept as they are, for whoever asks.
    if (state == D3DRS_ZBIAS) {
        // Each of the 16 steps is one of a depth of 16 bits.
        float bias = float(std::min<DWORD>(value, 16)) * (-1.f / 65536);
        nine->SetRenderState(::D3DRS_DEPTHBIAS, std::bit_cast<DWORD>(bias));
    } else if (state == D3DRS_SOFTWAREVERTEXPROCESSING) {
        nine->SetSoftwareVertexProcessing(value != 0);
    }
    return nine->SetRenderState(::D3DRENDERSTATETYPE(state), value);
}
HRESULT Device8::GetRenderState(D3DRENDERSTATETYPE state, DWORD* out) { return nine->GetRenderState(::D3DRENDERSTATETYPE(state), out); }

// ---- State blocks ----

HRESULT Device8::BeginStateBlock() {
    HRESULT hr = nine->BeginStateBlock();
    if (SUCCEEDED(hr)) recording_ = std::make_unique<Block8>();
    return hr;
}
HRESULT Device8::EndStateBlock(DWORD* out) {
    if (!out || !recording_) return D3DERR_INVALIDCALL;
    HRESULT hr = nine->EndStateBlock(recording_->nine.put());
    auto made = std::move(recording_);
    if (SUCCEEDED(hr)) *out = blocks_.add(std::move(made));
    return hr;
}
HRESULT Device8::ApplyStateBlock(DWORD number) {
    Block8* b = blocks_.find(number);
    if (!b || recording_) return D3DERR_INVALIDCALL;
    if (b->vertex) vertex_ = *b->vertex;
    if (b->pixel) pixel_ = *b->pixel;
    if (b->base) base_ = *b->base;
    return b->nine->Apply();
}
HRESULT Device8::CaptureStateBlock(DWORD number) {
    Block8* b = blocks_.find(number);
    if (!b || recording_) return D3DERR_INVALIDCALL;
    if (b->vertex) b->vertex = vertex_;
    if (b->pixel) b->pixel = pixel_;
    if (b->base) b->base = base_;
    return b->nine->Capture();
}
HRESULT Device8::DeleteStateBlock(DWORD number) { return blocks_.remove(number) ? D3D_OK : D3DERR_INVALIDCALL; }
HRESULT Device8::CreateStateBlock(D3DSTATEBLOCKTYPE type, DWORD* out) {
    if (!out) return D3DERR_INVALIDCALL;
    auto made = std::make_unique<Block8>();
    HRESULT hr = nine->CreateStateBlock(::D3DSTATEBLOCKTYPE(type), made->nine.put());
    if (FAILED(hr)) return hr;
    if (type != D3DSBT_PIXELSTATE) made->vertex = vertex_;
    if (type != D3DSBT_VERTEXSTATE) made->pixel = pixel_;
    if (type == D3DSBT_ALL) made->base = base_;
    *out = blocks_.add(std::move(made));
    return D3D_OK;
}

HRESULT Device8::SetClipStatus(const D3DCLIPSTATUS8* status) { return nine->SetClipStatus(reinterpret_cast<const D3DCLIPSTATUS9*>(status)); }
HRESULT Device8::GetClipStatus(D3DCLIPSTATUS8* status) { return nine->GetClipStatus(reinterpret_cast<D3DCLIPSTATUS9*>(status)); }
HRESULT Device8::GetTexture(DWORD stage, IDirect3DBaseTexture8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DBaseTexture9* t = nullptr;
    HRESULT hr = nine->GetTexture(stage, &t);
    *out = textureOf(t);
    return hr;
}
HRESULT Device8::SetTexture(DWORD stage, IDirect3DBaseTexture8* t) { return nine->SetTexture(stage, nineOfTexture(t)); }

namespace {

// What belongs to samplers in 9; 0 for what does not.
D3DSAMPLERSTATETYPE samplerState(D3DTEXTURESTAGESTATETYPE type) {
    switch (type) {
    case D3DTSS_ADDRESSU: return D3DSAMP_ADDRESSU;
    case D3DTSS_ADDRESSV: return D3DSAMP_ADDRESSV;
    case D3DTSS_ADDRESSW: return D3DSAMP_ADDRESSW;
    case D3DTSS_BORDERCOLOR: return D3DSAMP_BORDERCOLOR;
    case D3DTSS_MAGFILTER: return D3DSAMP_MAGFILTER;
    case D3DTSS_MINFILTER: return D3DSAMP_MINFILTER;
    case D3DTSS_MIPFILTER: return D3DSAMP_MIPFILTER;
    case D3DTSS_MIPMAPLODBIAS: return D3DSAMP_MIPMAPLODBIAS;
    case D3DTSS_MAXMIPLEVEL: return D3DSAMP_MAXMIPLEVEL;
    case D3DTSS_MAXANISOTROPY: return D3DSAMP_MAXANISOTROPY;
    default: return D3DSAMPLERSTATETYPE(0);
    }
}

}  // namespace

HRESULT Device8::GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD* out) {
    if (auto s = samplerState(type)) return nine->GetSamplerState(stage, s, out);
    return nine->GetTextureStageState(stage, ::D3DTEXTURESTAGESTATETYPE(type), out);
}
HRESULT Device8::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) {
    if (auto s = samplerState(type)) {
        // The two that make a curve through four texels are gone since.
        if (type == D3DTSS_MAGFILTER && value > D3DTEXF_ANISOTROPIC) value = D3DTEXF_LINEAR;
        return nine->SetSamplerState(stage, s, value);
    }
    return nine->SetTextureStageState(stage, ::D3DTEXTURESTAGESTATETYPE(type), value);
}
HRESULT Device8::ValidateDevice(DWORD* passes) { return nine->ValidateDevice(passes); }
HRESULT Device8::GetInfo(DWORD, void*, DWORD) { return S_FALSE; }
HRESULT Device8::SetPaletteEntries(UINT number, const PALETTEENTRY* entries) { return nine->SetPaletteEntries(number, entries); }
HRESULT Device8::GetPaletteEntries(UINT number, PALETTEENTRY* entries) { return nine->GetPaletteEntries(number, entries); }
HRESULT Device8::SetCurrentTexturePalette(UINT number) { return nine->SetCurrentTexturePalette(number); }
HRESULT Device8::GetCurrentTexturePalette(UINT* number) { return nine->GetCurrentTexturePalette(number); }

// ---- Drawing ----

HRESULT Device8::DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) { return nine->DrawPrimitive(::D3DPRIMITIVETYPE(type), start, count); }
HRESULT Device8::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, UINT least, UINT vertices, UINT start, UINT count) {
    return nine->DrawIndexedPrimitive(::D3DPRIMITIVETYPE(type), INT(base_), least, vertices, start, count);
}
HRESULT Device8::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) { return nine->DrawPrimitiveUP(::D3DPRIMITIVETYPE(type), count, data, stride); }
HRESULT Device8::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT least, UINT vertices, UINT count, const void* indices, D3DFORMAT format, const void* data, UINT stride) {
    return nine->DrawIndexedPrimitiveUP(::D3DPRIMITIVETYPE(type), least, vertices, count, indices, ::D3DFORMAT(format), data, stride);
}
HRESULT Device8::ProcessVertices(UINT start, UINT at, UINT count, IDirect3DVertexBuffer8* to, DWORD flags) {
    return nine->ProcessVertices(start, at, count, nineOf(static_cast<Vertices8*>(to)), nullptr, flags);
}

HRESULT Device8::SetStreamSource(UINT stream, IDirect3DVertexBuffer8* buffer, UINT stride) { return nine->SetStreamSource(stream, nineOf(static_cast<Vertices8*>(buffer)), 0, stride); }
HRESULT Device8::GetStreamSource(UINT stream, IDirect3DVertexBuffer8** out, UINT* stride) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DVertexBuffer9* b = nullptr;
    UINT offset, unasked;
    HRESULT hr = nine->GetStreamSource(stream, &b, &offset, stride ? stride : &unasked);
    *out = faceOf<Vertices8>(static_cast<gd::Vertices9*>(b));
    return hr;
}
HRESULT Device8::SetIndices(IDirect3DIndexBuffer8* buffer, UINT base) {
    if (recording_) recording_->base = base;
    else base_ = base;
    return nine->SetIndices(nineOf(static_cast<Indices8*>(buffer)));
}
HRESULT Device8::GetIndices(IDirect3DIndexBuffer8** out, UINT* base) {
    if (!out) return D3DERR_INVALIDCALL;
    IDirect3DIndexBuffer9* b = nullptr;
    HRESULT hr = nine->GetIndices(&b);
    *out = faceOf<Indices8>(static_cast<gd::Indices9*>(b));
    if (base) *base = base_;
    return hr;
}

// ---- Shaders ----

namespace {

// As with every such question: how much there is, or what it is.
HRESULT give(const std::vector<DWORD>& from, void* data, DWORD* size) {
    if (!size) return D3DERR_INVALIDCALL;
    DWORD needed = DWORD(from.size() * 4);
    if (data) {
        if (*size < needed) return D3DERR_MOREDATA;
        memcpy(data, from.data(), needed);
    }
    *size = needed;
    return D3D_OK;
}

}  // namespace

HRESULT Device8::CreateVertexShader(const DWORD* layout, const DWORD* code, DWORD* out, DWORD) {
    if (!layout || !out) return D3DERR_INVALIDCALL;
    *out = 0;
    auto made = std::make_unique<Vertex8>();
    std::vector<D3DVERTEXELEMENT9> elements;
    size_t length = 0;
    if (!readLayout(layout, elements, made->numbers, length)) {
        gd::log("a layout of vertices is not understood");
        return D3DERR_INVALIDCALL;
    }
    made->layout.assign(layout, layout + length);
    elements.push_back(D3DDECL_END());
    HRESULT hr = nine->CreateVertexDeclaration(elements.data(), made->declaration.put());
    if (FAILED(hr)) return hr;
    if (code) {
        DWORD inputs;
        length = measure(code, inputs);
        if (!length) return D3DERR_INVALIDCALL;
        made->code.assign(code, code + length);
        // Shaders of 9 say themselves what their registers mean.
        std::vector<DWORD> whole = {code[0]};
        for (UINT reg = 0; reg <= D3DVSDE_NORMAL2; reg++) {
            if (!(inputs >> reg & 1)) continue;
            Meaning m = meaningOf(reg);
            whole.insert(whole.end(), {DCL, 0x80000000u | m.usage | DWORD(m.index) << 16, 0x900F0000u | reg});
        }
        whole.insert(whole.end(), code + 1, code + length);
        hr = nine->CreateVertexShader(whole.data(), made->shader.put());
        if (FAILED(hr)) return hr;
    }
    *out = vertices_.add(std::move(made));
    return D3D_OK;
}
HRESULT Device8::SetVertexShader(DWORD number) {
    if (number & 1) {
        Vertex8* v = vertices_.find(number);
        if (!v) return D3DERR_INVALIDCALL;
        nine->SetVertexDeclaration(v->declaration.get());
        nine->SetVertexShader(v->shader.get());
        for (auto& n : v->numbers) nine->SetVertexShaderConstantF(n.at, n.values.data(), UINT(n.values.size() / 4));
    } else {
        nine->SetVertexShader(nullptr);
        HRESULT hr = nine->SetFVF(number);
        if (FAILED(hr)) return hr;
    }
    if (recording_) recording_->vertex = number;
    else vertex_ = number;
    return D3D_OK;
}
HRESULT Device8::GetVertexShader(DWORD* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = vertex_;
    return D3D_OK;
}
HRESULT Device8::DeleteVertexShader(DWORD number) { return vertices_.remove(number) ? D3D_OK : D3DERR_INVALIDCALL; }
HRESULT Device8::SetVertexShaderConstant(DWORD at, const void* data, DWORD count) { return nine->SetVertexShaderConstantF(at, static_cast<const float*>(data), count); }
HRESULT Device8::GetVertexShaderConstant(DWORD at, void* data, DWORD count) { return nine->GetVertexShaderConstantF(at, static_cast<float*>(data), count); }
HRESULT Device8::GetVertexShaderDeclaration(DWORD number, void* data, DWORD* size) {
    Vertex8* v = vertices_.find(number);
    return v ? give(v->layout, data, size) : D3DERR_INVALIDCALL;
}
HRESULT Device8::GetVertexShaderFunction(DWORD number, void* data, DWORD* size) {
    Vertex8* v = vertices_.find(number);
    return v ? give(v->code, data, size) : D3DERR_INVALIDCALL;
}

HRESULT Device8::CreatePixelShader(const DWORD* code, DWORD* out) {
    if (!code || !out) return D3DERR_INVALIDCALL;
    *out = 0;
    DWORD inputs;
    size_t length = measure(code, inputs);
    if (!length) return D3DERR_INVALIDCALL;
    auto made = std::make_unique<Pixel8>();
    made->code.assign(code, code + length);
    HRESULT hr = nine->CreatePixelShader(code, made->shader.put());
    if (SUCCEEDED(hr)) *out = pixels_.add(std::move(made));
    return hr;
}
HRESULT Device8::SetPixelShader(DWORD number) {
    Pixel8* p = pixels_.find(number);
    if (number && !p) return D3DERR_INVALIDCALL;
    if (recording_) recording_->pixel = number;
    else pixel_ = number;
    return nine->SetPixelShader(p ? p->shader.get() : nullptr);
}
HRESULT Device8::GetPixelShader(DWORD* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = pixel_;
    return D3D_OK;
}
HRESULT Device8::DeletePixelShader(DWORD number) { return pixels_.remove(number) ? D3D_OK : D3DERR_INVALIDCALL; }
HRESULT Device8::SetPixelShaderConstant(DWORD at, const void* data, DWORD count) { return nine->SetPixelShaderConstantF(at, static_cast<const float*>(data), count); }
HRESULT Device8::GetPixelShaderConstant(DWORD at, void* data, DWORD count) { return nine->GetPixelShaderConstantF(at, static_cast<float*>(data), count); }
HRESULT Device8::GetPixelShaderFunction(DWORD number, void* data, DWORD* size) {
    Pixel8* p = pixels_.find(number);
    return p ? give(p->code, data, size) : D3DERR_INVALIDCALL;
}

HRESULT Device8::DrawRectPatch(UINT handle, const float* segments, const D3DRECTPATCH_INFO* info) { return nine->DrawRectPatch(handle, segments, reinterpret_cast<const ::D3DRECTPATCH_INFO*>(info)); }
HRESULT Device8::DrawTriPatch(UINT handle, const float* segments, const D3DTRIPATCH_INFO* info) { return nine->DrawTriPatch(handle, segments, reinterpret_cast<const ::D3DTRIPATCH_INFO*>(info)); }
HRESULT Device8::DeletePatch(UINT handle) { return nine->DeletePatch(handle); }

// ================ What there is ================

HRESULT Direct3D8::RegisterSoftwareDevice(void* init) { return nine->RegisterSoftwareDevice(init); }
UINT Direct3D8::GetAdapterCount() { return nine->GetAdapterCount(); }
HRESULT Direct3D8::GetAdapterIdentifier(UINT adapter, DWORD flags, D3DADAPTER_IDENTIFIER8* out) {
    D3DADAPTER_IDENTIFIER9 id;
    if (!out) return D3DERR_INVALIDCALL;
    HRESULT hr = nine->GetAdapterIdentifier(adapter, flags, &id);
    if (FAILED(hr)) return hr;
    *out = {};
    static_assert(sizeof out->Driver == sizeof id.Driver && sizeof out->Description == sizeof id.Description);
    memcpy(out->Driver, id.Driver, sizeof id.Driver);
    memcpy(out->Description, id.Description, sizeof id.Description);
    out->DriverVersion = id.DriverVersion;
    out->VendorId = id.VendorId;
    out->DeviceId = id.DeviceId;
    out->SubSysId = id.SubSysId;
    out->Revision = id.Revision;
    out->DeviceIdentifier = id.DeviceIdentifier;
    out->WHQLLevel = flags & D3DENUM_NO_WHQL_LEVEL ? 0 : 1;
    return D3D_OK;
}

// All formats of the screen are counted together here.
UINT Direct3D8::GetAdapterModeCount(UINT adapter) { return 2 * nine->GetAdapterModeCount(adapter, ::D3DFMT_X8R8G8B8); }
HRESULT Direct3D8::EnumAdapterModes(UINT adapter, UINT index, D3DDISPLAYMODE* out) {
    UINT each = nine->GetAdapterModeCount(adapter, ::D3DFMT_X8R8G8B8);
    if (!out || index >= 2 * each) return D3DERR_INVALIDCALL;
    return nine->EnumAdapterModes(adapter, index < each ? ::D3DFMT_X8R8G8B8 : ::D3DFMT_R5G6B5, index % each, reinterpret_cast<::D3DDISPLAYMODE*>(out));
}
HRESULT Direct3D8::GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE* out) { return nine->GetAdapterDisplayMode(adapter, reinterpret_cast<::D3DDISPLAYMODE*>(out)); }
HRESULT Direct3D8::CheckDeviceType(UINT adapter, D3DDEVTYPE type, D3DFORMAT screen, D3DFORMAT picture, WINBOOL windowed) {
    return nine->CheckDeviceType(adapter, ::D3DDEVTYPE(type), ::D3DFORMAT(screen), ::D3DFORMAT(picture), windowed);
}
HRESULT Direct3D8::CheckDeviceFormat(UINT adapter, D3DDEVTYPE type, D3DFORMAT screen, DWORD usage, D3DRESOURCETYPE resource, D3DFORMAT format) {
    return nine->CheckDeviceFormat(adapter, ::D3DDEVTYPE(type), ::D3DFORMAT(screen), usage, ::D3DRESOURCETYPE(resource), ::D3DFORMAT(format));
}
HRESULT Direct3D8::CheckDeviceMultiSampleType(UINT adapter, D3DDEVTYPE type, D3DFORMAT format, WINBOOL windowed, D3DMULTISAMPLE_TYPE samples) {
    if (samples == 1) return D3DERR_NOTAVAILABLE;
    return nine->CheckDeviceMultiSampleType(adapter, ::D3DDEVTYPE(type), ::D3DFORMAT(format), windowed, ::D3DMULTISAMPLE_TYPE(samples), nullptr);
}
HRESULT Direct3D8::CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE type, D3DFORMAT screen, D3DFORMAT target, D3DFORMAT depth) {
    return nine->CheckDepthStencilMatch(adapter, ::D3DDEVTYPE(type), ::D3DFORMAT(screen), ::D3DFORMAT(target), ::D3DFORMAT(depth));
}
HRESULT Direct3D8::GetDeviceCaps(UINT adapter, D3DDEVTYPE type, D3DCAPS8* out) {
    if (adapter || !out) return D3DERR_INVALIDCALL;
    if (type == D3DDEVTYPE_SW) return D3DERR_NOTAVAILABLE;
    fillCaps8(out);
    out->DeviceType = type;
    return D3D_OK;
}
HMONITOR Direct3D8::GetAdapterMonitor(UINT adapter) { return nine->GetAdapterMonitor(adapter); }
HRESULT Direct3D8::CreateDevice(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* given, IDirect3DDevice8** out) {
    if (!given || !out) return D3DERR_INVALIDCALL;
    auto p = parametersOf(*given);
    IDirect3DDevice9* made = nullptr;
    HRESULT hr = nine->CreateDevice(adapter, ::D3DDEVTYPE(type), focus, flags, &p, &made);
    *out = deviceOf(static_cast<gd::Device9*>(made));
    if (SUCCEEDED(hr)) answerWith(p, given);
    return hr;
}

}  // namespace d8

// ================ What d3d8.dll exports ================

extern "C" d8::IDirect3D8* WINAPI Direct3DCreate8(UINT version) {
    if (gd::forSteam())
        if (auto make = reinterpret_cast<d8::IDirect3D8*(WINAPI*)(UINT)>(gd::ready("d3d8.dll", "Direct3DCreate8"))) return make(version);
#ifdef __i386__
    // The engine may be there as the phone's own code.
    if (gd::split::connected())
        if (d8::IDirect3D8* made = gd::split::create8()) return made;
#endif
    return gd::referenced<d8::IDirect3D8>(d8::faceOf<d8::Direct3D8>(new gd::Direct3D9(false)));
}
extern "C" void WINAPI DebugSetMute() {}

// Every shader is right; what is wrong with one is told when it is made.
static HRESULT noErrors(char** errors) {
    if (errors) *errors = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 1));
    return S_OK;
}
extern "C" HRESULT WINAPI ValidateVertexShader(const DWORD* code, const DWORD*, const void*, WINBOOL, char** errors) { return code ? noErrors(errors) : E_FAIL; }
extern "C" HRESULT WINAPI ValidatePixelShader(const DWORD* code, const void*, WINBOOL, char** errors) { return code ? noErrors(errors) : E_FAIL; }
