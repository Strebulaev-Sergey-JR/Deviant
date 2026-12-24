// Direct3D 8.
#include "check.h"

// A few of its names are taken by what draws newer pictures.
#include <objbase.h>
#include <stdlib.h>
namespace d8 {
#include <d3d8.h>
}
__CRT_UUID_DECL(d8::IDirect3DTexture8, 0xe4cdd575, 0x2866, 0x4f01, 0xb1, 0x2e, 0x7e, 0xec, 0xe1, 0xec, 0x93, 0x58)
using namespace d8;

namespace {

constexpr UINT WIDE = 64;

IDirect3DDevice8* eight() {
    static IDirect3DDevice8* made = nullptr;
    static HWND window = nullptr;
    if (!window) {
        WNDCLASSA c = {};
        c.lpfnWndProc = DefWindowProcA;
        c.hInstance = GetModuleHandleA(nullptr);
        c.lpszClassName = "eight";
        RegisterClassA(&c);
        window = CreateWindowA("eight", "eight", WS_POPUP | WS_VISIBLE, 0, 0, WIDE, WIDE, nullptr, nullptr, c.hInstance, nullptr);
    }
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    D3DPRESENT_PARAMETERS p = {};
    p.BackBufferWidth = p.BackBufferHeight = WIDE;
    p.BackBufferFormat = D3DFMT_A8R8G8B8;
    p.BackBufferCount = 1;
    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.hDeviceWindow = window;
    p.Windowed = TRUE;
    p.EnableAutoDepthStencil = TRUE;
    p.AutoDepthStencilFormat = D3DFMT_D24S8;
    if (made && getenv("GAMEDECK_TEST_ANEW")) {
        made->Release();
        made = nullptr;
    }
    HRESULT hr;
    if (made) {
        hr = made->Reset(&p);
    } else {
        auto create = reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryA("d3d8.dll"), "Direct3DCreate8")));
        P<IDirect3D8> all;
        if (create) *&all = create(D3D_SDK_VERSION);
        if (!all) {
            FAIL("no Direct3D 8");
            return nullptr;
        }
        hr = all->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &made);
    }
    if (FAILED(hr)) {
        FAIL("no device of Direct3D 8: %08lx", static_cast<unsigned long>(hr));
        return nullptr;
    }
    made->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1, 0);
    made->SetRenderState(D3DRS_LIGHTING, FALSE);
    made->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    made->SetRenderState(D3DRS_ZENABLE, FALSE);
    return made;
}

struct Flat {
    float x, y, z, w;
    D3DCOLOR color;
    float u, v;
};
constexpr DWORD FLAT = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
void rectangle(IDirect3DDevice8* d, float left, float top, float right, float bottom, D3DCOLOR color, float z = 0.5f) {
    const Flat corners[] = {{left, top, z, 1, color, 0, 0}, {right, top, z, 1, color, 1, 0}, {left, bottom, z, 1, color, 0, 1}, {right, bottom, z, 1, color, 1, 1}};
    d->SetVertexShader(FLAT);
    HRESULT hr = d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, corners, sizeof(Flat));
    if (FAILED(hr)) FAIL("no rectangle: %08lx", static_cast<unsigned long>(hr));
}

