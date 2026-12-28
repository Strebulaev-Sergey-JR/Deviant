#include "chain.h"

#include "meter.h"

#include <algorithm>

namespace gd {

Chain::Chain(IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen)
    : factory_(factory), window_(window), desc_(desc) {
    if (fullscreen) fullscreen_ = *fullscreen;
    else fullscreen_.Windowed = TRUE;
}

Chain::~Chain() { fillScreen(false); }

void Chain::sizeFromWindow(DXGI_SWAP_CHAIN_DESC1& desc) const {
    if (desc.Width && desc.Height) return;
    RECT r = {};
    GetClientRect(window_, &r);
    if (!desc.Width) desc.Width = UINT(std::max<LONG>(r.right, 1));
    if (!desc.Height) desc.Height = UINT(std::max<LONG>(r.bottom, 1));
}

// The screen keeps its size; a picture of another size is stretched over it.
void Chain::fillScreen(bool fill) {
    if (fill == filling_) return;
    filling_ = fill;
    if (fill) {
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof monitor;
        if (!GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTOPRIMARY), &monitor)) return;
        style_ = GetWindowLongW(window_, GWL_STYLE);
        exStyle_ = GetWindowLongW(window_, GWL_EXSTYLE);
        GetWindowRect(window_, &place_);
        SetWindowLongW(window_, GWL_STYLE, style_ & ~LONG(WS_OVERLAPPEDWINDOW));
        SetWindowLongW(window_, GWL_EXSTYLE, exStyle_ & ~LONG(WS_EX_OVERLAPPEDWINDOW));
        auto& r = monitor.rcMonitor;
        SetWindowPos(window_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else if (IsWindow(window_)) {
        SetWindowLongW(window_, GWL_STYLE, style_);
        SetWindowLongW(window_, GWL_EXSTYLE, exStyle_);
        SetWindowPos(window_, nullptr, place_.left, place_.top, place_.right - place_.left, place_.bottom - place_.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

HRESULT Chain::SetFullscreenState(WINBOOL fullscreen, IDXGIOutput*) {
    fullscreen_.Windowed = !fullscreen;
    fillScreen(fullscreen);
    return S_OK;
}

HRESULT Chain::GetFullscreenState(WINBOOL* fullscreen, IDXGIOutput** target) {
    if (fullscreen) *fullscreen = !fullscreen_.Windowed;
    if (target) {
        *target = nullptr;
        if (!fullscreen_.Windowed) GetContainingOutput(target);
    }
    return S_OK;
}

HRESULT Chain::ResizeTarget(const DXGI_MODE_DESC* mode) {
    if (!mode) return DXGI_ERROR_INVALID_CALL;
    if (filling_ || !mode->Width || !mode->Height) return S_OK;
    RECT r = {0, 0, LONG(mode->Width), LONG(mode->Height)};
    AdjustWindowRectEx(&r, DWORD(GetWindowLongW(window_, GWL_STYLE)), GetMenu(window_) != nullptr, DWORD(GetWindowLongW(window_, GWL_EXSTYLE)));
    SetWindowPos(window_, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return S_OK;
}

HRESULT Chain::GetContainingOutput(IDXGIOutput** out) {
    Com<IDXGIAdapter> adapter;
    HRESULT hr = factory_->EnumAdapters(0, adapter.put());
    return FAILED(hr) ? hr : adapter->EnumOutputs(0, out);
}

HRESULT Chain::GetDesc(DXGI_SWAP_CHAIN_DESC* out) {
    if (!out) return E_INVALIDARG;
    *out = {};
    out->BufferDesc.Width = desc_.Width;
    out->BufferDesc.Height = desc_.Height;
    out->BufferDesc.RefreshRate = fullscreen_.RefreshRate;
    out->BufferDesc.Format = desc_.Format;
    out->BufferDesc.ScanlineOrdering = fullscreen_.ScanlineOrdering;
    out->BufferDesc.Scaling = fullscreen_.Scaling;
    out->SampleDesc = desc_.SampleDesc;
    out->BufferUsage = desc_.BufferUsage;
    out->BufferCount = desc_.BufferCount;
    out->OutputWindow = window_;
    out->Windowed = fullscreen_.Windowed;
    out->SwapEffect = desc_.SwapEffect;
    out->Flags = desc_.Flags;
    return S_OK;
}

DWORD screenRate() {
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    return EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60;
}

void rest(int64_t micros) {
    using Delay = LONG(NTAPI*)(BOOLEAN, const LARGE_INTEGER*);
    static const auto delay = reinterpret_cast<Delay>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtDelayExecution")));
    LARGE_INTEGER time;
    time.QuadPart = -micros * 10;
    if (delay) delay(FALSE, &time);
    else Sleep(DWORD(micros / 1000));
}

int64_t sinceStart() {
    static const LONGLONG start = meter::now();
    return meter::micros(meter::now() - start) + 1;
}

bool shortQueue() {
    static const bool on = [] {
        char value[4];
        return GetEnvironmentVariableA("GAMEDECK_SHORT_QUEUE", value, sizeof value) && value[0] == '1';
    }();
    return on;
}

}  // namespace gd
