// What d3d11.dll exports.
#include "device.h"

#include "d3d10.h"

#include <d3d10_1.h>

#ifdef __i386__
#include "../split/game/front.h"
#endif

using namespace gd;

static HRESULT make(IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, ID3D11Device** out) {
#ifdef __i386__
    // The engine may be there as the phone's own code.
    if (split::connected()) return split::createDevice11(adapter, flags, levels, count, out);
#endif
    Device* made = nullptr;
    HRESULT hr = createDevice(adapter, flags, levels, count, out ? &made : nullptr);
    if (made) *out = made;
    return hr;
}

extern "C" HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
                                                         UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain, ID3D11Device** out,
                                                         D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
    if (out) *out = nullptr;
    if (context) *context = nullptr;
    if (swapChain) *swapChain = nullptr;
    if (adapter && type != D3D_DRIVER_TYPE_UNKNOWN) return E_INVALIDARG;
    Com<ID3D11Device> device;
    const bool wanted = out || context || swapChain;
    HRESULT hr = make(adapter, flags, levels, count, wanted ? device.put() : nullptr);
    if (FAILED(hr)) return hr;
    if (!wanted) {
        if (level) *level = levels && count ? std::min(levels[0], D3D_FEATURE_LEVEL_11_1) : D3D_FEATURE_LEVEL_11_0;
        return hr;
    }
    if (swapChain && desc) {
        Com<IDXGIDevice> itself;
        Com<IDXGIAdapter> from;
        Com<IDXGIFactory> factory;
        hr = device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(itself.put()));
        if (SUCCEEDED(hr)) hr = itself->GetAdapter(from.put());
        if (SUCCEEDED(hr)) hr = from->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(factory.put()));
        DXGI_SWAP_CHAIN_DESC d = *desc;
        if (SUCCEEDED(hr)) hr = factory->CreateSwapChain(device.get(), &d, swapChain);
        if (FAILED(hr)) return hr;
    }
    if (level) *level = device->GetFeatureLevel();
    if (context) device->GetImmediateContext(context);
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

// Called by d3d10core.dll, with which Windows' d3d10.dll and d3d10_1.dll make their devices.
extern "C" HRESULT WINAPI GameDeckCreateDevice10(IDXGIAdapter* adapter, UINT flags, D3D_FEATURE_LEVEL level, ID3D10Device** out) {
#ifdef __i386__
    if (split::connected()) return split::createDevice10(adapter, flags, level, out);
#endif
    return createDevice10(adapter, flags, level, out);
}

// For dxgi.dll, which tells games how much of the memory for pictures is in use.
extern "C" UINT64 WINAPI GameDeckVideoMemory() {
#ifdef __i386__
    if (split::connected()) return split::memoryInUse() + Gpu::taken;
#endif
    return Gpu::taken;
}
