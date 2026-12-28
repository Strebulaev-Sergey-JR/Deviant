// What VKD3D-Proton, which draws for Direct3D 12, offers for showing its pictures: a queue of it makes a
// chain of pictures on a surface, and puts them on the screen on a thread of its own. These are only the
// names and the order of what is called, as its interface description has them.
#pragma once
#include "vk.h"

#include <dxgi1_6.h>

namespace gd {

constexpr GUID IID_VkSurfaceFactory = {0x1e7895a1, 0x1bc3, 0x4f9c, {0xa6, 0x70, 0x29, 0x0a, 0x4b, 0xc9, 0x58, 0x1a}};
constexpr GUID IID_VkSwapChain1 = {0x785326d4, 0xb77b, 0x4826, {0xae, 0x70, 0x8d, 0x08, 0x30, 0x8e, 0xe6, 0xd1}};
constexpr GUID IID_VkSwapChainFactory = {0xe7d6c3ca, 0x23a0, 0x4e08, {0x9f, 0x2f, 0xea, 0x52, 0x31, 0xdf, 0x66, 0x33}};

struct VkHdr {
    DXGI_HDR_METADATA_TYPE type;
    DXGI_HDR_METADATA_HDR10 hdr10;
};
struct VkFrameTimes {
    UINT64 count;  // of the frames that are done with
    UINT64 time;   // when the last of them was, by QueryPerformanceCounter
};

struct IVkSurfaceFactory : IUnknown {
    virtual VkResult STDMETHODCALLTYPE CreateSurface(VkInstance instance, VkPhysicalDevice chip, VkSurfaceKHR* out) = 0;
};

struct IVkSwapChain : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC1* out) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdapter(REFIID iid, void** out) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** out) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetImage(UINT index, REFIID iid, void** out) = 0;
    virtual UINT STDMETHODCALLTYPE GetImageIndex() = 0;
    virtual UINT STDMETHODCALLTYPE GetFrameLatency() = 0;
    virtual HANDLE STDMETHODCALLTYPE GetFrameLatencyEvent() = 0;
    virtual HRESULT STDMETHODCALLTYPE ChangeProperties(const DXGI_SWAP_CHAIN_DESC1* desc, const UINT* nodes, IUnknown* const* queues) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPresentRegion(const RECT* region) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetGammaControl(UINT count, const DXGI_RGB* points) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFrameLatency(UINT latency) = 0;
    virtual HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) = 0;
    virtual UINT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetColorSpace(DXGI_COLOR_SPACE_TYPE space) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetHDRMetaData(const VkHdr* data) = 0;
};

struct IVkSwapChain1 : IVkSwapChain {
    virtual void STDMETHODCALLTYPE GetLastPresentCount(UINT64* out) = 0;
    virtual void STDMETHODCALLTYPE GetFrameStatistics(VkFrameTimes* out) = 0;
};

struct IVkSwapChainFactory : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateSwapChain(IVkSurfaceFactory* surfaces, const DXGI_SWAP_CHAIN_DESC1* desc, IVkSwapChain** out) = 0;
};

}  // namespace gd
