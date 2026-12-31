// A swap chain of Direct3D 12. VKD3D-Proton holds the pictures the game draws into and copies each to the
// screen on a thread of its own, so nothing here copies a frame or waits for one: what is here is the
// window, what DXGI says about all of it, and when a frame is given away.
#include "chain12.h"

#include "chain.h"
#include "log.h"
#include "meter.h"
#include "live.h"
#include "pace.h"
#include "vkd3d.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace gd {
namespace {

// Gives VKD3D-Proton a surface for the window, on its own instance of Vulkan.
class Surfaces final : public IVkSurfaceFactory {
public:
    explicit Surfaces(HWND window) : window_(window) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid != __uuidof(IUnknown) && iid != IID_VkSurfaceFactory) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = this;
        AddRef();
        return S_OK;
    }
    // It lives no longer than the call it is handed to.
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    VkResult STDMETHODCALLTYPE CreateSurface(VkInstance instance, VkPhysicalDevice, VkSurfaceKHR* out) override {
        Vk vk;
        if (!vk.loadGlobal()) return VK_ERROR_INITIALIZATION_FAILED;
        const auto create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(vk.GetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
        if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkWin32SurfaceCreateInfoKHR info = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        info.hinstance = GetModuleHandleA(nullptr);
        info.hwnd = window_;
        return create(instance, &info, nullptr, out);
    }

private:
    HWND window_;
};

// Sets what VKD3D-Proton reads when it makes a chain, unless somebody has set it already.
void tell(const char* name, const char* value) {
    if (!GetEnvironmentVariableA(name, nullptr, 0)) SetEnvironmentVariableA(name, value);
}

class Chain12 final : public Chain {
public:
    using Chain::Chain;
    ~Chain12() {
        // VKD3D-Proton lets go of the window here, once all that was given to it is shown.
        chain_ = {};
    }

    HRESULT create(IVkSwapChainFactory& queues) {
        if (!IsWindow(window_)) return DXGI_ERROR_INVALID_CALL;
        sizeFromWindow(desc_);
        // As our chain for Direct3D 11 does: also a game that does not want to wait for the screen is shown at
        // its pace, as more frames than it shows are never seen and only make the phone hot. What the player
        // chose for the number of frames is the driver's to see to, for both alike.
        tell("VKD3D_SWAPCHAIN_PRESENT_MODE", "FIFO");
        // Two: one frame waits for the screen while the game makes the next. Else what VKD3D-Proton does.
        if (shortQueue()) tell("VKD3D_SWAPCHAIN_LATENCY_FRAMES", "2");
        Surfaces surfaces(window_);
        Com<IVkSwapChain> made;
        HRESULT hr = queues.CreateSwapChain(&surfaces, &desc_, made.put());
        if (FAILED(hr)) return hr;
        hr = made->QueryInterface(IID_VkSwapChain1, reinterpret_cast<void**>(chain_.put()));
        if (FAILED(hr)) return hr;
        said_ = period_ = 1'000'000 / screenRate();
        if (!meter::rate) meter::rate = (1'000'000 + said_ / 2) / said_;
        if (!fullscreen_.Windowed) SetFullscreenState(TRUE, nullptr);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** out) override { return chain_->GetDevice(iid, out); }

    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override {
        if (interval > 4) return DXGI_ERROR_INVALID_CALL;
        // A frame may be torn only where the chain was made for it and nothing waits for the screen.
        if (flags & DXGI_PRESENT_ALLOW_TEARING && (interval || !(desc_.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)))
            return DXGI_ERROR_INVALID_CALL;
        if (flags & DXGI_PRESENT_TEST) return chain_->Present(interval, flags, nullptr);
        meter::frame(desc_.Width, desc_.Height);
        live::drawn();
        if (const int64_t kept = limit_.wait(sinceStart(), live::now().fps)) {
            const meter::Span span(meter::Paced);
            rest(kept);
        }
        if (const int64_t kept = pace_.show(sinceStart(), period_, interval, 0)) {
            const meter::Span span(meter::Paced);
            rest(kept);
        }
        UINT64 number = 0;
        chain_->GetLastPresentCount(&number);
        begun_[++number % std::size(begun_)] = begin_;
        HRESULT hr;
        {
            // It waits here when the frames before are not yet shown.
            const meter::Span span(meter::Behind);
            hr = chain_->Present(interval, flags, nullptr);
        }
        if (hr != S_OK) meter::unseen = true;
        if (FAILED(hr)) return hr;
        look();
        if (const int64_t held = pace_.hold(sinceStart())) {
            const meter::Span span(meter::Held);
            rest(held);
        }
        begin_ = meter::now();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID iid, void** out) override { return chain_->GetImage(index, iid, out); }

    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) override {
        return ResizeBuffers1(count, width, height, format, flags, nullptr, nullptr);
    }

    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* nodes,
                                             IUnknown* const* queues) override {
        // These two are settled when a chain is made.
        constexpr UINT SETTLED = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        if ((flags ^ desc_.Flags) & SETTLED) return DXGI_ERROR_INVALID_CALL;
        DXGI_SWAP_CHAIN_DESC1 desc = desc_;
        if (count) desc.BufferCount = count;
        if (format != DXGI_FORMAT_UNKNOWN) desc.Format = format;
        desc.Width = width;
        desc.Height = height;
        desc.Flags = flags;
        sizeFromWindow(desc);
        const HRESULT hr = chain_->ChangeProperties(&desc, nodes, queues);
        if (SUCCEEDED(hr)) desc_ = desc;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* out) override {
        if (!out) return E_INVALIDARG;
        VkFrameTimes times = {};
        chain_->GetFrameStatistics(&times);
        *out = {};
        out->PresentCount = out->PresentRefreshCount = out->SyncRefreshCount = UINT(times.count);
        out->SyncQPCTime.QuadPart = LONGLONG(times.time);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* out) override {
        UINT64 count = 0;
        chain_->GetLastPresentCount(&count);
        *out = UINT(count);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override { return chain_->SetFrameLatency(latency); }
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* out) override {
        if (!(desc_.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)) return DXGI_ERROR_INVALID_CALL;
        *out = chain_->GetFrameLatency();
        return S_OK;
    }
    // Null without the flag for it. The game closes what it is given.
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override { return chain_->GetFrameLatencyEvent(); }
    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override { return chain_->GetImageIndex(); }

    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space, UINT* out) override {
        if (!out) return E_INVALIDARG;
        *out = chain_->CheckColorSpaceSupport(space);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) override { return chain_->SetColorSpace(space); }
    HRESULT STDMETHODCALLTYPE SetHDRMetaData(DXGI_HDR_METADATA_TYPE type, UINT size, void* data) override {
        VkHdr hdr = {};
        hdr.type = type;
        if (type == DXGI_HDR_METADATA_TYPE_HDR10) {
            if (size != sizeof hdr.hdr10 || !data) return E_INVALIDARG;
            hdr.hdr10 = *static_cast<DXGI_HDR_METADATA_HDR10*>(data);
        }
        return chain_->SetHDRMetaData(&hdr);
    }

