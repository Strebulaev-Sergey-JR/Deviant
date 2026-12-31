// How long the calls take that a game makes for each object it draws: a texture, a few numbers, a draw.
#include "nine.h"

// From the system itself, without a library for it.
#define PSAPI_VERSION 2
#include <psapi.h>
#include <tlhelp32.h>

constexpr UINT OBJECTS = SIDE * 32;

static double now() {
    LARGE_INTEGER second, time;
    QueryPerformanceFrequency(&second);
    QueryPerformanceCounter(&time);
    return double(time.QuadPart) * 1e6 / double(second.QuadPart);
}

// What the threads have worked until now that tell the driver of all this, in us; the system counts in
// steps of 10 ms. None with a Direct3D that names them otherwise.
static double recorded() {
    double all = 0;
    const HANDLE threads = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 t = {};
    t.dwSize = sizeof t;
    for (BOOL more = Thread32First(threads, &t); more; more = Thread32Next(threads, &t)) {
        if (t.th32OwnerProcessID != GetCurrentProcessId()) continue;
        const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, t.th32ThreadID);
        wchar_t* name = nullptr;
        FILETIME began, ended, inside, own;
        if (thread && SUCCEEDED(GetThreadDescription(thread, &name)) && !wcscmp(name, L"gd-record") && GetThreadTimes(thread, &began, &ended, &inside, &own))
            all += (double(inside.dwLowDateTime) + double(own.dwLowDateTime)) / 10 + (double(inside.dwHighDateTime) + double(own.dwHighDateTime)) * 4294967296.0 / 10;
        LocalFree(name);
        if (thread) CloseHandle(thread);
    }
    CloseHandle(threads);
    return all;
}

static double microsOf(const FILETIME& t) { return double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10; }
// Work done until now by the thread of the game, and by all of the program's, in us.
static void worked(double& game, double& all) {
    FILETIME began, ended, inside, own;
    GetThreadTimes(GetCurrentThread(), &began, &ended, &inside, &own);
    game = microsOf(inside) + microsOf(own);
    GetProcessTimes(GetCurrentProcess(), &began, &ended, &inside, &own);
    all = microsOf(inside) + microsOf(own);
}

// [draw] makes the calls for all objects, and [wait] is back once they are drawn. False when either fails.
template <class Draw, class Wait>
static bool measure(const char* what, Draw draw, Wait wait) {
    // Many, as the system counts work in steps of 10 ms.
    constexpr int ROUNDS = 301;
    std::vector<double> calls, all;
    const double before = recorded();
    double game = 0, total = 0, gameAfter = 0, totalAfter = 0;
    worked(game, total);
    const double began = now();
    for (int i = 0; i < ROUNDS; i++) {
        const double from = now();
        if (!draw()) return false;
        calls.push_back(now() - from);
        if (!wait()) return false;
        all.push_back(now() - from);
    }
    const double frame = (now() - began) / ROUNDS / 1000;
    worked(gameAfter, totalAfter);
    PROCESS_MEMORY_COUNTERS memory = {};
    GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory);
    printf("cost: %s; frame %.3f ms; game thread %.3f ms; all threads %.3f ms; memory %.1f MB\n", what, frame, (gameAfter - game) / ROUNDS / 1000,
           (totalAfter - total) / ROUNDS / 1000, double(memory.WorkingSetSize) / 1048576);
    // Whatever else runs on this machine makes some of them late.
    const auto middle = [](std::vector<double>& v) {
        std::nth_element(v.begin(), v.begin() + ptrdiff_t(v.size() / 2), v.end());
        return v[v.size() / 2] / OBJECTS;
    };
    printf("info: an object of %s: %.3f us in the game, %.3f for the driver, %.3f until it is drawn\n", what, middle(calls),
           (recorded() - before) / ROUNDS / OBJECTS, middle(all));
    return true;
}

// Each object is a pixel. These are its place, its size and its colour, which half of the textures halve.
struct Placed {
    float all[8];
};
static std::vector<Placed> numbersOf(bool nine) {
    std::vector<Placed> all;
    const float step = 2.f / SIDE, middle = nine ? step / 2 : 0;
    for (UINT i = 0; i < OBJECTS; i++) {
        const UINT x = i % SIDE, y = i / SIDE;
        all.push_back({{-1 + float(x) * step - middle, 1 - float(y) * step + middle, step, -step, float(x) * 2 / 255, float(y) * 2 / 255, 0, 1}});
    }
    return all;
}
constexpr uint32_t WHITE = 0xFFFFFFFF, GREY = 0xFF808080;

