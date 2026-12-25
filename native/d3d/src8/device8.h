// Direct3D 8, as another look at the objects of 9.
#pragma once
#include "../src9/device9.h"
#include "api8.h"

#include <optional>

namespace d8 {

using gd::Com;
using gd::Guise;
using gd::Ref;

class Device8;

template <class Interface, class Nine>
class Face8 : public Interface, public Guise {
public:
    explicit Face8(Nine* nine) : nine(nine) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return nine->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return nine->Release(); }
    Nine* const nine;
};
// The one face an object has, made when it is first looked for.
template <class T, class Nine, class... More>
T* faceOf(Nine* nine, More... more) {
    if (!nine) return nullptr;
    if (!nine->guise) nine->guise.reset(new T(nine, more...));
    return static_cast<T*>(nine->guise.get());
}
template <class T>
auto nineOf(T* face) {
    return face ? face->nine : nullptr;
}
Device8* deviceOf(gd::Device9* nine);

template <class Interface, class Nine>
class Resource8 : public Face8<Interface, Nine> {
public:
    using Face8<Interface, Nine>::Face8;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8** out) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size, DWORD flags) override { return this->nine->SetPrivateData(guid, data, size, flags); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data, DWORD* size) override { return this->nine->GetPrivateData(guid, data, size); }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override { return this->nine->FreePrivateData(guid); }
};
template <class Interface, class Nine>
class Managed8 : public Resource8<Interface, Nine> {
public:
    using Resource8<Interface, Nine>::Resource8;
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priority) override { return this->nine->SetPriority(priority); }
    DWORD STDMETHODCALLTYPE GetPriority() override { return this->nine->GetPriority(); }
    void STDMETHODCALLTYPE PreLoad() override { this->nine->PreLoad(); }
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRESOURCETYPE(this->nine->GetType()); }
};

class Surface8 final : public Resource8<IDirect3DSurface8, gd::Surface9> {
public:
    // [container] is null for what stands alone.
    explicit Surface8(gd::Surface9* nine, IUnknown* container = nullptr) : Resource8(nine), container_(container) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3DSurface8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) override { return nine->LockRect(reinterpret_cast<::D3DLOCKED_RECT*>(out), rect, flags); }
    HRESULT STDMETHODCALLTYPE UnlockRect() override { return nine->UnlockRect(); }

private:
    IUnknown* container_;
};
class Volume8 final : public Resource8<IDirect3DVolume8, gd::Volume9> {
public:
    Volume8(gd::Volume9* nine, IUnknown* container) : Resource8(nine), container_(container) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3DVolume8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID iid, void** out) override { return container_->QueryInterface(iid, out); }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVOLUME_DESC* out) override;
    HRESULT STDMETHODCALLTYPE LockBox(D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) override {
        return nine->LockBox(reinterpret_cast<::D3DLOCKED_BOX*>(out), reinterpret_cast<const ::D3DBOX*>(box), flags);
    }
    HRESULT STDMETHODCALLTYPE UnlockBox() override { return nine->UnlockBox(); }

private:
    IUnknown* container_;
};

