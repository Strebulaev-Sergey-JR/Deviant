// Direct3D 12 as far as its pictures go: made, shown, made another size, over the whole screen and back,
// closed. It also measures what Present takes and how many frames wait to be shown after it.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static int failures;
#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            printf("  line %d: not so: %s\n", __LINE__, #condition); \
            failures++;                                         \
        }                                                       \
    } while (0)
// Nothing further can be tried without it.
#define MUST(call)                                                                        \
    do {                                                                                  \
        const HRESULT hr_ = (call);                                                       \
        if (FAILED(hr_)) {                                                                \
            printf("  line %d: %s: %08lx\n", __LINE__, #call, static_cast<unsigned long>(hr_)); \
            exit(1);                                                                      \
        }                                                                                 \
    } while (0)

static ID3D12Device* device;
static ID3D12CommandQueue* queue;
static IDXGIFactory5* factory;
static ID3D12CommandAllocator* allocators[4];
static ID3D12GraphicsCommandList* list;
static ID3D12Fence* fence;
static HANDLE reached;
static UINT64 signalled, finished[4];
static ID3D12DescriptorHeap* views;

static double now() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000 / double(f.QuadPart);
}
static void wait(UINT64 value) {
    if (fence->GetCompletedValue() >= value) return;
    MUST(fence->SetEventOnCompletion(value, reached));
    CHECK(WaitForSingleObject(reached, 10000) == WAIT_OBJECT_0);
}
static void idle() {
    MUST(queue->Signal(fence, ++signalled));
    wait(signalled);
}

static void pump() {
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
}
static HWND makeWindow(int width, int height) {
    WNDCLASSA c = {};
    c.lpfnWndProc = DefWindowProcA;
    c.hInstance = GetModuleHandleA(nullptr);
    c.lpszClassName = "test12";
    RegisterClassA(&c);
    RECT r = {0, 0, width, height};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowA("test12", "test12", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, r.right - r.left, r.bottom - r.top, nullptr, nullptr, c.hInstance, nullptr);
    pump();
    return w;
}

static IDXGISwapChain3* makeChain(HWND window, UINT width, UINT height, UINT flags) {
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Width = width;
    d.Height = height;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 3;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.Flags = flags;
    IDXGISwapChain1* one = nullptr;
    MUST(factory->CreateSwapChainForHwnd(queue, window, &d, nullptr, nullptr, &one));
    IDXGISwapChain3* chain = nullptr;
    MUST(one->QueryInterface(IID_PPV_ARGS(&chain)));
    one->Release();
    return chain;
}

// Clears the picture that is next, and reads one of its pixels back where [look] is given.
static void draw(IDXGISwapChain3* chain, float red, float green, uint32_t* look = nullptr) {
    static unsigned frame;
    const unsigned slot = frame++ % 4;
    wait(finished[slot]);
    ID3D12Resource* back = nullptr;
    MUST(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)));
    const D3D12_CPU_DESCRIPTOR_HANDLE view = views->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(back, nullptr, view);
    MUST(allocators[slot]->Reset());
    MUST(list->Reset(allocators[slot], nullptr));
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = back;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list->ResourceBarrier(1, &b);
    const float colour[] = {red, green, 0, 1};
    list->ClearRenderTargetView(view, colour, 0, nullptr);
    ID3D12Resource* read = nullptr;
    if (look) {
        D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC buffer = {D3D12_RESOURCE_DIMENSION_BUFFER, 0, 256, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
        MUST(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&read)));
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION from = {back, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, to = {read, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, 256};
        const D3D12_BOX one = {9, 9, 0, 10, 10, 1};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &one);
    }
    b.Transition.StateBefore = look ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    list->ResourceBarrier(1, &b);
    MUST(list->Close());
    ID3D12CommandList* lists[] = {list};
    queue->ExecuteCommandLists(1, lists);
    MUST(queue->Signal(fence, finished[slot] = ++signalled));
    if (look) {
        wait(signalled);
        void* bytes = nullptr;
        MUST(read->Map(0, nullptr, &bytes));
        *look = *static_cast<uint32_t*>(bytes);
        read->Unmap(0, nullptr);
        read->Release();
    }
    back->Release();
}

