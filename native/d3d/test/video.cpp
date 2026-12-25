// The pictures of videos, and textures that two devices of a program share.
#include <initguid.h>

#include "check.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>

#include <tuple>

static const char* SHADERS = R"(
struct V { float4 p : SV_Position; };
V vs(uint id : SV_VertexID) { V v; v.p = float4(float2(id << 1 & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0.5, 1); return v; }
Texture2D<float> luma : register(t0);
Texture2D<float2> chroma : register(t1);
float4 ps(V v) : SV_Target { return float4(luma.Load(int3(v.p.xy, 0)), chroma.Load(int3(v.p.xy / 2, 0)), 1); }
Texture2D<float4> whole : register(t0);
float4 same(V v) : SV_Target { return whole.Load(int3(v.p.xy, 0)); }
float4 bright(V v) : SV_Target { return 0.5; }
float4 colour(V v) : SV_Target { return float4(0.25, 0.75, 0, 0); }
)";

static D3D11_TEXTURE2D_DESC picture(UINT width, UINT height, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT cpu = 0, DXGI_FORMAT format = DXGI_FORMAT_NV12) {
    return {width, height, 1, 1, format, {1, 0}, usage, bind, cpu, 0};
}
// Brightness that grows to the right, and for every four texels a colour that tells their place.
static uint8_t lumaAt(UINT x, UINT y) { return uint8_t(x * 3 + y); }
static uint8_t blueAt(UINT x, UINT) { return uint8_t(100 + x / 2); }
static uint8_t redAt(UINT, UINT y) { return uint8_t(200 - y / 2); }
static std::vector<uint8_t> planes(UINT width, UINT height, UINT pitch) {
    std::vector<uint8_t> all(size_t(pitch) * height * 3 / 2, 0xEE);
    for (UINT y = 0; y < height; y++)
        for (UINT x = 0; x < width; x++) all[y * pitch + x] = lumaAt(x, y);
    for (UINT y = 0; y < height; y += 2)
        for (UINT x = 0; x < width; x += 2) {
            uint8_t* to = &all[(height + y / 2) * pitch + x];
            to[0] = blueAt(x, y);
            to[1] = redAt(x, y);
        }
    return all;
}

static P<ID3D11ShaderResourceView> planeOf(ID3D11Texture2D* t, DXGI_FORMAT format) {
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
    d.Format = format;
    d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    d.Texture2D.MipLevels = 1;
    P<ID3D11ShaderResourceView> view;
    HRESULT hr = device->CreateShaderResourceView(t, &d, &view);
    if (FAILED(hr)) FAIL("no view of format %d: %08lx", format, static_cast<unsigned long>(hr));
    return view;
}

// What a game sees of both planes: brightness in red, the colours in green and blue.
static Picture seen(ID3D11Texture2D* t, UINT width, UINT height) {
    auto luma = planeOf(t, DXGI_FORMAT_R8_UNORM), chroma = planeOf(t, DXGI_FORMAT_R8G8_UNORM);
    auto to = target(width, height);
    drawInto(to);
    auto vs = vertexShader(SHADERS);
    auto ps = pixelShader(SHADERS);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11ShaderResourceView* views[] = {luma, chroma};
    context->PSSetShaderResources(0, 2, views);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none[2] = {};
    context->PSSetShaderResources(0, 2, none);
    return look(to.texture);
}
static void right(const Picture& p, UINT x, UINT y) { PIXEL(p, x, y, lumaAt(x, y), blueAt(x & ~1u, y & ~1u), redAt(x & ~1u, y & ~1u), 255, 1); }

using Places = std::vector<std::pair<UINT, UINT>>;