template <class Interface, class Nine>
class Texture8 : public Managed8<Interface, Nine> {
public:
    using Managed8<Interface, Nine>::Managed8;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<Interface, IDirect3DBaseTexture8, IDirect3DResource8>(this, iid, out); }
    DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override { return this->nine->SetLOD(lod); }
    DWORD STDMETHODCALLTYPE GetLOD() override { return this->nine->GetLOD(); }
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return this->nine->GetLevelCount(); }
};
class Flat8 final : public Texture8<IDirect3DTexture8, gd::Flat9> {
public:
    using Texture8::Texture8;
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level, IDirect3DSurface8** out) override;
    HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) override {
        return nine->LockRect(level, reinterpret_cast<::D3DLOCKED_RECT*>(out), rect, flags);
    }
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override { return nine->UnlockRect(level); }
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT* rect) override { return nine->AddDirtyRect(rect); }
};
class Cube8 final : public Texture8<IDirect3DCubeTexture8, gd::Cube9> {
public:
    using Texture8::Texture8;
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE GetCubeMapSurface(D3DCUBEMAP_FACES side, UINT level, IDirect3DSurface8** out) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DCUBEMAP_FACES side, UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) override {
        return nine->LockRect(::D3DCUBEMAP_FACES(side), level, reinterpret_cast<::D3DLOCKED_RECT*>(out), rect, flags);
    }
    HRESULT STDMETHODCALLTYPE UnlockRect(D3DCUBEMAP_FACES side, UINT level) override { return nine->UnlockRect(::D3DCUBEMAP_FACES(side), level); }
    HRESULT STDMETHODCALLTYPE AddDirtyRect(D3DCUBEMAP_FACES side, const RECT* rect) override { return nine->AddDirtyRect(::D3DCUBEMAP_FACES(side), rect); }
};
class Deep8 final : public Texture8<IDirect3DVolumeTexture8, gd::Deep9> {
public:
    using Texture8::Texture8;
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DVOLUME_DESC* out) override;
    HRESULT STDMETHODCALLTYPE GetVolumeLevel(UINT level, IDirect3DVolume8** out) override;
    HRESULT STDMETHODCALLTYPE LockBox(UINT level, D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) override {
        return nine->LockBox(level, reinterpret_cast<::D3DLOCKED_BOX*>(out), reinterpret_cast<const ::D3DBOX*>(box), flags);
    }
    HRESULT STDMETHODCALLTYPE UnlockBox(UINT level) override { return nine->UnlockBox(level); }
    HRESULT STDMETHODCALLTYPE AddDirtyBox(const D3DBOX* box) override { return nine->AddDirtyBox(reinterpret_cast<const ::D3DBOX*>(box)); }
};

class Vertices8 final : public Managed8<IDirect3DVertexBuffer8, gd::Vertices9> {
public:
    using Managed8::Managed8;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3DVertexBuffer8, IDirect3DResource8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT count, BYTE** out, DWORD flags) override { return nine->Lock(offset, count, reinterpret_cast<void**>(out), flags); }
    HRESULT STDMETHODCALLTYPE Unlock() override { return nine->Unlock(); }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC* out) override { return out ? nine->GetDesc(reinterpret_cast<::D3DVERTEXBUFFER_DESC*>(out)) : D3DERR_INVALIDCALL; }
};
class Indices8 final : public Managed8<IDirect3DIndexBuffer8, gd::Indices9> {
public:
    using Managed8::Managed8;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3DIndexBuffer8, IDirect3DResource8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT count, BYTE** out, DWORD flags) override { return nine->Lock(offset, count, reinterpret_cast<void**>(out), flags); }
    HRESULT STDMETHODCALLTYPE Unlock() override { return nine->Unlock(); }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC* out) override { return out ? nine->GetDesc(reinterpret_cast<::D3DINDEXBUFFER_DESC*>(out)) : D3DERR_INVALIDCALL; }
};
static_assert(sizeof(D3DVERTEXBUFFER_DESC) == sizeof(::D3DVERTEXBUFFER_DESC) && sizeof(D3DINDEXBUFFER_DESC) == sizeof(::D3DINDEXBUFFER_DESC));

class SwapChain8 final : public Face8<IDirect3DSwapChain8, gd::SwapChain9> {
public:
    using Face8::Face8;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3DSwapChain8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE Present(const RECT* from, const RECT* to, HWND window, const RGNDATA* region) override { return nine->Present(from, to, window, region, 0); }
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface8** out) override;
};

// A shader comes with the way its vertices lie, or is nothing but that.
struct Vertex8 {
    std::vector<DWORD> layout, code;
    Com<IDirect3DVertexDeclaration9> declaration;
    Com<IDirect3DVertexShader9> shader;
    struct Numbers {
        UINT at;
        std::vector<float> values;
    };
    std::vector<Numbers> numbers;   // set together with it
};
struct Pixel8 {
    std::vector<DWORD> code;
    Com<IDirect3DPixelShader9> shader;
};
struct Block8 {
    Com<IDirect3DStateBlock9> nine;
    std::optional<DWORD> vertex, pixel;
    std::optional<UINT> base;
};
// What games know by a number.
template <class T>
class Numbered {
public:
    DWORD add(std::unique_ptr<T> made) {
        size_t i = 0;
        while (i < all_.size() && all_[i]) i++;
        if (i == all_.size()) all_.emplace_back();
        all_[i] = std::move(made);
        // Never even: an even number for vertices tells where their parts lie.
        return DWORD(i) << 1 | 1;
    }
    T* find(DWORD number) { return number & 1 && number >> 1 < all_.size() ? all_[number >> 1].get() : nullptr; }
    bool remove(DWORD number) {
        if (!find(number)) return false;
        all_[number >> 1].reset();
        return true;
    }

private:
    std::vector<std::unique_ptr<T>> all_;
};

