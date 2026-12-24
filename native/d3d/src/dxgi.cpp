// dxgi.dll: which graphics chip and which screens there are.
#include "com.h"
#include "log.h"
#include "ready.h"
#include "swapmaker.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>

namespace gd {
namespace {

struct Chip {
    wchar_t name[128] = L"GameDeck";
    uint32_t vendor = 0, device = 0;
    uint64_t memory = 1ull << 30;
    LUID luid = {1000, 0};
};

// Asked of the driver once: it takes a while and never changes.
const Chip& chip() {
    static const Chip known = [] {
        Chip c;
        Vk vk;
        if (!vk.loadGlobal()) return c;
        VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_3;
        const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = 2;
        info.ppEnabledExtensionNames = extensions;
        VkInstance instance = VK_NULL_HANDLE;
        if (vk.CreateInstance(&info, nullptr, &instance) != VK_SUCCESS) return c;
        if (vk.loadInstance(instance)) {
            uint32_t count = 0;
            vk.EnumeratePhysicalDevices(instance, &count, nullptr);
            std::vector<VkPhysicalDevice> devices(count);
            vk.EnumeratePhysicalDevices(instance, &count, devices.data());
            for (auto d : devices) {
                VkPhysicalDeviceVulkan11Properties p11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES};
                VkPhysicalDeviceProperties2 p = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p11};
                vk.GetPhysicalDeviceProperties2(d, &p);
                bool real = p.properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
                if (!real && c.vendor) continue;
                c.vendor = p.properties.vendorID;
                c.device = p.properties.deviceID;
                swprintf(c.name, std::size(c.name), L"%hs", p.properties.deviceName);
                if (p11.deviceLUIDValid) memcpy(&c.luid, p11.deviceLUID, sizeof c.luid);
                VkPhysicalDeviceMemoryProperties2 m = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
                vk.GetPhysicalDeviceMemoryProperties2(d, &m);
                c.memory = 0;
                for (uint32_t i = 0; i < m.memoryProperties.memoryHeapCount; i++)
                    if (m.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                        c.memory = std::max<uint64_t>(c.memory, m.memoryProperties.memoryHeaps[i].size);
                if (real) break;
            }
            vk.DestroyInstance(instance, nullptr);
        }
        return c;
    }();
    return known;
}

// A phone has one memory for everything; half of it for pictures leaves room for the game itself.
uint64_t videoMemory() {
    uint64_t half = chip().memory / 2;
    return sizeof(void*) == 4 ? std::min<uint64_t>(half, 2ull << 30) : half;
}

template <class Interface>
class Object : public Interface {
public:
    virtual ~Object() = default;
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return private_.set(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* object) override { return private_.set(guid, object); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return private_.get(guid, size, data); }

private:
    std::atomic<ULONG> refs_ = 0;
    PrivateData private_;
};

// ================ A screen ================

class Output final : public Object<IDXGIOutput6> {
public:
    Output(IDXGIAdapter* adapter, HMONITOR monitor) : adapter_(adapter), monitor_(monitor) {
        info_.cbSize = sizeof info_;
        GetMonitorInfoW(monitor, &info_);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return answer<IDXGIOutput6, IDXGIOutput5, IDXGIOutput4, IDXGIOutput3, IDXGIOutput2, IDXGIOutput1, IDXGIOutput, IDXGIObject>(this, iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override { return adapter_->QueryInterface(iid, out); }

    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_OUTPUT_DESC* out) override {
        if (!out) return E_INVALIDARG;
        *out = {};
        memcpy(out->DeviceName, info_.szDevice, sizeof out->DeviceName);
        out->DesktopCoordinates = info_.rcMonitor;
        out->AttachedToDesktop = TRUE;
        out->Rotation = DXGI_MODE_ROTATION_IDENTITY;
        out->Monitor = monitor_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_OUTPUT_DESC1* out) override {
        if (!out) return E_INVALIDARG;
        DXGI_OUTPUT_DESC d;
        GetDesc(&d);
        *out = {};
        memcpy(out->DeviceName, d.DeviceName, sizeof d.DeviceName);
        out->DesktopCoordinates = d.DesktopCoordinates;
        out->AttachedToDesktop = TRUE;
        out->Rotation = d.Rotation;
        out->Monitor = monitor_;
        out->BitsPerColor = 8;
        out->ColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        out->RedPrimary[0] = 0.640f, out->RedPrimary[1] = 0.330f;
        out->GreenPrimary[0] = 0.300f, out->GreenPrimary[1] = 0.600f;
        out->BluePrimary[0] = 0.150f, out->BluePrimary[1] = 0.060f;
        out->WhitePoint[0] = 0.3127f, out->WhitePoint[1] = 0.3290f;
        out->MinLuminance = 0.01f;
        out->MaxLuminance = out->MaxFullFrameLuminance = 270;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDisplayModeList(DXGI_FORMAT format, UINT flags, UINT* count, DXGI_MODE_DESC* out) override {
        if (!count) return DXGI_ERROR_INVALID_CALL;
        auto all = modes(format, flags);
        if (!out) {
            *count = UINT(all.size());
            return S_OK;
        }
        UINT room = *count;
        *count = std::min(room, UINT(all.size()));
        for (UINT i = 0; i < *count; i++) out[i] = {all[i].Width, all[i].Height, all[i].RefreshRate, all[i].Format, all[i].ScanlineOrdering, all[i].Scaling};
        return room < all.size() ? DXGI_ERROR_MORE_DATA : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayModeList1(DXGI_FORMAT format, UINT flags, UINT* count, DXGI_MODE_DESC1* out) override {
        if (!count) return DXGI_ERROR_INVALID_CALL;
        auto all = modes(format, flags);
        if (!out) {
            *count = UINT(all.size());
            return S_OK;
        }
        UINT room = *count;
        *count = std::min(room, UINT(all.size()));
        std::copy_n(all.begin(), *count, out);
        return room < all.size() ? DXGI_ERROR_MORE_DATA : S_OK;
    }
    HRESULT STDMETHODCALLTYPE FindClosestMatchingMode(const DXGI_MODE_DESC* mode, DXGI_MODE_DESC* out, IUnknown* device) override {
        if (!mode || !out) return DXGI_ERROR_INVALID_CALL;
        DXGI_MODE_DESC1 from = {mode->Width, mode->Height, mode->RefreshRate, mode->Format, mode->ScanlineOrdering, mode->Scaling, FALSE}, to;
        HRESULT hr = FindClosestMatchingMode1(&from, &to, device);
        if (SUCCEEDED(hr)) *out = {to.Width, to.Height, to.RefreshRate, to.Format, to.ScanlineOrdering, to.Scaling};
        return hr;
    }
    HRESULT STDMETHODCALLTYPE FindClosestMatchingMode1(const DXGI_MODE_DESC1* mode, DXGI_MODE_DESC1* out, IUnknown* device) override {
        if (!mode || !out || (mode->Format == DXGI_FORMAT_UNKNOWN && !device)) return DXGI_ERROR_INVALID_CALL;
        auto all = modes(mode->Format == DXGI_FORMAT_UNKNOWN ? DXGI_FORMAT_R8G8B8A8_UNORM : mode->Format, DXGI_ENUM_MODES_SCALING);
        if (all.empty()) return DXGI_ERROR_NOT_FOUND;
        int64_t width = mode->Width ? mode->Width : info_.rcMonitor.right - info_.rcMonitor.left;
        int64_t height = mode->Height ? mode->Height : info_.rcMonitor.bottom - info_.rcMonitor.top;
        double rate = mode->RefreshRate.Numerator && mode->RefreshRate.Denominator ? double(mode->RefreshRate.Numerator) / mode->RefreshRate.Denominator : 0;
        auto away = [&](const DXGI_MODE_DESC1& m) {
            double size = double(std::llabs(m.Width - width) + std::llabs(m.Height - height)) * 1000;
            return size + (rate ? std::abs(double(m.RefreshRate.Numerator) / m.RefreshRate.Denominator - rate) : 0);
        };
        *out = *std::min_element(all.begin(), all.end(), [&](auto& a, auto& b) { return away(a) < away(b); });
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE WaitForVBlank() override {
        DEVMODEW mode = current();
        Sleep(1000 / (mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE TakeOwnership(IUnknown*, WINBOOL) override { return S_OK; }
    void STDMETHODCALLTYPE ReleaseOwnership() override {}
    HRESULT STDMETHODCALLTYPE GetGammaControlCapabilities(DXGI_GAMMA_CONTROL_CAPABILITIES* out) override {
        *out = {};
        out->MaxConvertedValue = 1;
        out->NumGammaControlPoints = 1024;
        for (UINT i = 0; i < 1024; i++) out->ControlPointPositions[i] = float(i) / 1023;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetGammaControl(const DXGI_GAMMA_CONTROL*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetGammaControl(DXGI_GAMMA_CONTROL* out) override {
        out->Scale = {1, 1, 1};
        out->Offset = {0, 0, 0};
        for (UINT i = 0; i < 1025; i++) out->GammaCurve[i] = {float(i) / 1024, float(i) / 1024, float(i) / 1024};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDisplaySurface(IDXGISurface*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetDisplaySurfaceData(IDXGISurface*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetDisplaySurfaceData1(IDXGIResource*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DuplicateOutput(IUnknown*, IDXGIOutputDuplication**) override { return DXGI_ERROR_UNSUPPORTED; }
    WINBOOL STDMETHODCALLTYPE SupportsOverlays() override { return FALSE; }
    HRESULT STDMETHODCALLTYPE CheckOverlaySupport(DXGI_FORMAT, IUnknown*, UINT* out) override {
        *out = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CheckOverlayColorSpaceSupport(DXGI_FORMAT, DXGI_COLOR_SPACE_TYPE, IUnknown*, UINT* out) override {
        *out = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DuplicateOutput1(IUnknown*, UINT, UINT, const DXGI_FORMAT*, IDXGIOutputDuplication**) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE CheckHardwareCompositionSupport(UINT* out) override {
        *out = 0;
        return S_OK;
    }

private:
    DEVMODEW current() {
        DEVMODEW mode = {};
        mode.dmSize = sizeof mode;
        EnumDisplaySettingsW(info_.szDevice, ENUM_CURRENT_SETTINGS, &mode);
        return mode;
    }
    std::vector<DXGI_MODE_DESC1> modes(DXGI_FORMAT format, UINT) {
        std::vector<DXGI_MODE_DESC1> all;
        switch (format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R16G16B16A16_FLOAT: break;
        default: return all;
        }
        auto add = [&](const DEVMODEW& m) {
            if (m.dmBitsPerPel != 32) return;
            UINT rate = m.dmDisplayFrequency > 1 ? m.dmDisplayFrequency : 60;
            for (auto& known : all)
                if (known.Width == m.dmPelsWidth && known.Height == m.dmPelsHeight && known.RefreshRate.Numerator == rate) return;
            all.push_back({m.dmPelsWidth, m.dmPelsHeight, {rate, 1}, format, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE, DXGI_MODE_SCALING_UNSPECIFIED, FALSE});
        };
        DEVMODEW mode = {};
        mode.dmSize = sizeof mode;
        for (DWORD i = 0; EnumDisplaySettingsW(info_.szDevice, i, &mode); i++) add(mode);
        add(current());
        std::sort(all.begin(), all.end(), [](auto& a, auto& b) {
            return a.Width != b.Width ? a.Width < b.Width : a.Height != b.Height ? a.Height < b.Height : a.RefreshRate.Numerator < b.RefreshRate.Numerator;
        });
        return all;
    }

    Com<IDXGIAdapter> adapter_;
    HMONITOR monitor_;
    MONITORINFOEXW info_ = {};
};

// ================ The chip ================

class Adapter final : public Object<IDXGIAdapter4> {
public:
    explicit Adapter(IDXGIFactory* factory) : factory_(factory) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return answer<IDXGIAdapter4, IDXGIAdapter3, IDXGIAdapter2, IDXGIAdapter1, IDXGIAdapter, IDXGIObject>(this, iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override { return factory_->QueryInterface(iid, out); }

    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT index, IDXGIOutput** out) override {
        if (!out) return DXGI_ERROR_INVALID_CALL;
        *out = nullptr;
        std::vector<HMONITOR> monitors;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM to) WINAPI -> WINBOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(to)->push_back(m);
            return TRUE;
        }, LPARAM(&monitors));
        // The main screen first.
        std::stable_partition(monitors.begin(), monitors.end(), [](HMONITOR m) {
            MONITORINFO info = {};
            info.cbSize = sizeof info;
            return GetMonitorInfoW(m, &info) && (info.dwFlags & MONITORINFOF_PRIMARY);
        });
        if (index >= monitors.size()) return DXGI_ERROR_NOT_FOUND;
        *out = referenced<IDXGIOutput>(new Output(this, monitors[index]));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc3(DXGI_ADAPTER_DESC3* out) override {
        if (!out) return E_INVALIDARG;
        auto& c = chip();
        *out = {};
        wcsncpy(out->Description, c.name, std::size(out->Description) - 1);
        out->VendorId = c.vendor;
        out->DeviceId = c.device;
        out->DedicatedVideoMemory = SIZE_T(videoMemory());
        out->SharedSystemMemory = SIZE_T(videoMemory());
        out->AdapterLuid = c.luid;
        out->GraphicsPreemptionGranularity = DXGI_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
        out->ComputePreemptionGranularity = DXGI_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDesc2(DXGI_ADAPTER_DESC2* out) override { return shorter(out); }
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_ADAPTER_DESC1* out) override { return shorter(out); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_ADAPTER_DESC* out) override { return shorter(out); }
    HRESULT STDMETHODCALLTYPE CheckInterfaceSupport(REFGUID guid, LARGE_INTEGER* version) override {
        if (guid != __uuidof(IDXGIDevice) && guid != __uuidof(ID3D11Device)) {
            // Asked with the interfaces of Direct3D 10 and its .1.
            if (guid.Data1 != 0x9b7e4c0f && guid.Data1 != 0x9b7e4c8f) return DXGI_ERROR_UNSUPPORTED;
        }
        if (version) version->QuadPart = ~0ll;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RegisterHardwareContentProtectionTeardownStatusEvent(HANDLE, DWORD* cookie) override { return given(cookie); }
    void STDMETHODCALLTYPE UnregisterHardwareContentProtectionTeardownStatus(DWORD) override {}
    HRESULT STDMETHODCALLTYPE QueryVideoMemoryInfo(UINT node, DXGI_MEMORY_SEGMENT_GROUP group, DXGI_QUERY_VIDEO_MEMORY_INFO* out) override {
        if (node || !out) return E_INVALIDARG;
        *out = {};
        if (group != DXGI_MEMORY_SEGMENT_GROUP_LOCAL) return S_OK;
        out->Budget = videoMemory();
        out->AvailableForReservation = out->Budget / 2;
        if (HMODULE d3d = GetModuleHandleA("d3d11.dll"))
            if (auto used = reinterpret_cast<UINT64(WINAPI*)()>(reinterpret_cast<void*>(GetProcAddress(d3d, "GameDeckVideoMemory")))) out->CurrentUsage = used();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVideoMemoryReservation(UINT, DXGI_MEMORY_SEGMENT_GROUP, UINT64) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE RegisterVideoMemoryBudgetChangeNotificationEvent(HANDLE, DWORD* cookie) override { return given(cookie); }
    void STDMETHODCALLTYPE UnregisterVideoMemoryBudgetChangeNotification(DWORD) override {}

private:
    static HRESULT given(DWORD* cookie) {
        if (cookie) *cookie = 1;
        return S_OK;
    }
    // The older descriptions are the beginning of the newest.
    template <class Desc>
    HRESULT shorter(Desc* out) {
        if (!out) return E_INVALIDARG;
        DXGI_ADAPTER_DESC3 all;
        GetDesc3(&all);
        memcpy(out, &all, sizeof *out);
        return S_OK;
    }

    Com<IDXGIFactory> factory_;
};

// ================ Where it begins ================

class Factory final : public Object<IDXGIFactory7> {
public:
    explicit Factory(UINT flags) : flags_(flags) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return answer<IDXGIFactory7, IDXGIFactory6, IDXGIFactory5, IDXGIFactory4, IDXGIFactory3, IDXGIFactory2, IDXGIFactory1, IDXGIFactory, IDXGIObject>(this, iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID, void** out) override {
        if (out) *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE EnumAdapters(UINT index, IDXGIAdapter** out) override { return adapter(index, __uuidof(IDXGIAdapter), reinterpret_cast<void**>(out)); }
    HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT index, IDXGIAdapter1** out) override { return adapter(index, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(out)); }
    HRESULT STDMETHODCALLTYPE EnumAdapterByLuid(LUID luid, REFIID iid, void** out) override {
        return luid.LowPart == chip().luid.LowPart && luid.HighPart == chip().luid.HighPart ? adapter(0, iid, out) : DXGI_ERROR_NOT_FOUND;
    }
    HRESULT STDMETHODCALLTYPE EnumWarpAdapter(REFIID iid, void** out) override { return adapter(0, iid, out); }
    HRESULT STDMETHODCALLTYPE EnumAdapterByGpuPreference(UINT index, DXGI_GPU_PREFERENCE, REFIID iid, void** out) override { return adapter(index, iid, out); }
    HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE, IDXGIAdapter**) override { return DXGI_ERROR_UNSUPPORTED; }
    WINBOOL STDMETHODCALLTYPE IsCurrent() override { return TRUE; }
    UINT STDMETHODCALLTYPE GetCreationFlags() override { return flags_; }

    HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND window, UINT) override {
        window_ = window;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND* out) override {
        *out = window_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown* device, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out) override {
        if (!d || !out) return DXGI_ERROR_INVALID_CALL;
        *out = nullptr;
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = d->BufferDesc.Width;
        desc.Height = d->BufferDesc.Height;
        desc.Format = d->BufferDesc.Format;
        desc.SampleDesc = d->SampleDesc;
        desc.BufferUsage = d->BufferUsage;
        desc.BufferCount = d->BufferCount;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = d->SwapEffect;
        desc.Flags = d->Flags;
        DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen = {d->BufferDesc.RefreshRate, d->BufferDesc.ScanlineOrdering, d->BufferDesc.Scaling, d->Windowed};
        IDXGISwapChain1* made = nullptr;
        HRESULT hr = CreateSwapChainForHwnd(device, d->OutputWindow, &desc, &fullscreen, nullptr, &made);
        *out = made;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
                                                     IDXGIOutput* output, IDXGISwapChain1** out) override {
        if (!device || !desc || !out) return DXGI_ERROR_INVALID_CALL;
        *out = nullptr;
        Com<ISwapChainMaker> maker;
        if (FAILED(device->QueryInterface(IID_SwapChainMaker, reinterpret_cast<void**>(maker.put())))) {
            // Direct3D 12 and 10 are still ready-made ones, which show pictures by themselves.
            auto make = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(ready("dxgi.dll", "CreateDXGIFactory1"));
            Com<IDXGIFactory2> other;
            if (!make || FAILED(make(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(other.put())))) return DXGI_ERROR_UNSUPPORTED;
            return other->CreateSwapChainForHwnd(device, window, desc, fullscreen, nullptr, out);
        }
        return maker->MakeSwapChain(this, window, desc, fullscreen, output, out);
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**) override { return DXGI_ERROR_UNSUPPORTED; }

    WINBOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override { return FALSE; }
    HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE, LUID*) override { return DXGI_ERROR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND, UINT, DWORD* cookie) override { return given(cookie); }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE, DWORD* cookie) override { return given(cookie); }
    void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD) override {}
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND, UINT, DWORD* cookie) override { return given(cookie); }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE, DWORD* cookie) override { return given(cookie); }
    void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD) override {}
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(DXGI_FEATURE feature, void* data, UINT size) override {
        if (feature != DXGI_FEATURE_PRESENT_ALLOW_TEARING || size != sizeof(WINBOOL) || !data) return DXGI_ERROR_INVALID_CALL;
        *static_cast<WINBOOL*>(data) = TRUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RegisterAdaptersChangedEvent(HANDLE, DWORD* cookie) override { return given(cookie); }
    HRESULT STDMETHODCALLTYPE UnregisterAdaptersChangedEvent(DWORD) override { return S_OK; }

private:
    static HRESULT given(DWORD* cookie) {
        if (cookie) *cookie = 1;
        return S_OK;
    }
    HRESULT adapter(UINT index, REFIID iid, void** out) {
        if (!out) return DXGI_ERROR_INVALID_CALL;
        *out = nullptr;
        if (index) return DXGI_ERROR_NOT_FOUND;
        Com<Adapter> made = new Adapter(this);
        return made->QueryInterface(iid, out);
    }

    UINT flags_;
    HWND window_ = nullptr;
};

}  // namespace
}  // namespace gd

using namespace gd;

extern "C" HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID iid, void** out) {
    if (!out) return DXGI_ERROR_INVALID_CALL;
    if (forSteam())
        if (auto make = reinterpret_cast<HRESULT(WINAPI*)(UINT, REFIID, void**)>(ready("dxgi.dll", "CreateDXGIFactory2"))) return make(flags, iid, out);
    Com<Factory> made = new Factory(flags);
    return made->QueryInterface(iid, out);
}
extern "C" HRESULT WINAPI CreateDXGIFactory1(REFIID iid, void** out) { return CreateDXGIFactory2(0, iid, out); }
extern "C" HRESULT WINAPI CreateDXGIFactory(REFIID iid, void** out) { return CreateDXGIFactory2(0, iid, out); }
extern "C" HRESULT WINAPI DXGIGetDebugInterface1(UINT, REFIID, void** out) {
    if (out) *out = nullptr;
    return E_NOINTERFACE;
}
extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport() { return S_OK; }