static void sizeIs(IDXGISwapChain3* chain, UINT width, UINT height) {
    ID3D12Resource* back = nullptr;
    MUST(chain->GetBuffer(0, IID_PPV_ARGS(&back)));
    const D3D12_RESOURCE_DESC d = back->GetDesc();
    CHECK(d.Width == width && d.Height == height);
    back->Release();
}

static void life() {
    printf("life\n");
    HWND window = makeWindow(320, 200);
    BOOL tearing = FALSE;
    CHECK(SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing)) && tearing);
    IDXGISwapChain3* chain = makeChain(window, 0, 0, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING);
    sizeIs(chain, 320, 200);
    ID3D12Device* same = nullptr;
    CHECK(SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&same))) && same == device);
    if (same) same->Release();
    uint32_t pixel = 0;
    for (int i = 0; i < 8; i++) {
        draw(chain, 1, 0, i == 5 ? &pixel : nullptr);
        CHECK(chain->Present(i % 2, 0) == S_OK);
    }
    CHECK(pixel == 0xFF0000FF);
    draw(chain, 0, 1);
    CHECK(chain->Present(0, DXGI_PRESENT_ALLOW_TEARING) == S_OK);
    CHECK(chain->Present(1, DXGI_PRESENT_ALLOW_TEARING) == DXGI_ERROR_INVALID_CALL);
    CHECK(chain->Present(5, 0) == DXGI_ERROR_INVALID_CALL);
    CHECK(chain->Present(0, DXGI_PRESENT_TEST) == S_OK);
    CHECK(!chain->GetFrameLatencyWaitableObject());
    CHECK(chain->SetMaximumFrameLatency(2) == DXGI_ERROR_INVALID_CALL);
    UINT count = 0;
    CHECK(SUCCEEDED(chain->GetLastPresentCount(&count)) && count == 9);
    // Not while the game still holds one of the pictures.
    ID3D12Resource* held = nullptr;
    MUST(chain->GetBuffer(0, IID_PPV_ARGS(&held)));
    idle();
    CHECK(FAILED(chain->ResizeBuffers(0, 200, 100, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)));
    held->Release();
    CHECK(chain->ResizeBuffers(0, 200, 100, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL);
    SetWindowPos(window, nullptr, 0, 0, 240, 160, SWP_NOMOVE | SWP_NOZORDER);
    pump();
    MUST(chain->ResizeBuffers(2, 200, 100, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING));
    sizeIs(chain, 200, 100);
    for (int i = 0; i < 6; i++) {
        draw(chain, 0, 1, i == 3 ? &pixel : nullptr);
        CHECK(chain->Present(1, 0) == S_OK);
    }
    CHECK(pixel == 0xFF00FF00);
    // Over the whole screen and back, with the pictures made for the window's size each time.
    RECT before = {}, whole = {}, after = {};
    GetWindowRect(window, &before);
    for (int round = 0; round < 2; round++) {
        const BOOL fill = round == 0;
        MUST(chain->SetFullscreenState(fill, nullptr));
        pump();
        BOOL is = !fill;
        CHECK(SUCCEEDED(chain->GetFullscreenState(&is, nullptr)) && is == fill);
        GetWindowRect(window, fill ? &whole : &after);
        idle();
        MUST(chain->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING));
        RECT client = {};
        GetClientRect(window, &client);
        sizeIs(chain, UINT(client.right), UINT(client.bottom));
        for (int i = 0; i < 4; i++) {
            draw(chain, 1, 1);
            CHECK(chain->Present(1, 0) == S_OK);
        }
    }
    CHECK(whole.right - whole.left == GetSystemMetrics(SM_CXSCREEN) && whole.bottom - whole.top == GetSystemMetrics(SM_CYSCREEN));
    CHECK(EqualRect(&before, &after));
    idle();
    CHECK(chain->Release() == 0);
    // The window is free for the next one.
    chain = makeChain(window, 160, 100, 0);
    for (int i = 0; i < 4; i++) {
        draw(chain, 1, 0);
        CHECK(chain->Present(1, 0) == S_OK);
    }
    CHECK(chain->Present(0, DXGI_PRESENT_ALLOW_TEARING) == DXGI_ERROR_INVALID_CALL);
    idle();
    CHECK(chain->Release() == 0);
    DestroyWindow(window);
}

