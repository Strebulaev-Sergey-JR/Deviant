#include "device9.h"

#include "../src/log.h"

#include <algorithm>

// The headers here lack it.
#ifndef D3DPRESENT_FORCEIMMEDIATE
#define D3DPRESENT_FORCEIMMEDIATE 0x00000100L
#endif

namespace gd {
namespace {

UINT intervalOf(UINT asked) {
    switch (asked) {
    case D3DPRESENT_INTERVAL_IMMEDIATE: return 0;
    case D3DPRESENT_INTERVAL_TWO: return 2;
    case D3DPRESENT_INTERVAL_THREE: return 3;
    case D3DPRESENT_INTERVAL_FOUR: return 4;
    default: return 1;
    }
}

}  // namespace

SwapChain9::~SwapChain9() { setMode(false); }

HRESULT SwapChain9::QueryInterface(REFIID iid, void** out) {
    if (device()->extended()) return answer<IDirect3DSwapChain9Ex, IDirect3DSwapChain9>(this, iid, out);
    return answer<IDirect3DSwapChain9>(this, iid, out);
}

// The screen gets the size the game wants where that is possible. Where it is not, the picture is
// stretched over it, but the game then takes the mouse for being somewhere else.
void SwapChain9::setMode(bool full) {
    if (full) {
        DEVMODEW mode = {};
        mode.dmSize = sizeof mode;
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmPelsWidth == parameters_.BackBufferWidth && mode.dmPelsHeight == parameters_.BackBufferHeight) return;
        mode = {};
        mode.dmSize = sizeof mode;
        mode.dmPelsWidth = parameters_.BackBufferWidth;
        mode.dmPelsHeight = parameters_.BackBufferHeight;
        mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        LONG changed = ChangeDisplaySettingsExW(nullptr, &mode, nullptr, CDS_FULLSCREEN, nullptr);
        if (changed == DISP_CHANGE_SUCCESSFUL) mode_ = true;
        else log("the screen does not take %ux%u (%ld)", parameters_.BackBufferWidth, parameters_.BackBufferHeight, changed);
    } else if (mode_) {
        mode_ = false;
        ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    }
}

HRESULT SwapChain9::create(const D3DPRESENT_PARAMETERS& given) {
    window_ = given.hDeviceWindow ? given.hDeviceWindow : device()->made().hFocusWindow;
    if (!IsWindow(window_)) return D3DERR_INVALIDCALL;
    return reset(given);
}

HRESULT SwapChain9::reset(const D3DPRESENT_PARAMETERS& given) {
    D3DPRESENT_PARAMETERS p = given;
    if (p.BackBufferCount > 3 && !device()->extended()) return D3DERR_INVALIDCALL;
    if (!p.Windowed && (!p.BackBufferWidth || !p.BackBufferHeight)) return D3DERR_INVALIDCALL;
    p.BackBufferCount = std::max(p.BackBufferCount, 1u);
    if (p.BackBufferFormat == D3DFMT_UNKNOWN) p.BackBufferFormat = screenFormat();
    if (!p.BackBufferWidth || !p.BackBufferHeight) {
        RECT r = {};
        GetClientRect(window_, &r);
        if (!p.BackBufferWidth) p.BackBufferWidth = UINT(std::max<LONG>(r.right, 1));
        if (!p.BackBufferHeight) p.BackBufferHeight = UINT(std::max<LONG>(r.bottom, 1));
    }
    const Format9& f = format9(p.BackBufferFormat);
    if (!f.target || !f.chip()) return D3DERR_INVALIDCALL;
    UINT samples = samplesOf(p.MultiSampleType, p.MultiSampleQuality);

    // Somebody may still hold the old picture, which is of no use any more but must not be gone.
    if (picture_) {
        picture_->storage->image = nullptr;
        old_.push_back(picture_);
        picture_ = nullptr;
    }
    parameters_ = p;
    if (chain_) {
        DXGI_SWAP_CHAIN_DESC1 now;
        chain_->GetDesc1(&now);
        if (now.SampleDesc.Count != samples) chain_ = Com<IDXGISwapChain1>();
    }
    HRESULT hr;
    if (chain_) {
        hr = chain_->ResizeBuffers(p.BackBufferCount, p.BackBufferWidth, p.BackBufferHeight, f.plain, 0);
    } else {
        DXGI_SWAP_CHAIN_DESC1 d = {};
        d.Width = p.BackBufferWidth;
        d.Height = p.BackBufferHeight;
        d.Format = f.plain;
        d.SampleDesc.Count = samples;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
        d.BufferCount = p.BackBufferCount;
        d.Scaling = DXGI_SCALING_STRETCH;
        d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        auto& engine = device()->engine();
        Com<IDXGIAdapter> adapter;
        Com<IDXGIFactory> factory;
        hr = engine.GetAdapter(adapter.put());
        // There is none for an engine outside of the game.
        if (adapter) hr = adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(factory.put()));
        if (SUCCEEDED(hr)) hr = engine.MakeSwapChain(factory.get(), window_, &d, nullptr, nullptr, chain_.put());
    }
    if (FAILED(hr)) {
        log("no swap chain of %ux%u and format %d (%#lx)", p.BackBufferWidth, p.BackBufferHeight, p.BackBufferFormat, hr);
        return D3DERR_NOTAVAILABLE;
    }
    setMode(!p.Windowed);
    chain_->SetFullscreenState(!p.Windowed, nullptr);
    return makePicture();
}