TEST(video_pictures) {
    UINT support = 0;
    OK(device->CheckFormatSupport(DXGI_FORMAT_NV12, &support));
    CHECK(support & D3D11_FORMAT_SUPPORT_TEXTURE2D);
    const UINT W = 48, H = 32;
    auto data = planes(W, H, 80);

    // Filled when made.
    auto d = picture(W, H, D3D11_BIND_SHADER_RESOURCE);
    D3D11_SUBRESOURCE_DATA first = {data.data(), 80, 0};
    P<ID3D11Texture2D> made;
    OK(device->CreateTexture2D(&d, &first, &made));
    D3D11_TEXTURE2D_DESC is;
    made->GetDesc(&is);
    CHECK(is.Format == DXGI_FORMAT_NV12 && is.Width == W && is.Height == H);
    auto p = seen(made, W, H);
    for (auto [x, y] : Places{{0, 0}, {47, 31}, {20, 13}}) right(p, x, y);
    auto view = planeOf(made, DXGI_FORMAT_R8G8_UNORM);
    P<ID3D11Resource> of;
    view->GetResource(&of);
    CHECK(static_cast<ID3D11Resource*>(of) == static_cast<ID3D11Resource*>(made));

    // Written later, and by way of plain memory, as decoders do.
    P<ID3D11Texture2D> updated, staging, copied;
    OK(device->CreateTexture2D(&d, nullptr, &updated));
    context->UpdateSubresource(updated, 0, nullptr, data.data(), 80, 0);
    p = seen(updated, W, H);
    for (auto [x, y] : Places{{0, 0}, {47, 31}, {21, 12}}) right(p, x, y);
    auto s = picture(W, H, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE);
    OK(device->CreateTexture2D(&s, nullptr, &staging));
    D3D11_MAPPED_SUBRESOURCE m;
    OK(context->Map(staging, 0, D3D11_MAP_WRITE, 0, &m));
    auto wide = planes(W, H, m.RowPitch);
    memcpy(m.pData, wide.data(), wide.size() - (m.RowPitch - W));
    context->Unmap(staging, 0);
    OK(device->CreateTexture2D(&d, nullptr, &copied));
    context->CopyResource(copied, staging);
    p = seen(copied, W, H);
    for (auto [x, y] : Places{{1, 0}, {46, 31}, {20, 13}}) right(p, x, y);

    // And read back, through a second one on the chip.
    P<ID3D11Texture2D> second, back;
    auto e = picture(W, H, 0);
    OK(device->CreateTexture2D(&e, nullptr, &second));
    context->CopySubresourceRegion(second, 0, 0, 0, 0, made, 0, nullptr);
    OK(device->CreateTexture2D(&s, nullptr, &back));
    context->CopySubresourceRegion(back, 0, 0, 0, 0, second, 0, nullptr);
    OK(context->Map(back, 0, D3D11_MAP_READ, 0, &m));
    auto bytes = static_cast<const uint8_t*>(m.pData);
    int wrong = 0;
    for (UINT y = 0; y < H; y++)
        for (UINT x = 0; x < W; x++) wrong += bytes[y * m.RowPitch + x] != lumaAt(x, y);
    for (UINT y = 0; y < H; y += 2)
        for (UINT x = 0; x < W; x += 2) {
            auto at = bytes + (H + y / 2) * m.RowPitch + x;
            wrong += at[0] != blueAt(x, y) || at[1] != redAt(x, y);
        }
    context->Unmap(back, 0);
    if (wrong) FAIL("%d bytes came back wrong", wrong);
}