struct Seen {
    std::vector<D3DCOLOR> texels;
    UINT width = 0;
};
Seen seen(IDirect3DDevice8* d, IDirect3DSurface8* from) {
    Seen out;
    P<IDirect3DSurface8> memory;
    D3DSURFACE_DESC s;
    from->GetDesc(&s);
    HRESULT hr = d->CreateImageSurface(s.Width, s.Height, s.Format, &memory);
    if (SUCCEEDED(hr)) hr = d->CopyRects(from, nullptr, 0, memory, nullptr);
    D3DLOCKED_RECT locked;
    if (SUCCEEDED(hr)) hr = memory->LockRect(&locked, nullptr, D3DLOCK_READONLY);
    if (FAILED(hr)) {
        FAIL("nothing to see: %08lx", static_cast<unsigned long>(hr));
        out.texels.resize(s.Width * s.Height);
        out.width = s.Width;
        return out;
    }
    out.width = s.Width;
    for (UINT y = 0; y < s.Height; y++) {
        auto row = reinterpret_cast<const D3DCOLOR*>(static_cast<const uint8_t*>(locked.pBits) + y * locked.Pitch);
        out.texels.insert(out.texels.end(), row, row + s.Width);
    }
    memory->UnlockRect();
    return out;
}
Seen seen(IDirect3DDevice8* d) {
    P<IDirect3DSurface8> s;
    d->GetRenderTarget(&s);
    return seen(d, s);
}
void expect(int line, const Seen& s, UINT x, UINT y, D3DCOLOR want, int near = 2) {
    D3DCOLOR is = s.texels[y * s.width + x];
    for (int part = 0; part < 32; part += 8)
        if (std::abs(int(is >> part & 255) - int(want >> part & 255)) > near) return fail(__FILE__, line, "at %u,%u there is %08lx, not %08lx", x, y, is, want);
}
#define SEE(...) expect(__LINE__, __VA_ARGS__)

P<IDirect3DTexture8> texture(IDirect3DDevice8* d, UINT side, const D3DCOLOR* texels) {
    P<IDirect3DTexture8> t;
    D3DLOCKED_RECT locked;
    if (FAILED(d->CreateTexture(side, side, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t)) || FAILED(t->LockRect(0, &locked, nullptr, 0))) {
        FAIL("no texture");
        return t;
    }
    for (UINT y = 0; y < side; y++) memcpy(static_cast<uint8_t*>(locked.pBits) + y * locked.Pitch, texels + y * side, side * 4);
    t->UnlockRect(0);
    return t;
}

}  // namespace

TEST(eight_what_there_is) {
    IDirect3DDevice8* d = eight();
    if (!d) return;
    P<IDirect3D8> all;
    OK(d->GetDirect3D(&all));
    D3DCAPS8 c;
    OK(all->GetDeviceCaps(0, D3DDEVTYPE_HAL, &c));
    CHECK(c.VertexShaderVersion == D3DVS_VERSION(1, 1) && c.PixelShaderVersion == D3DPS_VERSION(1, 4) && c.MaxSimultaneousTextures == 8);
    UINT count = all->GetAdapterModeCount(0);
    CHECK(count);
    D3DDISPLAYMODE mode;
    OK(all->EnumAdapterModes(0, count - 1, &mode));
    CHECK(mode.Width && mode.Height);
    OK(all->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT1));
    CHECK(FAILED(all->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFORMAT(MAKEFOURCC('?', '?', '?', '?')))));
    D3DADAPTER_IDENTIFIER8 id;
    OK(all->GetAdapterIdentifier(0, 0, &id));
    CHECK(id.Description[0]);
}

TEST(eight_draws) {
    IDirect3DDevice8* d = eight();
    if (!d) return;
    const D3DCOLOR texels[] = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF};
    auto t = texture(d, 2, texels);
    OK(d->SetTexture(0, t));
    OK(d->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT));
    OK(d->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP));
    rectangle(d, 0, 0, 32, 32, 0xFFFF80FF);
    OK(d->SetTexture(0, nullptr));
    OK(d->SetRenderState(D3DRS_ZENABLE, TRUE));
    rectangle(d, 32, 0, 64, 16, 0xFF123456, 0.5f);
    rectangle(d, 32, 0, 64, 16, 0xFFFFFFFF, 0.50001f);
    // Nearer by a little, all the same.
    OK(d->SetRenderState(D3DRS_ZBIAS, 8));
    rectangle(d, 48, 0, 64, 16, 0xFF654321, 0.50001f);
    Seen s = seen(d);
    SEE(s, 8, 8, 0xFFFF0000);
    SEE(s, 24, 8, 0xFF008000);
    SEE(s, 8, 24, 0xFF0000FF);
    SEE(s, 24, 24, 0xFFFF80FF);
    SEE(s, 40, 8, 0xFF123456);
    SEE(s, 56, 8, 0xFF654321);
    SEE(s, 40, 40, 0xFF000000);
    DWORD value = 0;
    OK(d->GetTextureStageState(0, D3DTSS_ADDRESSU, &value));
    CHECK(value == D3DTADDRESS_CLAMP);
    OK(d->GetRenderState(D3DRS_ZBIAS, &value));
    CHECK(value == 8);
}

