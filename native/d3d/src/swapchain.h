// Shows what a game has drawn in its window.
#pragma once
#include "context.h"
#include "pace.h"

namespace gd {

// The part of a swap chain that belongs to the recording thread.
class Presenter {
public:
    Presenter(Gpu& gpu, HWND window);
    ~Presenter();
    bool ready() const { return surface_; }
    // Whether the screen has the same kind of picture, but with the bytes in the other order. Any thread.
    bool turns(VkFormat picture) const;

    // [resolved] is where a picture with several samples goes on its way, else null.
    // [interval]: for how many pictures of the screen the game wants it to be seen.
    void present(Renderer& r, Image& picture, Image* resolved, UINT interval, Pace::Frame frame);
    void destroy();

    HANDLE frameDone = nullptr;  // a semaphore the game waits on before it begins a frame
    // In microseconds, any thread: for how long the screen shows a picture, how long the chip needs for a
    // frame, how long the game has at least waited in each of the last ones, and how long it takes itself.
    std::atomic<uint32_t> period = 16667, busy = 0, slack = 0, game = 0;
    std::atomic<uint32_t> said = 16667;  // what Windows says of the first of these

    // The frames that were taken since it was asked last. Any thread.
    std::vector<Pace::Frame> taken();

private:
    bool create(const Format& picture);
    void drop();
    // Now and then finds out for some frames when they are seen, on a thread of its own as it has to wait for them.
    static DWORD WINAPI watch(void* self);
    // Has how many frames there are a second ready to be copied into the picture. False when not.
    bool drawRate(VkBuffer& from, VkBufferImageCopy& copy);

    Gpu& gpu_;
    HWND window_;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR chain_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkExtent2D size_ = {};
    bool stale_ = false, brighter_ = false;
    bool bothLights_ = false;  // whether the pictures must be drawn into with light counted either way
    uint32_t copied_ = 0, turnAfter_ = 300;  // frames since the game last copied the picture, and after how many it is taken to be over
    std::vector<Renderer::Shown> images_;
    std::vector<VkSemaphore> drawn_;
    struct Acquire {
        VkSemaphore semaphore;
        uint64_t submission;
    };
    std::deque<Acquire> acquires_;
    uint64_t previous_ = 0;
    int64_t previousBegun_ = 0;
    Mutex takenLock_;
    std::vector<Pace::Frame> taken_;

    static constexpr uint32_t WATCHED = 25, WATCH_EVERY = 500;
    uint64_t number_ = 0;  // of the frame shown last
    HANDLE watcher_ = nullptr, watchNow_ = nullptr;
    Mutex watching_;  // held while frames are watched
    std::atomic<uint64_t> watchFrom_ = 0;
    std::atomic<bool> watchNoMore_ = false, watcherLeaves_ = false;
    Rhythm rhythm_;

    bool showRate_ = false;
    uint32_t frames_ = 0, rate_ = 0;
    ULONGLONG since_ = 0;
};

class SwapChain final : public IDXGISwapChain4 {
public:
    SwapChain(Device& device, IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen);
    ~SwapChain();
    HRESULT create();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return answer<IDXGISwapChain4, IDXGISwapChain3, IDXGISwapChain2, IDXGISwapChain1, IDXGISwapChain, IDXGIDeviceSubObject, IDXGIObject>(this, iid, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return private_.set(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* object) override { return private_.set(guid, object); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return private_.get(guid, size, data); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override { return factory_->QueryInterface(iid, out); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** out) override { return device_->QueryInterface(iid, out); }

    HRESULT STDMETHODCALLTYPE Present(UINT interval, UINT flags) override;
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT index, REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE SetFullscreenState(WINBOOL fullscreen, IDXGIOutput* target) override;
    HRESULT STDMETHODCALLTYPE GetFullscreenState(WINBOOL* fullscreen, IDXGIOutput** target) override;
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* out) override;
    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) override;
    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* mode) override;
    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** out) override;
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* out) override;
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* out) override {
        *out = count_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* out) override {
        *out = desc_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* out) override {
        *out = fullscreen_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* out) override {
        *out = window_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID, void**) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE Present1(UINT interval, UINT flags, const DXGI_PRESENT_PARAMETERS*) override { return Present(interval, flags); }
    WINBOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override { return FALSE; }
    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** out) override {
        *out = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* color) override {
        background_ = *color;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* out) override {
        *out = background_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* out) override {
        *out = DXGI_MODE_ROTATION_IDENTITY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSourceSize(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetSourceSize(UINT* width, UINT* height) override {
        *width = desc_.Width;
        *height = desc_.Height;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override;
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* out) override {
        *out = latency_;
        return S_OK;
    }
    HANDLE STDMETHODCALLTYPE GetFrameLatencyWaitableObject() override;
    HRESULT STDMETHODCALLTYPE SetMatrixTransform(const DXGI_MATRIX_3X2_F*) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE GetMatrixTransform(DXGI_MATRIX_3X2_F*) override { return DXGI_ERROR_INVALID_CALL; }
    UINT STDMETHODCALLTYPE GetCurrentBackBufferIndex() override { return desc_.SwapEffect >= DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL ? count_ % desc_.BufferCount : 0; }
    HRESULT STDMETHODCALLTYPE CheckColorSpaceSupport(DXGI_COLOR_SPACE_TYPE space, UINT* out) override {
        *out = space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT : 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetColorSpace1(DXGI_COLOR_SPACE_TYPE space) override { return space == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? S_OK : DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE ResizeBuffers1(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT*, IUnknown* const*) override {
        return ResizeBuffers(count, width, height, format, flags);
    }
    HRESULT STDMETHODCALLTYPE SetHDRMetaData(DXGI_HDR_METADATA_TYPE, UINT, void*) override { return S_OK; }

private:
    HRESULT createPicture();
    void fillScreen(bool fill);

    std::atomic<ULONG> refs_ = 0;
    Com<Device> device_;
    Com<IDXGIFactory> factory_;
    HWND window_;
    DXGI_SWAP_CHAIN_DESC1 desc_;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen_ = {};
    PrivateData private_;
    DXGI_RGBA background_ = {};
    std::shared_ptr<Presenter> presenter_;
    Ref<Image> picture_, resolved_;
    UINT count_ = 0, latency_ = 0;
    std::deque<uint64_t> tickets_;
    Pace pace_;
    LONGLONG shownAt_ = 0;
    uint64_t asked_ = 0;  // for how long the game had waited for what it asked the chip, when it last gave a frame away
    bool filling_ = false;
    LONG style_ = 0, exStyle_ = 0;
    RECT place_ = {};
};

}  // namespace gd
