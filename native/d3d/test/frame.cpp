// How a frame is put together: images looked at in several ways, and passes with what they keep.
#include "check.h"

static const char* WHOLE = "float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0.5, 1); }";

// One triangle over all of what is drawn into.
static void whole(ID3D11PixelShader* ps) {
    static auto vs = vertexShader(WHOLE);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->Draw(3, 0);
}
static void read(ID3D11ShaderResourceView* view, UINT slot = 0) { context->PSSetShaderResources(slot, 1, &view); }
static P<ID3D11ShaderResourceView> viewAs(ID3D11Texture2D* t, DXGI_FORMAT format) {
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
    d.Format = format;
    d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    d.Texture2D.MipLevels = 1;
    P<ID3D11ShaderResourceView> v;
    if (FAILED(device->CreateShaderResourceView(t, &d, &v))) FAIL("no view of format %d", format);
    return v;
}
static P<ID3D11RenderTargetView> targetAs(ID3D11Texture2D* t, DXGI_FORMAT format) {
    D3D11_RENDER_TARGET_VIEW_DESC d = {};
    d.Format = format;
    d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    P<ID3D11RenderTargetView> v;
    if (FAILED(device->CreateRenderTargetView(t, &d, &v))) FAIL("no target of format %d", format);
    return v;
}

// A texture without a format of its own is first drawn into as one thing and then, when it already
// has something in it, looked at as another.
TEST(views_asked_for_later) {
    auto shown = target(8, 8);
    D3D11_TEXTURE2D_DESC d = {8, 8, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> t;
    OK(device->CreateTexture2D(&d, nullptr, &t));
    auto plain = targetAs(t, DXGI_FORMAT_R8G8B8A8_UNORM);
    const float blue[] = {0, 0, 1, 1};
    context->ClearRenderTargetView(plain, blue);
    ID3D11RenderTargetView* views[] = {plain};
    context->OMSetRenderTargets(1, views, nullptr);
    D3D11_VIEWPORT half = {0, 0, 4, 8, 0, 1};
    context->RSSetViewports(1, &half);
    whole(pixelShader("float4 ps() : SV_Target { return float4(200, 100, 50, 25) / 255; }"));
    auto numbers = viewAs(t, DXGI_FORMAT_R8G8B8A8_UINT);
    drawInto(shown);
    read(numbers);
    auto counted = pixelShader("Texture2D<uint4> t : register(t0); float4 ps(float4 p : SV_Position) : SV_Target { return t.Load(int3(p.xy, 0)) / 255.0; }");
    whole(counted);
    auto p = look(shown.texture);
    PIXEL(p, 1, 1, 200, 100, 50, 25);
    PIXEL(p, 6, 6, 0, 0, 255, 255);
    // Again, and this time only cleared before the new view is there.
    const float red[] = {1, 0, 0, 1}, below[] = {-1, 1, 0, 1};
    context->ClearRenderTargetView(plain, red);
    auto below0 = targetAs(t, DXGI_FORMAT_R8G8B8A8_SNORM);
    drawInto(shown);
    read(numbers);
    whole(counted);
    PIXEL(look(shown.texture), 1, 1, 255, 0, 0, 255);
    context->ClearRenderTargetView(below0, below);
    PIXEL(look(t), 3, 3, 129, 127, 0, 127);

    // Halves, and their bits.
    d.Format = DXGI_FORMAT_R16G16B16A16_TYPELESS;
    OK(device->CreateTexture2D(&d, nullptr, &t));
    plain = targetAs(t, DXGI_FORMAT_R16G16B16A16_FLOAT);
    const float some[] = {1, 0.5f, 0, 1};
    context->ClearRenderTargetView(plain, some);
    context->Flush();
    numbers = viewAs(t, DXGI_FORMAT_R16G16B16A16_UINT);
    drawInto(shown);
    read(numbers);
    whole(pixelShader("Texture2D<uint4> t : register(t0); float4 ps(float4 p : SV_Position) : SV_Target { return t.Load(int3(p.xy, 0)) == uint4(0x3C00, 0x3800, 0, 0x3C00); }"));
    PIXEL(look(shown.texture), 5, 5, 255, 255, 255, 255);

    // Depth, whose stencil is read only once it is there.
    d.Format = DXGI_FORMAT_R24G8_TYPELESS;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    OK(device->CreateTexture2D(&d, nullptr, &t));
    D3D11_DEPTH_STENCIL_VIEW_DESC zd = {};
    zd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    zd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    P<ID3D11DepthStencilView> z;
    OK(device->CreateDepthStencilView(t, &zd, &z));
    auto deep = viewAs(t, DXGI_FORMAT_R24_UNORM_X8_TYPELESS);
    context->ClearDepthStencilView(z, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.75f, 51);
    drawInto(shown, z);
    context->RSSetViewports(1, &half);
    whole(pixelShader("float4 ps() : SV_Target { return 1; }"));
    auto marks = viewAs(t, DXGI_FORMAT_X24_TYPELESS_G8_UINT);
    drawInto(shown);
    read(deep, 0);
    read(marks, 1);
    whole(pixelShader("Texture2D<float> d : register(t0); Texture2D<uint2> s : register(t1);"
                      "float4 ps(float4 p : SV_Position) : SV_Target { int3 at = int3(p.xy, 0); return float4(d.Load(at), s.Load(at).g / 255.0, 0, 1); }"));
    p = look(shown.texture);
    PIXEL(p, 1, 1, 128, 51, 0, 255);
    PIXEL(p, 6, 1, 191, 51, 0, 255);
}