TEST(video_pictures_change) {
    const UINT W = 32, H = 16;
    auto d = picture(W, H, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
    P<ID3D11Texture2D> dynamic;
    OK(device->CreateTexture2D(&d, nullptr, &dynamic));
    for (int turn = 0; turn < 3; turn++) {
        D3D11_MAPPED_SUBRESOURCE m;
        OK(context->Map(dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
        auto all = planes(W, H, m.RowPitch);
        memcpy(m.pData, all.data(), all.size() - (m.RowPitch - W));
        context->Unmap(dynamic, 0);
        auto p = seen(dynamic, W, H);
        right(p, 0, 0);
        right(p, 31, 15);
    }
}

// The planes drawn into, one after the other.
TEST(video_drawn_into) {
    const UINT W = 32, H = 16;
    auto vs = vertexShader(SHADERS);
    context->VSSetShader(vs, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto r = picture(W, H, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    P<ID3D11Texture2D> drawn;
    OK(device->CreateTexture2D(&r, nullptr, &drawn));
    using Plane = std::tuple<DXGI_FORMAT, const char*, UINT>;
    for (auto [format, name, scale] : {Plane{DXGI_FORMAT_R8_UNORM, "bright", 1}, Plane{DXGI_FORMAT_R8G8_UNORM, "colour", 2}}) {
        D3D11_RENDER_TARGET_VIEW_DESC v = {};
        v.Format = format;
        v.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        P<ID3D11RenderTargetView> plane;
        OK(device->CreateRenderTargetView(drawn, &v, &plane));
        ID3D11RenderTargetView* one = plane;
        context->OMSetRenderTargets(1, &one, nullptr);
        D3D11_VIEWPORT port = {0, 0, float(W / scale), float(H / scale), 0, 1};
        context->RSSetViewports(1, &port);
        auto fill = pixelShader(SHADERS, name);
        context->PSSetShader(fill, nullptr, 0);
        context->Draw(3, 0);
    }
    PIXEL(seen(drawn, W, H), 17, 5, 128, 64, 191, 255);
}

// Ten bits, which the newer videos have.
TEST(video_ten_bits) {
    const UINT W = 32, H = 16;
    auto ten = picture(W, H, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0, DXGI_FORMAT_P010);
    std::vector<uint16_t> values(W * H * 3 / 2, 0x8000);
    std::fill(values.begin() + W * H, values.end(), uint16_t(0x4000));
    D3D11_SUBRESOURCE_DATA first = {values.data(), W * 2, 0};
    P<ID3D11Texture2D> deep;
    OK(device->CreateTexture2D(&ten, &first, &deep));
    auto luma = planeOf(deep, DXGI_FORMAT_R16_UNORM), chroma = planeOf(deep, DXGI_FORMAT_R16G16_UNORM);
    auto to = target(W, H);
    drawInto(to);
    auto vs = vertexShader(SHADERS);
    auto ps = pixelShader(SHADERS);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11ShaderResourceView* views[] = {luma, chroma};
    context->PSSetShaderResources(0, 2, views);
    context->Draw(3, 0);
    PIXEL(look(to.texture), 9, 9, 128, 64, 64, 255);
}

// A second device, as games keep one for their videos.
struct Other {
    P<ID3D11Device> device;
    P<ID3D11DeviceContext> context;
    bool make() {
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr)) FAIL("no second device: %08lx", static_cast<unsigned long>(hr));
        return SUCCEEDED(hr);
    }
};
static P<ID3D11Texture2D> opened(ID3D11Texture2D* from) {
    P<IDXGIResource> resource;
    P<ID3D11Texture2D> out;
    HANDLE handle = nullptr;
    HRESULT hr = from->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&resource));
    if (SUCCEEDED(hr)) hr = resource->GetSharedHandle(&handle);
    if (SUCCEEDED(hr)) hr = device->OpenSharedResource(handle, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&out));
    if (FAILED(hr)) FAIL("not opened: %08lx", static_cast<unsigned long>(hr));
    return out;
}
static Picture shown(ID3D11Texture2D* t) {
    D3D11_TEXTURE2D_DESC d;
    t->GetDesc(&d);
    P<ID3D11ShaderResourceView> view;
    if (FAILED(device->CreateShaderResourceView(t, nullptr, &view))) FAIL("no view");
    auto to = target(d.Width, d.Height);
    drawInto(to);
    auto vs = vertexShader(SHADERS);
    auto ps = pixelShader(SHADERS, "same");
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11ShaderResourceView* one = view;
    context->PSSetShaderResources(0, 1, &one);
    context->Draw(3, 0);
    one = nullptr;
    context->PSSetShaderResources(0, 1, &one);
    return look(to.texture);
}

TEST(shared_textures) {
    Other other;
    if (!other.make()) return;
    auto d = picture(64, 64, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    P<ID3D11Texture2D> theirs;
    OK(other.device->CreateTexture2D(&d, nullptr, &theirs));
    P<ID3D11RenderTargetView> into;
    OK(other.device->CreateRenderTargetView(theirs, nullptr, &into));
    auto ours = opened(theirs);
    if (!ours) return;
    // One frame after another, as a video goes.
    for (int i = 0; i < 8; i++) {
        float color[] = {float(i & 1), float(i >> 1 & 1), float(i >> 2 & 1), 1};
        other.context->ClearRenderTargetView(into, color);
        other.context->Flush();
        PIXEL(shown(ours), 30, 30, i & 1 ? 255 : 0, i & 2 ? 255 : 0, i & 4 ? 255 : 0, 255);
    }
    // It stays when the one who made it goes.
    into = {};
    theirs = {};
    other.context = {};
    other.device = {};
    PIXEL(shown(ours), 5, 60, 255, 255, 255, 255);
    P<ID3D11Texture2D> nothing;
    CHECK(FAILED(device->OpenSharedResource(reinterpret_cast<HANDLE>(uintptr_t(0x4FFFFFF2)), __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&nothing))));
}

TEST(shared_in_turns) {
    Other other;
    if (!other.make()) return;
    auto d = picture(32, 32, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    P<ID3D11Texture2D> theirs, ours;
    OK(other.device->CreateTexture2D(&d, nullptr, &theirs));
    P<IDXGIResource1> resource;
    OK(theirs->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void**>(&resource)));
    HANDLE handle = nullptr;
    OK(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &handle));
    P<ID3D11Device1> newer;
    OK(device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&newer)));
    OK(newer->OpenSharedResource1(handle, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&ours)));
    CloseHandle(handle);
    P<IDXGIKeyedMutex> a, b;
    OK(theirs->QueryInterface(__uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&a)));
    OK(ours->QueryInterface(__uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&b)));
    P<ID3D11RenderTargetView> into;
    OK(other.device->CreateRenderTargetView(theirs, nullptr, &into));
    for (int i = 0; i < 4; i++) {
        OK(a->AcquireSync(0, 1000));
        CHECK(b->AcquireSync(1, 0) == HRESULT(WAIT_TIMEOUT));
        float color[] = {float(i & 1), float(i >> 1), 0, 1};
        other.context->ClearRenderTargetView(into, color);
        OK(a->ReleaseSync(1));
        CHECK(a->AcquireSync(0, 10) == HRESULT(WAIT_TIMEOUT));
        OK(b->AcquireSync(1, 1000));
        PIXEL(shown(ours), 9, 9, i & 1 ? 255 : 0, i & 2 ? 255 : 0, 0, 255);
        OK(b->ReleaseSync(0));
    }
    CHECK(FAILED(b->ReleaseSync(0)));
}

