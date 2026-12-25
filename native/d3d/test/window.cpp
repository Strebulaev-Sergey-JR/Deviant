// Windows, screens and what a game asks before it begins.
#include "check.h"

static HWND makeWindow(int width, int height) {
    WNDCLASSA c = {};
    c.lpfnWndProc = DefWindowProcA;
    c.hInstance = GetModuleHandleA(nullptr);
    c.lpszClassName = "test";
    RegisterClassA(&c);
    RECT r = {0, 0, width, height};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowA("test", "test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, r.right - r.left, r.bottom - r.top, nullptr, nullptr, c.hInstance, nullptr);
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    return w;
}

TEST(adapters_and_screens) {
    P<IDXGIDevice> dxgi;
    P<IDXGIAdapter> adapter;
    P<IDXGIFactory1> factory;
    P<IDXGIOutput> output;
    OK(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi)));
    OK(dxgi->GetAdapter(&adapter));
    OK(adapter->GetParent(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)));
    DXGI_ADAPTER_DESC d;
    OK(adapter->GetDesc(&d));
    printf("  %ls, %04x:%04x, %llu MB\n", d.Description, d.VendorId, d.DeviceId, static_cast<unsigned long long>(d.DedicatedVideoMemory >> 20));
    CHECK(d.DedicatedVideoMemory);
    OK(adapter->EnumOutputs(0, &output));
    UINT count = 0;
    OK(output->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, 0, &count, nullptr));
    CHECK(count > 0);
    std::vector<DXGI_MODE_DESC> modes(count);
    OK(output->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM, 0, &count, modes.data()));
    DXGI_MODE_DESC want = modes[0], found;
    OK(output->FindClosestMatchingMode(&want, &found, nullptr));
    CHECK(found.Width == want.Width && found.Height == want.Height);
    P<IDXGIAdapter1> none;
    CHECK(factory->EnumAdapters1(9, &none) == DXGI_ERROR_NOT_FOUND);
}

TEST(formats) {
    UINT s = 0;
    OK(device->CheckFormatSupport(DXGI_FORMAT_R8G8B8A8_UNORM, &s));
    UINT needed = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE | D3D11_FORMAT_SUPPORT_BLENDABLE | D3D11_FORMAT_SUPPORT_DISPLAY;
    CHECK((s & needed) == needed);
    OK(device->CheckFormatSupport(DXGI_FORMAT_D24_UNORM_S8_UINT, &s));
    CHECK(s & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL);
    OK(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &s));
    CHECK(s >= 1);
}

static void present(DXGI_SWAP_EFFECT effect, UINT buffers, DXGI_FORMAT format, UINT samples) {
    HWND window = makeWindow(320, 200);
    P<IDXGIDevice> dxgi;
    P<IDXGIAdapter> adapter;
    P<IDXGIFactory> factory;
    OK(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi)));
    OK(dxgi->GetAdapter(&adapter));
    OK(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory)));
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferDesc.Format = format;
    d.SampleDesc.Count = samples;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = buffers;
    d.OutputWindow = window;
    d.Windowed = TRUE;
    d.SwapEffect = effect;
    P<IDXGISwapChain> chain;
    OK(factory->CreateSwapChain(device, &d, &chain));
    for (int round = 0; round < 2; round++) {
        P<ID3D11Texture2D> back;
        P<ID3D11RenderTargetView> view;
        OK(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)));
        D3D11_TEXTURE2D_DESC td;
        back->GetDesc(&td);
        CHECK(td.Width == (round ? 200u : 320u) && td.Height == (round ? 100u : 200u));
        OK(device->CreateRenderTargetView(back, nullptr, &view));
        for (int i = 0; i < 6; i++) {
            float color[] = {i / 6.f, 1, 0, 1};
            context->ClearRenderTargetView(view, color);
            OK(chain->Present(i % 2, 0));
        }
        if (samples == 1) {
            float color[] = {1, 1, 1, 1};
            context->ClearRenderTargetView(view, color);
            PIXEL(look(back), 9, 9, 255, 255, 255, 255);
        }
        view = {};
        back = {};
        if (!round) {
            SetWindowPos(window, nullptr, 0, 0, 240, 160, SWP_NOMOVE | SWP_NOZORDER);
            OK(chain->ResizeBuffers(0, 200, 100, DXGI_FORMAT_UNKNOWN, 0));
        }
    }
    OK(chain->SetFullscreenState(TRUE, nullptr));
    OK(chain->Present(0, 0));
    BOOL whole = FALSE;
    OK(chain->GetFullscreenState(&whole, nullptr));
    CHECK(whole);
    OK(chain->SetFullscreenState(FALSE, nullptr));
    chain = {};
    DestroyWindow(window);
}