TEST(many_objects) {
    auto t = target(SIDE, SIDE);
    drawInto(t);
    auto vs = vertexShader(R"(
        cbuffer b : register(b0) { float4 place, color; };
        struct V { float4 p : SV_Position; float4 c : COLOR; };
        V vs(uint i : SV_VertexID) { V v; v.p = float4(float2(i & 1, i >> 1) * place.zw + place.xy, 0.5, 1); v.c = color; return v; })");
    auto ps = pixelShader("Texture2D t : register(t0); float4 ps(float4 p : SV_Position, float4 c : COLOR) : SV_Target { return t.Load(int3(0, 0, 0)) * c; }");
    P<ID3D11ShaderResourceView> pictures[2];
    for (UINT i = 0; i < 2; i++) {
        const uint32_t texel = i ? GREY : WHITE;
        D3D11_TEXTURE2D_DESC d = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA from = {&texel, 4, 0};
        P<ID3D11Texture2D> texture;
        OK(device->CreateTexture2D(&d, &from, &texture));
        OK(device->CreateShaderResourceView(texture, nullptr, &pictures[i]));
    }
    auto numbers = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
    D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
    P<ID3D11Query> drawn;
    OK(device->CreateQuery(&q, &drawn));
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    // All there before, so that only the calls are measured.
    const std::vector<Placed> objects = numbersOf(false);
    const bool done = measure(
        "Direct3D 11",
        [&] {
            for (UINT i = 0; i < OBJECTS; i++) {
                D3D11_MAPPED_SUBRESOURCE m;
                if (FAILED(context->Map(numbers, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
                memcpy(m.pData, objects[i].all, sizeof objects[i].all);
                context->Unmap(numbers, 0);
                ID3D11Buffer* b = numbers;
                context->VSSetConstantBuffers(0, 1, &b);
                ID3D11ShaderResourceView* v = pictures[i % 2];
                context->PSSetShaderResources(0, 1, &v);
                context->Draw(4, 0);
            }
            return true;
        },
        [&] {
            context->End(drawn);
            HRESULT hr;
            while ((hr = context->GetData(drawn, nullptr, 0, 0)) == S_FALSE) Sleep(1);
            return SUCCEEDED(hr);
        });
    CHECK(done);
    auto p = look(t.texture);
    for (UINT i = 0; i < OBJECTS; i += 37) {
        const int x = int(i % SIDE), y = int(i / SIDE);
        PIXEL(p, UINT(x), UINT(y), x * 2 >> (i % 2), y * 2 >> (i % 2), 0, 255);
    }
}

TEST(nine_many_objects) {
    IDirect3DDevice9* d = nine();
    if (!d) return;
    auto vs = vertex9(d, R"(
        float4 place : register(c0); float4 color : register(c1);
        struct V { float4 p : POSITION; float4 c : COLOR0; };
        V vs(float4 p : POSITION) { V v; v.p = float4(p.xy * place.zw + place.xy, 0.5, 1); v.c = color; return v; })");
    auto ps = pixel9(d, "sampler t : register(s0); float4 ps(float4 c : COLOR0) : COLOR { return tex2D(t, 0.5) * c; }");
    const float corners[] = {0, 0, 1, 0, 0, 1, 1, 1};
    P<IDirect3DVertexBuffer9> vertices;
    OK(d->CreateVertexBuffer(sizeof corners, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vertices, nullptr));
    void* to;
    OK(vertices->Lock(0, 0, &to, 0));
    memcpy(to, corners, sizeof corners);
    OK(vertices->Unlock());
    auto layout = declaration9(d, {{0, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_POSITION, 0}});
    P<IDirect3DTexture9> pictures[] = {texture9(d, 1, 1, D3DFMT_A8R8G8B8, &WHITE, 4), texture9(d, 1, 1, D3DFMT_A8R8G8B8, &GREY, 4)};
    P<IDirect3DQuery9> drawn;
    OK(d->CreateQuery(D3DQUERYTYPE_EVENT, &drawn));
    OK(d->SetVertexDeclaration(layout));
    OK(d->SetStreamSource(0, vertices, 0, 8));
    OK(d->SetVertexShader(vs));
    OK(d->SetPixelShader(ps));
    const std::vector<Placed> objects = numbersOf(true);
    const bool done = measure(
        "Direct3D 9",
        [&] {
            for (UINT i = 0; i < OBJECTS; i++) {
                if (FAILED(d->SetVertexShaderConstantF(0, objects[i].all, 2)) || FAILED(d->SetTexture(0, pictures[i % 2])) ||
                    FAILED(d->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2)))
                    return false;
            }
            return true;
        },
        [&] {
            if (FAILED(drawn->Issue(D3DISSUE_END))) return false;
            HRESULT hr;
            while ((hr = drawn->GetData(nullptr, 0, D3DGETDATA_FLUSH)) == S_FALSE) Sleep(1);
            return SUCCEEDED(hr);
        });
    CHECK(done);
    Seen s = seen(d);
    for (UINT i = 0; i < OBJECTS; i += 37) {
        const UINT x = i % SIDE, y = i / SIDE;
        SEE(s, x, y, 0xFF000000 | (x * 2 >> (i % 2)) << 16 | (y * 2 >> (i % 2)) << 8);
    }
}