TEST(eight_shaders) {
    IDirect3DDevice8* d = eight();
    if (!d) return;
    // Where a vertex lies, what colour it has, and a number that comes with the layout.
    const DWORD layout[] = {D3DVSD_STREAM(0), D3DVSD_REG(0, D3DVSDT_FLOAT2), D3DVSD_SKIP(1), D3DVSD_REG(5, D3DVSDT_D3DCOLOR),
                            D3DVSD_CONST(4, 1), 0x3E800000, 0, 0, 0x3F800000, D3DVSD_END()};
    // vs_1_1: mov oPos, v0; add oD0, v5, c4
    const DWORD code[] = {0xFFFE0101, 0x00000001, 0xC00F0000, 0x90E40000, 0x00000002, 0xD00F0000, 0x90E40005, 0xA0E40004, 0x0000FFFF};
    // ps_1_1: mul r0, v0, c0
    const DWORD pixels[] = {0xFFFF0101, 0x00000005, 0x800F0000, 0x90E40000, 0xA0E40000, 0x0000FFFF};
    DWORD vs = 0, ps = 0, size = 0, now = 0;
    OK(d->CreateVertexShader(layout, code, &vs, 0));
    OK(d->CreatePixelShader(pixels, &ps));
    CHECK(vs && ps);
    struct Vertex {
        float x, y, unused;
        D3DCOLOR color;
    };
    const Vertex corners[] = {{9, 9, 9, 0}, {-1, 1, 9, 0xFF0080FF}, {1, 1, 9, 0xFF0080FF}, {-1, -1, 9, 0xFF0080FF}, {1, -1, 9, 0xFF0080FF}};
    const uint16_t order[] = {0, 1, 2, 2, 1, 3};
    P<IDirect3DVertexBuffer8> vertices;
    P<IDirect3DIndexBuffer8> indices;
    BYTE* to;
    OK(d->CreateVertexBuffer(sizeof corners, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vertices));
    OK(vertices->Lock(0, 0, &to, 0));
    memcpy(to, corners, sizeof corners);
    OK(vertices->Unlock());
    OK(d->CreateIndexBuffer(sizeof order, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indices));
    OK(indices->Lock(0, 0, &to, 0));
    memcpy(to, order, sizeof order);
    OK(indices->Unlock());
    const float half[] = {1, 1, 0.5f, 1};
    OK(d->SetPixelShaderConstant(0, half, 1));
    OK(d->SetVertexShader(vs));
    OK(d->SetPixelShader(ps));
    OK(d->SetStreamSource(0, vertices, sizeof(Vertex)));
    OK(d->SetIndices(indices, 1));
    OK(d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 4, 0, 2));
    Seen s = seen(d);
    SEE(s, 8, 8, 0xFF408080);
    SEE(s, 56, 56, 0xFF408080);
    float number[4] = {};
    OK(d->GetVertexShaderConstant(4, number, 1));
    CHECK(number[0] == 0.25f);
    OK(d->GetVertexShader(&now));
    CHECK(now == vs);
    OK(d->GetVertexShaderFunction(vs, nullptr, &size));
    CHECK(size == sizeof code);
    OK(d->GetVertexShaderDeclaration(vs, nullptr, &size));
    CHECK(size == sizeof layout);
    OK(d->SetPixelShader(0));
    // A layout without a shader.
    DWORD only = 0;
    OK(d->CreateVertexShader(layout, nullptr, &only, 0));
    OK(d->SetVertexShader(FLAT));
    OK(d->DeleteVertexShader(vs));
    CHECK(FAILED(d->SetVertexShader(vs | 0x100)));
    OK(d->DeleteVertexShader(only));
    OK(d->DeletePixelShader(ps));
}