HRESULT SwapChain9::makePicture() {
    Com<ID3D11Texture2D> texture;
    HRESULT hr = chain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(texture.put()));
    if (FAILED(hr)) return D3DERR_NOTAVAILABLE;
    Image* image = resourceOf(texture.get())->image();
    StorageDesc d = {};
    d.width = image->desc.width;
    d.height = image->desc.height;
    d.format = parameters_.BackBufferFormat;
    d.usage = D3DUSAGE_RENDERTARGET;
    d.samples = image->desc.samples;
    d.multisample = parameters_.MultiSampleType;
    d.quality = parameters_.MultiSampleQuality;
    d.texture = false;
    d.lockable = (parameters_.Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER) && d.samples == 1;
    Ref<Storage9> storage = new Storage9(*device(), d, image);
    picture_ = new Surface9(device(), storage, 0, static_cast<IDirect3DSwapChain9Ex*>(this), this);
    return D3D_OK;
}

HRESULT SwapChain9::Present(const RECT* from, const RECT* to, HWND window, const RGNDATA*, DWORD flags) {
    if (from || to) {
        RECT all = {0, 0, LONG(parameters_.BackBufferWidth), LONG(parameters_.BackBufferHeight)};
        if ((from && !EqualRect(from, &all)) || to) GD_LOG_SOME("only a part of the picture is shown, or on a part of the window");
    }
    if (window && window != window_) GD_LOG_SOME("a picture is shown in another window");
    Device9& d = *device();
    {
        auto entered = d.enter();
        picture_->storage->ready();
        d.letGo();
    }
    UINT interval = flags & D3DPRESENT_FORCEIMMEDIATE ? 0 : intervalOf(parameters_.PresentationInterval);
    HRESULT hr = chain_->Present(interval, 0);
    count_++;
    if (d.cursorShown_ && d.cursor_ && GetCursor() != d.cursor_) SetCursor(d.cursor_);
    return SUCCEEDED(hr) ? D3D_OK : D3DERR_DEVICELOST;
}

HRESULT SwapChain9::GetFrontBufferData(IDirect3DSurface9* given) {
    if (!given) return D3DERR_INVALIDCALL;
    Surface9& to = *static_cast<Surface9*>(given);
    if (to.storage->desc.pool != D3DPOOL_SYSTEMMEM && to.storage->desc.pool != D3DPOOL_SCRATCH) return D3DERR_INVALIDCALL;
    Device9& d = *device();
    auto entered = d.enter();
    if (to.width() == picture_->width() && to.height() == picture_->height() && to.storage->format.plain == picture_->storage->format.plain)
        return picture_->storage->read(0, *to.storage, to.sub);
    StorageDesc between = {};
    between.width = to.width();
    between.height = to.height();
    between.format = to.storage->desc.format;
    between.usage = D3DUSAGE_RENDERTARGET;
    between.texture = false;
    Ref<Storage9> storage = new Storage9(d, between);
    HRESULT hr = storage->create();
    if (FAILED(hr)) return hr;
    Ref<Surface9> surface = new Surface9(&d, storage, 0, nullptr, nullptr);
    hr = d.copy(*picture_, nullptr, *surface, nullptr, true);
    return FAILED(hr) ? hr : storage->read(0, *to.storage, to.sub);
}

HRESULT SwapChain9::GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE, IDirect3DSurface9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (index >= parameters_.BackBufferCount || !picture_) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DSurface9>(picture_.get());
    return D3D_OK;
}

HRESULT SwapChain9::GetRasterStatus(D3DRASTER_STATUS* out) {
    if (!out) return D3DERR_INVALIDCALL;
    // Where the screen would be, had it begun with the clock.
    LARGE_INTEGER now, second;
    QueryPerformanceFrequency(&second);
    QueryPerformanceCounter(&now);
    D3DDISPLAYMODEEX mode = screenMode();
    LONGLONG frame = second.QuadPart / std::max(mode.RefreshRate, 1u), lines = mode.Height + mode.Height / 20;
    LONGLONG line = now.QuadPart % std::max<LONGLONG>(frame, 1) * lines / std::max<LONGLONG>(frame, 1);
    out->InVBlank = line >= LONGLONG(mode.Height);
    out->ScanLine = out->InVBlank ? 0 : UINT(line);
    return D3D_OK;
}

HRESULT SwapChain9::GetDisplayMode(D3DDISPLAYMODE* out) {
    if (!out) return D3DERR_INVALIDCALL;
    D3DDISPLAYMODEEX mode = screenMode();
    *out = {mode.Width, mode.Height, mode.RefreshRate, mode.Format};
    return D3D_OK;
}
HRESULT SwapChain9::GetDisplayModeEx(D3DDISPLAYMODEEX* out, D3DDISPLAYROTATION* rotation) {
    if (out) *out = screenMode();
    if (rotation) *rotation = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}
HRESULT SwapChain9::GetPresentParameters(D3DPRESENT_PARAMETERS* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = parameters_;
    return D3D_OK;
}
HRESULT SwapChain9::GetLastPresentCount(UINT* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = count_;
    return D3D_OK;
}
HRESULT SwapChain9::GetPresentStats(D3DPRESENTSTATS* out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = {};
    out->PresentCount = out->PresentRefreshCount = out->SyncRefreshCount = count_;
    return D3D_OK;
}

}  // namespace gd