private:
    // What became of the frames that are done with: when they were seen tells how fast the screen really is,
    // and how long it took from the game's beginning with one until then.
    void look() {
        VkFrameTimes times = {};
        chain_->GetFrameStatistics(&times);
        if (times.count <= seen_.count) return;
        if (times.count == seen_.count + 1 && seen_.time) rhythm_.seen(meter::micros(LONGLONG(times.time - seen_.time)));
        seen_ = times;
        period_ = rhythm_.period(said_);
        meter::rate = (1'000'000 + period_ / 2) / period_;
        UINT64 last = 0;
        chain_->GetLastPresentCount(&last);
        const LONGLONG begun = begun_[times.count % std::size(begun_)];
        if (begun && last - times.count < std::size(begun_))
            meter::count(meter::Answer, uint32_t(std::clamp<int64_t>(meter::micros(LONGLONG(times.time) - begun), 0, 1'000'000)));
    }

    Com<IVkSwapChain1> chain_;
    Pace pace_;
    live::Limiter limit_;
    Rhythm rhythm_;
    VkFrameTimes seen_ = {};
    uint32_t said_ = 16667, period_ = 16667;  // for how long the screen shows a picture: what Windows says, and what is seen
    LONGLONG begin_ = 0;  // when the game got back the frame it is at now
    LONGLONG begun_[DXGI_MAX_SWAP_CHAIN_BUFFERS] = {};
};

}  // namespace

HRESULT makeSwapChain12(IUnknown* device, IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc,
                        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGISwapChain1** out) {
    Com<IVkSwapChainFactory> queues;
    if (FAILED(device->QueryInterface(IID_VkSwapChainFactory, reinterpret_cast<void**>(queues.put())))) return DXGI_ERROR_UNSUPPORTED;
    Com<Chain12> made = new Chain12(factory, window, desc, fullscreen);
    const HRESULT hr = made->create(*queues.get());
    if (SUCCEEDED(hr)) *out = made.take();
    else log("no pictures of Direct3D 12 can be shown: %08lx", static_cast<unsigned long>(hr));
    return hr;
}

}  // namespace gd
