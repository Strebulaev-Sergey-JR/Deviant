// d3d10core.dll: Direct3D 10 is a second face of the 11 in d3d11.dll.
#include <windows.h>

#include <d3d10_1.h>

extern "C" HRESULT WINAPI D3D10CoreCreateDevice(IDXGIFactory*, IDXGIAdapter* adapter, UINT flags, D3D_FEATURE_LEVEL level, ID3D10Device** out) {
    using Make = HRESULT(WINAPI*)(IDXGIAdapter*, UINT, D3D_FEATURE_LEVEL, ID3D10Device**);
    HMODULE d3d = LoadLibraryA("d3d11.dll");
    auto make = d3d ? reinterpret_cast<Make>(reinterpret_cast<void*>(GetProcAddress(d3d, "GameDeckCreateDevice10"))) : nullptr;
    return make ? make(adapter, flags, level, out) : DXGI_ERROR_UNSUPPORTED;
}