TEST(eight_copies_and_targets) {
    IDirect3DDevice8* d = eight();
    if (!d) return;
    P<IDirect3DTexture8> t;
    P<IDirect3DSurface8> level, screen, depth, memory, again;
    OK(d->GetRenderTarget(&screen));
    OK(d->GetDepthStencilSurface(&depth));
    OK(d->CreateTexture(32, 32, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t));
    OK(t->GetSurfaceLevel(0, &level));
    OK(t->GetSurfaceLevel(0, &again));
    CHECK(level == again);
    P<IDirect3DTexture8> container;
    OK(level->GetContainer(__uuidof(IDirect3DTexture8), reinterpret_cast<void**>(&container)));
    CHECK(container == t);
    OK(d->SetRenderTarget(level, nullptr));
    P<IDirect3DSurface8> none;
    CHECK(FAILED(d->GetDepthStencilSurface(&none)) && !none);
    OK(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FF00, 1, 0));
    rectangle(d, 0, 0, 16, 32, 0xFFFF0000);
    OK(d->SetRenderTarget(screen, depth));
    // From the chip to the chip, from memory to the chip, and a part of it back.
    RECT part = {8, 0, 24, 8};
    POINT at = {40, 40};
    OK(d->CopyRects(level, &part, 1, screen, &at));
    OK(d->CreateImageSurface(16, 16, D3DFMT_A8R8G8B8, &memory));
    D3DLOCKED_RECT locked;
    OK(memory->LockRect(&locked, nullptr, 0));
    for (UINT y = 0; y < 16; y++) std::fill_n(reinterpret_cast<D3DCOLOR*>(static_cast<uint8_t*>(locked.pBits) + y * locked.Pitch), 16, 0xFF102030 + y);
    OK(memory->UnlockRect());
    RECT rows[] = {{0, 0, 8, 4}, {0, 12, 8, 16}};
    POINT places[] = {{0, 0}, {0, 4}};
    OK(d->CopyRects(memory, rows, 2, screen, places));
    OK(d->CopyRects(screen, &part, 1, memory, &places[1]));
    Seen s = seen(d);
    SEE(s, 41, 41, 0xFFFF0000);
    SEE(s, 54, 46, 0xFF00FF00);
    SEE(s, 57, 41, 0xFF000000);
    SEE(s, 7, 3, 0xFF102033, 0);
    SEE(s, 7, 4, 0xFF10203C, 0);
    SEE(s, 8, 4, 0xFF000000);
    OK(memory->LockRect(&locked, nullptr, D3DLOCK_READONLY));
    auto texel = [&](UINT x, UINT y) { return reinterpret_cast<D3DCOLOR*>(static_cast<uint8_t*>(locked.pBits) + y * locked.Pitch)[x]; };
    CHECK(texel(3, 3) == 0xFF102033 && texel(3, 5) == 0xFF000000 && texel(3, 13) == 0xFF10203D);
    OK(memory->UnlockRect());
    OK(d->SetTexture(0, t));
    P<IDirect3DBaseTexture8> now;
    OK(d->GetTexture(0, &now));
    CHECK(now == static_cast<IDirect3DBaseTexture8*>(t));
}

TEST(eight_state_blocks) {
    IDirect3DDevice8* d = eight();
    if (!d) return;
    DWORD all = 0, some = 0, value = 0;
    OK(d->SetVertexShader(FLAT));
    OK(d->CreateStateBlock(D3DSBT_ALL, &all));
    OK(d->BeginStateBlock());
    OK(d->SetVertexShader(D3DFVF_XYZ));
    OK(d->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR));
    OK(d->SetRenderState(D3DRS_FOGCOLOR, 0x123456));
    OK(d->EndStateBlock(&some));
    OK(d->GetVertexShader(&value));
    CHECK(value == FLAT);
    OK(d->ApplyStateBlock(some));
    OK(d->GetVertexShader(&value));
    CHECK(value == D3DFVF_XYZ);
    OK(d->GetTextureStageState(0, D3DTSS_MINFILTER, &value));
    CHECK(value == D3DTEXF_LINEAR);
    OK(d->ApplyStateBlock(all));
    OK(d->GetVertexShader(&value));
    CHECK(value == FLAT);
    OK(d->GetRenderState(D3DRS_FOGCOLOR, &value));
    CHECK(value == 0);
    OK(d->DeleteStateBlock(some));
    OK(d->DeleteStateBlock(all));
    OK(d->Present(nullptr, nullptr, nullptr, nullptr));
}