static void waitable() {
    printf("waitable\n");
    HWND window = makeWindow(320, 200);
    IDXGISwapChain3* chain = makeChain(window, 320, 200, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
    const HANDLE free = chain->GetFrameLatencyWaitableObject();
    CHECK(free);
    UINT latency = 0;
    CHECK(SUCCEEDED(chain->GetMaximumFrameLatency(&latency)) && latency == 1);
    for (UINT want : {1u, 2u}) {
        MUST(chain->SetMaximumFrameLatency(want));
        CHECK(SUCCEEDED(chain->GetMaximumFrameLatency(&latency)) && latency == want);
        for (int i = 0; i < 20; i++) {
            CHECK(WaitForSingleObject(free, 5000) == WAIT_OBJECT_0);
            draw(chain, 1, 0);
            CHECK(chain->Present(1, 0) == S_OK);
        }
    }
    // With all shown, as many may be begun as the latency allows and no more.
    Sleep(500);
    UINT open = 0;
    while (open < 8 && WaitForSingleObject(free, 100) == WAIT_OBJECT_0) open++;
    printf("  frames that may be begun: %u\n", open);
    CHECK(open == 2);
    CloseHandle(free);
    idle();
    CHECK(chain->Release() == 0);
    DestroyWindow(window);
}

static double at(std::vector<double>& all, double part) {
    std::sort(all.begin(), all.end());
    return all[std::min(all.size() - 1, size_t(double(all.size()) * part))];
}

// [apart]: milliseconds the game sleeps between frames, so that nothing is left to wait for.
static void measure(const char* name, int apart, int frames) {
    HWND window = makeWindow(640, 360);
    IDXGISwapChain3* chain = makeChain(window, 640, 360, 0);
    std::vector<double> present, each;
    UINT most = 0;
    double last = 0;
    for (int i = 0; i < frames + 20; i++) {
        pump();
        if (apart) Sleep(apart);
        draw(chain, float(i % 16) / 16, 0);
        const double from = now();
        MUST(chain->Present(1, 0));
        const double to = now();
        DXGI_FRAME_STATISTICS shown = {};
        UINT given = 0;
        chain->GetLastPresentCount(&given);
        const bool told = SUCCEEDED(chain->GetFrameStatistics(&shown));
        // The first ones make the chain.
        if (i >= 20) {
            present.push_back(to - from);
            each.push_back(to - last);
            if (told && shown.PresentCount && given >= shown.PresentCount) most = std::max(most, given - shown.PresentCount);
        }
        last = to;
    }
    printf("measured %s: Present %.3f ms middle, %.3f ms 99th, %.3f ms longest; frame %.3f ms middle; waiting to be shown after Present at most %u\n", name,
           at(present, 0.5), at(present, 0.99), at(present, 1), at(each, 0.5), most);
    if (const char* allowed = getenv("GAMEDECK_TEST_QUEUE")) CHECK(most <= UINT(atoi(allowed)));
    idle();
    chain->Release();
    DestroyWindow(window);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("starting\n");
    MUST(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
    IDXGIAdapter1* adapter = nullptr;
    MUST(factory->EnumAdapters1(0, &adapter));
    DXGI_ADAPTER_DESC1 chip = {};
    MUST(adapter->GetDesc1(&chip));
    printf("on %ls\n", chip.Description);
    adapter->Release();
    MUST(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    printf("device\n");
    D3D12_COMMAND_QUEUE_DESC q = {};
    MUST(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)));
    for (auto& a : allocators) MUST(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)));
    MUST(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0], nullptr, IID_PPV_ARGS(&list)));
    MUST(list->Close());
    MUST(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    reached = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    D3D12_DESCRIPTOR_HEAP_DESC h = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    MUST(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&views)));

    life();
    waitable();
    measure("with time to spare", 25, 200);
    measure("as fast as it goes", 0, 600);
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
