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

static HRESULT makeChain(DXGI_SWAP_CHAIN_DESC& d, IDXGISwapChain** out) {
    P<IDXGIDevice> dxgi;
    P<IDXGIAdapter> adapter;
    P<IDXGIFactory> factory;
    HRESULT hr = device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi));
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory));
    return SUCCEEDED(hr) ? factory->CreateSwapChain(device, &d, out) : hr;
}
static DXGI_SWAP_CHAIN_DESC plainChain(HWND window, UINT width, UINT height) {
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferDesc.Width = width;
    d.BufferDesc.Height = height;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 1;
    d.OutputWindow = window;
    d.Windowed = TRUE;
    return d;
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
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferDesc.Format = format;
    d.SampleDesc.Count = samples;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = buffers;
    d.OutputWindow = window;
    d.Windowed = TRUE;
    d.SwapEffect = effect;
    P<IDXGISwapChain> chain;
    OK(makeChain(d, &chain));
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
    DXGI_SWAP_CHAIN_DESC d = plainChain(window, 320, 200);
    P<IDXGISwapChain> chain;
    OK(makeChain(d, &chain));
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

// What the library writes down about this program, as the app reads it.
static std::string figures() {
    std::string text;
    const char* folder = getenv("GAMEDECK_PACE");
    FILE* file = folder ? fopen((std::string(folder) + "\\" + std::to_string(GetCurrentProcessId())).c_str(), "rb") : nullptr;
    if (!file) return text;
    char part[1024];
    while (size_t read = fread(part, 1, sizeof part, file)) text.append(part, read);
    fclose(file);
    return text;
}
static double figure(const std::string& text, const char* name) {
    size_t at = text.find(" " + std::string(name) + " ");
    return at == std::string::npos ? -1 : atof(text.c_str() + at + strlen(name) + 2);
}

// The figures of a game: each pass of a frame with its time, and no frame is as long as the time
// for which the whole game was stopped.
TEST(shown_and_measured) {
    if (!getenv("GAMEDECK_PACE")) return void(printf("info: nobody reads the figures here\n"));
    HWND window = makeWindow(320, 200);
    DXGI_SWAP_CHAIN_DESC d = plainChain(window, 320, 200);
    P<IDXGISwapChain> chain;
    OK(makeChain(d, &chain));
    P<ID3D11Texture2D> back;
    P<ID3D11RenderTargetView> view;
    OK(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)));
    OK(device->CreateRenderTargetView(back, nullptr, &view));
    auto vs = vertexShader("float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }");
    auto ps = pixelShader("float4 ps() : SV_Target { return float4(0, 1, 0, 1); }");
    auto frame = [&] {
        ID3D11RenderTargetView* views[] = {view};
        float black[4] = {};
        D3D11_VIEWPORT v = {0, 0, 320, 200, 0, 1};
        context->ClearRenderTargetView(view, black);
        context->OMSetRenderTargets(1, views, nullptr);
        context->RSSetViewports(1, &v);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        for (int i = 0; i < 7; i++) context->Draw(3, 0);
        CHECK(SUCCEEDED(chain->Present(0, 0)));
        Sleep(5);
    };
    std::string text;
    for (ULONGLONG until = GetTickCount64() + 10000; GetTickCount64() < until && text.find("320x200:rgba8-cleared:none:7:") == std::string::npos;) {
        for (int i = 0; i < 40; i++) frame();
        text = figures();
    }
    printf("info: %s\n", text.c_str());
    CHECK(text.find(" sampled outside:") != std::string::npos);
    CHECK(text.find("320x200:rgba8-cleared:none:7:") != std::string::npos);
    CHECK(figure(text, "drawn") > 0);

    // Another program stops this one for a while, as Android does with a game out of sight.
    char self[MAX_PATH];
    GetModuleFileNameA(nullptr, self, sizeof self);
    SetEnvironmentVariableA("GAMEDECK_TEST_STOP", std::to_string(GetCurrentProcessId()).c_str());
    STARTUPINFOA start = {};
    start.cb = sizeof start;
    PROCESS_INFORMATION other = {};
    const bool started = CreateProcessA(self, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &other);
    SetEnvironmentVariableA("GAMEDECK_TEST_STOP", nullptr);
    CHECK(started);
    if (!started) return;
    ULONGLONG last = GetTickCount64(), longest = 0;
    for (ULONGLONG until = last + 20000; last < until && longest < 1200;) {
        frame();
        const ULONGLONG now = GetTickCount64();
        longest = std::max(longest, now - last);
        last = now;
    }
    // The figures of the time in which it happened.
    const std::string before = figures();
    for (int i = 0; i < 600 && figures() == before; i++) frame();
    text = figures();
    printf("info: stopped for %llu ms: %s\ninfo: then %s\n", static_cast<unsigned long long>(longest), before.c_str(), text.c_str());
    CHECK(longest >= 1200);
    for (auto& t : {before, text}) CHECK(figure(t, "longest") >= 0 && figure(t, "longest") < 1.2e6);
    CloseHandle(other.hThread);
    CloseHandle(other.hProcess);
    context->ClearState();
    chain = {};
    DestroyWindow(window);
}