// A video played as Unity does it: decoded for a device of its own, whose pictures the game's shows.
TEST(played_video) {
    wchar_t path[MAX_PATH];
    if (!GetEnvironmentVariableW(L"GAMEDECK_TEST_VIDEO", path, MAX_PATH)) {
        printf("  no video given\n");
        return;
    }
    auto find = [](const char* library, const char* name) { return reinterpret_cast<void*>(GetProcAddress(LoadLibraryA(library), name)); };
    auto start = reinterpret_cast<decltype(&MFStartup)>(find("mfplat.dll", "MFStartup"));
    auto attributes = reinterpret_cast<decltype(&MFCreateAttributes)>(find("mfplat.dll", "MFCreateAttributes"));
    auto manager = reinterpret_cast<decltype(&MFCreateDXGIDeviceManager)>(find("mfplat.dll", "MFCreateDXGIDeviceManager"));
    auto type = reinterpret_cast<decltype(&MFCreateMediaType)>(find("mfplat.dll", "MFCreateMediaType"));
    auto open = reinterpret_cast<decltype(&MFCreateSourceReaderFromURL)>(find("mfreadwrite.dll", "MFCreateSourceReaderFromURL"));
    if (!start || !attributes || !manager || !type || !open) return FAIL("no Media Foundation");
    if (auto enter = reinterpret_cast<decltype(&CoInitializeEx)>(find("ole32.dll", "CoInitializeEx"))) enter(nullptr, COINIT_MULTITHREADED);
    OK(start(MF_VERSION, MFSTARTUP_FULL));

    Other other;
    if (!other.make()) return;
    P<ID3D11Multithread> threads;
    OK(other.device->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&threads)));
    threads->SetMultithreadProtected(TRUE);
    UINT token = 0;
    P<IMFDXGIDeviceManager> devices;
    OK(manager(&token, &devices));
    OK(devices->ResetDevice(other.device, token));

    P<IMFAttributes> wishes;
    OK(attributes(&wishes, 4));
    OK(wishes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, devices));
    OK(wishes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE));
    P<IMFSourceReader> reader;
    OK(open(path, wishes, &reader));
    P<IMFMediaType> wanted, current;
    OK(type(&wanted));
    OK(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    OK(wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    const DWORD VIDEO = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    OK(reader->SetCurrentMediaType(VIDEO, nullptr, wanted));

    P<ID3D11Texture2D> between, ours;
    int pictures = 0;
    for (int i = 0; i < 40; i++) {
        DWORD flags = 0;
        LONGLONG time = 0;
        P<IMFSample> sample;
        OK(reader->ReadSample(VIDEO, 0, nullptr, &flags, &time, &sample));
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;
        P<IMFMediaBuffer> part;
        P<IMFDXGIBuffer> onChip;
        OK(sample->GetBufferByIndex(0, &part));
        if (FAILED(part->QueryInterface(IID_IMFDXGIBuffer, reinterpret_cast<void**>(&onChip)))) return FAIL("a picture that is not on the chip");
        P<ID3D11Texture2D> texture;
        UINT index = 0;
        OK(onChip->GetResource(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)));
        OK(onChip->GetSubresourceIndex(&index));
        D3D11_TEXTURE2D_DESC d;
        texture->GetDesc(&d);
        if (!between) {
            printf("  pictures of %ux%u, format %d, bound as %x\n", d.Width, d.Height, d.Format, d.BindFlags);
            CHECK(d.Format == DXGI_FORMAT_NV12);
            auto s = picture(d.Width, d.Height, D3D11_BIND_SHADER_RESOURCE);
            s.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
            OK(other.device->CreateTexture2D(&s, nullptr, &between));
            ours = opened(between);
            if (!ours) return;
        }
        other.context->CopySubresourceRegion(between, 0, 0, 0, 0, texture, index, nullptr);
        other.context->Flush();
        // The left half is red and the right half blue, as the numbers of videos have it.
        auto p = seen(ours, d.Width, d.Height);
        PIXEL(p, 20, 20, 81, 90, 240, 255, 6);
        PIXEL(p, 300, 200, 41, 240, 110, 255, 6);
        pictures++;
    }
    printf("  %d pictures\n", pictures);
    CHECK(pictures >= 10);
}
