// How a frame is put together: images looked at in several ways, and passes with what they keep.
#include "check.h"

static const char* WHOLE = "float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0.5, 1); }";

// One triangle over all of what is drawn into.
static void whole(ID3D11PixelShader* ps) {
    auto vs = vertexShader(WHOLE);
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

// What a game gives up is gone, and what it draws afterwards is there.
TEST(given_up) {
    P<ID3D11DeviceContext1> one;
    OK(context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&one)));
    auto t = target(), other = target();
    D3D11_TEXTURE2D_DESC d = {64, 64, 1, 1, DXGI_FORMAT_D24_UNORM_S8_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    P<ID3D11Texture2D> deep;
    P<ID3D11DepthStencilView> z;
    OK(device->CreateTexture2D(&d, nullptr, &deep));
    OK(device->CreateDepthStencilView(deep, nullptr, &z));
    auto red = pixelShader("float4 ps() : SV_Target { return float4(1, 0, 0, 1); }"), green = pixelShader("float4 ps() : SV_Target { return float4(0, 1, 0, 1); }");
    D3D11_VIEWPORT left = {0, 0, 32, 64, 0, 1}, right = {32, 0, 32, 64, 0, 1};

    // The depth after the last draw, with the pass still open, and then another pass with the same colour.
    clear(t, 0, 0, 1, 1);
    context->ClearDepthStencilView(z, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
    drawInto(t, z);
    context->RSSetViewports(1, &left);
    whole(red);
    one->DiscardView(z);
    drawInto(t);
    context->RSSetViewports(1, &right);
    whole(green);
    auto p = look(t.texture);
    PIXEL(p, 5, 5, 255, 0, 0, 255);
    PIXEL(p, 50, 5, 0, 255, 0, 255);

    // Given up, and drawn into again in the very same pass.
    drawInto(t);
    whole(red);
    one->DiscardView(t.view);
    whole(green);
    PIXEL(look(t.texture), 20, 20, 0, 255, 0, 255);

    // A clear that is given up again, and one that follows.
    clear(t, 1, 1, 1, 1);
    one->DiscardResource(t.texture);
    drawInto(t);
    whole(red);
    PIXEL(look(t.texture), 20, 20, 255, 0, 0, 255);
    one->DiscardView(t.view);
    clear(t, 0, 0, 1, 1);
    PIXEL(look(t.texture), 20, 20, 0, 0, 255, 255);

    // Two clears with another target in between: only the last is seen.
    clear(t, 1, 0, 0, 1);
    drawInto(other);
    read(t.read);
    whole(pixelShader("Texture2D t : register(t0); float4 ps() : SV_Target { return t.Load(int3(1, 1, 0)); }"));
    read(nullptr);
    clear(t, 0, 1, 0, 1);
    PIXEL(look(other.texture), 9, 9, 255, 0, 0, 255);
    PIXEL(look(t.texture), 9, 9, 0, 255, 0, 255);
}

// Copies in the middle of a pass, some of which have to do with it and some do not.
TEST(copies_between_draws) {
    auto t = target(), a = target(), b = target();
    auto sum = pixelShader("Texture2D x : register(t0); Texture2D y : register(t1); cbuffer C : register(b0) { float4 c; }"
                           "float4 ps(float4 p : SV_Position) : SV_Target { int3 at = int3(p.xy, 0); return x.Load(at) + y.Load(at) + c; }");
    const float none[4] = {}, faint[4] = {0, 0, 0.2f, 0}, more[4] = {0, 0, 0.4f, 0};
    auto c = buffer(none, 16, D3D11_BIND_CONSTANT_BUFFER);
    ID3D11Buffer* constants = c;
    clear(a, 0.2f, 0, 0, 0);
    clear(b, 0, 0.2f, 0, 0);
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    context->PSSetConstantBuffers(0, 1, &constants);
    read(a.read, 0);
    read(b.read, 1);
    auto strip = [&](float from) {
        D3D11_VIEWPORT v = {from, 0, 16, 64, 0, 1};
        context->RSSetViewports(1, &v);
        whole(sum);
    };
    strip(0);
    // The constants were read by the draw before: it must not see the new ones.
    context->UpdateSubresource(c, 0, nullptr, faint, 0, 0);
    strip(16);
    // One texture becomes the other, and then changes itself.
    read(nullptr, 1);
    context->CopyResource(b.texture, a.texture);
    read(b.read, 1);
    context->UpdateSubresource(c, 0, nullptr, more, 0, 0);
    strip(32);
    std::vector<uint32_t> white(64 * 64, 0x000000FF);
    read(nullptr, 0);
    context->UpdateSubresource(a.texture, 0, nullptr, white.data(), 256, 0);
    read(a.read, 0);
    strip(48);
    read(nullptr, 0);
    read(nullptr, 1);
    auto p = look(t.texture);
    PIXEL(p, 8, 8, 51, 51, 0, 0);
    PIXEL(p, 24, 8, 51, 51, 51, 0);
    PIXEL(p, 40, 8, 102, 0, 102, 0);
    PIXEL(p, 56, 8, 255, 0, 102, 0);
}

// The mean of the samples, taken where they were drawn, and again after more was drawn over them.
TEST(means_of_samples) {
    auto many = target(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 4), first = target(), second = target();
    auto red = pixelShader("float4 ps() : SV_Target { return float4(1, 0, 0, 1); }"), green = pixelShader("float4 ps() : SV_Target { return float4(0, 1, 0, 1); }");
    clear(first, 1, 1, 1, 1);
    clear(many, 0, 0, 1, 1);
    drawInto(many);
    D3D11_VIEWPORT left = {0, 0, 32, 64, 0, 1};
    context->RSSetViewports(1, &left);
    whole(red);
    context->ResolveSubresource(first.texture, 0, many.texture, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    D3D11_VIEWPORT top = {0, 0, 64, 32, 0, 1};
    context->RSSetViewports(1, &top);
    whole(green);
    context->ResolveSubresource(second.texture, 0, many.texture, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    auto p = look(first.texture), q = look(second.texture);
    PIXEL(p, 5, 5, 255, 0, 0, 255);
    PIXEL(p, 40, 5, 0, 0, 255, 255);
    PIXEL(q, 5, 5, 0, 255, 0, 255);
    PIXEL(q, 5, 40, 255, 0, 0, 255);
    PIXEL(q, 40, 40, 0, 0, 255, 255);
    // Into one mip of several.
    D3D11_TEXTURE2D_DESC d = {128, 128, 2, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> mips;
    OK(device->CreateTexture2D(&d, nullptr, &mips));
    clear(many, 0, 1, 1, 1);
    drawInto(many);
    context->RSSetViewports(1, &left);
    whole(red);
    context->ResolveSubresource(mips, 1, many.texture, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    PIXEL(look(mips, 1), 5, 5, 255, 0, 0, 255);
    PIXEL(look(mips, 1), 60, 5, 0, 255, 255, 255);
    PIXEL(look(mips), 60, 5, 0, 0, 0, 0);
}
