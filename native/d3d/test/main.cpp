#include "shorter.h"

#include <cstdarg>

ID3D11Device* device;
ID3D11DeviceContext* context;
int failures;

namespace {
struct Known {
    const char* name;
    void (*run)();
};
std::vector<Known>& tests() {
    static std::vector<Known> all;
    return all;
}
}  // namespace

Test::Test(const char* name, void (*run)()) { tests().push_back({name, run}); }

void fail(const char* file, int line, const char* format, ...) {
    if (++failures > 200) return;
    const char* name = strrchr(file, '/');
    printf("    %s:%d: ", name ? name + 1 : file, line);
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
}

P<ID3DBlob> compile(const char* source, const char* entry, const char* target) {
    static auto run = reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryA(sizeof(void*) == 8 ? "d3dcompiler_47.dll" : "d3dcompiler_47_32.dll"), "D3DCompile")));
    P<ID3DBlob> code, errors;
    if (!run) {
        FAIL("no shader compiler");
        return code;
    }
    if (FAILED(run(source, strlen(source), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &errors)))
        FAIL("%s %s: %s", target, entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
    if (code) lookShorter(entry, target, code->GetBufferPointer(), code->GetBufferSize());
    return code;
}

P<ID3D11VertexShader> vertexShader(const char* source, const char* entry, ID3DBlob** out) {
    P<ID3D11VertexShader> shader;
    auto code = compile(source, entry, "vs_5_0");
    if (code && FAILED(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))) FAIL("no vertex shader %s", entry);
    if (out && code) {
        code->AddRef();
        *out = code;
    }
    return shader;
}
P<ID3D11PixelShader> pixelShader(const char* source, const char* entry) {
    P<ID3D11PixelShader> shader;
    auto code = compile(source, entry, "ps_5_0");
    if (code && FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))) FAIL("no pixel shader %s", entry);
    return shader;
}
P<ID3D11ComputeShader> computeShader(const char* source, const char* entry) {
    P<ID3D11ComputeShader> shader;
    auto code = compile(source, entry, "cs_5_0");
    if (code && FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader))) FAIL("no compute shader %s", entry);
    return shader;
}

P<ID3D11Buffer> buffer(const void* data, UINT size, UINT bind, D3D11_USAGE usage, UINT misc, UINT stride) {
    D3D11_BUFFER_DESC d = {size, usage, bind, usage == D3D11_USAGE_DYNAMIC ? UINT(D3D11_CPU_ACCESS_WRITE) : 0, misc, stride};
    D3D11_SUBRESOURCE_DATA from = {data, 0, 0};
    P<ID3D11Buffer> b;
    HRESULT hr = device->CreateBuffer(&d, data ? &from : nullptr, &b);
    if (FAILED(hr)) FAIL("no buffer: %08lx", static_cast<unsigned long>(hr));
    return b;
}

Target target(UINT width, UINT height, DXGI_FORMAT format, UINT samples) {
    Target t;
    D3D11_TEXTURE2D_DESC d = {width, height, 1, 1, format, {samples, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    if (FAILED(device->CreateTexture2D(&d, nullptr, &t.texture)) || FAILED(device->CreateRenderTargetView(t.texture, nullptr, &t.view)) ||
        FAILED(device->CreateShaderResourceView(t.texture, nullptr, &t.read)))
        FAIL("no target of format %d", format);
    return t;
}

void drawInto(const Target& t, ID3D11DepthStencilView* depth) {
    ID3D11RenderTargetView* view = t.view;
    context->OMSetRenderTargets(1, &view, depth);
    D3D11_TEXTURE2D_DESC d;
    t.texture->GetDesc(&d);
    D3D11_VIEWPORT v = {0, 0, float(d.Width), float(d.Height), 0, 1};
    context->RSSetViewports(1, &v);
}
void clear(const Target& t, float r, float g, float b, float a) {
    float color[] = {r, g, b, a};
    context->ClearRenderTargetView(t.view, color);
}

Picture look(ID3D11Texture2D* texture, UINT subresource) {
    Picture p;
    D3D11_TEXTURE2D_DESC d;
    texture->GetDesc(&d);
    UINT mip = subresource % d.MipLevels;
    d.Width = std::max(1u, d.Width >> mip);
    d.Height = std::max(1u, d.Height >> mip);
    d.MipLevels = d.ArraySize = 1;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    P<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) {
        FAIL("no staging texture");
        return p;
    }
    context->CopySubresourceRegion(staging, 0, 0, 0, 0, texture, subresource, nullptr);
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) {
        FAIL("cannot look: %08lx", static_cast<unsigned long>(hr));
        p.bytes.resize(size_t(d.Width) * d.Height * 16);
        p.pitch = d.Width * 16;
        return p;
    }
    p.width = d.Width;
    p.height = d.Height;
    p.pitch = m.RowPitch;
    bool blocks = (d.Format >= DXGI_FORMAT_BC1_TYPELESS && d.Format <= DXGI_FORMAT_BC5_SNORM) || (d.Format >= DXGI_FORMAT_BC6H_TYPELESS && d.Format <= DXGI_FORMAT_BC7_UNORM_SRGB);
    p.bytes.assign(static_cast<uint8_t*>(m.pData), static_cast<uint8_t*>(m.pData) + size_t(m.RowPitch) * (blocks ? (d.Height + 3) / 4 : d.Height));
    context->Unmap(staging, 0);
    return p;
}