TEST(shown_the_old_way) { present(DXGI_SWAP_EFFECT_DISCARD, 1, DXGI_FORMAT_R8G8B8A8_UNORM, 1); }
TEST(shown_the_new_way) { present(DXGI_SWAP_EFFECT_FLIP_DISCARD, 2, DXGI_FORMAT_B8G8R8A8_UNORM, 1); }
TEST(shown_brighter) { present(DXGI_SWAP_EFFECT_DISCARD, 1, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 1); }
TEST(shown_from_samples) { present(DXGI_SWAP_EFFECT_DISCARD, 1, DXGI_FORMAT_R8G8B8A8_UNORM, 4); }

// A game that is quicker than the chip: it is held back, but the chip never waits for it.
static void inTime(bool shown) {
    HWND window = makeWindow(320, 200);
    P<IDXGIDevice> dxgi;
    P<IDXGIAdapter> adapter;
    P<IDXGIFactory> factory;
    OK(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi)));
    OK(dxgi->GetAdapter(&adapter));
    OK(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory)));
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferDesc.Width = 320;
    d.BufferDesc.Height = 200;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 1;
    d.OutputWindow = window;
    d.Windowed = TRUE;
    P<IDXGISwapChain> chain;
    OK(factory->CreateSwapChain(device, &d, &chain));
    if (!shown) DestroyWindow(window);
    auto work = computeShader(R"(
        RWStructuredBuffer<uint> o : register(u0);
        [numthreads(64, 1, 1)] void cs(uint3 id : SV_DispatchThreadID) {
            uint x = id.x + 1;
            for (uint i = 0; i < 700; i++) x = x * 1664525 + (x >> 7) + i;
            o[id.x] = x;
        })");
    std::vector<uint32_t> zeros(65536);
    auto out = buffer(zeros, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED);
    P<ID3D11UnorderedAccessView> view;
    OK(device->CreateUnorderedAccessView(out, nullptr, &view));
    ID3D11UnorderedAccessView* views[] = {view};
    LARGE_INTEGER second, from, to;
    QueryPerformanceFrequency(&second);
    D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
    P<ID3D11Query> drawn[2];
    for (auto& query : drawn) OK(device->CreateQuery(&q, &query));
    double times[6] = {}, behind = 1000;
    for (double& time : times) {
        QueryPerformanceCounter(&from);
        for (int i = 0; i < 40; i++) {
            context->CSSetShader(work, nullptr, 0);
            context->CSSetUnorderedAccessViews(0, 1, views, nullptr);
            context->Dispatch(1024, 1, 1);
            context->End(drawn[i % 2]);
            OK(chain->Present(0, 0));
        }
        QueryPerformanceCounter(&to);
        time = double(to.QuadPart - from.QuadPart) * 1000 / double(second.QuadPart) / 40;
        // The game would now begin the next frame: the one before the last should be all but drawn.
        while (context->GetData(drawn[0], nullptr, 0, 0) == S_FALSE) Sleep(0);
        QueryPerformanceCounter(&from);
        const double early = double(from.QuadPart - to.QuadPart) * 1000 / double(second.QuadPart);
        printf("info: a frame took %.1f ms, the next began %.1f ms early\n", time, early);
        // How far to hold back is found out only in the first round. And whatever else runs on this
        // machine makes frames late, after which less is held back for a while: the best round counts.
        if (&time != times) behind = std::min(behind, early / time);
    }
    CHECK(times[5] < times[0] * 1.4 + 3);
    if (!shown) CHECK(behind < 0.7);
    context->ClearState();
    chain = {};
    if (shown) DestroyWindow(window);
}

TEST(shown_in_time) {
    inTime(true);
    // With its window gone nothing is shown, and only the chip is waited for.
    inTime(false);
}