class Direct3D8 final : public Face8<IDirect3D8, gd::Direct3D9> {
public:
    using Face8::Face8;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3D8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice(void* pInitializeFunction) override;
    UINT STDMETHODCALLTYPE GetAdapterCount() override;
    HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER8* pIdentifier) override;
    UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT Adapter) override;
    HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT Adapter, UINT Mode, D3DDISPLAYMODE* pMode) override;
    HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE* pMode) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT Adapter, D3DDEVTYPE CheckType, D3DFORMAT DisplayFormat, D3DFORMAT BackBufferFormat, WINBOOL Windowed) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, WINBOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType) override;
    HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS8* pCaps) override;
    HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT Adapter) override;
    HRESULT STDMETHODCALLTYPE CreateDevice(UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags, D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DDevice8** ppReturnedDeviceInterface) override;
};

class Device8 final : public Face8<IDirect3DDevice8, gd::Device9> {
public:
    using Face8::Face8;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return gd::answer<IDirect3DDevice8>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override;
    UINT STDMETHODCALLTYPE GetAvailableTextureMem() override;
    HRESULT STDMETHODCALLTYPE ResourceManagerDiscardBytes(DWORD Bytes) override;
    HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D8** ppD3D8) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS8* pCaps) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE* pMode) override;
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* pParameters) override;
    HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT XHotSpot, UINT YHotSpot, IDirect3DSurface8* pCursorBitmap) override;
    void STDMETHODCALLTYPE SetCursorPosition(UINT XScreenSpace, UINT YScreenSpace, DWORD Flags) override;
    WINBOOL STDMETHODCALLTYPE ShowCursor(WINBOOL bShow) override;
    HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DSwapChain8** pSwapChain) override;
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* pPresentationParameters) override;
    HRESULT STDMETHODCALLTYPE Present(const RECT* src_rect, const RECT* dst_rect, HWND dst_window_override, const RGNDATA* dirty_region) override;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT BackBuffer, D3DBACKBUFFER_TYPE Type, IDirect3DSurface8** ppBackBuffer) override;
    HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS* pRasterStatus) override;
    void STDMETHODCALLTYPE SetGammaRamp(DWORD flags, const D3DGAMMARAMP* ramp) override;
    void STDMETHODCALLTYPE GetGammaRamp(D3DGAMMARAMP* pRamp) override;
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture8** ppTexture) override;
    HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture8** ppVolumeTexture) override;
    HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture8** ppCubeTexture) override;
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer8** ppVertexBuffer) override;
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer8** ppIndexBuffer) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, WINBOOL Lockable, IDirect3DSurface8** ppSurface) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE MultiSample, IDirect3DSurface8** ppSurface) override;
    HRESULT STDMETHODCALLTYPE CreateImageSurface(UINT Width, UINT Height, D3DFORMAT Format, IDirect3DSurface8** ppSurface) override;
    HRESULT STDMETHODCALLTYPE CopyRects(IDirect3DSurface8* src_surface, const RECT* src_rects, UINT rect_count, IDirect3DSurface8* dst_surface, const POINT* dst_points) override;
    HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture8* pSourceTexture, IDirect3DBaseTexture8* pDestinationTexture) override;
    HRESULT STDMETHODCALLTYPE GetFrontBuffer(IDirect3DSurface8* pDestSurface) override;
    HRESULT STDMETHODCALLTYPE SetRenderTarget(IDirect3DSurface8* pRenderTarget, IDirect3DSurface8* pNewZStencil) override;
    HRESULT STDMETHODCALLTYPE GetRenderTarget(IDirect3DSurface8** ppRenderTarget) override;
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface8** ppZStencilSurface) override;
    HRESULT STDMETHODCALLTYPE BeginScene() override;
    HRESULT STDMETHODCALLTYPE EndScene() override;
    HRESULT STDMETHODCALLTYPE Clear(DWORD rect_count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) override;
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix) override;
    HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT8* viewport) override;
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT8* pViewport) override;
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL8* material) override;
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL8* pMaterial) override;
    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT8* light) override;
    HRESULT STDMETHODCALLTYPE GetLight(DWORD Index, D3DLIGHT8* pLight) override;
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD Index, WINBOOL Enable) override;
    HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD Index, WINBOOL* pEnable) override;
    HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, const float* plane) override;
    HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD Index, float* pPlane) override;
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE State, DWORD Value) override;
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE State, DWORD* pValue) override;
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
    HRESULT STDMETHODCALLTYPE EndStateBlock(DWORD* pToken) override;
    HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD Token) override;
    HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD Token) override;
    HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD Token) override;
    HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE Type, DWORD* pToken) override;
    HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS8* clip_status) override;
    HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS8* pClipStatus) override;
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD Stage, IDirect3DBaseTexture8** ppTexture) override;
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD Stage, IDirect3DBaseTexture8* pTexture) override;
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue) override;
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value) override;
    HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD* pNumPasses) override;
    HRESULT STDMETHODCALLTYPE GetInfo(DWORD DevInfoID, void* pDevInfoStruct, DWORD DevInfoStructSize) override;
    HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT palette_idx, const PALETTEENTRY* entries) override;
    HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT PaletteNumber, PALETTEENTRY* pEntries) override;
    HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT PaletteNumber) override;
    HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT* PaletteNumber) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT minIndex, UINT NumVertices, UINT startIndex, UINT primCount) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE primitive_type, UINT primitive_count, const void* data, UINT stride) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE primitive_type, UINT min_vertex_idx, UINT vertex_count, UINT primitive_count, const void* index_data, D3DFORMAT index_format, const void* data, UINT stride) override;
    HRESULT STDMETHODCALLTYPE ProcessVertices(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount, IDirect3DVertexBuffer8* pDestBuffer, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD* declaration, const DWORD* byte_code, DWORD* shader, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE SetVertexShader(DWORD Handle) override;
    HRESULT STDMETHODCALLTYPE GetVertexShader(DWORD* pHandle) override;
    HRESULT STDMETHODCALLTYPE DeleteVertexShader(DWORD Handle) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstant(DWORD reg_idx, const void* data, DWORD count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstant(DWORD Register, void* pConstantData, DWORD ConstantCount) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderDeclaration(DWORD Handle, void* pData, DWORD* pSizeOfData) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderFunction(DWORD Handle, void* pData, DWORD* pSizeOfData) override;
    HRESULT STDMETHODCALLTYPE SetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer8* pStreamData, UINT Stride) override;
    HRESULT STDMETHODCALLTYPE GetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer8** ppStreamData, UINT* pStride) override;
    HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer8* pIndexData, UINT BaseVertexIndex) override;
    HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer8** ppIndexData, UINT* pBaseVertexIndex) override;
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD* byte_code, DWORD* shader) override;
    HRESULT STDMETHODCALLTYPE SetPixelShader(DWORD Handle) override;
    HRESULT STDMETHODCALLTYPE GetPixelShader(DWORD* pHandle) override;
    HRESULT STDMETHODCALLTYPE DeletePixelShader(DWORD Handle) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstant(DWORD reg_idx, const void* data, DWORD count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstant(DWORD Register, void* pConstantData, DWORD ConstantCount) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderFunction(DWORD Handle, void* pData, DWORD* pSizeOfData) override;
    HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT handle, const float* segment_count, const D3DRECTPATCH_INFO* patch_info) override;
    HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT handle, const float* segment_count, const D3DTRIPATCH_INFO* patch_info) override;
    HRESULT STDMETHODCALLTYPE DeletePatch(UINT Handle) override;

private:
    void forget();

    Numbered<Vertex8> vertices_;
    Numbered<Pixel8> pixels_;
    Numbered<Block8> blocks_;
    std::unique_ptr<Block8> recording_;
    DWORD vertex_ = 0, pixel_ = 0;
    UINT base_ = 0;             // added to every index
};

template <class Interface, class Nine>
HRESULT STDMETHODCALLTYPE Resource8<Interface, Nine>::GetDevice(IDirect3DDevice8** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = gd::referenced<IDirect3DDevice8>(deviceOf(this->nine->device()));
    return D3D_OK;
}
inline Device8* deviceOf(gd::Device9* nine) { return faceOf<Device8>(nine); }

}  // namespace d8