void expect(const char* file, int line, const Picture& p, UINT x, UINT y, int r, int g, int b, int a, int near) {
    uint32_t v = p.at<uint32_t>(x, y);
    int is[] = {int(v & 255), int(v >> 8 & 255), int(v >> 16 & 255), int(v >> 24)}, want[] = {r, g, b, a};
    for (int i = 0; i < 4; i++)
        if (std::abs(is[i] - want[i]) > near) {
            fail(file, line, "at %u,%u there is %d %d %d %d, not %d %d %d %d", x, y, is[0], is[1], is[2], is[3], r, g, b, a);
            return;
        }
}

// Holds up another program for a moment, for a test of what is made of that.
static int stopFor(DWORD program) {
    const HANDLE it = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, program);
    const HMODULE system = GetModuleHandleA("ntdll.dll");
    const auto stop = reinterpret_cast<LONG(WINAPI*)(HANDLE)>(reinterpret_cast<void*>(GetProcAddress(system, "NtSuspendProcess")));
    const auto go = reinterpret_cast<LONG(WINAPI*)(HANDLE)>(reinterpret_cast<void*>(GetProcAddress(system, "NtResumeProcess")));
    if (!it || !stop || !go) return 1;
    Sleep(300);
    stop(it);
    Sleep(1500);
    go(it);
    return 0;
}

int main(int count, char** names) {
    if (getenv("GAMEDECK_TEST_STOP")) return stopFor(DWORD(atoi(getenv("GAMEDECK_TEST_STOP"))));
    // On a phone nobody sees what is printed: the device test reads this file.
    if (getenv("GAMEDECK_TEST_FILE")) freopen(getenv("GAMEDECK_TEST_FILE"), "w", stdout);
    setvbuf(stdout, nullptr, _IONBF, 0);
    D3D_FEATURE_LEVEL level;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr)) {
        printf("no device: %08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }
    printf("feature level %x\n", level);
    int failed = 0, run = 0;
    for (auto& t : tests()) {
        // Named tests only, or all but those whose names begin with what comes after a minus.
        bool wanted = count == 1 || names[1][0] == '-';
        for (int i = 1; i < count; i++) {
            if (names[i][0] == '-') wanted &= strncmp(names[i] + 1, t.name, strlen(names[i] + 1)) != 0;
            else wanted |= !strcmp(names[i], t.name);
        }
        if (!wanted) continue;
        printf("%s\n", t.name);
        int before = failures;
        t.run();
        context->ClearState();
        run++;
        if (failures != before) {
            failed++;
            printf("  FAILED\n");
        }
        if (device->GetDeviceRemovedReason() != S_OK) {
            printf("the device is gone\n");
            return 1;
        }
    }
    ULONG left = context->Release();
    printf("%d tests, %d failed; %lu and %lu references left\n", run, failed, left, device->Release());
    return failed ? 1 : 0;
}
